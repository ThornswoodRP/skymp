const scampNativeNode = require(process.cwd() + "/scam_native.node");

export declare interface Bot {
  destroy(): void;
  send(msg: Record<string, unknown>): void;
}

export type SendChatMessageFn = (
  formId: number,
  message: Record<string, unknown>
) => void;

export interface InventorySnapshot {
  entries: {
    baseId: number; count: number;
    health?: number; enchantmentId?: number; maxCharge?: number;
    removeEnchantmentOnUnequip?: boolean; chargePercent?: number;
    name?: string; soul?: number; poisonId?: number; poisonCount?: number;
    worn?: boolean; wornLeft?: boolean;
    made?: {name: string; poison: boolean; effects: {
      effectId: number; magnitude: number; area: number; duration: number}[]};
    madeEnchantment?: {weapon: boolean; effects: {
      effectId: number; magnitude: number; area: number; duration: number}[]};
    madePoison?: {name: string; poison: boolean; effects: {
      effectId: number; magnitude: number; area: number; duration: number}[]};
    npcEquipment?: boolean;
  }[];
}

export interface EquipmentSnapshot {
  inv: InventorySnapshot;
  leftSpell?: number; rightSpell?: number; voiceSpell?: number;
  instantSpell?: number; numChanges: number;
}

export interface SaveCompletionResult {
  readonly phase: "writes-completed";
  readonly supportsDurableUpsert: boolean;
}

// Thornswood #5053: one connection, as the transport sees it. Byte counts run
// from when it opened; a ping of -1 is one not measured yet.
export interface ConnectionStats {
  lastPingMs: number;
  averagePingMs: number;
  lowestPingMs: number;
  bytesSent: number;
  bytesResent: number;
  bytesReceived: number;
  messagesWaiting: number;
  messagesToResend: number;
  packetLoss: number;
  limitedByCongestion: boolean;
  // Thornswood #6253. Since the connection opened: CreateActor messages sent,
  // and plugin references left out because the client's own plugins already
  // place them so.
  createsSent: number;
  placedAsPluginsNotSent: number;
}

export interface ScampServer {
  on(event: "connect", handler: (userId: number) => void): void;
  on(event: "disconnect", handler: (userId: number) => void): void;
  on(
    event: "customPacket",
    handler: (userId: number, content: string) => void
  ): void;
  attachSaveStorage(): void;
  /** Terminal owner-thread drain of already accepted native saves. Before
   * entry, the trusted caller must exclude all mutation producers and finish
   * its JS writes. Never resume gameplay after entry, including on error or an
   * unknown result. Completion alone proves neither durability nor process exit.
   * timeoutMs must be a primitive finite integer from 1 through 30000.
   */
  completeSavesForShutdown(timeoutMs: number): SaveCompletionResult;
  tick(): void;
  validateInventoryAdmission(formId: number, replacement: InventorySnapshot): boolean;
  compareAndSetInventory(formId: number, expected: InventorySnapshot,
    expectedReceipt: string, replacement: InventorySnapshot, sequence: number,
    expectedProfileId: number): boolean;
  /** Commits one hidden custom property, inventory and receipt in one save.
   * Each property value is limited to 16 KiB of serialized JSON. A publication
   * error may occur after commit; inspect the receipt before deciding outcome.
   */
  compareAndSetInventoryAndProperty(formId: number, expected: InventorySnapshot,
    expectedReceipt: string, replacement: InventorySnapshot, sequence: number,
    expectedProfileId: number,
    property: {name: string; expected: unknown; replacement: unknown; expectedLifeGeneration: number;
      expectedRuntimeIdentity?: string}): boolean;
  /** Process-local actor/session revision; never persisted or supplied by clients. */
  getActorRuntimeIdentity(formId: number): string;
  supportsMountAuthority(): boolean;
  supportsHeavyArmourSwimming(): boolean;
  /** Queues one hidden custom property's full character snapshot without
   * editing inventory, equipment or its receipt. Native underscore-prefixed
   * fields are forbidden. Both values are limited to 16 KiB serialized JSON.
   * True means committed live and queued, not acknowledged on disk. An unchanged
   * saved inventory receipt does not acknowledge this metadata write.
   */
  compareAndSetActorProperty(formId: number, expectedProfileId: number,
    property: {name: string; expected: unknown; replacement: unknown;
      expectedLifeGeneration: number; expectedRuntimeIdentity: string}): boolean;
  getInventoryReceipt(formId: number): string;
  /** Complete stored learned-spell set, including explicitly stored inherited
   * abilities/powers. Papyrus GetSpellCount/GetNthSpell omit inherited entries
   * and cannot provide the full-set fence for knowledge CAS.
   */
  getActorLearnedSpells(formId: number): number[];
  /** Atomically queues the complete property and learned-spell set, and opts
   * this character into server enforcement of that active spell list. Both
   * property values are capped at 1 MiB; spell arrays are unique sets of at
   * most 4096 valid base SPEL IDs. The registered property may be owner-visible
   * but not neighbor-visible. True means committed live and queued, not a disk
   * acknowledgement. Publication failure after commit is logged, never refused.
   */
  compareAndSetActorPropertyAndSpells(formId: number, expectedProfileId: number,
    property: {name: string; expected: unknown; replacement: unknown;
      expectedLifeGeneration: number; expectedRuntimeIdentity: string;
      expectedSpells: number[]; replacementSpells: number[]}): boolean;
  /** Queues one NAME-only inventory/equipment snapshot. All counts, extras,
   * equipped spells and the equipment counter must stay equal. Every changed
   * worn name must match exactly one corresponding carried stack. Each input
   * snapshot is capped at 128 KiB; no inventory receipt is edited. True means
   * committed live and queued, not a durable acknowledgement. A publication
   * error after the indivisible commit is logged and still returns true.
   */
  compareAndSetActorInventoryAndEquipment(formId: number, expectedProfileId: number,
    change: {expectedInventory: InventorySnapshot; replacementInventory: InventorySnapshot;
      expectedEquipment: EquipmentSnapshot; replacementEquipment: EquipmentSnapshot;
      expectedLifeGeneration: number; expectedRuntimeIdentity: string}): boolean;
  getSavedInventoryReceipt(formId: number): string;
  /** Thornswood #5814. Two forms' whole inventories set together, as
   * set(id, 'inventory', ...) sets one, or neither: a trade's two packs.
   * Every entry needs a base id and a count of at least 1, and no number may
   * be past its native field (a count past 4294967295 throws, not wraps).
   * True when both are set and both saves are queued in one batch. False,
   * with neither set, when either form cannot be saved now or was replaced
   * while the inventories were read. Throws, with neither set, for anything
   * it refuses. A failure to tell an owner afterwards is logged, not thrown.
   */
  setInventoriesTogether(firstFormId: number, firstInventory: InventorySnapshot,
    secondFormId: number, secondInventory: InventorySnapshot,
    saleKind?: 0 | 1 | 2 | 3): boolean;
  /** Finds or queues a disabled furniture reference with its hidden marker
   * set. Bind the returned reference durably before positioning and enabling. */
  placeDisabledFurniture(baseId: number, placementMarker: string): number;
  /** Server-owned exterior ferry transport. */
  placeFerryDeck(baseId: number, marker: string, world: string,
    position: [number, number, number], yaw: number): number;
  canPlaceFerryDeck(baseId: number): boolean;
  moveFerryDeck(deckId: number, marker: string,
    position: [number, number, number], yaw: number): void;
  carryFerryPassengers(deckId: number, marker: string,
    position: [number, number, number], yaw: number,
    minLocal: [number, number, number], maxLocal: [number, number, number],
    passengers: { actorId: number; runtimeIdentity: string }[]): number[];
  retireFerryDeck(deckId: number, marker: string): void;
  cleanupFerryDecks(markerPrefix: string): void;
  projectFerryPassenger(deckId: number, marker: string, actorId: number,
    runtimeIdentity: string, position: [number, number, number], yaw: number,
    minLocal: [number, number, number], maxLocal: [number, number, number]): [number, number, number] | null;
  prepareNpcLoad(): number;
  loadNpcBatch(cursor: number, limit: number): {
    nextCursor: number;
    total: number;
    actorIds: number[];
  };
  setNpcServerControlled(formId: number, controlled: boolean): void;
  setNpcDifficultyTier(formId: number, tier: number): void;
  getRealmClock(): { realMs: number; gameMs: number; rate: number };
  setRealmClock(realMs: number, gameMs: number, rate: number): void;
  // Thornswood: the Server Mechanics package's natives (cpp/addon/MechanicsApi.cpp,
  // cpp/addon/CraftingEditorApi.cpp).
  getCombatRuleOverrides(): { playerToPlayer: number; playerToNpc: number; npcToPlayer: number; sneakAttack: number };
  setCombatRuleOverrides(rules: { playerToPlayer: number; playerToNpc: number; npcToPlayer: number; sneakAttack: number }): void;
  supportsPlayerBaseMovement(): boolean;
  getPlayerBaseCatalog(): { global: Record<string, number>; races: { id: number; desc: string; editorId?: string; name?: string; original: Record<string, number | null>; value: Record<string, number | null>; overrides: Record<string, number> }[] };
  setPlayerBaseOverrides(overrides: { desc: string; value: Record<string, number> }[]): void;
  getPlayerBaseValues(actorId: number): { original: Record<string, number | null>; value: Record<string, number | null>; overrides: Record<string, number> } | null;
  getSpellDamageCatalog(): { id: number; desc: string; editorId?: string; name?: string; original: number }[];
  setSpellDamageOverrides(overrides: { id: number; value: number }[]): void;
  getEquipmentBaseCatalog(): { id: number; desc: string; kind: "WEAP" | "AMMO"; editorId?: string; name?: string; original: number }[];
  setEquipmentBaseOverrides(overrides: { id: number; kind: "WEAP" | "AMMO"; value: number }[]): void;
  getCraftingEditorCatalog(): string;
  setCraftingEditorOverrides(snapshotJson: string): void;
  configureDungeonReward(refrId: number, commandJson: string): void;
  setNpcCombatStats(actorId: number, statsJson: string | null): void;
  /** Thornswood #10494. A person who rose: undead to the server, and harmless to undead. */
  setRisen(actorId: number, risen: boolean): void;
  getPersistenceCapabilities(): {
    version: number; durableFences: boolean; dungeonRewards: boolean; dungeonRuntimeVersion: number;
    cellDesignOriginalMovementVersion: number; cellDesignObjectIdentityVersion: number; npcCombatStats: boolean;
  };
  beginPersistenceFence(formIds: number[]): number;
  pollPersistenceFence(ticket: number): boolean;
  cancelPersistenceFence(ticket: number): void;
  /** Thornswood #7312. A speed above the NPC's walkSpeed is a run, played as
   * one in every game; none above its runSpeed.
   * Thornswood #10552. direction is the way it moves, in degrees from the way
   * it faces, 0 when left out: 180 steps back from the one it watches. */
  updateNpcMovement(formId: number, pos: number[], angle: number[], speed: number, direction?: number): void;
  stopNpcMovement(formId: number): void;
  getNavmeshRecords(cellOrWorldId: number, pos?: number[]): number[];
  getNpcAIState(formId: number): {
    pos: number[]; rot: number[]; cellOrWorld: number;
    isDead: boolean; isDisabled: boolean; isHuman: boolean; isConnected: boolean;
    profileId: number;
    isServerControlled: boolean; isStaggered: boolean; lifeGeneration: number; difficultyTier: number;
    isEssential: boolean; isProtected: boolean; isUnique: boolean;
    /** Process-local body revision, stable at death; revoked by revival, reload or ownership changes. */
    runtimeLifeIdentity: string;
    meleeReach: number; meleeAllowance: number;
    /** Thornswood #10192. How far off it can shoot the bow or crossbow it
     * holds, 0 when it can't. */
    shotRange: number;
    /** Thornswood #10192. The archer holds its bow and carries a melee weapon;
     * or holds that, and the bow in its pack shoots this far, else 0.
     * serverNpcSwapWeapon takes the other. */
    spareBlade: boolean; spareShotRange: number;
    canSwim: boolean; canFly: boolean; immobile: boolean;
    /** Thornswood #7312. The forward walk and run of the race's movement
     * types, or the defaults'; absent for people. */
    walkSpeed?: number; runSpeed?: number;
    aggression: number; confidence: number; combatTarget: number;
    /** Thornswood #10552. Milliseconds since the blow that made combatTarget
     * its target, 0 with none. */
    combatTargetAge: number;
    /** Whether a shield or weapon is raised to block. */
    isBlocking: boolean;
    /** Milliseconds the swing or shot a server NPC is in still runs, and
     * until its first blow lands or its arrow flies; 0 once it has. */
    swingEndsIn: number; swingHitsIn: number;
    /** Authored aggro radius: warn, warn or attack, attack; all 0 when off (#6493). */
    aggroRadius: [number, number, number];
    factions: { id: number; rank: number }[];
  };
  getFactionReactions(factionIds: number[]): {
    source: number; target: number; reaction: number;
  }[];
  /** Thornswood #10552. blow is "swing" when left out, "power" for one of
   * the race's power attacks or "bash". False when it can't strike now, or
   * has no such blow (getServerNpcMoves). */
  serverNpcAttack(aggressorId: number, targetId: number, blow?: "swing" | "power" | "bash"): boolean;
  /** Thornswood #10552. Which blows the NPC has besides its swing with what
   * it holds, and whether it wears a shield to raise. */
  getServerNpcMoves(formId: number): { power: boolean; bash: boolean; shield: boolean };
  /** Thornswood #10552. Raises or lowers a living server NPC's shield in
   * every game; while it is up, blows from the front are blocked. Whether it
   * is up now: it needs a shield worn and the weapon drawn. A swing or power
   * attack, a stagger, death and sheathing lower it. */
  setNpcBlocking(formId: number, up: boolean): boolean;
  /** Thornswood #10192. Shoots the NPC's bow or crossbow at the target.
   * Returns for how many milliseconds it stands doing that (getting the bow
   * out, or drawing, holding and letting go), also when it began before; 0
   * when it has no shot to make. */
  serverNpcShoot(aggressorId: number, targetId: number): number;
  /** Thornswood #10192. An archer takes the best melee weapon it carries in
   * place of its bow (getNpcAIState's spareBlade), or its bow again
   * (spareShotRange). False when it has no other weapon, or is in the middle
   * of a swing or a shot. */
  serverNpcSwapWeapon(actorId: number): boolean;
  /** Thornswood #10536. What the NPC can cast as it stands, from its record's
   * spell list and the staff it holds. range is how far off it casts one at
   * somebody, 0 for one it casts on itself; one that isHeld (a stream, a
   * ward, Healing) is cast for a number of seconds. */
  getServerNpcSpells(formId: number): {
    id: number;
    kind: "bolt" | "stream" | "area" | "heal" | "ward" | "armour" | "summon";
    range: number; isHeld: boolean;
  }[];
  /** Thornswood #10536. The NPC casts one of those spells: at the target, or
   * on itself when targetId is its own. seconds is how long one that isHeld
   * is held. Returns for how many milliseconds it stands doing that (getting
   * its hands or the spell ready, or the cast), also when it began before; 0
   * when it has no such cast to make. Ask again once they are over: the cast
   * itself comes after its hands are ready. */
  serverNpcCast(casterId: number, targetId: number, spellId: number, seconds?: number): number;
  /** Thornswood #10536. Holds an actor still for a time as the causer's doing,
   * by the spell sourceId, as Paralyze does. onSpellHold is asked first and
   * may shorten it to nothing. Whether they are held. */
  freezeActor(formId: number, causerId: number, seconds: number, sourceId: number): boolean;
  /** Thornswood #10550. Whether a spell or a potion hides an actor now. A
   * strike, a shot, a cast or touching something ends it by itself. */
  isActorInvisible(formId: number): boolean;
  /** Thornswood #10550. Ends what a spell holds an actor in before its time.
   * Nothing happens when it is in no such hold. */
  endSpellHold(formId: number, kind: "frozen" | "calm" | "fear" | "frenzy" | "rally" | "invisible"): void;
  /** Thornswood #8986. How long each attack runs and when its blows land,
   *  by behaviour project and event, as JSON text: the content build's
   *  table, set whole. A server NPC swings only an attack it names. */
  setAttackTimings(timingsJson: string): void;
  /** Interrupt a living server NPC and replicate the stagger to observers. */
  staggerNpc(formId: number): boolean;
  /** Thornswood #9823. Takes that many points of health off a living actor as
   * the aggressor's doing (a bleed, a poison), so a death by it is theirs and
   * is asked about first like any other. 0 is nobody's doing. Answers false
   * when there is nobody living to hurt. */
  damageActor(formId: number, points: number, aggressorId: number): boolean;
  /** Thornswood #9823. Draws a character standing still, not blocking, in
   * every game near them: for one whose owner left in the middle of a fight. */
  standStill(formId: number): void;
  /** Thornswood #7312. Puts a living server NPC's weapon away in every game. */
  sheatheNpcWeapon(formId: number): void;
  /** Thornswood #9034. Plays an idle or a furniture's enter or exit on a
   * living server NPC, standing still with its weapon away, in every game. */
  playNpcIdle(formId: number, animEventName: string): void;
  getLoadedFormCount(): number;
  setNpcPlacementExclusions(formIds: number[]): void;
  // Thornswood #8886. Kept placed actors the last plugin switches off in each
  // person's game; the server makes them all the same.
  setServerMadeNpcPlacements(formIds: number[]): void;
  /** Thornswood #7476. On: a character's name reaches only the games of
   * people who know them (setKnownNames); every other game is told Stranger.
   * Actors with no profile keep their names. Off is upstream: every name. */
  setNamesKnownOnly(on: boolean): void;
  /**
   * Thornswood #8994. Puts every placed thing a script changed or somebody
   * broke in these cells or worlds ("27d1c:Skyrim.esm") back to how the
   * plugins place it. A broken thing given a "relootTime" waits for that.
   * Answers how many. Throws, with nothing changed, while somebody is near
   * one of them. The quests named go back with them, as if they had never run
   * (Thornswood #10116).
   */
  putRoomsBack(cellOrWorldDescs: string[], questDescs?: string[]): number;
  /** Thornswood #7476. The whole set of actors whose names this listener's
   * game is told, at most 1000. Games already showing one of the people whose
   * name changed are sent it at once. */
  setKnownNames(listenerFormId: number, knownFormIds: number[]): void;
  /** Thornswood #10547. Every garment only a faction's members may cast in.
   * None of them is a robe to anybody else, whatever its record is named. */
  setMemberRobes(formIds: number[]): void;
  /** Thornswood #10547. Which of them are a robe for this character, whole.
   * Not saved. Their own game is told at once. */
  setOwnRobes(actorFormId: number, formIds: number[]): void;
  getLoadedNpcIds(): number[];
  /** Thornswood #10195. Whether the world holds a form at this id, loading it
   * first as get does. False for one the server never makes. */
  hasForm(formId: number): boolean;

  createActor(
    formId: number,
    pos: number[],
    angleZ: number,
    cellOrWorld: number,
    userProfileId?: number
  ): number;

  destroyActor(formId: number): void;
  setUserActor(userId: number, actorFormId: number): void;
  getUserActor(userId: number): number;
  getUserGuid(userId: number): string;
  isConnected(userId: number): boolean;
  getActorName(actorId: number): string;
  getActorPos(actorId: number): number[];
  getActorCellOrWorld(actorId: number): number;
  setRaceMenuOpen(formId: number, open: boolean): void;
  sendCustomPacket(userId: number, jsonContent: string): void;
  setEnabled(actorId: number, enabled: boolean): void;
  getActorsByProfileId(profileId: number): number[];
  // Thornswood #1269: this profile's characters whose saved record could not
  // be read at start. Kept on disk as they were; their ids are never reused.
  getUnreadableChangeForms(profileId: number): number[];
  createBot(): Bot;
  getUserByActor(formId: number): number;
  supportsDetachedObservation?(): boolean;
  isObservationActive?(ownerActor: number): boolean;
  beginObservation(ownerActor: number, targetActor: number, detached?: boolean): boolean;
  renewObservation(ownerActor: number, targetActor: number): boolean;
  endObservation(ownerActor: number): boolean;
  getUserIp(userId: number): string;
  /** Thornswood #5053: what one connection did, as the transport saw it. */
  getConnectionStats(userId: number): ConnectionStats;
  kick(userId: number): void;

  /** Thornswood #2740: replaces the file at path with text (UTF-8), whole.
   * The bytes go to a new file beside it, flushed, then renamed over it with
   * POSIX semantics, so a reader holding the old file keeps the old bytes and
   * every open after it gets the new file whole. Throws, leaving the file as
   * it was, when it cannot (a reader that does not share delete refuses it).
   * No fallback to writing in place. */
  writeFileWhole(path: string, text: string): void;

  executeJavaScriptOnChakra(src: string): void;
  clear(): void;
  writeLogs(logLevel: string, message: string): void;
  getPrometheusMetrics(): string;
}

export const createScampServer = (serverSettings: Record<string, unknown>) => {
  const res = new scampNativeNode.ScampServer(JSON.stringify(serverSettings));
  res._setSelf(res);
  return res;
}

/** Thornswood #4624: the same whole write as ScampServer.writeFileWhole, for
 * a file the server writes before it makes a ScampServer (the manifest). */
export const writeFileWhole = (path: string, text: string): void => {
  scampNativeNode.writeFileWhole(path, text);
};

export const getScampNative = () => {
  return scampNativeNode;
}
