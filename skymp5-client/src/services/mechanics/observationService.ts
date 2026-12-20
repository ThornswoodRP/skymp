import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import { ObservationRenderer, ObservationReceiver } from "./observationReceiver";
import { LoadedObservationRenderer } from "./loadedObservationRenderer";
import { dispatchBrowserEvent, sendCustomPacket } from "./mechanicsCommon";

/** Loaded-scene spectating uses the native camera lease. A detached
 * arbitrary-world renderer is a different capability and is not advertised. */
export class ObservationService extends ClientListener {
    private readonly receiver: ObservationReceiver;

    constructor(sp: Sp, controller: CombinedController, renderer?: ObservationRenderer) {
        super();
        this.receiver = new ObservationReceiver(renderer || new LoadedObservationRenderer(sp), (session, reason) => {
            sendCustomPacket(controller, "thornswoodObservationClosed", { session, reason });
            dispatchBrowserEvent(sp, "thornswoodObservationClosed", { reason });
        });
        controller.emitter.on("customPacketMessage", (event) => this.onPacket(event));
        controller.emitter.on("connectionDisconnect", () => this.receiver.disconnect());
        controller.emitter.on("connectionFailed", () => this.receiver.disconnect());
        controller.emitter.on("connectionDenied", () => this.receiver.disconnect());
        controller.emitter.on("gameLoad", () => this.receiver.close("world-change"));
        controller.on("preLoadGame", () => this.receiver.close("world-change"));
        controller.on("browserMessage", (event) => {
            if (event.arguments[0] === "thornswood-front" && event.arguments[1] === "menu:closed") this.receiver.close();
        });
        controller.on("tick", () => this.receiver.update(Date.now()));
    }

    private onPacket(event: ConnectionMessage<CustomPacketMessage>): void {
        this.receiver.receive(event.message.contentJsonDump, Date.now());
    }
}
