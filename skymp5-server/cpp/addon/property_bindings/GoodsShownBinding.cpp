#include "GoodsShownBinding.h"
#include "NapiHelper.h"
#include <fmt/format.h>
#include <stdexcept>

Napi::Value GoodsShownBinding::Get(Napi::Env env, ScampServer& scampServer,
                                   uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();
  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  auto res = nlohmann::json::array();
  for (const auto& [actorId, view] : refr.GetGoodsShown()) {
    auto one = view.goods.ToJson();
    one["actor"] = actorId;
    if (view.registerOnly) {
      one["registerOnly"] = true;
    }
    res.push_back(std::move(one));
  }
  return NapiHelper::ParseJson(env, res);
}

void GoodsShownBinding::Set(Napi::Env env, ScampServer& scampServer,
                            uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();
  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  if (refr.GetBaseType() != "CONT") {
    throw std::runtime_error(fmt::format(
      "goodsShown: {:#x} is a {}, not a CONT", formId, refr.GetBaseType()));
  }
  auto value = NapiHelper::ExtractObject(newValue, "goodsShown");
  const auto actorId =
    NapiHelper::ExtractUInt32(value.Get("actor"), "goodsShown.actor");
  partOne->worldState.GetFormAt<MpActor>(actorId); // throws when it is none
  const auto j = nlohmann::json::parse(NapiHelper::Stringify(env, newValue));
  refr.SetGoodsShownTo(actorId, Inventory::FromGamemodeJson(j),
                       j.value("registerOnly", false));
}
