#pragma once

/*
  THORNSWOOD PATCH. The server alone changes health, stamina and magicka for
  what a person drinks or eats (Thornswood #8410, Patrick's A on
  q-8410-who-applies, 7 Dec 2026).

  When a person drinks a potion or eats an ingredient, their own game runs
  its effects, and so does the server (EatItemEvent, MpActor::
  ApplyMagicEffect). The server takes any lower health, stamina or magicka
  the person's client reports (ActionListener::OnChangeValues crops only
  rises), so the game's copy of a harm landed as well as the server's: a
  timed one about a quarter more, an instant one twice when the client's
  report came first. ValueModifierEffectHook.cpp asks LeftToServer before
  the game changes a value for a Value Modifier effect, and does not change
  it when the answer is yes; the server's own change reaches the game in its
  value messages.

  Only the change of health, stamina or magicka the person makes to
  themselves with a potion (food too) or an ingredient is left to the
  server. Everything else of the item still runs in the game: its other
  values, its paralysis, its look. A Peak Value Modifier effect (Fortify
  Health) is another effect class whose own change the game keeps, so its
  maximum moves in the game as it does on the server.

  THORNSWOOD (Thornswood #10528). A weapon's enchantment is the server's too,
  whoever struck: it lands the fire, the frost and what is absorbed with the
  blow it worked out (WeaponMagic). In the struck person's game the copy of
  whoever struck them holds the same sword, so its enchantment landed there a
  second time, and in the striker's game what they absorbed came twice.
*/
namespace ConsumedValueEffects {
enum class Source
{
  Potion,     // an AlchemyItem: potions, poisons, food
  Ingredient, // an IngredientItem
  Weapon,     // the enchantment on a weapon, never a staff's
  Other       // a spell, an enchantment, a scroll, a shout
};

enum class Value
{
  Health,
  Stamina,
  Magicka,
  Other
};

inline bool LeftToServer(bool onThePerson, bool byThePerson, Source source,
                         Value value)
{
  if (!onThePerson || value == Value::Other) {
    return false;
  }
  return source == Source::Weapon || (byThePerson && source != Source::Other);
}
}
