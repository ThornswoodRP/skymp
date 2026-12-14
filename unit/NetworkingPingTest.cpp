// THORNSWOOD (Thornswood #9081). The server's ping for a connection follows
// the link for the whole session, not only its first seconds.
//
// The client here reaches the server through a small UDP relay that holds
// every datagram 10 ms each way for the first 3 s, then 60 ms each way, so the
// round trip goes from about 20 ms to about 120 ms while the connection stays
// up and quiet. Without occasional pings SLikeNet measured a connection only
// until its first answer, and the last ping read 21 ms for as long as anybody
// waited (measured against SLikeNet at the port's commit, 14 Dec 2026).
//
// Its own file, out of the unity build: the relay's socket headers have to
// come before anything that includes windows.h.
#ifdef _WIN32
// windows.h, which winsock2.h brings in, would otherwise make min and max
// macros, and Catch2's std::numeric_limits<...>::max() stops compiling.
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>
#include <prometheus/core.h>

#include "Networking.h"

namespace {
#ifdef _WIN32
using RelaySocket = SOCKET;
using RelayAddrLen = int;
constexpr RelaySocket kNoRelaySocket = INVALID_SOCKET;
void CloseRelaySocket(RelaySocket s)
{
  closesocket(s);
}
#else
using RelaySocket = int;
using RelayAddrLen = socklen_t;
constexpr RelaySocket kNoRelaySocket = -1;
void CloseRelaySocket(RelaySocket s)
{
  close(s);
}
#endif

using RelayClock = std::chrono::steady_clock;

sockaddr_in LoopbackAt(unsigned short port)
{
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return a;
}

// Forwards datagrams between one client and the server, each held for the
// one-way delay of the moment it arrived.
class SlowRelay
{
public:
  SlowRelay(unsigned short listenPort, unsigned short serverPort)
    : server(LoopbackAt(serverPort))
  {
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    REQUIRE(sock != kNoRelaySocket);
    const sockaddr_in me = LoopbackAt(listenPort);
    REQUIRE(bind(sock, reinterpret_cast<const sockaddr*>(&me), sizeof me) ==
            0);
    worker = std::thread([this] { Run(); });
  }

  ~SlowRelay()
  {
    stop = true;
    worker.join();
    CloseRelaySocket(sock);
  }

  std::atomic<int> oneWayMs{ 10 };

private:
  struct Held
  {
    RelayClock::time_point at;
    bool toServer = false;
    std::vector<char> data;
  };

  void Run()
  {
    std::deque<Held> held;
    char buf[2048];
    while (!stop) {
      fd_set readable;
      FD_ZERO(&readable);
      FD_SET(sock, &readable);
      timeval wait{ 0, 1000 };
      if (select(static_cast<int>(sock) + 1, &readable, nullptr, nullptr,
                 &wait) > 0) {
        sockaddr_in from{};
        RelayAddrLen fromLen = sizeof from;
        const auto n = recvfrom(sock, buf, sizeof buf, 0,
                                reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n > 0) {
          const bool fromServer = from.sin_port == server.sin_port;
          if (!fromServer) {
            client = from;
            haveClient = true;
          }
          held.push_back(
            { RelayClock::now() + std::chrono::milliseconds(oneWayMs.load()),
              !fromServer, std::vector<char>(buf, buf + n) });
        }
      }
      const auto now = RelayClock::now();
      while (!held.empty() && held.front().at <= now) {
        const Held& h = held.front();
        if (h.toServer || haveClient) {
          const sockaddr_in& to = h.toServer ? server : client;
          sendto(sock, h.data.data(), static_cast<int>(h.data.size()), 0,
                 reinterpret_cast<const sockaddr*>(&to), sizeof to);
        }
        held.pop_front();
      }
    }
  }

  RelaySocket sock = kNoRelaySocket;
  const sockaddr_in server;
  sockaddr_in client{};
  bool haveClient = false;
  std::atomic<bool> stop{ false };
  std::thread worker;
};

struct PingSeen
{
  bool connected = false;
  Networking::UserId user = 0;
};
}

TEST_CASE("The server keeps measuring a connection's ping", "[Networking]")
{
  constexpr unsigned short kServerPort = 7781;
  constexpr unsigned short kRelayPort = 7782;
  auto server =
    Networking::CreateServer("127.0.0.1", kServerPort, MAX_PLAYERS, "password",
                             std::make_shared<prometheus::Registry>());
  SlowRelay relay(kRelayPort, kServerPort);
  auto client =
    Networking::CreateClient("127.0.0.1", kRelayPort, 60000, "password");

  PingSeen seen;
  auto onServer = [](void* state, Networking::UserId userId,
                     Networking::PacketType type, Networking::PacketData,
                     size_t) {
    auto& s = *reinterpret_cast<PingSeen*>(state);
    if (type == Networking::PacketType::ServerSideUserConnect) {
      s.connected = true;
      s.user = userId;
    }
  };
  auto tick = [&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    server->Tick(onServer, &seen);
    client->Tick([](auto, auto, auto, auto, auto) {}, nullptr);
  };

  // Connected over the quick link, with its first pings answered.
  for (int i = 0; i < 300 && !(seen.connected && client->IsConnected()); ++i)
    tick();
  REQUIRE(seen.connected);
  REQUIRE(client->IsConnected());
  for (int i = 0; i < 150; ++i)
    tick();
  const int quick = server->GetConnectionStats(seen.user).lastPingMs;
  REQUIRE(quick >= 0);
  REQUIRE(quick < 90);

  // The link slows to about 120 ms a round trip; SLikeNet pings every 5 s.
  relay.oneWayMs = 60;
  int slow = quick;
  for (int i = 0; i < 1200 && slow < 90; ++i) {
    tick();
    slow = server->GetConnectionStats(seen.user).lastPingMs;
  }
  INFO("last ping on the quick link " << quick << " ms, on the slow link "
                                      << slow << " ms");
  REQUIRE(slow >= 90);
}
