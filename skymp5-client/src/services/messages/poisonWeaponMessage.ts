import { MsgType } from "../../messages";

// Thornswood #10529. This person put a poison on the weapon in their hand.
// The server takes the bottle and keeps the poison on the weapon.
export interface PoisonWeaponMessage {
    t: MsgType.PoisonWeapon,
    poisonId: number,
    weaponId: number,
    isLeft: boolean
};
