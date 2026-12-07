#pragma once
#include "concepts/Concepts.h"
#include <cmath>
#include <fmt/format.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

class JsonInputArchive
{
public:
  explicit JsonInputArchive(const nlohmann::json& json)
    : j(json)
  {
  }

  template <IntegralConstant T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    // Compile time constant. Do nothing
    // Maybe worth adding equality check
    return *this;
  }

  template <StringLike T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    value = j.at(key).get<std::string>();
    return *this;
  }

  // Specialization for std::array
  template <typename T, std::size_t N>
  JsonInputArchive& Serialize(const char* key, std::array<T, N>& value)
  {
    const auto& arr = j.at(key);
    if (arr.size() != N) {
      throw std::runtime_error(
        "JSON array size does not match std::array size.");
    }

    nlohmann::json childArchiveInput = nlohmann::json::object();
    for (size_t i = 0; i < N; ++i) {
      childArchiveInput["element"] = arr.at(i);
      JsonInputArchive childArchive(childArchiveInput);
      childArchive.Serialize("element", value[i]);
    }
    return *this;
  }

  template <ContainerLike T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    value.clear();

    const auto& arr = j.at(key);
    // nlohmann iterates a number or a string as a list of that one value,
    // and an object as its values, so only an array is read as a list.
    if (!arr.is_array()) {
      throw std::runtime_error(
        fmt::format("{} is {}, not a list", key, arr.dump()));
    }
    nlohmann::json childArchiveInput = nlohmann::json::object();
    for (auto& elementJson : arr) {
      typename T::value_type element;
      childArchiveInput["element"] = elementJson;
      JsonInputArchive childArchive(childArchiveInput);
      childArchive.Serialize("element", element);
      value.insert(value.end(), element);
    }
    return *this;
  }

  template <Optional T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    auto it = j.find(key);
    if (it != j.end() && !it->is_null()) {
      typename T::value_type actualValue;
      Serialize(key, actualValue);
      value = actualValue;
    } else {
      value = std::nullopt;
    }
    return *this;
  }

  // THORNSWOOD PATCH (Thornswood #5819). A number is read only into a field
  // that holds it as it is: an integer field takes a whole number in its
  // range, a float field a number in its range, a bool true or false.
  // Anything else throws, and the field is left as it was. nlohmann's own
  // get<T>() is a static_cast, so an inventory count of 4294967300 was read
  // as 4, -1 as 4294967295 and 2.5 as 2, and the pack was written with it.
  template <Arithmetic T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    value = ReadNumber<T>(key, j.at(key));
    return *this;
  }

  template <typename... Types>
  JsonInputArchive& Serialize(const char* key, std::variant<Types...>& value)
  {
    const auto& jsonValue = j.at(key);

    // Helper lambda to attempt deserialization for a specific type
    auto tryDeserialize = [&](auto typeTag) -> bool {
      using SelectedType = decltype(typeTag);

      nlohmann::json childArchiveInput = nlohmann::json::object();
      childArchiveInput["candidate"] = jsonValue;
      SelectedType deserializedValue;
      JsonInputArchive childArchive(childArchiveInput);

      bool deserializationSuccessful = false;
      try {
        childArchive.Serialize("candidate", deserializedValue);
        deserializationSuccessful = true;
      } catch (const std::exception&) {
        deserializationSuccessful = false;
      }

      if (deserializationSuccessful) {
        value = std::move(deserializedValue);
      }

      return deserializationSuccessful;
    };

    // Iterate through the variant types and attempt deserialization
    bool success = false;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      ((success = success ||
          tryDeserialize(std::declval<typename std::variant_alternative<
                           Is, std::variant<Types...>>::type>())),
       ...);
    }(std::make_index_sequence<sizeof...(Types)>{});

    if (!success) {
      throw std::runtime_error(
        "Unable to deserialize JSON into any variant type");
    }

    return *this;
  }

  template <typename K, typename V>
  JsonInputArchive& Serialize(const char* key, std::map<K, V>& value)
  {
    value.clear();
    const auto& obj = j.at(key);
    for (auto it = obj.begin(); it != obj.end(); ++it) {
      K k = it.key();
      V v;
      nlohmann::json childArchiveInput = nlohmann::json::object();
      childArchiveInput["element"] = it.value();
      JsonInputArchive childArchive(childArchiveInput);
      childArchive.Serialize("element", v);
      value.emplace(k, std::move(v));
    }
    return *this;
  }

  template <NoneOfTheAbove T>
  JsonInputArchive& Serialize(const char* key, T& value)
  {
    const auto& obj = j.at(key);
    JsonInputArchive childArchive(obj);
    value.Serialize(childArchive);
    return *this;
  }

private:
  [[noreturn]] static void Refuse(const char* key, const nlohmann::json& value,
                                  const std::string& wanted)
  {
    throw std::runtime_error(
      fmt::format("{} is {}, outside the range its field holds: {}", key,
                  value.dump(), wanted));
  }

  template <Arithmetic T>
  static T ReadNumber(const char* key, const nlohmann::json& value)
  {
    if constexpr (std::is_same_v<T, bool>) {
      if (!value.is_boolean()) {
        Refuse(key, value, "true or false");
      }
      return value.get<bool>();
    } else if constexpr (std::is_integral_v<T>) {
      if (value.is_number_unsigned()) {
        const auto n = value.get<uint64_t>();
        if (std::in_range<T>(n)) {
          return static_cast<T>(n);
        }
      } else if (value.is_number_integer()) {
        const auto n = value.get<int64_t>();
        if (std::in_range<T>(n)) {
          return static_cast<T>(n);
        }
      } else if (value.is_number_float()) {
        // A whole number written as a float (4.0, or 1e3). 2 to the power
        // of T's digits is the first whole number past T's maximum and a
        // double holds it exactly, so neither bound is rounded.
        const auto n = value.get<double>();
        const double past = std::ldexp(1.0, std::numeric_limits<T>::digits);
        const double lowest = std::is_signed_v<T> ? -past : 0.0;
        if (std::isfinite(n) && std::trunc(n) == n && n >= lowest &&
            n < past) {
          return static_cast<T>(n);
        }
      }
      Refuse(key, value,
             fmt::format("a whole number from {} to {}",
                         +std::numeric_limits<T>::min(),
                         +std::numeric_limits<T>::max()));
    } else {
      if (value.is_number()) {
        const auto n = value.get<double>();
        if (std::isfinite(n) && std::abs(n) <= std::numeric_limits<T>::max()) {
          return static_cast<T>(n);
        }
      }
      Refuse(key, value,
             fmt::format("a number from {} to {}",
                         std::numeric_limits<T>::lowest(),
                         std::numeric_limits<T>::max()));
    }
  }

  const nlohmann::json& j;
};
