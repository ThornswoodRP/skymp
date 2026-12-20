#pragma once

// A hook handler written as an object with enter and leave (Thornswood
// #9057). It is told about an event after the game has finished it, on the
// script thread, so the game never waits for it; whatever it writes into the
// context changes nothing in the game. Its filter lives in HookCore, which
// the game threads read; this object is touched on the script thread only.
class Handler
{
public:
  explicit Handler(const Napi::Object& handler);

  std::optional<Napi::FunctionReference> enter, leave;
};
