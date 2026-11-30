#pragma once

// THORNSWOOD PATCH (Thornswood #7169). Gives ExtraTextDisplayData an
// IsNotEqual that compares the names somebody set, so the game keeps two
// items of one record with different names as two. See TextDisplayNames.h in
// platform_lib.
namespace ItemNameStackHook {
void Install();
}
