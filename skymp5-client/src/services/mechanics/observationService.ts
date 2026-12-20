import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ClientListener, CombinedController } from "../services/clientListener";
import { DetachedObservationRenderer, ObservationReceiver } from "./observationReceiver";

/** The transport is present in all builds. An actual detached renderer must
 * be supplied by native code before it can activate an observation session. */
export class ObservationService extends ClientListener {
    private readonly receiver: ObservationReceiver;

    constructor(controller: CombinedController, renderer?: DetachedObservationRenderer) {
        super();
        this.receiver = new ObservationReceiver(renderer);
        controller.emitter.on("customPacketMessage", (event) => this.onPacket(event));
        controller.emitter.on("connectionDisconnect", () => this.receiver.disconnect());
        controller.emitter.on("connectionFailed", () => this.receiver.disconnect());
        controller.emitter.on("connectionDenied", () => this.receiver.disconnect());
        controller.emitter.on("gameLoad", () => this.receiver.close());
        controller.on("update", () => this.receiver.update(Date.now()));
    }

    private onPacket(event: ConnectionMessage<CustomPacketMessage>): void {
        this.receiver.receive(event.message.contentJsonDump, Date.now());
    }
}
