#pragma once

// THORNSWOOD (Thornswood #10549). Clairvoyance points at the mark on the
// person's own map: platform_lib/GuideMarkPatch.h says why and what is
// written.
namespace GuideMark {
// Called synchronously in SKSEPlugin_Load, before any effect starts.
bool Install();
}
