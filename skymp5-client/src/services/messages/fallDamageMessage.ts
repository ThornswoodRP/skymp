import { MsgType } from "../../messages";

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
