// THORNSWOOD: the Server Mechanics package's ownerPanelService.ts. The admin
// panels in the browser ask with window.skyrimPlatform.sendMessage(type,
// payload); each of these types goes to the server as a custom packet, and
// the server's answers come back to the page as window events of their own
// type, the packet in event.detail. Which panels a person may use is the
// server's decision (game/gamemode/server-menu.ts); this only carries.
import { BrowserMessageEvent } from "skyrimPlatform";
import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import { dispatchBrowserEvent, logErrorThrottled, parseCustomPacket, runtimeRecord, sendCustomPacket } from "./mechanicsCommon";

export const OWNER_PANEL_REQUESTS = [
    "ownerPanelGameplayQuery", "ownerPanelGameplaySave",
    "ownerPanelSpellDamageQuery", "ownerPanelSpellDamageSave",
    "ownerPanelDungeonQuery", "ownerPanelDungeonManage",
    "ownerPanelEquipmentQuery", "ownerPanelEquipmentSave",
    "ownerPanelCraftingQuery", "ownerPanelCraftingSave",
    "ownerPanelFishingQuery", "ownerPanelFishingSave",
];
export const OWNER_PANEL_ANSWERS = [
    "ownerPanelGameplayState", "ownerPanelSpellDamageState", "ownerPanelResult",
    "ownerPanelDungeonState", "ownerPanelDungeonContentState",
    "ownerPanelEquipmentState", "ownerPanelEquipmentResult",
    "ownerPanelCraftingState", "ownerPanelCraftingResult", "ownerPanelCraftingChoices",
    "ownerPanelFishingState",
];

export class OwnerPanelService extends ClientListener {
    constructor(private readonly sp: Sp, private readonly controller: CombinedController) {
        super();
        this.controller.on("browserMessage", (e) => this.onBrowserMessage(e));
        this.controller.emitter.on("customPacketMessage", (e) => this.onCustomPacketMessage(e));
    }

    private onBrowserMessage(event: BrowserMessageEvent): void {
        const type = String(event.arguments && event.arguments[0] !== undefined ? event.arguments[0] : "");
        if (OWNER_PANEL_REQUESTS.indexOf(type) === -1) return;
        try {
            sendCustomPacket(this.controller, type, OwnerPanelService.asPayload(event.arguments[1]));
        } catch (error) {
            logErrorThrottled(this, "ownerPanelRequest", 5000, error);
        }
    }

    private static asPayload(raw: unknown): Record<string, unknown> {
        if (runtimeRecord(raw)) return raw;
        if (typeof raw === "string" && raw.trim()) {
            try {
                const parsed: unknown = JSON.parse(raw);
                if (runtimeRecord(parsed)) return parsed;
            } catch (e) {
                // Not JSON: sent with no payload.
            }
        }
        return {};
    }

    private onCustomPacketMessage(event: ConnectionMessage<CustomPacketMessage>): void {
        const content = parseCustomPacket(event.message.contentJsonDump);
        const type = content ? String(content.customPacketType) : "";
        if (OWNER_PANEL_ANSWERS.indexOf(type) === -1) return;
        try {
            dispatchBrowserEvent(this.sp, type, content);
        } catch (error) {
            logErrorThrottled(this, "ownerPanelDispatch", 5000, error);
        }
    }
}
