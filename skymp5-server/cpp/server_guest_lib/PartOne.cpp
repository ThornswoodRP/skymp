#include "PartOne.h"
#include "HitMods.h"
#include <array>
#include <cassert>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "CreateActorMessage.h"
#include "CustomPacketMessage.h"
#include "DestroyActorMessage.h"
#include "GameClockMessage.h"
#include "HostStopMessage.h"
#include "SetRaceMenuOpenMessage.h"
#include "UpdateGameModeDataMessage.h"
#include "UpdateMovementMessage.h"

#include "ActionListener.h"
#include "FormCallbacks.h"
#include "MessageSerializerFactory.h"
#include "OpenSSLSigner.h"
#include "PacketParser.h"

PartOneSendTargetWrapper::PartOneSendTargetWrapper(
  Networking::ISendTarget& underlyingSendTarget_, std::function<bool(Networking::UserId)> blocked_)
  : underlyingSendTarget(underlyingSendTarget_), blocked(std::move(blocked_))
{
}

void PartOneSendTargetWrapper::Send(Networking::UserId targetUserId,
                                    Networking::PacketData data, size_t length,
                                    bool reliable)
{
  if (blocked && blocked(targetUserId)) return;
  return underlyingSendTarget.Send(targetUserId, data, length, reliable);
}

void PartOneSendTargetWrapper::Send(Networking::UserId targetUserId,
                                    const IMessageBase& message, bool reliable)
{
  SLNet::BitStream stream;

  PartOne::GetMessageSerializerInstance().Serialize(message, stream);

  Send(targetUserId,
       reinterpret_cast<Networking::PacketData>(stream.GetData()),
       stream.GetNumberOfBytesUsed(), reliable);
}

void PartOneSendTargetWrapper::SendObservation(Networking::UserId targetUserId,
                                    const IMessageBase& message, bool reliable)
{
  SLNet::BitStream stream;
  PartOne::GetMessageSerializerInstance().Serialize(message, stream);
  underlyingSendTarget.Send(targetUserId,
    reinterpret_cast<Networking::PacketData>(stream.GetData()),stream.GetNumberOfBytesUsed(),reliable);
}

void PartOneSendTargetWrapper::CloseObservationConnection(Networking::UserId userId)
{
  if (auto* server = dynamic_cast<Networking::IServer*>(&underlyingSendTarget)) server->CloseConnection(userId);
}

class FakeSendTarget : public Networking::ISendTarget
{
public:
  void Send(Networking::UserId targetUserId, Networking::PacketData data,
            size_t length, bool reliable) override
  {
    std::shared_ptr<IMessageBase> message;

    auto deserializeResult =
      PartOne::GetMessageSerializerInstance().Deserialize(data, length);
    nlohmann::json j;
    if (deserializeResult) {
      deserializeResult->message->WriteJson(j);
      message = std::move(deserializeResult->message);
    } else {
      std::string s(reinterpret_cast<const char*>(data + 1), length - 1);
      j = nlohmann::json::parse(s);
    }

    messages.push_back(PartOne::Message{ j, message, targetUserId, reliable });
  }

  std::vector<PartOne::Message> messages;
};

struct PartOne::Impl
{
  simdjson::dom::parser parser;
  espm::Loader* espm = nullptr;

  std::function<void(PartOneSendTargetWrapper* sendTarget,
                     MpObjectReference* emitter, MpObjectReference* listener)>
    onSubscribe, onUnsubscribe;

  espm::CompressedFieldsCache compressedFieldsCache;

  std::shared_ptr<PacketParser> packetParser;
  std::shared_ptr<ActionListener> actionListener;

  std::shared_ptr<spdlog::logger> logger;

  std::unique_ptr<PartOneSendTargetWrapper> sendTarget;
  std::unique_ptr<IDamageFormula> damageFormula{};
  FakeSendTarget fakeSendTarget;

  GamemodeApi::State gamemodeApiState;
  std::vector<uint8_t> updateGamemodeDataMsg;

  std::shared_ptr<OpenSSLSigner> sslSigner; // nullptr if no private key set
  std::string sslSignerKeyAlias;            // empty string
  bool enableGamemodeDataUpdatesBroadcast = false;

  PartOne::OnActorStreamIn onActorStreamIn;

  std::unique_ptr<MoveRelayBatch> moveRelays;
  struct Observation
  {
    uint32_t owner = 0, target = 0;
    uint64_t ownerRuntime = 0, targetRuntime = 0;
    std::string session;
    uint32_t frame = 0;
    std::chrono::steady_clock::time_point expires, nextFrame;
    FormDesc ownerWorld;
    NiPoint3 ownerPos;
    bool detached = false;
    bool closing = false;
    bool restoring = false;
  };
  std::map<Networking::UserId, Observation> observations;
  uint64_t observationSerial = 0;
};

PartOne::PartOne(Networking::ISendTarget* sendTarget)
{
  Init();
  SetSendTarget(sendTarget);
}

PartOne::PartOne(std::shared_ptr<Listener> listener,
                 Networking::ISendTarget* sendTarget)
{
  Init();
  AddListener(listener);
  SetSendTarget(sendTarget);
}

PartOne::~PartOne()
{
  // worldState may depend on serverState (actorsMap), we should reset it first
  worldState.Clear();
  serverState = {};
}

void PartOne::SetSendTarget(Networking::ISendTarget* sendTarget)
{
  Networking::ISendTarget* underlyingSendTargetToSet =
    sendTarget ? sendTarget : &pImpl->fakeSendTarget;

  pImpl->sendTarget.reset(
    new PartOneSendTargetWrapper(*underlyingSendTargetToSet,
      [this](Networking::UserId userId){return IsDetachedObserving(userId);}));
}

void PartOne::SetDamageFormula(std::unique_ptr<IDamageFormula> dmgFormula)
{
  pImpl->damageFormula = std::move(dmgFormula);
}

void PartOne::AddListener(std::shared_ptr<Listener> listener)
{
  worldState.listeners.push_back(listener);
}

bool PartOne::IsConnected(Networking::UserId userId) const
{
  return serverState.IsConnected(userId);
}

void PartOne::Tick()
{
  worldState.EnsureTickAllowed();
  TickPacketHistoryPlaybacks();
  TickDeferredMessages();
  mounts.Tick(*this);
  worldState.Tick();
  TickObservations();
}

uint32_t PartOne::CreateActor(uint32_t formId, const NiPoint3& pos,
                              float angleZ, uint32_t cellOrWorld,
                              ProfileId profileId)
{
  if (!formId) {
    formId = worldState.GenerateFormId();
  }
  worldState.AddForm(
    std::unique_ptr<MpActor>(
      new MpActor({ pos,
                    { 0, 0, angleZ },
                    FormDesc::FromFormId(cellOrWorld, worldState.espmFiles) },
                  CreateFormCallbacks())),
    formId);
  if (profileId >= 0) {
    auto& ac = worldState.GetFormAt<MpActor>(formId);
    ac.RegisterProfileId(profileId);
  }

  return formId;
}

// ONE SHOT, 23 Dec 2026, deleted in the next release (Thornswood #8157).
size_t PartOne::ForgetSavedValuesOf(const std::string& propertyName)
{
  size_t n = 0;
  for (auto& [profileId, actorIds] : worldState.actorIdByProfileId) {
    for (auto actorId : actorIds) {
      auto& form = worldState.LookupFormById(actorId);
      auto actor = dynamic_cast<MpActor*>(form.get());
      if (actor && actor->ForgetSavedPropertyValue(propertyName)) {
        ++n;
      }
    }
  }
  if (n > 0) {
    pImpl->logger->info("{} is a session property, so the copy of it saved "
                        "on {} characters was taken out (Thornswood #8157)",
                        propertyName, n);
  }
  return n;
}

void PartOne::SetUserActor(Networking::UserId userId, uint32_t actorFormId)
{
  serverState.EnsureUserExists(userId);
  if (auto it=pImpl->observations.find(userId); it!=pImpl->observations.end() && it->second.detached) {
    EndObservation(userId);
    pImpl->sendTarget->CloseObservationConnection(userId);
    return;
  }
  EndObservation(userId);

  if (actorFormId > 0) {
    auto& actor = worldState.GetFormAt<MpActor>(actorFormId);

    if (actor.IsServerControlled()) {
      throw std::runtime_error("Cannot attach a human to a server controlled NPC");
    }

    if (actor.IsDisabled()) {
      std::stringstream ss;
      ss << "Actor with id " << std::hex << actorFormId << " is disabled";
      throw std::runtime_error(ss.str());
    }

    // Revoke the outgoing human and its hosted NPCs before any callback from
    // the incoming actor can observe the previous session's authority.
    if (auto outgoing = serverState.ActorByUser(userId)) {
      mounts.Release(*this, outgoing->GetFormId());
      outgoing->HandOffHostedActors();
      outgoing->InvalidateRuntimeIdentity();
      // THORNSWOOD PATCH (Thornswood #8157). Their session on that actor
      // ends here, and its session properties with it.
      if (outgoing != &actor) {
        outgoing->ForgetSessionProperties();
      }
    }

    // Clear actor's hoster if any.
    // HostStop message will be sent on the next attempt to update actor's
    // movement
    // Possible fix for "players link to each other" bug
    // See also ActionListener::SendToNeighbours
    auto hosterActorIt = worldState.hosters.find(actor.GetFormId());
    if (hosterActorIt != worldState.hosters.end()) {
      worldState.hosters.erase(hosterActorIt);
    }

    // Both functions are required here, but it is NOT covered by unit tests
    // properly. If you do something wrong here, players will not be able to
    // interact with items in the same cell after reconnecting.
    actor.ReleaseHostedActors();
    actor.InvalidateRuntimeIdentity();
    actor.UnsubscribeFromAll();
    actor.RemoveFromGridAndUnsubscribeAll();

    serverState.actorsMap.Set(userId, &actor);

    // THORNSWOOD. The client starts echoing 0 on every new connection
    // (RemoteServer.handleConnectionAccepted), so no number given to an
    // earlier client of this actor may count as outstanding.
    actor.ForgetTeleportsForOwnClient();
    // THORNSWOOD (#6247). The new connection counts its moves from 1.
    actor.ForgetClientMoves();

    actor.ForceSubscriptionsUpdate();

    // We do the same in MpActor::ApplyChangeForm for non-player characters
    if (actor.IsDead() && !actor.IsRespawning()) {
      spdlog::info("PartOne::SetUserActor {} {:x} - respawning dead actor",
                   userId, actorFormId);
      actor.RespawnWithDelay();
    }

    // This is not currently saved client-side, so reset
    actor.SetLastAnimEvent(std::nullopt);

  } else {
    // THORNSWOOD PATCH (Thornswood #8157). As above: no actor, no session.
    if (auto outgoing = serverState.ActorByUser(userId)) {
      mounts.Release(*this, outgoing->GetFormId());
      outgoing->SetAnimationVariableBool(
        AnimationVariableBool::kVariable_IsSprinting, false);
      outgoing->ForgetSessionProperties();
    }
    serverState.actorsMap.Erase(userId);
  }
}

uint32_t PartOne::GetUserActor(Networking::UserId userId)
{
  serverState.EnsureUserExists(userId);

  auto actor = serverState.ActorByUser(userId);
  if (!actor) {
    return 0;
  }
  return actor->GetFormId();
}

std::string PartOne::GetUserGuid(Networking::UserId userId)
{
  serverState.EnsureUserExists(userId);
  return serverState.UserGuid(userId);
}

Networking::UserId PartOne::GetUserByActor(uint32_t formId)
{
  auto& form = worldState.LookupFormById(formId);
  if (form) {
    if (auto ac = form.get()->AsActor()) {
      return serverState.UserByActor(ac);
    }
  }
  return Networking::InvalidUserId;
}

void PartOne::DestroyActor(uint32_t actorFormId)
{
  std::shared_ptr<MpActor> destroyedForm;
  worldState.DestroyForm<MpActor>(actorFormId, &destroyedForm);

  serverState.actorsMap.Erase(destroyedForm.get());
}

void PartOne::SetRaceMenuOpen(uint32_t actorFormId, bool open)
{
  auto& actor = worldState.GetFormAt<MpActor>(actorFormId);

  if (actor.IsRaceMenuOpen() == open) {
    return;
  }

  actor.SetRaceMenuOpen(open);

  // THORNSWOOD #1560. With no owner yet, the flag is all there is to set: a
  // new character's is set before it is handed over, and the first packet its
  // owner gets carries it. Not a fault, so not a warning.
  auto userId = serverState.UserByActor(&actor);
  if (userId == Networking::InvalidUserId) {
    return;
  }

  SetRaceMenuOpenMessage message;
  message.open = open;
  pImpl->sendTarget->Send(userId, message, true);
}

void PartOne::SendCustomPacket(Networking::UserId userId,
                               const std::string& jContent)
{
  CustomPacketMessage message;
  message.contentJsonDump = jContent;
  pImpl->sendTarget->Send(userId, message, true);
}

namespace {
constexpr auto kObservationLease = std::chrono::seconds(3);
constexpr auto kObservationFrame = std::chrono::milliseconds(250);
constexpr size_t kObservationActors = 48;
constexpr size_t kObservationSessions = 8;

bool PublicForObservation(const MpActor& actor)
{
  if (!actor.ShouldPublishToOtherClients() || actor.IsDisabled()) return false;
  // Honor existing visual concealment even when its lease is stale; a false
  // negative is safer than sending a concealed staff character in a frame.
  const auto& raw=actor.GetDynamicFields().GetValueDump("thornswoodStaffVisible");
  if(raw.empty()||raw=="null")return true;
  const auto value=nlohmann::json::parse(raw,nullptr,false);
  return value.is_object() && value.contains("invisible") && value["invisible"].is_boolean() && !value["invisible"].get<bool>();
}

bool CanObserve(const MpActor* owner, const MpActor* target, bool detached)
{
  return owner && target && owner != target && owner->GetProfileId() > 0 &&
    target->GetProfileId() > 0 && !owner->IsDead() && !target->IsDead() &&
    !owner->IsDisabled() && PublicForObservation(*target) &&
    (detached || (owner->GetCellOrWorld() == target->GetCellOrWorld() &&
    std::find(target->GetActorListeners().begin(), target->GetActorListeners().end(), owner) != target->GetActorListeners().end()));
}
}

bool PartOne::BeginObservation(Networking::UserId userId, uint32_t targetActor, bool detached)
{
  if(targetActor<0xff000000u)return false;
  if (!serverState.IsConnected(userId) || pImpl->observations.count(userId) ||
      pImpl->observations.size() >= kObservationSessions) return false;
  auto* owner = serverState.ActorByUser(userId);
  auto targetRef = worldState.LookupFormById(targetActor);
  auto* target = targetRef ? targetRef->AsActor() : nullptr;
  if (!CanObserve(owner,target,detached) || !serverState.IsConnected(serverState.UserByActor(target))) return false;
  const auto now = std::chrono::steady_clock::now();
  const auto session = std::to_string(++pImpl->observationSerial);
  pImpl->observations.emplace(userId, Impl::Observation{owner->GetFormId(),targetActor,
    owner->GetRuntimeIdentity(),target->GetRuntimeIdentity(),session,0,now+kObservationLease,now,
    owner->GetCellOrWorld(),owner->GetPos(),detached,false,false});
  try {
    SendObservationPacket(userId,nlohmann::json{{"customPacketType","thornswoodObservationStart"},
      {"session",session},{"target",targetActor},{"detached",detached}},true);
  } catch (const std::exception& error) {
    pImpl->observations.erase(userId);
    spdlog::warn("Observation start delivery failed for session {}: {}",userId,error.what());
    return false;
  }
  return true;
}

bool PartOne::RenewObservation(Networking::UserId userId, uint32_t targetActor)
{
  auto it = pImpl->observations.find(userId);
  if (it == pImpl->observations.end() || it->second.closing || it->second.target != targetActor) return false;
  auto& row = it->second;
  if (!serverState.IsConnected(userId) || std::chrono::steady_clock::now() >= row.expires) return false;
  auto* owner = serverState.ActorByUser(userId);
  auto targetRef = worldState.LookupFormById(targetActor);
  auto* target = targetRef ? targetRef->AsActor() : nullptr;
  if (!CanObserve(owner,target,row.detached) || owner->GetFormId()!=row.owner ||
      owner->GetRuntimeIdentity()!=row.ownerRuntime || target->GetRuntimeIdentity()!=row.targetRuntime ||
      !serverState.IsConnected(serverState.UserByActor(target)) || owner->GetCellOrWorld()!=row.ownerWorld || owner->GetPos()!=row.ownerPos) return false;
  row.expires=std::chrono::steady_clock::now()+kObservationLease;
  return true;
}

bool PartOne::EndObservation(Networking::UserId userId)
{
  auto it = pImpl->observations.find(userId);
  if (it == pImpl->observations.end()) return false;
  const auto session = it->second.session;
  const bool detached = it->second.detached;
  if (it->second.closing) return false;
  if (detached && serverState.IsConnected(userId) && serverState.disconnectingUserId!=userId) {
    // Keep the old connection fenced until it is destroyed. A renderer that
    // lost its closing response can still reconnect without exposing gameplay.
    it->second.closing = true;
    it->second.expires = std::chrono::steady_clock::now()+std::chrono::seconds(45);
  } else {
    pImpl->observations.erase(it);
  }
  if (serverState.IsConnected(userId) && serverState.disconnectingUserId!=userId) {
    try { SendObservationPacket(userId,nlohmann::json{{"customPacketType","thornswoodObservationEnd"},{"session",session},{"detached",detached}},true); }
    catch(const std::exception& error) { spdlog::warn("Observation end delivery failed for session {}: {}",userId,error.what()); }
  }
  return true;
}

bool PartOne::IsObserving(Networking::UserId userId) const
{
  return pImpl->observations.count(userId) != 0;
}

bool PartOne::IsDetachedObserving(Networking::UserId userId) const
{
  auto it = pImpl->observations.find(userId);
  return it != pImpl->observations.end() && it->second.detached && !it->second.restoring;
}

void PartOne::SendObservationPacket(Networking::UserId userId,const nlohmann::json& packet,bool reliable)
{
  CustomPacketMessage frame;
  frame.contentJsonDump=packet.dump();
  pImpl->sendTarget->SendObservation(userId,frame,reliable);
}

bool PartOne::CloseObservationFromClient(Networking::UserId userId, std::string_view session)
{
  auto it = pImpl->observations.find(userId);
  if (it == pImpl->observations.end() || it->second.session != session) return false;
  return EndObservation(userId);
}

bool PartOne::RestoreObservationFromClient(Networking::UserId userId, std::string_view session)
{
  auto it=pImpl->observations.find(userId);
  if(it==pImpl->observations.end() || !it->second.detached || !it->second.closing || it->second.restoring || it->second.session!=session) return false;
  auto& row=it->second;
  auto* owner=serverState.ActorByUser(userId);
  if(!owner || owner->GetFormId()!=row.owner || owner->GetRuntimeIdentity()!=row.ownerRuntime) return false;
  row.restoring=true;
  row.expires=std::chrono::steady_clock::now()+std::chrono::seconds(150);
  // Reliable barrier. The original connection and subscriptions remain the
  // same. Replay their current public views and the owner's full private view.
  SendObservationPacket(userId,{{"customPacketType","thornswoodObservationRestore"},{"session",row.session}},true);
  GameClockMessage clock;
  clock.unixMs=static_cast<uint64_t>(worldState.gameClock.UnixMsNow());
  clock.rate=worldState.gameClock.Get().rate;
  GetSendTarget().Send(userId,clock,true);
  if(!pImpl->updateGamemodeDataMsg.empty())GetSendTarget().Send(userId,
      reinterpret_cast<Networking::PacketData>(pImpl->updateGamemodeDataMsg.data()),
      pImpl->updateGamemodeDataMsg.size(),true);
  const auto emitters=owner->GetEmitters();
  pImpl->onSubscribe(pImpl->sendTarget.get(),owner,owner);
  for(auto* emitter:emitters)if(emitter!=owner)pImpl->onSubscribe(pImpl->sendTarget.get(),emitter,owner);
  return true;
}

bool PartOne::FinishObservationRestore(Networking::UserId userId, std::string_view session)
{
  auto it=pImpl->observations.find(userId);
  if(it==pImpl->observations.end() || !it->second.detached || !it->second.restoring || it->second.session!=session) return false;
  auto* owner=serverState.ActorByUser(userId);
  if(!owner || owner->GetFormId()!=it->second.owner || owner->GetRuntimeIdentity()!=it->second.ownerRuntime) return false;
  pImpl->observations.erase(it);
  SendObservationPacket(userId,{{"customPacketType","thornswoodObservationRestored"},{"session",session}},true);
  return true;
}

void PartOne::TickObservations()
{
  const auto now = std::chrono::steady_clock::now();
  std::vector<Networking::UserId> ended, timedOut;
  for (auto& [userId,row] : pImpl->observations) {
    try {
    if (row.closing) {if(now>=row.expires)timedOut.push_back(userId);continue;}
    if (!serverState.IsConnected(userId) || now>=row.expires) {ended.push_back(userId);continue;}
    auto* owner=serverState.ActorByUser(userId);
    auto targetRef=worldState.LookupFormById(row.target);
    auto* target=targetRef?targetRef->AsActor():nullptr;
    if (!CanObserve(owner,target,row.detached) || owner->GetFormId()!=row.owner || owner->GetRuntimeIdentity()!=row.ownerRuntime ||
        target->GetRuntimeIdentity()!=row.targetRuntime || !serverState.IsConnected(serverState.UserByActor(target)) ||
        owner->GetCellOrWorld()!=row.ownerWorld || owner->GetPos()!=row.ownerPos) {
      ended.push_back(userId);continue;
    }
    if(now<row.nextFrame)continue;
    row.nextFrame=now+kObservationFrame;
    const auto& pos=target->GetPos();
    auto cell=target->GetCellOrWorld().ToFormId(worldState.espmFiles);
    if(!std::isfinite(pos.x)||!std::isfinite(pos.y)||!std::isfinite(pos.z)||std::abs(pos.x)>1e7||std::abs(pos.y)>1e7){ended.push_back(userId);continue;}
    const auto grid = worldState.GetGrids().find(cell);
    if(grid==worldState.GetGrids().end()){ended.push_back(userId);continue;}
    const auto& nearby=grid->second.grid->GetNeighboursByPosition(static_cast<int16_t>(pos.x/4096),static_cast<int16_t>(pos.y/4096));
    const auto makeActor=[&](MpActor& actor){
      const auto& p=actor.GetPos();const auto& r=actor.GetAngle();
      nlohmann::json result={{"id",actor.GetFormId()},{"baseId",actor.GetBaseId()},{"pos",{p.x,p.y,p.z}},{"rot",{r.x,r.y,r.z}},{"dead",actor.IsDead()}};
      if (row.detached) {
        if (auto face=actor.GetAppearance()) {
          auto appearance=nlohmann::json::parse(face->ToJson());
          // Appearance is visual, but use a neutral anonymous name.
          appearance["name"]="Stranger";
          result["appearance"]=std::move(appearance);
        }
        auto outfit=nlohmann::json::array();
        for (const auto& worn:actor.GetEquipment().inv.entries) {
          if(worn.GetWorn()!=Inventory::Worn::None && worn.baseId>0 && worn.baseId<0xff000000u && outfit.size()<32)
            outfit.push_back({{"baseId",worn.baseId},{"count",1},{"worn",worn.GetWorn()==Inventory::Worn::Right},{"wornLeft",worn.GetWorn()==Inventory::Worn::Left}});
        }
        result["outfit"]=std::move(outfit);
        if(const auto animation=actor.GetLastAnimEvent();animation&&animation->animEventName.size()<=100)
          result["animation"]={{"animEventName",animation->animEventName},{"numChanges",animation->numChanges}};
      }
      return result;
    };
    nlohmann::json actors=nlohmann::json::array();actors.push_back(makeActor(*target));
    std::vector<MpActor*> candidates;
    for(auto* ref:nearby){
      auto* actor=ref->AsActor();
      if(actor&&actor!=owner&&actor!=target&&PublicForObservation(*actor)&&
         (row.detached || std::find(actor->GetActorListeners().begin(),actor->GetActorListeners().end(),owner)!=actor->GetActorListeners().end())){
        const auto& at=actor->GetPos();
        if(std::isfinite(at.x)&&std::isfinite(at.y)&&std::isfinite(at.z))candidates.push_back(actor);
      }
    }
    const auto dist=[&](MpActor* a){const auto& p=a->GetPos();return std::hypot(p.x-pos.x,p.y-pos.y);};
    std::sort(candidates.begin(),candidates.end(),[&](MpActor* a,MpActor* b){const auto x=dist(a),y=dist(b);return x==y?a->GetFormId()<b->GetFormId():x<y;});
    for(auto* actor:candidates){if(actors.size()>=kObservationActors)break;actors.push_back(makeActor(*actor));}
    // Only public poses, no private properties, inventories, equipment names,
    // host assignments or Papyrus callbacks; the receiver doesn't join a grid.
    nlohmann::json content={{"customPacketType","thornswoodObservationFrame"},{"session",row.session},{"sequence",++row.frame},{"target",row.target},{"world",cell},{"actors",actors}};
    // Reliable delivery is reserved for start/end. These are independent
    // frames; dropping one avoids accumulating a remote feed for a slow link.
    if (content.dump().size()>32768) {
      // Keep the target and as many of the nearest public actors as fit.
      while(actors.size()>1 && content.dump().size()>32768){actors.erase(actors.end()-1);content["actors"]=actors;}
      if(content.dump().size()>32768){ended.push_back(userId);continue;}
    }
    SendObservationPacket(userId,content,false);
    } catch (const std::exception& error) {
      spdlog::warn("Observation feed ended for session {}: {}",userId,error.what());
      ended.push_back(userId);
    }
  }
  for(auto id:ended)EndObservation(id);
  for(auto id:timedOut) {
    try {if(serverState.IsConnected(id))pImpl->sendTarget->CloseObservationConnection(id);}
    catch(const std::exception& error){spdlog::warn("Observation timeout close failed for {}: {}",id,error.what());}
  }
}

std::string PartOne::GetActorName(uint32_t actorFormId)
{
  auto& ac = worldState.GetFormAt<MpActor>(actorFormId);
  return ac.GetAppearance() ? ac.GetAppearance()->name : "Prisoner";
}

NiPoint3 PartOne::GetActorPos(uint32_t actorFormId)
{
  auto& ac = worldState.GetFormAt<MpActor>(actorFormId);
  return ac.GetPos();
}

uint32_t PartOne::GetActorCellOrWorld(uint32_t actorFormId)
{
  auto& ac = worldState.GetFormAt<MpActor>(actorFormId);
  return ac.GetCellOrWorld().ToFormId(worldState.espmFiles);
}

const std::set<uint32_t>& PartOne::GetActorsByProfileId(ProfileId profileId)
{
  return worldState.GetActorsByProfileId(profileId);
}

void PartOne::SetEnabled(uint32_t actorFormId, bool enabled)
{
  auto& ac = worldState.GetFormAt<MpActor>(actorFormId);
  enabled ? ac.Enable() : ac.Disable();
}

void PartOne::SetMemberRobes(const std::vector<uint32_t>& formIds)
{
  if (!worldState.SetMemberRobes(formIds)) {
    return;
  }
  for (Networking::UserId id = 0; id <= serverState.maxConnectedId; ++id) {
    if (auto* actor = serverState.ActorByUser(id)) {
      actor->SendSpellcastingRobes();
    }
  }
}

void PartOne::SetOwnRobes(uint32_t actorFormId,
                          const std::vector<uint32_t>& formIds)
{
  if (!worldState.SetOwnRobes(actorFormId, formIds)) {
    return;
  }
  // Somebody not here is told as they come in, with their character.
  const auto form = worldState.LookupFormByIdNoLoad(actorFormId);
  if (auto* actor = form ? form->AsActor() : nullptr) {
    actor->SendSpellcastingRobes();
  }
}

void PartOne::SetOnActorStreamIn(OnActorStreamIn callback)
{
  pImpl->onActorStreamIn = callback;
}

void PartOne::AttachEspm(espm::Loader* espm)
{
  pImpl->espm = espm;
  worldState.AttachEspm(espm, [this] { return CreateFormCallbacks(); });
}

void PartOne::AttachSaveStorage(
  std::shared_ptr<
    Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
    saveStorage)
{
  worldState.AttachSaveStorage(saveStorage);

  auto start = std::chrono::steady_clock::now();

  int n = 0;
  int numPlayerCharacters = 0;
  std::vector<MpChangeForm> items;
  const auto load = [&](const MpChangeForm& changeForm) {
    n++;
    worldState.LoadChangeForm(changeForm, CreateFormCallbacks());
  };
  saveStorage->IterateSync([&](MpChangeForm changeForm) {
    // Do not let players become NPCs
    if (changeForm.profileId != -1 && !changeForm.isDisabled) {
      changeForm.isDisabled = true;
    }

    if (changeForm.isDeleted) {
      pImpl->logger->info(
        "Skipping deleted form {}, will likely overwrite at some point",
        changeForm.formDesc.ToString());
      return;
    }

    bool isFF = changeForm.formDesc.file.empty();

    if (isFF) {
      auto baseId = changeForm.baseDesc.ToFormId(worldState.espmFiles);
      auto lookupRes = GetEspm().GetBrowser().LookupById(baseId);

      if (lookupRes.rec && espm::utils::IsItem(lookupRes.rec->GetType())) {
        items.push_back(std::move(changeForm));
        return;
      }
    }

    load(changeForm);
    if (changeForm.profileId >= 0) {
      ++numPlayerCharacters;
    }
  });
  pImpl->logger->info("Loaded {} ChangeForms", n);

  // THORNSWOOD (Thornswood #10116). A thing somebody dropped is gone after a
  // restart, and its id is free. One that is its own reference (Thornswood
  // #8404) is not: a quest made it, and an inventory or the world holds it by
  // that id. Left out, its id went to the next form the server made, so the
  // key in somebody's pack was that form, and using the key up deleted it.
  // Who holds what is known once every other form is read.
  for (const auto& item : items) {
    const auto formId = item.formDesc.ToFormId(worldState.espmFiles);
    if (worldState.GetItemHolder(formId) ||
        (!item.isDisabled && item.pickupExtra &&
         item.pickupExtra->reference == formId)) {
      load(item);
    } else {
      pImpl->logger->info("Skipping FF item {}, will likely overwrite at some "
                          "point",
                          item.formDesc.ToString());
    }
  }
  // ONCE, the first start with the lines above: what the starts before them
  // let go. Out in the next release.
  worldState.LetGoOfReusedItemIds();

  // Every active sailing has a durable ticket. The simulation recreates
  // its vessel when passengers return after a restart. Retire the saved
  // transient decks before accepting connections, including empty voyages.
  worldState.CleanupFerryDecks("");

  auto end = std::chrono::steady_clock::now();
  auto duration =
    std::chrono::duration_cast<std::chrono::milliseconds>(end - start);

  pImpl->logger->info("AttachSaveStorage took {} seconds and {} milliseconds, "
                      "loaded {} ChangeForms (Including {} player characters)",
                      duration.count() / 1000, duration.count() % 1000, n,
                      numPlayerCharacters);
}

espm::Loader& PartOne::GetEspm() const
{
  return worldState.GetEspm();
}

bool PartOne::HasEspm() const
{
  return !worldState.espmFiles.empty();
}

void PartOne::AttachLogger(std::shared_ptr<spdlog::logger> logger)
{
  pImpl->logger = logger;
  worldState.logger = logger;
}

spdlog::logger& PartOne::GetLogger()
{
  if (!pImpl->logger) {
    throw std::runtime_error("no logger attached");
  }
  return *pImpl->logger;
}

namespace {
class ScopedTask
{
public:
  ScopedTask(std::function<void()> f_)
    : f(f_)
  {
  }
  ~ScopedTask() { f(); }

private:
  const std::function<void()> f;
};
}

void PartOne::HandlePacket(void* partOneInstance, Networking::UserId userId,
                           Networking::PacketType packetType,
                           Networking::PacketData data, size_t length)
{
  auto this_ = reinterpret_cast<PartOne*>(partOneInstance);

  // Moves queued in this pump go out before somebody joins or leaves
  // (Thornswood #9058). A message is sorted by its type in PacketParser.
  if (packetType != Networking::PacketType::Message) {
    this_->GetMoveRelays().Flush();
  }

  constexpr size_t kMaxSafeGuid = 1024;

  switch (packetType) {
    case Networking::PacketType::ServerSideUserConnect: {
      // Length is trustworthy here because ServerSideUserConnect contents is
      // generated by us at the server side. However, we double-check it to
      // stay protected if the mechanism changes in the future.
      if (length > kMaxSafeGuid) {
        spdlog::error(
          "PartOne::HandlePacket - ServerSideUserConnect packet with "
          "excessive length: {}, truncating",
          length);
        length = kMaxSafeGuid;
      }
      std::string guid(reinterpret_cast<const char*>(data), length);
      return this_->AddUser(userId, UserType::User, guid);
    }
    case Networking::PacketType::ServerSideUserDisconnect: {
      ScopedTask t([userId, this_] {
        if (auto actor = this_->serverState.ActorByUser(userId)) {
          // TODO: apply dependency inversion here: connection handling code
          // should not depend on animation system
          this_->animationSystem.ClearInfo(actor);
          // THORNSWOOD PATCH (Thornswood #8157). After every OnDisconnect
          // listener, so the gamemode's disconnect event still reads them.
          actor->ForgetSessionProperties();
        }
        this_->serverState.Disconnect(userId);
        this_->serverState.disconnectingUserId = Networking::InvalidUserId;
      });

      this_->serverState.disconnectingUserId = userId;
      this_->EndObservation(userId);
      this_->pImpl->observations.erase(userId);
      if (auto actor = this_->serverState.ActorByUser(userId)) {
        this_->mounts.Release(*this_, actor->GetFormId());
        actor->HandOffHostedActors();
        actor->InvalidateRuntimeIdentity();
      }
      for (auto& listener : this_->worldState.listeners)
        listener->OnDisconnect(userId);
      return;
    }
    case Networking::PacketType::Message:
      return this_->HandleMessagePacket(userId, data, length);
    default:
      spdlog::error("PartOne::HandlePacket - unexpected PacketType: {}",
                    static_cast<int>(packetType));
  }
}

PartOneSendTargetWrapper& PartOne::GetSendTarget() const
{
  if (!pImpl->sendTarget) {
    throw std::runtime_error("No send target found");
  }
  return *pImpl->sendTarget;
}

float PartOne::CalculateDamage(const MpActor& aggressor, const MpActor& target,
                               const HitData& hitData) const
{
  return CalculateBlow(aggressor, target, hitData).landed;
}

BlowDamage PartOne::CalculateBlow(const MpActor& aggressor,
                                  const MpActor& target,
                                  const HitData& hitData) const
{
  if (!pImpl->damageFormula) {
    throw std::runtime_error("no damage formula");
  }
  if (!aggressor.CanHarm(target)) {
    return {}; // Thornswood #10494
  }
  BlowDamage blow =
    pImpl->damageFormula->CalculateBlow(aggressor, target, hitData);
  blow.Scale(aggressor.GetNpcDamageMultiplier());
  // THORNSWOOD PATCH (Thornswood #9823): Mounted, a blow from the saddle.
  // See HitMods.h.
  if (mounts.IsMounted(aggressor.GetFormId())) {
    blow.Scale(HitMods::Of(aggressor, HitMods::kMountedMult, 1.f));
  }
  if (blow.landed > 0.f || blow.stopped > 0.f) {
    blow.Scale(worldState.CombatDirectionMultiplier(aggressor, target));
  }
  return blow;
}

float PartOne::CalculateDamage(const MpActor& aggressor, const MpActor& target,
                               const SpellCastData& spellCastData) const
{
  if (!pImpl->damageFormula) {
    throw std::runtime_error("no damage formula");
  }
  if (!aggressor.CanHarm(target)) {
    return 0.f; // Thornswood #10494
  }
  const float damage = pImpl->damageFormula->CalculateDamage(aggressor, target,
                                               spellCastData) * aggressor.GetNpcDamageMultiplier();
  return damage > 0.f ? damage * worldState.CombatDirectionMultiplier(aggressor, target) : damage;
}

void PartOne::NotifyGamemodeApiStateChanged(
  const GamemodeApi::State& newState) noexcept
{
  UpdateGameModeDataMessage msg;

  msg.eventSources.reserve(newState.createdEventSources.size());
  msg.updateOwnerFunctions.reserve(newState.createdProperties.size());
  msg.updateNeighborFunctions.reserve(newState.createdProperties.size());

  for (auto [eventName, eventSourceInfo] : newState.createdEventSources) {
    msg.eventSources.push_back(
      { eventName, SignJavaScriptSources(eventSourceInfo.functionBody) });
  }

  for (auto [propertyName, propertyInfo] : newState.createdProperties) {
    GamemodeValuePair updateOwnerFunctionsEntry;
    updateOwnerFunctionsEntry.name = propertyName;
    updateOwnerFunctionsEntry.content = SignJavaScriptSources(
      propertyInfo.isVisibleByOwner ? propertyInfo.updateOwner : "");
    msg.updateOwnerFunctions.push_back(updateOwnerFunctionsEntry);

    //  From docs: isVisibleByNeighbors considered to be always false for
    //  properties with `isVisibleByOwner == false`, in that case, actual
    //  flag value is ignored.

    const bool actuallyVisibleByNeighbor =
      propertyInfo.isVisibleByNeighbors && propertyInfo.isVisibleByOwner;

    GamemodeValuePair updateNeighborFunctionsEntry;
    updateNeighborFunctionsEntry.name = propertyName;
    updateNeighborFunctionsEntry.content = SignJavaScriptSources(
      actuallyVisibleByNeighbor ? propertyInfo.updateNeighbor : "");
    msg.updateNeighborFunctions.push_back(updateNeighborFunctionsEntry);
  }

  SLNet::BitStream stream;
  GetMessageSerializerInstance().Serialize(msg, stream);

  if (pImpl->enableGamemodeDataUpdatesBroadcast) {
    spdlog::info("PartOne::NotifyGamemodeApiStateChanged - sending gamemode "
                 "data update to all connected users");
    auto& currentSendTarget = GetSendTarget();
    for (size_t i = 0, n = serverState.maxConnectedId; i <= n; ++i) {
      Networking::UserId userId = static_cast<Networking::UserId>(i);
      if (serverState.IsConnected(userId)) {
        currentSendTarget.Send(
          userId, reinterpret_cast<Networking::PacketData>(stream.GetData()),
          stream.GetNumberOfBytesUsed(), true);
      }
    }
  } else {
    // Intentionally skipped to avoid client instability. See
    // 'enableGamemodeDataUpdatesBroadcast' in server docs. Not worth a line:
    // it is the setting, and this runs for every property the gamemode makes.
    spdlog::trace("PartOne::NotifyGamemodeApiStateChanged - skipping gamemode "
                  "data update send, clientside hot-reload is disabled");
  }

  pImpl->gamemodeApiState = newState;
  pImpl->updateGamemodeDataMsg.resize(stream.GetNumberOfBytesUsed());
  std::copy(stream.GetData(), stream.GetData() + stream.GetNumberOfBytesUsed(),
            pImpl->updateGamemodeDataMsg.begin());
}

void PartOne::SetPrivateKey(const std::string& keyAlias,
                            const std::string& pkeyPem)
{
  auto pkey = std::make_shared<OpenSSLPrivateKey>(pkeyPem);
  pImpl->sslSigner = std::make_shared<OpenSSLSigner>(pkey);
  pImpl->sslSignerKeyAlias = keyAlias;
}

void PartOne::EnableGamemodeDataUpdatesBroadcast(bool enable)
{
  pImpl->enableGamemodeDataUpdatesBroadcast = enable;
}

std::string PartOne::SignJavaScriptSources(const std::string& src) const
{
  if (src.empty()) {
    return src;
  }

  if (!pImpl->sslSigner) {
    return src + "\n// skymp:sig:n/a";
  }

  std::string signature = pImpl->sslSigner->SignB64(
    reinterpret_cast<const unsigned char*>(src.c_str()), src.length());
  return src +
    fmt::format("\n// skymp:sig:y:CPP{}:{}", pImpl->sslSignerKeyAlias,
                signature);
}

void PartOne::SetPacketHistoryRecording(Networking::UserId userId, bool enable)
{
  if (userId < serverState.userInfo.size() && serverState.userInfo[userId]) {
    if (!serverState.userInfo[userId]->packetHistoryStartTime) {
      serverState.userInfo[userId]->packetHistoryStartTime =
        std::chrono::steady_clock::now();
    }
    serverState.userInfo[userId]->isPacketHistoryRecording = enable;
  } else {
    throw std::runtime_error("Invalid user id " + std::to_string(userId));
  }
}

PacketHistory PartOne::GetPacketHistory(Networking::UserId userId)
{
  if (userId < serverState.userInfo.size() && serverState.userInfo[userId]) {
    return serverState.userInfo[userId]->packetHistory;
  } else {
    throw std::runtime_error("Invalid user id " + std::to_string(userId));
  }
}

void PartOne::ClearPacketHistory(Networking::UserId userId)
{
  if (userId < serverState.userInfo.size() && serverState.userInfo[userId]) {
    serverState.userInfo[userId]->packetHistory = std::move(PacketHistory{});
    serverState.userInfo[userId]->packetHistoryStartTime = std::nullopt;
  } else {
    throw std::runtime_error("Invalid user id " + std::to_string(userId));
  }
}

void PartOne::RequestPacketHistoryPlayback(Networking::UserId userId,
                                           const PacketHistory& history)
{
  if (userId < serverState.userInfo.size() && serverState.userInfo[userId]) {
    serverState.requestedPlaybacks[userId] =
      Playback{ history, std::chrono::steady_clock::now() };
  } else {
    throw std::runtime_error("Invalid user id " + std::to_string(userId));
  }
}

void PartOne::SendHostStop(Networking::UserId badHosterUserId,
                           MpObjectReference& remote)
{
  auto remoteAsActor = remote.AsActor();

  uint64_t longFormId = remote.GetFormId();
  if (remoteAsActor && longFormId < 0xff000000) {
    longFormId += 0x100000000;
  }

  HostStopMessage message;
  message.target = longFormId;
  GetSendTarget().Send(badHosterUserId, message, true);
}

FormCallbacks PartOne::CreateFormCallbacks()
{
  auto st = &serverState;

  FormCallbacks::SubscribeCallback
    subscribe =
      [this](MpObjectReference* emitter, MpObjectReference* listener) {
        return pImpl->onSubscribe(pImpl->sendTarget.get(), emitter, listener);
      },
    unsubscribe = [this](MpObjectReference* emitter,
                         MpObjectReference* listener) {
      return pImpl->onUnsubscribe(pImpl->sendTarget.get(), emitter, listener);
    };

  FormCallbacks::SendToUserFn sendToUser =
    [this, st](MpActor* actor, const IMessageBase& message, bool reliable) {
      SLNet::BitStream stream;
      GetMessageSerializerInstance().Serialize(message, stream);

      auto targetuserId = st->UserByActor(actor);
      if (targetuserId != Networking::InvalidUserId &&
          st->disconnectingUserId != targetuserId) {
        pImpl->sendTarget->Send(
          targetuserId,
          reinterpret_cast<Networking::PacketData>(stream.GetData()),
          stream.GetNumberOfBytesUsed(), reliable);
      }
    };

  FormCallbacks::SendToUserDeferredFn sendToUserDeferred =
    [this, st](MpActor* actor, const IMessageBase& message, bool reliable,
               int deferredChannelId, bool overwritePreviousChannelMessages) {
      SLNet::BitStream stream;
      GetMessageSerializerInstance().Serialize(message, stream);

      if (deferredChannelId < 0 || deferredChannelId >= 100) {
        return spdlog::error(
          "sendToUserDeferred - invalid deferredChannelId {}",
          deferredChannelId);
      }

      auto targetuserId = st->UserByActor(actor);
      if (targetuserId == Networking::InvalidUserId ||
          st->disconnectingUserId == targetuserId) {
        // It's ok, it happens
        return;
      }

      auto& userInfo = st->userInfo[targetuserId];
      if (!userInfo) {
        return spdlog::error("sendToUserDeferred - null userInfo for user {}",
                             targetuserId);
      }

      DeferredMessage deferredMessage;
      deferredMessage.packetData = {
        reinterpret_cast<const Networking::PacketData>(stream.GetData()),
        reinterpret_cast<const Networking::PacketData>(stream.GetData()) +
          stream.GetNumberOfBytesUsed()
      };
      deferredMessage.packetReliable = reliable;
      deferredMessage.actorIdExpected = actor->GetFormId();

      if (userInfo->deferredChannels.size() <= deferredChannelId) {
        userInfo->deferredChannels.resize(deferredChannelId + 1);
      }

      if (overwritePreviousChannelMessages) {
        userInfo->deferredChannels[deferredChannelId] = { deferredMessage };
      } else {
        userInfo->deferredChannels[deferredChannelId].push_back(
          deferredMessage);
      }
    };

  FormCallbacks::GetUserIdFn getUserId =
    [this, st](MpActor* actor) -> Networking::UserId {
    return st->UserByActor(actor);
  };

  return { subscribe, unsubscribe, sendToUser, sendToUserDeferred, getUserId };
}

MoveRelayBatch& PartOne::GetMoveRelays()
{
  return *pImpl->moveRelays;
}

ActionListener& PartOne::GetActionListener()
{
  InitActionListener();
  return *pImpl->actionListener;
}

const std::vector<std::shared_ptr<PartOne::Listener>>& PartOne::GetListeners()
  const
{
  return worldState.listeners;
}

std::vector<PartOne::Message>& PartOne::Messages()
{
  return pImpl->fakeSendTarget.messages;
}

void PartOne::Init()
{
  pImpl.reset(new Impl);
  pImpl->logger.reset(new spdlog::logger{ "empty logger" });
  pImpl->moveRelays = std::make_unique<MoveRelayBatch>(*this);

  pImpl->onSubscribe = [this](PartOneSendTargetWrapper* sendTarget,
                              MpObjectReference* emitter,
                              MpObjectReference* listener) {
    if (!emitter) {
      throw std::runtime_error("nullptr emitter in onSubscribe");
    }

    MpActor* listenerAsActor = listener->AsActor();
    if (!listenerAsActor) {
      return;
    }

    auto listenerUserId = serverState.UserByActor(listenerAsActor);
    if (listenerUserId == Networking::InvalidUserId) {
      return;
    }

    auto& emitterPos = emitter->GetPos();
    auto& emitterRot = emitter->GetAngle();

    bool isMe = emitter == listener;

    MpActor* emitterAsActor = emitter->AsActor();

    if (!isMe && emitterAsActor &&
        !emitterAsActor->ShouldPublishToOtherClients()) {
      return;
    }

    auto& listenerInfo = serverState.userInfo[listenerUserId];

    // THORNSWOOD PATCH (Thornswood #6253). A plugin reference nothing has
    // changed is not sent.
    //
    // Upstream sent a CreateActor for every reference the server holds in
    // the 3 by 3 cells around a person, whether or not it differed from what
    // the person's own plugins had already put there: 316 at Whiterun's gate
    // and up to 655 in Solitude, read from the five masters (Alduinak RP
    // counted 569 on entering a city on the same code). For a plugin
    // reference that is not an actor or a door the client makes no view
    // (remoteServer.ts, skipFormViewCreation); it applied the message's
    // flags, which for an unchanged reference are the plugin's own, and
    // blocked presses on it (ObjectReferenceEx.dealWithRef). The client now
    // does that blocking itself for every placed reference the server holds
    // as each cell loads (ObjectReferenceEx.dealWithPlacedRefs), so the
    // message carries nothing it lacks.
    //
    // A reference anything has written since it was loaded, or that loaded
    // with a saved change form, is sent as before: its message is how a
    // person arriving learns of the change. One that changes while the person
    // is near reaches them as an UpdateProperty, as it always did, because
    // the subscription itself is kept. A door is sent as before: the client
    // makes a view of every door (formView.ts) and needs the message for it.
    // So is one somebody hosts.
    if (!emitterAsActor && emitter->IsAsThePluginsPlaceIt() &&
        emitter->GetBaseType() != "DOOR") {
      auto hoster = worldState.hosters.find(emitter->GetFormId());
      if (hoster == worldState.hosters.end() || hoster->second == 0) {
        if (listenerInfo) {
          ++listenerInfo->placedAsPluginsNotSent;
        }
        return;
      }
    }

    CreateActorMessage message;

    std::string jAnimation;

    if (emitterAsActor) {
      auto appearance = emitterAsActor->GetAppearance();
      message.appearance = appearance
        ? std::optional<Appearance>(*appearance)
        : std::optional<Appearance>(std::nullopt);
      if (pImpl->onActorStreamIn) {
        pImpl->onActorStreamIn(*emitterAsActor, *listener, message);
      }
    }

    if (emitterAsActor) {
      message.equipment = emitterAsActor->GetEquipment();
    }

    if (emitterAsActor) {
      message.animation = emitterAsActor->GetLastAnimEvent();
    }

    uint64_t longFormId = emitter->GetFormId();
    if (emitterAsActor && longFormId < 0xff000000) {
      longFormId += 0x100000000;
    }
    message.refrId = longFormId;

    // Thornswood #9920: a copy of a person is drawn from the face it was
    // given, as a person is, and a client told a base draws the base's.
    if (emitter->GetBaseId() != 0x00000000 &&
        emitter->GetBaseId() != 0x00000007 &&
        !(emitterAsActor && emitterAsActor->GetCopiedPerson())) {
      message.baseId = emitter->GetBaseId();
    }

    if (emitterAsActor && emitterAsActor->IsDead()) {
      message.isDead = true;
    }

    const bool isOwner = emitter == listener;

    auto mode = VisitPropertiesMode::OnlyPublic;
    if (isOwner) {
      mode = VisitPropertiesMode::All;
    }

    emitter->VisitProperties(message, mode);

    // THORNSWOOD PATCH (Thornswood #6718). Only the dropper hears that a
    // dropped item is theirs: everybody else's game keeps it as the place
    // has it, so somebody else's drop is still not yours to take.
    if (!emitterAsActor && emitter->GetDroppedBy() != 0 &&
        emitter->GetDroppedBy() == listener->GetFormId()) {
      message.props.droppedByMe = true;
    }

    auto isFilteredOut = [&](const CustomPropsEntry& customPropsEntry) {
      if (customPropsEntry.propName == "_skympServerControlled") {
        return true;
      }
      auto it = pImpl->gamemodeApiState.createdProperties.find(
        customPropsEntry.propName);
      if (it != pImpl->gamemodeApiState.createdProperties.end()) {
        if (!it->second.isVisibleByOwner) {
          //  From docs: isVisibleByNeighbors is considered to be always false
          //  for properties with `isVisibleByOwner == false`, in that case,
          //  actual flag value is ignored.
          return true;
        }
        if (!it->second.isVisibleByNeighbors && !isOwner) {
          return true;
        }
      }
      return false;
    };

    message.customPropsJsonDumps.erase(
      std::remove_if(message.customPropsJsonDumps.begin(),
                     message.customPropsJsonDumps.end(), isFilteredOut),
      message.customPropsJsonDumps.end());

    if (emitterAsActor && emitterAsActor->IsServerControlled()) {
      // Use the extensible property list so the binary layout stays compatible.
      message.customPropsJsonDumps.push_back({ "serverNpcHealth", "true" });
    }
    if (isMe) {
      if (auto robes =
            worldState.GetSpellcastingRobesDump(emitter->GetFormId())) {
        message.customPropsJsonDumps.push_back(
          { "spellcastingRobes", std::move(*robes) });
      }
    }

    const bool hasUser = emitterAsActor &&
      serverState.UserByActor(emitterAsActor) != Networking::InvalidUserId;
    auto hosterIterator = worldState.hosters.find(emitter->GetFormId());

    if (hasUser || (emitterAsActor && emitterAsActor->IsServerControlled()) ||
        (hosterIterator != worldState.hosters.end() &&
         hosterIterator->second != 0 &&
         hosterIterator->second != listener->GetFormId())) {
      message.props.isHostedByOther = true;
    }

    uint32_t worldOrCell =
      emitter->GetCellOrWorld().ToFormId(worldState.espmFiles);

    // See 'perf: improve game framerate #1186'
    // Client needs to know if it is DOOR or not
    if (const std::string& baseType = emitter->GetBaseType();
        baseType == "DOOR") {
      message.baseRecordType = "DOOR";
    }

    message.idx = emitter->GetIdx();
    message.isMe = isMe;
    message.transform.pos = { emitterPos.x, emitterPos.y, emitterPos.z };
    message.transform.rot = { emitterRot.x, emitterRot.y, emitterRot.z };
    message.transform.worldOrCell = worldOrCell;

    sendTarget->Send(listenerUserId, message, true);
    if (listenerInfo) {
      ++listenerInfo->createsSent;
    }
    if (emitterAsActor && emitterAsActor->IsServerControlled()) {
      sendTarget->Send(listenerUserId,
                       emitterAsActor->GetServerMovementMessage(), true);
    }
  };

  pImpl->onUnsubscribe = [this](PartOneSendTargetWrapper* sendTarget,
                                MpObjectReference* emitter,
                                MpObjectReference* listener) {
    MpActor* listenerAsActor = listener->AsActor();
    if (!listenerAsActor) {
      return;
    }

    const bool isMe = emitter == listener;
    MpActor* emitterAsActor = emitter->AsActor();
    if (!isMe && emitterAsActor &&
        !emitterAsActor->ShouldPublishToOtherClients()) {
      return;
    }

    // THORNSWOOD PATCH (Thornswood #6253). The client keeps no view of a
    // plugin reference that is not an actor or a door (remoteServer.ts,
    // skipFormViewCreation), so a DestroyActor for one names nothing it
    // holds. Upstream sent one anyway, as many on leaving a city as there
    // were creates on entering it, and each cost the client a pass over its
    // views (onDestroyActorMessage) for an index it never had.
    if (!emitterAsActor && emitter->IsEspmForm() &&
        emitter->GetBaseType() != "DOOR") {
      return;
    }

    auto listenerUserId = serverState.UserByActor(listenerAsActor);
    if (listenerUserId != Networking::InvalidUserId &&
        listenerUserId != serverState.disconnectingUserId) {
      DestroyActorMessage message;
      message.idx = emitter->GetIdx();

      uint64_t longFormId = emitter->GetFormId();
      MpActor* emitterAsActor = emitter->AsActor();
      if (emitterAsActor && longFormId < 0xff000000) {
        longFormId += 0x100000000;
      }
      message.refrId = longFormId;

      sendTarget->Send(listenerUserId, message, true);
    }
  };
}

void PartOne::SetRealmClock(const GameClock::RealmClock::Settings& settings)
{
  worldState.gameClock.Set(settings);
  GameClockMessage message;
  message.unixMs = static_cast<uint64_t>(worldState.gameClock.UnixMsNow());
  message.rate = settings.rate;
  for (size_t i = 0, n = serverState.maxConnectedId; i <= n; ++i) {
    const auto user = static_cast<Networking::UserId>(i);
    if (serverState.IsConnected(user)) {
      GetSendTarget().Send(user, message, true);
    }
  }
}

void PartOne::AddUser(Networking::UserId userId, UserType type,
                      const std::string& guid)
{
  serverState.Connect(userId, guid);

  // THORNSWOOD PATCH (Thornswood #9083). The game's hour comes from the
  // server's clock, not the person's PC clock: it is sent first, before
  // anything that loads the world, and the game counts on from it by
  // elapsed time only (timeService.ts in skymp5-client).
  GameClockMessage clock;
  clock.unixMs = static_cast<uint64_t>(worldState.gameClock.UnixMsNow());
  clock.rate = worldState.gameClock.Get().rate;
  GetSendTarget().Send(userId, clock, true);

  for (auto& listener : worldState.listeners)
    listener->OnConnect(userId);

  // Save CPU time by not serializing UpdateGamemodeDataMessage each time
  if (!pImpl->updateGamemodeDataMsg.empty()) {
    GetSendTarget().Send(userId,
                         reinterpret_cast<Networking::PacketData>(
                           pImpl->updateGamemodeDataMsg.data()),
                         pImpl->updateGamemodeDataMsg.size(), true);
  }
}

void PartOne::HandleMessagePacket(Networking::UserId userId,
                                  Networking::PacketData data, size_t length)
{
  if (!serverState.IsConnected(userId)) {
    spdlog::error("PartOne::HandleMessagePacket - received Message packet "
                  "from non-existing user {}, ignoring",
                  userId);
    return;
  }

  if (!pImpl->packetParser) {
    pImpl->packetParser = std::make_shared<PacketParser>();
  }

  InitActionListener();

  auto& userInfo = serverState.userInfo[userId];
  if (userInfo && userInfo->isPacketHistoryRecording) {
    if (!userInfo->packetHistoryStartTime) {
      spdlog::error(
        "Expected packetHistoryStartTime to present, probably incorrect code");
    } else {
      size_t offset = userInfo->packetHistory.buffer.size();

      userInfo->packetHistory.buffer.resize(offset + length);
      std::copy(data, data + length,
                userInfo->packetHistory.buffer.data() + offset);

      auto duration =
        std::chrono::steady_clock::now() - *userInfo->packetHistoryStartTime;
      auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(duration);
      auto timeMs = milliseconds.count();

      userInfo->packetHistory.packets.push_back(
        { offset, length, static_cast<uint64_t>(timeMs) });
    }
  }

  if (serverState.activePlaybacks.count(userId) > 0) {
    return;
  }

  // The authorized camera does not participate in gameplay. Only its own
  // exact close receipt is processed until the server releases the lease.
  if (IsObserving(userId)) {
    // Malformed or overly large client packets cannot release the observer.
    if (!length || length > 32768) return;
    try {
      auto decoded = GetMessageSerializerInstance().Deserialize(data, length);
      if (decoded && decoded->msgType == MsgType::CustomPacket) {
        auto* custom = static_cast<CustomPacketMessage*>(decoded->message.get());
        auto packet = nlohmann::json::parse(custom->contentJsonDump, nullptr, false);
        if (packet.is_object() && packet.contains("customPacketType") && packet["customPacketType"].is_string() &&
            packet.contains("session") && packet["session"].is_string()) {
          const auto type=packet["customPacketType"].get<std::string>();
          const auto session=packet["session"].get<std::string>();
          if(type=="thornswoodObservationClosed") CloseObservationFromClient(userId,session);
          else if(type=="thornswoodObservationRestoreRequest") RestoreObservationFromClient(userId,session);
          else if(type=="thornswoodObservationRestoreReady") FinishObservationRestore(userId,session);
        }
      }
    } catch (const std::exception&) { /* the lease still owns this connection */ }
    return;
  }
  pImpl->packetParser->TransformPacketIntoAction(userId, data, length,
                                                 *pImpl->actionListener);
}

void PartOne::InitActionListener()
{
  if (!pImpl->actionListener) {
    pImpl->actionListener = std::make_shared<ActionListener>(*this);
  }
}

void PartOne::TickPacketHistoryPlaybacks()
{
  for (auto& [userId, playback] : serverState.requestedPlaybacks) {
    serverState.activePlaybacks[userId] = std::move(playback);
  }
  serverState.requestedPlaybacks.clear();

  for (auto& [userId, playback] : serverState.activePlaybacks) {
    auto& packetHistory = playback.history;

    while (
      !packetHistory.packets.empty() &&
      playback.startTime +
          std::chrono::milliseconds(packetHistory.packets.front().timeMs) <=
        std::chrono::steady_clock::now()) {
      auto& packet = packetHistory.packets.front();

      if (packetHistory.buffer.size() < packet.offset + packet.length) {
        spdlog::error("Packet history buffer is corrupted");
      } else {
        if (!IsObserving(userId)) pImpl->packetParser->TransformPacketIntoAction(
          userId, &packetHistory.buffer[packet.offset], packet.length,
          *pImpl->actionListener);
      }
      packetHistory.packets.pop_front();
    }
  }

  // delete playback if packetHistory.packets is empty
  for (auto it = serverState.activePlaybacks.begin();
       it != serverState.activePlaybacks.end();) {
    if (it->second.history.packets.empty()) {
      it = serverState.activePlaybacks.erase(it);
    } else {
      ++it;
    }
  }
}

void PartOne::TickDeferredMessages()
{
  for (size_t i = 0, n = serverState.maxConnectedId; i <= n; ++i) {
    Networking::UserId userId = static_cast<Networking::UserId>(i);
    auto& userInfo = serverState.userInfo[userId];
    if (!userInfo) {
      continue;
    }
    for (auto& channel : userInfo->deferredChannels) {
      for (auto& message : channel) {
        auto actor = serverState.ActorByUser(userId);
        if (!actor) {
          continue;
        }

        if (message.actorIdExpected != actor->GetFormId()) {
          continue;
        }

        pImpl->sendTarget->Send(
          userId,
          reinterpret_cast<Networking::PacketData>(message.packetData.data()),
          message.packetData.size(), message.packetReliable);
      }
      channel.clear();
    }
  }
}

MessageSerializer& PartOne::GetMessageSerializerInstance()
{
  static auto g_serializer =
    MessageSerializerFactory::CreateMessageSerializer();
  return *g_serializer;
}
