#!/usr/bin/env bash
# Run UnixBench natively and under xyzroot on the same UnixBench tree.
#
# Usage: tests/unixbench.sh <xyzroot binary> <UnixBench directory> [Run args...]
#
# The engine is run with rootfs "/" for this comparison.  Path translation is
# therefore the identity mapping, so the only difference from the native run
# is xyzroot's syscall interception overhead.  The UnixBench tree must already
# be buildable on the host (e.g. a checkout of kdlucas/byte-unixbench).
#
# Without Run args the default is a focused, short set:
#   -i 1 -c 1 dhry2reg pipe spawn execl fstime shell1
set -euo pipefail

if [ "$#" -lt 2 ]; then
	echo "usage: $0 <xyzroot binary> <UnixBench directory> [Run args...]" >&2
	exit 2
fi

ENGINE=$1
UB=$(cd "${2:?UnixBench directory}" && pwd)
shift 2
if [ ! -f "$UB/Run" ] || [ ! -f "$UB/Makefile" ]; then
	echo "unixbench: $UB does not contain Run and Makefile" >&2
	exit 2
fi
ENGINE=$(cd "$(dirname "$ENGINE")" && pwd)/$(basename "$ENGINE")
if [ ! -x "$ENGINE" ]; then
	echo "unixbench: $ENGINE is not executable" >&2
	exit 2
fi

if [ "$#" -eq 0 ]; then
	set -- -i 1 -c 1 dhry2reg pipe spawn execl fstime shell1
fi

WORK=$(mktemp -d "${TMPDIR:-/tmp}/xyzroot-unixbench.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
CACHE=${XYZROOT_CACHE_DIR:-$UB/.xyzroot-cache}
mkdir -p "$CACHE" "$WORK/native" "$WORK/xyzroot"

# Build once natively.  MAKE=true below prevents Run's preChecks from running
# make again inside the xyzroot process (it only exists to build pgms).
if ! make -s -C "$UB" check >/dev/null 2>&1; then
	make -s -C "$UB" all
fi

echo "== UnixBench native" >&2
(
	cd "$UB"
	MAKE=true UB_RESULTDIR="$WORK/native" ./Run "$@"
) | tee "$WORK/native.out"

echo "== UnixBench under xyzroot (rootfs /)" >&2
(
	cd "$UB"
	MAKE=true UB_RESULTDIR="$WORK/xyzroot" XYZROOT_CACHE_DIR="$CACHE" \
		"$ENGINE" -r / -b /proc:/proc -- /bin/sh -c \
		'cd "$1" && shift && exec ./Run "$@"' sh "$UB" "$@"
) | tee "$WORK/xyzroot.out"

if ! grep -q 'System Benchmarks Index Score' "$WORK/xyzroot.out"; then
	echo "unixbench: xyzroot run produced no index score" >&2
	exit 1
fi

echo
echo "== native summary" >&2
grep -E 'System Benchmarks Index Score|System Benchmarks Index Values' \
	-A30 "$WORK/native.out" || true
echo "== xyzroot summary" >&2
grep -E 'System Benchmarks Index Score|System Benchmarks Index Values' \
	-A30 "$WORK/xyzroot.out" || true
