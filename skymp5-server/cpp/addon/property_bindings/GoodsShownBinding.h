#pragma once
#include "PropertyBinding.h"

// Thornswood #10249. Goods a container shows to one actor besides what it
// holds (MpObjectReference::SetGoodsShownTo). A write is { actor, entries },
// entries as mp.get(id, 'inventory') writes them, and replaces what that actor
// was shown; no entries show them nothing. The gamemode writes it while it
// answers the press, in onActivate. A read is [{ actor, entries }], one for
// each actor who is shown something. With registerOnly: true, even an empty
// view sends puts and takes to onGoodsMove instead of moving shared goods.
class GoodsShownBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "goodsShown"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
