#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <unordered_map>

// Owner-thread runtime values. Plugin records remain immutable.
class EquipmentBaseOverrides
{
public:
  using Values = std::unordered_map<uint32_t, float>;
  void Replace(Values weapons, Values ammo = {})
  {
    Validate(weapons, 32767.f);
    Validate(ammo, 32767.f);
    weaponDamage.swap(weapons);
    ammoDamage.swap(ammo);
  }
  std::optional<float> WeaponDamage(uint32_t id) const { return Find(weaponDamage, id); }
  std::optional<float> AmmoDamage(uint32_t id) const { return Find(ammoDamage, id); }
  bool HasAmmoOverrides() const { return !ammoDamage.empty(); }
private:
  static void Validate(const Values& values, float maximum)
  {
    for (const auto& [id, value] : values) {
      if (!id || id >= 0xff000000 || !std::isfinite(value) || value < 0.f ||
          value > maximum || std::floor(value) != value)
        throw std::runtime_error("Invalid equipment base override");
    }
  }
  static std::optional<float> Find(const Values& values, uint32_t id)
  {
    const auto it = values.find(id);
    return it == values.end() ? std::nullopt : std::optional<float>(it->second);
  }
  Values weaponDamage, ammoDamage;
};
