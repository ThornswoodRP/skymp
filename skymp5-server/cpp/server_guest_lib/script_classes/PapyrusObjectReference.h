#pragma once
#include "IPapyrusClass.h"
#include <functional>

class MpObjectReference;

class PapyrusObjectReference final
  : public IPapyrusClass<PapyrusObjectReference>
{
public:
  const char* GetName() override { return "ObjectReference"; }

  VarValue IsHarvested(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsDisabled(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsEnabled(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsDeleted(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetScale(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetScale(VarValue self, const std::vector<VarValue>& arguments);
  VarValue EnableNoWait(VarValue self, const std::vector<VarValue>& arguments);
  VarValue DisableNoWait(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue AddItem(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RemoveItem(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RemoveAllItems(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetItemCount(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetAnimationVariableBool(VarValue self,
                                    const std::vector<VarValue>& arguments);
  // THORNSWOOD (Thornswood #9823). Throws somebody's character down: the
  // person's own game does it, and everybody else's hears of the fall and of
  // the getting up as the animations they are.
  VarValue PushActorAway(VarValue self,
                         const std::vector<VarValue>& arguments);
  // Thornswood #10588
  VarValue HasEffectKeyword(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue DropObject(VarValue self, const std::vector<VarValue>& arguments);
  VarValue PlaceAtMe(VarValue self, const std::vector<VarValue>& arguments);
  // THORNSWOOD PATCH (Thornswood #6718). PlaceAtMe for the server's own
  // callers: beforeShown runs on the new reference after it is in the world
  // and before any client is told about it, so what it sets is in the
  // create messages.
  VarValue PlaceAtMeBeforeShown(
    VarValue self, const std::vector<VarValue>& arguments,
    const std::function<void(MpObjectReference&)>& beforeShown);
  // THORNSWOOD (Thornswood #9889). An actor of the base at this reference.
  // A base this reference itself has makes the same NPC of it. A person
  // cannot be placed: None, and the log says so.
  VarValue PlaceActorAtMe(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetAngleX(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetAngleY(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetAngleZ(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetAngle(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Enable(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Disable(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Delete(VarValue self, const std::vector<VarValue>& arguments);
  VarValue BlockActivation(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue IsActivationBlocked(VarValue self,
                               const std::vector<VarValue>& arguments);
  VarValue Activate(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetPositionX(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetPositionY(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetPositionZ(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetPosition(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetTotalItemWeight(VarValue self,
                              const std::vector<VarValue>& arguments);

  VarValue GetBaseObject(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue PlayAnimation(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue PlayAnimationAndWait(VarValue self,
                                const std::vector<VarValue>& arguments);
  VarValue PlayGamebryoAnimation(VarValue self,
                                 const std::vector<VarValue>& arguments);
  VarValue MoveTo(VarValue self, const std::vector<VarValue>& arguments);

  VarValue SetOpen(VarValue self, const std::vector<VarValue>& arguments);

  VarValue Is3DLoaded(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetLinkedRef(VarValue self, const std::vector<VarValue>& arguments);

  VarValue GetNthLinkedRef(VarValue self,
                           const std::vector<VarValue>& arguments);

  VarValue GetParentCell(VarValue self,
                         const std::vector<VarValue>& arguments);

  VarValue GetOpenState(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #9062). The game's lock natives, on the lock the
  // server keeps (MpObjectReference::IsLocked).
  VarValue Lock(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsLocked(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetLockLevel(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetLockLevel(VarValue self, const std::vector<VarValue>& arguments);
  // THORNSWOOD (Thornswood #8493). See the definition.
  VarValue CalculateEncounterLevel(VarValue self,
                                   const std::vector<VarValue>& arguments);
  // THORNSWOOD (Thornswood #8991). See the definition.
  VarValue ProcessTrapHit(VarValue self,
                          const std::vector<VarValue>& arguments);

  VarValue GetTriggerObjectCount(VarValue self,
                                 const std::vector<VarValue>& arguments);

  VarValue GetAllItemsCount(VarValue self,
                            const std::vector<VarValue>& arguments);

  VarValue IsContainerEmpty(VarValue self,
                            const std::vector<VarValue>& arguments);

  static constexpr auto kOriginalNameExpression = R"(%original_name%)";

  // %original_name% will be replaced with the original localized name
  // client-side
  VarValue SetDisplayName(VarValue self,
                          const std::vector<VarValue>& arguments);

  VarValue GetDistance(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #8582). Destruction, kept by the server
  // (MpObjectReference::DamageObject).
  VarValue DamageObject(VarValue self, const std::vector<VarValue>& arguments);
  VarValue ClearDestruction(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue GetCurrentDestructionStage(VarValue self,
                                      const std::vector<VarValue>& arguments);
  VarValue SetActorCause(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue GetActorCause(VarValue self,
                         const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #8582). What the oil traps' scripts call once
  // they run on the server: a falling lamp disables its link chain, an oil
  // pool that is not used up resets itself after burning.
  VarValue EnableLinkChain(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue DisableLinkChain(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue Reset(VarValue self, const std::vector<VarValue>& arguments);

  // THORNSWOOD (Thornswood #9919). What a creature cries when a spell lands
  // on it (sayOnHitByMagicEffectScript).
  VarValue GetCurrentScene(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue Say(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
