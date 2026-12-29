import { MsgType } from "../../messages";
import { ChangeValuesMessage } from "./changeValuesMessage";

interface FallSample {
    idx: number;
    seq: number;
    teleportSeq: number;
}

export interface FallLandingMessage extends FallSample {
    t: MsgType.FallLanding;
    before: number;
    maximum: number;
}

export interface FallHealthMessage extends FallSample {
    t: MsgType.FallHealth;
    after: number;
}

// Ask for the health the server kept after an old-cell landing.
// No player-supplied health or fall measurement travels with this request.
export interface FallResyncMessage {
    t: MsgType.FallResync;
    idx: number;
    teleportSeq: number;
}

export interface AfterFallValuesMessage {
    t: MsgType.AfterFallValues;
    idx: number;
    seq: number;
    data: ChangeValuesMessage["data"];
}
