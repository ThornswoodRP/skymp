// Thornswood #9061. Builds FunctionsDumpScripts.h with a made-up handful of
// bound functions and scripts, checks what it reports, and prints the dump for
// test_functions_dump_native.js to run the real typings builder on. The
// functions and scripts are the test's own; no game is read here.
#include "FunctionsDumpScripts.h"

#include <iostream>
#include <type_traits>

namespace {
int failed = 0;
void Check(const char* what, bool ok)
{
  if (!ok) {
    std::cerr << "FAIL " << what << "\n";
    ++failed;
  }
}

// Writes the format's own Serialize functions out as JSON.
class Json
{
public:
  template <class T>
  Json& Serialize(const char* key, const T& value)
  {
    if constexpr (IsOptional<T>::value) {
      return value ? Serialize(key, *value) : *this;
    } else {
      text += (text.empty() ? "" : ",") + Quote(key) + ":" + Value(value);
      return *this;
    }
  }
  std::string Done() const { return "{" + text + "}"; }

private:
  template <class T>
  struct IsOptional : std::false_type
  {
  };
  template <class T>
  struct IsOptional<std::optional<T>> : std::true_type
  {
  };

  static std::string Quote(const std::string& s) { return "\"" + s + "\""; }
  static std::string Value(const std::string& s) { return Quote(s); }
  static std::string Value(bool b) { return b ? "true" : "false"; }
  static std::string Value(uint32_t n) { return std::to_string(n); }
  template <class T>
  static std::string Value(const std::vector<T>& list)
  {
    std::string out;
    for (const auto& item : list)
      out += (out.empty() ? "" : ",") + Value(item);
    return "[" + out + "]";
  }
  template <class T>
  static std::string Value(const std::map<std::string, T>& map)
  {
    std::string out;
    for (const auto& [key, item] : map)
      out += (out.empty() ? "" : ",") + Quote(key) + ":" + Value(item);
    return "{" + out + "}";
  }
  template <class T>
  static std::string Value(const T& object)
  {
    Json json;
    const_cast<T&>(object).Serialize(json);
    return json.Done();
  }

  std::string text;
};

FunctionsDumpFormat::ValueType Type(const char* raw, const char* object = "")
{
  FunctionsDumpFormat::ValueType type;
  type.rawType = raw;
  if (*object)
    type.objectTypeName = object;
  return type;
}

FunctionsDumpFormat::Function Function(
  const char* name, FunctionsDumpFormat::ValueType returns,
  std::vector<FunctionsDumpFormat::ValueType> arguments)
{
  FunctionsDumpFormat::Function function;
  function.name = name;
  function.returnType = returns;
  for (size_t i = 0; i < arguments.size(); ++i)
    function.arguments.push_back(
      { "param" + std::to_string(i + 1), arguments[i] });
  return function;
}
}

int main()
{
  using namespace FunctionsDumpScripts;

  // As the game binds them: no parents, no names, one spelling per caller.
  FunctionsDumpFormat::Root root;
  root.types["Form"].memberFunctions = { Function("GetFormID", Type("Int"),
                                                  {}) };
  root.types["Actor"].memberFunctions = {
    Function("GetVoice", Type("Object", "VoiceType"), {}),
    Function("Fire", Type("None"),
             { Type("Object", "weapon"), Type("Object", "Projectile") }),
    Function("NotInScript", Type("None"), { Type("Int") })
  };
  root.types["WEAPON"].memberFunctions = { Function("GetReach", Type("Float"),
                                                    {}) };
  root.types["Flora"];
  root.types["ModEvent"].globalFunctions = { Function(
    "Create", Type("Int"), { Type("String") }) };
  root.types["Lost"].globalFunctions = { Function("Call", Type("None"), {}) };

  const std::map<std::string, Script> scripts = {
    { "form", { "", { { "getformid", "Int", {} } } } },
    { "objectreference", { "form", {} } },
    { "actor",
      { "ObjectReference",
        { { "GetVoice", "VoiceType", {} },
          { "Fire",
            "None",
            { { "akWeapon", "Weapon" }, { "akShot", "Projectile" } } } } } },
    { "weapon", { "Form", { { "GetReach", "Float", {} } } } },
    { "voicetype", { "Form", {} } },
    { "projectile", { "Form", {} } },
    { "flora", { "Activator", {} } },
    { "activator", { "Form", {} } },
    { "modevent",
      { "", { { "Create", "Int", { { "eventName", "String" } } } } } }
  };
  std::map<std::string, int> asked;
  const Report report = Complete(
    root, [&](const std::string& name) -> std::optional<Script> {
      ++asked[Lower(name)];
      const auto it = scripts.find(Lower(name));
      return it == scripts.end() ? std::nullopt : std::optional(it->second);
    });

  Check("every script the classes lead to is read, once each",
        report.scriptsRead == scripts.size() &&
          std::all_of(asked.begin(), asked.end(),
                      [](const auto& one) { return one.second == 1; }));
  Check("a class with no script is said, and still listed",
        report.withoutScript == std::vector<std::string>{ "Lost" } &&
          root.types.count("Lost") && !root.types["Lost"].parent);
  Check("a function its script lacks is said, and still listed",
        report.undeclared == std::vector<std::string>{ "Actor.NotInScript" } &&
          root.types["Actor"].memberFunctions.size() == 3);
  Check("a parent is a class of its own, by the spelling it is listed under",
        root.types["Actor"].parent == "ObjectReference" &&
          root.types["ObjectReference"].parent == "Form");
  Check("one class goes by one spelling",
        root.types.count("WEAPON") && !root.types.count("weapon") &&
          root.types["Actor"].memberFunctions[1].arguments[0].type
              .objectTypeName == "WEAPON");
  Check("no folder of the machine is written",
        ModuleFileName("D:\\Games\\Somebody\\SkyrimSE.exe") ==
            "SkyrimSE.exe" &&
          ModuleFileName("SkyrimSE.exe") == "SkyrimSE.exe" &&
          ModuleFileName("").empty());

  Json json;
  root.Serialize(json);
  std::cout << json.Done() << "\n";
  return failed ? 1 : 0;
}
