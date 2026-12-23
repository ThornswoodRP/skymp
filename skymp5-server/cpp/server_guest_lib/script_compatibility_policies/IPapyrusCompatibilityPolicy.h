#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

class ActiveMagicEffectGameObject;
class MpForm;
class MpActor;
class WorldState;
struct VarValue;

class IPapyrusCompatibilityPolicy
{
public:
  virtual ~IPapyrusCompatibilityPolicy() = default;

  // This actor will be treated as the player character when Papyrus scripts
  // trigger legacy APIs that are obviously not designed to be used in a
  // non-singleplayer environment (like Debug.Notification)
  virtual MpActor* GetDefaultActor(const char* className, const char* funcName,
                                   int32_t stackId) const = 0;

  virtual WorldState* GetWorldState() const { return nullptr; }

  virtual void SetDefaultActor(int32_t stackId, MpActor* actor) = 0;

  // THORNSWOOD (Thornswood #8191). The actor GetDefaultActor would give,
  // without its warning when there is none: a quest's stage fragment run by
  // a script's SetStage takes the calling script's actor with it.
  virtual MpActor* FindDefaultActor(int32_t stackId) const = 0;

  // form is null for an event sent to a quest, an alias or a magic effect.
  // eventActor (Thornswood #8192) is the person the event happens for when
  // its arguments don't name one: the person whose arrival loaded the
  // object, for OnInit, OnCellLoad and OnLoad.
  virtual void BeforeSendPapyrusEvent(MpForm* form, const char* eventName,
                                      const VarValue* arguments,
                                      size_t argumentsCount, int32_t stackId,
                                      MpActor* eventActor) = 0;

  // THORNSWOOD (Thornswood #9889). The magic effect whose script this stack
  // runs, or none. Set as its event is sent, so it holds for the whole
  // stack, a wait in the middle included.
  virtual void SetRunningEffect(
    int32_t stackId, std::weak_ptr<ActiveMagicEffectGameObject> effect) = 0;
  virtual std::shared_ptr<ActiveMagicEffectGameObject> FindRunningEffect(
    int32_t stackId) const = 0;
};
