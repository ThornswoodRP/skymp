import { Sp } from "../services/clientListener";
import { remoteIdToLocalId } from "../../view/worldViewMisc";
import { ObservationFrame } from "./observationFrame";
import { ObservationRenderer } from "./observationReceiver";
import { dispatchBrowserEvent } from "./mechanicsCommon";

declare module "skyrimPlatform" {
    function observeLoadedActor(localActorId: number | null, begin?: boolean): boolean;
}

/** Only the actual, normally replicated reference can be watched. No clone,
 * cell load, teleport or substitution into the ordinary world model. */
export class LoadedObservationRenderer implements ObservationRenderer {
    private target = 0;
    private local = 0;
    private watching = false;

    private readonly sp: Sp;
    constructor(sp: Sp) { this.sp = sp; }

    begin(target: number): boolean {
        if (typeof this.sp.observeLoadedActor !== "function" || target < 0xff000000 || !this.sp.browser.isFocused()) return false;
        const local = remoteIdToLocalId(target) || remoteIdToLocalId(target + 0x100000000);
        if (local < 0xff000000) return false;
        this.target = target;
        this.local = local;
        this.sp.storage["thornswoodObservationActive"] = true;
        return true;
    }

    render(frame: ObservationFrame): boolean {
        if (frame.target !== this.target || !this.local) return false;
        const owner = this.sp.Game.getPlayer();
        const world = owner?.getWorldSpace() || owner?.getParentCell();
        const local = remoteIdToLocalId(this.target) || remoteIdToLocalId(this.target + 0x100000000);
        if (!world || world.getFormID() !== frame.world || local !== this.local || !this.sp.browser.isFocused()) return false;
        if (!this.sp.observeLoadedActor(local, !this.watching)) return false;
        if (!this.watching) {
            this.watching = true;
            dispatchBrowserEvent(this.sp, "thornswoodObservationWatching", { target: this.target });
        }
        return true;
    }

    end(): void {
        this.target = 0;
        this.local = 0;
        this.sp.storage["thornswoodObservationActive"] = false;
        this.watching = false;
        if (typeof this.sp.observeLoadedActor === "function") this.sp.observeLoadedActor(null);
        dispatchBrowserEvent(this.sp, "thornswoodObservationClosed", {});
    }
}
