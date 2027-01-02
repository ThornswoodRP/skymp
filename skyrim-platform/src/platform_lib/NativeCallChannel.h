#pragma once
#include <atomic>
#include <exception>
#include <immintrin.h>
#include <memory>
#include <stdexcept>

// Thornswood #10724. OnUpdate runs the game end of this channel while the
// one plugin thread runs JavaScript. Each native call needs its result
// before that thread can issue another. Keep the VM call on the game
// thread. There is never a queue of requests to allocate or drain.
class NativeCallChannel
{
public:
  // The game thread starts a frame before it dispatches the plugin task.
  void Begin() { state.store(State::Ready, std::memory_order_release); }

  // Plugin thread only. The request and its arguments live until the game
  // returns the result. A release in each direction publishes those writes.
  template <class F>
  void Call(F work)
  {
    if (state.load(std::memory_order_acquire) != State::Ready) {
      throw std::logic_error("Native call outside the game update");
    }
    Request request{ [](void* arg) { (*static_cast<F*>(arg))(); },
                     std::addressof(work), {} };
    current = &request;
    Send(State::Posted);
    WaitForChange(State::Posted);
    if (request.error) {
      std::rethrow_exception(request.error);
    }
  }

  // Also finish a frame with no calls or a script error. This is the last
  // action of the plugin task, after the final Call has returned.
  void Finish() { Send(State::Finished); }

  void Serve()
  {
    while (WaitForChange(State::Ready) == State::Posted) {
      try {
        current->run(current->arg);
      } catch (...) {
        current->error = std::current_exception();
      }
      current = nullptr;
      Send(State::Ready);
    }
  }

private:
  enum class State : unsigned { Ready, Posted, Finished };

  struct Request
  {
    void (*run)(void*);
    void* arg;
    std::exception_ptr error;
  };
  Request* current = nullptr;
  std::atomic<State> state{ State::Finished };

  void Send(State next)
  {
    state.store(next, std::memory_order_release);
    state.notify_one();
  }

  State WaitForChange(State previous)
  {
    // Most VM calls return in a few microseconds. Give the other core a
    // short chance to answer without scheduling two thread wakes per call.
    // Park on the state for longer calls, idle frames or a busy processor.
    for (unsigned i = 0; i < 128; ++i) {
      auto next = state.load(std::memory_order_acquire);
      if (next != previous) {
        return next;
      }
      _mm_pause();
    }
    state.wait(previous, std::memory_order_acquire);
    return state.load(std::memory_order_acquire);
  }
};
