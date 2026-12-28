#pragma once

#include "NapiHelper.h"

namespace InventoryApi {

Napi::Value GetExtraContainerChanges(const Napi::CallbackInfo& info);
Napi::Value GetContainer(const Napi::CallbackInfo& info);
Napi::Value SetInventory(const Napi::CallbackInfo& info);
Napi::Value RenameInventoryItems(const Napi::CallbackInfo& info);
Napi::Value RemoveInventoryItems(const Napi::CallbackInfo& info);
Napi::Value SetWornCharge(const Napi::CallbackInfo& info);
Napi::Value CreateMadePotion(const Napi::CallbackInfo& info);
Napi::Value CreateMadeEnchantment(const Napi::CallbackInfo& info);
// THORNSWOOD (Thornswood #9059): the player's favourites, read and set, so
// the server can keep them across logins. InventoryApi.cpp says how.
Napi::Value GetFavorites(const Napi::CallbackInfo& info);
Napi::Value SetFavorited(const Napi::CallbackInfo& info);

void Register(Napi::Env env, Napi::Object& exports);
}
