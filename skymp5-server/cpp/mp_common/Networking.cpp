#include "Networking.h"

#include <array>
#include <chrono>
#include <memory>

#include <fmt/format.h>
#include <prometheus/core.h>
#include <prometheus/gauge.h>
#include <prometheus/histogram.h>
#include <slikenet/MessageIdentifiers.h>
#include <slikenet/statistics.h>
#include <slikenet/types.h>
#include <spdlog/spdlog.h>

#include "Exceptions.h"
#include "IdManager.h"
#include "NetworkingInterface.h"

namespace {
class PacketGuard
{
public:
  PacketGuard(RakPeerInterface* peer_, Packet* packet_)
    : peer(peer_)
    , packet(packet_)
  {
  }

  ~PacketGuard() { peer->DeallocatePacket(packet); }

private:
  RakPeerInterface* const peer;
  Packet* const packet;
};

const char* GetError(unsigned char packetType)
{
  switch (packetType) {
    case ID_ALREADY_CONNECTED:
      return "Already connected";
    case ID_CONNECTION_BANNED:
      return "Banned";
    case ID_INVALID_PASSWORD:
      return "Invalid password";
    case ID_INCOMPATIBLE_PROTOCOL_VERSION:
      return "Incompatible protocol version";
    case ID_IP_RECENTLY_CONNECTED:
      return "IP recently connected";
    case ID_NO_FREE_INCOMING_CONNECTIONS:
      return "No free incoming connections";
    default:
      return "";
  }
}

class Client : public Networking::IClient
{
public:
  Client(const char* ip_, unsigned short port_, int timeoutMs_,
         const char* password_, const char* localAddress_)
    : ip(ip_)
    , port(port_)
    , password(password_)
  {

    peer.reset(new RakPeer);
    socket.reset(new SocketDescriptor(
      0, localAddress_ && *localAddress_ ? localAddress_ : nullptr));
    const auto res = peer->Startup(1, &*socket, 1);
    if (res != StartupResult::RAKNET_STARTED) {
      throw std::runtime_error("Peer startup failed with code " +
                               std::to_string(static_cast<int>(res)));
    }
    const auto conRes = peer->Connect(ip.data(), port, password.data(),
                                      static_cast<int>(password.size()));
    if (conRes != ConnectionAttemptResult::CONNECTION_ATTEMPT_STARTED) {
      throw std::runtime_error("Peer connect failed with code " +
                               std::to_string(static_cast<int>(conRes)));
    }
    peer->SetTimeoutTime(timeoutMs_, {});
  }

  ~Client() override
  {
    packetGuard.reset(); // Depends on peer, so must be reset first
    // THORNSWOOD (#6724). Shutdown(0) closes the socket without telling the
    // server: with no time to send it, RakPeer::Shutdown sends no
    // ID_DISCONNECTION_NOTIFICATION at all. So the server held a game that
    // had changed character, been ended or closed until its own 60 s
    // timeout, and the same Discord account picking again inside that minute
    // was turned away as a second game (24 Nov 2026, main: three refusals,
    // each 1 to 3 s after the game closed, the old connection gone 48 to
    // 58 s later). With time given, Shutdown tells the server first and
    // returns as soon as the server has the goodbye, which is one round
    // trip; kGoodbyeMs is only the most it waits for a server that does not
    // answer.
    peer->Shutdown(kGoodbyeMs);
  }

  void Send(Networking::PacketData data, size_t length, bool reliable) override
  {
    // Thornswood #8550. Reliable messages reach the server in the order they
    // were sent, as the server's own do (Server::Send). RELIABLE alone let a
    // resent packet arrive after a later one: a short cast's stop could reach
    // the server, and every neighbour, before its start, which then ran on.
    peer->Send(reinterpret_cast<const char*>(data), length, MEDIUM_PRIORITY,
               reliable ? RELIABLE_ORDERED : UNRELIABLE, 0, serverGuid, false);
  }

  void Tick(OnPacket onPacket, void* state) override
  {
    std::weak_ptr<SLNet::RakPeerInterface> weakPeer = peer;
    while (1) {
      Packet* packet = nullptr;
      auto p = weakPeer.lock();
      if (p) {
        packet = p->Receive();
        packetGuard.reset(new PacketGuard(&*p, packet));
      }
      p.reset();
      if (!packet)
        break;

      if (packet->data[0] == ID_CONNECTION_REQUEST_ACCEPTED) {
        serverGuid = packet->guid;
        isConnected = true;
      }

      if (packet->data[0] == ID_CONNECTION_LOST ||
          packet->data[0] == ID_DISCONNECTION_NOTIFICATION) {
        isConnected = false;
      }

      HandlePacketClientside(onPacket, state, packet);
    }
  }

  bool IsConnected() const override { return isConnected; }

private:
  static constexpr unsigned int kGoodbyeMs = 500;

  const std::string ip;
  const unsigned short port;
  const std::string password;

  RakNetGUID serverGuid = UNASSIGNED_RAKNET_GUID;
  std::shared_ptr<RakPeerInterface> peer;
  std::unique_ptr<SocketDescriptor> socket;
  std::unique_ptr<PacketGuard> packetGuard;
  bool isConnected = false;
};

class Server : public Networking::IServer
{
public:
  constexpr static int timeoutTimeMs = 60000;

  Server(const char* listenAddress, unsigned short port_,
         unsigned short maxConnections_, const char* password_,
         std::shared_ptr<prometheus::Registry> promRegistry)
    : maxConnections(maxConnections_)
    , password(password_)
    , metrics{ Metrics::Init(promRegistry) }
  {
    if (maxConnections > kMaxPlayers) {
      throw std::runtime_error("Current slots limit is " +
                               std::to_string(kMaxPlayers));
    }

    idManager = std::make_unique<IdManager>(maxConnections);
    peer = std::make_unique<RakPeer>();
    socket = std::make_unique<SocketDescriptor>(port_, listenAddress);

    const auto res = peer->Startup(maxConnections, &*socket, 1);
    if (res != StartupResult::RAKNET_STARTED) {
      throw std::runtime_error("Peer startup failed with code " +
                               std::to_string(static_cast<int>(res)));
    }
    peer->SetMaximumIncomingConnections(maxConnections);
    peer->SetTimeoutTime(timeoutTimeMs, {});
    // THORNSWOOD PATCH (Thornswood #9081). SLikeNet pings a connection only
    // until its first answer unless occasional pings are on, so GetLastPing,
    // GetAveragePing and the per-slot gauge in UpdateMetrics kept the ping
    // measured as somebody connected for their whole session: 440 of 440
    // "net:" lines on main from 10 to 13 Dec read last == lowest, one person
    // 18 ms for 74 minutes straight. On, the peer pings every connection
    // every 5 s (RakPeer's own beat, one unreliable message each way).
    peer->SetOccasionalPing(true);
    if (!password.empty()) {
      peer->SetIncomingPassword(password.data(),
                                static_cast<int>(password.size()));
    }
    peer->SetLimitIPConnectionFrequency(true);
  }

  void Send(Networking::UserId id, Networking::PacketData data, size_t length,
            bool reliable) override
  {
    const auto guid = idManager->find(id);
    if (guid == RakNetGUID(-1)) {
      throw std::runtime_error("User with id " + std::to_string(id) +
                               " doesn't exist");
    }

    peer->Send(reinterpret_cast<const char*>(data), length, MEDIUM_PRIORITY,
               reliable ? RELIABLE_ORDERED : UNRELIABLE, 0, guid, false);
  }

  // RakPeer::Send only queues the message for the peer's own thread, under
  // RakNet's locks, and idManager is written only by Tick, on the thread
  // that is waiting (Thornswood #9058).
  bool IsSendThreadSafe() const override { return true; }

  void Tick(OnPacket onPacket, void* state) override
  {
    while (1) {
      auto packet = peer->Receive();
      if (!packet)
        break;
      PacketGuard guard(peer.get(), packet);
      try {
        Networking::HandlePacketServerside(onPacket, state, packet,
                                           *this->idManager);
      } catch (PublicError& e) {
        // TODO: Send PublicError to related client
        throw;
      } catch (std::exception& e) {
        throw;
      }
    }

    const auto currentTime = std::chrono::steady_clock::now();
    if (currentTime - lastMetricsUpdate > Metrics::kUpdatePeriod) {
      lastMetricsUpdate = currentTime;
      UpdateMetrics();
    }
  }

  void UpdateMetrics()
  {
    unsigned short connectedCount = 0;

    for (Networking::UserId userId = 0; userId < maxConnections; ++userId) {
      const auto guid = idManager->find(userId);
      int clientPing = -1;
      if (guid != RakNetGUID(-1)) {
        static_assert(std::is_same_v<decltype(clientPing),
                                     decltype(peer->GetLastPing(guid))>);
        clientPing = peer->GetLastPing(guid);
        connectedCount++;
      }

      auto& slotPing = metrics.pingPerSlotGaugeFamily.Add(
        { { "networking_user_id", std::to_string(userId) } });
      if (clientPing != -1) {
        metrics.overallPingSecondsHistogram.Observe(clientPing / 1000.);
        slotPing.Set(clientPing / 1000.);
      } else {
        metrics.pingPerSlotGaugeFamily.Remove(&slotPing);
      }
    }

    metrics.connectedClientsGauge.Set(connectedCount);
  }

  std::string GetIp(Networking::UserId userId) const override
  {
    const auto guid = idManager->find(userId);
    if (guid == RakNetGUID(-1)) {
      throw std::runtime_error("User with id " + std::to_string(userId) +
                               " doesn't exist");
    }

    auto address = peer->GetSystemAddressFromGuid(guid);
    std::string ip = address.ToString(false);
    return ip;
  }

  Networking::ConnectionStats GetConnectionStats(
    Networking::UserId userId) const override
  {
    const auto guid = idManager->find(userId);
    if (guid == RakNetGUID(-1)) {
      throw std::runtime_error("User with id " + std::to_string(userId) +
                               " doesn't exist");
    }

    Networking::ConnectionStats s;
    s.lastPingMs = peer->GetLastPing(guid);
    s.averagePingMs = peer->GetAveragePing(guid);
    s.lowestPingMs = peer->GetLowestPing(guid);

    RakNetStatistics rns;
    if (!peer->GetStatistics(peer->GetSystemAddressFromGuid(guid), &rns)) {
      return s;
    }
    s.bytesSent = rns.runningTotal[ACTUAL_BYTES_SENT];
    s.bytesResent = rns.runningTotal[USER_MESSAGE_BYTES_RESENT];
    s.bytesReceived = rns.runningTotal[ACTUAL_BYTES_RECEIVED];
    for (int i = 0; i < NUMBER_OF_PRIORITIES; ++i) {
      s.messagesWaiting += rns.messageInSendBuffer[i];
    }
    s.messagesToResend = rns.messagesInResendBuffer;
    s.packetLoss = rns.packetlossTotal;
    s.limitedByCongestion = rns.isLimitedByCongestionControl;
    return s;
  }

  void CloseConnection(Networking::UserId userId) override
  {
    const auto guid = idManager->find(userId);
    if (guid == RakNetGUID(-1)) {
      throw std::runtime_error("User with id " + std::to_string(userId) +
                               " doesn't exist");
    }

    peer->CloseConnection(guid, true);
  }

private:
  const unsigned short maxConnections;
  const std::string password;
  std::unique_ptr<RakPeerInterface> peer;
  std::unique_ptr<SocketDescriptor> socket;
  std::unique_ptr<IdManager> idManager;

  std::chrono::time_point<std::chrono::steady_clock> lastMetricsUpdate;

  struct Metrics
  {
    std::shared_ptr<prometheus::Registry> registry;
    prometheus::Gauge<double&> connectedClientsGauge;
    prometheus::Histogram<double&> overallPingSecondsHistogram;
    prometheus::CustomFamily<prometheus::Gauge<double>>&
      pingPerSlotGaugeFamily;

    static constexpr std::chrono::seconds kUpdatePeriod{ 3 };

    static Metrics Init(std::shared_ptr<prometheus::Registry> registry)
    {
      return {
        .registry = registry,
        .connectedClientsGauge{
          registry,
          "skymp_server_connected_clients_count",
          "Count of currently conneted clients (as seen by ID manager)",
        },
        .overallPingSecondsHistogram{
          registry,
          "skymp_server_overall_ping_seconds",
          "Overview of all connected clients' ping. Converted to seconds to "
          "match Prometheus conventions",
          {},
          {
            0.025,
            0.050,
            0.075,
            0.100,
            0.125,
            0.150,
            0.175,
            0.200,
            0.250,
            0.300,
            0.400,
          },
        },
        .pingPerSlotGaugeFamily{ registry->Add<prometheus::Gauge<double>>(
          "skymp_server_ping_per_slot_seconds",
          "Last known ping for each server slot. Converted to seconds to "
          "match Prometheus conventions") },
      };
    }
  };
  Metrics metrics;
};
} // namespace

std::shared_ptr<Networking::IClient> Networking::CreateClient(
  const char* serverIp, unsigned short serverPort, int timeoutMs,
  const char* password, const char* localAddress)
{
  return std::make_shared<Client>(serverIp, serverPort, timeoutMs, password,
                                  localAddress);
}

std::shared_ptr<Networking::IServer> Networking::CreateServer(
  const char* listenAddress, unsigned short port,
  unsigned short maxConnections, const char* password,
  std::shared_ptr<prometheus::Registry> promRegistry)
{
  return std::make_shared<Server>(listenAddress, port, maxConnections,
                                  password, promRegistry);
}

void Networking::HandlePacketClientside(Networking::IClient::OnPacket onPacket,
                                        void* state, Packet* packet)
{
  const auto packetId = packet->data[0];
  const auto err = GetError(packetId);
  if (packetId >= Networking::MinPacketId) {
    onPacket(state, Networking::PacketType::Message, packet->data,
             packet->length, "");
  } else if (packetId == ID_CONNECTION_LOST ||
             packetId == ID_DISCONNECTION_NOTIFICATION) {
    // THORNSWOOD (Thornswood #6568): which end it was, for the client's log.
    onPacket(state, Networking::PacketType::ClientSideDisconnect, nullptr, 0,
             DescribeDisconnect(packetId, false));
  } else if (packetId == ID_CONNECTION_ATTEMPT_FAILED) {
    onPacket(state, Networking::PacketType::ClientSideConnectionFailed,
             nullptr, 0, "");
  } else if (packetId == ID_CONNECTION_REQUEST_ACCEPTED) {
    onPacket(state, Networking::PacketType::ClientSideConnectionAccepted,
             nullptr, 0, "");
  } else if (err[0]) {
    onPacket(state, Networking::PacketType::ClientSideConnectionDenied,
             nullptr, 0, err);
  }
}

const char* Networking::DescribeDisconnect(unsigned char packetId,
                                           bool serverside)
{
  if (packetId == ID_DISCONNECTION_NOTIFICATION) {
    return serverside ? "their game said goodbye"
                      : "the server closed the connection";
  }
  if (packetId == ID_CONNECTION_LOST) {
    return serverside
      ? "the connection was lost: their game stopped answering"
      : "the connection was lost: the server stopped answering";
  }
  return "";
}

void Networking::HandlePacketServerside(Networking::IServer::OnPacket onPacket,
                                        void* state, Packet* packet,
                                        IdManager& idManager)
{
  const auto packetId = packet->data[0];
  Networking::UserId userId;
  switch (packetId) {
    case ID_DISCONNECTION_NOTIFICATION:
    case ID_CONNECTION_LOST:
      userId = idManager.find(packet->guid);
      if (userId == Networking::InvalidUserId) {
        throw std::runtime_error(fmt::format(
          "Unexpected disconnection for system without userId (guid={})",
          packet->guid.g));
      }
      // THORNSWOOD (Thornswood #6568): said apart in the server's log.
      spdlog::info("user {} left: {}", userId,
                   DescribeDisconnect(packetId, true));
      onPacket(state, userId, Networking::PacketType::ServerSideUserDisconnect,
               nullptr, 0);
      idManager.freeId(userId);
      break;
    case ID_NEW_INCOMING_CONNECTION: {
      userId = idManager.allocateId(packet->guid);
      if (userId == Networking::InvalidUserId) {
        throw std::runtime_error("idManager is full");
      }

      std::array<char, 256> guidToStringDestination;
      packet->guid.ToString(guidToStringDestination.data(),
                            std::size(guidToStringDestination));
      std::string guid = guidToStringDestination.data();

      onPacket(state, userId, Networking::PacketType::ServerSideUserConnect,
               reinterpret_cast<PacketData>(guid.data()), guid.size());

      break;
    }
    default:
      userId = idManager.find(packet->guid);
      if (packetId >= Networking::MinPacketId) {
        onPacket(state, userId, Networking::PacketType::Message, packet->data,
                 packet->length);
      }
      break;
  }
}
