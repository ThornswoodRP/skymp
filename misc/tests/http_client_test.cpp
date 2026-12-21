// SkyrimPlatform's HttpClient (Thornswood #9073, upstream SkyMP 2214), against
// a real server on this machine: every request calls back once, on the
// thread that runs the queued callbacks; a request with no answer comes back
// with status 0 and the reason, for post as well as get; and options.timeout
// ends a request the server does not answer in time.
//
//     http-client-test
#include "HttpClient.h"

// As HttpClient.cpp builds it: the client's layout depends on it, and two
// layouts of one class in one program free the wrong memory.
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    } else {                                                                  \
      std::printf("PASS %s\n", #x);                                           \
    }                                                                         \
  } while (0)

namespace {
using Clock = std::chrono::steady_clock;

struct Answer
{
  HttpClient::HttpResult result;
  std::thread::id calledOn;
  int calls = 0;
  Clock::duration took{};
};

// Runs the queued callbacks on this thread until the answer came, or the
// limit passed. Nothing is answered except through ExecuteQueuedCallbacks.
void WaitFor(HttpClient& client, Answer& answer, Clock::time_point started,
             std::chrono::seconds limit)
{
  while (answer.calls == 0 && Clock::now() - started < limit) {
    client.ExecuteQueuedCallbacks(Napi::Env(nullptr));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  // Anything queued twice would show up here.
  for (int i = 0; i < 20; ++i) {
    client.ExecuteQueuedCallbacks(Napi::Env(nullptr));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  answer.took = Clock::now() - started;
}

HttpClient::OnComplete Into(Answer& answer)
{
  return [&answer](Napi::Env, HttpClient::HttpResult r) {
    answer.result = std::move(r);
    answer.calledOn = std::this_thread::get_id();
    ++answer.calls;
  };
}
}

int main()
{
  httplib::Server server;
  std::atomic<bool> stopping = false;
  server.Get("/ok", [](const httplib::Request&, httplib::Response& res) {
    res.set_content("ok", "text/plain");
  });
  server.Post("/ok", [](const httplib::Request& req, httplib::Response& res) {
    res.set_content("got " + req.body, "text/plain");
  });
  // Answers after three seconds, like a server that is busy.
  auto slow = [&](const httplib::Request&, httplib::Response& res) {
    for (int i = 0; i < 300 && !stopping; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    res.set_content("late", "text/plain");
  };
  server.Get("/slow", slow);
  server.Post("/slow", slow);

  const int port = server.bind_to_any_port("127.0.0.1");
  CHECK(port > 0);
  std::thread serverThread([&] { server.listen_after_bind(); });
  server.wait_until_ready();

  const std::string host = "http://127.0.0.1:" + std::to_string(port);
  const auto self = std::this_thread::get_id();
  HttpClient client;

  {
    Answer a;
    auto t0 = Clock::now();
    client.Get(host.data(), "/ok", {}, std::chrono::milliseconds(0), Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    CHECK(a.calls == 1);
    CHECK(a.calledOn == self);
    CHECK(a.result.status == 200);
    CHECK(std::string(a.result.body.begin(), a.result.body.end()) == "ok");
    CHECK(a.result.error.empty());
  }

  {
    Answer a;
    auto t0 = Clock::now();
    client.Post(host.data(), "/ok", "hello", "text/plain", {},
                std::chrono::milliseconds(0), Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    CHECK(a.calls == 1);
    CHECK(a.result.status == 200);
    CHECK(std::string(a.result.body.begin(), a.result.body.end()) ==
          "got hello");
    CHECK(a.result.error.empty());
  }

  // The server takes three seconds; the request allows 300 milliseconds.
  {
    Answer a;
    auto t0 = Clock::now();
    client.Get(host.data(), "/slow", {}, std::chrono::milliseconds(300),
               Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    std::printf("get /slow: status %d, error '%s', %lld ms\n", a.result.status,
                a.result.error.data(),
                static_cast<long long>(
                  std::chrono::duration_cast<std::chrono::milliseconds>(a.took)
                    .count()));
    CHECK(a.calls == 1);
    CHECK(a.result.status == 0);
    CHECK(!a.result.error.empty());
    CHECK(a.took < std::chrono::milliseconds(2500));
  }

  // The same for post, whose error was dropped: status 0 and nothing else.
  {
    Answer a;
    auto t0 = Clock::now();
    client.Post(host.data(), "/slow", "{}", "application/json", {},
                std::chrono::milliseconds(300), Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    std::printf("post /slow: status %d, error '%s', %lld ms\n",
                a.result.status, a.result.error.data(),
                static_cast<long long>(
                  std::chrono::duration_cast<std::chrono::milliseconds>(a.took)
                    .count()));
    CHECK(a.calls == 1);
    CHECK(a.result.status == 0);
    CHECK(!a.result.error.empty());
    CHECK(a.took < std::chrono::milliseconds(2500));
  }

  // A port that takes the connection and never answers (bound and listening,
  // nobody serving it): the case a watchdog's probe meets.
  {
    httplib::Server silent;
    const int silentPort = silent.bind_to_any_port("127.0.0.1");
    const std::string url = "http://127.0.0.1:" + std::to_string(silentPort);
    Answer a;
    auto t0 = Clock::now();
    client.Get(url.data(), "/online.json", {}, std::chrono::milliseconds(500),
               Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    std::printf("get from a port that never answers: status %d, error '%s', "
                "%lld ms\n",
                a.result.status, a.result.error.data(),
                static_cast<long long>(
                  std::chrono::duration_cast<std::chrono::milliseconds>(a.took)
                    .count()));
    CHECK(a.calls == 1);
    CHECK(a.result.status == 0);
    CHECK(!a.result.error.empty());
    CHECK(a.took < std::chrono::milliseconds(2500));
  }

  // A port nobody listens on: refused at once, with the reason, for post too.
  {
    int closedPort = 0;
    {
      httplib::Server closed;
      closedPort = closed.bind_to_any_port("127.0.0.1");
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(closedPort);
    Answer a;
    auto t0 = Clock::now();
    client.Post(url.data(), "/ok", "x", "text/plain", {},
                std::chrono::milliseconds(1000), Into(a));
    WaitFor(client, a, t0, std::chrono::seconds(10));
    std::printf("post to a closed port: status %d, error '%s'\n",
                a.result.status, a.result.error.data());
    CHECK(a.calls == 1);
    CHECK(a.result.status == 0);
    CHECK(!a.result.error.empty());
  }

  stopping = true;
  server.stop();
  serverThread.join();

  std::printf("%s (%d failed)\n", failed ? "FAILED" : "PASSED", failed);
  return failed ? 1 : 0;
}
