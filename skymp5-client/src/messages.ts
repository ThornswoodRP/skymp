export enum MsgType {
  CustomPacket = 1,
  UpdateMovement = 2,
  UpdateAnimation = 3,
  UpdateAppearance = 4,
  UpdateEquipment = 5,
  Activate = 6,
  UpdateProperty = 7,
  PutItem = 8,
  TakeItem = 9,
  FinishSpSnippet = 10,
  OnEquip = 11,
  ConsoleCommand = 12,
  CraftItem = 13,
  Host = 14,
  CustomEvent = 15,
  ChangeValues = 16,
  OnHit = 17,
  DeathStateContainer = 18,
  DropItem = 19,
  Teleport = 20,
  OpenContainer = 21,
  PlayerBowShot = 22,
  SpellCast = 23,
  UpdateAnimVariables = 24,

  // ex-strings
  DestroyActor = 25,
  HostStart = 26,
  HostStop = 27,
  SetInventory = 28,
  SetRaceMenuOpen = 29,
  SpSnippet = 30,
  Teleport2 = 31,
  UpdateGamemodeData = 32,
  CreateActor = 33,

  // Thornswood #4507
  KillMove = 34,

  // Thornswood #8993
  ArrowLanded = 35,

  // Thornswood #9083
  GameClock = 36,

  // Thornswood #9062
  OpenLock = 37,

  // Thornswood #9463
  BreakLockpick = 38,

  // Thornswood #8991
  TrapHit = 39,

  // Thornswood #9117: several messages in one send. The client plugin
  // (MpClientPlugin::Tick) hands each one over on its own, so none arrives
  // here with this type.
  PacketBatch = 40,

  // Thornswood #10529
  PoisonWeapon = 41,

  // Thornswood #10528
  WeaponCharge = 42,
  RefillWeapon = 43,

  // Thornswood #4566. The name distinguishes copies of the same base.
  DropNamedItem = 44,

  // Thornswood #8899. The two measurements of one native fall.
  FallLanding = 45,
  FallHealth = 46,
  AfterFallValues = 47,
  FallResync = 48
}
