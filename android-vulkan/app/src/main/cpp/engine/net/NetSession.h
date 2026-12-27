#pragma once
#include "../physics/VehiclePhysics.h"
#include <cstdint>
#include <string>
#include <vector>

namespace apex {

enum class NetMode : int {
    Off = 0,
    LanHost = 1,
    LanClient = 2,
    P2pHost = 3,
    P2pClient = 4
};

struct RemotePeer {
    uint32_t peerId = 0;
    std::string name = "RACER";
    int paintIdx = 2;
    float x = 0, y = 0, z = 0;
    float vx = 0, vz = 0;
    float yaw = 0, pitch = 0, roll = 0, steer = 0, wheelSpin = 0;
    bool boosting = false, braking = false;
    int lap = 1;
    // Exponentially smoothed render pose
    float rx = 0, ry = 0, rz = 0;
    float ryaw = 0, rpitch = 0, rroll = 0, rsteer = 0;
    float age = 0.0f;
    float pingMs = 0.0f;
    uint32_t lastSeq = 0;
    bool active = false;
    // Peer endpoint (used by host to relay / punch)
    uint32_t addrNet = 0;
    uint16_t portNet = 0;
};

struct LanRoom {
    std::string name;
    std::string ip;
    uint16_t port = 47211;
    uint16_t token = 0;
    int players = 1;
    float age = 0.0f;
};

class NetSession {
public:
    static constexpr uint16_t kDiscoveryPort = 47210;
    static constexpr uint16_t kDefaultGamePort = 47211;
    static constexpr int kMaxRemotePeers = 7;

    NetSession() = default;
    ~NetSession();

    NetSession(const NetSession&) = delete;
    NetSession& operator=(const NetSession&) = delete;

    bool startLanHost(const std::string& roomName, uint16_t gamePort = kDefaultGamePort, const std::string& fallbackIp = "");
    bool startLanScan(uint16_t discPort = kDiscoveryPort);
    bool joinLanRoom(const LanRoom& room);

    bool startP2pHost(uint16_t gamePort = kDefaultGamePort, const std::string& fallbackIp = "");
    bool joinP2pCode(const std::string& code);
    bool connectDirect(const std::string& ip, uint16_t port, uint16_t token = 0, bool isHost = false, const std::string& fallbackIp = "");
    void stop();

    void tick(float dt, const CarState& localCar, int paintIdx, const std::string& playerName);

    NetMode mode() const { return mode_; }
    bool active() const { return mode_ != NetMode::Off; }
    bool isConnected() const;
    int totalPlayers() const;
    uint32_t localId() const { return localId_; }
    uint16_t localPort() const { return boundPort_; }
    int lastSockErrno() const { return lastSockErr_; }
    const std::string& inviteCode() const { return inviteCode_; }
    const std::string& statusText() const { return status_; }
    const std::vector<LanRoom>& discoveredRooms() const { return rooms_; }
    const std::vector<RemotePeer>& peers() const { return peers_; }
    std::vector<RemotePeer>& peersMut() { return peers_; }

    static std::string encodeInviteCode(const std::string& ip, uint16_t port, uint16_t token);
    static bool decodeInviteCode(const std::string& code, std::string& outIp, uint16_t& outPort, uint16_t& outToken);
    static std::string queryLocalIPv4(const std::string& fallbackIp = "");

private:
    bool openUdpSocket(int& outFd, bool& outIsV6, uint16_t port, bool reuse, bool broadcast, bool joinMulticast);
    void sendToIPv4(int fd, bool isV6, uint32_t addrNet, uint16_t portNet, const void* data, size_t len);
    ssize_t recvFromIPv4(int fd, void* buf, size_t maxLen, uint32_t& outAddrNet, uint16_t& outPortNet);
    void closeFd(int& fd);
    void recvDiscovery();
    void recvGame();
    void sendBeacon();
    void sendPunch();
    void sendState(const CarState& car, int paintIdx, const std::string& playerName);
    void upsertPeer(uint32_t peerId, const uint8_t* pkt, size_t len, uint32_t addrNet, uint16_t portNet);
    std::string formatSockErr(const char* prefix) const;

    NetMode mode_ = NetMode::Off;
    int discFd_ = -1;
    int gameFd_ = -1;
    bool discV6_ = false;
    bool gameV6_ = false;
    int lastSockErr_ = 0;
    const char* lastSockOp_ = "";
    uint16_t discPort_ = kDiscoveryPort;
    uint16_t boundPort_ = 0;
    uint16_t roomToken_ = 0;
    uint32_t localId_ = 0;
    uint32_t seq_ = 0;
    uint32_t targetAddrNet_ = 0;
    uint16_t targetPortNet_ = 0;
    std::string roomName_ = "APEX PASS ROOM";
    std::string hostIp_;
    std::string inviteCode_;
    std::string status_ = "OFFLINE";

    float beaconTimer_ = 0.0f;
    float stateTimer_ = 0.0f;
    float punchTimer_ = 0.0f;
    float clockSec_ = 0.0f;

    std::vector<LanRoom> rooms_;
    std::vector<RemotePeer> peers_;
};

} // namespace apex
