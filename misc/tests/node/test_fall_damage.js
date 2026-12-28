'use strict';
// Thornswood #8899. Exercise both 1.6.1170 application sites and the same
// measurement and handoff the game uses. No Skyrim process or files needed.
const assert = require('node:assert/strict');
const cp = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const root = path.join(__dirname, '../../../skyrim-platform/src');
const platform = path.join(root, 'platform_se/skyrim_platform');
const read = name => fs.readFileSync(path.join(platform, name), 'utf8');
const fixture = String.raw`
#include "FallDamage.h"
#include <cassert>
#include <limits>
using namespace FallDamage;

int main()
{
  // Recorded 1.6.1170 instructions, including the negative displacements.
  constexpr uintptr_t target = 0x666d20;
  static_assert(kDamage == 37335 && kMoveFinish == 37998 && kRagdoll == 37336);
  unsigned char move[] = { 0xe8, 0x54, 0x76, 0xfc, 0xff };
  unsigned char ragdoll[] = { 0xe9, 0xd8, 0xfd, 0xff, 0xff };
  auto sites = [&]() {
    return Matches(move, 0x69f600 + kMoveOffset, ragdoll, 0x666ef0 + kRagdollOffset, target);
  };
  assert(sites());
  for (auto* code : { move, ragdoll }) {
    for (int i = 0; i < 5; ++i) {
      code[i] ^= 1;
      assert(!sites());
      code[i] ^= 1;
    }
  }

  Queue queue;
  int calls = 0, reads = 0;
  auto apply = [&](bool player, float before, float after, float maximum,
                   bool dead, bool result, bool reload = false) {
    const int old = calls;
    auto measure = [&]() { ++reads; return calls == old ? before : after; };
    auto original = [&]() {
      ++calls;
      if (reload) queue.Clear();
      return result;
    };
    const auto got = queue.Apply(player, [&]() { return maximum; }, measure,
                                 [&]() { return dead; }, original);
    assert(calls == old + 1 && got == result);
  };
  int sent = 0;
  auto drain = [&]() { queue.Send([&](const Loss&) { ++sent; }); };
  apply(false, 100, 1, 100, false, false);
  assert(reads == 0);
  apply(true, 100, 100, 100, false, true);
  apply(true, 70, 80, 100, false, true);
  apply(true, 90, 0, 0, false, true);
  constexpr auto bad = std::numeric_limits<float>::quiet_NaN();
  apply(true, bad, 0, 100, false, false);
  apply(true, 90, bad, 100, false, true);
  apply(true, 90, 0, std::numeric_limits<float>::infinity(), false, false);
  drain();
  assert(sent == 0);
  // Clamp overfull pre-hit health, below-zero health and death separately.
  // Report each fall, without applying the server's threshold or adding them.
  apply(true, 130, 90, 120, false, true);
  apply(true, 90, 60, 120, false, false);
  apply(true, 60, 16, 120, true, true);
  apply(true, 120, -5, 120, false, true);
  queue.Send([&](const Loss& loss) {
    const float before[] = { 120, 90, 60, 120 };
    const float after[] = { 90, 60, 0, 0 };
    assert(sent < 4 && loss.maximum == 120);
    assert(loss.before == before[sent] && loss.after == after[sent]);
    ++sent;
  });
  drain();
  assert(sent == 4);
  apply(true, 100, 45, 100, false, true);
  queue.Clear();
  apply(true, 100, 45, 100, false, true, true);
  drain();
  assert(sent == 4);
  apply(true, 100, 45, 100, false, true);
  apply(true, 45, 30, 100, false, true);
  queue.Send([&](const Loss&) { ++sent; queue.Clear(); });
  assert(sent == 5);
}
`;
const dir = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'tw-fall-'));
try {
  fs.writeFileSync(path.join(dir, 'fall.cpp'), fixture);
  const { command, env } = require('./cxx').compiler();
  const include = path.join(root, 'platform_lib');
  const win = process.platform === 'win32';
  const exe = path.join(dir, win ? 'fall.exe' : 'fall');
  const args = win ? ['/nologo', '/EHsc', '/std:c++17', '/I' + include, 'fall.cpp']
    : ['-std=c++17', '-Wall', '-Wextra', '-pthread', '-I' + include, 'fall.cpp', '-o', exe];
  const options = { env, cwd: dir, windowsHide: true, stdio: 'inherit' };
  cp.execFileSync(command, args, options);
  cp.execFileSync(exe, [], options);
} finally {
  fs.rmSync(dir, { recursive: true, force: true });
}
const hook = read('FallDamageHook.cpp');
assert.match(hook, /REL::Version\(1, 6, 1170, 0\)[\s\S]*!.*Matches\([\s\S]*write_call<5>\(move, &Apply\)[\s\S]*write_branch<5>\(ragdoll, &Apply\)/);
assert.match(hook, /GetFormID\(\) == 0x14[\s\S]*RE::PlayerCharacter::GetSingleton\(\)/);
assert.match(hook, /GetPermanentActorValue\([\s\S]*GetActorValueModifier\([\s\S]*kTemporary/);
assert.match(hook, /EventsApi::SendEvent\("fallDamage"/);
assert.match(read('Hooks.cpp'), /FallDamageHook::Install\(\)/);
assert.match(read('EventManager.cpp'), /EmplaceEvent\("fallDamage"\)/);
const sp = read('SkyrimPlatform.cpp');
assert.match(sp, /FallDamageHook::Send\(env\);\s*EventsApi::SendEvent\("update"/);
assert.match(sp, /FallDamageHook::Clear\(\)/);
for (const event of ['kNewGame', 'kPreLoadGame', 'kPostLoadGame']) {
  assert.match(read('EventHandler.cpp'), new RegExp(event + ':\\s*FallDamageHook::Clear\\(\\)'));
}
for (const file of ['Definitions.txt', 'skyrimPlatform.ts']) {
  const text = read('../codegen/convert-files/' + file);
  assert.match(text, /interface FallDamageEvent\s*\{\s*before: number\s*after: number\s*maximum: number/);
  assert.match(text, /on\(eventName: 'fallDamage', callback: \(event: FallDamageEvent\)/);
}
console.log('Passed both fall sites, health measurements, queue and event wiring.');
