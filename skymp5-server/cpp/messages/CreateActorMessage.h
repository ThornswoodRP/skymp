#pragma once
#include "../server_guest_lib/AnimationData.h"
#include "../server_guest_lib/Appearance.h"
#include "../server_guest_lib/Equipment.h"
#include "../server_guest_lib/Inventory.h"
#include "MessageBase.h"
#include "MsgType.h"
#include <map>
#include <type_traits>

struct Transform
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("worldOrCell", worldOrCell)
      .Serialize("pos", pos)
      .Serialize("rot", rot);
  }

  uint32_t worldOrCell = 0;
  std::array<float, 3> pos = { 0.f, 0.f, 0.f };
  std::array<float, 3> rot = { 0.f, 0.f, 0.f };
};

struct SetNodeTextureSetEntry
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("nodeName", nodeName)
      .Serialize("textureSetId", textureSetId);
  }

  std::string nodeName;
  uint32_t textureSetId = 0;
};

struct SetNodeScaleEntry
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("nodeName", nodeName).Serialize("scale", scale);
  }

  std::string nodeName;
  float scale = 0.f;
};

struct CustomPropsEntry
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("propName", propName)
      .Serialize("propValueJsonDump", propValueJsonDump);
  }

  std::string propName;
  std::string propValueJsonDump;
};

struct CreateActorMessageAdditionalProps
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("isOpen", isOpen)
      .Serialize("isHarvested", isHarvested)
      .Serialize("setNodeTextureSet", setNodeTextureSet)
      .Serialize("setNodeScale", setNodeScale)
      .Serialize("isDisabled", isDisabled)
      .Serialize("lastAnimation", lastAnimation)
      .Serialize("displayName", displayName)
      .Serialize("isHostedByOther", isHostedByOther)
      .Serialize("isRaceMenuOpen", isRaceMenuOpen)
      .Serialize("learnedSpells", learnedSpells)
      .Serialize("learnedEnchantments", learnedEnchantments)
      .Serialize("healRate", healRate)
      .Serialize("healRateMult", healRateMult)
      .Serialize("health", health)
      .Serialize("magickaRate", magickaRate)
      .Serialize("magickaRateMult", magickaRateMult)
      .Serialize("magicka", magicka)
      .Serialize("staminaRate", staminaRate)
      .Serialize("staminaRateMult", staminaRateMult)
      .Serialize("stamina", stamina)
      .Serialize("healthPercentage", healthPercentage)
      .Serialize("staminaPercentage", staminaPercentage)
      .Serialize("magickaPercentage", magickaPercentage)
      .Serialize("templateChain", templateChain)
      .Serialize("inventory", inventory)
      .Serialize("isDead", isDead)
      .Serialize("droppedByMe", droppedByMe)
      .Serialize("destructionStage", destructionStage)
      .Serialize("destructionDamage", destructionDamage)
      .Serialize("isLocked", isLocked)
      .Serialize("lockLatch", lockLatch)
      .Serialize("lockLevel", lockLevel);
  }

  std::optional<bool> isOpen;
  std::optional<bool> isHarvested;
  std::optional<std::vector<SetNodeTextureSetEntry>> setNodeTextureSet;
  std::optional<std::vector<SetNodeScaleEntry>> setNodeScale;
  std::optional<bool> isDisabled;
  std::optional<std::string> lastAnimation;
  std::optional<std::string> displayName;
  std::optional<bool> isHostedByOther;
  std::optional<bool> isRaceMenuOpen;
  std::optional<std::vector<uint32_t>> learnedSpells;
  // THORNSWOOD PATCH (Thornswood #4579). For the person's own character only:
  // the magic effects disenchanting taught it (MpChangeForm), which the
  // client marks known in its fresh game.
  std::optional<std::vector<uint32_t>> learnedEnchantments;
  std::optional<float> healRate;
  std::optional<float> healRateMult;
  std::optional<float> health;
  std::optional<float> magickaRate;
  std::optional<float> magickaRateMult;
  std::optional<float> magicka;
  std::optional<float> staminaRate;
  std::optional<float> staminaRateMult;
  std::optional<float> stamina;
  std::optional<float> healthPercentage;
  std::optional<float> staminaPercentage;
  std::optional<float> magickaPercentage;
  std::optional<std::vector<uint32_t>> templateChain;
  std::optional<Inventory> inventory;

  // TODO: take a look why doubles CreateActorMessageMainProps
  std::optional<bool> isDead;

  // THORNSWOOD PATCH (Thornswood #6718). Sent only to the character who
  // dropped this reference (MpObjectReference::GetDroppedBy), whose client
  // then owns it as the game's own drop would.
  std::optional<bool> droppedByMe;

  // THORNSWOOD (Thornswood #8582). A damaged destructible reference's stage
  // (as Papyrus numbers it) and the damage it has taken, which the client
  // shows with the game's own destruction (MpObjectReference::DamageObject).
  std::optional<uint32_t> destructionStage;
  std::optional<float> destructionDamage;

  // THORNSWOOD (Thornswood #9062). Whether the reference's lock is shut, as
  // the server keeps it (MpObjectReference::IsLocked), for a reference that
  // has a lock the server keeps. The client locks or opens its own copy to
  // match. Absent for a reference with no lock.
  std::optional<bool> isLocked;

  // THORNSWOOD (Thornswood #9062). True on the half of a load door that
  // opens from its side while the lock is shut (MpObjectReference::
  // HasLockLatch), so the client sends that press to the server rather than
  // running the lockpicking game. Absent otherwise.
  std::optional<bool> lockLatch;

  // THORNSWOOD (Thornswood #9672). The lock's level when a script on the
  // server set it (MpObjectReference::SetLockLevel), which the client gives
  // its own copy of the lock. Absent while the lock keeps the plugin's.
  std::optional<int32_t> lockLevel;
};

struct CreateActorMessageMainProps
{
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("refrId", refrId)
      .Serialize("baseId", baseId)
      .Serialize("appearance", appearance)
      .Serialize("equipment", equipment)
      .Serialize("animation", animation)
      .Serialize("isDead", isDead);
  }

  std::optional<uint64_t> refrId;
  std::optional<uint32_t> baseId = 0;
  std::optional<Appearance> appearance;
  std::optional<Equipment> equipment;
  std::optional<AnimationData> animation;
  std::optional<bool> isDead;
};

struct CreateActorMessage
  : public MessageBase<CreateActorMessage>
  , public CreateActorMessageMainProps
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::CreateActor)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("idx", idx)
      .Serialize("baseRecordType", baseRecordType)
      .Serialize("transform", transform)
      .Serialize("isMe", isMe)
      .Serialize("props", props)
      .Serialize("customPropsJsonDumps", customPropsJsonDumps);

    CreateActorMessageMainProps::Serialize(archive);
  }

  uint32_t idx = 0;
  std::optional<std::string> baseRecordType;
  Transform transform;
  bool isMe = false;
  CreateActorMessageAdditionalProps props;
  std::vector<CustomPropsEntry> customPropsJsonDumps;
};
