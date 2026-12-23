import { Appearance } from "../../sync/appearance";
import { Equipment } from "../../sync/equipment";
import { Inventory } from "../../sync/inventory";
import { Transform } from "../../sync/movement";
import { Animation } from "../../sync/animation";
import { MsgType } from "src/messages";

export interface SetNodeTextureSetEntry {
    nodeName: string;
    textureSetId: number;
};

export interface SetNodeScaleEntry {
    nodeName: string;
    scale: number;
};

export interface CustomPropsEntry {
    propName: string;
    propValueJsonDump: string;
};

export interface CreateActorMessage extends CreateActorMessageMainProps {
    t: MsgType.CreateActor,
    idx: number;
    baseRecordType?: "DOOR"; // see PartOne.cpp
    transform: Transform;
    isMe: boolean;
    props?: CreateActorMessageAdditionalProps;
    customPropsJsonDumps: CustomPropsEntry[];
}

export interface CreateActorMessageMainProps {
    refrId?: number;
    baseId?: number;
    appearance?: Appearance;
    equipment?: Equipment;
    animation?: Animation;

    isDead?: boolean;
}

export interface CreateActorMessageAdditionalProps {
    isOpen?: boolean;
    // Thornswood #9062: the lock as the server keeps it. Absent, or null in
    // an update, when the reference has no lock.
    isLocked?: boolean | null;
    // Thornswood #9062: this half of a load door opens from its side while
    // the lock is shut (a latch), so its press goes to the server.
    lockLatch?: boolean;
    // Thornswood #9672: the lock's level when a script on the server set it
    // (a spell that lowers the locks around its caster), for everybody.
    lockLevel?: number;
    isHarvested?: boolean;
    // Thornswood #8582: a damaged destructible reference's stage and damage.
    destructionStage?: number;
    destructionDamage?: number;
    setNodeTextureSet?: SetNodeTextureSetEntry[];
    setNodeScale?: SetNodeScaleEntry[];
    // THORNSWOOD PATCH (#495): the server sends "isDisabled"
    // (CreateActorMessage.h). "disabled" is kept in case a server sends it.
    isDisabled?: boolean;
    disabled?: boolean;
    lastAnimation?: string;
    displayName?: string;
    isHostedByOther?: boolean;
    isRaceMenuOpen?: boolean;
    learnedSpells?: number[];
    // Thornswood #4579: the magic effects disenchanting taught, own character only.
    learnedEnchantments?: number[];
    healRate?: number;
    healRateMult?: number;
    health?: number;
    magickaRate?: number;
    magickaRateMult?: number;
    magicka?: number;
    staminaRate?: number;
    staminaRateMult?: number;
    stamina?: number;
    healthPercentage?: number;
    staminaPercentage?: number;
    magickaPercentage?: number;
    templateChain?: number[];
    inventory?: Inventory;

    isDead?: boolean; // TODO: take a look why doubles CreateActorMessageMainProps

    // Thornswood #6718: this client's own character dropped this reference.
    droppedByMe?: boolean;
}
