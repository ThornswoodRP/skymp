import type { Transform } from "../../sync/movement";
import { Actor } from "skyrimPlatform";

export interface ApplyDeathStateEvent {
    actor: Actor;
    isDead: boolean;
    deathPlace?: Transform;
}
