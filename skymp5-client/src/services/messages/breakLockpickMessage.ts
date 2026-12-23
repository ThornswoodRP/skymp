import { MsgType } from "../../messages";

// Thornswood #9463. Lockpicks broke in this game's lockpicking game on the
// lock of this reference. The server takes them from its copy of the pack.
export interface BreakLockpickMessage {
    t: MsgType.BreakLockpick,
    refrId: number,
    count: number
};
