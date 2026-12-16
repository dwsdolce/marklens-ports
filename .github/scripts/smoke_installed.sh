#!/usr/bin/env bash
#
# Install the .deb and start what it installed.
#
#   .github/scripts/smoke_installed.sh <dist-dir> <binary-name>
#
# The point is the *installed* tree, not the built one. Packaging's own class
# of bug is the one where the source tree runs and the installed tree does not:
# a library that was never collected, or collected and then referred to by a
# path that only resolves next to the build. Both ports carry their own Qt, so
# starting /usr/bin/<name> is what proves that copy is complete and reachable.
#
# A start, not a render. Asserting that a document appears needs the page
# driven from the outside, which the GUI tests do by linking against the
# library - and an installed application has no such seam. So this catches
# "it cannot start", which is the loud half, and packaging/README.md still
# records the quiet half by hand.
set -euo pipefail

dist="${1:?usage: smoke_installed.sh <dist-dir> <binary-name>}"
binary="${2:?usage: smoke_installed.sh <dist-dir> <binary-name>}"

deb=$(ls "$dist"/*.deb 2>/dev/null | head -1)
if [ -z "$deb" ]; then
    echo "No .deb in $dist"
    exit 1
fi

echo "Installing $deb"
sudo dpkg -i "$deb" || { sudo apt-get install -f -y; sudo dpkg -i "$deb"; }

command -v "$binary" >/dev/null || {
    echo "$binary is not on PATH after installing the package"
    exit 1
}
echo "Installed: $(command -v "$binary")"

# A document to open, so the run exercises rendering rather than the empty
# state - even though nothing here reads the result.
doc=$(mktemp -d)/smoke.md
printf '# Installed\n\nText, `code`, and a [link](other.md).\n' > "$doc"

# A real display under xvfb, not the offscreen platform the test suite uses.
# Deliberately: a deploy tool copies the plugins the application references,
# and the macOS bundle proves the point - it reports "Available platform
# plugins are: cocoa" and refuses to start offscreen at all. Asking for a
# plugin that packaging had no reason to include would fail the package for
# something nobody ships. xvfb exercises the plugin a user actually gets.
export QTWEBENGINE_CHROMIUM_FLAGS="--disable-gpu --no-sandbox"
export QTWEBENGINE_DISABLE_SANDBOX=1
# Never the real one: the app records every document it opens.
export MARKLENS_SETTINGS="$(mktemp -d)/settings.json"

log=$(mktemp)
xvfb-run -a "$binary" "$doc" > "$log" 2>&1 &
pid=$!

# Long enough for a failure to resolve libraries to have happened - that kind
# of exit is immediate - without waiting on anything slower.
sleep 12

if kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    echo "PASS: $binary was still running after 12s"
    exit 0
fi

wait "$pid" 2>/dev/null || status=$?
echo "FAIL: $binary exited early (status ${status:-0})"
echo "--- output ---"
cat "$log"
exit 1
