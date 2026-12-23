#include "PapyrusClassesFactory.h"

#include "PapyrusActiveMagicEffect.h"
#include "PapyrusActor.h"
#include "PapyrusActorBase.h"
#include "PapyrusAlias.h"
#include "PapyrusBook.h"
#include "PapyrusCell.h"
#include "PapyrusDebug.h"
#include "PapyrusEffectShader.h"
#include "PapyrusFaction.h"
#include "PapyrusForm.h"
#include "PapyrusFormList.h"
#include "PapyrusGame.h"
#include "PapyrusGlobalVariable.h"
#include "PapyrusImageSpaceModifier.h"
#include "PapyrusKeyword.h"
#include "PapyrusLeveledActor.h"
#include "PapyrusLeveledItem.h"
#include "PapyrusLeveledSpell.h"
#include "PapyrusMath.h"
#include "PapyrusMessage.h"
#include "PapyrusNetImmerse.h"
#include "PapyrusObjectReference.h"
#include "PapyrusPotion.h"
#include "PapyrusQuest.h"
#include "PapyrusSkymp.h"
#include "PapyrusSound.h"
#include "PapyrusSpell.h"
#include "PapyrusUtility.h"
#include "PapyrusVisualEffect.h"
#include "PapyrusWeapon.h"

std::vector<std::unique_ptr<IPapyrusClassBase>>
PapyrusClassesFactory::CreateAndRegister(
  VirtualMachine& vm,
  const std::shared_ptr<IPapyrusCompatibilityPolicy>& compatibilityPolicy)
{
  std::vector<std::unique_ptr<IPapyrusClassBase>> result;

  result.emplace_back(std::make_unique<PapyrusObjectReference>());
  result.emplace_back(std::make_unique<PapyrusGame>());
  result.emplace_back(std::make_unique<PapyrusForm>());
  result.emplace_back(std::make_unique<PapyrusMessage>());
  result.emplace_back(std::make_unique<PapyrusFormList>());
  result.emplace_back(std::make_unique<PapyrusDebug>());
  result.emplace_back(std::make_unique<PapyrusActor>());
  result.emplace_back(std::make_unique<PapyrusSkymp>());
  result.emplace_back(std::make_unique<PapyrusUtility>());
  result.emplace_back(std::make_unique<PapyrusEffectShader>());
  result.emplace_back(std::make_unique<PapyrusKeyword>());
  result.emplace_back(std::make_unique<PapyrusFaction>());
  result.emplace_back(std::make_unique<PapyrusCell>());
  result.emplace_back(std::make_unique<PapyrusSound>());
  result.emplace_back(std::make_unique<PapyrusNetImmerse>());
  result.emplace_back(std::make_unique<PapyrusPotion>());
  result.emplace_back(std::make_unique<PapyrusVisualEffect>());
  result.emplace_back(std::make_unique<PapyrusQuest>());
  result.emplace_back(std::make_unique<PapyrusLeveledActor>());
  result.emplace_back(std::make_unique<PapyrusLeveledItem>());
  result.emplace_back(std::make_unique<PapyrusLeveledSpell>());
  result.emplace_back(std::make_unique<PapyrusBook>());
  // THORNSWOOD (Thornswood #8191)
  result.emplace_back(std::make_unique<PapyrusAlias>());
  result.emplace_back(std::make_unique<PapyrusReferenceAlias>());
  result.emplace_back(std::make_unique<PapyrusLocationAlias>());
  result.emplace_back(std::make_unique<PapyrusActiveMagicEffect>());
  // THORNSWOOD (Thornswood #8376)
  result.emplace_back(std::make_unique<PapyrusGlobalVariable>());
  // THORNSWOOD (Thornswood #9919)
  result.emplace_back(std::make_unique<PapyrusSpell>());
  result.emplace_back(std::make_unique<PapyrusActorBase>());
  result.emplace_back(std::make_unique<PapyrusImageSpaceModifier>());
  // THORNSWOOD (Thornswood #8493)
  result.emplace_back(std::make_unique<PapyrusWeapon>());
  // THORNSWOOD (Thornswood #5035)
  result.emplace_back(std::make_unique<PapyrusMath>());

  for (auto& papyrusClass : result) {
    papyrusClass->Register(vm, compatibilityPolicy);
  }

  return result;
}
