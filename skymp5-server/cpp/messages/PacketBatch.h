#pragma once
#include "MinPacketId.h"
#include "MsgType.h"
#include <cstddef>
#include <cstdint>
#include <vector>

// THORNSWOOD (Thornswood #9117). Several messages to one person in one send.
//
// In a crowd every move is relayed to everybody who can see the mover, and
// each relay was a send of its own. RakPeer::Send queues each one under
// RakNet's locks and copies it, 620 to 940 ns on one thread (Thornswood
// #9058's probe), so 110 people moving together cost about 92,000 sends a
// second and 400 about 1.2 million. MoveRelayBatch now puts the moves one
// pump sends one person into one send, and the client takes them apart.
//
// A batch is one packet:
//   [Networking::MinPacketId][MsgType::PacketBatch]
// then, for each message, its length in two bytes, low byte first, and its
// bytes exactly as they would be sent alone (their own packet id first). A
// client hands each message on as if it had come in its own packet
// (MpClientPlugin::Tick, BotClient::Tick), so nothing after the plugin knows
// a batch from single packets.
namespace PacketBatch {

constexpr size_t kHeaderBytes = 2;
constexpr size_t kLengthBytes = 2;
constexpr size_t kMaxPartBytes = 0xffff;

// The most bytes one batch holds. RakNet sends a message bigger than one of
// its datagrams in parts, and makes an unreliable message reliable to do it
// (ReliabilityLayer::Send: a lost part would lose the rest), so a batch of
// moves that may be lost must stay inside one datagram: 576 bytes, the
// smallest of RakNet's MTU steps (1492, 1200, 576), less 28 bytes of IP and
// UDP headers and up to 68 of RakNet's datagram and message headers. A
// message too big for this goes alone, as it did before.
constexpr size_t kMaxBytes = 480;

inline bool Is(const uint8_t* data, size_t length) noexcept
{
  return length >= kHeaderBytes && data[0] == Networking::MinPacketId &&
    data[1] == static_cast<uint8_t>(MsgType::PacketBatch);
}

// Calls fn(part, partLength) for each message of a batch, in order. A batch
// whose lengths do not add up to its size is malformed: then nothing is
// called and the result is false, as for a packet that is not a batch.
template <class Fn>
bool ForEach(const uint8_t* data, size_t length, Fn&& fn)
{
  if (!Is(data, length) || length == kHeaderBytes) {
    return false;
  }
  for (int pass = 0; pass < 2; ++pass) {
    size_t at = kHeaderBytes;
    while (at < length) {
      if (length - at < kLengthBytes) {
        return false;
      }
      const size_t n = static_cast<size_t>(data[at]) |
        (static_cast<size_t>(data[at + 1]) << 8);
      at += kLengthBytes;
      if (n == 0 || length - at < n) {
        return false;
      }
      if (pass == 1) {
        fn(data + at, n);
      }
      at += n;
    }
  }
  return true;
}

// Builds batches of messages for one person. Add the messages in the order
// they are to arrive; Add hands a batch to send(data, length) whenever the
// next message would not fit, and Finish hands the last one. A batch of one
// message is sent as that message alone.
class Writer
{
public:
  template <class Send>
  void Add(const uint8_t* part, size_t n, Send&& send)
  {
    if (n > kMaxPartBytes || kHeaderBytes + kLengthBytes + n > kMaxBytes) {
      Finish(send);
      send(part, n);
      return;
    }
    if (count > 0 && buffer.size() + kLengthBytes + n > kMaxBytes) {
      Finish(send);
    }
    if (count == 0) {
      buffer.clear();
      buffer.push_back(Networking::MinPacketId);
      buffer.push_back(static_cast<uint8_t>(MsgType::PacketBatch));
    }
    buffer.push_back(static_cast<uint8_t>(n & 0xff));
    buffer.push_back(static_cast<uint8_t>(n >> 8));
    buffer.insert(buffer.end(), part, part + n);
    ++count;
  }

  template <class Send>
  void Finish(Send&& send)
  {
    if (count == 1) {
      send(buffer.data() + kHeaderBytes + kLengthBytes,
           buffer.size() - kHeaderBytes - kLengthBytes);
    } else if (count > 1) {
      send(buffer.data(), buffer.size());
    }
    count = 0;
  }

private:
  std::vector<uint8_t> buffer;
  size_t count = 0;
};

}
