import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import { ObservationRenderer, ObservationReceiver } from "./observationReceiver";
import { DetachedObservationRenderer } from "./detachedObservationRenderer";
import { LoadedObservationRenderer } from "./loadedObservationRenderer";
import { dispatchBrowserEvent, sendCustomPacket } from "./mechanicsCommon";

/** Camera and game operations run on update, while the network lease is
 * refreshed on tick even when a synthetic world is loading. */
export class ObservationService extends ClientListener {
    private readonly receiver: ObservationReceiver;
    private readonly detached: DetachedObservationRenderer;
    private nearbyFrame?: import("./observationFrame").ObservationFrame;
    private nearbyPending?:number;
    private nearbyClosing=false;

    constructor(sp: Sp, controller: CombinedController, renderer?: ObservationRenderer) {
        super();
        this.detached=new DetachedObservationRenderer(sp,controller);
        const nearby=renderer||new LoadedObservationRenderer(sp);
        this.receiver=new ObservationReceiver({
            begin:(target,detached,session)=>{
                if(detached)return this.detached.begin(target,session||"");
                this.nearbyPending=target;return true;
            },
            render:frame=>{
                if(this.detached.active())return this.detached.render(frame);
                this.nearbyFrame=frame;return true;
            },
            end:()=>{
                if(this.detached.active())this.detached.end();
                else {this.nearbyPending=undefined;this.nearbyFrame=undefined;this.nearbyClosing=true;}
            }
        },(session,reason)=>{
            sendCustomPacket(controller,"thornswoodObservationClosed",{session,reason});
            if(!this.detached.active())dispatchBrowserEvent(sp,"thornswoodObservationClosed",{reason});
        });
        controller.emitter.on("customPacketMessage", event=>this.onPacket(event));
        const disconnected=()=>{this.detached.connectionLost();this.receiver.disconnect();};
        controller.emitter.on("connectionDisconnect",disconnected);
        controller.emitter.on("connectionFailed",disconnected);
        controller.emitter.on("connectionDenied",disconnected);
        controller.emitter.on("gameLoad",event=>{
            if(this.detached.active())this.detached.onLoad(event.isCausedBySkyrimPlatform);
            else this.receiver.close("world-change");
        });
        (controller.on as (name:string,callback:()=>void)=>unknown)("mainMenuOpened",()=>this.detached.mainMenuOpened());
        controller.on("preLoadGame",()=>{if(!this.detached.expectsLoad())this.receiver.close("world-change");});
        controller.on("browserMessage",event=>{
            if(event.arguments[0]==="thornswood-front"&&event.arguments[1]==="menu:closed")this.receiver.close();
        });
        controller.on("tick",()=>this.receiver.update(Date.now()));
        controller.on("update",()=>{
            if(this.detached.active()){
                if(!this.detached.update())this.receiver.close("unavailable");
                return;
            }
            try{
                if(this.nearbyClosing){this.nearbyClosing=false;nearby.end();}
                if(this.nearbyPending!==undefined){const target=this.nearbyPending;this.nearbyPending=undefined;if(!nearby.begin(target)){this.receiver.close("unavailable");return;}}
                if(this.nearbyFrame){const frame=this.nearbyFrame;this.nearbyFrame=undefined;if(!nearby.render(frame))this.receiver.close("unavailable");}
            }catch(_){this.receiver.close("unavailable");}
        });
    }
    private onPacket(event: ConnectionMessage<CustomPacketMessage>): void {
        const raw=event.message.contentJsonDump;
        if(typeof raw!=="string"||raw.length>32768)return;
        try{
            const packet=JSON.parse(raw);
            if(packet.customPacketType==="thornswoodObservationRestore"){this.detached.restoreBarrier(packet.session);return;}
            if(packet.customPacketType==="thornswoodObservationRestored"){this.detached.restored(packet.session);return;}
        }catch(_){return;}
        this.receiver.receive(raw,Date.now());
    }
}
