#include "CustomPropertyBinding.h"
#include "NapiHelper.h"

namespace {
auto EnsurePropertyExists(const GamemodeApi::State& state,
                          const std::string& propertyName)
{
  auto it = state.createdProperties.find(propertyName);
  if (it == state.createdProperties.end()) {
    std::stringstream ss;
    ss << "Property '" << propertyName << "' doesn't exist";
    throw std::runtime_error(ss.str());
  }
  return it;
}

}

CustomPropertyBinding::CustomPropertyBinding(const std::string& propertyName_)
{
  this->propertyName = propertyName_;
  this->isPrivate =
    propertyName_.starts_with(MpObjectReference::GetPropertyPrefixPrivate());
  this->isPrivateIndexed = propertyName_.starts_with(
    MpObjectReference::GetPropertyPrefixPrivateIndexed());
}

std::string CustomPropertyBinding::GetPropertyName() const
{
  return propertyName;
}

Napi::Value CustomPropertyBinding::Get(Napi::Env env, ScampServer& scampServer,
                                       uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);

  if (isPrivate) {
    return NapiHelper::ParseJson(
      env, refr.GetDynamicFields().GetValueDump(propertyName));
  } else {
    auto it =
      EnsurePropertyExists(scampServer.GetGamemodeApiState(), propertyName);
    // THORNSWOOD PATCH (Thornswood #8157). A session property is never in
    // the change form.
    if (it->second.isSession) {
      return NapiHelper::ParseJson(
        env, refr.GetSessionPropertyValueDump(propertyName));
    }
    return NapiHelper::ParseJson(
      env, refr.GetDynamicFields().GetValueDump(propertyName));
  }
}

void CustomPropertyBinding::Set(Napi::Env env, ScampServer& scampServer,
                                uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);

  auto& state = scampServer.GetGamemodeApiState();

  auto newValueDump = NapiHelper::Stringify(env, newValue);

  if (isPrivate) {
    if (isPrivateIndexed) {
      refr.RegisterPrivateIndexedProperty(propertyName, newValueDump);
    } else {
      refr.SetPropertyValueDump(propertyName, newValueDump, false, false);
    }
    return;
  }
  auto it = EnsurePropertyExists(state, propertyName);
  if (it->second.isSession) {
    refr.SetSessionPropertyValueDump(propertyName, newValueDump,
                                     it->second.isVisibleByOwner,
                                     it->second.isVisibleByNeighbors);
    return;
  }
  refr.SetPropertyValueDump(propertyName, newValueDump,
                            it->second.isVisibleByOwner,
                            it->second.isVisibleByNeighbors);
}
