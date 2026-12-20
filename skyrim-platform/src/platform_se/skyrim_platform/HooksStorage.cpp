#include "HooksStorage.h"

HooksStorage& HooksStorage::GetSingleton()
{
  static HooksStorage instance;
  return instance;
}

void HooksStorage::Set(const std::string& key, Value value)
{
  std::lock_guard lock(mtx);
  if (std::holds_alternative<std::monostate>(value)) {
    data.erase(key);
    return;
  }
  data[key] = std::move(value);
}

HooksStorage::Value HooksStorage::Get(const std::string& key) const
{
  std::lock_guard lock(mtx);
  auto it = data.find(key);
  if (it == data.end()) {
    return std::monostate{};
  }
  return it->second;
}

bool HooksStorage::Has(const std::string& key) const
{
  std::lock_guard lock(mtx);
  return data.count(key) > 0;
}

void HooksStorage::Erase(const std::string& key)
{
  std::lock_guard lock(mtx);
  data.erase(key);
}

void HooksStorage::Clear()
{
  std::lock_guard lock(mtx);
  data.clear();
}

double HooksStorage::Add(const std::string& key, double delta)
{
  std::lock_guard lock(mtx);
  double n = 0;
  auto it = data.find(key);
  if (it != data.end() && std::holds_alternative<double>(it->second)) {
    n = std::get<double>(it->second);
  }
  n += delta;
  if (n <= 0) {
    data.erase(key);
  } else {
    data[key] = n;
  }
  return n;
}

bool HooksStorage::Take(const std::string& key)
{
  std::lock_guard lock(mtx);
  auto it = data.find(key);
  if (it == data.end()) {
    return false;
  }
  if (std::holds_alternative<bool>(it->second) && std::get<bool>(it->second)) {
    data.erase(it);
    return true;
  }
  if (std::holds_alternative<double>(it->second) &&
      std::get<double>(it->second) > 0) {
    double n = std::get<double>(it->second) - 1;
    if (n <= 0) {
      data.erase(it);
    } else {
      it->second = n;
    }
    return true;
  }
  return false;
}

void HooksStorage::Append(const std::string& key, const std::string& text)
{
  std::lock_guard lock(mtx);
  auto it = data.find(key);
  if (it != data.end() && std::holds_alternative<std::string>(it->second)) {
    std::get<std::string>(it->second) += text;
    return;
  }
  data[key] = text;
}

HooksStorage::Value HooksStorage::Pop(const std::string& key)
{
  std::lock_guard lock(mtx);
  auto it = data.find(key);
  if (it == data.end()) {
    return std::monostate{};
  }
  Value v = std::move(it->second);
  data.erase(it);
  return v;
}
