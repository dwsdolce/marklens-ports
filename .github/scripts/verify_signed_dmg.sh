#!/usr/bin/env bash
#
# Check that a disk image is signed, notarised and stapled, and that the
# application inside it is too.
#
#   .github/scripts/verify_signed_dmg.sh <port> <team-id> [helper-check]
#
# build_mac reports success for an unsigned build as readily as a signed one -
# signing is opt-in, by design, so that anyone who is not the maintainer can
# build. That makes "the build passed" worth nothing as evidence here, and
# this is what turns it into evidence.
#
# Stapling is the part worth insisting on. A notarised image that was never
# stapled still opens on a machine that can reach Apple, and refuses on one
# that cannot - so the failure shows up for someone else, offline, long after
# the release.
set -euo pipefail

port="${1:?usage: verify_signed_dmg.sh <port> <team-id> [helper-check]}"
# A literal, passed in by the workflow, exactly as guitar_tap and sheaf spell
# it. Deliberately not read back out of the certificate that just signed the
# image: that comparison is circular and would pass just as happily if the
# wrong certificate had been loaded. A team id is not a secret - it is in
# every signed binary - so there is nothing to protect by hiding it.
want_team="${2:?usage: verify_signed_dmg.sh <port> <team-id> [helper-check]}"
helper_check="${3:-}"

dmg=$(ls "$port"/*.dmg 2>/dev/null | head -1)
[ -n "$dmg" ] || { echo "No .dmg in $port"; exit 1; }
echo "Checking $dmg"

# The ticket is stapled to the image, so this needs no network.
xcrun stapler validate "$dmg"

# Gatekeeper's own answer, for the image and then for what is in it.
spctl -a -t open --context context:primary-signature -vv "$dmg"

if ! codesign -dvv "$dmg" 2>&1 | grep -q "TeamIdentifier=$want_team"; then
    echo "Not signed by team $want_team:"
    codesign -dvv "$dmg" 2>&1 | grep -i "team\|authority" || true
    exit 1
fi
echo "Signed by $want_team"

mount=$(hdiutil attach -nobrowse -readonly "$dmg" | awk -F'\t' '/\/Volumes\// { print $NF; exit }')
trap 'hdiutil detach "$mount" >/dev/null 2>&1 || true' EXIT

app=$(ls -d "$mount"/*.app 2>/dev/null | head -1)
[ -n "$app" ] || { echo "No .app inside $dmg"; exit 1; }
echo "Checking $(basename "$app")"

spctl -a -t exec -vv "$app"
# --deep because the bundle carries its own Qt and, for the Qt ports, a
# QtWebEngineProcess helper of its own: a signature that stops at the outer
# bundle would miss exactly the pieces this project has had trouble with.
codesign --verify --deep --strict --verbose=2 "$app"

# The Qt ports only. macdeployqt does not apply the hardened runtime, and the
# WebEngine helper needs entitlements of its own that --deep would not give
# it, so build_mac re-signs the bundle inside out. Both halves of that have
# failed here before, and notarisation reported it as "the signature of the
# binary is invalid", which says nothing about where to look. This is the
# check that would have named it.
if [ "$helper_check" = "webengine" ]; then
    helper=$(find "$app" -name QtWebEngineProcess -type f | head -1)
    [ -n "$helper" ] || { echo "No QtWebEngineProcess in the bundle"; exit 1; }
    echo "Checking $(basename "$helper")"

    codesign -dvv "$helper" 2>&1 | grep -q "flags=.*runtime" || {
        echo "The WebEngine helper is not hardened:"
        codesign -dvv "$helper" 2>&1 | grep -i "flags" || true
        exit 1
    }
    codesign -d --entitlements - "$helper" 2>/dev/null \
      | grep -q "com.apple.security.cs.allow-jit" || {
        echo "The WebEngine helper has no allow-jit entitlement; Chromium"
        echo "needs it, and a hardened process without it dies on first use."
        exit 1
    }
    echo "Helper is hardened and entitled."
fi

echo "PASS: signed, notarised and stapled."
