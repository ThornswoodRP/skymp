#pragma once
#include "IPapyrusClass.h"

class PapyrusActor final : public IPapyrusClass<PapyrusActor>
{
public:
  const char* GetName() override { return "Actor"; }

  VarValue DrawWeapon(VarValue self, const std ::vector<VarValue>& arguments);
  VarValue UnequipAll(VarValue self, const std ::vector<VarValue>& arguments);
  VarValue PlayIdle(VarValue self, const std ::vector<VarValue>& arguments);
  VarValue GetSitState(VarValue self, const std ::vector<VarValue>& arguments);

  VarValue IsWeaponDrawn(VarValue self,
                         const std::vector<VarValue>& arguments);

  VarValue RestoreActorValue(VarValue self,
                             const std::vector<VarValue>& arguments);

  VarValue SetActorValue(VarValue self,
                         const std::vector<VarValue>& arguments);

  VarValue DamageActorValue(VarValue self,
                            const std::vector<VarValue>& arguments);

  VarValue IsEquipped(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetActorValuePercentage(VarValue self,
                                   const std::vector<VarValue>& arguments);

  VarValue SetAlpha(VarValue self, const std::vector<VarValue>& arguments);

  VarValue EquipItem(VarValue self, const std::vector<VarValue>& arguments);

  VarValue EquipItemEx(VarValue self, const std::vector<VarValue>& arguments);

  VarValue EquipSpell(VarValue self, const std::vector<VarValue>& arguments);

  VarValue UnequipItem(VarValue self, const std::vector<VarValue>& arguments);

  VarValue SetDontMove(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #8190)
  VarValue GetActorBase(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsSneaking(VarValue self,
                      const std::vector<VarValue>& arguments) const noexcept;
  VarValue IsDead(VarValue self,
                  const std::vector<VarValue>& arguments) const noexcept;

  VarValue GetEquippedItemType(VarValue self,
                               const std::vector<VarValue>& arguments);
  VarValue WornHasKeyword(VarValue self,
                          const std::vector<VarValue>& arguments);

  VarValue AddToFaction(VarValue self, const std::vector<VarValue>& arguments);

  VarValue IsInFaction(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetFactions(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #8190)
  VarValue GetFactionReaction(VarValue self,
                              const std::vector<VarValue>& arguments);
  VarValue GetRelationshipRank(VarValue self,
                               const std::vector<VarValue>& arguments);

  VarValue RemoveFromFaction(VarValue self,
                             const std::vector<VarValue>& arguments);

  VarValue AddSpell(VarValue self, const std::vector<VarValue>& arguments);

  VarValue RemoveSpell(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetRace(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetSpellCount(VarValue self,
                         const std::vector<VarValue>& arguments);

  VarValue GetNthSpell(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #9889). What the scripts of effects that place a
  // creature ask of it.
  VarValue Kill(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetGhost(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsGhost(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetPlayerTeammate(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue IsHostileToActor(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue StartCombat(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsInKillmove(VarValue self,
                        const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #9919). What the scripts of Odin's frost spells,
  // Destroy Living, Banish, Soul Trap and Accelerated Decay ask of it.
  VarValue GetActorValue(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue ModActorValue(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue IsCommandedActor(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue IsPlayerTeammate(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue IsInCombat(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetCriticalStage(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue AttachAshPile(VarValue self,
                         const std::vector<VarValue>& arguments);
  // Thornswood #10588
  VarValue GetBaseActorValue(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue GetLevel(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetFactionRank(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetEquippedSpell(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue GetEquippedWeapon(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue GetEquippedShield(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue DoCombatSpellApply(VarValue self,
                              const std::vector<VarValue>& arguments);
  VarValue DispelSpell(VarValue self, const std::vector<VarValue>& arguments);
  VarValue DispelAllSpells(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue StopCombat(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetHeadTracking(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue KeepOffsetFromActor(VarValue self,
                               const std::vector<VarValue>& arguments);
  VarValue ClearKeepOffsetFromActor(VarValue self,
                                    const std::vector<VarValue>& arguments);

  VarValue TrapSoul(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
