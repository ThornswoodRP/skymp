import { MsgType } from "../../messages";

// Thornswood #10528. This person used a filled soul gem on an enchanted weapon.
// The server spends the gem and fills the weapon.
export interface RefillWeaponMessage {
    t: MsgType.RefillWeapon,
    gemId: number,
    soul: number,
    weaponId: number,
    // The enchantment somebody put on it, 0 for the record's own.
    enchantmentId: number,
    isWorn: boolean,
    isLeft: boolean,
    // What this game had left on it, absent for full.
    chargeBefore?: number
};
