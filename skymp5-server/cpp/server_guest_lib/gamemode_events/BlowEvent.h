#pragma once
#include "GameModeEvent.h"
#include <cstdint>

class MpActor;

// Thornswood #10527 and #10530. Asked when the server has worked out what a
// weapon's blow or a spell's hit on an actor does, before any of it is taken
// from the target's health. A hit the server refuses (too fast, too far, not
// theirs to strike with) never gets here.
//
// Until 28 Dec 2026 a gamemode could change a hit only after it had landed:
// onPapyrusEvent:OnHit comes before the damage is known, so Cover and Wall
// gave health back once it was gone, and gave nothing back for the blow that
// brought somebody down, because by then they were down. And nothing said
// what a block had kept off, so the stamina a block costs was guessed from
// what came through it.
//
// A listener changes what lands with the blowDamage property, readable and
// writable only inside its own onBlow. What it returns is not read. Arguments:
// the target, the aggressor, the weapon or spell (0x1f4 for bare hands), and
// one object:
//   damage   the health points the hit takes
//   stopped  the health points the target's block kept off it, 0 for none
//   health   the health points the target has before it
//   stamina  the stamina points the aggressor had when the swing began
//            (MpActor::GetStaminaAtSwing)
//   power, bash, sneak, blocked, spell   what kind of hit it is
//   perfect  a person raised the block just in time and it stopped everything
//            (MpActor::IsBlockJustRaised)
//   gallop   the aggressor struck from a horse at a run
//            (MountAuthority::IsGalloping)
class BlowEvent : public GameModeEvent
{
public:
  struct Kind
  {
    bool power = false;
    bool bash = false;
    bool sneak = false;
    bool blocked = false;
    bool perfect = false;
    bool spell = false;
    bool gallop = false;
  };

  BlowEvent(const MpActor& target_, const MpActor& aggressor_,
            uint32_t source_, float damage_, float stopped_, float health_,
            const Kind& kind_);

  const char* GetName() const override;

  std::string GetArgumentsJsonArray() const override;

  uint32_t GetTargetId() const noexcept;
  float GetDamage() const noexcept;

  // Health points, 0 or more. False, and nothing changed, for anything else.
  bool SetDamage(float damage_);

private:
  void OnFireSuccess(WorldState*) override {}

  uint32_t targetId = 0;
  uint32_t aggressorId = 0;
  uint32_t source = 0;
  float damage = 0.f;
  float stopped = 0.f;
  float health = 0.f;
  float stamina = 0.f;
  Kind kind;
};
