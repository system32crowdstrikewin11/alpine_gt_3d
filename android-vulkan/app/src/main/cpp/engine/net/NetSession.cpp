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
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace apex {

namespace {
constexpr uint32_t kMagic = 0x37585041u; // "APX7"
constexpr uint8_t  kProtoVer = 1u;
constexpr const char* kMcastAddr = "239.255.42.99";

enum PktType : uint8_t {
    PktBeacon = 1,
    PktJoinReq = 2,
    PktJoinAck = 3,
    PktState = 4,
    PktPunch = 5,
    PktBye = 6,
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
    float vx, vz;
    float yaw, pitch, roll, steer, wheelSpin;
    uint8_t paintIdx;
    uint8_t flags; // bit0=boosting, bit1=braking
    uint8_t lap;
    uint8_t pad;
    float sendTime;
    char name[16];
};
#pragma pack(pop)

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
} // namespace

NetSession::~NetSession() { stop(); }

void NetSession::closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

std::string NetSession::queryLocalIPv4() {
    struct ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0 || !list) return "127.0.0.1";
    std::string best = "127.0.0.1";
    for (struct ifaddrs* p = list; p != nullptr; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        std::string name = p->ifa_name ? p->ifa_name : "";
        if (name.rfind("lo", 0) == 0) continue;
        auto* sin = reinterpret_cast<struct sockaddr_in*>(p->ifa_addr);
        char buf[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
            std::string ip = buf;
            if (ip.rfind("192.168.49.", 0) == 0) { best = ip; break; } // prefer Wi-Fi Direct group!
            if (name.rfind("wlan", 0) == 0 || name.rfind("ap", 0) == 0) { best = ip; }
            else if (best == "127.0.0.1") { best = ip; }
        }
    }
    ::freeifaddrs(list);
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
    std::string hex;
    hex.reserve(16);
    for (char c : code) {
        if (std::isxdigit((unsigned char)c)) hex.push_back((char)std::toupper((unsigned char)c));
    }
    if (hex.size() < 16) return false;
    // Strip optional prefix if user pasted "APEX-..." (note: 'A' and 'E' are hex digits!)
    std::string up = code;
    for (char& c : up) c = (char)std::toupper((unsigned char)c);
    size_t pos = up.find("APEX-");
    if (pos != std::string::npos) {
        hex.clear();
        for (size_t i = pos + 5; i < up.size(); ++i) {
            if (std::isxdigit((unsigned char)up[i])) hex.push_back(up[i]);
        }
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

bool NetSession::openUdpSocket(int& outFd, uint16_t port, bool reuse, bool broadcast, bool joinMulticast) {
    closeFd(outFd);
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (reuse) {
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
    }
    if (broadcast) {
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    }
    struct sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = ::htonl(INADDR_ANY);
    sa.sin_port = ::htons(port);
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) != 0) {
        ::close(fd);
        return false;
    }
    if (joinMulticast) {
        struct ip_mreq mreq{};
        ::inet_pton(AF_INET, kMcastAddr, &mreq.imr_multiaddr);
        mreq.imr_interface.s_addr = ::htonl(INADDR_ANY);
        ::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    }
    outFd = fd;
    return true;
}

void NetSession::stop() {
    if (gameFd_ >= 0 && mode_ != NetMode::Off) {
        PktHdr bye{kMagic, kProtoVer, PktBye, roomToken_, localId_, ++seq_};
        for (const auto& p : peers_) {
            if (!p.active || !p.addrNet || !p.portNet) continue;
            struct sockaddr_in dst{}; dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = p.addrNet; dst.sin_port = p.portNet;
            ::sendto(gameFd_, &bye, sizeof(bye), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
        }
        if (targetAddrNet_ && targetPortNet_) {
            struct sockaddr_in dst{}; dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = targetAddrNet_; dst.sin_port = targetPortNet_;
            ::sendto(gameFd_, &bye, sizeof(bye), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
        }
    }
    closeFd(discFd_);
    closeFd(gameFd_);
    mode_ = NetMode::Off;
    peers_.clear();
    rooms_.clear();
    boundPort_ = 0;
    targetAddrNet_ = 0;
    targetPortNet_ = 0;
    inviteCode_.clear();
    status_ = "OFFLINE";
}

bool NetSession::startLanHost(const std::string& roomName, uint16_t gamePort) {
    stop();
    localId_ = makeRandomId();
    roomToken_ = (uint16_t)(localId_ & 0xFFFFu);
    roomName_ = roomName.empty() ? "APEX LAN" : roomName.substr(0, 23);
    discPort_ = kDiscoveryPort;
    if (!openUdpSocket(gameFd_, gamePort, true, true, false)) {
        if (!openUdpSocket(gameFd_, 0, true, true, false)) {
            status_ = "LAN BIND ERR";
            return false;
        }
    }
    struct sockaddr_in sa{}; socklen_t sl = sizeof(sa);
    ::getsockname(gameFd_, reinterpret_cast<struct sockaddr*>(&sa), &sl);
    boundPort_ = ::ntohs(sa.sin_port);
    // Optional discovery socket for broadcasting beacons
    openUdpSocket(discFd_, 0, true, true, false);
    inviteCode_ = encodeInviteCode(queryLocalIPv4(), boundPort_, roomToken_);
    mode_ = NetMode::LanHost;
    beaconTimer_ = 0.0f;
    status_ = "LAN HOST :" + std::to_string(boundPort_);
    APEX_LOGI("NetSession LAN Host started on port %u (code %s)", (unsigned)boundPort_, inviteCode_.c_str());
    return true;
}

bool NetSession::startLanScan(uint16_t discPort) {
    stop();
    localId_ = makeRandomId();
    discPort_ = discPort;
    if (!openUdpSocket(discFd_, discPort, true, true, true)) {
        status_ = "SCAN BIND ERR";
        return false;
    }
    mode_ = NetMode::LanClient;
    status_ = "SCANNING LAN...";
    APEX_LOGI("NetSession LAN scanning multicast %s:%u + broadcast", kMcastAddr, (unsigned)discPort);
    return true;
}

bool NetSession::joinLanRoom(const LanRoom& room) {
    return connectDirect(room.ip, room.port, room.token, false);
}

bool NetSession::startP2pHost(uint16_t gamePort) {
    stop();
    localId_ = makeRandomId();
    roomToken_ = (uint16_t)((localId_ >> 8) & 0xFFFFu);
    if (!openUdpSocket(gameFd_, gamePort, true, true, false)) {
        if (!openUdpSocket(gameFd_, 0, true, true, false)) {
            status_ = "P2P BIND ERR";
            return false;
        }
    }
    struct sockaddr_in sa{}; socklen_t sl = sizeof(sa);
    ::getsockname(gameFd_, reinterpret_cast<struct sockaddr*>(&sa), &sl);
    boundPort_ = ::ntohs(sa.sin_port);
    inviteCode_ = encodeInviteCode(queryLocalIPv4(), boundPort_, roomToken_);
    mode_ = NetMode::P2pHost;
    status_ = "P2P WAIT PEER";
    APEX_LOGI("NetSession P2P Host ready: %s (code %s)", queryLocalIPv4().c_str(), inviteCode_.c_str());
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

bool NetSession::connectDirect(const std::string& ip, uint16_t port, uint16_t token, bool isHost) {
    if (port == 0) return false;
    if (isHost) return startP2pHost(port);
    stop();
    localId_ = makeRandomId();
    roomToken_ = token;
    struct in_addr ia{};
    if (::inet_pton(AF_INET, ip.c_str(), &ia) != 1) {
        status_ = "BAD PEER IP";
        return false;
    }
    targetAddrNet_ = ia.s_addr;
    targetPortNet_ = ::htons(port);
    if (!openUdpSocket(gameFd_, 0, true, true, false)) {
        status_ = "UDP OPEN ERR";
        return false;
    }
    struct sockaddr_in sa{}; socklen_t sl = sizeof(sa);
    ::getsockname(gameFd_, reinterpret_cast<struct sockaddr*>(&sa), &sl);
    boundPort_ = ::ntohs(sa.sin_port);
    inviteCode_ = encodeInviteCode(queryLocalIPv4(), boundPort_, roomToken_);
    mode_ = NetMode::P2pClient;
    punchTimer_ = 0.0f;
    status_ = "CONNECTING " + ip;
    APEX_LOGI("NetSession P2P/Direct connecting -> %s:%u (tok=0x%04X)", ip.c_str(), (unsigned)port, (unsigned)token);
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

void NetSession::sendBeacon() {
    if (discFd_ < 0 || mode_ != NetMode::LanHost) return;
    BeaconPayload bp{};
    bp.hdr = {kMagic, kProtoVer, PktBeacon, roomToken_, localId_, ++seq_};
    bp.gamePort = ::htons(boundPort_);
    bp.players = (uint8_t)std::min(totalPlayers(), 8);
    std::snprintf(bp.roomName, sizeof(bp.roomName), "%s", roomName_.c_str());

    struct sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = ::htons(discPort_);
    ::inet_pton(AF_INET, kMcastAddr, &dst.sin_addr);
    ::sendto(discFd_, &bp, sizeof(bp), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));

    dst.sin_addr.s_addr = ::htonl(INADDR_BROADCAST);
    ::sendto(discFd_, &bp, sizeof(bp), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
}

void NetSession::sendPunch() {
    if (gameFd_ < 0 || !targetAddrNet_ || !targetPortNet_) return;
    PktHdr ph{kMagic, kProtoVer, PktPunch, roomToken_, localId_, ++seq_};
    struct sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = targetAddrNet_;
    dst.sin_port = targetPortNet_;
    ::sendto(gameFd_, &ph, sizeof(ph), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
}

void NetSession::sendState(const CarState& car, int paintIdx, const std::string& playerName) {
    if (gameFd_ < 0) return;
    StatePayload sp{};
    sp.hdr = {kMagic, kProtoVer, PktState, roomToken_, localId_, ++seq_};
    sp.x = car.x; sp.y = car.y; sp.z = car.z;
    sp.vx = car.vx; sp.vz = car.vz;
    sp.yaw = car.yaw; sp.pitch = car.pitch; sp.roll = car.roll;
    sp.steer = car.steer; sp.wheelSpin = car.wheelSpin;
    sp.paintIdx = (uint8_t)std::clamp(paintIdx, 0, 5);
    sp.flags = (uint8_t)((car.boosting ? 1u : 0u) | (car.braking ? 2u : 0u));
    sp.lap = (uint8_t)std::clamp(car.lap, 1, 99);
    sp.sendTime = clockSec_;
    std::snprintf(sp.name, sizeof(sp.name), "%s", playerName.empty() ? "APEX" : playerName.c_str());

    if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
        for (const auto& p : peers_) {
            if (!p.active || !p.addrNet || !p.portNet) continue;
            struct sockaddr_in dst{}; dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = p.addrNet; dst.sin_port = p.portNet;
            ::sendto(gameFd_, &sp, sizeof(sp), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
        }
    } else if (targetAddrNet_ && targetPortNet_) {
        struct sockaddr_in dst{}; dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = targetAddrNet_; dst.sin_port = targetPortNet_;
        ::sendto(gameFd_, &sp, sizeof(sp), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    }
}

void NetSession::recvDiscovery() {
    if (discFd_ < 0 || mode_ != NetMode::LanClient) return;
    uint8_t buf[256];
    struct sockaddr_in src{};
    for (int iter = 0; iter < 16; ++iter) {
        socklen_t sl = sizeof(src);
        ssize_t n = ::recvfrom(discFd_, buf, sizeof(buf), 0, reinterpret_cast<struct sockaddr*>(&src), &sl);
        if (n < (ssize_t)sizeof(BeaconPayload)) break;
        const auto* bp = reinterpret_cast<const BeaconPayload*>(buf);
        if (bp->hdr.magic != kMagic || bp->hdr.ver != kProtoVer || bp->hdr.type != PktBeacon) continue;
        if (bp->hdr.peerId == localId_) continue;
        char ipBuf[INET_ADDRSTRLEN]{};
        ::inet_ntop(AF_INET, &src.sin_addr, ipBuf, sizeof(ipBuf));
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

void NetSession::upsertPeer(uint32_t peerId, const uint8_t* pkt, size_t len, uint32_t addrNet, uint16_t portNet) {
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
    }
    slot->addrNet = addrNet;
    slot->portNet = portNet;
    slot->age = 0.0f;

    if (len >= sizeof(StatePayload)) {
        const auto* sp = reinterpret_cast<const StatePayload*>(pkt);
        if (sp->hdr.seq <= slot->lastSeq && slot->lastSeq - sp->hdr.seq < 100000u) return;
        bool firstSnap = (slot->lastSeq == 0);
        slot->lastSeq = sp->hdr.seq;
        slot->x = sp->x; slot->y = sp->y; slot->z = sp->z;
        slot->vx = sp->vx; slot->vz = sp->vz;
        slot->yaw = sp->yaw; slot->pitch = sp->pitch; slot->roll = sp->roll;
        slot->steer = sp->steer; slot->wheelSpin = sp->wheelSpin;
        slot->paintIdx = std::clamp((int)sp->paintIdx, 0, 5);
        slot->boosting = (sp->flags & 1u) != 0;
        slot->braking  = (sp->flags & 2u) != 0;
        slot->lap = std::clamp((int)sp->lap, 1, 99);
        char nb[17]{}; std::memcpy(nb, sp->name, 16);
        if (nb[0]) slot->name = nb;
        if (firstSnap) {
            slot->rx = slot->x; slot->ry = slot->y; slot->rz = slot->z;
            slot->ryaw = slot->yaw; slot->rpitch = slot->pitch; slot->rroll = slot->roll; slot->rsteer = slot->steer;
        }
    }
}

void NetSession::recvGame() {
    if (gameFd_ < 0) return;
    uint8_t buf[512];
    struct sockaddr_in src{};
    for (int iter = 0; iter < 64; ++iter) {
        socklen_t sl = sizeof(src);
        ssize_t n = ::recvfrom(gameFd_, buf, sizeof(buf), 0, reinterpret_cast<struct sockaddr*>(&src), &sl);
        if (n < (ssize_t)sizeof(PktHdr)) break;
        const auto* hdr = reinterpret_cast<const PktHdr*>(buf);
        if (hdr->magic != kMagic || hdr->ver != kProtoVer || hdr->peerId == localId_) continue;
        if (roomToken_ != 0 && hdr->token != 0 && hdr->token != roomToken_) continue;

        if (hdr->type == PktPunch || hdr->type == PktJoinReq) {
            upsertPeer(hdr->peerId, buf, 0, src.sin_addr.s_addr, src.sin_port);
            if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
                PktHdr ack{kMagic, kProtoVer, PktJoinAck, roomToken_, localId_, ++seq_};
                ::sendto(gameFd_, &ack, sizeof(ack), MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&src), sizeof(src));
            }
        } else if (hdr->type == PktJoinAck) {
            upsertPeer(hdr->peerId, buf, 0, src.sin_addr.s_addr, src.sin_port);
        } else if (hdr->type == PktState && n >= (ssize_t)sizeof(StatePayload)) {
            upsertPeer(hdr->peerId, buf, (size_t)n, src.sin_addr.s_addr, src.sin_port);
            // Host relays peer state to all OTHER connected peers so 3..8-player LAN/P2P works cleanly!
            if (mode_ == NetMode::LanHost || mode_ == NetMode::P2pHost) {
                for (const auto& p : peers_) {
                    if (!p.active || p.peerId == hdr->peerId || !p.addrNet || !p.portNet) continue;
                    struct sockaddr_in dst{}; dst.sin_family = AF_INET;
                    dst.sin_addr.s_addr = p.addrNet; dst.sin_port = p.portNet;
                    ::sendto(gameFd_, buf, (size_t)n, MSG_NOSIGNAL, reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
                }
            }
        } else if (hdr->type == PktBye) {
            for (auto& p : peers_) if (p.peerId == hdr->peerId) p.active = false;
        }
    }
}

void NetSession::tick(float dt, const CarState& localCar, int paintIdx, const std::string& playerName) {
    if (mode_ == NetMode::Off) return;
    clockSec_ += dt;

    recvDiscovery();
    recvGame();

    if (mode_ == NetMode::LanHost) {
        beaconTimer_ -= dt;
        if (beaconTimer_ <= 0.0f) { sendBeacon(); beaconTimer_ = 0.9f; }
    }
    if ((mode_ == NetMode::P2pClient || mode_ == NetMode::LanClient) && targetAddrNet_ && !isConnected()) {
        punchTimer_ -= dt;
        if (punchTimer_ <= 0.0f) { sendPunch(); punchTimer_ = 0.25f; }
    }

    stateTimer_ -= dt;
    if (stateTimer_ <= 0.0f) {
        sendState(localCar, paintIdx, playerName);
        stateTimer_ = 1.0f / 30.0f; // 30 Hz smooth race updates
    }

    // Smooth dead-reckoning + exponential pose interpolation for all active remote peers
    float alpha = 1.0f - std::exp(-16.0f * std::clamp(dt, 0.001f, 0.1f));
    for (auto& p : peers_) {
        if (!p.active) continue;
        p.age += dt;
        if (p.age > 5.0f) { p.active = false; continue; }
        float predX = p.x + p.vx * std::min(p.age, 0.12f);
        float predZ = p.z + p.vz * std::min(p.age, 0.12f);
        p.rx += (predX - p.rx) * alpha;
        p.ry += (p.y - p.ry) * alpha;
        p.rz += (predZ - p.rz) * alpha;
        p.ryaw += wrapAngleDelta(p.yaw, p.ryaw) * alpha;
        p.rpitch += (p.pitch - p.rpitch) * alpha;
        p.rroll += (p.roll - p.rroll) * alpha;
        p.rsteer += (p.steer - p.rsteer) * alpha;
    }
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        it->age += dt;
        if (it->age > 4.5f) it = rooms_.erase(it);
        else ++it;
    }

    if (mode_ == NetMode::LanHost) {
        status_ = "LAN HOST " + std::to_string(totalPlayers()) + "/8";
    } else if (mode_ == NetMode::P2pHost) {
        status_ = isConnected() ? ("P2P " + std::to_string(totalPlayers()) + "/8") : "P2P WAIT PEER";
    } else if (mode_ == NetMode::LanClient) {
        status_ = "LAN FOUND " + std::to_string(rooms_.size());
    } else if (mode_ == NetMode::P2pClient) {
        status_ = isConnected() ? ("P2P " + std::to_string(totalPlayers()) + "/8") : "P2P PUNCHING...";
    }
}

} // namespace apex
