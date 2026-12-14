#pragma once
#include "NetworkingInterface.h"
#include <memory>
#include <utility>

namespace Networking {
class MockServer : public IServer
{
public:
  MockServer();

  std::pair<std::shared_ptr<IClient>, Networking::UserId> CreateClient();

  void Send(UserId targetUserId, PacketData data, size_t length,
            bool reliable) override;

  // Send takes a lock around the client's packet list (Thornswood #9058).
  bool IsSendThreadSafe() const override { return true; }

  void Tick(OnPacket onPacket, void* state) override;

  std::string GetIp(UserId userId) const override;

  ConnectionStats GetConnectionStats(UserId userId) const override;

  void CloseConnection(UserId userId) override;

private:
  struct Impl;
  std::shared_ptr<Impl> pImpl;
};
}
