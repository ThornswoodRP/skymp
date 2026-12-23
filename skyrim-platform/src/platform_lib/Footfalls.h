#pragma once

// Whether a footfall is heard and seen (Thornswood #9533). Read from
// SkyrimSE.exe 1.6.1170: an animation's foot event goes to
// BGSFootstepManager, whose first listener, BGSImpactManager (Address Library
// id 36209), plays the step's sound and dust from the body's shoes and the
// ground under it. It never asks whether the body can be seen, so a body
// Actor.SetAlpha took out of sight kept its footsteps, and so did one flying
// with collisions off, whose feet touch nothing.
//
// Papyrus Actor.SetAlpha (id 54746) keeps the alpha on the actor's
// MiddleHighProcessData (alphaMult): as given when it fades there, and with 2
// added when it is to be there at once. Actor::UpdateAlpha (id 38721) takes
// the 2 off again from anything above 1.5. It is 1 where no script set one.
//
// A potion or a spell of invisibility is not this. It raises the Invisibility
// actor value, which UpdateAlpha multiplies in on its own, and those people
// are heard walking as they always were.
//
// No game types here, so misc/tests/footfalls_test.cpp runs it without the
// game.
namespace Footfalls {

// The alpha a script gave the body, 0 to 1.
inline float ScriptAlpha(float alphaMult)
{
  return alphaMult > 1.5f ? alphaMult - 2.f : alphaMult;
}

// flying: the person's own body, with the game's collisions switched off.
inline bool AreSilent(float alphaMult, bool flying)
{
  return flying || ScriptAlpha(alphaMult) <= 0.f;
}
}
