import { MsgType } from "../../messages";

// Thornswood #9062. The lock on this reference opened in this game: its
// lockpicking game was won, or a key opened it. The server opens it for
// everybody when this character could have, and otherwise says it is locked.
export interface OpenLockMessage {
    t: MsgType.OpenLock,
    refrId: number
};
