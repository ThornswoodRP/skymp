import { Actor, FormType } from "skyrimPlatform";
import { CombinedController, Sp } from "../services/clientListener";
import { LoadGameService } from "../services/loadGameService";
import { RemoteServer } from "../services/remoteServer";
import { NetworkingService } from "../services/networkingService";
import { TimeService } from "../services/timeService";
import { WorldCleanerService } from "../services/worldCleanerService";
import { WorldView } from "../../view/worldView";
import { applyAppearance } from "../../sync/appearance";
import { applyEquipment } from "../../sync/equipment";
import { applyAnimation, AnimationApplyState } from "../../sync/animation";
import { ObservationFrame, ObservationPose } from "./observationFrame";
import { dispatchBrowserEvent, sendCustomPacket } from "./mechanicsCommon";
import { logError } from "../../logging";

const globals=globalThis as any;
declare module "skyrimPlatform" {
    function setObservationStageControls(active:boolean): boolean;
}
interface Clone {local:number; outfit:string; appearance:string; sequence:number; animation:AnimationApplyState;}
type Phase="idle"|"preparing"|"loading"|"watching"|"closing"|"waiting"|"restoring";

/** A disposable local visual scene. The server's existing authenticated owner
 * is fenced throughout; the ordinary model never sees observer references. */
export class DetachedObservationRenderer {
    private phase:Phase="idle";
    private session="";
    private target=0;
    private world=0;
    private latest?:ObservationFrame;
    private origin:number[]=[];
    private clones=new Map<number,Clone>();
    private camera=false;
    private closePending=false;
    private readySent=false;
    private stageLoaded=false;
    private since=0;
    private loadInFlight=false;
    private disconnected=false;
    private interrupted=false;
    constructor(private sp:Sp,private controller:CombinedController){}
    active(){return this.phase!=="idle";}
    expectsLoad(){return this.loadInFlight;}
    begin(target:number,session:string):boolean {
        if(this.active()||globals.__thornswoodSelectionStage||typeof this.sp.setObservationStageControls!=="function"||typeof this.sp.observeLoadedActor!=="function")return false;
        this.session=session;this.target=target;this.phase="preparing";this.since=Date.now();
        globals.__thornswoodObservationStage="preparing";
        this.sp.storage["thornswoodObservationActive"]=true;
        return true;
    }
    render(frame:ObservationFrame):boolean {
        if(frame.target!==this.target||frame.session!==this.session)return false;
        if(this.closePending||this.phase==="waiting"||this.phase==="restoring"||this.phase==="closing")return true;
        if(this.world&&frame.world!==this.world)return false;
        if(this.origin.length&&Math.hypot(...frame.actors[0].pos.map((n,i)=>n-this.origin[i]))>3500)return false;
        this.latest=frame;return true;
    }
    end(){if(this.active())this.closePending=true;}
    connectionLost(){if(this.active()){this.disconnected=true;this.closePending=true;}}
    onLoad(caused:boolean) {
        if(!this.active())return;
        if(this.loadInFlight){this.loadInFlight=false;this.stageLoaded=true;this.phase="watching";this.since=Date.now();if(!caused)this.closePending=true;}
        else {this.interrupted=true;this.closePending=true;}
    }
    restoreBarrier(session:string):void {
        if(this.phase!=="waiting"||session!==this.session)return;
        this.phase="restoring";this.since=Date.now();globals.__thornswoodObservationStage="restoring";
    }
    restored(session:string):void {
        if(this.phase!=="restoring"||session!==this.session||globals.__thornswoodObservationOwnerReady!==true||!this.readySent)return;
        this.finish();
    }
    update():boolean {
        if(!this.active()||globals.__thornswoodObservationStage==="failed")return true;
        try {
            if(this.loadInFlight){
                if(Date.now()-this.since>30000){
                    this.closePending=true;
                    if(!this.sp.Ui.isMenuOpen("Loading Menu")){
                        // A returned update with no matching load event must
                        // never admit gameplay in an unidentified world.
                        this.loadInFlight=false;this.failClosed();return false;
                    }
                }
                return true;
            }
            if(this.phase==="waiting"||this.phase==="restoring"){
                if(this.interrupted||this.disconnected||Date.now()-this.since>145000){this.failClosed();return false;}
                if(this.phase==="restoring"&&globals.__thornswoodObservationOwnerReady===true&&!this.readySent){
                    this.readySent=true;sendCustomPacket(this.controller,"thornswoodObservationRestoreReady",{session:this.session});
                }
                return true;
            }
            if(this.closePending||this.disconnected){this.requestRestore();return true;}
            if(this.phase==="preparing"){
                if(!this.latest)return true;
                this.prepare(this.latest);return true;
            }
            if(this.phase!=="watching"||!this.latest)return true;
            if(!this.sp.browser.isFocused()){
                // Loading can turn off the browser for a frame; once the
                // scene actually appeared, a lost focus closes the lease.
                if(!this.camera&&Date.now()-this.since<3000)return true;
                this.closePending=true;return false;
            }
            const pc=this.sp.Game.getPlayer();
            const location=pc?.getWorldSpace()||pc?.getParentCell();
            if(!pc||!pc.is3DLoaded()||!location||location.getFormID()!==this.world||this.sp.Ui.isMenuOpen("Loading Menu")){
                if(Date.now()-this.since>10000){this.closePending=true;return false;}return true;
            }
            pc.setAlpha(0,false);pc.setGhost(true);
            this.paint(this.latest,pc);
            const local=this.clones.get(this.target)?.local;
            if(!local||!this.sp.Actor.from(this.sp.Game.getFormEx(local))?.is3DLoaded()){
                if(Date.now()-this.since>10000){this.closePending=true;return false;}return true;
            }
            if(!this.sp.observeLoadedActor(local,!this.camera)){this.closePending=true;return false;}
            if(!this.camera){this.camera=true;dispatchBrowserEvent(this.sp,"thornswoodObservationWatching",{target:this.target,detached:true});}
            return true;
        } catch(e){logError("DetachedObservationRenderer","Observation stage failed",String(e));this.closePending=true;return false;}
    }
    private prepare(frame:ObservationFrame){
        if(!this.sp.setObservationStageControls(true))throw Error("cannot own observation controls");
        const location=this.sp.Game.getFormEx(frame.world);
        if(!location||![FormType.Cell,FormType.WorldSpace].includes(location.getType()))throw Error("invalid observation world");
        this.controller.lookupListener(WorldView).destroy();
        this.controller.lookupListener(RemoteServer).suspendForDetachedObservation();
        const mods=Array.from({length:this.sp.Game.getModCount()},(_,i)=>this.sp.Game.getModName(i));
        const lights=Array.from({length:this.sp.Game.getLightModCount()},(_,i)=>this.sp.Game.getLightModName(i));
        const target=frame.actors[0];this.world=frame.world;this.origin=target.pos.slice();
        this.phase="loading";this.loadInFlight=true;this.since=Date.now();globals.__thornswoodObservationStage="loading";
        try {
            this.controller.lookupListener(LoadGameService).loadGame(target.pos,target.rot,frame.world,undefined,mods,
                {hours:this.controller.lookupListener(TimeService).getTime()?.newGameHourValue??12,minutes:0,seconds:0},{entries:[]},lights);
        } catch(e){this.loadInFlight=false;this.closePending=true;delete globals.__thornswoodLoadRefused;throw e;}
    }
    private paint(frame:ObservationFrame,pc:Actor){
        const visible=new Set<number>();
        for(const pose of frame.actors){
            if(pose.dead||Math.hypot(...pose.pos.map((n,i)=>n-frame.actors[0].pos[i]))>3500)continue;
            if(pose.id!==this.target&&visible.size>=24)continue;
            visible.add(pose.id);this.paintActor(pose,pc,frame.world,frame.sequence);
        }
        for(const [id,clone] of Array.from(this.clones)){if(!visible.has(id)){this.remove(clone);this.clones.delete(id);}}
    }
    private paintActor(pose:ObservationPose,pc:Actor,world:number,sequence:number){
        const appearance=JSON.stringify(pose.appearance||{});
        const outfit=JSON.stringify(pose.outfit||[]);
        let clone=this.clones.get(pose.id);
        if(clone&&clone.appearance!==appearance){if(pose.id===this.target&&this.camera)throw Error("target changed appearance");this.remove(clone);this.clones.delete(pose.id);clone=undefined;}
        let actor=clone?this.sp.Actor.from(this.sp.Game.getFormEx(clone.local)):null;
        if(!actor){
            const base=pose.appearance?applyAppearance(pose.appearance):this.sp.Game.getFormEx(pose.baseId);
            if(!base||base.getType()!==FormType.NPC)return;
            actor=this.sp.Actor.from(pc.placeAtMe(base,1,true,true));
            if(!actor||actor.getFormID()<0xff000000)throw Error("observer clone refused");
            clone={local:actor.getFormID(),appearance,outfit:"",sequence:0,animation:{lastNumChanges:-1,useAnimOverrides:true}};this.clones.set(pose.id,clone);
            this.controller.lookupListener(WorldCleanerService).modWcProtection(clone.local,1);
            actor.enableAI(false);actor.setRestrained(true);actor.setGhost(true);actor.blockActivation(true);
            // Apply tint masks to this local reference only. Do not call the
            // normal view's applyTints: it aliases the NPC base to the player.
            if(pose.appearance){
                this.sp.TESModPlatform.clearTintMasks(actor);
                const visible=pose.appearance.tints.filter(t=>t.argb>0xffffff||t.argb<0);
                if(visible.filter(t=>/Head.*WarPaint/i.test(t.texturePath)).length<=1)
                    visible.forEach(t=>this.sp.TESModPlatform.pushTintMask(actor,t.type,t.argb,t.texturePath));
            }
            actor.enableNoWait(false);
        }
        if(clone&&clone.outfit!==outfit&&actor.is3DLoaded()){
            const entries=(pose.outfit||[]).filter(e=>{
                const type=this.sp.Game.getFormEx(e.baseId)?.getType();return type!==undefined&&[FormType.Armor,FormType.Weapon,FormType.Ammo].includes(type);
            });
            if(pose.outfit)applyEquipment(actor,{inv:{entries},numChanges:0});
            clone.outfit=outfit;
        }
        if(clone&&pose.animation&&actor.is3DLoaded())applyAnimation(actor,{...pose.animation},clone.animation);
        if(!clone||clone.sequence===sequence)return;
        clone.sequence=sequence;
        const location=this.sp.Game.getFormEx(world);
        this.sp.TESModPlatform.moveRefrToPosition(actor,this.sp.Cell.from(location),this.sp.WorldSpace.from(location),
            ...pose.pos as [number,number,number],...pose.rot.map(n=>n*Math.PI/180) as [number,number,number]);
    }
    private remove(clone:Clone){
        const actor=this.sp.Actor.from(this.sp.Game.getFormEx(clone.local));
        if(actor){this.sp.TESModPlatform.clearTintMasks(actor);actor.disableNoWait(false);actor.delete();}
        this.controller.lookupListener(WorldCleanerService).modWcProtection(clone.local,-1);
    }
    private requestRestore(){
        this.sp.observeLoadedActor(null);this.camera=false;
        for(const clone of Array.from(this.clones.values()))this.remove(clone);this.clones.clear();
        const pc=this.sp.Game.getPlayer();if(pc&&this.stageLoaded){pc.setGhost(false);pc.setAlpha(1,false);}
        this.controller.lookupListener(WorldView).destroy();
        this.controller.lookupListener(RemoteServer).suspendForDetachedObservation();
        this.controller.lookupListener(WorldView).waitGameTimeAndAllowFormViewUpdate(1);
        if(this.disconnected){this.failClosed();return;}
        this.phase="waiting";this.since=Date.now();globals.__thornswoodObservationStage="waiting";
        sendCustomPacket(this.controller,"thornswoodObservationClosed",{session:this.session,reason:"restore"});
        sendCustomPacket(this.controller,"thornswoodObservationRestoreRequest",{session:this.session});
    }
    private failClosed(){
        this.controller.lookupListener(NetworkingService).close();
        this.sp.observeLoadedActor(null);
        // The local stage is still disposable and must never be used as a
        // character when the old server authority has gone away.
        this.phase="closing";globals.__thornswoodObservationStage="failed";
        globals.__thornswoodInWorld=false;
        try {this.sp.Game.quitToMainMenu();}catch(e){logError("DetachedObservationRenderer","Cannot leave disposable scene",String(e));}
        dispatchBrowserEvent(this.sp,"thornswoodObservationClosed",{reason:"restore-failed"});
    }
    mainMenuOpened(){if(this.active()&&globals.__thornswoodObservationStage==="failed")this.finish();}
    private finish(){
        this.sp.setObservationStageControls(false);
        delete globals.__thornswoodObservationStage;delete globals.__thornswoodObservationOwnerReady;
        this.sp.storage["thornswoodObservationActive"]=false;
        this.phase="idle";this.session="";this.target=0;this.world=0;this.origin=[];this.latest=undefined;this.camera=false;
        this.closePending=false;this.disconnected=false;this.readySent=false;this.stageLoaded=false;this.interrupted=false;
        dispatchBrowserEvent(this.sp,"thornswoodObservationClosed",{});
    }
}
