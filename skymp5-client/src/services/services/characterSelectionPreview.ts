import * as fs from "fs";
import { FormType } from "skyrimPlatform";
import { CombinedController, Sp } from "./clientListener";
import { LoadGameService } from "./loadGameService";
import { Appearance, applyAppearanceToPlayer } from "../../sync/appearance";
import { Equipment } from "../../sync/equipment";
import { logError } from "../../logging";

const stage = { plugin: "Dawnguard.esm", world: 0x1408,
  pos: [-19504.796875, -15892.8447265625, 1812.0400390625],
  rot: [0, 0, 36.94652178678246] };
const state = globalThis as any;
declare module "skyrimPlatform" {
  function getPreviewFormType(id: number): number | undefined;
  function setCharacterPortraitCamera(angle: number | null): "live" | "pending" | "closed" | "unavailable";
}

export type PreviewData = {appearance: Appearance; equipment: Equipment};
export function decodePreview(raw: string, name: string, resolve: (desc: string, types: number[]) => number): PreviewData {
  if (typeof raw !== "string" || raw.length > 10000) throw Error("invalid preview");
  const row = JSON.parse(raw);
  const integer = (value: unknown): number => {
    if (typeof value !== "number" || !Number.isSafeInteger(value) || value < -0x80000000 || value > 0xffffffff) throw Error("preview integer");
    return value;
  };
  const numbers = (values: unknown, length: number, check: (v: unknown) => number): number[] => {
    if (!Array.isArray(values) || values.length !== length) throw Error("preview dimensions");
    return values.map(check);
  };
  const finite = (n: unknown): number => {
    if (typeof n !== "number" || !Number.isFinite(n) || Math.abs(n) > 100) throw Error("preview number");
    return n;
  };
  if (!row || typeof row.female !== "boolean" || !Array.isArray(row.head) || row.head.length > 32 ||
      !Array.isArray(row.tints) || row.tints.length > 32 || !Array.isArray(row.worn) || row.worn.length > 32 ||
      finite(row.weight) < 0) throw Error("preview shape");
  const appearance: Appearance = { name, isFemale: row.female, raceId: resolve(row.race,[FormType.Race]),
    weight: row.weight, skinColor: integer(row.skin), hairColor: integer(row.hair),
    headpartIds: row.head.map((v: string) => resolve(v,[FormType.HeadPart])),
    headTextureSetId: row.texture ? resolve(row.texture,[FormType.TextureSet]) : 0,
    options: numbers(row.options,19,finite), presets:numbers(row.presets,4,integer),
    tints:row.tints.map((t: any) => {
      if (typeof t.texturePath !== "string" || t.texturePath.length > 200 || !/^[a-z0-9_ .\\/()-]+\.dds$/i.test(t.texturePath) || /\.\./.test(t.texturePath)) throw Error("preview tint");
      const type=integer(t.type);
      if(type<0||type>255)throw Error("preview tint type");
      return {texturePath:t.texturePath,argb:integer(t.argb),type};
    }) };
  const entries = row.worn.map((e: any) => {
    if (e.count !== 1 || typeof e.worn !== "boolean" || typeof e.wornLeft !== "boolean" || !(e.worn || e.wornLeft)) throw Error("preview outfit");
    return {baseId:resolve(e.form,[FormType.Armor,FormType.Weapon,FormType.Ammo]),count:1,worn:e.worn,wornLeft:e.wornLeft};
  });
  return {appearance,equipment:{inv:{entries},numChanges:0}};
}

/** The stage is a disposable local synthetic save. No game connection or actor is assigned. */
export class CharacterSelectionPreview {
  private requestId = 0;
  private stagedId = 0;
  private stageWorld = 0;
  private loaded = false;
  private loading = false;
  private appliedAt = 0;
  private look?: Appearance;
  private outfit?: Equipment;
  private completion?: () => void;
  private statusSent = "";
  private stageAttemptAt = 0;
  private failedProfile = 0;
  private pendingClose = false;
  private loadedEver = false;
  private busy(): boolean { return this.loading || this.loaded; }
  constructor(private sp: Sp, private controller: CombinedController) {
    controller.on("tick", () => this.bootstrap());
    controller.on("update", () => this.update());
    controller.emitter.on("gameLoad", event => {
      if (this.loading && event.isCausedBySkyrimPlatform) { this.loading=false; this.loaded=true; this.loadedEver=true; }
      else if (this.loading) { this.loading=false; this.loaded=true; this.stop(); }
    });
  }
  select(profile: number) {
    if (!Number.isSafeInteger(profile) || profile <= 0 || state.__thornswoodInWorld ||
        state.__thornswoodChoiceHeld !== true || this.completion || this.sp.mpClientPlugin.isConnected()) return;
    if (this.failedProfile === profile) { this.status("unavailable",true,profile); return; }
    if (this.requestId === profile) { this.status(this.statusSent || "loading",true); return; }
    this.requestId=profile; this.failedProfile=0; this.pendingClose=false; this.status("loading",true);
  }
  stop(done?: () => void): void {
    this.requestId=0;
    this.pendingClose=true;
    if(done)this.completion=done;
    if (!this.busy()) { this.pendingClose=false; delete state.__thornswoodSelectionBusy; const finish=this.completion; this.completion=undefined; finish?.(); }
  }
  private status(value: string, force=false, profile=this.requestId) {
    if (this.statusSent===value && !force) return;
    this.statusSent=value;
    this.sp.browser.executeJavaScript(`window.thornswoodSelect&&window.thornswoodSelect.previewState(${profile},${JSON.stringify(value)});`);
  }
  private bootstrap() {
    if (!this.requestId || this.loading || this.loaded || state.__thornswoodChoiceHeld!==true || this.sp.mpClientPlugin.isConnected()) return;
    const profile=this.requestId;
    try {
      const list=JSON.parse(fs.readFileSync("Data/Platform/thornswood-characters.json","utf8").replace(/^\uFEFF/,""));
      const row=Array.isArray(list.characters)?list.characters.find((c: any)=>Number(c.profileId)===profile):undefined;
      if (!row || row.pk || row.banned || row.gone || !row.preview) throw Error("no saved preview");
      const mods=Array.from({length:this.sp.Game.getModCount()},(_,i)=>this.sp.Game.getModName(i));
      const lights=Array.from({length:this.sp.Game.getLightModCount()},(_,i)=>this.sp.Game.getLightModName(i));
      const resolve=(desc: string, types: number[]): number=>{
        const match=typeof desc==="string"&&/^([0-9a-f]{1,6}):([^\\/:]{1,120})$/i.exec(desc);
        if (!match) throw Error("preview plugin descriptor");
        const local=parseInt(match[1],16), full=mods.findIndex(n=>n.toLowerCase()===match[2].toLowerCase());
        const light=lights.findIndex(n=>n.toLowerCase()===match[2].toLowerCase());
        if((full<0&&light<0)||(full>=0&&full>=0xfe)||(light>=0&&local>0xfff)||local<=0)throw Error("missing preview plugin");
        const id=(full>=0?full*0x1000000+local:0xfe000000+light*0x1000+local)>>>0;
        const type=this.sp.getPreviewFormType(id);
        if(type===undefined || !types.includes(type)) throw Error("missing or changed preview form");
        return id;
      };
      const data=decodePreview(row.preview,String(row.name||""),resolve);
      const a=data.appearance;
      this.stageWorld=resolve(stage.world.toString(16)+":"+stage.plugin,[FormType.WorldSpace]);
      this.stagedId=profile; this.look=a; this.outfit=data.equipment; this.appliedAt=0;
      this.loading=true; this.stageAttemptAt=Date.now(); state.__thornswoodSelectionStage=true; state.__thornswoodSelectionBusy=true;
      this.controller.lookupListener(LoadGameService).loadGame(stage.pos,stage.rot,this.stageWorld,
        {name:a.name,raceId:a.raceId,isFemale:a.isFemale,face:{hairColor:a.hairColor,bodySkinColor:a.skinColor,
          headTextureSetId:a.headTextureSetId,headPartIds:a.headpartIds,presets:a.presets}} as any,
        mods,{hours:12,minutes:0,seconds:0},data.equipment.inv,lights);
    } catch(error) {
      this.loading=false; this.loaded=false; this.stagedId=0;
      if(!this.loadedEver)delete state.__thornswoodSelectionStage;
      delete state.__thornswoodSelectionBusy; delete state.__thornswoodLoadRefused;
      this.status("unavailable"); this.requestId=0; this.failedProfile=profile; logError("CharacterSelectionPreview","Character preview unavailable",String(error));
    }
  }
  private update() {
    if (this.loading && Date.now()-this.stageAttemptAt>30000) {
      this.status("unavailable");
      // A load may still be underway. Wait for its actual completion before
      // admitting a selection or writing another save.
    }
    if (this.loading || !this.loaded) return;
    if (this.requestId!==this.stagedId || this.pendingClose || this.completion || state.__thornswoodChoiceHeld!==true) {
      try { this.sp.setCharacterPortraitCamera(null); } catch (e) { logError("CharacterSelectionPreview","Cannot restore camera",String(e)); }
      try { this.sp.Game.getPlayer()?.setAlpha(1,false); } catch (e) { logError("CharacterSelectionPreview","Cannot restore player alpha",String(e)); }
      this.loaded=false; this.stagedId=0; this.look=undefined; this.outfit=undefined; this.pendingClose=false; delete state.__thornswoodSelectionBusy;
      const done=this.completion; this.completion=undefined;
      // Keep the stage flag until authoritative owner spawn has completed.
      // The front must not take the local synthetic save for a live world.
      if(done)done();
      return;
    }
    const player=this.sp.Game.getPlayer();
    if(!player?.is3DLoaded() || player.getWorldSpace()?.getFormID()!==this.stageWorld || this.sp.Ui.isMenuOpen("Loading Menu")) {
      if(Date.now()-this.stageAttemptAt>30000){this.status("unavailable");this.failedProfile=this.requestId;this.requestId=0;}
      return;
    }
    try {
      if (!this.appliedAt && this.look) {
        const a=this.look;
        if(this.sp.Game.getFormEx(a.raceId)?.getType()!==FormType.Race ||
            a.headpartIds.some(id=>this.sp.Game.getFormEx(id)?.getType()!==FormType.HeadPart)) throw Error("saved preview form changed");
        applyAppearanceToPlayer(a); this.appliedAt=Date.now(); return;
      }
      if(Date.now()-this.appliedAt<500)return;
      if(this.outfit && this.outfit.inv.entries.some(e=>this.sp.Game.getFormEx(e.baseId)===null)) throw Error("saved outfit is missing");
      const camera=this.sp.setCharacterPortraitCamera(Math.PI);
      if(camera==="live")this.status("ready");
      else if(Date.now()-this.appliedAt>5000){this.status("unavailable");this.failedProfile=this.requestId;this.requestId=0;}
    } catch(error) { this.status("unavailable"); this.failedProfile=this.requestId; this.requestId=0; logError("CharacterSelectionPreview","Character preview frame",String(error)); }
  }
}