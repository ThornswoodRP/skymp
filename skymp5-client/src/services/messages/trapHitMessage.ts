import { MsgType } from "../../messages";

// Thornswood #8991. A trap's moving part touched this game's own person:
// the trap reference, and the game's trap hit flag (2 when the touch starts,
// 0 while it goes on, 1 when it ends). The server sends it to the trap's
// scripts, which hurt the person (TrapHitBase).
export interface TrapHitMessage {
    t: MsgType.TrapHit;
    trapId: number;
    kind: number;
}
