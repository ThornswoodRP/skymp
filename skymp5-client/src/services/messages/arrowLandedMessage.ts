import { MsgType } from "../../messages";

// Thornswood #8993. Where the shooter's own arrow came to rest, and how it is
// turned in degrees. The server puts it there for everybody.
export interface ArrowLandedMessage {
    t: MsgType.ArrowLanded,
    ammoId: number,
    pos: [number, number, number],
    rot: [number, number, number]
};
