import { MsgType } from "../../messages";

export interface ActivateMessage {
    t: MsgType.Activate,
    data: ActivateMessageData
}

interface ActivateMessageData {
    caster: number;
    target: number;
    isSecondActivation: boolean;
    // Thornswood #9062. The server holds this reference locked and this
    // game opened the lock: the press carries the opening with it, since
    // the OpenLock message sent for it may arrive after the press.
    openedLock?: boolean;
    robbery?: boolean;
}
