#pragma once

// THORNSWOOD PATCH (Thornswood #10550). Who is invisible is the server's
// answer: it ends as they strike, cast, touch something or speak, and
// everybody near sees the same. The game's own Invisibility effect hid only
// whoever cast it or drank it, in their own game, for its whole time. So a
// spell's and a potion's keep their name and their place in the list and
// change no look, and who is unseen comes from the server (isInvisible,
// invisible.ts in skymp5-client). An ability's stays the game's own: one of
// those draws the look.
namespace InvisibilityLeftToServer {
// Once the plugins are loaded and before anything is cast.
void Install();
}
