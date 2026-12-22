#include "PapyrusMath.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
constexpr double kMathPi = 3.14159265358979323846;
constexpr double kMathDegreesInRadian = 180.0 / kMathPi;

const VarValue& MathArgument(const std::vector<VarValue>& arguments, size_t i)
{
  if (i >= arguments.size()) {
    throw std::runtime_error("requires at least " + std::to_string(i + 1) +
                             " argument(s)");
  }
  return arguments[i];
}

double MathFloat(const std::vector<VarValue>& arguments, size_t i)
{
  return static_cast<double>(MathArgument(arguments, i));
}

// The bits of a Papyrus Int, unsigned as SKSE shifts and combines them.
uint32_t MathBits(const std::vector<VarValue>& arguments, size_t i)
{
  return static_cast<uint32_t>(static_cast<int>(MathArgument(arguments, i)));
}

VarValue MathFromBits(uint32_t bits)
{
  return VarValue(static_cast<int32_t>(bits));
}

// A number no Int holds is the lowest Int, which is what the processor's own
// conversion gives; the C++ cast is undefined for it.
VarValue MathToInt(double value)
{
  constexpr double kMin = std::numeric_limits<int32_t>::min();
  constexpr double kMax = std::numeric_limits<int32_t>::max();
  if (!(value >= kMin && value <= kMax)) {
    return VarValue(std::numeric_limits<int32_t>::min());
  }
  return VarValue(static_cast<int32_t>(value));
}
}

VarValue PapyrusMath::Abs(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::abs(MathFloat(arguments, 0)));
}

VarValue PapyrusMath::Sqrt(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::sqrt(MathFloat(arguments, 0)));
}

VarValue PapyrusMath::Pow(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::pow(MathFloat(arguments, 0), MathFloat(arguments, 1)));
}

VarValue PapyrusMath::Floor(VarValue, const std::vector<VarValue>& arguments)
{
  return MathToInt(std::floor(MathFloat(arguments, 0)));
}

VarValue PapyrusMath::Ceiling(VarValue, const std::vector<VarValue>& arguments)
{
  return MathToInt(std::ceil(MathFloat(arguments, 0)));
}

VarValue PapyrusMath::Sin(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::sin(MathFloat(arguments, 0) / kMathDegreesInRadian));
}

VarValue PapyrusMath::Cos(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::cos(MathFloat(arguments, 0) / kMathDegreesInRadian));
}

VarValue PapyrusMath::Tan(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::tan(MathFloat(arguments, 0) / kMathDegreesInRadian));
}

VarValue PapyrusMath::Asin(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::asin(MathFloat(arguments, 0)) * kMathDegreesInRadian);
}

VarValue PapyrusMath::Acos(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::acos(MathFloat(arguments, 0)) * kMathDegreesInRadian);
}

VarValue PapyrusMath::Atan(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::atan(MathFloat(arguments, 0)) * kMathDegreesInRadian);
}

VarValue PapyrusMath::DegreesToRadians(VarValue,
                                       const std::vector<VarValue>& arguments)
{
  return VarValue(MathFloat(arguments, 0) / kMathDegreesInRadian);
}

VarValue PapyrusMath::RadiansToDegrees(VarValue,
                                       const std::vector<VarValue>& arguments)
{
  return VarValue(MathFloat(arguments, 0) * kMathDegreesInRadian);
}

VarValue PapyrusMath::LeftShift(VarValue,
                                const std::vector<VarValue>& arguments)
{
  const uint32_t by = MathBits(arguments, 1);
  return MathFromBits(by >= 32 ? 0 : MathBits(arguments, 0) << by);
}

VarValue PapyrusMath::RightShift(VarValue,
                                 const std::vector<VarValue>& arguments)
{
  const uint32_t by = MathBits(arguments, 1);
  return MathFromBits(by >= 32 ? 0 : MathBits(arguments, 0) >> by);
}

VarValue PapyrusMath::LogicalAnd(VarValue,
                                 const std::vector<VarValue>& arguments)
{
  return MathFromBits(MathBits(arguments, 0) & MathBits(arguments, 1));
}

VarValue PapyrusMath::LogicalOr(VarValue,
                                const std::vector<VarValue>& arguments)
{
  return MathFromBits(MathBits(arguments, 0) | MathBits(arguments, 1));
}

VarValue PapyrusMath::LogicalXor(VarValue,
                                 const std::vector<VarValue>& arguments)
{
  return MathFromBits(MathBits(arguments, 0) ^ MathBits(arguments, 1));
}

VarValue PapyrusMath::LogicalNot(VarValue,
                                 const std::vector<VarValue>& arguments)
{
  return MathFromBits(~MathBits(arguments, 0));
}

VarValue PapyrusMath::Log(VarValue, const std::vector<VarValue>& arguments)
{
  return VarValue(std::log(MathFloat(arguments, 0)));
}

void PapyrusMath::Register(VirtualMachine& vm,
                           std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddStatic(vm, "abs", &PapyrusMath::Abs);
  AddStatic(vm, "sqrt", &PapyrusMath::Sqrt);
  AddStatic(vm, "pow", &PapyrusMath::Pow);
  AddStatic(vm, "Floor", &PapyrusMath::Floor);
  AddStatic(vm, "Ceiling", &PapyrusMath::Ceiling);
  AddStatic(vm, "sin", &PapyrusMath::Sin);
  AddStatic(vm, "cos", &PapyrusMath::Cos);
  AddStatic(vm, "tan", &PapyrusMath::Tan);
  AddStatic(vm, "asin", &PapyrusMath::Asin);
  AddStatic(vm, "acos", &PapyrusMath::Acos);
  AddStatic(vm, "atan", &PapyrusMath::Atan);
  AddStatic(vm, "DegreesToRadians", &PapyrusMath::DegreesToRadians);
  AddStatic(vm, "RadiansToDegrees", &PapyrusMath::RadiansToDegrees);
  AddStatic(vm, "LeftShift", &PapyrusMath::LeftShift);
  AddStatic(vm, "RightShift", &PapyrusMath::RightShift);
  AddStatic(vm, "LogicalAnd", &PapyrusMath::LogicalAnd);
  AddStatic(vm, "LogicalOr", &PapyrusMath::LogicalOr);
  AddStatic(vm, "LogicalXor", &PapyrusMath::LogicalXor);
  AddStatic(vm, "LogicalNot", &PapyrusMath::LogicalNot);
  AddStatic(vm, "Log", &PapyrusMath::Log);
}
