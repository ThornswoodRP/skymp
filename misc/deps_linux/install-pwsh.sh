#!/usr/bin/env bash
# PowerShell 7 for the Linux build image.
#
# The ctest list runs every misc/tests/node/test_*.js, and
# test_upstream_sync.js runs misc/thornswood/Sync-Upstream.ps1 under pwsh.
# No distro image this repository builds in carries PowerShell, so that test
# stopped on "spawnSync pwsh ENOENT" in the Linux build. This puts the same
# PowerShell the Thornswood repository pins (Bootstrap-VPS.ps1, 7.6.10) at
# /usr/bin/pwsh: Microsoft's own release tarball, which needs no distro
# package feed, held to the SHA-256 that release's hashes.sha256 lists.
# sha256sum -c stops the script on a mismatch. Run as root.

set -euo pipefail

PWSH_VERSION=7.6.10
PWSH_SHA256=e261cabc91c78a9afe8d1e5f24731ab0d38204735ab2ec94b0af55102652e10d

if command -v pwsh >/dev/null && [[ "$(pwsh -NoProfile -Command '$PSVersionTable.PSVersion.ToString()')" == "$PWSH_VERSION" ]]; then
  exit 0
fi

tarball="$(mktemp)"
trap 'rm -f "$tarball"' EXIT
curl -fsSL -o "$tarball" \
  "https://github.com/PowerShell/PowerShell/releases/download/v${PWSH_VERSION}/powershell-${PWSH_VERSION}-linux-x64.tar.gz"
echo "${PWSH_SHA256}  ${tarball}" | sha256sum -c -

dest="/opt/microsoft/powershell/${PWSH_VERSION}"
rm -rf "$dest"
mkdir -p "$dest"
tar -xzf "$tarball" -C "$dest"
chmod +x "$dest/pwsh"
ln -sf "$dest/pwsh" /usr/bin/pwsh
pwsh -NoProfile -Command '$PSVersionTable.PSVersion.ToString()'
