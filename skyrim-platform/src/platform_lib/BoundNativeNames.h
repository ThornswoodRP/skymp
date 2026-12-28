#pragma once
#include <cstring>
#include <map>
#include <string>
#include <vector>

// THORNSWOOD PATCH #7763. The first tick lists methods and static functions
// for every class while the input thread waits. Group the names at bind time
// so each request copies just its class. The hooks own the binding lock.
class BoundNativeNames
{
public:
  void Add(const std::string& className, const std::string& functionName)
  {
    byClass[className].push_back(functionName);
  }

  std::vector<std::string> Get(const std::string& className) const
  {
    auto it = byClass.find(className);
    if (it == byClass.end())
      return {};
    return it->second;
  }

private:
  struct ClassLess
  {
    bool operator()(const std::string& a, const std::string& b) const
    {
      return _stricmp(a.c_str(), b.c_str()) < 0;
    }
  };

  std::map<std::string, std::vector<std::string>, ClassLess> byClass;
};
