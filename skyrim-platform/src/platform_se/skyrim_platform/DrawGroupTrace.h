#pragma once

namespace DrawGroupTrace {
// Thornswood #8967: names what fills the game's 512 draw groups in a pass.
// See platform_lib/DrawGroupCount.h. Called in SKSEPlugin_Load; changes
// nothing in the game.
bool Install();
}
