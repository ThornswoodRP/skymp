#include "MpObjectReference.h"
#include "FerryDeckPose.h"
#include "ChangeFormGuard.h"
#include "EvaluateTemplate.h"
#include "FormCallbacks.h"
#include "GetWeightFromRecord.h"
#include "Inventory.h"
#include "LeveledListUtils.h"
#include "MathUtils.h"
#include "MessageBase.h"
#include "HostStopMessage.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "Quests.h"
#include "MpChangeForms.h"
#include "Explosions.h"
#include "MsgType.h"
#include "Primitive.h"
#include "ScriptVariablesHolder.h"
#include "SpSnippet.h"
#include "UpdatePropertyMessage.h"
#include "WorldState.h"
#include "gamemode_events/ActivateEvent.h"
#include "gamemode_events/CustomEvent.h"
#include "gamemode_events/LockOpenedEvent.h"
#include "gamemode_events/PickUpItemEvent.h"
#include "gamemode_events/PutItemEvent.h"
#include "gamemode_events/TakeItemEvent.h"
#include "libespm/CompressedFieldsCache.h"
#include "libespm/Convert.h"
#include "libespm/GroupUtils.h"
#include "libespm/Utils.h"
#include "libespm/WEAP.h"
#include "papyrus-vm/Reader.h"
#include "papyrus-vm/Utils.h" // stricmp
#include "papyrus-vm/VirtualMachine.h"
#include "script_objects/EspmGameObject.h"
#include "script_storages/IScriptStorage.h"
#include <ScopedTask.h>
#include <TimeUtils.h>
#include <antigo/Context.h>
#include <antigo/ResolvedContext.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <limits>
#include <type_traits>

#include "OpenContainerMessage.h"
#include "SetInventoryMessage.h"
#include "TeleportMessage.h"

#include "script_classes/PapyrusObjectReference.h" // kOriginalNameExpression

UpdatePropertyMessage MpObjectReference::CreatePropertyMessage_(
  MpObjectReference* self, const char* name, const std::string& valueDump)
{
  return PreparePropertyMessage_(self, name, valueDump);
}

UpdatePropertyMessage MpObjectReference::PreparePropertyMessage_(
  MpObjectReference* self, const char* name, const std::string& valueDump)
{
  UpdatePropertyMessage res;

  std::string baseRecordType;

  auto& loader = self->GetParent()->GetEspm();
  auto base = loader.GetBrowser().LookupById(GetBaseId());
  if (base.rec) {
    baseRecordType = base.rec->GetType().ToString();
  }

  res.idx = self->GetIdx();
  res.propName = name;
  res.refrId = self->GetFormId();
  res.dataDump = valueDump;

  // See 'perf: improve game framerate #1186'
  // Client needs to know if it is DOOR or not
  if (baseRecordType == "DOOR") {
    res.baseRecordType = baseRecordType;
  }

  return res;
}

// TODO: de-duplicate code of
// OccupantDisableEventSink/OccupantDisableEventSink, the only difference is
// base classes

class OccupantDestroyEventSink : public MpActor::DestroyEventSink
{
public:
  OccupantDestroyEventSink(WorldState& wst_,
                           MpObjectReference* untrustedRefPtr_)
    : wst(wst_)
    , untrustedRefPtr(untrustedRefPtr_)
    , refId(untrustedRefPtr_->GetFormId())
  {
  }

  void BeforeDestroy(MpActor& actor) override
  {
    if (!RefStillValid()) {
      return;
    }

    if (untrustedRefPtr->occupant == &actor) {
      untrustedRefPtr->SetOpen(false);
      untrustedRefPtr->occupant = nullptr;
      // THORNSWOOD PATCH (Thornswood #3159). An occupant that goes without
      // leaving the bench closes its stock all the same.
      actor.CloseBenchStock(refId);
    }
    untrustedRefPtr->ForgetOpener(actor);
  }

private:
  bool RefStillValid() const
  {
    return untrustedRefPtr == wst.LookupFormById(refId).get();
  }

  WorldState& wst;
  MpObjectReference* const untrustedRefPtr;
  const uint32_t refId;
};

class OccupantDisableEventSink : public MpActor::DisableEventSink
{
public:
  OccupantDisableEventSink(WorldState& wst_,
                           MpObjectReference* untrustedRefPtr_)
    : wst(wst_)
    , untrustedRefPtr(untrustedRefPtr_)
    , refId(untrustedRefPtr_->GetFormId())
  {
  }

  void BeforeDisable(MpActor& actor) override
  {
    if (!RefStillValid()) {
      return;
    }

    if (untrustedRefPtr->occupant == &actor) {
      untrustedRefPtr->SetOpen(false);
      untrustedRefPtr->occupant = nullptr;
      // THORNSWOOD PATCH (Thornswood #3159). An occupant that goes without
      // leaving the bench closes its stock all the same.
      actor.CloseBenchStock(refId);
    }
    untrustedRefPtr->ForgetOpener(actor);
  }

private:
  bool RefStillValid() const
  {
    return untrustedRefPtr == wst.LookupFormById(refId).get();
  }

  WorldState& wst;
  MpObjectReference* const untrustedRefPtr;
  const uint32_t refId;
};

namespace {
std::pair<int16_t, int16_t> GetGridPos(const NiPoint3& pos) noexcept
{
  return { int16_t(pos.x / 4096), int16_t(pos.y / 4096) };
}
}

struct AnimGraphHolder
{
  AnimGraphHolder() { boolVariables.fill(false); }

  std::array<bool, static_cast<size_t>(AnimationVariableBool::kNumVariables)>
    boolVariables;
};

struct ScriptState
{
  std::map<std::string, std::shared_ptr<ScriptVariablesHolder>> varHolders;
};

struct MpObjectReference::Impl
{
public:
  bool activating = false;
  bool onInitEventSent = false;
  // Sent as its room was put back (WorldState::PutRoomsBack), nobody near.
  bool onInitSentPutBack = false;
  bool onLoadEventSent = false;
  // Somebody is near, and the scripts were told so (OnCellAttach).
  bool cellAttached = false;
  bool scriptsInited = false;
  std::unique_ptr<ScriptState> scriptState;
  AnimGraphHolder animGraphHolder;
  // Empty for a reference with no trigger; more than one only for a model
  // with more than one trigger (Thornswood #8991).
  std::vector<Primitive::Volume> primitive;
  bool primitiveInModel = false;
  bool teleportFlag = false;
  bool setPropertyCalled = false;
  // THORNSWOOD PATCH (Thornswood #3159). The actors whose open bench stock
  // names this container. See SetBenchStockReader.
  std::set<uint32_t> benchStockReaders;
  // THORNSWOOD (Thornswood #10249). Who has this container open, and what is
  // shown to one of them besides what it holds. See SetGoodsShownTo.
  struct Opener
  {
    MpActor* actor = nullptr;
    std::shared_ptr<OccupantDestroyEventSink> destroySink;
    std::shared_ptr<OccupantDisableEventSink> disableSink;
  };
  struct OpenContainer
  {
    std::vector<Opener> openers;
    std::map<uint32_t, GoodsView> goodsShown;
  };
  std::unique_ptr<OpenContainer> openContainer;
  // THORNSWOOD PATCH (Thornswood #8157). See SetSessionPropertyValueDump.
  DynamicFields sessionFields;
  // THORNSWOOD (Thornswood #8582). See SetActorCause and
  // ArmDestructionSelfDamage.
  uint32_t actorCause = 0;
  bool destructionSelfDamageArmed = false;
};

ChangeFormGuard::Mode MpObjectReference::SaveModeFor(bool isLocationSaveNeeded,
                                                     SetPosMode setPosMode)
{
  if (setPosMode == SetPosMode::CalledByServerMovement) {
    return ChangeFormGuard::Mode::NoRequestSave;
  }

  if (isLocationSaveNeeded) {
    return ChangeFormGuard::Mode::RequestSave;
  }

  switch (setPosMode) {
    case SetPosMode::CalledByUpdateMovement:
    case SetPosMode::CalledByServerMovement:
      return ChangeFormGuard::Mode::NoRequestSave;
    case SetPosMode::Other:
      return ChangeFormGuard::Mode::RequestSave;
    default:
      spdlog::critical("Invalid SetPosMode");
      std::terminate();
      return ChangeFormGuard::Mode::RequestSave;
  }
}

namespace {
MpChangeForm MakeChangeForm(const LocationalData& locationalData)
{
  MpChangeForm changeForm;
  changeForm.position = locationalData.pos;
  changeForm.angle = locationalData.rot;
  changeForm.worldOrCellDesc = locationalData.cellOrWorldDesc;
  return changeForm;
}
}

MpObjectReference::MpObjectReference(
  const LocationalData& locationalData_, const FormCallbacks& callbacks_,
  uint32_t baseId_, std::string baseType_,
  std::optional<NiPoint3> primitiveBoundsDiv2, Primitive::Shape primitiveShape)
  : callbacks(new FormCallbacks(callbacks_))
  , baseId(baseId_)
  , baseType(baseType_)
  , ChangeFormGuard(MakeChangeForm(locationalData_), this)
{
  pImpl.reset(new Impl);
  asObjectReference = this;

  if (primitiveBoundsDiv2) {
    SetPrimitive(*primitiveBoundsDiv2, primitiveShape);
  }
}

void MpObjectReference::PrepareFurniturePlacement(const std::string& marker)
{
  if (GetParent()) {
    throw std::logic_error(
      "A furniture placement must be prepared before adding it to the world");
  }
  // Init queues the first change form. Both fields must be present before
  // that save or any subscription update can see this reference.
  const auto value = nlohmann::json(marker).dump();
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) {
      changeForm.dynamicFields.SetValueDump(kFurniturePlacementMarker, value);
      changeForm.isDisabled = true;
    },
    Mode::NoRequestSave);
}

void MpObjectReference::PrepareFerryDeck(const std::string& marker)
{
  if (GetParent() || AsActor() || GetBaseType() != "STAT" || !FerryDeckPose::ValidMarker(marker) ||
      !FerryDeckPose::ValidPosition(GetPos()) || GetAngle().x != 0 ||
      GetAngle().y != 0 || !FerryDeckPose::ValidYaw(GetAngle().z)) {
    throw std::invalid_argument("Invalid ferry deck placement");
  }
  const auto value = nlohmann::json(marker).dump();
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.dynamicFields.SetValueDump(kFerryDeckMarker, value);
    changeForm.isDisabled = true;
  }, Mode::NoRequestSave);
}

bool MpObjectReference::IsFerryDeck(const std::string& marker) const
{
  return FerryDeckPose::ValidMarker(marker) && !IsEspmForm() && !AsActor() && !IsDeleted() &&
    GetBaseType() == "STAT" &&
    GetDynamicFields().GetValueDump(kFerryDeckMarker) == nlohmann::json(marker).dump();
}

void MpObjectReference::MoveFerryDeck(const std::string& marker,
                                     const NiPoint3& pos, float yaw)
{
  if (!GetParent() || !IsFerryDeck(marker) || IsDisabled() ||
      !FerryDeckPose::ValidPosition(GetPos()) ||
      !FerryDeckPose::ValidPosition(pos) || !FerryDeckPose::ValidYaw(yaw) ||
      (pos - GetPos()).SqrLength() > 1024.f * 1024.f) {
    throw std::invalid_argument("Invalid active ferry deck movement");
  }
  const NiPoint3 rotation{ 0, 0, yaw };
  if (pos == GetPos() && rotation == GetAngle()) return;
  // Set the angle before updating position: subscriptions created by the
  // new grid position immediately receive the complete new pose.
  SetAngle(rotation, SetAngleMode::CalledByUpdateMovement);
  SetPos(pos, SetPosMode::CalledByUpdateMovement);
  SendPlacedTransform();
}

void MpObjectReference::PrepareInitiallyDisabled()
{
  if (GetParent()) {
    throw std::logic_error(
      "An initially disabled reference must be prepared before adding it to "
      "the world");
  }
  // Not saved for this: a reference that is still as its plugin places it
  // is made the same way after a restart. Enable saves it.
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.isDisabled = true; },
    Mode::NoRequestSave);
}

const NiPoint3& MpObjectReference::GetPos() const
{
  return ChangeForm().position;
}

const NiPoint3& MpObjectReference::GetAngle() const
{
  return ChangeForm().angle;
}

const FormDesc& MpObjectReference::GetCellOrWorld() const
{
  return ChangeForm().worldOrCellDesc;
}

const uint32_t& MpObjectReference::GetBaseId() const
{
  return baseId;
}

const std::string& MpObjectReference::GetBaseType() const
{
  return baseType;
}

const Inventory& MpObjectReference::GetInventory() const
{
  return ChangeForm().inv;
}

const bool& MpObjectReference::IsHarvested() const
{
  return ChangeForm().isHarvested;
}

const bool& MpObjectReference::IsOpen() const
{
  return ChangeForm().isOpen;
}

const bool& MpObjectReference::IsDisabled() const
{
  return ChangeForm().isDisabled;
}

const bool& MpObjectReference::IsDeleted() const
{
  return ChangeForm().isDeleted;
}

const uint32_t& MpObjectReference::GetCount() const
{
  return ChangeForm().count;
}

std::chrono::system_clock::duration MpObjectReference::GetRelootTime() const
{
  if (relootTimeOverride) {
    return *relootTimeOverride;
  }

  if (auto time = GetParent()->GetRelootTime(baseType)) {
    return *time;
  }

  if (!std::strcmp(baseType.data(), "FLOR") ||
      !std::strcmp(baseType.data(), "TREE")) {
    return std::chrono::hours(1);
  } else if (!std::strcmp(baseType.data(), "DOOR")) {
    return std::chrono::seconds(3);
  } else if (espm::utils::IsItem(espm::Type{ baseType.data() })) {
    return std::chrono::hours(1);
  } else if (!std::strcmp(baseType.data(), "CONT")) {
    return std::chrono::hours(1);
  }

  return std::chrono::hours(0);
}

bool MpObjectReference::GetAnimationVariableBool(const char* name) const
{
  AnimationVariableBool variable = AnimationVariableBool::kInvalidVariable;

  if (!Utils::stricmp(name, "bInJumpState")) {
    variable = AnimationVariableBool::kVariable_bInJumpState;
  } else if (!Utils::stricmp(name, "_skymp_isWeapDrawn")) {
    variable = AnimationVariableBool::kVariable__skymp_isWeapDrawn;
  } else if (!Utils::stricmp(name, "IsBlocking")) {
    variable = AnimationVariableBool::kVariable_IsBlocking;
  } else if (!Utils::stricmp(name, "IsSneaking")) {
    variable = AnimationVariableBool::kVariable_IsSneaking;
  } else if (!Utils::stricmp(name, "IsSprinting")) {
    variable = AnimationVariableBool::kVariable_IsSprinting;
  }

  if (variable == AnimationVariableBool::kInvalidVariable) {
    spdlog::warn("MpObjectReference::GetAnimationVariableBool - unknown "
                 "variable name: {}",
                 name);
    return false;
  }

  return pImpl->animGraphHolder.boolVariables[static_cast<size_t>(variable)];
}

bool MpObjectReference::GetAnimationVariableBool(
  AnimationVariableBool variable) const
{
  if (variable == AnimationVariableBool::kInvalidVariable ||
      variable >= AnimationVariableBool::kNumVariables) {
    return false;
  }
  return pImpl->animGraphHolder.boolVariables[static_cast<size_t>(variable)];
}

bool MpObjectReference::IsPointInsidePrimitive(const NiPoint3& point) const
{
  if (IsDisabled()) {
    return false;
  }
  return std::any_of(pImpl->primitive.begin(), pImpl->primitive.end(),
                     [&](const Primitive::Volume& volume) {
                       return Primitive::IsInside(point, volume);
                     });
}

bool MpObjectReference::HasPrimitive() const
{
  return !pImpl->primitive.empty();
}

bool MpObjectReference::IsPrimitiveInModel() const
{
  return HasPrimitive() && pImpl->primitiveInModel;
}

int MpObjectReference::GetTriggerObjectCount() const
{
  if (!HasPrimitive() || IsDisabled()) {
    return 0;
  }
  int count = 0;
  // A trigger is an object, so only actors hear it.
  for (MpObjectReference* listener : actorListenerArray) {
    if (listener->primitivesWeAreInside &&
        listener->primitivesWeAreInside->count(
          const_cast<MpObjectReference*>(this))) {
      ++count;
    }
  }
  return count;
}

FormCallbacks MpObjectReference::GetCallbacks() const
{
  if (!callbacks)
    return FormCallbacks::DoNothing();
  return *callbacks;
}

bool MpObjectReference::HasScript(const char* name) const
{
  return ToGameObject()->HasScript(name);
}

bool MpObjectReference::IsActivationBlocked() const
{
  return activationBlocked;
}

bool MpObjectReference::GetTeleportFlag() const
{
  return pImpl->teleportFlag;
}

void MpObjectReference::VisitProperties(CreateActorMessage& message,
                                        VisitPropertiesMode mode)
{
  if (IsHarvested()) {
    message.props.isHarvested = true;
  }

  if (IsOpen()) {
    message.props.isOpen = true;
  }

  // THORNSWOOD (Thornswood #9062). See HasLock.
  if (const auto lock = ReadLock(); lock.has) {
    message.props.isLocked = lock.locked;
    // THORNSWOOD (Thornswood #9672). A level a script on the server set.
    if (lock.leveled) {
      message.props.lockLevel = lock.level;
    }
  }
  if (HasLockLatch()) {
    message.props.lockLatch = true;
  }

  if (auto actor = AsActor(); actor && actor->IsDead()) {
    message.props.isDead = true;
  }

  // An absent owner pack makes legacy clients use the equipment snapshot,
  // which can still contain unworn items after the authoritative pack empties.
  if (mode == VisitPropertiesMode::All) {
    message.props.inventory = GetInventory();
  }

  if (IsEspmForm() && IsDisabled()) {
    message.props.isDisabled = true;
  }

  if (const int stage = GetDestructionStage(); stage > 0) {
    message.props.destructionStage = static_cast<uint32_t>(stage);
    message.props.destructionDamage = GetDestructionDamage();
    // A stage that burns itself down does so while someone is near, as the
    // game's does while its cell is loaded; after a restart this is where
    // it starts again.
    ArmDestructionSelfDamage();
  }

  if (ChangeForm().lastAnimation.has_value()) {
    message.props.lastAnimation = *ChangeForm().lastAnimation;
  }

  if (ChangeForm().setNodeScale.has_value()) {
    std::vector<SetNodeScaleEntry> setNodeScale;
    for (auto& [nodeName, scale] : *ChangeForm().setNodeScale) {
      SetNodeScaleEntry setNodeScaleEntry;
      setNodeScaleEntry.nodeName = nodeName;
      setNodeScaleEntry.scale = scale;
      setNodeScale.push_back(setNodeScaleEntry);
    }
    message.props.setNodeScale = std::move(setNodeScale);
  }

  if (ChangeForm().setNodeTextureSet.has_value()) {
    std::vector<SetNodeTextureSetEntry> setNodeTextureSet;
    for (auto& [nodeName, textureSetId] : *ChangeForm().setNodeTextureSet) {
      SetNodeTextureSetEntry setNodeTextureSetEntry;
      setNodeTextureSetEntry.nodeName = nodeName;
      setNodeTextureSetEntry.textureSetId =
        FormDesc::FromString(textureSetId).ToFormId(GetParent()->espmFiles);
      setNodeTextureSet.push_back(setNodeTextureSetEntry);
    }
    message.props.setNodeTextureSet = std::move(setNodeTextureSet);
  }

  if (ChangeForm().displayName.has_value()) {
    const std::string& raw = *ChangeForm().displayName;
    if (raw != PapyrusObjectReference::kOriginalNameExpression) {
      message.props.displayName = raw;
    }
  }

  // Property flags (isVisibleByOwner, isVisibleByNeighbor) are expected to be
  // checked by a caller (PartOne.cpp in this case)
  ChangeForm().dynamicFields.ForEachValueDump(
    [&](const std::string& propName, const std::string& valueDump) {
      // A persisted deck identity remains private even before the gamemode
      // has registered its property after a restart.
      if (propName == kFerryDeckMarker) return;
      CustomPropsEntry customPropsEntry;
      customPropsEntry.propName = propName;
      customPropsEntry.propValueJsonDump = valueDump;
      message.customPropsJsonDumps.push_back(customPropsEntry);
    });
  // THORNSWOOD PATCH (Thornswood #8157). Session properties go the same way.
  pImpl->sessionFields.ForEachValueDump(
    [&](const std::string& propName, const std::string& valueDump) {
      CustomPropsEntry customPropsEntry;
      customPropsEntry.propName = propName;
      customPropsEntry.propValueJsonDump = valueDump;
      message.customPropsJsonDumps.push_back(customPropsEntry);
    });
}

namespace {
uint32_t ReadTeleportDestination(const MpObjectReference& refr);
// The game's level for a lock no pick opens.
constexpr int32_t kLockRequiresKey = 255;
}

/*
  THORNSWOOD (Thornswood #9062). A shut lock keeps a door or a container shut
  for a person, unless they carry its key, which opens it as the game's own
  does. A trained character runs Skyrim's lockpicking game and says when
  the lock opened (OpenLock). Someone without Pick locks sends a normal
  press instead (#11279). Only the server knows for certain that the
  person carries the right key. A latched half of a load door lets them
  go through and leaves the lock shut.

  An NPC's press opens no lock either (Thornswood #10717). It used to toggle
  a locked door open here and leave the lock on it: every game near it then
  swung a door it had just locked, for as long as anybody was there, and a
  game whose person could pick the lock reported each swing as the lock
  opening. An NPC still goes through a locked load door, which stays shut.

  This is asked before anything hears of the press (onActivate, the Papyrus
  OnActivate), so a press the lock refuses is no press at all: nothing keeps
  a claim alive, writes the door somebody came in by or asks about a dungeon
  for a door that did not open. Answers whether the press goes on.
*/
bool MpObjectReference::LockLetsPress(MpObjectReference& activationSource)
{
  auto actorActivator = activationSource.AsActor();
  if (!actorActivator) {
    return true;
  }
  auto worldState = GetParent();
  if (!worldState || !worldState->HasEspm() || !GetBaseId()) {
    return true;
  }
  auto base = worldState->GetEspm().GetBrowser().LookupById(GetBaseId());
  if (!base.rec) {
    return true;
  }
  auto t = base.rec->GetType();
  if (t != espm::DOOR::kType && t != espm::CONT::kType) {
    return true;
  }
  const auto lock = ReadLock();
  if (!lock.has || !lock.locked) {
    return true;
  }
  if (actorActivator->GetUserId() == Networking::InvalidUserId) {
    return ReadTeleportDestination(*this) != 0;
  }
  if (lock.key && actorActivator->GetInventory().GetItemCount(lock.key) > 0) {
    spdlog::info("MpObjectReference::Activate {:x} - {:x} opens the lock "
                 "with its key",
                 GetFormId(), actorActivator->GetFormId());
    SetLocked(false);
    LockOpenedEvent(GetFormId(), actorActivator->GetFormId(),
                    LockOpenedEvent::How::kKey)
      .Fire(worldState);
    return true;
  }
  if (HasLockLatch()) {
    spdlog::info("MpObjectReference::Activate {:x} - {:x} goes out through "
                 "its latch, and it stays locked",
                 GetFormId(), actorActivator->GetFormId());
    return true;
  }
  spdlog::info("MpObjectReference::Activate {:x} - locked, refused to {:x}",
               GetFormId(), actorActivator->GetFormId());
  if (lock.level < kLockRequiresKey && !actorActivator->HasSkillUnlock("locks")) {
    SpSnippet("Debug", "Notification", { std::string("Lockpicking skill required.") })
      .Execute(actorActivator, SpSnippetMode::kNoReturnResult);
  }
  SendLockPropertyTo(*actorActivator);
  return false;
}

void MpObjectReference::Activate(MpObjectReference& activationSource,
                                 bool defaultProcessingOnly,
                                 bool isSecondActivation)
{
  // THORNSWOOD (Thornswood #10118). A chaurus cocoon activates itself on leaving
  // Ready. Papyrus is still in Ready until OnEndState returns. A linked
  // trap can also lead straight back to the source. Only stop a second
  // press on the same reference while the first is still being handled.
  if (pImpl->activating) {
    return;
  }
  pImpl->activating = true;
  Viet::ScopedTask<MpObjectReference> finishActivation(
    [](MpObjectReference& ref) { ref.pImpl->activating = false; }, *this);

  if (spdlog::should_log(spdlog::level::trace)) {
    for (auto& script : ListActivePexInstances()) {
      spdlog::trace("MpObjectReference::Activate {:x} - found script {}",
                    GetFormId(), script->GetSourcePexName());
    }
  }

  // THORNSWOOD (Thornswood #9919). A press on an ash pile is a press on the
  // body it stands for.
  if (const auto bodyId = nlohmann::json::parse(
        GetDynamicFields().GetValueDump(kAshPileBodyProperty), nullptr, false);
      bodyId.is_number_unsigned()) {
    const auto body =
      GetParent()->LookupFormById(bodyId.get<uint32_t>());
    if (body && body->AsActor()) {
      body->AsActor()->Activate(activationSource, defaultProcessingOnly,
                                isSecondActivation);
    }
    return;
  }

  if (auto worldState = activationSource.GetParent(); worldState->HasEspm()) {
    CheckInteractionAbility(activationSource);

    // Pillars puzzle Bleak Falls Barrow
    bool workaroundBypassParentsCheck = &activationSource == this;

    // Block if only activation parents can activate this
    auto refrId = GetFormId();
    if (!workaroundBypassParentsCheck && IsEspmForm() && !AsActor()) {
      auto lookupRes = worldState->GetEspm().GetBrowser().LookupById(refrId);
      auto data = espm::GetData<espm::REFR>(refrId, worldState);
      auto it = std::find_if(
        data.activationParents.begin(), data.activationParents.end(),
        [&](const espm::REFR::ActivationParentInfo& info) {
          return lookupRes.ToGlobalId(info.refrId) ==
            activationSource.GetFormId();
        });
      if (it == data.activationParents.end() && data.isParentActivationOnly) {
        throw std::runtime_error(
          "Only activation parents can activate this object");
      }
    }
  }

  // THORNSWOOD (Thornswood #10249). What a press shows somebody is set as the
  // gamemode answers that press. See SetGoodsShownTo.
  if (!isSecondActivation) {
    // A stray second press is not a close. Keep the register in charge of
    // the first opening even if a new activation would now be refused.
    if (const auto* actor = activationSource.AsActor();
        actor && UsesGoodsRegister(actor->GetFormId()) && HasOpen(*actor)) {
      return;
    }
    SetGoodsShownTo(activationSource.GetFormId(), Inventory());
  }

  if (!isSecondActivation && !LockLetsPress(activationSource)) {
    return;
  }

  // THORNSWOOD (the package's dungeon reward containers): shut until its
  // run's grant is opened, whatever the gamemode would answer.
  if (!isSecondActivation && IsDungeonRewardContainer() &&
      !IsDungeonRewardReady()) {
    spdlog::info("MpObjectReference::Activate {:x} - a dungeon reward chest "
                 "not yet opened, refused to {:x}",
                 GetFormId(), activationSource.GetFormId());
    return;
  }

  if (isSecondActivation) {
    bool processed = ProcessActivateSecond(activationSource);
    if (processed) {
      auto arg = activationSource.ToVarValue();
      SendPapyrusEvent("SkympOnActivateClose", &arg, 1);
    }
  } else {
    ActivateEvent activateEvent(GetFormId(), activationSource.GetFormId());

    bool activationBlockedByMpApi = !activateEvent.Fire(GetParent());

    if (!activationBlockedByMpApi &&
        (!activationBlocked || defaultProcessingOnly)) {
      ProcessActivateNormal(activationSource);
      ActivateChilds();
    } else {
      spdlog::trace(
        "Activation of form {:#x} has been blocked. Reasons: "
        "blocked by MpApi={}, form is blocked={}, defaultProcessingOnly={}",
        GetFormId(), activationBlockedByMpApi, activationBlocked,
        defaultProcessingOnly);
    }

    if (!defaultProcessingOnly && !activationBlockedByMpApi) {
      auto arg = activationSource.ToVarValue();
      SendPapyrusEvent("OnActivate", &arg, 1);
    }
  }
}

void MpObjectReference::NotifyReferenceSwitched()
{
  if (auto world = GetParent()) {
    // Thornswood #6254, #8486. Placed doors keep their FormView while
    // disabled. A script's Enable/Disable snippet changes the game reference
    // alone, so the next view check would put the old creation flag back.
    if (IsEspmForm() && !AsActor() && GetBaseType() == "DOOR" &&
        !GetActorListeners().empty() && world->HasEspm()) {
      const auto message = CreatePropertyMessage_(
        this, "isDisabled", IsDisabled() ? "true" : "false");
      SendMessageToActorListeners(message, true);
    }
    world->OnReferenceSwitched(*this);
  }
}

void MpObjectReference::Disable()
{
  if (ChangeForm().isDisabled) {
    return;
  }

  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.isDisabled = true; });

  if (!IsEspmForm() || AsActor()) {
    RemoveFromGridAndUnsubscribeAll();
  }

  // THORNSWOOD (Thornswood #9953). Somebody logged out: see IsPersonHere.
  if (GetParent() && GetChangeForm().profileId != -1) {
    for (auto emitter : GetEmitters()) {
      if (emitter->pImpl->cellAttached && !emitter->IsAnybodyNear()) {
        GetParent()->DetachWhenNobodyNear(emitter->GetFormId());
      }
    }
  }

  NotifyReferenceSwitched();
}

void MpObjectReference::Enable()
{
  if (!ChangeForm().isDisabled) {
    return;
  }

  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.isDisabled = false; });

  if (!IsEspmForm() || AsActor()) {
    ForceSubscriptionsUpdate();
  }

  NotifyReferenceSwitched();
  SendOnLoadIfShown();
}

// THORNSWOOD (Thornswood #8917). OnLoad is for a reference that is there to
// see: one that was off when somebody came near gets it as it goes on.
void MpObjectReference::SendOnLoadIfShown(MpActor* arrived)
{
  if (!pImpl->onInitEventSent || pImpl->onLoadEventSent || IsDisabled()) {
    return;
  }
  if (!arrived) {
    const auto person = std::find_if(actorListenerArray.begin(),
                                     actorListenerArray.end(), IsPersonHere);
    if (person == actorListenerArray.end()) {
      return;
    }
    arrived = *person;
  }
  pImpl->onLoadEventSent = true;
  SendPapyrusEvent("OnLoad", nullptr, 0, arrived);
}

// Somebody who logged out is switched off and stays paired with what was
// near, so being paired alone does not say that they are here.
bool MpObjectReference::IsPersonHere(const MpActor* actor)
{
  return actor->GetChangeForm().profileId != -1 && !actor->IsDisabled();
}

bool MpObjectReference::IsAnybodyNear() const
{
  return std::any_of(actorListenerArray.begin(), actorListenerArray.end(),
                     IsPersonHere);
}

void MpObjectReference::DetachIfNobodyNear()
{
  if (pImpl->cellAttached && !IsAnybodyNear()) {
    pImpl->cellAttached = false;
    SendPapyrusEvent("OnCellDetach");
  }
}

void MpObjectReference::SetPos(const NiPoint3& newPos, SetPosMode setPosMode)
{
  auto oldGridPos = GetGridPos(ChangeForm().position);
  auto newGridPos = GetGridPos(newPos);

  EditChangeForm(
    [&newPos](MpChangeFormREFR& changeForm) { changeForm.position = newPos; },
    SaveModeFor(IsLocationSavingNeeded(), setPosMode));

  if (oldGridPos != newGridPos || !everSubscribedOrListened)
    ForceSubscriptionsUpdate();

  if (!IsDisabled()) {
    if (emittersWithPrimitives) {
      if (!primitivesWeAreInside) {
        primitivesWeAreInside.reset(new std::set<MpObjectReference*>);
      }

      for (auto& [emitterRefr, wasInside] : *emittersWithPrimitives) {
        bool inside = emitterRefr->IsPointInsidePrimitive(newPos);
        if (wasInside != inside) {
          wasInside = inside;
          auto me = ToVarValue();

          auto wst = GetParent();
          auto id = emitterRefr->GetFormId();
          auto myId = GetFormId();
          wst->SetTimer(std::chrono::seconds(0))
            .Then([wst, id, inside, me, myId, this](Viet::Void) {
              if (wst->LookupFormById(myId).get() != this) {
                wst->logger->error("Refr pointer expired", id);
                return;
              }
              auto& emitter = wst->LookupFormById(id);
              MpObjectReference* emitterRefr =
                emitter ? emitter->AsObjectReference() : nullptr;
              if (!emitterRefr) {
                wst->logger->error("Emitter not found in timer ({0:x})", id);
                return;
              }
              emitterRefr->SendPapyrusEvent(
                inside ? "OnTriggerEnter" : "OnTriggerLeave", &me, 1);
            });

          if (inside) {
            primitivesWeAreInside->insert(emitterRefr);
          } else {
            primitivesWeAreInside->erase(emitterRefr);
          }
        }
      }
    }

    if (primitivesWeAreInside) {
      auto me = ToVarValue();

      // May be modified inside loop, so copying
      const auto set = *primitivesWeAreInside;

      for (MpObjectReference* emitterRefr : set) {
        if (!emitterRefr->IsDisabled()) {
          emitterRefr->SendPapyrusEvent("OnTrigger", &me, 1);
        }
      }
    }
  }
}

void MpObjectReference::SetAngle(const NiPoint3& newAngle,
                                 SetAngleMode setAngleMode)
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.angle = newAngle; },
    SaveModeFor(IsLocationSavingNeeded(), setAngleMode));
}

void MpObjectReference::SendPlacedTransform()
{
  // Plugin references and actors use their existing synchronization paths.
  if (AsActor() || IsEspmForm() || IsDisabled() || !GetParent()) {
    return;
  }
  const auto& pos = GetPos();
  const auto& rot = GetAngle();
  const nlohmann::json transform = {
    { "pos", { pos.x, pos.y, pos.z } },
    { "rot", { rot.x, rot.y, rot.z } },
    { "worldOrCell", GetCellOrWorld().ToFormId(GetParent()->espmFiles) },
  };
  UpdatePropertyMessage msg;
  msg.idx = GetIdx();
  msg.refrId = GetFormId();
  msg.propName = "placedTransform";
  msg.dataDump = transform.dump();
  SendMessageToActorListeners(msg, true);
}

void MpObjectReference::SetHarvested(bool harvested)
{
  if (harvested != ChangeForm().isHarvested) {
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      changeForm.isHarvested = harvested;
    });
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isHarvested",
                             harvested ? "true" : "false"),
      true);
  }
}

void MpObjectReference::SetOpen(bool open)
{
  if (open != ChangeForm().isOpen) {
    EditChangeForm(
      [&](MpChangeFormREFR& changeForm) { changeForm.isOpen = open; });
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isOpen", open ? "true" : "false"), true);
  }
}

bool MpObjectReference::PutItem(MpActor& ac, const Inventory::Entry& e)
{
  CheckInteractionAbility(ac);
  if (!HasOpen(ac)) {
    std::stringstream err;
    err << std::hex << "Actor 0x" << ac.GetFormId() << " doesn't occupy ref 0x"
        << GetFormId();
    throw std::runtime_error(err.str());
  }

  // THORNSWOOD (Thornswood #8405). Before the gamemode is asked, as it
  // arrives (Thornswood #9080, OwnerOfPut).
  ac.CheckCanGive({ e }, this, ArrivalOfPut(ac));

  // THORNSWOOD (Thornswood #8424). The game refuses to put away an item a
  // running quest keeps as a quest object. A put that the actor's other
  // items of its kind cover takes those (Inventory::ResolveReferences); one
  // that needs the quest object is refused, and the client, which moved it
  // on its own screen first, is answered as for any move the engine
  // refuses.
  if (!ac.GetInventory().References().empty() &&
      GetParent()->GetQuests().HasQuestObject(
        ac.GetInventory().ResolveReferences({ e }))) {
    throw std::runtime_error(
      fmt::format("MpObjectReference::PutItem {:x} - {:x} would put away a "
                  "quest object, which is not put away",
                  GetFormId(), ac.GetFormId()));
  }

  if (UsesGoodsRegister(ac.GetFormId())) {
    AskGoodsRegister(ac, e, false);
    return false;
  }
  PutItemEvent putItemEvent(&ac, this, e);
  return putItemEvent.Fire(GetParent());
}

bool MpObjectReference::TakeItem(MpActor& ac, const Inventory::Entry& e)
{
  CheckInteractionAbility(ac);
  if (!HasOpen(ac)) {
    std::stringstream err;
    err << std::hex << "Actor 0x" << ac.GetFormId() << " doesn't occupy ref 0x"
        << GetFormId();
    throw std::runtime_error(err.str());
  }

  // THORNSWOOD (#6622). A pickpocket takes only what the mark carries and
  // does not wear, and only while still able to pickpocket them, or while
  // the mark is still down (Thornswood #9546). A thief with Light Fingers
  // also takes a ring or a necklace off the mark (Thornswood #9823).
  if (auto mark = AsActor()) {
    if (!MpActor::MayOpenPack(ac, *mark)) {
      throw std::runtime_error(
        fmt::format("Actor {:#x} can no longer open the pack of {:#x}",
                    ac.GetFormId(), GetFormId()));
    }
    if (mark->GetUnwornCount(e.baseId) < e.count &&
        !MpActor::MayTakeWorn(ac, *mark, e.baseId, e.count)) {
      throw std::runtime_error(fmt::format(
        "Actor {:#x} can't take {} of {:#x} from {:#x}: it wears them or "
        "carries fewer",
        ac.GetFormId(), e.count, e.baseId, GetFormId()));
    }
  }

  // THORNSWOOD (Thornswood #10249). The register controls both directions.
  if (UsesGoodsRegister(ac.GetFormId())) {
    // Match against this person's private list, not the shared inventory.
    // The client's charge can be rounded differently from the server's.
    auto shown = GetGoodsShownTo(ac.GetFormId()).MatchClientStack(e);
    shown.owner.reset();
    if (shown.count && shown.count <= CountShownTo(ac, shown)) {
      ac.CheckItemsAdmission(ac.GetInventory(), { shown });
      if (ac.GetInventory().CanAddItems({ shown })) {
        AskGoodsRegister(ac, shown, true);
      }
    }
    return false;
  }
  // For an ordinary chest, take what's shown to the actor first and the
  // balance from the container. Nobody owns shown goods.
  Inventory::Entry shown = e;
  shown.owner.reset();
  shown.count = std::min(e.count, CountShownTo(ac, shown));
  Inventory::Entry held = e;
  held.count = e.count - shown.count;

  // THORNSWOOD (Thornswood #8405). Before the gamemode is asked.
  if (held.count || !shown.count) {
    CheckCanGive({ held }, &ac);
  }
  if (shown.count) {
    ac.CheckItemsAdmission(ac.GetInventory(), { shown });
    if (!ac.GetInventory().CanAddItems({ shown })) {
      throw std::runtime_error(fmt::format(
        "MpObjectReference::TakeItem - {:#x} can't take the entry shown in "
        "{:#x}: a stack would pass its limit",
        ac.GetFormId(), GetFormId()));
    }
    TakeItemEvent takeShownEvent(&ac, this, shown, true);
    if (!takeShownEvent.Fire(GetParent())) {
      return false;
    }
    if (!held.count) {
      return true;
    }
  }

  TakeItemEvent takeItemEvent(&ac, this, held, false);
  return takeItemEvent.Fire(GetParent());
}

bool MpObjectReference::HasOpen(const MpActor& actor) const
{
  if (this->occupant == &actor) {
    return true;
  }
  const auto& open = pImpl->openContainer;
  return open &&
    std::any_of(open->openers.begin(), open->openers.end(),
                [&](const Impl::Opener& o) { return o.actor == &actor; });
}

void MpObjectReference::AddOpener(MpActor& actor)
{
  if (HasOpen(actor)) {
    return;
  }
  if (!pImpl->openContainer) {
    pImpl->openContainer = std::make_unique<Impl::OpenContainer>();
  }
  Impl::Opener opener;
  opener.actor = &actor;
  opener.destroySink =
    std::make_shared<OccupantDestroyEventSink>(*GetParent(), this);
  opener.disableSink =
    std::make_shared<OccupantDisableEventSink>(*GetParent(), this);
  actor.AddEventSink(opener.destroySink);
  actor.AddEventSink(opener.disableSink);
  pImpl->openContainer->openers.push_back(std::move(opener));
}

bool MpObjectReference::RemoveOpener(MpActor& actor)
{
  const auto& open = pImpl->openContainer;
  if (!open) {
    return false;
  }
  for (const auto& opener : open->openers) {
    if (opener.actor == &actor) {
      actor.RemoveEventSink(opener.destroySink);
      actor.RemoveEventSink(opener.disableSink);
      break;
    }
  }
  return ForgetOpener(actor);
}

bool MpObjectReference::ForgetOpener(MpActor& actor)
{
  SetGoodsShownTo(actor.GetFormId(), Inventory());
  const auto& open = pImpl->openContainer;
  if (!open) {
    return false;
  }
  const auto it =
    std::find_if(open->openers.begin(), open->openers.end(),
                 [&](const Impl::Opener& o) { return o.actor == &actor; });
  if (it == open->openers.end()) {
    return false;
  }
  open->openers.erase(it);
  if (open->openers.empty()) {
    SetOpen(false);
  }
  return true;
}

void MpObjectReference::SetGoodsShownTo(uint32_t actorId,
                                        const Inventory& goods,
                                        bool registerOnly)
{
  auto& open = pImpl->openContainer;
  if (goods.IsEmpty() && !registerOnly) {
    if (open) {
      open->goodsShown.erase(actorId);
    }
    return;
  }
  if (!open) {
    open = std::make_unique<Impl::OpenContainer>();
  }
  Inventory unowned = goods;
  for (auto& entry : unowned.entries) {
    entry.owner.reset();
  }
  open->goodsShown[actorId] = { std::move(unowned), registerOnly };
}

bool MpObjectReference::UsesGoodsRegister(uint32_t actorId) const
{
  const auto& open = pImpl->openContainer;
  if (!open) {
    return false;
  }
  const auto it = open->goodsShown.find(actorId);
  return it != open->goodsShown.end() && it->second.registerOnly;
}

void MpObjectReference::AskGoodsRegister(MpActor& actor,
                                         const Inventory::Entry& entry,
                                         bool take)
{
  // The normal events automatically grant or store the item on success,
  // including if no handler is present. Only the register can commit this
  // move. AnswerMove sends the current authoritative pack in either case.
  const auto args = nlohmann::json::array(
    { actor.GetFormId(), take, Inventory::EntryToGamemodeJson(entry) });
  CustomEvent move(GetFormId(), "onGoodsMove", args.dump());
  move.Fire(GetParent());
}

Inventory MpObjectReference::GetGoodsShownTo(uint32_t actorId) const
{
  const auto& open = pImpl->openContainer;
  if (!open) {
    return Inventory();
  }
  const auto it = open->goodsShown.find(actorId);
  return it == open->goodsShown.end() ? Inventory() : it->second.goods;
}

std::map<uint32_t, MpObjectReference::GoodsView>
MpObjectReference::GetGoodsShown() const
{
  const auto& open = pImpl->openContainer;
  return open ? open->goodsShown : std::map<uint32_t, GoodsView>();
}

uint32_t MpObjectReference::CountShownTo(const MpActor& actor,
                                         const Inventory::Entry& entry) const
{
  uint32_t count = 0;
  for (const auto& shown : GetGoodsShownTo(actor.GetFormId()).entries) {
    if (shown.EqualExceptCount(entry)) {
      count += shown.count;
    }
  }
  return count;
}

void MpObjectReference::GiveShownGoods(MpActor& taker,
                                       const Inventory::Entry& entry)
{
  auto left = GetGoodsShownTo(taker.GetFormId());
  left.RemoveItems({ entry });
  taker.AddItems({ entry });
  SetGoodsShownTo(taker.GetFormId(), left);
}

void MpObjectReference::NoteGainedItems(const std::vector<uint32_t>& before)
{
  auto world = GetParent();
  if (!world) {
    return;
  }
  for (auto itemRefId : GetInventory().References()) {
    if (std::find(before.begin(), before.end(), itemRefId) != before.end()) {
      continue;
    }
    const auto previous = world->GetItemHolder(itemRefId);
    if (previous == GetFormId()) {
      continue; // handed over to this form already (NoteLostItems)
    }
    world->SetItemHolder(itemRefId, GetFormId());
    SendContainerChanged(itemRefId, GetFormId(), previous.value_or(0));
  }
}

void MpObjectReference::NoteLostItems(const std::vector<uint32_t>& before,
                                      uint32_t handedTo)
{
  auto world = GetParent();
  if (!world) {
    return;
  }
  const auto now = GetInventory().References();
  for (auto itemRefId : before) {
    if (std::find(now.begin(), now.end(), itemRefId) != now.end() ||
        world->GetItemHolder(itemRefId) != GetFormId()) {
      continue;
    }
    if (handedTo) {
      world->SetItemHolder(itemRefId, handedTo);
      SendContainerChanged(itemRefId, handedTo, GetFormId());
      continue;
    }
    // In no other inventory and not in the world: used up.
    world->ForgetItemHolder(itemRefId);
    auto item = std::dynamic_pointer_cast<MpObjectReference>(
      world->LookupFormById(itemRefId));
    spdlog::info("{:x} no longer holds item {:x}, which went nowhere else; "
                 "it is deleted, as the game deletes a used-up item",
                 GetFormId(), itemRefId);
    if (item && !item->IsDeleted()) {
      SendContainerChanged(itemRefId, 0, GetFormId());
      item->Delete();
    }
  }
}

void MpObjectReference::LetGoOfItemReference(uint32_t itemRefId)
{
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    for (auto& entry : changeForm.inv.entries) {
      if (entry.reference == itemRefId) {
        entry.reference.reset();
      }
    }
  });
}

void MpObjectReference::SendContainerChanged(uint32_t itemRefId,
                                             uint32_t newHolderId,
                                             uint32_t oldHolderId)
{
  auto world = GetParent();
  auto item = std::dynamic_pointer_cast<MpObjectReference>(
    world->LookupFormById(itemRefId));
  if (!item) {
    return;
  }
  auto holder = [&](uint32_t id) {
    if (id) {
      if (auto form = std::dynamic_pointer_cast<MpObjectReference>(
            world->LookupFormById(id))) {
        return form->ToVarValue();
      }
    }
    return VarValue(static_cast<IGameObject*>(nullptr));
  };
  VarValue args[2] = { holder(newHolderId), holder(oldHolderId) };
  item->SendPapyrusEvent("OnContainerChanged", args, 2);
}

bool MpObjectReference::MoveOwnItem(WorldState& world, uint32_t itemRefId,
                                    MpObjectReference* to)
{
  const auto holderId = world.GetItemHolder(itemRefId);
  auto item = std::dynamic_pointer_cast<MpObjectReference>(
    world.LookupFormById(itemRefId));
  if (!holderId || !item || item->IsDeleted()) {
    return false;
  }
  if (to && *holderId == to->GetFormId()) {
    return true;
  }
  if (*holderId == 0) {
    // In the world: picked up into to, or (to nowhere) taken out of it.
    if (to) {
      Inventory::ExtraData extra;
      if (auto& pickupExtra = item->GetPickupExtra()) {
        extra = *pickupExtra;
      }
      extra.reference = itemRefId;
      to->AddItems({ Inventory::Entry(item->GetBaseId(), 1, extra) });
    } else {
      world.ForgetItemHolder(itemRefId);
      item->Delete();
    }
    item->Disable();
    return true;
  }
  auto from = std::dynamic_pointer_cast<MpObjectReference>(
    world.LookupFormById(*holderId));
  if (!from) {
    return false;
  }
  const auto& entries = from->GetInventory().entries;
  auto it = std::find_if(entries.begin(), entries.end(), [&](auto& entry) {
    return entry.reference == itemRefId && entry.count;
  });
  if (it == entries.end()) {
    return false;
  }
  Inventory::Entry entry = *it;
  entry.count = 1;
  from->RemoveItems({ entry }, to);
  return true;
}

void MpObjectReference::SetRelootTime(
  std::chrono::system_clock::duration newRelootTime)
{
  relootTimeOverride = newRelootTime;
}

void MpObjectReference::SetChanceNoneOverride(uint8_t newChanceNone)
{
  chanceNoneOverride.reset(new uint8_t(newChanceNone));
}

void MpObjectReference::SetCellOrWorld(const FormDesc& newWorldOrCell)
{
  SetCellOrWorldObsolete(newWorldOrCell);
  ForceSubscriptionsUpdate();
}

void MpObjectReference::SetActivationBlocked(bool blocked)
{
  // TODO: Save
  activationBlocked = blocked;
}

void MpObjectReference::ForceSubscriptionsUpdate()
{
  auto worldState = GetParent();
  // THORNSWOOD (Thornswood #8917). A plugin's reference stays on the grid
  // while it is off, as Disable leaves it: everybody's own game holds one, so
  // who is near has to be told that it is off, and that it goes on. One that
  // was off when it was made (placed so, or saved so) never got onto the
  // grid, so nobody near heard a script switch it on.
  if (!worldState || (IsDisabled() && (!IsEspmForm() || AsActor()))) {
    return;
  }

  auto worldOrCell = GetCellOrWorld().ToFormId(worldState->espmFiles);
  auto pos = GetGridPos(GetPos());

  // THORNSWOOD (Thornswood #9055, after upstream SkyMP pull request 2508).
  // Pairings are worked out from the grid: whom this reference left is who
  // was around the cell it was last in and is not around the new one, and
  // only who came into range is paired. No reference keeps a set of its
  // listeners or emitters to compare with any more (see actorListenerArray).
  //
  // A step from one cell to the next on the grid changes only who came and
  // went. Every other call is a refresh: the reference comes back on the
  // grid (enabled, another cell or world, a new connection, a load) or what
  // it may be paired with changed where it stands (a face stored, server
  // control taken or given back). A refresh weighs everyone around it again
  // and pairs or unpairs each as the rules now say, as the comparison with
  // the kept sets did.
  const bool movesCell = onGrid && gridSpot &&
    gridSpot->worldOrCell == worldOrCell &&
    (gridSpot->x != pos.first || gridSpot->y != pos.second);
  const bool stays = onGrid && gridSpot &&
    gridSpot->worldOrCell == worldOrCell && gridSpot->x == pos.first &&
    gridSpot->y == pos.second;
  const bool enters = !stays && !movesCell;
  const std::vector<MpObjectReference*> was =
    stays ? std::vector<MpObjectReference*>{} : NeighboursOfGridSpot();

  worldState->grids[worldOrCell].grid->Move(this, pos.first, pos.second);
  gridSpot = GridSpot{ worldOrCell, pos.first, pos.second };
  onGrid = true;

  // A server NPC does not stream the world in (#6253): it is paired only
  // with what is loaded already.
  const auto actor = AsActor();
  const bool serverNpc = actor && actor->IsServerControlled();
  // THORNSWOOD (Thornswood #8917). A person's game starts from the plugins:
  // it is told what was switched in this cell or world before they came.
  // What the cells loaded below bring to light, WorldState tells them itself
  // (NoteEnableParent).
  if (enters && actor && actor->GetUserId() != Networking::InvalidUserId) {
    worldState->TellSwitchedEnableParents(*actor, worldOrCell);
  }
  const auto& around = serverNpc
    ? worldState->GetLoadedNeighborsByPosition(worldOrCell, pos.first,
                                               pos.second)
    : worldState->GetNeighborsByPosition(worldOrCell, pos.first, pos.second);
  // Copied: pairing sends Papyrus events, whose scripts may move references
  // and so change the grid's sets while this goes through them.
  const std::vector<MpObjectReference*> now(around.begin(), around.end());

  const std::less<MpObjectReference*> order;
  auto isNow = [&](MpObjectReference* ref) {
    return std::binary_search(now.begin(), now.end(), ref, order);
  };

  std::vector<MpObjectReference*> left;
  std::set_difference(was.begin(), was.end(), now.begin(), now.end(),
                      std::back_inserter(left), order);
  // An actor that hears this one from outside the cells around it: it was
  // paired while it was off the grid, or it left the grid since.
  for (MpActor* listener : actorListenerArray) {
    if (!isNow(listener)) {
      left.push_back(listener);
    }
  }
  for (auto other : left) {
    Unsubscribe(this, other);
    // Unsubscribe from self is NEEDED. See comment below
    if (this != other)
      Unsubscribe(other, this);
  }

  for (auto other : now) {
    if (movesCell && std::binary_search(was.begin(), was.end(), other, order)) {
      continue;
    }
    if (MayPair(this, other)) {
      Subscribe(this, other);
      // Note: Self-subscription is OK this check is performed as we don't
      // want to self-subscribe twice! We have already been subscribed to
      // self in the last line of code
      if (this != other)
        Subscribe(other, this);
    } else {
      Unsubscribe(this, other);
      if (this != other)
        Unsubscribe(other, this);
    }
  }

  everSubscribedOrListened = true;
}

std::vector<MpObjectReference*> MpObjectReference::NeighboursOfGridSpot()
  const
{
  auto worldState = GetParent();
  if (!worldState || !gridSpot) {
    return {};
  }
  auto it = worldState->grids.find(gridSpot->worldOrCell);
  if (it == worldState->grids.end()) {
    return {};
  }
  const auto& around =
    it->second.grid->GetNeighboursByPosition(gridSpot->x, gridSpot->y);
  return std::vector<MpObjectReference*>(around.begin(), around.end());
}

bool MpObjectReference::IsListenerOf(const MpObjectReference* emitter,
                                     const MpObjectReference* listener)
{
  const auto& array = emitter->actorListenerArray;
  return std::find(array.begin(), array.end(), listener) != array.end();
}

bool MpObjectReference::MayPair(const MpObjectReference* a,
                                const MpObjectReference* b)
{
  // Thornswood #6253. Two server NPCs are not paired: neither has a client
  // to be told of the other.
  if (a == b) {
    return true;
  }
  const auto actorA = a->AsActor();
  const auto actorB = b->AsActor();
  return !(actorA && actorB && actorA->IsServerControlled() &&
           actorB->IsServerControlled());
}

void MpObjectReference::SetPrimitive(const NiPoint3& boundsDiv2,
                                     Primitive::Shape shape)
{
  pImpl->primitive = { Primitive::CreateVolume(GetPos(), GetAngleRadians(),
                                               boundsDiv2, shape) };
  pImpl->primitiveInModel = false;
}

void MpObjectReference::SetModelTriggers(
  const std::vector<Primitive::ModelTrigger>& triggers)
{
  pImpl->primitive.clear();
  for (const auto& trigger : triggers) {
    pImpl->primitive.push_back(
      Primitive::CreateVolume(GetPos(), GetAngleRadians(), trigger.halfSizes,
                              trigger.shape, trigger.center, trigger.planes));
  }
  pImpl->primitiveInModel = !triggers.empty();
}

NiPoint3 MpObjectReference::GetAngleRadians() const
{
  // THORNSWOOD (Thornswood #9070). GetAngle() is in degrees and the volume
  // is built from radians; passing degrees turned every trigger box by a
  // different wrong amount (about 67 degrees on the one upstream measured).
  static const float kDegreesToRadians = std::acos(-1.f) / 180.f;
  const NiPoint3& angle = GetAngle();
  return { angle.x * kDegreesToRadians, angle.y * kDegreesToRadians,
           angle.z * kDegreesToRadians };
}

void MpObjectReference::UpdateHoster(uint32_t newHosterId)
{
  auto hostedMsg = CreatePropertyMessage_(this, "isHostedByOther", "true");
  auto notHostedMsg = CreatePropertyMessage_(this, "isHostedByOther", "false");
  // THORNSWOOD (Thornswood #6252). Each person near it is told, once, what
  // is true for that person. An NPC near it was told too, and its answer,
  // worked out for the NPC, went on to the person hosting that NPC: the
  // person who had just taken this one heard "hosted by another" after
  // "yours", in whatever order the listeners came.
  for (auto listener : this->GetActorListeners()) {
    if (listener->GetUserId() == Networking::InvalidUserId) {
      continue;
    }
    if ((AsActor() && AsActor()->IsServerControlled()) ||
        (newHosterId != 0 && newHosterId != listener->GetFormId())) {
      listener->SendToUser(hostedMsg, true);
    } else {
      listener->SendToUser(notHostedMsg, true);
    }
  }
}

void MpObjectReference::SendIsHostedByOther(MpActor& listener,
                                            bool hostedByOther)
{
  auto msg = CreatePropertyMessage_(this, "isHostedByOther",
                                    hostedByOther ? "true" : "false");
  listener.GetActorToSendTo().SendToUser(msg, true);
}

void MpObjectReference::SetPropertyValueDump(const std::string& propertyName,
                                             const std::string& valueDump,
                                             bool isVisibleByOwner,
                                             bool isVisibleByNeighbor)
{
  if (propertyName == kFerryDeckMarker) {
    throw std::runtime_error("Ferry deck markers are set only when placing a deck");
  }
  if (propertyName == kInventoryReceiptProperty) {
    throw std::runtime_error("Inventory receipts require an atomic transaction");
  }
  pImpl->setPropertyCalled = true;
  // THORNSWOOD (Thornswood #6247). A value set to what it already holds
  // changes nothing, so nothing is saved and nobody is told: before this,
  // each such set was a reliable message to everybody near and a save.
  if (GetDynamicFields().GetValueDump(propertyName) == valueDump) {
    return;
  }
  auto msg = CreatePropertyMessage_(this, propertyName.c_str(), valueDump);
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.dynamicFields.SetValueDump(propertyName, valueDump);
  });
  if (isVisibleByNeighbor) {
    SendMessageToActorListeners(msg, true);
  } else if (isVisibleByOwner) {
    if (auto ac = AsActor()) {
      ac->GetActorToSendTo().SendToUser(msg, true);
    }
  }
}

void MpObjectReference::SetSessionPropertyValueDump(
  const std::string& propertyName, const std::string& valueDump,
  bool isVisibleByOwner, bool isVisibleByNeighbor)
{
  if (!AsActor()) {
    throw std::runtime_error(
      "A session property belongs to the person on an actor, and " +
      propertyName + " was set on a form that is not one");
  }
  if (pImpl->sessionFields.GetValueDump(propertyName) == valueDump) {
    return;
  }
  auto msg = CreatePropertyMessage_(this, propertyName.c_str(), valueDump);
  pImpl->sessionFields.SetValueDump(propertyName, valueDump);
  if (isVisibleByNeighbor) {
    SendMessageToActorListeners(msg, true);
  } else if (isVisibleByOwner) {
    AsActor()->GetActorToSendTo().SendToUser(msg, true);
  }
}

const std::string& MpObjectReference::GetSessionPropertyValueDump(
  const std::string& propertyName) const
{
  return pImpl->sessionFields.GetValueDump(propertyName);
}

void MpObjectReference::ForgetSessionProperties()
{
  pImpl->sessionFields = DynamicFields();
}

// ONE SHOT, 23 Dec 2026, deleted in the next release (Thornswood #8157).
bool MpObjectReference::ForgetSavedPropertyValue(
  const std::string& propertyName)
{
  bool found = false;
  DynamicFields kept;
  ChangeForm().dynamicFields.ForEachValueDump(
    [&](const std::string& name, const std::string& valueDump) {
      if (name == propertyName) {
        found = true;
      } else {
        kept.SetValueDump(name, valueDump);
      }
    });
  if (!found) {
    return false;
  }
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.dynamicFields = std::move(kept);
  });
  return true;
}

void MpObjectReference::SetTeleportFlag(bool value)
{
  pImpl->teleportFlag = value;
}

void MpObjectReference::SetPosAndAngleSilent(const NiPoint3& pos,
                                             const NiPoint3& rot)
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) {
      changeForm.position = pos;
      changeForm.angle = rot;
    },
    Mode::NoRequestSave);
}

void MpObjectReference::Delete()
{
  if (IsEspmForm()) {
    spdlog::warn("MpObjectReference::Delete {:x} - Attempt to delete non-FF "
                 "object, ignoring",
                 GetFormId());
    return;
  }

  if (const auto actor = AsActor()) {
    actor->RemoveAshPile(); // Thornswood #9919
  }

  // THORNSWOOD (Thornswood #9567). A character deleted in the running world
  // (its owner deleting it at the character choice, or staff deleting the
  // person) keeps nothing in its saved record but its own form id and the
  // mark that it is deleted. Until this the record kept the whole character
  // (its face, name, inventory, account's profile id and every property the
  // gamemode set on it) until a new character happened to be given its id,
  // because the save storages can only write a record, never take one out;
  // so the box's start script deleted the record files before the engine
  // ran, and a delete waited for a restart. PartOne skips a deleted record
  // as it loads the world, so nothing reads what was taken out. A character
  // is a reference with a profile id; any other reference keeps its record.
  if (ChangeForm().profileId >= 0) {
    ForgetProfileIndex();
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      MpChangeFormREFR kept;
      kept.recType = changeForm.recType;
      kept.formDesc = changeForm.formDesc;
      kept.baseDesc = changeForm.baseDesc;
      kept.isDeleted = true;
      changeForm = std::move(kept);
    });
  } else {
    EditChangeForm(
      [&](MpChangeFormREFR& changeForm) { changeForm.isDeleted = true; });
  }
  if (auto world = GetParent()) {
    world->scriptAddedForms.ForgetReference(GetFormId());
  }
  RemoveFromGridAndUnsubscribeAll();
}

// THORNSWOOD (Thornswood #9567). WorldState::GetActorsByProfileId answers
// from actorIdByProfileId, which only RegisterProfileId wrote: a character
// destroyed in the running world stayed in it, so the gamemode was handed
// an id that no longer exists (mp.get on it throws) until the next start
// built the index again from the records it loaded.
void MpObjectReference::ForgetProfileIndex()
{
  auto worldState = GetParent();
  auto profileId = ChangeForm().profileId;
  if (!worldState || profileId <= 0) {
    return;
  }
  auto it = worldState->actorIdByProfileId.find(profileId);
  if (it != worldState->actorIdByProfileId.end()) {
    it->second.erase(GetFormId());
  }
}

void MpObjectReference::SetCount(uint32_t newCount)
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.count = newCount; });
}

void MpObjectReference::SetAnimationVariableBool(
  AnimationVariableBool animationVariableBool, bool value)
{
  auto i = static_cast<size_t>(animationVariableBool);
  pImpl->animGraphHolder.boolVariables[i] = value;
}

void MpObjectReference::CheckInventoryAdmission(const Inventory& next,
                                                bool settlingMerchantCredit,
                                                const Inventory* before) const
{
  const auto actor = AsActor();
  if (!actor || !actor->IsCreatedAsPlayer()) return;
  auto world = GetParent();
  if (!world || !world->HasEspm()) return;
  const auto state = nlohmann::json::parse(
    actor->GetDynamicFields().GetValueDump("thornswoodCharacter"), nullptr, false);
  // Enable only when the matching merchant reservation flow is deployed.
  if (!state.is_object() || !state.contains("bowPolicy") || state["bowPolicy"] != 1) return;
  auto countBows = [&](const Inventory& pack) {
    uint64_t count = 0;
    for (const auto& entry : pack.entries) {
      const auto weapon = espm::Convert<espm::WEAP>(
        world->GetEspm().GetBrowser().LookupById(entry.baseId).rec);
      if (!weapon) continue;
      const auto data = weapon->GetData(world->GetEspmCache());
      if (data.weapDNAM && (data.weapDNAM->animType == espm::WEAP::AnimType::Bow ||
                           data.weapDNAM->animType == espm::WEAP::AnimType::Crossbow)) {
        count += entry.count;
      }
    }
    return count;
  };
  const uint64_t limit = actor->HasSkillUnlock("bow") ? 2 : 1;
  const auto oldCount = countBows(before ? *before : GetInventory());
  const auto nextCount = countBows(next);
  const auto reservation = nlohmann::json::parse(
    actor->GetDynamicFields().GetValueDump("thornswoodBowReservation"), nullptr, false);
  if (nextCount > oldCount && !reservation.is_null() && !settlingMerchantCredit) {
    throw std::runtime_error("Your merchant purchase is still being delivered. Wait before taking another bow.");
  }
  if (nextCount > std::max(limit, oldCount)) {
    throw std::runtime_error("Your pack cannot carry another bow. Store one first or unlock Carry a second bow.");
  }
}

void MpObjectReference::CheckItemsAdmission(const Inventory& before,
  const std::vector<Inventory::Entry>& additions) const
{
  const auto actor = AsActor();
  if (!actor || !actor->IsCreatedAsPlayer()) return;
  auto next = before;
  next.AddItems(additions);
  CheckInventoryAdmission(next, false, &before);
}

void MpObjectReference::SetInventory(const Inventory& inv)
{
  CheckInventoryAdmission(inv);
  // THORNSWOOD (Thornswood #6717). An actor's equipment record loses, in the
  // same edit, any worn piece the new pack no longer holds. See
  // MpActor::DropWornPiecesThePackLacks.
  auto actor = AsActor();
  bool recordChanged = false;
  const auto heldBefore = GetInventory().References();
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.baseContainerAdded = true;
    changeForm.inv = inv;
    if (actor) {
      recordChanged = MpActor::DropWornPiecesThePackLacks(changeForm.equipment,
                                                          changeForm.inv);
    }
  });
  NoteGainedItems(heldBefore);
  NoteLostItems(heldBefore);
  SendInventoryUpdate();
  if (recordChanged) {
    actor->PublishEquipment();
  }
}

namespace {
// Only committed server inventory transactions write these private counters.
constexpr const char* kCommittedActivity = "thornswoodCommittedActivity";
constexpr uint64_t kMaxActivity = 9007199254740991ULL;
void AddActivity(DynamicFields& fields, const char* field, uint64_t amount)
{
  auto doc = nlohmann::json::parse(fields.GetValueDump(kCommittedActivity), nullptr, false);
  if (!doc.is_object()) doc = nlohmann::json::object();
  uint64_t old = 0;
  if (doc.contains(field) && doc[field].is_number_unsigned()) {
    old = std::min(doc[field].get<uint64_t>(), kMaxActivity);
  }
  doc[field] = old + std::min(amount, kMaxActivity - old);
  fields.SetValueDump(kCommittedActivity, doc.dump());
}
}

bool MpObjectReference::SetInventoriesTogether(MpObjectReference& first,
                                               const Inventory& firstInventory,
                                               MpObjectReference& second,
                                               const Inventory& secondInventory,
                                               uint32_t saleKind)
{
  if (saleKind > 3) throw std::runtime_error("Invalid sale kind");
  if (&first == &second) {
    throw std::runtime_error(
      "SetInventoriesTogether - one reference given twice");
  }
  auto world = first.GetParent();
  if (!world || world != second.GetParent()) {
    throw std::runtime_error(
      "SetInventoriesTogether - the references are not in one world");
  }
  if (first.blockSaving || second.blockSaving) {
    return false;
  }
  first.CheckInventoryAdmission(firstInventory);
  second.CheckInventoryAdmission(secondInventory);

  struct Side
  {
    MpObjectReference& ref;
    Inventory inventory;
    Equipment equipment;
    std::optional<DynamicFields> activity;
    bool recordChanged = false;
  };
  // Thornswood #8404: each pack keeps the items with their own reference it
  // held while it still holds them, and an item one pack gave up and the
  // other now holds keeps its reference there (a trade of it).
  const Inventory firstOwn =
    Inventory::KeepReferences(first.GetInventory(), firstInventory);
  const Inventory secondOwn =
    Inventory::KeepReferences(second.GetInventory(), secondInventory);
  const Inventory firstBoth = Inventory::KeepReferences(
    Inventory::ReferencesGone(second.GetInventory(), secondOwn), firstOwn);
  const Inventory secondKept = Inventory::KeepReferences(
    Inventory::ReferencesGone(first.GetInventory(), firstOwn), secondOwn);
  const std::vector<uint32_t> heldBefore[2] = {
    first.GetInventory().References(), second.GetInventory().References()
  };
  Side sides[2] = { { first, firstBoth, first.ChangeForm().equipment, std::nullopt },
                    { second, secondKept, second.ChangeForm().equipment, std::nullopt } };
  if (saleKind) {
    auto& seller = sides[saleKind == 2 ? 1 : 0];
    auto& buyer = sides[saleKind == 2 ? 0 : 1];
    constexpr uint32_t gold = 0xf;
    auto goods = [](const Inventory& inv) {
      return inv.GetTotalItemCount() - inv.GetItemCount(gold);
    };
    const auto& sellerBefore = seller.ref.GetInventory();
    const auto& buyerBefore = buyer.ref.GetInventory();
    const auto soldBefore = goods(sellerBefore), soldAfter = goods(seller.inventory);
    const auto buyerBeforeGoods = goods(buyerBefore), buyerAfterGoods = goods(buyer.inventory);
    const auto oldGold = sellerBefore.GetItemCount(gold), newGold = seller.inventory.GetItemCount(gold);
    const auto buyerOldGold = buyerBefore.GetItemCount(gold), buyerNewGold = buyer.inventory.GetItemCount(gold);
    if (!seller.ref.AsActor() || seller.ref.AsActor()->GetProfileId() <= 0 ||
        soldBefore <= soldAfter || newGold < oldGold || buyerOldGold < buyerNewGold) {
      throw std::runtime_error("Sale record does not match inventory transaction");
    }
    const uint64_t sold = soldBefore - soldAfter;
    const uint64_t receivedGold = newGold - oldGold;
    const uint64_t spentGold = buyerOldGold - buyerNewGold;
    const bool company = saleKind == 3;
    const bool valid = company
      ? buyerAfterGoods == buyerBeforeGoods && receivedGold <= spentGold
      : buyerAfterGoods >= buyerBeforeGoods && buyerAfterGoods - buyerBeforeGoods == sold &&
          receivedGold > 0 && receivedGold == spentGold;
    if (!valid) throw std::runtime_error("Sale record does not match inventory transaction");
    seller.activity = seller.ref.GetDynamicFields();
    AddActivity(*seller.activity, "sold", sold);
    AddActivity(*seller.activity, "saleGold", receivedGold);
  }
  std::vector<std::pair<MpObjectReference*, MpChangeForm>> snapshots;
  snapshots.reserve(2);
  for (auto& side : sides) {
    // The record keeps only worn pieces the new pack holds, as SetInventory
    // keeps it (Thornswood #6717).
    if (side.ref.AsActor()) {
      side.recordChanged =
        MpActor::DropWornPiecesThePackLacks(side.equipment, side.inventory);
    }
    auto snapshot = side.ref.GetChangeForm();
    snapshot.inv = side.inventory;
    snapshot.equipment = side.equipment;
    snapshot.baseContainerAdded = true;
    if (side.activity) snapshot.dynamicFields = *side.activity;
    snapshots.emplace_back(&side.ref, std::move(snapshot));
  }
  if (!world->RequestPreparedSavesTogether(std::move(snapshots))) {
    return false;
  }
  for (auto& side : sides) {
    side.ref.CommitPreparedInventoryAndEquipment(std::move(side.inventory),
                                                 std::move(side.equipment));
    if (side.activity) side.ref.CommitPreparedDynamicFields(std::move(*side.activity));
  }
  for (int i = 0; i < 2; ++i) {
    sides[i].ref.NoteGainedItems(heldBefore[i]);
  }
  for (int i = 0; i < 2; ++i) {
    sides[i].ref.NoteLostItems(heldBefore[i]);
  }

  // Both packs are set and saved. Telling each owner is done for each on its
  // own, so a failure to tell the first never keeps the second untold.
  for (auto& side : sides) {
    try {
      side.ref.SendInventoryUpdate();
      if (side.recordChanged) {
        side.ref.AsActor()->PublishEquipment();
      }
    } catch (const std::exception& error) {
      spdlog::error("SetInventoriesTogether {:x} - pack set and saved, but "
                    "its owner was not told: {}",
                    side.ref.GetFormId(), error.what());
    }
  }
  return true;
}

void MpObjectReference::ValidateTransactionInventory(const Inventory& inventory)
{
  uint64_t total = 0;
  for (const auto& entry : inventory.entries) {
    if (entry.baseId == 0 || entry.count == 0) {
      throw std::runtime_error("Invalid transaction inventory entry");
    }
    if (entry.reference) {
      // Thornswood #8404: the server's own, see Inventory::KeepReferences.
      throw std::runtime_error(
        "Transaction inventory entry names an item's reference");
    }
    total += entry.count;
    if (total > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error("Transaction inventory count exceeds its limit");
    }
  }
  auto json = inventory.ToJson();
  if (json.dump().size() > 128 * 1024 ||
      Inventory::FromJson(json).ToJson() != json) {
    throw std::runtime_error("Transaction inventory cannot round trip safely");
  }
}

const std::string& MpObjectReference::GetInventoryReceiptDump() const
{
  return GetDynamicFields().GetValueDump(kInventoryReceiptProperty);
}

bool MpObjectReference::CompareAndSetInventory(
  const Inventory& expected, const std::string& expectedReceipt,
  const Inventory& replacement, uint64_t sequence,
  const InventoryPropertyChange* property, const Inventory& received,
  uint32_t handedTo)
{
  constexpr uint64_t maxSequence = 9007199254740991;
  auto actor = AsActor();
  if (!actor || actor->GetProfileId() <= 0) {
    throw std::runtime_error("Inventory transactions require a human profile");
  }
  // Thornswood #8404: the gamemode is shown the pack without references.
  if (GetInventoryReceiptDump() != expectedReceipt ||
      GetInventory().WithoutReferences().ToJson() != expected.ToJson()) {
    return false;
  }
  auto identity = GetChangeForm().formDesc.ToString();
  uint64_t previous = 0;
  if (expectedReceipt != "null") {
    auto receipt = nlohmann::json::parse(expectedReceipt);
    if (!receipt.is_object() || receipt.size() != 3 ||
        receipt.at("actor") != identity ||
        !receipt.at("profile").is_number_integer() ||
        receipt.at("profile") != actor->GetProfileId() ||
        !receipt.at("sequence").is_number_unsigned()) {
      throw std::runtime_error("Invalid saved inventory receipt");
    }
    previous = receipt.at("sequence").get<uint64_t>();
    if (previous == 0 || previous > maxSequence) {
      throw std::runtime_error("Invalid saved inventory receipt sequence");
    }
  }
  if (sequence <= previous || sequence > maxSequence) {
    throw std::runtime_error("Inventory receipt sequence must advance");
  }
  ValidateTransactionInventory(expected);
  ValidateTransactionInventory(replacement);

  std::string nextPropertyDump;
  if (property) {
    if (property->expectedRuntimeIdentity &&
        !actor->HasRuntimeIdentity(*property->expectedRuntimeIdentity)) return false;
    const auto life = nlohmann::json::parse(
      GetDynamicFields().GetValueDump("_skympNpcLifeGeneration"));
    if (!life.is_null() && (!life.is_number_integer() || life < 0 ||
                            life > maxSequence)) {
      throw std::runtime_error("Invalid persisted inventory lifeGeneration");
    }
    if (property->expectedLifeGeneration > maxSequence ||
        property->expectedLifeGeneration != (life.is_null() ? 0 : life.get<uint64_t>())) {
      return false;
    }
    if (property->name.empty() || property->name.size() > 128 ||
        property->name == kInventoryReceiptProperty ||
        property->expectedDump.size() > 16 * 1024 ||
        property->replacementDump.size() > 16 * 1024) {
      throw std::runtime_error("Invalid inventory transaction property");
    }
    const auto expectedProperty = nlohmann::json::parse(property->expectedDump);
    nextPropertyDump = nlohmann::json::parse(property->replacementDump).dump();
    if (nextPropertyDump.size() > 16 * 1024) {
      throw std::runtime_error("Invalid inventory transaction property size");
    }
    if (nlohmann::json::parse(GetDynamicFields().GetValueDump(property->name)) !=
        expectedProperty) {
      return false;
    }
  }
  const bool settlingMerchantCredit = property &&
    property->name == "thornswoodBowReservation" && nextPropertyDump == "null" &&
    nlohmann::json::parse(property->expectedDump) == previous;
  CheckInventoryAdmission(replacement, settlingMerchantCredit);

  // Stage all three fields before publishing them together. Save submission
  // and notification can still throw after this live commit; receipts decide
  // that outcome rather than a caller compensating or repeating the write.
  // received: items with their own reference that the other side of a
  // trade gave up (Inventory::ReferencesGone), kept on the items it gave.
  Inventory nextInventory = Inventory::KeepReferences(
    received, Inventory::KeepReferences(GetInventory(), replacement));
  const auto heldBefore = GetInventory().References();
  // THORNSWOOD (Thornswood #6717). Staged with the pack, so the record never
  // names a worn piece the committed pack lacks.
  Equipment nextEquipment = actor->GetEquipment();
  const bool recordChanged =
    MpActor::DropWornPiecesThePackLacks(nextEquipment, nextInventory);
  DynamicFields nextFields = GetDynamicFields();
  if (property) {
    nextFields.SetValueDump(property->name, nextPropertyDump);
  }
  auto receipt = nlohmann::json{
    { "actor", identity }, { "profile", actor->GetProfileId() },
    { "sequence", sequence }
  }.dump();
  nextFields.SetValueDump(kInventoryReceiptProperty, receipt);
  GetParent()->RememberInventoryReceipt(*this);
  static_assert(std::is_nothrow_move_assignable_v<Inventory>);
  static_assert(std::is_nothrow_move_assignable_v<DynamicFields>);
  static_assert(std::is_nothrow_move_assignable_v<Equipment>);
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.inv = std::move(nextInventory);
    changeForm.dynamicFields = std::move(nextFields);
    if (recordChanged) {
      changeForm.equipment = std::move(nextEquipment);
    }
    changeForm.baseContainerAdded = true;
  });
  NoteGainedItems(heldBefore);
  NoteLostItems(heldBefore, handedTo);
  SendInventoryUpdate();
  if (recordChanged) {
    actor->PublishEquipment();
  }
  return true;
}

void MpObjectReference::AddItem(uint32_t baseId, uint32_t count,
                                const Inventory::ExtraData& extraData)
{
  AddItemWithCraftActivity(baseId, count, extraData, false);
}

void MpObjectReference::AddCraftedPotion(uint32_t baseId, uint32_t count,
                                         const Inventory::ExtraData& extraData)
{
  AddItemWithCraftActivity(baseId, count, extraData, extraData.made.has_value());
}

void MpObjectReference::AddItemWithCraftActivity(uint32_t baseId, uint32_t count,
                                                 const Inventory::ExtraData& extraData,
                                                 bool craftedPotion)
{
  CheckItemsAdmission(GetInventory(), { Inventory::Entry(baseId, count, extraData) });
  std::optional<DynamicFields> activity;
  if (craftedPotion && AsActor() && AsActor()->GetProfileId() > 0) {
    activity = GetDynamicFields();
    AddActivity(*activity, "potions", count);
  }
  const auto heldBefore = GetInventory().References();
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.inv.AddItems({ Inventory::Entry(baseId, count, extraData) });
    if (activity) changeForm.dynamicFields = std::move(*activity);
    changeForm.baseContainerAdded = true;
  });
  NoteGainedItems(heldBefore);
  SendInventoryUpdate();

  if (auto worldState = GetParent(); worldState->HasEspm()) {
    espm::LookupResult lookupRes =
      worldState->GetEspm().GetBrowser().LookupById(baseId);

    if (lookupRes.rec) {
      auto baseItem = VarValue(std::make_shared<EspmGameObject>(lookupRes));
      auto itemCount = VarValue(static_cast<int32_t>(count));
      auto itemReference =
        VarValue(static_cast<IGameObject*>(nullptr)); // TODO
      auto sourceContainer =
        VarValue(static_cast<IGameObject*>(nullptr)); // TODO
      VarValue args[4] = { baseItem, itemCount, itemReference,
                           sourceContainer };
      SendPapyrusEvent("OnItemAdded", args, 4);
    } else {
      spdlog::warn("MpObjectReference::AddItem - failed to lookup item {:x}",
                   baseId);
    }
  }
}

void MpObjectReference::AddItems(const std::vector<Inventory::Entry>& entries)
{
  if (entries.size() > 0) {
    CheckItemsAdmission(GetInventory(), entries);
    const auto heldBefore = GetInventory().References();
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      changeForm.inv.AddItems(entries);
      changeForm.baseContainerAdded = true;
    });
    NoteGainedItems(heldBefore);
    SendInventoryUpdate();
  }

  // for (const auto& entri : entries) {
  //   auto baseItem = VarValue(static_cast<int32_t>(entri.baseId));
  //   auto itemCount = VarValue(static_cast<int32_t>(entri.count));
  //   auto itemReference = VarValue((IGameObject*)nullptr);
  //   auto sourceContainer = VarValue((IGameObject*)nullptr);
  //   VarValue args[4] = { baseItem, itemCount, itemReference,
  //   sourceContainer
  //   }; SendPapyrusEvent("OnItemAdded", args, 4);
  // }
}

void MpObjectReference::RemoveItem(uint32_t baseId, uint32_t count,
                                   MpObjectReference* target)
{
  RemoveItems({ { baseId, count } }, target);
}

void MpObjectReference::CheckCanGive(
  const std::vector<Inventory::Entry>& wanted,
  const MpObjectReference* target, const Arrival& onArrival) const
{
  // THORNSWOOD (Thornswood #8404). Who asks names an item by what it is; an
  // item with its own reference is taken for it when the plain stacks hold
  // too few (Inventory::ResolveReferences, which throws RemoveItems's words
  // when this holds too few), and goes to the target as itself.
  const std::vector<Inventory::Entry> entries =
    GetInventory().ResolveReferences(wanted);

  // Keep inherited gear in the authoritative inventory for combat, but refuse
  // to turn it into somebody else's goods, even with an exact stack request.
  const auto actor = AsActor();
  if (target && actor && !actor->IsCreatedAsPlayer()) {
    for (const auto& entry : entries) {
      if (entry.count && entry.npcEquipment.value_or(false))
        throw std::runtime_error("Inherited NPC equipment cannot be transferred");
    }
  }
  // THORNSWOOD (Thornswood #8405). Throws RemoveItems's own words when this
  // holds too few, on a copy, so nothing changes.
  Inventory(GetInventory()).RemoveItems(entries);
  std::vector<Inventory::Entry> arriving = entries;
  if (onArrival) {
    for (auto& entry : arriving) {
      onArrival(entry);
    }
  }
  if (target && !target->GetInventory().CanAddItems(arriving)) {
    throw std::runtime_error(fmt::format(
      "MpObjectReference::RemoveItems - {:#x} can't take the entries from "
      "{:#x}: a stack would pass its limit",
      target->GetFormId(), GetFormId()));
  }
  if (target) target->CheckItemsAdmission(target->GetInventory(), arriving);
}

void MpObjectReference::RemoveItems(
  const std::vector<Inventory::Entry>& wanted, MpObjectReference* target,
  const Arrival& onArrival)
{
  // Refused before the source gives anything up, so a target that can't
  // take the entries leaves both as they were.
  CheckCanGive(wanted, target, onArrival);
  // Thornswood #8404: the stacks taken, items with their own reference
  // among them as themselves.
  const std::vector<Inventory::Entry> entries =
    GetInventory().ResolveReferences(wanted);
  const auto heldBefore = GetInventory().References();
  const auto actor = AsActor();

  // THORNSWOOD (Thornswood #6717). The record loses, in the same edit, any
  // worn piece the pack no longer holds. See
  // MpActor::DropWornPiecesThePackLacks.
  bool recordChanged = false;
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.inv.RemoveItems(entries);
    if (actor) {
      recordChanged = MpActor::DropWornPiecesThePackLacks(changeForm.equipment,
                                                          changeForm.inv);
    }
  });

  if (target) {
    std::vector<Inventory::Entry> arriving = entries;
    if (onArrival) {
      for (auto& entry : arriving) {
        onArrival(entry);
      }
    }
    target->AddItems(arriving);
  }
  NoteLostItems(heldBefore);

  SendInventoryUpdate();
  if (recordChanged) {
    actor->PublishEquipment();
  }

  if (GetBaseType() == "CONT") {
    if (GetInventory().IsEmpty()) {
      spdlog::info("MpObjectReference::RemoveItems - {:x} requesting reloot",
                   this->GetFormId());
      RequestReloot();
    }
  }
}

void MpObjectReference::RemoveAllItems(MpObjectReference* target)
{
  auto prevInv = GetInventory();
  const auto actor = AsActor();
  if (target && actor && !actor->IsCreatedAsPlayer()) {
    auto& entries = prevInv.entries;
    entries.erase(std::remove_if(entries.begin(), entries.end(),
      [](const Inventory::Entry& entry) {
        return entry.npcEquipment.value_or(false);
      }), entries.end());
  }
  RemoveItems(prevInv.entries, target);
}

void MpObjectReference::RelootContainer()
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) {
      changeForm.baseContainerAdded = false;
    },
    Mode::NoRequestSave);
  EnsureBaseContainerAdded(*GetParent()->espm);
}

void MpObjectReference::RegisterProfileId(int32_t profileId)
{
  auto worldState = GetParent();
  if (!worldState) {
    throw std::runtime_error("Not attached to WorldState");
  }

  if (profileId < 0) {
    throw std::runtime_error(
      "Negative profileId passed to RegisterProfileId, should be >= 0");
  }

  auto currentProfileId = ChangeForm().profileId;
  auto formId = GetFormId();

  if (currentProfileId > 0) {
    worldState->actorIdByProfileId[currentProfileId].erase(formId);
  }

  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.profileId = profileId; });

  if (profileId > 0) {
    worldState->actorIdByProfileId[profileId].insert(formId);
  }
}

void MpObjectReference::RegisterPrivateIndexedProperty(
  const std::string& propertyName, const std::string& propertyValueStringified)
{
  auto worldState = GetParent();
  if (!worldState) {
    throw std::runtime_error("Not attached to WorldState");
  }

  bool (*isNull)(const std::string&) = [](const std::string& s) {
    return s == "null" || s == "undefined" || s == "" || s == "''" ||
      s == "\"\"";
  };

  auto currentValueStringified =
    ChangeForm().dynamicFields.GetValueDump(propertyName);
  auto formId = GetFormId();
  if (!isNull(currentValueStringified)) {
    auto key = worldState->MakePrivateIndexedPropertyMapKey(
      propertyName, currentValueStringified);
    worldState->actorIdByPrivateIndexedProperty[key].erase(formId);
    spdlog::trace("MpObjectReference::RegisterPrivateIndexedProperty {:x} - "
                  "unregister {}",
                  formId, key);
  }

  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.dynamicFields.SetValueDump(propertyName,
                                          propertyValueStringified);
  });

  if (!isNull(propertyValueStringified)) {
    auto key = worldState->MakePrivateIndexedPropertyMapKey(
      propertyName, propertyValueStringified);
    worldState->actorIdByPrivateIndexedProperty[key].insert(formId);
    spdlog::trace(
      "MpObjectReference::RegisterPrivateIndexedProperty {:x} - register {}",
      formId, key);
  }
}

void MpObjectReference::Subscribe(MpObjectReference* emitter,
                                  MpObjectReference* listener)
{
  auto actorEmitter = emitter->AsActor();
  auto actorListener = listener->AsActor();
  if (!actorEmitter && !actorListener) {
    return;
  }

  // Keep the owner self-subscribe so the race menu can run. Skip pairing a
  // faceless player with a different actor. Objects such as flowers and
  // torches are still recorded, so they are not announced again later.
  if (actorEmitter && actorListener && emitter != listener &&
      !actorEmitter->ShouldPublishToOtherClients()) {
    return;
  }

  const bool person = listener->GetChangeForm().profileId != -1;
  const bool firstPerson = person && !emitter->pImpl->onInitEventSent;
  if (firstPerson) {
    emitter->pImpl->onInitEventSent = true;
    // THORNSWOOD (Thornswood #8192). These three happen because this
    // person came near, so they are the person each is sent for: a
    // CritterSpawn's OnLoad asks Game.GetPlayer() how far away they are.
    // THORNSWOOD (Thornswood #8402). Scripts saved before a restart had
    // their OnInit then, and keep what it set.
    const auto& savedScripts = emitter->ChangeForm().scripts;
    if (!emitter->pImpl->onInitSentPutBack &&
        (!savedScripts || savedScripts->scripts.empty())) {
      emitter->SendPapyrusEvent("OnInit", nullptr, 0, actorListener);
    }
  }
  // THORNSWOOD (Thornswood #9953). The game attaches a cell each time
  // somebody comes near it, and detaches it as the last one goes. A stone
  // turning door takes its first pose as its cell attaches, and a dart trap
  // shoots only while its cell is attached. Sent before the listener is
  // told of the reference, so a pose taken here is in what it is told.
  if (person && !emitter->pImpl->cellAttached) {
    emitter->pImpl->cellAttached = true;
    emitter->SendPapyrusEvent("OnCellAttach", nullptr, 0, actorListener);
  }
  if (firstPerson) {
    emitter->SendPapyrusEvent("OnCellLoad", nullptr, 0, actorListener);
    emitter->SendOnLoadIfShown(actorListener);
  }

  const bool hasPrimitive = emitter->HasPrimitive();

  // THORNSWOOD (Thornswood #9055). An object listener is sent nothing and
  // kept nowhere (actorListenerArray).
  if (!actorListener) {
    return;
  }

  // Already paired. Do not send CreateActor again.
  if (IsListenerOf(emitter, listener)) {
    return;
  }

  emitter->actorListenerArray.push_back(actorListener);

  // THORNSWOOD (Thornswood #8991). A trigger in the model is part of a
  // thing people see (a plate that goes down), so its reference is sent.
  if (!hasPrimitive || emitter->IsPrimitiveInModel()) {
    emitter->callbacks->subscribe(emitter, listener);
  }

  if (hasPrimitive) {
    if (!listener->emittersWithPrimitives) {
      listener->emittersWithPrimitives.reset(
        new std::map<MpObjectReference*, bool>);
    }
    listener->emittersWithPrimitives->insert({ emitter, false });
  }
}

void MpObjectReference::Unsubscribe(MpObjectReference* emitter,
                                    MpObjectReference* listener)
{
  auto actorEmitter = emitter->AsActor();
  auto actorListener = listener->AsActor();
  bool bothNonActors = !actorEmitter && !actorListener;
  if (bothNonActors) {
    return;
  }

  // THORNSWOOD (Thornswood #9055). Only an actor listener was ever paired
  // (Subscribe); one that is not paired was sent nothing to take back.
  if (!actorListener || !IsListenerOf(emitter, listener)) {
    return;
  }

  const bool hasPrimitive = emitter->HasPrimitive();

  if (!hasPrimitive || emitter->IsPrimitiveInModel()) {
    emitter->callbacks->unsubscribe(emitter, listener);
  }

  emitter->actorListenerArray.erase(
    std::remove(emitter->actorListenerArray.begin(),
                emitter->actorListenerArray.end(), actorListener),
    emitter->actorListenerArray.end());

  if (listener->GetChangeForm().profileId != -1 &&
      emitter->pImpl->cellAttached && !emitter->IsAnybodyNear()) {
    if (auto world = emitter->GetParent()) {
      world->DetachWhenNobodyNear(emitter->GetFormId());
    }
  }

  if (listener->emittersWithPrimitives && hasPrimitive) {
    listener->emittersWithPrimitives->erase(emitter);
  }

  // THORNSWOOD (Thornswood #9022). A listener that goes out of reach while
  // inside the trigger has left it: it no longer counts as inside, it is
  // sent no more OnTrigger, and the trigger hears OnTriggerLeave, as the
  // game sends it when anything leaves a trigger volume. Before this the
  // trigger kept it inside for ever, sent it OnTrigger at every step it
  // took anywhere, and never heard it leave.
  if (hasPrimitive && listener->primitivesWeAreInside &&
      listener->primitivesWeAreInside->erase(emitter) > 0) {
    if (auto wst = emitter->GetParent()) {
      auto id = emitter->GetFormId();
      auto leaverId = listener->GetFormId();
      wst->SetTimer(std::chrono::seconds(0))
        .Then([wst, id, leaverId](Viet::Void) {
          // Both by id: either may be gone by the next tick (a person who
          // logged out), and a form that is gone is sent nothing.
          auto& form = wst->LookupFormById(id);
          auto& leaverForm = wst->LookupFormById(leaverId);
          auto refr = form ? form->AsObjectReference() : nullptr;
          auto leaver = leaverForm ? leaverForm->AsObjectReference() : nullptr;
          if (!refr || !leaver) {
            // spdlog's own logger: a world with no logger attached (the
            // unit tests' PartOne) has none of its own.
            spdlog::info("OnTriggerLeave not sent: {:x} or {:x} is gone", id,
                         leaverId);
            return;
          }
          auto me = leaver->ToVarValue();
          refr->SendPapyrusEvent("OnTriggerLeave", &me, 1);
        });
    }
  }

  // THORNSWOOD (Thornswood #6247). A hoster that can no longer see the NPC
  // it hosts can no longer run it: hosting ends here, the hoster is told,
  // and everybody still near the NPC hears that nobody hosts it, so one of
  // them asks (ActionListener::OnHostAttempt). This used to wait for the
  // NPC's moves to go quiet for 2 s, which is why every game sent every
  // NPC's place every 130 ms whether it moved or not.
  // Only a pairing that was made gets here (see above).
  if (actorEmitter) {
    if (auto world = emitter->GetParent()) {
      auto it = world->hosters.find(emitter->GetFormId());
      if (it != world->hosters.end() &&
          it->second == listener->GetFormId()) {
        world->hosters.erase(it);
        actorEmitter->MarkHostAuthorityReleased();
        if (actorListener->GetUserId() != Networking::InvalidUserId) {
          HostStopMessage stop;
          stop.target = emitter->GetFormId();
          if (stop.target < 0xff000000) {
            stop.target += 0x100000000;
          }
          actorListener->SendToUser(stop, true);
        }
        emitter->UpdateHoster(0);
      }
    }
  }
}

void MpObjectReference::SetLastAnimation(const std::string& lastAnimation)
{
  // Keep the animation for nearby clients. An actor's is not in the save
  // (MpChangeForm::ToJson).
  EditChangeForm(
    [&](MpChangeForm& changeForm) {
      changeForm.lastAnimation = lastAnimation;
    },
    AsActor() ? Mode::NoRequestSave : Mode::RequestSave);
}

void MpObjectReference::NoteSwitchedByScript()
{
  if (!ChangeForm().switchedByScript) {
    EditChangeForm([](MpChangeForm& f) { f.switchedByScript = true; });
  }
}

bool MpObjectReference::HasRoomChanges() const
{
  return HasRoomChanges(ChangeForm()) && IsEspmForm() && !AsActor();
}

bool MpObjectReference::HasRoomChanges(const MpChangeForm& changeForm)
{
  const bool broken = changeForm.destructionDamage > 0.f;
  // A broken thing with a reloot of its own comes back by that, not with its
  // room: a worked-out ore vein has its ore's time (Thornswood #9001).
  if (changeForm.recType != MpChangeForm::REFR ||
      (broken && changeForm.nextRelootDatetime)) {
    return false;
  }
  return broken || changeForm.scripts || changeForm.lastAnimation ||
    changeForm.switchedByScript;
}

void MpObjectReference::PutBackAsPlaced()
{
  UnregisterForUpdate();
  if (pImpl->scriptState) {
    GetParent()->GetPapyrusVm().RemoveObject(ToGameObject());
    RemoveScripts();
    pImpl->scriptState.reset();
  }
  pImpl->scriptsInited = false;
  pImpl->onInitEventSent = false;
  pImpl->onInitSentPutBack = true;
  pImpl->onLoadEventSent = false;
  pImpl->cellAttached = false;
  activationBlocked = false;

  const bool switched = ChangeForm().switchedByScript;
  EditChangeForm([](MpChangeForm& f) {
    f.scripts.reset();
    f.lastAnimation.reset();
    f.switchedByScript = false;
  });
  if (switched) {
    GetParent()->IsPlacedDisabled(GetFormId()) ? Disable() : Enable();
  }
  MendDestruction();
  if (IsOpen()) {
    SetOpen(false);
  }
}

void MpObjectReference::SetNodeTextureSet(const std::string& node,
                                          const espm::LookupResult& textureSet,
                                          bool firstPerson)
{
  // This only changes var in database, SpSnippet is being sent in
  // PapyrusNetImmerse.cpp
  EditChangeForm([&](MpChangeForm& changeForm) {
    if (changeForm.setNodeTextureSet == std::nullopt) {
      changeForm.setNodeTextureSet = std::map<std::string, std::string>();
    }

    uint32_t textureSetId = textureSet.ToGlobalId(textureSet.rec->GetId());

    FormDesc textureSetFormDesc =
      FormDesc::FromFormId(textureSetId, GetParent()->espmFiles);

    changeForm.setNodeTextureSet->insert_or_assign(
      node, textureSetFormDesc.ToString());
  });
}

void MpObjectReference::SetNodeScale(const std::string& node, float scale,
                                     bool firstPerson)
{
  // This only changes var in database, SpSnippet is being sent in
  // PapyrusNetImmerse.cpp
  EditChangeForm([&](MpChangeForm& changeForm) {
    if (changeForm.setNodeScale == std::nullopt) {
      changeForm.setNodeScale = std::map<std::string, float>();
    }
    changeForm.setNodeScale->insert_or_assign(node, scale);
  });
}

void MpObjectReference::SetDisplayName(
  const std::optional<std::string>& newName)
{
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.displayName = newName; });
}

int MpObjectReference::GetDestructionStage() const
{
  const float damage = ChangeForm().destructionDamage;
  auto worldState = GetParent();
  if (!(damage > 0.f) || !worldState || !worldState->HasEspm()) {
    return 0;
  }
  const auto rules = Destruction::RulesFor(worldState->GetEspm(), GetBaseId());
  return rules ? Destruction::StageFor(rules->data, damage) : 0;
}

float MpObjectReference::GetDestructionDamage() const
{
  return ChangeForm().destructionDamage;
}

void MpObjectReference::SetActorCause(uint32_t actorId)
{
  pImpl->actorCause = actorId;
}

uint32_t MpObjectReference::GetActorCause() const
{
  return pImpl->actorCause;
}

// ---------------------------------------------------------------- locks --
// THORNSWOOD (Thornswood #9062). See HasLock in MpObjectReference.h.

namespace {
// Lockpick, Skyrim.esm.
constexpr uint32_t kLockpick = 0x0000000A;
// How near a person stands to a lock they opened: a container's reach.
constexpr float kLockReach = 512.f;

struct PluginLock
{
  bool present = false;
  uint8_t level = 0;
  uint32_t key = 0; // global form id, or 0
};

// The lock the plugin puts on a placed reference (REFR XLOC).
PluginLock ReadPluginLock(WorldState* world, uint32_t formId)
{
  PluginLock res;
  if (!world || !world->HasEspm() || formId >= 0xff000000) {
    return res;
  }
  auto lookupRes = world->GetEspm().GetBrowser().LookupById(formId);
  auto* record = espm::Convert<espm::REFR>(lookupRes.rec);
  if (!record) {
    return res;
  }
  auto data = record->GetData(world->GetEspmCache());
  if (!data.hasLock) {
    return res;
  }
  res.present = true;
  res.level = data.lockLevel;
  res.key = data.lockKeyId ? lookupRes.ToGlobalId(data.lockKeyId) : 0;
  return res;
}

// Only doors and containers carry locks; nothing else is read for one.
bool MayHaveLock(const MpObjectReference& refr)
{
  const auto& type = refr.GetBaseType();
  return type == "DOOR" || type == "CONT";
}

// The other half of a load door, by global form id, or 0.
uint32_t ReadTeleportDestination(const MpObjectReference& refr)
{
  auto* world = refr.GetParent();
  if (!world || !world->HasEspm() || !refr.IsEspmForm() ||
      refr.GetBaseType() != "DOOR") {
    return 0;
  }
  auto lookupRes = world->GetEspm().GetBrowser().LookupById(refr.GetFormId());
  auto* record = espm::Convert<espm::REFR>(lookupRes.rec);
  if (!record) {
    return 0;
  }
  auto data = record->GetData(world->GetEspmCache());
  if (!data.teleport || !data.teleport->destinationDoor) {
    return 0;
  }
  return lookupRes.ToGlobalId(data.teleport->destinationDoor);
}
}

MpObjectReference::LockState MpObjectReference::OwnLock() const
{
  LockState res;
  if (!MayHaveLock(*this)) {
    return res;
  }
  const auto plugin = ReadPluginLock(GetParent(), GetFormId());
  const auto& changeForm = ChangeForm();
  res.has = plugin.present || changeForm.isLocked.has_value();
  res.locked = changeForm.isLocked.value_or(plugin.present);
  res.level = changeForm.lockLevel.value_or(plugin.level);
  res.key = plugin.key;
  res.holderId = GetFormId();
  res.turned = changeForm.isLocked.has_value();
  res.leveled = changeForm.lockLevel.has_value();
  return res;
}

/*
  The lock of the far half of this load door, read without making it: from
  the reference when it is made, otherwise from its plugin and its saved
  change form. Streaming a door in must not load the far side of it.
*/
MpObjectReference::LockState MpObjectReference::PartnerLock() const
{
  LockState res;
  const uint32_t destination = ReadTeleportDestination(*this);
  auto* world = GetParent();
  if (!destination || !world) {
    return res;
  }
  if (const auto& loaded = world->LookupFormByIdNoLoad(destination)) {
    if (auto* partner = loaded->AsObjectReference()) {
      return partner->OwnLock();
    }
    return res;
  }
  const auto plugin = ReadPluginLock(world, destination);
  const MpChangeForm* saved = world->FindDeferredChangeForm(destination);
  std::optional<bool> savedLocked;
  std::optional<int32_t> savedLevel;
  if (saved) {
    savedLocked = saved->isLocked;
    savedLevel = saved->lockLevel;
  }
  res.has = plugin.present || savedLocked.has_value();
  res.locked = savedLocked.value_or(plugin.present);
  res.level = savedLevel.value_or(plugin.level);
  res.key = plugin.key;
  res.holderId = destination;
  res.turned = savedLocked.has_value();
  res.leveled = savedLevel.has_value();
  return res;
}

MpObjectReference::LockState MpObjectReference::ReadLock() const
{
  auto own = OwnLock();
  if (own.has || !MayHaveLock(*this)) {
    return own;
  }
  auto partner = PartnerLock();
  return partner.has ? partner : own;
}

/*
  The half that keeps the pair's lock, made if it is not yet, for a change
  to the lock. A lock put on a pair that had none is kept on this half.
*/
MpObjectReference& MpObjectReference::LockHolder()
{
  const auto lock = ReadLock();
  if (!lock.has || lock.holderId == GetFormId()) {
    return *this;
  }
  const auto& form = GetParent()->LookupFormById(lock.holderId);
  auto* holder = form ? form->AsObjectReference() : nullptr;
  return holder ? *holder : *this;
}

// The other half of this load door when it is made, or null.
MpObjectReference* MpObjectReference::LoadedLockPartner() const
{
  const uint32_t destination = ReadTeleportDestination(*this);
  if (!destination || !GetParent()) {
    return nullptr;
  }
  const auto& form = GetParent()->LookupFormByIdNoLoad(destination);
  return form ? form->AsObjectReference() : nullptr;
}

bool MpObjectReference::HasLock() const
{
  return ReadLock().has;
}

bool MpObjectReference::IsLocked() const
{
  const auto lock = ReadLock();
  return lock.has && lock.locked;
}

int32_t MpObjectReference::GetLockLevel() const
{
  return ReadLock().level;
}

uint32_t MpObjectReference::GetLockKey() const
{
  return ReadLock().key;
}

void MpObjectReference::SetLocked(bool locked)
{
  if (!MayHaveLock(*this)) {
    return;
  }
  // THORNSWOOD (Thornswood #10362). A lock shuts what it is put on, both
  // halves of a load door with it, before any game hears of the lock. The
  // server used to keep a door it locked as open: each game shut it with the
  // lock, was told it was open and swung it again, several times a second.
  if (locked) {
    SetOpen(false);
    if (auto* partner = LoadedLockPartner()) {
      partner->SetOpen(false);
    }
  }
  const auto lock = ReadLock();
  // Already so, or no lock to open. A plugin's lock that is asked to lock
  // is kept as turned all the same: a lock the server locks is the pair's,
  // and the far half's plugin latch (HasPluginLatch) ends with it.
  if (lock.has ? lock.locked == locked && lock.turned : !locked) {
    return;
  }
  auto& holder = LockHolder();
  holder.EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.isLocked = locked; });
  holder.SendLockProperty();
  if (auto* partner = holder.LoadedLockPartner();
      partner && partner != &holder) {
    partner->SendLockProperty();
    partner->SendLockLatchProperty();
  }
}

void MpObjectReference::SetLockLevel(int32_t level)
{
  if (!MayHaveLock(*this)) {
    return;
  }
  auto& holder = LockHolder();
  if (holder.ChangeForm().lockLevel == std::optional<int32_t>(level)) {
    return;
  }
  holder.EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.lockLevel = level; });
  // THORNSWOOD (Thornswood #9672). Every game near it is told the level,
  // so a lock a spell lowered on the server is lowered for everybody
  // (Patrick's answer B on q-9672-lowered-lock-shared), and stays so with
  // the lock (MpChangeFormREFR::lockLevel).
  holder.SendLockLevelProperty();
  if (auto* partner = holder.LoadedLockPartner();
      partner && partner != &holder) {
    partner->SendLockLevelProperty();
  }
}

void MpObjectReference::SetLockLatch(bool latch)
{
  // A door that does not teleport is one door from both sides: no latch.
  if (GetBaseType() != "DOOR" || ChangeForm().lockLatch == latch ||
      (latch && ReadTeleportDestination(*this) == 0)) {
    return;
  }
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.lockLatch = latch; });
  SendLockLatchProperty();
}

bool MpObjectReference::HasLockLatch() const
{
  if (ReadTeleportDestination(*this) == 0) {
    return false;
  }
  return ChangeForm().lockLatch || HasPluginLatch();
}

/*
  Thornswood #9550. This half of a load door has no lock of its own, and the
  far half holds the lock its plugin placed, untouched by the server. The
  game reads that lock for both halves (one lock for both, measured on
  Thornswood #7029), so without this a barred door (Requires Key, on its
  outside half only) was shut from inside as well, for good.
*/
bool MpObjectReference::HasPluginLatch() const
{
  if (!MayHaveLock(*this) || OwnLock().has) {
    return false;
  }
  const auto partner = PartnerLock();
  return partner.has && !partner.turned;
}

void MpObjectReference::SendLockLevelProperty()
{
  SendMessageToActorListeners(
    CreatePropertyMessage_(this, "lockLevel",
                           std::to_string(ReadLock().level)),
    true);
}

void MpObjectReference::SendLockLatchProperty()
{
  SendMessageToActorListeners(
    CreatePropertyMessage_(this, "lockLatch", HasLockLatch() ? "true" : "false"),
    true);
}

bool MpObjectReference::OpenLock(MpActor& actor, bool tellRefused)
{
  const auto lock = ReadLock();
  if (!lock.has || !lock.locked) {
    return true;
  }

  const char* refused = nullptr;
  const bool hasKey =
    lock.key && actor.GetInventory().GetItemCount(lock.key) > 0;
  // Thornswood #9672. A spell that gives a perk whose Activate entry opens
  // this lock (Odin's Ondusi's Opening, Apprentice level or lower, and
  // Unhinging, Adept or lower), cast within its time: the server kept the
  // perk from the cast it checked (MpActor::GiveSpellPerk), and the entry's
  // conditions are asked of this lock here. It still needs the lockpicking
  // unlock (Patrick, 21 Dec 2026, B on q-9672-spell-needs-picking), and it
  // uses no lockpick.
  auto spellOpens = [&] {
    auto* world = GetParent();
    if (!world || !world->HasEspm()) {
      return false;
    }
    for (uint32_t perkId : actor.GetSpellPerks(world->GetTimerNow())) {
      if (PerkEntryPoints::ActivateEntryHolds(actor, perkId, *this)) {
        return true;
      }
    }
    return false;
  };
  bool bySpell = false;
  if (actor.IsDisabled() || actor.IsDead()) {
    refused = "they are not in the world";
  } else if (!(actor.GetCellOrWorld() == GetCellOrWorld()) ||
             (actor.GetPos() - GetPos()).SqrLength() >
               kLockReach * kLockReach) {
    refused = "they are not at it";
  } else if (!hasKey && !actor.HasSkillUnlock("locks")) {
    refused = "they have not unlocked lockpicking";
  } else if (!hasKey && lock.level >= kLockRequiresKey) {
    refused = "it needs its key and they do not carry it";
  } else if (!hasKey && actor.GetInventory().GetItemCount(kLockpick) == 0) {
    bySpell = spellOpens();
    if (!bySpell) {
      refused = "they carry no lockpick and not its key, and no spell of "
                "theirs opens it";
    }
  }

  if (refused) {
    spdlog::info("MpObjectReference::OpenLock {:x} - the lock stays shut for "
                 "{:x}: {}",
                 GetFormId(), actor.GetFormId(), refused);
    if (tellRefused) {
      SendLockPropertyTo(actor);
    }
    return false;
  }

  const auto how = hasKey ? LockOpenedEvent::How::kKey
    : bySpell             ? LockOpenedEvent::How::kSpell
                          : LockOpenedEvent::How::kLockpick;
  spdlog::info("MpObjectReference::OpenLock {:x} - opened by {:x} with {}",
               GetFormId(), actor.GetFormId(),
               hasKey      ? "its key"
                 : bySpell ? "a spell"
                           : "a lockpick");
  SetLocked(false);
  LockOpenedEvent(GetFormId(), actor.GetFormId(), how).Fire(GetParent());
  return true;
}

uint32_t MpObjectReference::BreakLockpicks(MpActor& actor, uint32_t count)
{
  const char* refused = nullptr;
  const uint64_t carried = actor.GetInventory().GetItemCount(kLockpick);
  if (count == 0) {
    refused = "no pick broke";
  } else if (actor.IsDisabled() || actor.IsDead()) {
    refused = "they are not in the world";
  } else if (!(actor.GetCellOrWorld() == GetCellOrWorld()) ||
             (actor.GetPos() - GetPos()).SqrLength() >
               kLockReach * kLockReach) {
    refused = "they are not at it";
  } else if (!actor.HasSkillUnlock("locks")) {
    // Older clients could start the minigame without the skill (#11279).
    refused = "they have not unlocked lockpicking";
  } else if (carried == 0) {
    refused = "they carry no lockpick";
  }

  if (refused) {
    spdlog::info("MpObjectReference::BreakLockpicks {:x} - nothing taken "
                 "from {:x}: {}",
                 GetFormId(), actor.GetFormId(), refused);
    return 0;
  }

  const auto taken = static_cast<uint32_t>(std::min<uint64_t>(count, carried));
  actor.RemoveItem(kLockpick, taken, nullptr);
  spdlog::info("MpObjectReference::BreakLockpicks {:x} - {} lockpick(s) "
               "broke for {:x}",
               GetFormId(), taken, actor.GetFormId());
  return taken;
}

// What a game is told of this reference's lock: true or false, or null for
// one with no lock (the game then leaves its own copy as it is).
std::string MpObjectReference::LockPropertyDump() const
{
  const auto lock = ReadLock();
  if (!lock.has) {
    return "null";
  }
  return lock.locked ? "true" : "false";
}

void MpObjectReference::SendLockProperty()
{
  SendMessageToActorListeners(
    CreatePropertyMessage_(this, "isLocked", LockPropertyDump()), true);
}

void MpObjectReference::SendLockPropertyTo(MpActor& actor)
{
  if (actor.GetUserId() == Networking::InvalidUserId) {
    return;
  }
  actor.SendToUser(
    CreatePropertyMessage_(this, "isLocked", LockPropertyDump()), true);
}

void MpObjectReference::SendDestructionProperty()
{
  const nlohmann::json value = { { "stage", GetDestructionStage() },
                                 { "damage", GetDestructionDamage() } };
  SendMessageToActorListeners(
    CreatePropertyMessage_(this, "destruction", value.dump()), true);
}

bool MpObjectReference::DamageObject(float damage,
                                     Destruction::DamageKind kind)
{
  if (!std::isfinite(damage) || damage <= 0.f) {
    return false;
  }
  auto worldState = GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return false;
  }
  const auto rules = Destruction::RulesFor(worldState->GetEspm(), GetBaseId());
  if (!rules) {
    return false;
  }
  const auto& data = rules->data;

  const float before = ChangeForm().destructionDamage;
  const int oldStage = Destruction::StageFor(data, before);
  // A stage that ignores damage from outside refuses a hit or an explosion
  // while the reference is in it, and so does the next stage before the
  // reference reaches it: an oil pool or an ore vein ignores weapons from
  // the start and only its script damages it (measured in the masters,
  // Thornswood #8582). A destroyed stage still takes damage: a burning oil
  // pool's first stage is destroyed and burns itself down.
  if (kind == Destruction::DamageKind::External &&
      !Destruction::TakesExternalDamage(data, oldStage)) {
    return false;
  }

  float after = before + damage;
  if (data.health > 0) {
    after = std::min(after, static_cast<float>(data.health));
  }
  int newStage = Destruction::StageFor(data, after);
  // A stage that caps damage is not passed in the same blow that reached it.
  for (int stage = oldStage + 1; stage < newStage; ++stage) {
    const auto* entry = Destruction::StageData(data, stage);
    if (entry && (entry->flags & espm::DestructionStage::CapDamage)) {
      after = Destruction::DamageToReach(data, stage);
      newStage = stage;
      break;
    }
  }
  if (after <= before) {
    return false;
  }

  // Scripts the stages wake may delete or disable this reference.
  const auto keep = worldState->LookupFormById(GetFormId());
  if (keep.get() != this) {
    return false;
  }

  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.destructionDamage = after; });

  if (newStage == oldStage) {
    return true;
  }

  spdlog::info("MpObjectReference::DamageObject {:x} - destruction stage {} "
               "to {} ({} of {} health taken)",
               GetFormId(), oldStage, newStage, after, data.health);
  SendDestructionProperty();

  for (int stage = oldStage + 1; stage <= newStage; ++stage) {
    if (worldState->LookupFormById(GetFormId()).get() != this) {
      break;
    }
    const auto* entry = Destruction::StageData(data, stage);
    if (!entry) {
      continue;
    }
    if (entry->explosion) {
      // The clients set off the stage's own explosion themselves when they
      // show the stage (the game's destruction), so only its effects on
      // what the server owns are dealt here.
      Explosions::Detonate(*this,
                           rules->base.ToGlobalId(entry->explosion),
                           GetActorCause(), /*tellClients=*/false);
    }
    if (entry->flags & espm::DestructionStage::Disable) {
      Disable();
    }
    VarValue args[2] = { VarValue(stage - 1), VarValue(stage) };
    SendPapyrusEvent("OnDestructionStageChanged", args, 2);
  }

  if (worldState->LookupFormById(GetFormId()).get() == this) {
    ArmDestructionSelfDamage();
    // THORNSWOOD (Thornswood #8918). The gamemode answers the first
    // OnDestructionStageChanged with this reference's reloot time; from now
    // the reference comes back when it has passed (DoReloot). RequestReloot
    // asks once: a reloot already on its way is left as it is.
    if (relootTimeOverride &&
        *relootTimeOverride > std::chrono::system_clock::duration::zero()) {
      RequestReloot(*relootTimeOverride);
    }
  }
  return true;
}

void MpObjectReference::ClearDestruction()
{
  if (ChangeForm().destructionDamage == 0.f) {
    return;
  }
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.destructionDamage = 0.f; });
  SendDestructionProperty();
}

void MpObjectReference::ArmDestructionSelfDamage()
{
  if (pImpl->destructionSelfDamageArmed) {
    return;
  }
  auto worldState = GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return;
  }
  const auto rules = Destruction::RulesFor(worldState->GetEspm(), GetBaseId());
  if (!rules) {
    return;
  }
  if (DestructionSelfDamagePerSecond() <= 0.f) {
    return;
  }
  pImpl->destructionSelfDamageArmed = true;
  worldState->SetTimer(std::chrono::seconds(1))
    .Then([worldState, formId = GetFormId(), self = this](Viet::Void) {
      // The same reference, not one made again with its id since.
      auto form = worldState->LookupFormById(formId);
      if (form.get() != self) {
        return;
      }
      self->pImpl->destructionSelfDamageArmed = false;
      // The rate of the stage it is in now (Thornswood #8918): a reference
      // mended in the second since (ClearDestruction, a reloot) is undamaged
      // and takes none.
      const float perSecond = self->DestructionSelfDamagePerSecond();
      if (perSecond > 0.f) {
        self->DamageObject(perSecond, Destruction::DamageKind::Self);
      }
      if (worldState->LookupFormById(formId).get() == self) {
        self->ArmDestructionSelfDamage();
      }
    });
}

float MpObjectReference::DestructionSelfDamagePerSecond() const
{
  auto worldState = GetParent();
  if (!worldState || !worldState->HasEspm() ||
      !(GetDestructionDamage() > 0.f)) {
    return 0.f;
  }
  const auto rules = Destruction::RulesFor(worldState->GetEspm(), GetBaseId());
  if (!rules) {
    return 0.f;
  }
  const auto* entry = Destruction::StageData(
    rules->data, Destruction::StageFor(rules->data, GetDestructionDamage()));
  return entry && entry->selfDamagePerSecond > 0
    ? static_cast<float>(entry->selfDamagePerSecond)
    : 0.f;
}

void MpObjectReference::PutDestructionBack()
{
  if (MendDestruction() &&
      GetParent()->LookupFormById(GetFormId()).get() == this) {
    SendPapyrusEvent("OnReset");
  }
}

bool MpObjectReference::MendDestruction()
{
  if (!(GetDestructionDamage() > 0.f)) {
    return false;
  }
  auto worldState = GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return false;
  }

  // Whether a stage it reached disabled it, read before it is mended.
  bool disabledByDestruction = false;
  if (const auto rules =
        Destruction::RulesFor(worldState->GetEspm(), GetBaseId())) {
    const int reached = GetDestructionStage();
    for (int stage = 1; stage <= reached; ++stage) {
      const auto* entry = Destruction::StageData(rules->data, stage);
      if (entry && (entry->flags & espm::DestructionStage::Disable)) {
        disabledByDestruction = true;
      }
    }
  }

  spdlog::info("MpObjectReference::MendDestruction {:x} - stage {} "
               "mended{}",
               GetFormId(), GetDestructionStage(),
               disabledByDestruction ? ", shown again" : "");
  pImpl->actorCause = 0;
  ClearDestruction();

  // Back as its plugin places it: shown, unless the plugin places it
  // disabled. Every game near it is told, as Papyrus Enable tells them.
  const bool placedDisabled = worldState->IsPlacedDisabled(GetFormId());
  if (disabledByDestruction && IsDisabled() && !placedDisabled) {
    Enable();
    if (IsEspmForm() && !AsActor()) {
      const std::vector<std::optional<
        std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
        noArguments;
      for (auto listener : GetActorListeners()) {
        SpSnippet("ObjectReference", "Enable", noArguments, GetFormId())
          .Execute(listener, SpSnippetMode::kNoReturnResult);
      }
    }
  }
  return true;
}

std::set<MpObjectReference*> MpObjectReference::GetListeners() const
{
  std::set<MpObjectReference*> listeners(actorListenerArray.begin(),
                                         actorListenerArray.end());
  // An actor on the grid is heard by every object around it; that pairing
  // sends nothing and is kept nowhere (Subscribe).
  if (AsActor() && onGrid) {
    for (auto neighbour : NeighboursOfGridSpot()) {
      if (!neighbour->AsActor()) {
        listeners.insert(neighbour);
      }
    }
  }
  return listeners;
}

const std::vector<MpActor*>& MpObjectReference::GetActorListeners()
  const noexcept
{
  return actorListenerArray;
}

std::set<MpObjectReference*> MpObjectReference::GetEmitters() const
{
  // Pairings are only ever made, and kept, between references in the cells
  // around each other, so whom this one hears is around where it was last
  // put on the grid, also while it is off the grid (disabled).
  std::set<MpObjectReference*> emitters;
  const bool isActor = AsActor() != nullptr;
  for (auto neighbour : NeighboursOfGridSpot()) {
    if (isActor ? IsListenerOf(neighbour, this)
                : onGrid && neighbour->AsActor() != nullptr) {
      emitters.insert(neighbour);
    }
  }
  return emitters;
}

void MpObjectReference::RequestReloot(
  std::optional<std::chrono::system_clock::duration> time)
{
  if (!IsEspmForm()) {
    return;
  }

  if (GetParent()->IsRelootForbidden(baseType)) {
    return;
  }

  if (!time)
    time = GetRelootTime();

  if (!ChangeForm().nextRelootDatetime) {
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      // The time asked for (Thornswood #8918). This wrote the type's
      // default instead, so a reloot asked for with its own time (one put
      // back after a restart, one the gamemode timed) was saved for another
      // moment than the one it was armed for.
      changeForm.nextRelootDatetime = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now() + *time);
    });

    GetParent()->RequestReloot(*this, *time);
  }
}

void MpObjectReference::DoReloot()
{
  if (ChangeForm().nextRelootDatetime) {
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      changeForm.nextRelootDatetime = 0;
    });
    SetOpen(false);
    SetHarvested(false);
    RelootContainer();
    PutDestructionBack();
  }
}

std::shared_ptr<std::chrono::time_point<std::chrono::system_clock>>
MpObjectReference::GetNextRelootMoment() const
{
  std::shared_ptr<std::chrono::time_point<std::chrono::system_clock>> res;
  if (ChangeForm().nextRelootDatetime) {
    res.reset(new std::chrono::time_point<std::chrono::system_clock>(
      std::chrono::system_clock::from_time_t(
        ChangeForm().nextRelootDatetime)));
  }
  return res;
}

MpChangeForm MpObjectReference::GetChangeForm() const
{
  MpChangeForm res = ChangeForm();

  if (GetParent() && !GetParent()->espmFiles.empty()) {
    res.formDesc = FormDesc::FromFormId(GetFormId(), GetParent()->espmFiles);
    res.baseDesc = FormDesc::FromFormId(GetBaseId(), GetParent()->espmFiles);
  } else {
    res.formDesc = res.baseDesc = FormDesc(GetFormId(), "");
  }

  return res;
}

void MpObjectReference::ApplyChangeForm(const MpChangeForm& changeForm)
{
  ANTIGO_CONTEXT_INIT(ctx);

  if (pImpl->setPropertyCalled) {
    GetParent()->logger->critical(
      "ApplyChangeForm called after SetProperty\n{}",
      ctx.Resolve().ToString());
    // std::terminate();
  }

  blockSaving = true;
  Viet::ScopedTask<MpObjectReference> unblockTask(
    [](MpObjectReference& self) { self.blockSaving = false; }, *this);

  const auto currentBaseId = GetBaseId();
  const auto newBaseId = changeForm.baseDesc.ToFormId(GetParent()->espmFiles);
  if (currentBaseId != newBaseId) {
    spdlog::error("Anomaly, baseId should never change ({:x} => {:x})",
                  currentBaseId, newBaseId);
  }

  if (ChangeForm().formDesc != changeForm.formDesc) {
    throw std::runtime_error("Expected formDesc to be " +
                             ChangeForm().formDesc.ToString() +
                             ", but found " + changeForm.formDesc.ToString());
  }

  if (changeForm.profileId >= 0) {
    RegisterProfileId(changeForm.profileId);
  }

  changeForm.dynamicFields.ForEachValueDump(
    [&](const std::string& propertyName, const std::string& valueDump) {
      static const std::string kPrefix = GetPropertyPrefixPrivateIndexed();
      bool startsWith = propertyName.compare(0, kPrefix.size(), kPrefix) == 0;
      if (startsWith) {
        RegisterPrivateIndexedProperty(propertyName, valueDump);
      }
    });

  // See https://github.com/skyrim-multiplayer/issue-tracker/issues/42
  EditChangeForm(
    [&](MpChangeFormREFR& f) {
      f = changeForm;

      // Fix: RequestReloot doesn't work with non-zero 'nextRelootDatetime'
      f.nextRelootDatetime = 0;
    },
    Mode::NoRequestSave);
  if (changeForm.nextRelootDatetime) {
    auto tp =
      std::chrono::system_clock::from_time_t(changeForm.nextRelootDatetime);

    // Fix: Handle situations when the server is stopped at the 'tp' moment
    if (tp < std::chrono::system_clock::now()) {
      tp = std::chrono::system_clock::now() + std::chrono::milliseconds(1);
    }

    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      tp - std::chrono::system_clock::now());
    RequestReloot(ms);
  }

  // A reference saved with a delete time (a drop, Thornswood #3498) is
  // deleted at it, even when the server was down then: a time already passed
  // fires on the first tick.
  if (changeForm.deleteDatetime && !changeForm.isDeleted) {
    ArmDeleteTimer(changeForm.deleteDatetime);
  }

  // THORNSWOOD (Thornswood #8402, #9664). The update its scripts waited on
  // before the restart.
  if (changeForm.scripts && changeForm.scripts->updateDue) {
    ArmUpdate(changeForm.scripts->updateDue,
              changeForm.scripts->updateInterval);
  }

  // Perform all required grid operations
  // Mirrors MpActor impl
  if (!AsActor()) {
    changeForm.isDisabled ? Disable() : Enable();
    SetCellOrWorldObsolete(changeForm.worldOrCellDesc);
    SetPos(changeForm.position);

    // THORNSWOOD (Thornswood #8917). The form above already took isDisabled,
    // so Disable and Enable had nothing left to change and told nobody.
    if (IsEspmForm() &&
        changeForm.isDisabled != GetParent()->IsPlacedDisabled(GetFormId())) {
      GetParent()->OnReferenceSwitched(*this);
    }
  }
}

const DynamicFields& MpObjectReference::GetDynamicFields() const
{
  return ChangeForm().dynamicFields;
}

void MpObjectReference::SetCellOrWorldObsolete(const FormDesc& newWorldOrCell)
{
  auto worldState = GetParent();
  if (!worldState) {
    return;
  }

  auto worldOrCell =
    ChangeForm().worldOrCellDesc.ToFormId(worldState->espmFiles);

  everSubscribedOrListened = false;
  auto gridIterator = worldState->grids.find(worldOrCell);
  if (gridIterator != worldState->grids.end()) {
    gridIterator->second.grid->Forget(this);
  }
  // gridSpot stays: the next subscriptions update unpairs who was around it.
  onGrid = false;

  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.worldOrCellDesc = newWorldOrCell;
  });
}

void MpObjectReference::VisitNeighbours(const Visitor& visitor)
{
  if (IsDisabled()) {
    return;
  }

  auto worldState = GetParent();
  if (!worldState) {
    return;
  }

  auto worldOrCell =
    ChangeForm().worldOrCellDesc.ToFormId(worldState->espmFiles);

  auto gridIterator = worldState->grids.find(worldOrCell);
  if (gridIterator == worldState->grids.end()) {
    return;
  }

  auto& grid = gridIterator->second;
  auto pos = GetGridPos(GetPos());
  auto& neighbours =
    worldState->GetNeighborsByPosition(worldOrCell, pos.first, pos.second);
  for (auto neighbour : neighbours) {
    visitor(neighbour);
  }
}

void MpObjectReference::SendPapyrusEvent(const char* eventName,
                                         const VarValue* arguments,
                                         size_t argumentsCount,
                                         MpActor* eventActor)
{
  if (!pImpl->scriptsInited) {
    InitScripts();
    pImpl->scriptsInited = true;
  }
  return MpForm::SendPapyrusEvent(eventName, arguments, argumentsCount,
                                  eventActor);
}

void MpObjectReference::Init(WorldState* parent, uint32_t formId,
                             bool hasChangeForm)
{
  MpForm::Init(parent, formId, hasChangeForm);

  // We should queue created form for saving as soon as it is initialized
  const auto mode = (!hasChangeForm && !IsEspmForm()) ? Mode::RequestSave
                                                      : Mode::NoRequestSave;

  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) {
      changeForm.formDesc =
        FormDesc::FromFormId(formId, GetParent()->espmFiles);
    },
    mode);
  // THORNSWOOD PATCH (Thornswood #6253). Naming itself is not a change to
  // the reference. A saved change form applied after this (WorldState::
  // AddForm, LoadForm) is one, and marks it again.
  ForgetIdentityEdit();

  auto refrId = GetFormId();
  if (parent->HasEspm() && IsEspmForm() && !AsActor()) {
    auto lookupRes = parent->GetEspm().GetBrowser().LookupById(refrId);
    auto data = espm::GetData<espm::REFR>(refrId, parent);
    for (auto& info : data.activationParents) {
      auto activationParent = lookupRes.ToGlobalId(info.refrId);

      // Using WorldState for that, because we don't want search (potentially
      // load) other references during OnInit
      parent->activationChildsByActivationParent[activationParent].insert(
        { refrId, info.delay });
    }
  }
}

bool MpObjectReference::IsAsThePluginsPlaceIt() const
{
  return IsEspmForm() && !AsActor() && !HasBeenEdited();
}

bool MpObjectReference::IsLocationSavingNeeded() const
{
  auto last = GetLastSaveRequestMoment();
  return !last ||
    std::chrono::system_clock::now() - *last > std::chrono::seconds(30);
}

void MpObjectReference::GivePickupItemsToActivationSource(
  MpObjectReference& activationSource, const espm::LookupResult& base)
{
  auto& loader = GetParent()->GetEspm();
  auto& compressedFieldsCache = GetParent()->GetEspmCache();
  auto t = base.rec->GetType();

  auto mapping = loader.GetBrowser().GetCombMapping(base.fileIdx);
  uint32_t resultItem = 0;
  if (espm::utils::Is<espm::TREE>(t)) {
    auto data =
      espm::Convert<espm::TREE>(base.rec)->GetData(compressedFieldsCache);
    resultItem = espm::utils::GetMappedId(data.resultItem, *mapping);
  }

  if (espm::utils::Is<espm::FLOR>(t)) {
    auto data =
      espm::Convert<espm::FLOR>(base.rec)->GetData(compressedFieldsCache);
    resultItem = espm::utils::GetMappedId(data.resultItem, *mapping);
  }

  if (espm::utils::Is<espm::LIGH>(t)) {
    auto res =
      espm::Convert<espm::LIGH>(base.rec)->GetData(compressedFieldsCache);
    bool isTorch = res.data.flags & espm::LIGH::Flags::CanBeCarried;
    if (!isTorch) {
      return;
    }
    resultItem = espm::utils::GetMappedId(base.rec->GetId(), *mapping);
  }

  if (resultItem == 0) {
    resultItem = espm::utils::GetMappedId(base.rec->GetId(), *mapping);
  }

  auto resultItemLookupRes = loader.GetBrowser().LookupById(resultItem);
  auto leveledItem = espm::Convert<espm::LVLI>(resultItemLookupRes.rec);
  if (leveledItem) {
    const auto kCountMult = 1;
    auto map = LeveledListUtils::EvaluateListRecurse(
      loader.GetBrowser(), resultItemLookupRes, kCountMult,
      LeveledListUtils::kPlayerCharacterLevel, chanceNoneOverride.get(),
      &GetParent()->scriptAddedForms);
    std::vector<Inventory::Entry> entries;
    for (auto& p : map) {
      entries.push_back({ p.first, p.second });
    }
    // One AddItem per entry for OnItemAdded, so the whole list is checked
    // first: a refusal part way would give some and leave it unharvested.
    if (!activationSource.GetInventory().CanAddItems(entries)) {
      throw std::runtime_error(fmt::format(
        "MpObjectReference::GivePickupItemsToActivationSource - {:#x} can't "
        "take what {:#x} gives: a stack would pass its limit",
        activationSource.GetFormId(), GetFormId()));
    }
    activationSource.CheckItemsAdmission(activationSource.GetInventory(), entries);
    for (auto& entry : entries) {
      activationSource.AddItem(entry.baseId, entry.count);
    }
    for (auto& entry : entries) {
      SendPickUpItemEvent(activationSource, entry.baseId, entry.count);
    }
  } else {
    auto refrRecord = espm::Convert<espm::REFR>(
      loader.GetBrowser().LookupById(GetFormId()).rec);

    uint32_t countRecord =
      refrRecord ? refrRecord->GetData(compressedFieldsCache).count : 1;

    uint32_t countChangeForm = ChangeForm().count;

    constexpr uint32_t kCountDefault = 1;

    uint32_t resultingCount =
      std::max(kCountDefault, std::max(countRecord, countChangeForm));

    // THORNSWOOD (Thornswood #9080). An item picked up off the ground
    // belongs to whoever owns it there (OwnerOfTaken): it is marked stolen,
    // and the gamemode is told whose it was. A harvest is not an item lying
    // there, and keeps no owner.
    uint32_t owner = 0;
    if (espm::utils::IsItem(t)) {
      owner = OwnerOfTaken(GetPickupExtra().value_or(Inventory::ExtraData()),
                           activationSource, true);
    }
    if (const auto& pickupExtra = GetPickupExtra()) {
      Inventory::ExtraData extra = *pickupExtra;
      extra.owner = owner ? std::optional<uint32_t>(owner) : std::nullopt;
      activationSource.AddItems(
        { Inventory::Entry(resultItem, resultingCount, extra) });
    } else if (owner) {
      Inventory::ExtraData extra;
      extra.owner = owner;
      activationSource.AddItem(resultItem, resultingCount, extra);
    } else {
      activationSource.AddItem(resultItem, resultingCount);
    }
    SendPickUpItemEvent(activationSource, resultItem, resultingCount, owner);
  }
}

// THORNSWOOD (Thornswood #6272). The gamemode is told what a pickup gave and
// to whom, once it is in the pack: onActivate, raised before, has no item or
// count, so gold picked up off the ground never reached the gold and trade
// log. Raised while this reference still exists: a 0xff item is deleted
// after the give (ProcessActivateNormal), and droppedBy is read from it here.
void MpObjectReference::SendPickUpItemEvent(
  MpObjectReference& activationSource, uint32_t baseId, uint32_t count,
  uint32_t owner)
{
  PickUpItemEvent pickUpEvent(GetFormId(), activationSource.GetFormId(),
                              baseId, count, GetDroppedBy(), owner);
  pickUpEvent.Fire(GetParent());
}

void MpObjectReference::SetPickupExtra(
  const std::optional<Inventory::ExtraData>& extra)
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.pickupExtra = extra; });
}

const std::optional<Inventory::ExtraData>& MpObjectReference::GetPickupExtra()
  const noexcept
{
  return ChangeForm().pickupExtra;
}

void MpObjectReference::SetDroppedBy(uint32_t characterFormId)
{
  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    changeForm.droppedBy = characterFormId;
  });
}

uint32_t MpObjectReference::GetDroppedBy() const noexcept
{
  return ChangeForm().droppedBy;
}

void MpObjectReference::SetOwner(std::optional<uint32_t> owner)
{
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.owner = owner; });
}

std::optional<uint32_t> MpObjectReference::GetOwnerSet() const noexcept
{
  return ChangeForm().owner;
}

uint32_t MpObjectReference::OwnerOfThis(bool fromGround) const
{
  // What a person dropped is theirs wherever it lies, a house somebody
  // else holds included.
  if (fromGround && GetDroppedBy()) {
    return GetDroppedBy();
  }
  if (const auto& set = ChangeForm().owner) {
    return *set;
  }
  if (auto actor = AsActor()) {
    return actor->IsCreatedAsPlayer() ? GetFormId() : 0;
  }
  auto world = GetParent();
  if (!world || !world->HasEspm()) {
    return 0;
  }
  auto& browser = world->GetEspm().GetBrowser();
  auto& cache = world->GetEspmCache();
  if (IsEspmForm()) {
    auto lookup = browser.LookupById(GetFormId());
    if (auto refr = espm::Convert<espm::REFR>(lookup.rec)) {
      if (auto raw = refr->GetData(cache).ownerFaction) {
        return lookup.ToGlobalId(raw);
      }
    }
  }
  // An exterior reference's place is its worldspace, which has no owner.
  const auto cellId = GetCellOrWorld().ToFormId(world->espmFiles);
  auto cellLookup = browser.LookupById(cellId);
  if (auto cell = espm::Convert<espm::CELL>(cellLookup.rec)) {
    if (auto raw = cell->GetData(cache).ownerId) {
      return cellLookup.ToGlobalId(raw);
    }
  }
  return 0;
}

bool MpObjectReference::IsOwnedBy(MpObjectReference& taker, uint32_t owner)
{
  // The game's player (an NPC_) and its faction: every person is the player
  // on their own game, so what the load order gives the player is theirs.
  constexpr uint32_t kPlayer = 0x7;
  constexpr uint32_t kPlayerFaction = 0xdb1;
  if (owner == 0 || owner == taker.GetFormId()) {
    return true;
  }
  auto actor = taker.AsActor();
  if (!actor) {
    return false;
  }
  if (owner == kPlayer || owner == kPlayerFaction) {
    return actor->IsCreatedAsPlayer();
  }
  auto world = taker.GetParent();
  if (!world || !world->HasEspm() || owner >= 0xff000000) {
    return false;
  }
  auto lookup = world->GetEspm().GetBrowser().LookupById(owner);
  if (!lookup.rec || lookup.rec->GetType() != "FACT") {
    return false;
  }
  return actor->IsInFaction(FormDesc::FromFormId(owner, world->espmFiles));
}

uint32_t MpObjectReference::OwnerOfTaken(const Inventory::ExtraData& item,
                                         MpObjectReference& taker,
                                         bool fromGround) const
{
  uint32_t owner = item.owner.value_or(0);
  if (!owner) {
    owner = OwnerOfThis(fromGround);
  }
  return IsOwnedBy(taker, owner) ? 0 : owner;
}

MpObjectReference::Arrival MpObjectReference::ArrivalOfPut(MpActor& putter)
{
  return [this, &putter](Inventory::Entry& arriving) {
    const auto owner = OwnerOfPut(arriving, putter);
    arriving.owner =
      owner ? std::optional<uint32_t>(owner) : std::nullopt;
  };
}

uint32_t MpObjectReference::OwnerOfPut(const Inventory::ExtraData& item,
                                       MpActor& putter) const
{
  if (item.owner) {
    return *item.owner;
  }
  if (AsActor() || !putter.IsCreatedAsPlayer()) {
    return 0;
  }
  return IsOwnedBy(putter, OwnerOfThis(false)) ? 0 : putter.GetFormId();
}

void MpObjectReference::SetDeleteDatetime(
  std::chrono::system_clock::time_point when)
{
  const auto ms = static_cast<uint64_t>(std::max<int64_t>(
    1,
    std::chrono::duration_cast<std::chrono::milliseconds>(
      when.time_since_epoch())
      .count()));
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) { changeForm.deleteDatetime = ms; });
  ArmDeleteTimer(ms);
}

void MpObjectReference::ArmDeleteTimer(uint64_t deleteDatetimeMs)
{
  auto worldState = GetParent();
  if (!worldState) {
    return;
  }
  const std::chrono::system_clock::time_point when{ std::chrono::milliseconds(
    deleteDatetimeMs) };
  const auto wait = std::max(
    std::chrono::system_clock::duration::zero(),
    std::chrono::duration_cast<std::chrono::system_clock::duration>(
      when - worldState->GetTimerNow()));
  worldState->SetTimer(wait)
    .Then([worldState, formId = GetFormId(), self = this](Viet::Void) {
      // The same reference, not one made again with its id since.
      auto form = worldState->LookupFormById(formId);
      if (form.get() != self || self->IsDeleted()) {
        return;
      }
      spdlog::trace("MpObjectReference {:x} - deleted at its delete time",
                    formId);
      self->Delete();
    });
}

// THORNSWOOD (Thornswood #8402).
namespace {
int64_t SavedScriptsTimerNowMs(WorldState& worldState)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
           worldState.GetTimerNow().time_since_epoch())
    .count();
}
}

void MpObjectReference::SaveScriptsIfChanged()
{
  // None of its scripts ran since the server started: what was saved still
  // stands.
  if (!pImpl->scriptsInited) {
    return;
  }
  const auto& earlier = ChangeForm().scripts;
  auto now = GetSavedScripts(ListActivePexInstances(), earlier,
                             earlier ? earlier->updateDue : 0);
  now.updateInterval = earlier ? earlier->updateInterval : 0;
  std::optional<SavedScripts> next;
  if (!now.IsEmpty()) {
    next = std::move(now);
  }
  if (next == earlier) {
    return;
  }
  EditChangeForm([&](MpChangeForm& f) { f.scripts = std::move(next); });
}

void MpObjectReference::RegisterForSingleUpdate(double seconds)
{
  RegisterUpdate(seconds, false);
}

void MpObjectReference::RegisterForUpdate(double seconds)
{
  RegisterUpdate(seconds, true);
}

void MpObjectReference::RegisterUpdate(double seconds, bool repeats)
{
  auto worldState = GetParent();
  if (!worldState) {
    return;
  }
  const auto wait = SavedScripts::UpdateMs(seconds, repeats);
  const int64_t due = SavedScriptsTimerNowMs(*worldState) + wait;
  const int64_t interval = repeats ? wait : 0;
  ArmUpdate(due, interval);
  EditChangeForm([&](MpChangeForm& f) {
    if (!f.scripts) {
      f.scripts.emplace();
    }
    f.scripts->updateDue = due;
    f.scripts->updateInterval = interval;
  });
}

void MpObjectReference::UnregisterForUpdate()
{
  if (auto existing = GetSingleUpdateTimerId()) {
    if (auto worldState = GetParent()) {
      worldState->RemoveTimer(*existing);
    }
    SetSingleUpdateTimerId(std::nullopt);
  }
  ForgetUpdate();
}

void MpObjectReference::ForgetUpdate()
{
  const auto& scripts = ChangeForm().scripts;
  if (!scripts || !scripts->updateDue) {
    return;
  }
  EditChangeForm([](MpChangeForm& f) {
    f.scripts->updateDue = 0;
    f.scripts->updateInterval = 0;
    if (f.scripts->IsEmpty()) {
      f.scripts.reset();
    }
  });
}

void MpObjectReference::ArmUpdate(int64_t dueMs, int64_t intervalMs)
{
  auto worldState = GetParent();
  if (!worldState) {
    return;
  }
  if (auto existing = GetSingleUpdateTimerId()) {
    worldState->RemoveTimer(*existing);
  }
  const auto now = SavedScriptsTimerNowMs(*worldState);
  const auto wait = std::chrono::milliseconds(std::max<int64_t>(
    0, SavedScripts::NextUpdate(dueMs, intervalMs, now) - now));
  uint32_t timerId = 0;
  auto promise = worldState->SetTimer(wait, &timerId);
  SetSingleUpdateTimerId(timerId);
  promise.Then([worldState, formId = GetFormId(), self = this, dueMs,
                intervalMs](const Viet::Void&) {
    if (self != worldState->LookupFormById(formId).get()) {
      spdlog::error("form mismatch on timer resolve: formId={:x}", formId);
      return;
    }
    self->SetSingleUpdateTimerId(std::nullopt);
    // The next one waits before this one is sent, so its OnUpdate can stop
    // them or register another. After a single one nothing waits.
    if (intervalMs) {
      self->ArmUpdate(dueMs, intervalMs);
    } else {
      self->ForgetUpdate();
    }
    self->Update();
  });
}

void MpObjectReference::ProcessActivateNormal(
  MpObjectReference& activationSource)
{
  auto actorActivator = activationSource.AsActor();

  auto worldState = GetParent();
  auto& loader = GetParent()->GetEspm();
  auto& compressedFieldsCache = GetParent()->GetEspmCache();

  auto base = loader.GetBrowser().LookupById(GetBaseId());
  if (!base.rec || !GetBaseId()) {
    return spdlog::error("MpObjectReference::ProcessActivate {:x} - doesn't "
                         "have base form, activationSource is {:x}",
                         GetFormId(), activationSource.GetFormId());
  }

  if (IsDeleted()) {
    return spdlog::warn("MpObjectReference::ProcessActivate {:x} - deleted "
                        "object, activationSource is {:x}",
                        GetFormId(), activationSource.GetFormId());
  }

  if (IsDisabled()) {
    return spdlog::warn("MpObjectReference::ProcessActivate {:x} - disabled "
                        "object, activationSource is {:x}",
                        GetFormId(), activationSource.GetFormId());
  }

  auto t = base.rec->GetType();

  bool pickable = espm::utils::Is<espm::TREE>(t) ||
    espm::utils::Is<espm::FLOR>(t) || espm::utils::IsItem(t);
  // THORNSWOOD (Thornswood #8404). An item that is its own reference (a
  // quest made it, or it was dropped as one) goes into the pack as itself,
  // and the reference leaves the world until it is dropped again: it is not
  // harvested, relooted or deleted as a placed item is.
  const auto& ownExtra = GetPickupExtra();
  if (pickable && ownExtra && ownExtra->reference == GetFormId()) {
    GivePickupItemsToActivationSource(activationSource, base);
    Disable();
    return;
  }

  if (pickable && !IsHarvested()) {
    GivePickupItemsToActivationSource(activationSource, base);
    SetHarvested(true);
    RequestReloot();

    if ((espm::utils::Is<espm::TREE>(t) || espm::utils::Is<espm::FLOR>(t)) &&
        actorActivator) {
      // SendOpenContainer being used to activate the object
      // TODO: rename SendOpenContainer to SendActivate
      activationSource.SendOpenContainer(GetFormId());
    }

    if (espm::utils::IsItem(t) && !IsEspmForm()) {
      spdlog::info("MpObjectReference::ProcessActivate - Deleting 0xff item");
      Delete();
    }
  } else if (t == espm::DOOR::kType) {
    // Thornswood #4302. A door placed by the server has a DOOR base but
    // no plugin REFR to supply a destination. It swings in place.
    const auto lookupRes = IsEspmForm()
      ? loader.GetBrowser().LookupById(GetFormId())
      : espm::LookupResult{};
    const auto refrRecord = espm::Convert<espm::REFR>(lookupRes.rec);
    const auto* teleport =
      refrRecord ? refrRecord->GetData(compressedFieldsCache).teleport : nullptr;
    if (teleport) {
      // A latch or an NPC goes through a locked one, and it stays shut
      // (LockLetsPress).
      if (!IsOpen() && !IsLocked()) {
        SetOpen(true);
        RequestReloot();
      }

      auto destinationId = lookupRes.ToGlobalId(teleport->destinationDoor);
      auto destination = loader.GetBrowser().LookupById(destinationId);
      auto destinationRecord = espm::Convert<espm::REFR>(destination.rec);
      if (!destinationRecord) {
        throw std::runtime_error(
          "No destination found for this teleport door");
      }

      auto teleportWorldOrCell = destination.ToGlobalId(
        GetWorldOrCell(loader.GetBrowser(), destinationRecord));

      static const auto kPi = std::acos(-1.f);
      const auto& pos = teleport->pos;
      const float rot[] = { teleport->rotRadians[0] / kPi * 180,
                            teleport->rotRadians[1] / kPi * 180,
                            teleport->rotRadians[2] / kPi * 180 };

      TeleportMessage msg;
      msg.idx = activationSource.GetIdx();
      std::copy(std::begin(pos), std::end(pos), msg.pos.begin());
      std::copy(std::begin(rot), std::end(rot), msg.rot.begin());
      msg.worldOrCell = teleportWorldOrCell;

      if (actorActivator) {
        msg.teleportSeq = actorActivator->NumberTeleportForOwnClient();
        actorActivator->GetActorToSendTo().SendToUser(msg, true);
      }

      activationSource.SetCellOrWorldObsolete(
        FormDesc::FromFormId(teleportWorldOrCell, worldState->espmFiles));
      activationSource.SetPos({ pos[0], pos[1], pos[2] });
      activationSource.SetAngle({ rot[0], rot[1], rot[2] });

    } else {
      SetOpen(!IsOpen());
    }
  } else if (t == espm::NPC_::kType && actorActivator && AsActor()) {
    // THORNSWOOD (#6622). Pickpocketing is between people only (Patrick,
    // 26 Nov 2026): a sneaking person's press on another person opens that
    // person's pack in Skyrim's steal window, the way a container opens.
    // The client draws the window and rolls the steal; a take comes back as
    // a TakeItem from this actor, which TakeItem holds to what it does not
    // wear. A press on an NPC, or by somebody not sneaking, does nothing
    // here, as before. A person who is down has their pack opened to
    // anybody who presses them, sneaking or not (Thornswood #9546); the
    // client opens it as a plain pack, with no steal roll.
    auto& mark = *AsActor();
    if (!MpActor::MayOpenPack(*actorActivator, mark)) {
      return;
    }
    if (CheckIfObjectCanStartOccupyThis(activationSource,
                                        MpActor::kPickpocketReach)) {
      if (this->occupant) {
        this->occupant->RemoveEventSink(this->occupantDestroySink);
        this->occupant->RemoveEventSink(this->occupantDisableSink);
      }
      actorActivator->GetActorToSendTo().SendToUser(
        CreatePropertyMessage_(
          this, "inventory",
          GetInventory().WithoutReferences().ToJson().dump()),
        true);
      // A downed mark is not robbed: their pack opens plain (Thornswood #9546).
      activationSource.SendOpenContainer(GetFormId(), mark.IsHeldDown());

      this->occupant = actorActivator;

      this->occupantDestroySink.reset(
        new OccupantDestroyEventSink(*GetParent(), this));
      this->occupant->AddEventSink(this->occupantDestroySink);

      this->occupantDisableSink.reset(
        new OccupantDisableEventSink(*GetParent(), this));
      this->occupant->AddEventSink(this->occupantDisableSink);
    }
  } else if (t == espm::CONT::kType && actorActivator) {
    EnsureBaseContainerAdded(loader);

    // THORNSWOOD (Thornswood #10249). A container opens for everybody who
    // presses it, however many have it open. It used to open for one person
    // until they closed it or left, and the server hears that a game crashed
    // or lost its line only when the connection times out, 60 s later, so
    // everybody else was shut out until then. Two people never get the same
    // item: every take is held to what is left here (CheckCanGive), and a
    // take of what has gone is answered with the taker's own pack
    // (ActionListener, AnswerMove).
    const auto actorId = actorActivator->GetFormId();
    auto contents = UsesGoodsRegister(actorId)
      ? Inventory()
      : GetInventory().WithoutReferences();
    contents.AddItems(GetGoodsShownTo(actorId).entries);

    SetOpen(true);
    actorActivator->GetActorToSendTo().SendToUser(
      CreatePropertyMessage_(this, "inventory", contents.ToJson().dump()),
      true);
    activationSource.SendOpenContainer(GetFormId());
    AddOpener(*actorActivator);
  } else if (t == espm::ACTI::kType && actorActivator) {
    // SendOpenContainer being used to activate the object
    // TODO: rename SendOpenContainer to SendActivate
    activationSource.SendOpenContainer(GetFormId());
  } else if (t == "FURN" && actorActivator) {

    constexpr float kOccupationReach = 256.f;

    if (CheckIfObjectCanStartOccupyThis(activationSource, kOccupationReach)) {
      if (this->occupant) {
        this->occupant->RemoveEventSink(this->occupantDestroySink);
        this->occupant->RemoveEventSink(this->occupantDisableSink);
      }

      // THORNSWOOD PATCH (Thornswood #3159). A bench's stock opens as the
      // bench is taken, and its pack is sent before the bench is opened on
      // the client. Somebody else who held the bench until now has left it,
      // so theirs closes. See MpActor::BenchStock.
      if (this->occupant && this->occupant != actorActivator) {
        this->occupant->CloseBenchStock(GetFormId());
      }
      actorActivator->OpenBenchStock(GetFormId());

      // SendOpenContainer being used to activate the object
      // TODO: rename SendOpenContainer to SendActivate
      activationSource.SendOpenContainer(GetFormId());

      this->occupant = actorActivator;

      this->occupantDestroySink.reset(
        new OccupantDestroyEventSink(*GetParent(), this));
      this->occupant->AddEventSink(this->occupantDestroySink);

      this->occupantDisableSink.reset(
        new OccupantDisableEventSink(*GetParent(), this));
      this->occupant->AddEventSink(this->occupantDisableSink);
    }
  }
}

bool MpObjectReference::ProcessActivateSecond(
  MpObjectReference& activationSource)
{
  auto actorActivator = activationSource.AsActor();

  auto worldState = GetParent();
  auto& loader = GetParent()->GetEspm();
  auto& compressedFieldsCache = GetParent()->GetEspmCache();

  auto base = loader.GetBrowser().LookupById(GetBaseId());
  if (!base.rec || !GetBaseId()) {
    spdlog::error("MpObjectReference::ProcessActivate {:x} - doesn't "
                  "have base form, activationSource is {:x}",
                  GetFormId(), activationSource.GetFormId());
    return false;
  }

  auto t = base.rec->GetType();

  if (t == espm::CONT::kType && actorActivator) {
    return RemoveOpener(*actorActivator);
  } else if (t == espm::NPC_::kType && actorActivator && AsActor()) {
    // THORNSWOOD (#6622). The steal window closed.
    if (this->occupant == &activationSource) {
      this->occupant->RemoveEventSink(this->occupantDestroySink);
      this->occupant->RemoveEventSink(this->occupantDisableSink);
      this->occupant = nullptr;
      return true;
    }
  } else if (t == "FURN" && actorActivator) {
    if (this->occupant == &activationSource) {
      this->occupant->RemoveEventSink(this->occupantDestroySink);
      this->occupant = nullptr;
      // THORNSWOOD PATCH (Thornswood #3159). Leaving the bench closes its
      // stock. See MpActor::BenchStock.
      actorActivator->CloseBenchStock(GetFormId());
      return true;
    }
  }

  return false;
}

void MpObjectReference::ActivateChilds()
{
  auto worldState = GetParent();
  if (!worldState) {
    return;
  }

  auto myFormId = GetFormId();

  for (auto& pair : worldState->activationChildsByActivationParent[myFormId]) {
    auto childRefrId = pair.first;
    auto delay = pair.second;

    auto delayMs = Viet::TimeUtils::To<std::chrono::milliseconds>(delay);
    worldState->SetTimer(delayMs).Then([worldState, childRefrId,
                                        myFormId](Viet::Void) {
      auto& childForm = worldState->LookupFormById(childRefrId);
      MpObjectReference* childRefr =
        childForm ? childForm->AsObjectReference() : nullptr;
      if (!childRefr) {
        spdlog::warn("MpObjectReference::ActivateChilds {:x} - Bad/missing "
                     "activation child {:x}",
                     myFormId, childRefrId);
        return;
      }

      // Not sure about activationSource and defaultProcessingOnly in this
      // case I'll try to keep vanilla scripts working
      childRefr->Activate(worldState->GetFormAt<MpObjectReference>(myFormId));
    });
  }
}

bool MpObjectReference::CheckIfObjectCanStartOccupyThis(
  MpObjectReference& activationSource, float occupationReach)
{
  if (!this->occupant) {
    spdlog::info("MpObjectReference::ProcessActivate {:x} - no occupant "
                 "(activationSource = {:x})",
                 GetFormId(), activationSource.GetFormId());
    return true;
  }

  if (this->occupant->IsDisabled()) {
    spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is "
                 "disabled (activationSource = {:x})",
                 GetFormId(), activationSource.GetFormId());
    return true;
  }

  auto& occupantPos = this->occupant->GetPos();
  auto distanceToOccupantSqr = (occupantPos - GetPos()).SqrLength();
  if (distanceToOccupantSqr > occupationReach * occupationReach) {
    spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is too "
                 "far away (activationSource = {:x})",
                 GetFormId(), activationSource.GetFormId());
    return true;
  }

  auto& occupantCellOrWorld = this->occupant->GetCellOrWorld();
  if (occupantCellOrWorld != GetCellOrWorld()) {
    spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is in "
                 "another cell/world (activationSource = {:x})",
                 GetFormId(), activationSource.GetFormId());
    return true;
  }

  if (this->occupant == &activationSource) {
    auto& loader = GetParent()->GetEspm();
    auto base = loader.GetBrowser().LookupById(GetBaseId());
    auto t = base.rec->GetType();
    auto actorActivator = activationSource.AsActor();
    if (t == "FURN" && actorActivator) {
      spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is "
                   "already this object (activationSource = {:x}). Blocking "
                   "because it's FURN",
                   GetFormId(), activationSource.GetFormId());
      return false;
    } else {
      spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is "
                   "already this object (activationSource = {:x})",
                   GetFormId(), activationSource.GetFormId());
      return true;
    }
  }

  spdlog::info("MpObjectReference::ProcessActivate {:x} - occupant is "
               "another object and is nearby (activationSource = {:x})",
               GetFormId(), activationSource.GetFormId());
  return false;
}

void MpObjectReference::RemoveFromGridAndUnsubscribeAll()
{
  auto worldOrCell = GetCellOrWorld().ToFormId(GetParent()->espmFiles);
  auto gridIterator = GetParent()->grids.find(worldOrCell);
  if (gridIterator != GetParent()->grids.end()) {
    gridIterator->second.grid->Forget(this);
  }
  onGrid = false;

  // Only actors were paired as listeners (Subscribe).
  const std::vector<MpActor*> listenersCopy = actorListenerArray;
  for (auto listener : listenersCopy) {
    Unsubscribe(this, listener);
  }

  everSubscribedOrListened = false;
}

void MpObjectReference::UnsubscribeFromAll()
{
  auto emittersCopy = GetEmitters();
  for (auto emitter : emittersCopy)
    Unsubscribe(emitter, this);
}

void MpObjectReference::InitScripts()
{
  auto baseId = GetBaseId();
  if (!baseId || !GetParent()->espm) {
    return;
  }

  auto scriptStorage = GetParent()->GetScriptStorage();
  if (!scriptStorage) {
    return;
  }

  auto& compressedFieldsCache = GetParent()->GetEspmCache();

  std::vector<std::string> scriptNames;
  const auto findName = [&](const std::string& name) {
    return std::find_if(scriptNames.begin(), scriptNames.end(),
                        [&](const std::string& known) {
                          return !Utils::stricmp(known.data(), name.data());
                        });
  };

  auto& br = GetParent()->espm->GetBrowser();
  auto base = br.LookupById(baseId);
  auto refr = br.LookupById(GetFormId());
  for (auto record : { base.rec, refr.rec }) {
    if (!record) {
      continue;
    }

    std::optional<espm::ScriptData> scriptData;

    if (record == base.rec && record->GetType() == "NPC_") {
      auto baseId = base.ToGlobalId(base.rec->GetId());
      if (auto actor = AsActor()) {
        auto& templateChain = actor->GetTemplateChain();
        scriptData = EvaluateTemplate<espm::NPC_::UseScript>(
          GetParent(), baseId, templateChain,
          [&compressedFieldsCache](const auto& npcLookupRes,
                                   const auto& npcData) {
            espm::ScriptData scriptData;
            npcLookupRes.rec->GetScriptData(&scriptData,
                                            compressedFieldsCache);
            return scriptData;
          });
      }
    }

    if (!scriptData) {
      scriptData = espm::ScriptData();
      record->GetScriptData(&*scriptData, compressedFieldsCache);
    }

    auto& scriptsInStorage =
      GetParent()->GetScriptStorage()->ListScripts(false);
    for (auto& script : scriptData->scripts) {
      // THORNSWOOD (Thornswood #8771). A placed thing's record can take off a
      // script its base carries, and 253 of Skyrim.esm's do: a lever of a
      // puzzle, a plate or a trap's box that its room's own script works. The
      // name comes after the base's and may be in another case.
      if (script.IsRemoved()) {
        if (auto it = findName(script.scriptName); it != scriptNames.end()) {
          scriptNames.erase(it);
        }
        continue;
      }
      if (scriptsInStorage.count(
            { script.scriptName.begin(), script.scriptName.end() })) {

        if (findName(script.scriptName) == scriptNames.end()) {
          scriptNames.push_back(script.scriptName);
        }
      } else if (auto wst = GetParent();
                 wst && wst->FirstAskForMissingScript(script.scriptName))
        wst->logger->warn("Script '{}' not found in the script storage "
                          "(first on {:x}; said once per script)",
                          script.scriptName, GetFormId());
    }
  }

  // THORNSWOOD (Thornswood #8192). Upstream dropped two scripts here by
  // name: DA06PreRitualSceneTriggerScript, because Quest.GetStage answered 0
  // for every quest, and CritterSpawn, because Game.GetPlayer() in its
  // OnLoad had no actor ("Unable to determine Actor for 'Game.GetPlayer' in
  // 'OnLoad'"). Quests are server objects with their real stage now
  // (Quests.h, #8191), and OnInit, OnCellLoad and OnLoad are sent for the
  // person whose arrival loaded the object (Subscribe), so both run as the
  // game's other scripts do and no script is dropped by name.

  if (!scriptNames.empty()) {
    pImpl->scriptState = std::make_unique<ScriptState>();

    std::vector<VirtualMachine::ScriptInfo> scriptInfo;
    for (auto& scriptName : scriptNames) {
      auto scriptVariablesHolder = std::make_shared<ScriptVariablesHolder>(
        scriptName, base, refr, base.parent, &compressedFieldsCache,
        GetParent());
      scriptInfo.push_back({ scriptName, std::move(scriptVariablesHolder) });
    }

    GetParent()->GetPapyrusVm().AddObject(ToGameObject(), scriptInfo);

    // THORNSWOOD (Thornswood #8402). What its scripts held before a restart,
    // taken back before any of them runs.
    if (ChangeForm().scripts) {
      SetSavedScripts(ListActivePexInstances(), *ChangeForm().scripts);
    }
  }
}

void MpObjectReference::SendInventoryUpdate()
{
  constexpr int kChannelSetInventory = 0;
  auto actor = AsActor();
  if (actor) {
    SetInventoryMessage message;
    // THORNSWOOD PATCH (Thornswood #3159): with a bench's stock in it while
    // one is open. See MpActor::BenchStock.
    message.inventory = actor->GetInventoryWithBenchStock();
    actor->SendToUserDeferred(message, true, kChannelSetInventory, true);
    return;
  }

  // THORNSWOOD PATCH (Thornswood #3159). A container in somebody's open bench
  // stock is part of what their client is shown, so a change to it is sent
  // to them as well, at the end of the tick like their own. A reader whose
  // stock no longer names this container is passed over and dropped.
  if (pImpl->benchStockReaders.empty()) {
    return;
  }
  auto worldState = GetParent();
  auto readers = pImpl->benchStockReaders;
  for (uint32_t readerId : readers) {
    std::shared_ptr<MpForm> form;
    if (worldState) {
      form = worldState->LookupFormById(readerId);
    }
    auto refr = form ? form->AsObjectReference() : nullptr;
    auto reader = refr ? refr->AsActor() : nullptr;
    bool reads = false;
    if (reader) {
      const auto& stock = reader->GetBenchStock();
      reads = stock && stock->open &&
        std::find(stock->containerIds.begin(), stock->containerIds.end(),
                  GetFormId()) != stock->containerIds.end();
    }
    if (!reads) {
      pImpl->benchStockReaders.erase(readerId);
      continue;
    }
    reader->SendInventoryUpdate();
  }
}

void MpObjectReference::SetBenchStockReader(uint32_t actorId, bool reading)
{
  if (reading) {
    pImpl->benchStockReaders.insert(actorId);
  } else {
    pImpl->benchStockReaders.erase(actorId);
  }
}

void MpObjectReference::SendOpenContainer(uint32_t targetId, bool plainPack)
{
  auto actor = AsActor();
  // OpenContainer has no caster: the client activates its own character.
  // Forwarding a hosted NPC's activation makes its host sit at the NPC's
  // furniture or activate the NPC's object. Only connected actors need this
  // response; NPC occupancy and other shared state are handled separately.
  if (actor && actor->GetUserId() != Networking::InvalidUserId) {
    OpenContainerMessage msg;
    msg.target = targetId;
    if (plainPack) {
      msg.plainPack = true;
    }
    actor->SendToUser(msg, true);
  }
}

std::vector<espm::CONT::ContainerObject> GetOutfitObjects(
  WorldState* worldState, const std::vector<FormDesc>& templateChain,
  const espm::LookupResult& lookupRes)
{
  auto& compressedFieldsCache = worldState->GetEspmCache();

  std::vector<espm::CONT::ContainerObject> res;

  if (auto baseNpc = espm::Convert<espm::NPC_>(lookupRes.rec)) {
    auto baseId = lookupRes.ToGlobalId(lookupRes.rec->GetId());
    auto outfitId = EvaluateTemplate<espm::NPC_::UseInventory>(
      worldState, baseId, templateChain,
      [](const auto& npcLookupRes, const auto& npcData) {
        return npcLookupRes.ToGlobalId(npcData.defaultOutfitId);
      });

    auto outfitLookupRes =
      worldState->GetEspm().GetBrowser().LookupById(outfitId);
    auto outfit = espm::Convert<espm::OTFT>(outfitLookupRes.rec);
    auto outfitData =
      outfit ? outfit->GetData(compressedFieldsCache) : espm::OTFT::Data();

    for (uint32_t i = 0; i != outfitData.count; ++i) {
      auto outfitElementId = outfitLookupRes.ToGlobalId(outfitData.formIds[i]);
      res.push_back({ outfitElementId, 1 });
    }
  }
  return res;
}

std::vector<espm::CONT::ContainerObject> GetInventoryObjects(
  WorldState* worldState, const std::vector<FormDesc>& templateChain,
  const espm::LookupResult& lookupRes)
{
  auto& compressedFieldsCache = worldState->GetEspmCache();

  auto baseContainer = espm::Convert<espm::CONT>(lookupRes.rec);
  if (baseContainer) {
    return baseContainer->GetData(compressedFieldsCache).objects;
  }

  auto baseNpc = espm::Convert<espm::NPC_>(lookupRes.rec);
  if (baseNpc) {
    auto baseId = lookupRes.ToGlobalId(lookupRes.rec->GetId());
    return EvaluateTemplate<espm::NPC_::UseInventory>(
      worldState, baseId, templateChain,
      [](const auto&, const auto& npcData) { return npcData.objects; });
  }

  return {};
}

void MpObjectReference::AddContainerObject(
  const espm::CONT::ContainerObject& entry,
  std::map<uint32_t, uint32_t>* itemsToAdd)
{
  auto& espm = GetParent()->GetEspm();
  auto formLookupRes = espm.GetBrowser().LookupById(entry.formId);
  auto leveledItem = espm::Convert<espm::LVLI>(formLookupRes.rec);
  if (leveledItem) {
    constexpr uint32_t kCountMult = 1;
    auto map = LeveledListUtils::EvaluateListRecurse(
      espm.GetBrowser(), formLookupRes, kCountMult,
      LeveledListUtils::kPlayerCharacterLevel, chanceNoneOverride.get(),
      &GetParent()->scriptAddedForms);
    for (auto& p : map) {
      (*itemsToAdd)[p.first] += p.second;
    }
  } else {
    (*itemsToAdd)[entry.formId] += entry.count;
  }
}

void MpObjectReference::EnsureBaseContainerAdded(espm::Loader& espm)
{
  if (ChangeForm().baseContainerAdded) {
    return;
  }

  auto worldState = GetParent();
  if (!worldState) {
    return;
  }

  // A base record type the server settings name in forbiddenBaseContainer
  // brings none of its record's contents: the reference starts empty and
  // holds only what the gamemode or a person puts in it (Thornswood #3078).
  // Nothing is marked, so the record is read again only if the setting
  // changes.
  if (worldState->IsBaseContainerForbidden(baseType)) {
    return;
  }

  auto actor = AsActor();
  const bool inheritedNpcGear = actor && !actor->IsCreatedAsPlayer();
  const std::vector<FormDesc> kEmptyTemplateChain;
  const std::vector<FormDesc>& templateChain =
    actor ? actor->GetTemplateChain() : kEmptyTemplateChain;

  auto lookupRes = espm.GetBrowser().LookupById(GetBaseId());

  std::map<uint32_t, uint32_t> itemsToAdd, itemsToEquip;

  auto inventoryObjects =
    GetInventoryObjects(GetParent(), templateChain, lookupRes);
  for (auto& entry : inventoryObjects) {
    AddContainerObject(entry, &itemsToAdd);
  }

  auto outfitObjects = GetOutfitObjects(GetParent(), templateChain, lookupRes);
  for (auto& entry : outfitObjects) {
    // THORNSWOOD (Thornswood #6717). A leveled outfit entry is drawn once and
    // the same pieces go into the pack and onto the equipment record. Two
    // separate draws gave the record pieces the pack never got.
    std::map<uint32_t, uint32_t> drawn;
    AddContainerObject(entry, &drawn);
    for (auto& p : drawn) {
      itemsToAdd[p.first] += p.second;
      itemsToEquip[p.first] += p.second;
    }
  }
  if (inheritedNpcGear) {
    // Do not create vanilla pockets. Only equipment needed by the NPC's
    // appearance and combat enters its inventory, with non-transferable origin.
    for (auto it = itemsToAdd.begin(); it != itemsToAdd.end();) {
      const auto record = espm.GetBrowser().LookupById(it->first).rec;
      const auto type = record ? record->GetType().ToString() : "";
      bool equipment = type == "WEAP" || type == "ARMO" || type == "AMMO" ||
        type == "SCRL";
      if (auto light = espm::Convert<espm::LIGH>(record)) {
        equipment = (light->GetData(worldState->GetEspmCache()).data.flags &
                     espm::LIGH::CanBeCarried) != 0;
      }
      if (equipment) {
        ++it;
      } else {
        itemsToEquip.erase(it->first);
        it = itemsToAdd.erase(it);
      }
    }
  }
  if (actor) {
    Equipment eq;
    for (auto& p : itemsToEquip) {
      Inventory::Entry e;
      e.baseId = p.first;
      e.count = p.second;
      if (inheritedNpcGear) e.npcEquipment = true;
      e.SetWorn(Inventory::Worn::Right);
      eq.inv.AddItems({ e });
    }
    actor->SetEquipment(eq);
  }

  std::vector<Inventory::Entry> entries;
  for (auto& p : itemsToAdd) {
    Inventory::Entry entry(p.first, p.second);
    if (inheritedNpcGear) entry.npcEquipment = true;
    entries.push_back(entry);
  }
  // AddItems marks a nonempty container in the same edit as its inventory.
  // Finish the empty case before publication can reload or replace this form.
  if (entries.empty()) {
    EditChangeForm([&](MpChangeFormREFR& changeForm) {
      changeForm.baseContainerAdded = true;
    });
  }
  AddItems(entries);
}

void MpObjectReference::CheckInteractionAbility(MpObjectReference& refr)
{
  auto& loader = GetParent()->GetEspm();
  auto& compressedFieldsCache = GetParent()->GetEspmCache();

  auto casterWorldId = refr.GetCellOrWorld().ToFormId(GetParent()->espmFiles);
  auto targetWorldId = GetCellOrWorld().ToFormId(GetParent()->espmFiles);

  auto casterWorld = loader.GetBrowser().LookupById(casterWorldId).rec;
  auto targetWorld = loader.GetBrowser().LookupById(targetWorldId).rec;

  if (targetWorld != casterWorld) {
    const char* casterWorldName =
      casterWorld ? casterWorld->GetEditorId(compressedFieldsCache) : "<null>";

    const char* targetWorldName =
      targetWorld ? targetWorld->GetEditorId(compressedFieldsCache) : "<null>";

    throw std::runtime_error(fmt::format(
      "WorldSpace doesn't match: caster is in {} ({:#x}), target is in "
      "{} ({:#x})",
      casterWorldName, casterWorldId, targetWorldName, targetWorldId));
  }
}

// THORNSWOOD (Thornswood #6252). Said to each person near this form, once.
// An NPC near it has nobody to tell: until 16 Nov 2026 its copy went on to
// the person hosting it (GetActorToSendTo), who heard it once as a listener
// already, or whose game never loaded this form, so a person hosting k NPCs
// near it got it k+1 times. GetActorToSendTo stays for a message to one
// actor, which its hoster carries out for it.
void MpObjectReference::SendMessageToActorListeners(const IMessageBase& msg,
                                                    bool reliable) const
{
  VisitCurrentActorListeners([&](MpActor& listener) {
    if (listener.GetUserId() != Networking::InvalidUserId)
      listener.SendToUser(msg, reliable);
  });
}

void MpObjectReference::VisitCurrentActorListeners(
  const std::function<void(MpActor&)>& visitor) const
{
  const auto world = GetParent();
  const auto keepSource = world ? world->LookupFormById(GetFormId()) : nullptr;
  if (keepSource.get() != this) return;
  const auto actor = AsActor();
  const auto runtime = actor ? actor->GetRuntimeIdentity() : 0;
  struct Listener {
    std::shared_ptr<MpActor> actor;
    uint64_t runtime;
  };
  std::vector<Listener> snapshot;
  for (auto listener : GetActorListeners()) {
    auto held = std::dynamic_pointer_cast<MpActor>(world->LookupFormById(listener->GetFormId()));
    if (held.get() == listener)
      snapshot.push_back({held, held->GetRuntimeIdentity()});
  }
  for (const auto& listener : snapshot) {
    if (world->LookupFormById(GetFormId()).get() != this ||
        (actor && !actor->HasRuntimeIdentity(runtime))) return;
    const auto& current = GetActorListeners();
    if (!listener.actor->HasRuntimeIdentity(listener.runtime) ||
        std::find(current.begin(), current.end(), listener.actor.get()) == current.end()) continue;
    visitor(*listener.actor);
  }
}

void MpObjectReference::BeforeDestroy()
{
  if (this->occupant && this->occupantDestroySink) {
    this->occupant->RemoveEventSink(this->occupantDestroySink);
  }
  if (const auto& open = pImpl->openContainer) {
    for (const auto& opener : open->openers) {
      opener.actor->RemoveEventSink(opener.destroySink);
      opener.actor->RemoveEventSink(opener.disableSink);
    }
    open->openers.clear();
  }

  // THORNSWOOD (Thornswood #9567). A destroyed character leaves the profile
  // index with the world (ForgetProfileIndex).
  ForgetProfileIndex();

  // Move far far away calling OnTriggerExit, unsubscribing, etc
  SetPos({ -1'000'000'000, 0, 0 });

  MpForm::BeforeDestroy();

  RemoveFromGridAndUnsubscribeAll();

  // THORNSWOOD (Thornswood #9022). It also stops listening to what is near
  // it, so no neighbour keeps a pointer to it once it is gone. The move
  // above does that only for a reference that is enabled: a disabled one
  // left the grid at Disable, its move updates no subscriptions, and each
  // neighbour still listed it as a listener and reached through the freed
  // pointer at its own next move.
  UnsubscribeFromAll();

  // THORNSWOOD (Thornswood #8379). The script machine was given this
  // reference's object in InitScripts; it lets go of it with the reference.
  if (pImpl->scriptState) {
    GetParent()->GetPapyrusVm().RemoveObject(ToGameObject());
  }
  // Destroy can run without Delete. A new object can reuse this ID.
  if (!IsEspmForm()) {
    GetParent()->scriptAddedForms.ForgetReference(GetFormId());
  }
}

float MpObjectReference::GetTotalItemWeight() const
{
  const auto& entries = GetInventory().entries;
  const auto calculateWeight = [this](float sum,
                                      const Inventory::Entry& entry) {
    const auto& espm = GetParent()->GetEspm();
    const auto* record = espm.GetBrowser().LookupById(entry.baseId).rec;
    if (!record) {
      spdlog::warn(
        "MpObjectReference::GetTotalItemWeight of ({:x}): Record of form "
        "({}) is nullptr",
        GetFormId(), entry.baseId);
      return 0.f;
    }
    float weight = GetWeightFromRecord(record, GetParent()->GetEspmCache());
    if (!espm::utils::IsItem(record->GetType())) {
      spdlog::warn("Unsupported espm type {} has been detected, when "
                   "calculating overall weight.",
                   record->GetType().ToString());
    } else {
      spdlog::trace("Weight: {} for record of type {}", weight,
                    record->GetType().ToString());
    }
    return sum + entry.count * weight;
  };

  return std::accumulate(entries.begin(), entries.end(), 0.f, calculateWeight);
}

namespace {
nlohmann::json DungeonRewardState(const DynamicFields& fields)
{
  const auto dump =
    fields.GetValueDump(MpObjectReference::kDungeonRewardProperty);
  if (dump.empty()) {
    return nlohmann::json();
  }
  return nlohmann::json::parse(dump, nullptr, false);
}
}

bool MpObjectReference::IsDungeonRewardContainer() const
{
  return DungeonRewardState(GetDynamicFields()).is_object();
}

bool MpObjectReference::IsDungeonRewardReady() const
{
  const auto state = DungeonRewardState(GetDynamicFields());
  return state.is_object() && state.contains("ready") &&
    state["ready"].is_boolean() && state["ready"].get<bool>();
}

void MpObjectReference::ConfigureDungeonReward(const std::string& commandJson)
{
  if (AsActor() || GetBaseType() != "CONT" || !GetParent()) {
    throw std::runtime_error("Dungeon reward target must be a container");
  }
  if (GetFormId() < 0xff000000) {
    const auto reference = espm::GetData<espm::REFR>(GetFormId(), GetParent());
    if (reference.ownerFaction) {
      throw std::runtime_error(
        "Plugin-owned chest cannot become a dungeon reward");
    }
  }
  const auto command = nlohmann::json::parse(commandJson);
  const auto run = command.at("runId").get<std::string>();
  const auto operation = command.at("operation").get<std::string>();
  if (run.empty() || run.size() > 240) {
    throw std::runtime_error("Invalid dungeon run identity");
  }
  auto state = DungeonRewardState(GetDynamicFields());
  if (!state.is_object()) {
    state = nlohmann::json::object();
  }
  const auto currentRun = state.value("runId", std::string());
  const auto heldBefore = GetInventory().References();
  const auto changed = [&] {
    NoteGainedItems(heldBefore);
    NoteLostItems(heldBefore);
    SendInventoryUpdate();
  };
  if (operation == "prepare") {
    if (currentRun == run) {
      return; // Sent again: never clears a grant already put in.
    }
    if (pImpl->openContainer && !pImpl->openContainer->openers.empty()) {
      throw std::runtime_error("Dungeon chest is still occupied");
    }
    EditChangeForm([&](MpChangeFormREFR& change) {
      change.inv = Inventory();
      change.baseContainerAdded = true;
      change.nextRelootDatetime = 0;
      change.dynamicFields.SetValueDump(
        kDungeonRewardProperty,
        nlohmann::json{ { "runId", run }, { "grantId", "" }, { "ready", false } }
          .dump());
    });
    changed();
    return;
  }
  if (currentRun != run) {
    throw std::runtime_error("Dungeon reward run mismatch");
  }
  const auto grant = command.at("grantId").get<std::string>();
  if (grant.empty() || grant.size() > 512) {
    throw std::runtime_error("Invalid dungeon grant identity");
  }
  const auto currentGrant = state.value("grantId", std::string());
  if (operation == "apply") {
    if (currentGrant == grant) {
      return;
    }
    if (!currentGrant.empty()) {
      throw std::runtime_error("Dungeon chest already has a different grant");
    }
    const auto& items = command.at("entries");
    if (!items.is_array() || items.size() > 64) {
      throw std::runtime_error("Dungeon reward exceeds entry limit");
    }
    nlohmann::json entries = nlohmann::json::array();
    for (const auto& item : items) {
      const auto& baseId = item.at("baseId");
      const auto& count = item.at("count");
      if (!baseId.is_number_unsigned() || !count.is_number_unsigned() ||
          baseId.get<uint64_t>() == 0 ||
          baseId.get<uint64_t>() > UINT32_MAX ||
          count.get<uint64_t>() == 0 || count.get<uint64_t>() > 1000000) {
        throw std::runtime_error("Invalid dungeon reward item");
      }
      entries.push_back({ { "baseId", baseId }, { "count", count } });
    }
    const auto inventory =
      Inventory::FromGamemodeJson(nlohmann::json{ { "entries", entries } });
    EditChangeForm([&](MpChangeFormREFR& change) {
      change.inv = inventory;
      change.baseContainerAdded = true;
      change.dynamicFields.SetValueDump(
        kDungeonRewardProperty,
        nlohmann::json{ { "runId", run }, { "grantId", grant }, { "ready", false } }
          .dump());
    });
    changed();
  } else if (operation == "open") {
    if (currentGrant != grant) {
      throw std::runtime_error("Dungeon grant mismatch");
    }
    if (state.value("ready", false)) {
      return;
    }
    state["ready"] = true;
    EditChangeForm([&](MpChangeFormREFR& change) {
      change.dynamicFields.SetValueDump(kDungeonRewardProperty, state.dump());
    });
  } else {
    throw std::runtime_error("Unknown dungeon reward operation");
  }
}
