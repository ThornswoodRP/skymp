#include "HttpClient.h"
#include "TaskQueue.h"
#include "ThreadPoolWrapper.h"
#include <filesystem>

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>

namespace {
inline httplib::Headers CastHeaders(const HttpClient::Headers& headers)
{
  httplib::Headers res;
  for (auto& p : headers) {
    res.insert(p);
  }
  return res;
}
}

struct HttpClient::Impl
{
  Impl()
    : pool(3)
  {
  }

  Viet::TaskQueue<Napi::Env> q;
  ThreadPoolWrapper pool;
};

HttpClient::HttpClient()
{
  pImpl.reset(new Impl);
}

void HttpClient::ExecuteQueuedCallbacks(Napi::Env env)
{
  pImpl->q.Update(env);
}

namespace {
// Thornswood #9073 (upstream SkyMP 2214): a request that got no answer gave
// status 0 and an empty body with nothing saying why. Post dropped the error
// httplib gave (Get kept it), no request could set a timeout, so a slow
// server held it for cpp-httplib's 300 seconds, and a request that threw on
// its worker never called back at all, because the pool keeps the exception
// in a future nobody reads. Now every request calls back once: with the
// answer, or with status 0 and the reason (httplib's error, such as Read or
// ConnectionTimeout, or the exception's message).
void ApplyTimeout(httplib::Client& cl, std::chrono::milliseconds timeout)
{
  if (timeout.count() <= 0) {
    return;
  }
  cl.set_connection_timeout(timeout);
  cl.set_read_timeout(timeout);
  cl.set_write_timeout(timeout);
}

template <class Request>
void Run(const std::shared_ptr<Viet::TaskQueue<Napi::Env>>& q,
         Request&& request, HttpClient::OnComplete callback)
{
  HttpClient::HttpResult result;
  try {
    httplib::Result res = request();
    if (res) {
      result.body.assign(res->body.begin(), res->body.end());
      result.status = res->status;
    } else {
      result.error = to_string(res.error());
    }
  } catch (const std::exception& e) {
    result.error = e.what();
  } catch (...) {
    result.error = "unknown exception";
  }
  if (result.status == 0 && result.error.empty()) {
    result.error = "no answer";
  }
  q->AddTask([callback, result](Napi::Env env) { callback(env, result); });
}
}

void HttpClient::Get(const char* host, const char* path,
                     const Headers& headers, std::chrono::milliseconds timeout,
                     OnComplete callback)
{
  if (path[0] && path[0] != '/') {
    throw std::runtime_error("HTTP paths must start with '/'");
  }

  std::string path_ = path;
  auto cl = std::make_shared<httplib::Client>(host);
  ApplyTimeout(*cl, timeout);

  auto q = std::shared_ptr<Viet::TaskQueue<Napi::Env>>(pImpl, &pImpl->q);
  pImpl->pool.Push([cl, path_, headers, callback, q] {
    Run(
      q, [&] { return cl->Get(path_.data(), CastHeaders(headers)); },
      callback);
  });
}

void HttpClient::Post(const char* host, const char* path, const char* body,
                      const char* contentType, const Headers& headers,
                      std::chrono::milliseconds timeout, OnComplete callback)
{
  if (path[0] && path[0] != '/') {
    throw std::runtime_error("HTTP paths must start with '/'");
  }

  std::string path_ = path;
  std::string body_ = body;
  std::string contentType_ = contentType;
  auto cl = std::make_shared<httplib::Client>(host);
  ApplyTimeout(*cl, timeout);

  auto q = std::shared_ptr<Viet::TaskQueue<Napi::Env>>(pImpl, &pImpl->q);
  pImpl->pool.Push([cl, path_, body_, contentType_, headers, callback, q] {
    Run(
      q,
      [&] {
        return cl->Post(path_.data(), CastHeaders(headers), body_.data(),
                        body_.size(), contentType_.data());
      },
      callback);
  });
}
