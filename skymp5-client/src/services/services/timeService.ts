import { ClientListener, CombinedController, Sp } from "./clientListener";
import { ConnectionMessage } from "../events/connectionMessage";
import { GameClockMessage } from "../messages/gameClockMessage";

// Thornswood #8043: the world is 4E 205 in 2026, after Skyrim's Civil War and
// the Dragon Crisis. Each real year advances the Fourth Era by one year.
const FOURTH_ERA_YEAR_IN_2026 = 205;

export function gameYearOf(date: Date) {
    return date.getUTCFullYear() - 2026 + FOURTH_ERA_YEAR_IN_2026;
}

// Thornswood #4661: the day of the week. SkyrimSE.exe takes it from the
// Calendar's whole days, modulo 7, Sundas first (GetDayOfWeek, Address
// Library id 36306), and Calendar::Update (id 36291) writes GameDaysPassed
// from those whole days and the hour every frame. The whole days come from
// the save the world was loaded from and grow only when that one game's own
// hour runs past midnight, so two people saw different days of the week.
// Counted here from the Sundas of 28 December 2025, on the same clock as the
// date, so every day is the real day of the week, Sundas on a Sunday, and the
// same for everybody on that clock.
const FIRST_SUNDAS_MS = Date.UTC(2025, 11, 28);
const MS_PER_DAY = 24 * 60 * 60 * 1000;

export function wholeDaysOf(date: Date) {
    return Math.floor((date.getTime() - FIRST_SUNDAS_MS) / MS_PER_DAY);
}

// Thornswood #9083: a clock that only counts on, whatever the PC clock says
// or is changed to while the game runs.
function monotonicMs() {
    const performance = (globalThis as { performance?: { now?: () => number } }).performance;
    return performance && typeof performance.now === "function" ? performance.now() : Date.now();
}

export class TimeService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        controller.on("update", () => this.onUpdate());
        controller.emitter.on("gameClockMessage", (e) => this.onGameClockMessage(e));
    }

    // THORNSWOOD PATCH (Thornswood #9083). The hour came from Date.now(), the
    // person's own PC clock, so a PC whose clock was wrong showed a different
    // hour than everybody else and than the server's GameClock. The server
    // sends its clock as the game connects (GameClockMessage), and the hour is
    // that clock plus the time elapsed since, counted on a clock that only
    // counts on. Until it arrives there is no hour to give.
    public getTime() {
        if (!this.serverClock) {
            return null;
        }

        const hoursOffsetSetting = this.sp.settings["skymp5-client"]["hoursOffset"];
        const hoursOffset = typeof hoursOffsetSetting === "number" ? hoursOffsetSetting : 0;
        const hoursOffsetMs = hoursOffset * 60 * 60 * 1000;

        const elapsedMs = monotonicMs() - this.serverClock.receivedAtMs;
        const d = new Date(this.serverClock.unixMs + elapsedMs * this.serverClock.rate + hoursOffsetMs);

        let newGameHourValue = 0;
        newGameHourValue += d.getUTCHours();
        newGameHourValue += d.getUTCMinutes() / 60;
        newGameHourValue += d.getUTCSeconds() / 60 / 60;
        newGameHourValue += d.getUTCMilliseconds() / 60 / 60 / 1000;
        return { newGameHourValue, date: d };
    }

    private onGameClockMessage(event: ConnectionMessage<GameClockMessage>) {
        const { unixMs, rate = 1 } = event.message;
        if (!Number.isSafeInteger(unixMs) || unixMs < 0 || !Number.isInteger(rate) || rate < 1 || rate > 60) return;
        this.serverClock = { unixMs, rate, receivedAtMs: monotonicMs() };
    }

    private serverClock: { unixMs: number, rate: number, receivedAtMs: number } | null = null;

    private every2seconds() {
        const gameHourId = 0x38;
        const gameMonthId = 0x36;
        const gameDayId = 0x37;
        const gameYearId = 0x35;
        const gameDaysPassedId = 0x39;
        const timeScaleId = 0x3a;

        const gameHour = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(gameHourId));
        const gameDay = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(gameDayId));
        const gameMonth = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(gameMonthId));
        const gameYear = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(gameYearId));
        const gameDaysPassed = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(gameDaysPassedId));
        const timeScale = this.sp.GlobalVariable.from(this.sp.Game.getFormEx(timeScaleId));

        if (!gameHour || !gameDay || !gameMonth || !gameYear || !gameDaysPassed || !timeScale) {
            return;
        }

        const time = this.getTime();
        if (!time) {
            return;
        }
        const { newGameHourValue, date } = time;

        const diff = Math.abs(gameHour.getValue() - newGameHourValue);

        if (diff >= 1 / 60) {
            gameHour.setValue(newGameHourValue);
        }

        // A matching hour can still belong to an old saved date (#4661).
        if (gameDay.getValue() !== date.getUTCDate()) {
            gameDay.setValue(date.getUTCDate());
        }
        if (gameMonth.getValue() !== date.getUTCMonth()) {
            gameMonth.setValue(date.getUTCMonth());
        }
        if (gameYear.getValue() !== gameYearOf(date)) {
            gameYear.setValue(gameYearOf(date));
        }

        // The whole part of GameDaysPassed is the Calendar's whole days as of
        // the last frame. They are set on the Calendar, after the hour, since
        // a write of the global alone is gone the next frame (#4661).
        const wholeDays = wholeDaysOf(date);
        if (Math.floor(gameDaysPassed.getValue()) !== wholeDays) {
            this.sp.setCalendarDaysPassed(wholeDays);
        }

        timeScale.setValue((gameHour.getValue() > newGameHourValue ? 0.6 : 1.2) * (this.serverClock?.rate || 1));
    }

    private onUpdate() {
        if (Date.now() - this.lastTimeUpd <= 2000) {
          return;
        }
        this.lastTimeUpd = Date.now();
        this.every2seconds();
    }

    private lastTimeUpd = 0;
}
