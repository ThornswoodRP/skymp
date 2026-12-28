#include "MagicApi.h"
#include "CallNativeApi.h"
#include "CastDurations.h"
#include "JsUtils.h"
#include "SkyrimPlatform.h"
#include "SpellAim.h"

#include "Magic/AnimationGraphMasterBehaviourDescriptor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

namespace {
constexpr auto kCastSourceCount =
  static_cast<size_t>(RE::MagicSystem::CastingSource::kInstant) + 1;
std::array<std::atomic<uint32_t>, kCastSourceCount> g_playerConcentration{};
}

namespace skymp::magic::details {

AnimationGraphMasterBehaviourDescriptor::AnimationVariables
GetAnimationVariablesFromJSArg(const Napi::Object& argObj)
{
  using AnimVarInitializer =
    AnimationGraphMasterBehaviourDescriptor::AnimationVariables::InitData;

  auto booleanVarsValue = NapiHelper::ExtractUInt8Array(
    argObj.Get("booleans"), "animationVariables.booleans");

  const auto booleanVars =
    AnimVarInitializer{ static_cast<uint8_t*>(booleanVarsValue.Data()),
                        booleanVarsValue.ByteLength() };

  auto floatsVarsValue = NapiHelper::ExtractUInt8Array(
    argObj.Get("floats"), "animationVariables.floats");

  const auto floatsVars =
    AnimVarInitializer{ static_cast<uint8_t*>(floatsVarsValue.Data()),
                        floatsVarsValue.ByteLength() };

  auto integersVarsValue = NapiHelper::ExtractUInt8Array(
    argObj.Get("integers"), "animationVariables.integers");

  const auto integersVars =
    AnimVarInitializer{ static_cast<uint8_t*>(integersVarsValue.Data()),
                        integersVarsValue.ByteLength() };

  const auto variables =
    AnimationGraphMasterBehaviourDescriptor::AnimationVariables{
      booleanVars, floatsVars, integersVars
    };

  return variables;
}

} // namespace skymp::magic::details

Napi::Value MagicApi::CastSpellImmediate(const Napi::CallbackInfo& info)
{
  const auto actorFormId =
    NapiHelper::ExtractUInt32(info[0], "actorCasterFormId");

  const auto castingSource = static_cast<RE::MagicSystem::CastingSource>(
    NapiHelper::ExtractInt32(info[1], "castingSource"));

  const auto spellFormId = NapiHelper::ExtractUInt32(info[2], "formIdSpell");

  const auto magicTargetFormId =
    NapiHelper::ExtractUInt32(info[3], "formIdTarget");

  const auto aimAngle = NapiHelper::ExtractFloat(info[4], "aimAngle");
  const auto aimHeading = NapiHelper::ExtractFloat(info[5], "aimHeading");
  const RE::Projectile::ProjectileRot projectileAngles{ aimAngle, aimHeading };

  // THORNSWOOD PATCH (Thornswood #2848): how many times their usual time the
  // effects of this cast hold on this machine, the server's answer for it.
  // Left out, the game's own.
  const float durationMult = info.Length() > 7 && info[7].IsNumber()
    ? NapiHelper::ExtractFloat(info[7], "durationMult")
    : 1.f;

  g_nativeCallRequirements.gameThrQ->AddTask(
    [spellFormId, actorFormId, castingSource, magicTargetFormId,
     projectileAngles, durationMult,

     animVars = skymp::magic::details::GetAnimationVariablesFromJSArg(
       NapiHelper::ExtractObject(info[6], "animationVariables"))](Viet::Void) {
      // THORNSWOOD PATCH (Thornswood #9590): any magic item, not SpellItem
      // alone. A staff casts its enchantment (EnchantmentItem), which is no
      // SpellItem, so a staff's cast found nothing here and was never drawn.
      auto* pSpell = RE::TESForm::LookupByID<RE::MagicItem>(spellFormId);

      auto* pActor = RE::TESForm::LookupByID<RE::Actor>(actorFormId);

      if (!pSpell || !pActor) {
        return;
      }

      const auto t = pSpell->GetFormType();

      const bool isValidSpellType = t == RE::FormType::Spell ||
        t == RE::FormType::Scroll || t == RE::FormType::Ingredient ||
        t == RE::FormType::AlchemyItem || t == RE::FormType::Enchantment;

      if (!isValidSpellType) {
        return;
      }

      CastDurations::GetSingleton().OnPlayedCast(actorFormId, spellFormId,
                                                 durationMult);

      // THORNSWOOD (Thornswood #10536). A cast without animation variables is
      // the server's own, by an NPC it runs. Until it had such casts, a cast
      // without them was never played.
      const bool isServersCast = animVars.IsEmpty();

      if (!isServersCast &&
          !AnimationGraphMasterBehaviourDescriptor{ std::move(animVars) }
             .ApplyVariablesToActor(*pActor)) {
        return;
      }

      const auto magicCaster = pActor->GetMagicCaster(castingSource);

      if (!magicCaster) {
        return;
      }

      auto* magicTarget =
        RE::TESForm::LookupByID<RE::TESObjectREFR>(magicTargetFormId);

      // One the NPC casts on itself (Oakflesh) has nothing to launch.
      if (pSpell->GetCastingType() ==
            RE::MagicSystem::CastingType::kConcentration ||
          (isServersCast &&
           pSpell->GetDelivery() == RE::MagicSystem::Delivery::kSelf)) {

        magicCaster->CastSpellImmediate(pSpell, false, magicTarget, 1.0f,
                                        false, 0.0f, pActor);

        return;
      }

      RE::ProjectileHandle pProjectile{};

      const auto magicNode = magicCaster->GetMagicNode();

      RE::NiPoint3 origin =
        magicNode ? magicNode->world.translate : pActor->GetPosition();

      if (!magicNode) {
        const auto boundMax = pActor->GetBoundMax();
        const auto boundMin = pActor->GetBoundMin();
        origin.z += (boundMax.z - boundMin.z) * 0.7f;
      }

      if (pSpell->GetDelivery() ==
          RE::MagicSystem::Delivery::kTargetLocation) {
        // TODO we need recalculate origin, cast ray from head to crosshair
        auto rotation = pActor->Get3D2()->world.rotate.entry;
        auto viewDirection =
          NiPoint3{ rotation[0][1], rotation[1][1], rotation[2][1] };
        viewDirection.Unitize();

        auto offset = viewDirection * 200.f;

        origin.x += offset.x;
        origin.y += offset.y;
        origin.z = pActor->GetPositionZ() + 10.f;
      }

      auto angles = projectileAngles;
      if (isServersCast && magicTarget) {
        // At the middle of its body.
        auto aimedAt = magicTarget->GetPosition();
        aimedAt.z +=
          (magicTarget->GetBoundMax().z + magicTarget->GetBoundMin().z) * 0.5f;
        const auto way = aimedAt - origin;
        const auto aim = SpellAim::Towards(way.x, way.y, way.z);
        angles = { aim.x, aim.z };
      }

      RE::Projectile::LaunchData launchData(pActor, origin, angles, pSpell);

      launchData.castingSource = castingSource;
      launchData.desiredTarget = magicTarget;
      launchData.contactNormal = RE::NiPoint3{ 0.f, 0.f, 1.0f };

      RE::Projectile::Launch(&pProjectile, launchData);
    });

  return info.Env().Undefined();
}

Napi::Value MagicApi::InterruptCast(const Napi::CallbackInfo& info)
{
  const auto actorFormId = NapiHelper::ExtractUInt32(info[0], "actorFormId");

  const auto castingSource = static_cast<RE::MagicSystem::CastingSource>(
    NapiHelper::ExtractInt32(info[1], "castingSource"));

  g_nativeCallRequirements.gameThrQ->AddTask(
    [actorFormId, castingSource,
     animVars = skymp::magic::details::GetAnimationVariablesFromJSArg(
       NapiHelper::ExtractObject(info[2], "animationVariables"))](Viet::Void) {
      const auto pActor = RE::TESForm::LookupByID<RE::Actor>(actorFormId);
      if (!pActor) {
        return;
      }

      const auto result =
        AnimationGraphMasterBehaviourDescriptor{ std::move(animVars) }
          .ApplyVariablesToActor(*pActor);
      (void)result;

      if (auto* caster = pActor->GetMagicCaster(castingSource)) {
        caster->FinishCast();
      } else {
        pActor->InterruptCast(false);
      }
    });

  return info.Env().Undefined();
}

Napi::Value MagicApi::GetActiveConcentrationSpell(const Napi::CallbackInfo& info)
{
  const auto actorId = NapiHelper::ExtractUInt32(info[0], "actorId");
  const auto source = NapiHelper::ExtractUInt32(info[1], "castingSource");
  const auto id = actorId == 0x14 && source < g_playerConcentration.size()
    ? g_playerConcentration[source].load(std::memory_order_acquire)
    : 0;
  return Napi::Number::New(info.Env(), id);
}

void MagicApi::CapturePlayerConcentration()
{
  // Called by the game thread before SkyrimPlatform updates its JS worker.
  auto* player = RE::PlayerCharacter::GetSingleton();
  for (size_t source = 0; source < g_playerConcentration.size(); ++source) {
    const auto caster = player
      ? player->GetMagicCaster(static_cast<RE::MagicSystem::CastingSource>(source))
      : nullptr;
    const auto spell = caster ? caster->currentSpell : nullptr;
    const bool running = spell && caster->state == RE::MagicCaster::State::kCasting &&
      spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
    g_playerConcentration[source].store(running ? spell->GetFormID() : 0,
                                        std::memory_order_release);
  }
}

Napi::Value MagicApi::GetAnimationVariablesFromActor(
  const Napi::CallbackInfo& info)
{
  const auto actorFormId = NapiHelper::ExtractUInt32(info[0], "actorFormId");

  const auto pActor = RE::TESForm::LookupByID<RE::Actor>(actorFormId);

  if (!pActor) {
    return info.Env().Undefined();
  }

  const auto animVariables =
    AnimationGraphMasterBehaviourDescriptor{ *pActor }.GetVariables();

  auto obj = Napi::Object::New(info.Env());

  AddObjProperty(
    &obj, "booleans",
    reinterpret_cast<const uint8_t*>(animVariables.booleans.data()),
    animVariables.SizeBooleansInBytes());

  AddObjProperty(&obj, "floats",
                 reinterpret_cast<const uint8_t*>(animVariables.floats.data()),
                 animVariables.SizeFloatsInBytes());

  AddObjProperty(
    &obj, "integers",
    reinterpret_cast<const uint8_t*>(animVariables.integers.data()),
    animVariables.SizeIntegersInBytes());

  return obj;
}

Napi::Value MagicApi::ApplyAnimationVariablesToActor(
  const Napi::CallbackInfo& info)
{
  const auto actorFormId = NapiHelper::ExtractUInt32(info[0], "actorFormId");

  const auto pActor = RE::TESForm::LookupByID<RE::Actor>(actorFormId);

  if (!pActor) {
    return Napi::Boolean::New(info.Env(), false);
  }

  const bool isAnimationVariablesApplied =
    AnimationGraphMasterBehaviourDescriptor{
      skymp::magic::details::GetAnimationVariablesFromJSArg(
        NapiHelper::ExtractObject(info[1], "animationVariables"))
    }
      .ApplyVariablesToActor(*pActor);

  return Napi::Boolean::New(info.Env(), isAnimationVariablesApplied);
}

namespace {

std::mutex g_robeMutex;
std::optional<std::vector<uint32_t>> g_spellcastingRobes;
std::chrono::steady_clock::time_point g_lastRobeNotice;

using CheckCast = bool(*)(RE::ActorMagicCaster*, RE::MagicItem*, bool, float*,
                          RE::MagicSystem::CannotCastReason*, bool);
CheckCast g_checkCast;

bool CheckPlayerRobe(RE::ActorMagicCaster* caster, RE::MagicItem* spell,
                     bool dualCast, float* alchemyStrength,
                     RE::MagicSystem::CannotCastReason* reason,
                     bool useBaseValueForCost)
{
  auto* player = RE::PlayerCharacter::GetSingleton();
  using Source = RE::MagicSystem::CastingSource;
  using Type = RE::MagicSystem::CastingType;
  const auto source = caster->GetCastingSource();
  if (player && caster->GetCasterAsActor() == player && spell &&
      (source == Source::kLeftHand || source == Source::kRightHand) &&
      spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell &&
      (spell->GetCastingType() == Type::kFireAndForget ||
       spell->GetCastingType() == Type::kConcentration)) {
    bool blocked = false;
    bool notify = false;
    {
      std::lock_guard lock(g_robeMutex);
      if (g_spellcastingRobes) {
        const auto* body = player->GetWornArmor(
          RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
        blocked = !body || !std::binary_search(
          g_spellcastingRobes->begin(), g_spellcastingRobes->end(),
          body->GetFormID());
        const auto now = std::chrono::steady_clock::now();
        if (blocked && now - g_lastRobeNotice >= std::chrono::seconds(2)) {
          g_lastRobeNotice = now;
          notify = true;
        }
      }
    }
    if (blocked) {
      if (reason) {
        *reason = RE::MagicSystem::CannotCastReason::kCustomReasonNoStart;
      }
      if (notify) {
        RE::DebugNotification("Wear a robe to cast this spell.");
      }
      return false;
    }
  }
  return g_checkCast(caster, spell, dualCast, alchemyStrength, reason,
                     useBaseValueForCost);
}

Napi::Value SetSpellcastingRobes(const Napi::CallbackInfo& info)
{
  if (info.Length() && info[0].IsArray()) {
    auto array = info[0].As<Napi::Array>();
    std::vector<uint32_t> robes;
    robes.reserve(array.Length());
    for (uint32_t i = 0; i < array.Length(); ++i) {
      robes.push_back(NapiHelper::ExtractUInt32(array.Get(i), "robe form"));
    }
    std::sort(robes.begin(), robes.end());
    std::lock_guard lock(g_robeMutex);
    g_spellcastingRobes = std::move(robes);
  } else {
    MagicApi::ClearSpellcastingRobes();
  }
  return info.Env().Undefined();
}

}

void MagicApi::ClearSpellcastingRobes()
{
  std::lock_guard lock(g_robeMutex);
  g_spellcastingRobes.reset();
  g_lastRobeNotice = {};
}

void MagicApi::InstallSpellcastingRobeCheck()
{
  REL::Relocation<std::uintptr_t> table{ RE::VTABLE_ActorMagicCaster[0] };
  g_checkCast = reinterpret_cast<CheckCast>(
    table.write_vfunc(0x0A, CheckPlayerRobe));
}

void MagicApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("castSpellImmediate",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(CastSpellImmediate)));
  exports.Set(
    "interruptCast",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(InterruptCast)));
  exports.Set("getActiveConcentrationSpell", Napi::Function::New(
    env, NapiHelper::WrapCppExceptions(GetActiveConcentrationSpell)));
  exports.Set("setSpellcastingRobes", Napi::Function::New(
    env, NapiHelper::WrapCppExceptions(SetSpellcastingRobes)));

  exports.Set(
    "getAnimationVariablesFromActor",
    Napi::Function::New(
      env, NapiHelper::WrapCppExceptions(GetAnimationVariablesFromActor)));

  exports.Set(
    "applyAnimationVariablesToActor",
    Napi::Function::New(
      env, NapiHelper::WrapCppExceptions(ApplyAnimationVariablesToActor)));
}
