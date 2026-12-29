import { Movement, Transform } from "../sync/movement";
import { Animation } from "../sync/animation";
import { Appearance } from "../sync/appearance";
import { Equipment } from "../sync/equipment";
import { Inventory } from "../sync/inventory";
import { CreateActorMessageMainProps, CreateActorMessageAdditionalProps } from "src/services/messages/createActorMessage";

// Own properties (not inherited) are being assigned locally
export interface FormModel extends CreateActorMessageAdditionalProps, CreateActorMessageMainProps{
  idx?: number;
  movement?: Movement;
  // Thornswood #9525. The last accepted bed change belongs to this stream
  // of this actor. Only the pending event needs a loaded view.
  lastBedChange?: number;
  pendingBed?: Animation;
  // Set by the server for NPCs whose health arrives on the reliable channel.
  serverNpcHealth?: boolean;
  thornswoodMount?: number | null;
  thornswoodRider?: number | null;
  // Only the owner receives needs. Server weather determines the riding penalty.
  thornswoodNeeds?: { mountStorm?: number } | null;
  placedTransform?: Transform;
  numMovementChanges?: number;
  // THORNSWOOD (Thornswood #6247). The highest moveSeq the server numbered a
  // move of this form with that was taken; an older one is dropped.
  lastMoveSeq?: number;
  // THORNSWOOD (Thornswood #6247). One more each time the server says who
  // hosts this form (isHostedByOther), so FormView asks to host it once each
  // time it is freed, however quickly the news came.
  numHostedByOtherChanges?: number;
  numAppearanceChanges?: number;
  // THORNSWOOD (Thornswood #9062). One more each time the server says this
  // reference's lock or its latch, so FormView sets it again even when the server says
  // the same as before (a lock this game opened that the server keeps shut).
  numLockChanges?: number;
  isMyClone?: boolean;
  // THORNSWOOD (Thornswood #9919). What scripts on the server hold on this
  // person's own values, [name, sum] each (ValueModsService). Only on one's
  // own form.
  valueMods?: Array<[string, number]> | null;
  // THORNSWOOD (Thornswood #10534). A spell keeps them from moving: on one's
  // own form FrozenService, on an NPC's FormView.
  isFrozen?: boolean;
  // Thornswood #10588: can't take a step, and may strike and cast.
  isRooted?: boolean;
  // THORNSWOOD (Thornswood #10550). A spell or a potion hides them: on one's
  // own form InvisibleService, on anybody else's FormView.
  isInvisible?: boolean;
  // THORNSWOOD (Thornswood #9823). Their spells make no sound (Quiet Casting):
  // on one's own form QuietCastingService, on anybody else's FormView.
  castsQuietly?: boolean;
  // THORNSWOOD (Thornswood #9919). How far a body has come apart, as
  // Actor.SetCriticalStage numbers it: 1 and 2 to goo, 3 and 4 to ash.
  criticalStage?: number | null;
  // THORNSWOOD (Thornswood #6254). One more each time the server says
  // anything about this form (RemoteServer.changed). FormView looks at a
  // form again when this moves, rather than every frame.
  numChanges?: number;
}

export interface WorldModel {
  forms: Array<FormModel | undefined>;
  playerCharacterFormIdx: number;
  playerCharacterRefrId: number;
}
