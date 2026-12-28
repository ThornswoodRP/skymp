#include "MountAuthority.h"
#include "MovementValidation.h"
#include "MpActor.h"
#include "PartOne.h"
#include "SpSnippet.h"
#include "UpdateMovementMessage.h"
#include "libespm/RACE.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>

namespace {
MpActor* MountLookup(PartOne& server, uint32_t id)
{
  const auto& form = server.worldState.LookupFormByIdNoLoad(id);
  return form ? form->AsActor() : nullptr;
}

bool ActiveMountActor(const MpActor& actor)
{
  return !actor.IsDead() && !actor.IsDisabled() && !actor.IsDeleted();
}

bool HasMountPolicy(const MpActor& actor)
{
  const auto state = nlohmann::json::parse(
    actor.GetDynamicFields().GetValueDump("thornswoodCharacter"), nullptr, false);
  return actor.IsCreatedAsPlayer() && state.is_object() &&
    state.contains("mountPolicy") && state["mountPolicy"] == 1;
}

bool MountTestSkill(const MpActor& actor, const char* name)
{
  const auto state = nlohmann::json::parse(
    actor.GetDynamicFields().GetValueDump("thornswoodCharacter"), nullptr, false);
  if (!state.is_object() || !state.contains("mountTest") || !state["mountTest"].is_object()) return false;
  const auto it = state["mountTest"].find(name);
  return it != state["mountTest"].end() && it->is_boolean() && it->get<bool>();
}

bool MountSkill(const MpActor& actor, const char* name)
{
  return actor.HasSkillUnlock(name) || MountTestSkill(actor, name);
}

void MountNotify(MpActor& rider, const char* message)
{
  std::vector<std::optional<std::variant<bool, double, std::string, SpSnippetObjectArgument>>> args;
  args.emplace_back(std::string(message));
  SpSnippet("Debug", "Notification", args).Execute(&rider, SpSnippetMode::kNoReturnResult);
}

uint64_t NetworkMountId(uint32_t id)
{
  return id < 0xff000000 ? uint64_t(id) + 0x100000000 : id;
}
}

bool MountAuthority::EnabledHorse(const MpActor& horse) const
{
  if (!horse.GetParent() || !horse.GetParent()->HasEspm() ||
      horse.IsCreatedAsPlayer() || horse.GetProfileId() >= 0) return false;
  const auto lookup = horse.GetParent()->GetEspm().GetBrowser().LookupById(horse.GetRaceId());
  if (!lookup.rec || lookup.rec->GetType() != espm::RACE::kType) return false;
  const char* editorId = lookup.rec->GetEditorId(horse.GetParent()->GetEspmCache());
  // Carriage animals are deliberately excluded from individually ridden horses.
  return editorId && std::strcmp(editorId, "HorseRace") == 0;
}

bool MountAuthority::HoldsHorse(uint32_t horseId) const
{
  return std::any_of(riders.begin(), riders.end(),
    [&](const auto& entry) { return entry.second.horseId == horseId; });
}

bool MountAuthority::IsMounted(uint32_t riderId) const
{
  const auto it = riders.find(riderId);
  return it != riders.end() && it->second.confirmed;
}

uint32_t MountAuthority::HorseFor(uint32_t riderId) const
{
  const auto it = riders.find(riderId);
  return it == riders.end() ? 0 : it->second.horseId;
}

bool MountAuthority::IsGalloping(uint32_t riderId) const
{
  const auto it = riders.find(riderId);
  return it != riders.end() && it->second.confirmed && it->second.galloping;
}

bool MountAuthority::CanAttack(const MpActor& actor) const
{
  // No attacks during the transition itself. The saddle unlock is separate.
  const auto it = riders.find(actor.GetFormId());
  return it == riders.end() || (it->second.confirmed && MountSkill(actor, "saddle"));
}

bool MountAuthority::Begin(PartOne& server, MpActor& rider, MpActor& horse)
{
  Tick(server);
  if (!HasMountPolicy(rider)) return false;
  if (!MountSkill(rider, "ride")) {
    MountNotify(rider, "Learn Ride a horse before mounting.");
    return false;
  }
  const auto world = rider.GetParent();
  if (!world || horse.GetParent() != world || !EnabledHorse(horse) ||
      !ActiveMountActor(rider) || !ActiveMountActor(horse) ||
      rider.GetUserId() == Networking::InvalidUserId || rider.IsRaceMenuOpen() ||
      rider.GetCellOrWorld() != horse.GetCellOrWorld() ||
      (rider.GetPos() - horse.GetPos()).SqrLength() > 256.f * 256.f ||
      HorseFor(rider.GetFormId()) || HoldsHorse(horse.GetFormId())) return false;

  // A mounted horse is server-owned even if it was hosted before. The
  // mounted movement relay below accepts only its reserved rider's motion.
  const bool wasServerControlled = horse.IsServerControlled();
  horse.SetServerControlled(true);
  horse.StopServerMovement();
  // The rider's game may have started again since it last moved this horse.
  horse.ForgetClientMoves();
  riders.emplace(rider.GetFormId(), Reservation{horse.GetFormId(),
    rider.GetRuntimeIdentity(), horse.GetRuntimeIdentity(), false, wasServerControlled,
    std::chrono::steady_clock::now() + std::chrono::seconds(10)});
  const uint64_t horseId = NetworkMountId(horse.GetFormId());
  rider.SetSessionPropertyValueDump("thornswoodMount", std::to_string(horseId), true, true);
  horse.SetSessionPropertyValueDump("thornswoodRider", std::to_string(rider.GetFormId()), true, true);
  return true;
}

bool MountAuthority::Confirm(PartOne& server, MpActor& rider, uint32_t horseId)
{
  Tick(server);
  const auto found = riders.find(rider.GetFormId());
  if (found == riders.end()) return false;
  if (!horseId) {
    if (found->second.confirmed) Release(server, rider.GetFormId());
    return false;
  }
  if (found->second.horseId != horseId) {
    Release(server, rider.GetFormId());
    return false;
  }
  found->second.confirmed = true;
  found->second.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  return true;
}

void MountAuthority::Release(PartOne& server, uint32_t riderId)
{
  const auto it = riders.find(riderId);
  if (it == riders.end()) return;
  const auto reservation = it->second;
  riders.erase(it);
  if (auto* horse = MountLookup(server, reservation.horseId);
      horse && horse->GetSessionPropertyValueDump("thornswoodRider") == std::to_string(riderId)) {
    horse->SetSessionPropertyValueDump("thornswoodRider", "null", true, true);
    if (horse->IsServerControlled() && ActiveMountActor(*horse)) horse->StopServerMovement();
    if (horse->HasRuntimeIdentity(reservation.horseRuntime) && !reservation.wasServerControlled && horse->IsServerControlled() && ActiveMountActor(*horse)) horse->SetServerControlled(false);
  }
  if (auto* rider = MountLookup(server, riderId);
      rider && rider->GetSessionPropertyValueDump("thornswoodMount") == std::to_string(NetworkMountId(reservation.horseId))) {
    rider->SetSessionPropertyValueDump("thornswoodMount", "null", true, true);
  }
}

void MountAuthority::Tick(PartOne& server)
{
  const auto now = std::chrono::steady_clock::now();
  std::vector<uint32_t> expired;
  for (const auto& entry : riders) {
    const auto id = entry.first;
    const auto& lease = entry.second;
    const auto* rider = MountLookup(server, id);
    const auto* horse = MountLookup(server, lease.horseId);
    if (!rider || !horse || !rider->HasRuntimeIdentity(lease.riderRuntime) ||
        !horse->HasRuntimeIdentity(lease.horseRuntime) || !MountSkill(*rider, "ride") ||
        !ActiveMountActor(*rider) || !ActiveMountActor(*horse) ||
        !horse->IsServerControlled() || rider->GetUserId() == Networking::InvalidUserId ||
        rider->IsRaceMenuOpen() || !HasMountPolicy(*rider) ||
        rider->GetCellOrWorld() != horse->GetCellOrWorld() ||
        now >= lease.deadline) expired.push_back(id);
  }
  for (auto id : expired) Release(server, id);
}

// THORNSWOOD (Thornswood #10234). Until 24 Dec 2026 the horse was put at its
// rider's own place, which is the saddle and not the ground under the horse.
// Everybody near saw it float at that height, and the rider's own game, which
// also took it, lifted the horse, the rider with it, and the next place sent
// was higher again. The horse's place now comes from the horse.
bool MountAuthority::UpdateHorse(PartOne& server, MpActor& rider,
                                 Networking::UserId userId,
                                 const UpdateMovementMessage& movement)
{
  const auto found = riders.find(rider.GetFormId());
  if (found == riders.end()) return false;
  auto* horse = MountLookup(server, found->second.horseId);
  if (!horse || !horse->HasRuntimeIdentity(found->second.horseRuntime) ||
      horse->GetIdx() != movement.idx) return false;
  if (!horse->TakeClientMove(userId, movement.data.moveSeq)) return true;

  const NiPoint3 position{movement.data.pos[0], movement.data.pos[1], movement.data.pos[2]};
  const NiPoint3 rotation{movement.data.rot[0], movement.data.rot[1], movement.data.rot[2]};
  // A horse is under its rider. The rider's place is the last one admitted
  // (MovementValidation), at a gallop up to a few lost moves behind.
  constexpr float kUnderRider = 512.f;
  if (!MovementValidation::FinitePose(position, rotation) ||
      !std::isfinite(movement.data.speed) ||
      movement.data.worldOrCell !=
        rider.GetCellOrWorld().ToFormId(server.worldState.espmFiles) ||
      (rider.GetPos() - position).SqrLength() > kUnderRider * kUnderRider) {
    return true;
  }
  try {
    const auto speeds = horse->GetServerMovementSpeeds();
    const float speed = std::clamp(movement.data.speed, 0.f, speeds.run);
    horse->UpdateServerMovement(position, rotation, speed);
    found->second.galloping = movement.data.runMode == "Running" ||
      movement.data.runMode == "Sprinting";
  } catch (const std::exception& error) {
    spdlog::warn("Mounted horse movement refused: {}", error.what());
    Release(server, rider.GetFormId());
  }
  return true;
}
