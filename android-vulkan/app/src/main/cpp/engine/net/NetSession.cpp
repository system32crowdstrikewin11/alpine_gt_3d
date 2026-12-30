#include "NetSession.h"
#include "../platform/Platform.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace apex {

namespace {
constexpr uint32_t kMagic = 0x37585041u; // "APX7"
constexpr uint8_t  kProtoVer = 2u;       // v2: includes vy + yawRate + Ping/Pong RTT
constexpr const char* kMcastAddr = "239.255.42.99";
constexpr float kSendIntervalSec = 1.0f / 30.0f; // Steady 30 Hz accumulator

enum PktType : uint8_t {
    PktBeacon = 1,
    PktJoinReq = 2,
    PktJoinAck = 3,
    PktState = 4,
    PktPunch = 5,
    PktBye = 6,
    PktPing = 7,
    PktPong = 8,
};

#pragma pack(push, 1)
struct PktHdr {
    uint32_t magic;
    uint8_t  ver;
    uint8_t  type;
    uint16_t token;
    uint32_t peerId;
    uint32_t seq;
};

struct BeaconPayload {
    PktHdr hdr;
    uint16_t gamePort;
    uint8_t  players;
    uint8_t  pad;
    char     roomName[24];
};

struct StatePayload {
    PktHdr hdr;
    float x, y, z;
    float vx, vy, vz;
    float yaw, yawRate, pitch, roll, steer, wheelSpin;
    uint8_t paintIdx;
    uint8_t flags; // bit0=boosting, bit1=braking
    uint8_t lap;
    uint8_t pad;
    double sendTime;
    char name[16];
};

struct PingPayload {
    PktHdr hdr;
    double sendTime;
};
#pragma pack(pop)

static double monotonicSec() {
    using clk = std::chrono::steady_clock;
    return std::chrono::duration<double>(clk::now().time_since_epoch()).count();
}

static uint32_t makeRandomId() {
    auto now = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    uint32_t v = (uint32_t)(now ^ (now >> 21) ^ (uint64_t)(uintptr_t)&now);
    return v == 0 ? 0xA5A51234u : v;
}

static float wrapAngleDelta(float target, float curr) {
    float d = std::fmod(target - curr + kPi, kTwoPi);
    if (d < 0.0f) d += kTwoPi;
    return d - kPi;
}

static float hermite1D(float p0, float v0, float p1, float v1, float t, float span) {
    float t2 = t * t;
    float t3 = t2 * t;
    float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    float h10 = t3 - 2.0f * t2 + t;
    float h01 = -2.0f * t3 + 3.0f * t2;
    float h11 = t3 - t2;
    return h00 * p0 + h10 * (v0 * span) + h01 * p1 + h11 * (v1 * span);
}

static int scoreIpv4Interface(const std::string& name, const std::string& ip) {
    if (ip.empty() || ip.rfind("127.", 0) == 0 || ip == "0.0.0.0") return -1;
    if (ip.rfind("192.168.49.", 0) == 0 || name.rfind("p2p", 0) == 0) return 50;
    if (name.rfind("swlan", 0) == 0 || name.rfind("ap", 0) == 0 || name.rfind("rndis", 0) == 0) return 40;
    if (name.rfind("wlan", 0) == 0 || name.rfind("wlp", 0) == 0) return 30;
    if (name.rfind("eth", 0) == 0 || name.rfind("en", 0) == 0) return 20;
    if (name.rfind("rmnet", 0) == 0 || name.rfind("ccmni", 0) == 0 || name.rfind("tun", 0) == 0) return 5;
    if (ip.rfind("192.168.", 0) == 0 || ip.rfind("172.", 0) == 0 || ip.rfind("10.", 0) == 0) return 15;
    return 10;
}

static void makeMappedV6(struct sockaddr_in6& dst6, uint32_t addrNet, uint16_t portNet) {
    std::memset(&dst6, 0, sizeof(dst6));
    dst6.sin6_family = AF_INET6;
    dst6.sin6_port = portNet;
    dst6.sin6_addr.s6_addr[10] = 0xFF;
    dst6.sin6_addr.s6_addr[11] = 0xFF;
    std::memcpy(&dst6.sin6_addr.s6_addr[12], &addrNet, 4);
}
} // namespace

NetSession::~NetSession() { stop(); }

void NetSession::closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

std::string NetSession::queryLocalIPv4(const std::string& fallbackIp) {
    std::string best = "127.0.0.1";
    int bestScore = -1;

    struct ifaddrs* list = nullptr;
    if (::getifaddrs(&list) == 0 && list) {
        for (struct ifaddrs* p = list; p != nullptr; p = p->ifa_next) {
            if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
            if ((p->ifa_flags & IFF_UP) == 0 || (p->ifa_flags & IFF_LOOPBACK) != 0) continue;
            std::string name = p->ifa_name ? p->ifa_name : "";
            auto* sin = reinterpret_cast<struct sockaddr_in*>(p->ifa_addr);
            char buf[INET_ADDRSTRLEN]{};
            if (::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                std::string ip = buf;
                int sc = scoreIpv4Interface(name, ip);
                if (sc > bestScore) { bestScore = sc; best = ip; }
            }
        }
        ::freeifaddrs(list);
    }

    if (bestScore < 10 && !fallbackIp.empty() && fallbackIp != "127.0.0.1" && fallbackIp != "0.0.0.0") {
        best = fallbackIp;
    }
    return best;
}

std::string NetSession::encodeInviteCode(const std::string& ip, uint16_t port, uint16_t token) {
    struct in_addr addr{};
    if (::inet_pton(AF_INET, ip.c_str(), &addr) != 1) {
        addr.s_addr = ::htonl(INADDR_LOOPBACK);
    }
    uint32_t ipHost = ::ntohl(addr.s_addr);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "APEX-%04X-%04X-%04X-%04X",
                  (unsigned)((ipHost >> 16) & 0xFFFFu),
                  (unsigned)(ipHost & 0xFFFFu),
                  (unsigned)port,
                  (unsigned)token);
    return buf;
}

bool NetSession::decodeInviteCode(const std::string& code, std::string& outIp, uint16_t& outPort, uint16_t& outToken) {
    std::string up;
    up.reserve(code.size());
    for (char c : code) up.push_back((char)std::toupper((unsigned char)c));

    std::string hex;
    hex.reserve(16);
    size_t pos = up.find("APEX-");
    size_t start = (pos != std::string::npos) ? (pos + 5) : 0;
    for (size_t i = start; i < up.size(); ++i) {
        if (std::isxdigit((unsigned char)up[i])) hex.push_back(up[i]);
    }
    if (hex.size() < 16) return false;
    unsigned hi = 0, lo = 0, p = 0, tok = 0;
    if (std::sscanf(hex.c_str(), "%4X%4X%4X%4X", &hi, &lo, &p, &tok) != 4) return false;
    uint32_t ipHost = (hi << 16) | lo;
    struct in_addr addr{};
    addr.s_addr = ::htonl(ipHost);
    char ipBuf[INET_ADDRSTRLEN]{};
    if (!::inet_ntop(AF_INET, &addr, ipBuf, sizeof(ipBuf))) return false;
    outIp = ipBuf;
    outPort = (uint16_t)p;
    outToken = (uint16_t)tok;
    return outPort > 0;
}

std::string NetSession::formatSockErr(const char* prefix) const {
    if (lastSockErr_ == EACCES || lastSockErr_ == EPERM) {
        return std::string(prefix) + " NET BLOCKED E" + std::to_string(lastSockErr_);
    }
    if (lastSockErr_ == EADDRINUSE) {
        return std::string(prefix) + " PORT BUSY E" + std::to_string(lastSockErr_);
    }
    return std::string(prefix) + " " + (lastSockOp_ ? lastSockOp_ : "ERR") + " E" + std::to_string(lastSockErr_);
}

bool NetSession::openUdpSocket(int& outFd, bool& outIsV6, uint16_t port, bool reuse, bool broadcast, bool joinMulticast) {
    closeFd(outFd);
    outIsV6 = false;
    lastSockErr_ = 0;
    lastSockOp_ = "";

    auto tuneBuffers = [](int fd) {
        int bufSz = 262144; // 256 KB prevents silent packet drops during Wi-Fi bursts
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufSz, sizeof(bufSz));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufSz, sizeof(bufSz));
    };

    auto tryV4 = [&](uint16_t p, bool useReuse, bool useBcast, bool useReusePort) -> int {
        int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) { lastSockErr_ = errno; lastSockOp_ = "SOCK4"; return -1; }
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#ifdef FD_CLOEXEC
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        int one = 1;
        if (useReuse) ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
        if (useReusePort) ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
        if (useBcast) ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
        tuneBuffers(fd);

        struct sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = ::htonl(INADDR_ANY);
        sa.sin_port = ::htons(p);
        if (::bind(fd, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) != 0) {
            lastSockErr_ = errno;
            lastSockOp_ = "BIND4";
            ::close(fd);
            return -1;
        }
        if (joinMulticast) {
            struct ip_mreq mreq{};
            ::inet_pton(AF_INET, kMcastAddr, &mreq.imr_multiaddr);
            mreq.imr_interface.s_addr = ::htonl(INADDR_ANY);
            ::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
        }
        return fd;
    };

    auto tryV6Dual = [&](uint16_t p, bool useReuse, bool useBcast) -> int {
        int fd = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) { lastSockErr_ = errno; lastSockOp_ = "SOCK6"; return -1; }
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#ifdef FD_CLOEXEC
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        int zero = 0, one = 1;
        ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
        if (useReuse) ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (useBcast) ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
        tuneBuffers(fd);

        struct sockaddr_in6 sa6{};
        sa6.sin6_family = AF_INET6;
        sa6.sin6_addr = in6addr_any;
        sa6.sin6_port = ::htons(p);
        if (::bind(fd, reinterpret_cast<struct sockaddr*>(&sa6), sizeof(sa6)) != 0) {
            lastSockErr_ = errno;
            lastSockOp_ = "BIND6";
            ::close(fd);
            return -1;
        }
        return fd;
    };

    int fd = tryV4(port, reuse, broadcast, joinMulticast);
    if (fd < 0 && port != 0) fd = tryV4(0, reuse, broadcast, false);
    if (fd < 0) fd = tryV4(0, false, false, false);
    if (fd >= 0) {
        outFd = fd;
        outIsV6 = false;
        lastSockErr_ = 0;
        lastSockOp_ = "";
        return true;
    }

    int errV4 = lastSockErr_;
    const char* opV4 = lastSockOp_;
    fd = tryV6Dual(port, reuse, broadcast);
    if (fd < 0 && port != 0) fd = tryV6Dual(0, false, false);
    if (fd >= 0) {
        outFd = fd;
        outIsV6 = true;
        lastSockErr_ = 0;
        lastSockOp_ = "";
        APEX_LOGW("NetSession fell back to dual-stack AF_INET6 (v4 %s errno=%d)", opV4, errV4);
        return true;
    }

    lastSockErr_ = errV4 ? errV4 : lastSockErr_;
    lastSockOp_ = opV4[0] ? opV4 : lastSockOp_;
    APEX_LOGE("NetSession openUdpSocket failed (port=%u op=%s errno=%d '%s')",
              (unsigned)port, lastSockOp_, lastSockErr_, std::strerror(lastSockErr_));
    return false;
}

void NetSession::sendToIPv4(int fd, bool isV6, uint32_t addrNet, uint16_t portNet, const void* data, size_t len) {
    if (fd < 0 || !portNet) return;
    if (isV6) {
        struct sockaddr_in6 dst6{};
        makeMappedV6(dst6, addrNet, portNet);
        ::sendto(fd, data, len, MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst6), sizeof(dst6));
    } else {
        struct sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = addrNet;
        dst.sin_port = portNet;
        ::sendto(fd, data, len, MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    }
}

ssize_t NetSession::recvFromIPv4(int fd, void* buf, size_t maxLen, uint32_t& outAddrNet, uint16_t& outPortNet) {
    struct sockaddr_storage ss{};
    socklen_t sl = sizeof(ss);
    ssize_t n = ::recvfrom(fd, buf, maxLen, 0, reinterpret_cast<struct sockaddr*>(&ss), &sl);
    if (n <= 0) return n;
    if (ss.ss_family == AF_INET) {
        auto* sin = reinterpret_cast<const struct sockaddr_in*>(&ss);
        outAddrNet = sin->sin_addr.s_addr;
        outPortNet = sin->sin_port;
    } else if (ss.ss_family == AF_INET6) {
        auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(&ss);
        std::memcpy(&outAddrNet, &sin6->sin6_addr.s6_addr[12], 4);
        outPortNet = sin6->sin6_port;
    } else {
        return 0;
    }
    return n;
}

static uint16_t queryBoundPort(int fd, bool isV6) {
    if (fd < 0) return 0;
    if (isV6) {
        struct sockaddr_in6 sa6{}; socklen_t sl = sizeof(sa6);
        if (::getsockname(fd, reinterpret_cast<struct sockaddr*>(&sa6), &sl) == 0) return ::ntohs(sa6.sin6_port);
    } else {
        struct sockaddr_in sa{}; socklen_t sl = sizeof(sa);
        if (::getsockname(fd, reinterpret_cast<struct sockaddr*>(&sa), &sl) == 0) return ::ntohs(sa.sin_port);
    }
    return 0;
}

void NetSession::stop() {
    if (gameFd_ >= 0 && mode_ != NetMode::Off) {
        PktHdr bye{kMagic, kProtoVer, PktBye, roomToken_, localId_, ++seq_};
        if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
            for (const auto& p : peers_) {
                if (!p.active || !p.addrNet || !p.portNet) continue;
                sendToIPv4(gameFd_, gameV6_, p.addrNet, p.portNet, &bye, sizeof(bye));
            }
        } else if (targetAddrNet_ && targetPortNet_) {
            sendToIPv4(gameFd_, gameV6_, targetAddrNet_, targetPortNet_, &bye, sizeof(bye));
        }
    }
    closeFd(discFd_);
    closeFd(gameFd_);
    discV6_ = gameV6_ = false;
    mode_ = NetMode::Off;
    peers_.clear();
    rooms_.clear();
    boundPort_ = 0;
    targetAddrNet_ = 0;
    targetPortNet_ = 0;
    hasPrevLocal_ = false;
    localVy_ = 0.0f;
    localYawRate_ = 0.0f;
    hostIp_.clear();
    inviteCode_.clear();
    status_ = "OFFLINE";
}

bool NetSession::startLanHost(const std::string& roomName, uint16_t gamePort, const std::string& fallbackIp) {
    stop();
    startMonoSec_ = monotonicSec();
    lastMonoSec_ = 0.0;
    localId_ = makeRandomId();
    roomToken_ = (uint16_t)(localId_ & 0xFFFFu);
    roomName_ = roomName.empty() ? "APEX LAN" : roomName.substr(0, 23);
    discPort_ = kDiscoveryPort;
    if (!openUdpSocket(gameFd_, gameV6_, gamePort, true, true, false)) {
        status_ = formatSockErr("LAN");
        return false;
    }
    boundPort_ = queryBoundPort(gameFd_, gameV6_);
    openUdpSocket(discFd_, discV6_, 0, true, true, false);
    std::string myIp = queryLocalIPv4(fallbackIp);
    hostIp_ = myIp;
    inviteCode_ = encodeInviteCode(myIp, boundPort_, roomToken_);
    mode_ = NetMode::LanHost;
    beaconTimer_ = 0.0f;
    stateTimer_ = 0.0f;
    pingTimer_ = 0.5f;
    status_ = "LAN HOST " + myIp + ":" + std::to_string(boundPort_);
    APEX_LOGI("NetSession v2 LAN Host started on %s:%u (v6=%d code=%s)", myIp.c_str(), (unsigned)boundPort_, gameV6_ ? 1 : 0, inviteCode_.c_str());
    return true;
}

bool NetSession::startLanScan(uint16_t discPort) {
    stop();
    startMonoSec_ = monotonicSec();
    lastMonoSec_ = 0.0;
    localId_ = makeRandomId();
    discPort_ = discPort;
    if (!openUdpSocket(discFd_, discV6_, discPort, true, true, true)) {
        status_ = formatSockErr("SCAN");
        return false;
    }
    mode_ = NetMode::LanClient;
    status_ = "SCANNING LAN...";
    APEX_LOGI("NetSession v2 LAN scanning multicast %s:%u + broadcast (v6=%d)", kMcastAddr, (unsigned)discPort, discV6_ ? 1 : 0);
    return true;
}

bool NetSession::joinLanRoom(const LanRoom& room) {
    return connectDirect(room.ip, room.port, room.token, false);
}

bool NetSession::startP2pHost(uint16_t gamePort, const std::string& fallbackIp) {
    stop();
    startMonoSec_ = monotonicSec();
    lastMonoSec_ = 0.0;
    localId_ = makeRandomId();
    roomToken_ = (uint16_t)((localId_ >> 8) & 0xFFFFu);
    if (!openUdpSocket(gameFd_, gameV6_, gamePort, true, true, false)) {
        status_ = formatSockErr("P2P");
        return false;
    }
    boundPort_ = queryBoundPort(gameFd_, gameV6_);
    std::string myIp = queryLocalIPv4(fallbackIp);
    hostIp_ = myIp;
    inviteCode_ = encodeInviteCode(myIp, boundPort_, roomToken_);
    mode_ = NetMode::P2pHost;
    stateTimer_ = 0.0f;
    pingTimer_ = 0.5f;
    status_ = "WAIT PEER " + myIp + ":" + std::to_string(boundPort_);
    APEX_LOGI("NetSession v2 P2P Host ready: %s:%u (v6=%d code=%s)", myIp.c_str(), (unsigned)boundPort_, gameV6_ ? 1 : 0, inviteCode_.c_str());
    return true;
}

bool NetSession::joinP2pCode(const std::string& code) {
    std::string ip; uint16_t port = 0, tok = 0;
    if (!decodeInviteCode(code, ip, port, tok)) {
        status_ = "BAD INVITE CODE";
        return false;
    }
    return connectDirect(ip, port, tok, false);
}

bool NetSession::connectDirect(const std::string& ip, uint16_t port, uint16_t token, bool isHost, const std::string& fallbackIp) {
    if (port == 0) return false;
    if (isHost) return startP2pHost(port, fallbackIp);
    stop();
    startMonoSec_ = monotonicSec();
    lastMonoSec_ = 0.0;
    localId_ = makeRandomId();
    roomToken_ = token;
    struct in_addr ia{};
    if (::inet_pton(AF_INET, ip.c_str(), &ia) != 1) {
        status_ = "BAD PEER IP";
        return false;
    }
    targetAddrNet_ = ia.s_addr;
    targetPortNet_ = ::htons(port);
    if (!openUdpSocket(gameFd_, gameV6_, 0, true, true, false)) {
        status_ = formatSockErr("UDP");
        return false;
    }
    boundPort_ = queryBoundPort(gameFd_, gameV6_);
    inviteCode_ = encodeInviteCode(queryLocalIPv4(fallbackIp), boundPort_, roomToken_);
    mode_ = NetMode::P2pClient;
    punchTimer_ = 0.0f;
    stateTimer_ = 0.0f;
    pingTimer_ = 0.4f;
    status_ = "CONNECTING " + ip;
    APEX_LOGI("NetSession v2 P2P/Direct connecting -> %s:%u (tok=0x%04X v6=%d)", ip.c_str(), (unsigned)port, (unsigned)token, gameV6_ ? 1 : 0);
    sendPunch();
    return true;
}

bool NetSession::isConnected() const {
    for (const auto& p : peers_) if (p.active) return true;
    return false;
}

int NetSession::totalPlayers() const {
    int n = 1;
    for (const auto& p : peers_) if (p.active) ++n;
    return n;
}

float NetSession::averagePingMs() const {
    float sum = 0.0f;
    int cnt = 0;
    for (const auto& p : peers_) {
        if (p.active && p.pingMs > 0.0f) { sum += p.pingMs; ++cnt; }
    }
    return cnt > 0 ? (sum / (float)cnt) : 0.0f;
}

void NetSession::sendBeacon() {
    if (discFd_ < 0 || mode_ != NetMode::LanHost) return;
    BeaconPayload bp{};
    bp.hdr = {kMagic, kProtoVer, PktBeacon, roomToken_, localId_, ++seq_};
    bp.gamePort = ::htons(boundPort_);
    bp.players = (uint8_t)std::min(totalPlayers(), 8);
    std::snprintf(bp.roomName, sizeof(bp.roomName), "%s", roomName_.c_str());

    struct in_addr mcast{};
    ::inet_pton(AF_INET, kMcastAddr, &mcast);
    sendToIPv4(discFd_, discV6_, mcast.s_addr, ::htons(discPort_), &bp, sizeof(bp));
    sendToIPv4(discFd_, discV6_, ::htonl(INADDR_BROADCAST), ::htons(discPort_), &bp, sizeof(bp));
}

void NetSession::sendPunch() {
    if (gameFd_ < 0 || !targetAddrNet_ || !targetPortNet_) return;
    PktHdr ph{kMagic, kProtoVer, PktPunch, roomToken_, localId_, ++seq_};
    sendToIPv4(gameFd_, gameV6_, targetAddrNet_, targetPortNet_, &ph, sizeof(ph));
}

void NetSession::sendPing(double nowSec) {
    if (gameFd_ < 0) return;
    PingPayload pp{};
    pp.hdr = {kMagic, kProtoVer, PktPing, roomToken_, localId_, ++seq_};
    pp.sendTime = nowSec;
    if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
        for (const auto& p : peers_) {
            if (!p.active || !p.addrNet || !p.portNet) continue;
            sendToIPv4(gameFd_, gameV6_, p.addrNet, p.portNet, &pp, sizeof(pp));
        }
    } else if (targetAddrNet_ && targetPortNet_ && isConnected()) {
        sendToIPv4(gameFd_, gameV6_, targetAddrNet_, targetPortNet_, &pp, sizeof(pp));
    }
}

void NetSession::sendState(const CarState& car, int paintIdx, const std::string& playerName, double nowSec) {
    if (gameFd_ < 0) return;
    StatePayload sp{};
    sp.hdr = {kMagic, kProtoVer, PktState, roomToken_, localId_, ++seq_};
    sp.x = car.x; sp.y = car.y; sp.z = car.z;
    sp.vx = car.vx; sp.vy = localVy_; sp.vz = car.vz;
    sp.yaw = car.yaw; sp.yawRate = localYawRate_;
    sp.pitch = car.pitch; sp.roll = car.roll;
    sp.steer = car.steer; sp.wheelSpin = car.wheelSpin;
    sp.paintIdx = (uint8_t)std::clamp(paintIdx, 0, 5);
    sp.flags = (uint8_t)((car.boosting ? 1u : 0u) | (car.braking ? 2u : 0u));
    sp.lap = (uint8_t)std::clamp(car.lap, 1, 99);
    sp.sendTime = nowSec;
    std::snprintf(sp.name, sizeof(sp.name), "%s", playerName.empty() ? "APEX" : playerName.c_str());

    if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
        for (const auto& p : peers_) {
            if (!p.active || !p.addrNet || !p.portNet) continue;
            sendToIPv4(gameFd_, gameV6_, p.addrNet, p.portNet, &sp, sizeof(sp));
        }
    } else if (targetAddrNet_ && targetPortNet_) {
        sendToIPv4(gameFd_, gameV6_, targetAddrNet_, targetPortNet_, &sp, sizeof(sp));
    }
}

void NetSession::recvDiscovery() {
    if (discFd_ < 0 || mode_ != NetMode::LanClient) return;
    uint8_t buf[256];
    for (int iter = 0; iter < 64; ++iter) {
        uint32_t addrNet = 0; uint16_t portNet = 0;
        ssize_t n = recvFromIPv4(discFd_, buf, sizeof(buf), addrNet, portNet);
        if (n <= 0) break;
        if (n < (ssize_t)sizeof(BeaconPayload)) continue;
        const auto* bp = reinterpret_cast<const BeaconPayload*>(buf);
        if (bp->hdr.magic != kMagic || bp->hdr.ver != kProtoVer || bp->hdr.type != PktBeacon) continue;
        if (bp->hdr.peerId == localId_) continue;
        struct in_addr ia{}; ia.s_addr = addrNet;
        char ipBuf[INET_ADDRSTRLEN]{};
        ::inet_ntop(AF_INET, &ia, ipBuf, sizeof(ipBuf));
        uint16_t gp = ::ntohs(bp->gamePort);
        char rname[25]{}; std::memcpy(rname, bp->roomName, 24);
        bool found = false;
        for (auto& r : rooms_) {
            if (r.ip == ipBuf && r.port == gp) {
                r.name = rname; r.token = bp->hdr.token; r.players = bp->players; r.age = 0.0f;
                found = true; break;
            }
        }
        if (!found && rooms_.size() < 6) {
            rooms_.push_back({rname, ipBuf, gp, bp->hdr.token, bp->players, 0.0f});
        }
    }
}

void NetSession::upsertPeer(uint32_t peerId, const uint8_t* pkt, size_t len, uint32_t addrNet, uint16_t portNet, double nowSec, bool resetSeq) {
    RemotePeer* slot = nullptr;
    for (auto& p : peers_) if (p.active && p.peerId == peerId) { slot = &p; break; }
    if (!slot) {
        if (peers_.size() < (size_t)kMaxRemotePeers) {
            peers_.emplace_back(); slot = &peers_.back();
        } else {
            for (auto& p : peers_) if (!p.active) { slot = &p; break; }
        }
        if (!slot) return;
        *slot = RemotePeer{};
        slot->peerId = peerId;
        slot->active = true;
    } else if (resetSeq) {
        slot->lastSeq = 0;
        slot->snapCount = 0;
        slot->clockInit = false;
    }
    // Only record direct peer endpoint on Host or direct peer-to-host packets
    slot->addrNet = addrNet;
    slot->portNet = portNet;
    slot->age = 0.0f;

    if (len >= sizeof(StatePayload)) {
        const auto* sp = reinterpret_cast<const StatePayload*>(pkt);
        // Wrap-safe signed 32-bit sequence order check (drops out-of-order / duplicate UDP datagrams)
        if (slot->hasState && (int32_t)(sp->hdr.seq - slot->lastSeq) <= 0) return;

        // Track arrival jitter & smoothed monotonic clock offset (recvTime - remoteSendTime)
        double sampleOff = nowSec - sp->sendTime;
        if (!slot->clockInit) {
            slot->clockOffset = sampleOff;
            slot->clockInit = true;
            slot->jitterSec = 0.015f;
        } else {
            double dRecv = nowSec - slot->lastRecvTime;
            double dRem  = sp->sendTime - slot->lastRemoteTime;
            if (dRecv > 0.0 && dRem > 0.0 && dRecv < 1.0 && dRem < 1.0) {
                float jSample = (float)std::fabs(dRecv - dRem);
                slot->jitterSec = slot->jitterSec * 0.85f + std::min(jSample, 0.12f) * 0.15f;
            }
            double errOff = sampleOff - slot->clockOffset;
            if (std::fabs(errOff) > 0.35) {
                // Hard resync on pause/resume jump
                slot->clockOffset = sampleOff;
                slot->snapCount = 0;
            } else {
                // Fast track downward (minimum latency envelope), gentle upward drift
                double kOff = (errOff < 0.0) ? 0.18 : 0.04;
                slot->clockOffset += errOff * kOff;
            }
        }
        slot->lastRecvTime = nowSec;
        slot->lastRemoteTime = sp->sendTime;

        // Adaptive interpolation delay: low latency on clean LAN (55ms), smoothly cushions jittery Wi-Fi (up to 145ms)
        float targetDelay = std::clamp(0.052f + slot->jitterSec * 2.2f, 0.055f, 0.145f);
        slot->interpDelay = slot->interpDelay * 0.92f + targetDelay * 0.08f;

        bool firstSnap = !slot->hasState;
        slot->lastSeq = sp->hdr.seq;
        slot->hasState = true;
        slot->x = sp->x; slot->y = sp->y; slot->z = sp->z;
        slot->vx = sp->vx; slot->vy = sp->vy; slot->vz = sp->vz;
        slot->yaw = sp->yaw; slot->yawRate = sp->yawRate;
        slot->pitch = sp->pitch; slot->roll = sp->roll;
        slot->steer = sp->steer;
        if (firstSnap) slot->wheelSpin = sp->wheelSpin;
        slot->paintIdx = std::clamp((int)sp->paintIdx, 0, 5);
        slot->boosting = (sp->flags & 1u) != 0;
        slot->braking  = (sp->flags & 2u) != 0;
        slot->lap = std::clamp((int)sp->lap, 1, 99);
        char nb[17]{}; std::memcpy(nb, sp->name, 16);
        if (nb[0]) slot->name = nb;

        PeerSnapshot sn{};
        sn.remoteTime = sp->sendTime;
        sn.recvTime = nowSec;
        sn.x = sp->x; sn.y = sp->y; sn.z = sp->z;
        sn.vx = sp->vx; sn.vy = sp->vy; sn.vz = sp->vz;
        sn.yaw = sp->yaw; sn.yawRate = sp->yawRate;
        sn.pitch = sp->pitch; sn.roll = sp->roll;
        sn.steer = sp->steer; sn.wheelSpin = sp->wheelSpin;
        sn.valid = true;

        // Append into chronological ring buffer (newest at index snapCount - 1)
        if (slot->snapCount >= RemotePeer::kSnapBufSize) {
            for (int i = 1; i < RemotePeer::kSnapBufSize; ++i) slot->snaps[i - 1] = slot->snaps[i];
            slot->snaps[RemotePeer::kSnapBufSize - 1] = sn;
        } else {
            slot->snaps[slot->snapCount++] = sn;
        }

        if (firstSnap) {
            slot->rx = slot->x; slot->ry = slot->y; slot->rz = slot->z;
            slot->ryaw = slot->yaw; slot->rpitch = slot->pitch;
            slot->rroll = slot->roll; slot->rsteer = slot->steer;
            slot->errX = slot->errY = slot->errZ = slot->errYaw = 0.0f;
        }
    }
}

void NetSession::recvGame(double nowSec) {
    if (gameFd_ < 0) return;
    uint8_t buf[512];
    for (int iter = 0; iter < 256; ++iter) {
        uint32_t addrNet = 0; uint16_t portNet = 0;
        ssize_t n = recvFromIPv4(gameFd_, buf, sizeof(buf), addrNet, portNet);
        if (n <= 0) break;
        if (n < (ssize_t)sizeof(PktHdr)) continue;
        const auto* hdr = reinterpret_cast<const PktHdr*>(buf);
        if (hdr->magic != kMagic || hdr->ver != kProtoVer || hdr->peerId == localId_) continue;
        if (roomToken_ != 0 && hdr->token != 0 && hdr->token != roomToken_) continue;

        if (hdr->type == PktPunch || hdr->type == PktJoinReq) {
            upsertPeer(hdr->peerId, buf, 0, addrNet, portNet, nowSec, true);
            if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
                PktHdr ack{kMagic, kProtoVer, PktJoinAck, roomToken_, localId_, ++seq_};
                sendToIPv4(gameFd_, gameV6_, addrNet, portNet, &ack, sizeof(ack));
                stateTimer_ = 0.0f; // Push fresh host pose immediately to newly joined peer
            }
        } else if (hdr->type == PktJoinAck) {
            if (roomToken_ == 0 && hdr->token != 0) roomToken_ = hdr->token;
            upsertPeer(hdr->peerId, buf, 0, addrNet, portNet, nowSec, false);
            stateTimer_ = 0.0f;
        } else if (hdr->type == PktPing && n >= (ssize_t)sizeof(PingPayload)) {
            PingPayload pong = *reinterpret_cast<const PingPayload*>(buf);
            pong.hdr.type = PktPong;
            pong.hdr.peerId = localId_;
            pong.hdr.seq = ++seq_;
            sendToIPv4(gameFd_, gameV6_, addrNet, portNet, &pong, sizeof(pong));
        } else if (hdr->type == PktPong && n >= (ssize_t)sizeof(PingPayload)) {
            const auto* pong = reinterpret_cast<const PingPayload*>(buf);
            float rttMs = (float)((nowSec - pong->sendTime) * 1000.0);
            if (rttMs >= 0.0f && rttMs < 2000.0f) {
                for (auto& p : peers_) {
                    if (p.active && p.peerId == hdr->peerId) {
                        p.pingMs = (p.pingMs <= 0.01f) ? rttMs : (p.pingMs * 0.80f + rttMs * 0.20f);
                        break;
                    }
                }
            }
        } else if (hdr->type == PktState && n >= (ssize_t)sizeof(StatePayload)) {
            upsertPeer(hdr->peerId, buf, (size_t)n, addrNet, portNet, nowSec, false);
            if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
                for (const auto& p : peers_) {
                    if (!p.active || p.peerId == hdr->peerId || !p.addrNet || !p.portNet) continue;
                    sendToIPv4(gameFd_, gameV6_, p.addrNet, p.portNet, buf, (size_t)n);
                }
            }
        } else if (hdr->type == PktBye) {
            for (auto& p : peers_) if (p.peerId == hdr->peerId) { p.active = false; p.hasState = false; }
            if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
                for (const auto& p : peers_) {
                    if (!p.active || p.peerId == hdr->peerId || !p.addrNet || !p.portNet) continue;
                    sendToIPv4(gameFd_, gameV6_, p.addrNet, p.portNet, buf, (size_t)n);
                }
            }
        }
    }
}

void NetSession::evaluatePeerPose(RemotePeer& p, double nowSec, float dt) {
    if (!p.hasState || p.snapCount <= 0) return;

    const double renderT = (nowSec - p.clockOffset) - (double)p.interpDelay;
    float tx = p.x, ty = p.y, tz = p.z;
    float tyaw = p.yaw, tpitch = p.pitch, troll = p.roll, tsteer = p.steer;
    float speedEst = std::hypot(p.vx, p.vz);

    const PeerSnapshot& newest = p.snaps[p.snapCount - 1];
    const PeerSnapshot& oldest = p.snaps[0];

    if (p.snapCount >= 2 && renderT <= newest.remoteTime) {
        if (renderT <= oldest.remoteTime) {
            tx = oldest.x; ty = oldest.y; tz = oldest.z;
            tyaw = oldest.yaw; tpitch = oldest.pitch; troll = oldest.roll; tsteer = oldest.steer;
            speedEst = std::hypot(oldest.vx, oldest.vz);
        } else {
            // Find bracketing snapshots [s0, s1] and evaluate C1 Cubic Hermite spline
            int idx = p.snapCount - 2;
            for (int i = p.snapCount - 2; i >= 0; --i) {
                if (p.snaps[i].remoteTime <= renderT) { idx = i; break; }
            }
            const PeerSnapshot& s0 = p.snaps[idx];
            const PeerSnapshot& s1 = p.snaps[idx + 1];
            double spanD = s1.remoteTime - s0.remoteTime;
            float span = (spanD > 1e-4 && spanD < 0.6) ? (float)spanD : kSendIntervalSec;
            float u = std::clamp((float)((renderT - s0.remoteTime) / std::max(spanD, 1e-4)), 0.0f, 1.0f);

            float jumpDist2 = (s1.x - s0.x)*(s1.x - s0.x) + (s1.z - s0.z)*(s1.z - s0.z);
            if (jumpDist2 > 625.0f) {
                // Respawn / teleport (>25m in one packet): snap cleanly instead of swinging spline
                tx = s1.x; ty = s1.y; tz = s1.z;
                tyaw = s1.yaw; tpitch = s1.pitch; troll = s1.roll; tsteer = s1.steer;
            } else {
                tx = hermite1D(s0.x, s0.vx, s1.x, s1.vx, u, span);
                ty = hermite1D(s0.y, s0.vy, s1.y, s1.vy, u, span);
                tz = hermite1D(s0.z, s0.vz, s1.z, s1.vz, u, span);
                tyaw   = s0.yaw + wrapAngleDelta(s1.yaw, s0.yaw) * u;
                tpitch = s0.pitch + (s1.pitch - s0.pitch) * u;
                troll  = s0.roll  + (s1.roll  - s0.roll)  * u;
                tsteer = s0.steer + (s1.steer - s0.steer) * u;
            }
            speedEst = std::hypot(s0.vx + (s1.vx - s0.vx) * u, s0.vz + (s1.vz - s0.vz) * u);
        }
    } else {
        // Bounded Curved-Arc Client-Side Prediction when packets are late or dropped
        float extrap = std::clamp((float)(renderT - newest.remoteTime), 0.0f, 0.25f);
        // Gentle velocity damping beyond 140ms so lag spikes never launch peers into walls
        float effT = (extrap <= 0.14f) ? extrap : (0.14f + (extrap - 0.14f) * 0.55f);
        float yr = std::clamp(newest.yawRate, -2.6f, 2.6f);
        float dYaw = yr * effT;
        float midYaw = dYaw * 0.5f;
        float cM = std::cos(midYaw), sM = std::sin(midYaw);
        float rvx = newest.vx * cM + newest.vz * sM;
        float rvz = -newest.vx * sM + newest.vz * cM;

        tx = newest.x + rvx * effT;
        ty = newest.y + std::clamp(newest.vy * effT, -1.5f, 1.5f);
        tz = newest.z + rvz * effT;
        tyaw = newest.yaw + dYaw;
        tpitch = newest.pitch;
        troll  = newest.roll;
        tsteer = newest.steer;
        speedEst = std::hypot(newest.vx, newest.vz);
    }

    // Smoothly absorb any micro-discontinuity without permanent trailing lag!
    float dx = tx - p.rx;
    float dy = ty - p.ry;
    float dz = tz - p.rz;
    if (dx * dx + dz * dz > 625.0f) {
        p.rx = tx; p.ry = ty; p.rz = tz;
        p.ryaw = tyaw; p.rpitch = tpitch; p.rroll = troll; p.rsteer = tsteer;
        p.errX = p.errY = p.errZ = p.errYaw = 0.0f;
    } else {
        float kPos = 1.0f - std::exp(-24.0f * dt);
        float kAng = 1.0f - std::exp(-20.0f * dt);
        p.rx += dx * kPos;
        p.ry += dy * kPos;
        p.rz += dz * kPos;
        p.ryaw   += wrapAngleDelta(tyaw, p.ryaw) * kAng;
        p.rpitch += (tpitch - p.rpitch) * kAng;
        p.rroll  += (troll  - p.rroll)  * kAng;
        p.rsteer += (tsteer - p.rsteer) * kAng;
    }

    // Continuous wheel rotation driven by peer velocity (no stutter between 30 Hz packets)
    float fwdDot = p.vx * std::sin(p.ryaw) + p.vz * std::cos(p.ryaw);
    float spinDir = (fwdDot >= -0.2f) ? 1.0f : -1.0f;
    p.wheelSpin += (speedEst / 0.36f) * spinDir * dt;
}

void NetSession::resolveLocalPeerCollisions(CarState& localCar, float dt) const {
    if (mode_ == NetMode::Off) return;
    (void)dt;
    constexpr float kMinDist = 2.15f; // Combined half-widths for clean wheel-to-wheel racing
    for (const auto& p : peers_) {
        if (!p.active || !p.hasState || p.age > 0.35f) continue;
        if (p.pingMs > 220.0f) continue; // Auto-ghost lagging peers so spikes never wreck local physics
        if (std::fabs(localCar.y - p.ry) > 1.8f) continue;

        float dx = localCar.x - p.rx;
        float dz = localCar.z - p.rz;
        float d2 = dx * dx + dz * dz;
        if (d2 >= kMinDist * kMinDist || d2 < 1e-5f) continue;

        float d = std::sqrt(d2);
        float nx = dx / d;
        float nz = dz / d;
        float pen = kMinDist - d;

        // Soft positional separation (capped per frame so it never teleports)
        float push = std::min(pen * 0.45f, 0.25f);
        localCar.x += nx * push;
        localCar.z += nz * push;

        // Elastic velocity impulse along contact normal only if closing in
        float relVn = (localCar.vx - p.vx) * nx + (localCar.vz - p.vz) * nz;
        if (relVn < 0.0f) {
            float imp = std::min(-relVn * 0.65f, 12.0f);
            localCar.vx += nx * imp;
            localCar.vz += nz * imp;
        }
    }
}

void NetSession::tick(float dt, const CarState& localCar, int paintIdx, const std::string& playerName) {
    if (mode_ == NetMode::Off) return;
    const double nowSec = monotonicSec() - startMonoSec_;
    const float realDt = (lastMonoSec_ > 0.0)
        ? std::clamp((float)(nowSec - lastMonoSec_), 0.001f, 0.1f)
        : std::clamp(dt, 0.001f, 0.1f);
    lastMonoSec_ = nowSec;

    // Estimate local vertical velocity & yaw rate cleanly from monotonic samples
    if (hasPrevLocal_) {
        double ldt = nowSec - prevLocalT_;
        if (ldt > 0.002 && ldt < 0.25) {
            float inv = (float)(1.0 / ldt);
            float rawVy = std::clamp((localCar.y - prevLocalY_) * inv, -25.0f, 25.0f);
            float rawYr = std::clamp(wrapAngleDelta(localCar.yaw, prevLocalYaw_) * inv, -4.0f, 4.0f);
            localVy_ = localVy_ * 0.65f + rawVy * 0.35f;
            localYawRate_ = localYawRate_ * 0.65f + rawYr * 0.35f;
        }
    }
    hasPrevLocal_ = true;
    prevLocalT_ = nowSec;
    prevLocalY_ = localCar.y;
    prevLocalYaw_ = localCar.yaw;

    recvDiscovery();
    recvGame(nowSec);

    if (mode_ == NetMode::LanHost) {
        beaconTimer_ -= realDt;
        if (beaconTimer_ <= 0.0f) { sendBeacon(); beaconTimer_ = 0.9f; }
    }
    if ((mode_ == NetMode::P2pClient || mode_ == NetMode::LanClient) && targetAddrNet_ && !isConnected()) {
        punchTimer_ -= realDt;
        if (punchTimer_ <= 0.0f) { sendPunch(); punchTimer_ = 0.25f; }
    }

    // Drift-free 30 Hz state send accumulator (stays steady regardless of 30 vs 60 FPS)
    stateTimer_ -= realDt;
    if (stateTimer_ <= 0.0f) {
        sendState(localCar, paintIdx, playerName, nowSec);
        stateTimer_ = std::max(stateTimer_ + kSendIntervalSec, -kSendIntervalSec);
    }

    // 1 Hz RTT Ping/Pong
    pingTimer_ -= realDt;
    if (pingTimer_ <= 0.0f) {
        sendPing(nowSec);
        pingTimer_ = 1.0f;
    }

    for (auto& p : peers_) {
        if (!p.active) continue;
        p.age += realDt;
        if (p.age > 5.0f) { p.active = false; p.hasState = false; continue; }
        evaluatePeerPose(p, nowSec, realDt);
    }
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        it->age += realDt;
        if (it->age > 4.5f) it = rooms_.erase(it);
        else ++it;
    }

    float avgPing = averagePingMs();
    std::string pingTag = (avgPing > 0.5f) ? (" " + std::to_string((int)std::round(avgPing)) + "ms") : "";
    if (mode_ == NetMode::LanHost) {
        status_ = "LAN HOST " + std::to_string(totalPlayers()) + "/8" + pingTag;
    } else if (mode_ == NetMode::P2pHost) {
        status_ = isConnected() ? ("P2P " + std::to_string(totalPlayers()) + "/8" + pingTag) : ("WAIT PEER " + hostIp_);
    } else if (mode_ == NetMode::LanClient) {
        status_ = "LAN FOUND " + std::to_string(rooms_.size());
    } else if (mode_ == NetMode::P2pClient) {
        status_ = isConnected() ? ("P2P " + std::to_string(totalPlayers()) + "/8" + pingTag) : "P2P PUNCHING...";
    }
}

} // namespace apex
