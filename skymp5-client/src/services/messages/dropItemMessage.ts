import { MsgType } from "../../messages";

export interface DropItemMessage {
    t: MsgType.DropItem,
    baseId: number,
    count: number
}

export interface DropNamedItemMessage {
    t: MsgType.DropNamedItem,
    baseId: number,
    count: number,
    name: string
}
