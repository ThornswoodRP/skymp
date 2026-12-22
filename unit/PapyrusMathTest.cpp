#include <catch2/catch_all.hpp>

#include "papyrus-vm/Reader.h"
#include "script_classes/PapyrusMath.h"
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>

using Catch::Matchers::WithinAbs;

namespace {
// A script machine holding the game's Math script, whose natives are the
// ones under test.
struct MathMachine
{
  MathMachine()
    : vm(
        Reader({ (std::filesystem::path(TEST_PEX_DIR) / "math.pex").string() })
          .GetSourceStructures())
  {
    math.Register(vm, nullptr);
  }

  VarValue Call(const char* name, std::vector<VarValue> arguments)
  {
    return vm.CallStatic("Math", name, arguments);
  }

  double Float(const char* name, std::vector<VarValue> arguments)
  {
    auto result = Call(name, arguments);
    REQUIRE(result.GetType() == VarValue::kType_Float);
    return static_cast<double>(result);
  }

  int32_t Int(const char* name, std::vector<VarValue> arguments)
  {
    auto result = Call(name, arguments);
    REQUIRE(result.GetType() == VarValue::kType_Integer);
    return static_cast<int32_t>(static_cast<int>(result));
  }

  PapyrusMath math;
  VirtualMachine vm;
};
}

TEST_CASE("Every native of the game's Math script is on the server",
          "[Papyrus][Math]")
{
  MathMachine m;
  auto pex = m.vm.GetPexByName("Math").fn();
  size_t natives = 0;
  for (auto& state : pex->objectTable[0].states) {
    for (auto& function : state.functions) {
      if (!function.function.IsNative()) {
        continue;
      }
      ++natives;
      INFO(function.name);
      CHECK(m.vm.GetFunctionImplementation(
        "Math", CIString(function.name.begin(), function.name.end()), true));
    }
  }
  REQUIRE(natives == 20);
}

TEST_CASE("Math's numbers", "[Papyrus][Math]")
{
  MathMachine m;
  CHECK(m.Float("Abs", { VarValue(-2.5) }) == 2.5);
  CHECK(m.Float("Abs", { VarValue(int32_t(-3)) }) == 3.0);
  CHECK(m.Float("Sqrt", { VarValue(9.0) }) == 3.0);
  CHECK(m.Float("Pow", { VarValue(2.0), VarValue(10.0) }) == 1024.0);
  CHECK_THAT(m.Float("Log", { VarValue(2.718281828459045) }),
             WithinAbs(1.0, 1e-9));

  CHECK(m.Int("Floor", { VarValue(-1.5) }) == -2);
  CHECK(m.Int("Floor", { VarValue(1.5) }) == 1);
  CHECK(m.Int("Ceiling", { VarValue(-1.5) }) == -1);
  CHECK(m.Int("Ceiling", { VarValue(1.5) }) == 2);
  CHECK(m.Int("Floor", { VarValue(1e20) }) ==
        std::numeric_limits<int32_t>::min());
}

TEST_CASE("Math's angles are in degrees", "[Papyrus][Math]")
{
  MathMachine m;
  CHECK_THAT(m.Float("Sin", { VarValue(30.0) }), WithinAbs(0.5, 1e-9));
  CHECK_THAT(m.Float("Cos", { VarValue(60.0) }), WithinAbs(0.5, 1e-9));
  CHECK_THAT(m.Float("Tan", { VarValue(45.0) }), WithinAbs(1.0, 1e-9));
  CHECK_THAT(m.Float("Asin", { VarValue(0.5) }), WithinAbs(30.0, 1e-9));
  CHECK_THAT(m.Float("Acos", { VarValue(0.5) }), WithinAbs(60.0, 1e-9));
  CHECK_THAT(m.Float("Atan", { VarValue(1.0) }), WithinAbs(45.0, 1e-9));
  CHECK_THAT(m.Float("DegreesToRadians", { VarValue(180.0) }),
             WithinAbs(3.141592653589793, 1e-9));
  CHECK_THAT(m.Float("RadiansToDegrees", { VarValue(3.141592653589793) }),
             WithinAbs(180.0, 1e-9));
}

TEST_CASE("Math's bits are SKSE's, unsigned", "[Papyrus][Math]")
{
  MathMachine m;
  auto i = [](int32_t value) { return VarValue(value); };
  CHECK(m.Int("LeftShift", { i(1), i(4) }) == 16);
  CHECK(m.Int("LeftShift", { i(1), i(31) }) ==
        std::numeric_limits<int32_t>::min());
  CHECK(m.Int("LeftShift", { i(1), i(32) }) == 0);
  CHECK(m.Int("RightShift", { i(-1), i(28) }) == 15);
  CHECK(m.Int("RightShift", { i(-1), i(32) }) == 0);
  CHECK(m.Int("LogicalAnd", { i(12), i(10) }) == 8);
  CHECK(m.Int("LogicalOr", { i(12), i(10) }) == 14);
  CHECK(m.Int("LogicalXor", { i(12), i(10) }) == 6);
  CHECK(m.Int("LogicalNot", { i(0) }) == -1);
}
