#include "FileReadApi.h"
#include "BackgroundFileReads.h"
#include "ExceptionPrinter.h"
#include "ThreadPoolWrapper.h"

namespace {
// The pool is a member after the reads, so it is taken down first and waits
// for a read still on it before the reads it writes into go. One worker: the
// reads are small, and one at a time keeps them in the order they were asked.
struct Worker
{
  BackgroundFileReads reads{ [this](std::function<void()> task) {
    pool.Push(task);
  } };
  ThreadPoolWrapper pool{ 1 };
};
Worker g_worker;

// The callback of each read still out, by its id. Touched on the JS thread
// only: ReadFileInBackground adds, DeliverFinished takes away. Never freed,
// so no reference is let go after the JS engine at exit.
auto& g_callbacks =
  *new std::unordered_map<uint64_t, std::shared_ptr<Napi::FunctionReference>>;
}

Napi::Value FileReadApi::ReadFileInBackground(const Napi::CallbackInfo& info)
{
  auto path = NapiHelper::ExtractString(info[0], "path");
  if (path.empty()) {
    throw std::runtime_error("Expected 'path' to be a file's path, got ''");
  }
  auto callback = NapiHelper::ExtractFunction(info[1], "callback");

  auto ref =
    std::make_shared<Napi::FunctionReference>(Napi::Persistent(callback));
  g_callbacks[g_worker.reads.Ask(path)] = ref;
  return info.Env().Undefined();
}

void FileReadApi::DeliverFinished(Napi::Env env)
{
  for (auto& r : g_worker.reads.Take()) {
    auto it = g_callbacks.find(r.id);
    if (it == g_callbacks.end()) {
      continue;
    }
    auto ref = it->second;
    g_callbacks.erase(it);

    // One callback that throws is printed and does not keep the others, or
    // the tick event after them, from running.
    try {
      if (r.ok) {
        ref->Value().Call(env.Undefined(), { Napi::String::New(env, r.text) });
      } else {
        ref->Value().Call(
          env.Undefined(),
          { env.Undefined(), Napi::String::New(env, r.error) });
      }
    } catch (const std::exception& e) {
      ExceptionPrinter::Print(e);
    }
  }
}
