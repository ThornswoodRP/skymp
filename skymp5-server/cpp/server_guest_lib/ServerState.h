#pragma once
#include "ActorsMap.h"
#include "Config.h"
#include <Networking.h>
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <simdjson.h>
#include <unordered_map>

class MpActor;

struct PacketHistoryElement
{
  size_t offset = 0;
  size_t length = 0;
  uint64_t timeMs = 0;
};

struct PacketHistory
{
  std::vector<uint8_t> buffer;
  std::deque<PacketHistoryElement> packets;
};

struct Playback
{
  PacketHistory history;
  std::chrono::time_point<std::chrono::steady_clock> startTime;
};

struct DeferredMessage
{
  std::vector<uint8_t> packetData;
  bool packetReliable = false;
  uint32_t actorIdExpected = 0;
};

struct UserInfo
{
  bool isDisconnecting = false;

  bool isPacketHistoryRecording = false;
  PacketHistory packetHistory;
  std::optional<std::chrono::time_point<std::chrono::steady_clock>>
    packetHistoryStartTime;

  std::vector<std::vector<DeferredMessage>> deferredChannels;

  std::string guid;

  // THORNSWOOD PATCH (Thornswood #6253). What this connection was told of
  // the references that came near it: CreateActor messages sent, and plugin
  // references left out because its own plugins already place them so
  // (MpObjectReference::IsAsThePluginsPlaceIt). mp.getConnectionStats
  // reports both.
  uint64_t createsSent = 0;
  uint64_t placedAsPluginsNotSent = 0;
};

class ServerState
{
public:
  ServerState() { userInfo.resize(kMaxPlayers); }

  std::vector<std::unique_ptr<UserInfo>> userInfo;
  Networking::UserId maxConnectedId = 0;
  ActorsMap actorsMap;
  Networking::UserId disconnectingUserId = Networking::InvalidUserId;

  std::map<Networking::UserId, Playback>
    activePlaybacks; // do not modify directly, use requestedPlaybacks
  std::map<Networking::UserId, Playback> requestedPlaybacks;

  void Connect(Networking::UserId userId, const std::string& guid);
  void Disconnect(Networking::UserId userId) noexcept;
  bool IsConnected(Networking::UserId userId) const;
  MpActor* ActorByUser(Networking::UserId userId);
  const std::string& UserGuid(Networking::UserId userId);
  Networking::UserId UserByActor(MpActor* actor);
  void EnsureUserExists(Networking::UserId userId);
};
