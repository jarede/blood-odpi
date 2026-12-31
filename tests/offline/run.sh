#!/bin/sh
# Runs tests/offline/offline_tests.blood against the real Blood sources and C shim,
# with ODPI-C calls faked by fake_odpi.c. Needs no database or Instant Client.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R "$root/src" "$root/csrc" "$root/vendor" "$work/"
cp "$root/tests/offline/fake_odpi.c" "$work/csrc/"
cp "$root/tests/offline/offline_tests.blood" "$work/src/"
sed 's|"csrc/blood_oracle.c"|"csrc/fake_odpi.c"|' "$root/package.blood" > "$work/package.blood"
cd "$work"
blood test "$@"
