import { MsgType } from "../../messages";

export interface OpenContainerMessage {
    t: MsgType.OpenContainer;
    target: number;
    // THORNSWOOD (Thornswood #9546): a downed person's pack, opened plain.
    plainPack?: boolean;
}
