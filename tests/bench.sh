#!/usr/bin/env bash
# Rough on-device benchmark for xyzroot.
#
# Usage: tests/bench.sh <path to xyzroot> [runs]
#
# Compares the same static busybox workload run natively and inside
# xyzroot.  Run it on the target device for representative numbers; inside
# another seccomp sandbox the engine falls back to nested compatibility
# mode and the numbers are not the production fast path.
set -u

ENGINE=${1:?usage: bench.sh <xyzroot binary> [runs]}
RUNS=${2:-5}
ENGINE=$(cd "$(dirname "$ENGINE")" && pwd)/$(basename "$ENGINE")

BUSYBOX=${BUSYBOX:-}
if [ -z "$BUSYBOX" ]; then
	for c in /usr/bin/busybox /bin/busybox; do
		[ -x "$c" ] && BUSYBOX=$c && break
	done
fi
[ -n "$BUSYBOX" ] || { echo "bench.sh: set BUSYBOX=..." >&2; exit 2; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/xyzroot-bench.XXXXXX")
ROOT="$WORK/rootfs"
mkdir -p "$ROOT/bin" "$ROOT/etc"
cp "$BUSYBOX" "$ROOT/bin/busybox"
chmod 755 "$ROOT/bin/busybox"
for a in sh cat true; do ln -sf busybox "$ROOT/bin/$a"; done
printf 'xyzroot-benchmark\n' > "$ROOT/etc/hostname"
trap 'rm -rf "$WORK"' EXIT

time_ms() { # command...
	local t0 t1
	t0=$(date +%s%N)
	"$@" >/dev/null 2>&1
	local rc=$?
	t1=$(date +%s%N)
	if [ $rc -ne 0 ]; then
		echo "FAILED($rc): $*" >&2
		return 1
	fi
	echo $(( (t1 - t0) / 1000000 ))
}

# Sum of RUNS measurements.
total_ms() {
	local sum=0 t
	for _ in $(seq "$RUNS"); do
		t=$(time_ms "$@") || return 1
		sum=$((sum + t))
	done
	echo "$sum"
}

report() { # engine_ms native_ms label
	local e=$1 n=$2
	if [ "$n" -le 0 ]; then n=1; fi
	local ratio
	ratio=$(awk -v e="$e" -v n="$n" 'BEGIN { printf "%.2f", e / n }')
	printf '%-24s xyzroot=%6d ms  native=%6d ms  ratio=x%s\n' \
		"$3" "$e" "$n" "$ratio"
}

PATH="$ROOT/bin:$PATH"
native_start=$(total_ms "$ROOT/bin/busybox" true)
php_start=$(total_ms "$ENGINE" -r "$ROOT" -- /bin/true)
report "$php_start" "$native_start" "startup ($RUNS runs)"

native_sys=$(total_ms "$ROOT/bin/busybox" sh -c \
	'i=0; while [ $i -lt 5000 ]; do i=$((i+1)); done')
php_sys=$(total_ms "$ENGINE" -r "$ROOT" -- /bin/sh -c \
	'i=0; while [ $i -lt 5000 ]; do i=$((i+1)); done')
report "$php_sys" "$native_sys" "shell loop ($RUNS runs)"

native_path=$(total_ms "$ROOT/bin/busybox" sh -c \
	"i=0; while [ \$i -lt 200 ]; do cat '$ROOT/etc/hostname' >/dev/null; i=\$((i+1)); done")
php_path=$(total_ms "$ENGINE" -r "$ROOT" -- /bin/sh -c \
	'i=0; while [ $i -lt 200 ]; do cat /etc/hostname >/dev/null; i=$((i+1)); done')
report "$php_path" "$native_path" "200 cat runs ($RUNS runs)"
