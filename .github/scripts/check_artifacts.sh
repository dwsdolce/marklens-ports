#!/usr/bin/env bash
#
# Assert that a packaging build produced something, and say what.
#
#   .github/scripts/check_artifacts.sh <port>
#
# upload-artifact's if-no-files-found: error would also catch an empty build,
# but it reports a glob that matched nothing rather than a build that produced
# nothing, and it reports it after the fact. This fails at the step that was
# supposed to make the file, and prints the whole of what did appear - which is
# the useful thing when a build half-succeeds and writes one format of three.
#
# Locations come from packaging/README.md's "What comes out": Windows
# installers in <port>/installer/, AppImages and Linux packages in
# <port>/dist/, disk images in <port>/.
set -uo pipefail

port="${1:?usage: check_artifacts.sh <port>}"

found=0
echo "Artifacts for the $port port:"
for pattern in "$port/installer"/*.exe \
               "$port/dist"/*.AppImage "$port/dist"/*.deb "$port/dist"/*.rpm \
               "$port"/*.dmg "$port"/*.pkg; do
    # An unmatched glob stays literal, so test the path rather than the string.
    [ -e "$pattern" ] || continue
    size=$(du -h "$pattern" | cut -f1)
    echo "  $size  $pattern"
    found=$((found + 1))
done

if [ "$found" -eq 0 ]; then
    echo
    echo "The build reported success and left nothing behind."
    echo "Looked in $port/installer, $port/dist and $port itself."
    echo "Contents, in case the name or the directory moved:"
    ls -la "$port" 2>/dev/null | head -30
    ls -la "$port/dist" "$port/installer" 2>/dev/null | head -30
    exit 1
fi

echo "$found artifact(s)."
