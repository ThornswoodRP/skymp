import { MsgType } from "../../messages";

// Thornswood #9083. The server's clock, sent as the game connects and before
// anything that loads the world. See GameClockMessage.h in skymp5-server.
export interface GameClockMessage {
    t: MsgType.GameClock;
    // Milliseconds since 1970-01-01 UTC on the server's clock when it was sent
    unixMs: number;
    rate: number;
}
