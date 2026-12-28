import { MsgType } from "../../messages";

// Thornswood #10528. What the enchanted weapon in this person's hand has left,
// in points, by the server's count. See WeaponChargeMessage.h in skymp5-server.
export interface WeaponChargeMessage {
    t: MsgType.WeaponCharge,
    weaponId: number,
    isLeft: boolean,
    charge: number
};
