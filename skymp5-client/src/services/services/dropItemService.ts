import { ContainerChangedEvent } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";

import { MsgType } from "../../messages";
import { SweetTaffySweetCantDropService } from "./sweetTaffySweetCantDropService";
import { WorldCleanerService } from "./worldCleanerService";
import { logError, logTrace } from "../../logging";

export class DropItemService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        controller.on('containerChanged', (e) => this.onContainerChanged(e));
    }

    private onContainerChanged(e: ContainerChangedEvent) {
        const player = this.sp.Game.getPlayer();
        if (!player || !e.oldContainer || e.oldContainer.getFormID() !== player.getFormID() ||
            e.newContainer || !e.baseObj || !e.reference || e.numItems <= 0 ||
            !this.sp.Ui.isMenuOpen("InventoryMenu"))
            return;

        // Skyrim hands us the exact world reference for a drop. A nearby
        // copy of the same base can belong to somebody else (#4566).
        const ref = e.reference;
        const baseId = e.baseObj.getFormID();
        if (ref.isDeleted() || ref.getBaseObject()?.getFormID() !== baseId ||
            !this.controller.lookupListener(SweetTaffySweetCantDropService).canDropOrPutItem(baseId))
            return;

        const refId = ref.getFormID();
        if (this.controller.lookupListener(WorldCleanerService).getWcProtection(refId) !== 0)
            return;

        const count = e.numItems;
        // applyInventory can put the base's own name on an ordinary item.
        const name = e.droppedName;
        const plain = name === undefined || (name !== "" && name === e.baseObj.getName());
        ref.delete().then(
            () => logTrace(this, "Removed the local drop " + refId.toString(16)),
            error => logError(this, "Could not remove local drop", refId.toString(16), error)
        );
        this.controller.emitter.emit("sendMessage", {
            message: plain
                ? { t: MsgType.DropItem, baseId, count }
                : { t: MsgType.DropNamedItem, baseId, count, name },
            reliability: "reliable"
        });
    }
}
