#pragma once
#include <map>
#include <mutex>
#include <string>
#include <variant>

// Values shared by hook scripts and the rest of the client (Thornswood #9057,
// from upstream SkyMP pull request 2677). A hook script runs on the thread
// the game sent the event on, so it cannot see the client's variables; the
// client writes what a hook needs to know here (sp.hooksStorage), and a hook
// script reads and writes it as hooksStorage. Every call takes the lock.
class HooksStorage
{
public:
  using Value = std::variant<std::monostate, bool, double, std::string>;

  static HooksStorage& GetSingleton();

  void Set(const std::string& key, Value value);
  Value Get(const std::string& key) const;
  bool Has(const std::string& key) const;
  void Erase(const std::string& key);
  void Clear();

  // In one step under the lock, since the client and a game thread may both
  // be counting the same key. Add: the number there (0 if none or not a
  // number) plus delta; the key goes at 0 or below. Returns the new number.
  double Add(const std::string& key, double delta);
  // Take: true and one less when a number above 0 is there (the key goes at
  // 0), true and the key gone when true is there, false otherwise.
  bool Take(const std::string& key);
  // Append: text added to the end of the string there (or put there). With
  // Pop, a hook script can hand the client lines it may not lose.
  void Append(const std::string& key, const std::string& text);
  // Pop: what is there, and the key gone, in one step.
  Value Pop(const std::string& key);

private:
  mutable std::mutex mtx;
  std::map<std::string, Value> data;
};
