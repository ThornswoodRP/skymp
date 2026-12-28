import { Actor, Game, Spell } from "skyrimPlatform";

// TG05KarliahInvisibilitySpell: Skyrim's own ability of being invisible,
// which draws whoever has it as the shimmer the spell does.
const kInvisibleAbility = 0xd61e3;

// Three metres, in the game's units: nearer, an invisible person is a
// shimmer, and further off nothing.
export const kShimmerWithin = 210;

// THORNSWOOD (Thornswood #10550). The server says who is invisible
// (isInvisible; SpellHolds on the server). A spell's or a potion's own effect
// changes no look in this game (InvisibilityLeftToServer in skyrim-platform).
export const setShimmer = (actor: Actor, on: boolean): void => {
  const ability = Spell.from(Game.getFormEx(kInvisibleAbility));
  if (!ability) {
    return;
  }
  if (on) {
    actor.addSpell(ability, false);
  } else {
    actor.removeSpell(ability);
  }
};
