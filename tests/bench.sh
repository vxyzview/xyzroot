#!/usr/bin/env bash
# Benchmark xyzroot against native, chroot, proot and tawcroot.
#
# Usage: tests/bench.sh <path to xyzroot> [runs]
#
# Environment:
#   TAWCROOT=path   tawcroot binary to compare with (optional)
#   PROOT=path      proot binary (default: proot from PATH, optional)
#   BUSYBOX=path   static busybox (default: /usr/bin/busybox or /bin/busybox)
#   RUNS=n           number of repetitions per engine (default: 5)
#
# Workloads (all run the same static busybox inside the rootfs):
#   startup    /bin/true
#   syscalls   sh loop with 5000 arithmetic iterations (no path lookups)
#   paths      sh loop running `cat /etc/hostname` 200 times
#   redirects  sh loop opening /etc/hostname by redirection 1000 times
#   find       `find /etc/tree -type f` 10 times over a 40-file tree
#   probe      compiled tests/fixtures/benchprobe (900x stat/open/readlink)
#
# Reported values are median wall-clock milliseconds per run over RUNS
# interleaved repetitions.
#
# Note: chroot is run through sudo when the benchmark is not root, so its
# startup number includes sudo's own overhead.
set -u

ENGINE=${1:?usage: bench.sh <xyzroot binary> [runs]}
RUNS=${2:-${RUNS:-5}}
ENGINE=$(cd "$(dirname "$ENGINE")" && pwd)/$(basename "$ENGINE")

BUSYBOX=${BUSYBOX:-}
if [ -z "$BUSYBOX" ]; then
	for c in /usr/bin/busybox /bin/busybox; do
		[ -x "$c" ] && BUSYBOX=$c && break
	done
fi
[ -n "$BUSYBOX" ] || { echo "bench.sh: set BUSYBOX=..." >&2; exit 2; }
echo "bench.sh: arch=$(uname -m) runs=$RUNS" >&2

PROOT=${PROOT:-$(command -v proot || true)}
TAWCROOT=${TAWCROOT:-}

WORK=$(mktemp -d "${TMPDIR:-/tmp}/xyzroot-bench.XXXXXX")
ROOT="$WORK/rootfs"
mkdir -p "$ROOT/bin" "$ROOT/etc" "$ROOT/tmp"
chmod 1777 "$ROOT/tmp"
cp "$BUSYBOX" "$ROOT/bin/busybox"
chmod 755 "$ROOT/bin/busybox"
for a in sh cat true find; do ln -sf busybox "$ROOT/bin/$a"; done
printf 'xyzroot-benchmark\n' > "$ROOT/etc/hostname"
ln -sf /etc/hostname "$ROOT/linkabs"
CC=${CC:-clang}
BENCH_CFLAGS=${BENCH_CFLAGS:-}
if ! command -v "$CC" >/dev/null 2>&1; then
	echo "bench.sh: compiler '$CC' not found; cannot build benchprobe" >&2
	exit 2
fi
# shellcheck disable=SC2086
if ! "$CC" $BENCH_CFLAGS -static -O2 -Wall -Wextra -Werror -Wdeprecated-declarations \
     -o "$ROOT/bin/benchprobe" \
     "$(cd "$(dirname "$0")" && pwd)/fixtures/benchprobe.c"; then
	echo "bench.sh: failed to build static benchprobe with $CC" >&2
	exit 2
fi
mkdir -p "$ROOT/etc/tree/a/b" "$ROOT/etc/tree/c/d"
for i in $(seq 1 40); do
	case $((i % 4)) in
	0) d="$ROOT/etc/tree/a/b" ;;
	1) d="$ROOT/etc/tree/a" ;;
	2) d="$ROOT/etc/tree/c/d" ;;
	*) d="$ROOT/etc/tree/c" ;;
	esac
	printf 'xyzroot benchmark file %s\n' "$i" > "$d/f$i"
done
trap 'rm -rf "$WORK"' EXIT

# Find a proot invocation that works on this kernel.  Some proot builds/kernels
# need PROOT_NO_SECCOMP=1; some very old proot versions fail with -0.
PROOT_CMD=()
if [ -n "$PROOT" ]; then
	for mode in default no-seccomp no-seccomp-no-rootid no-rootid; do
		case "$mode" in
		default)
			candidate=("$PROOT" -0 -r "$ROOT" -w /)
			;;
		no-seccomp)
			candidate=(env PROOT_NO_SECCOMP=1 "$PROOT" -0 -r "$ROOT" -w /)
			;;
		no-seccomp-no-rootid)
			candidate=(env PROOT_NO_SECCOMP=1 "$PROOT" -r "$ROOT" -w /)
			;;
		no-rootid)
			candidate=("$PROOT" -r "$ROOT" -w /)
			;;
		esac
		if "${candidate[@]}" /bin/true >/dev/null 2>&1; then
			PROOT_CMD=("${candidate[@]}")
			echo "bench.sh: proot invocation: $mode" >&2
			break
		fi
	done
	if [ ${#PROOT_CMD[@]} -eq 0 ]; then
		echo "bench.sh: proot failed all probe invocations; skipping proot" >&2
		"$PROOT" -0 -r "$ROOT" -w / /bin/true 2>&1 | sed 's/^/bench.sh: proot: /' >&2 || true
		PROOT=""
	fi
fi

time_ms() { # command...
	local t0 t1 rc
	t0=$(date +%s%N)
	"$@" >/dev/null 2>"$WORK/err"
	rc=$?
	t1=$(date +%s%N)
	if [ $rc -ne 0 ]; then
		echo "bench.sh: command failed (rc=$rc): $*" >&2
		sed 's/^/    /' "$WORK/err" >&2 || true
		return 1
	fi
	echo $(( (t1 - t0) / 1000000 ))
}

SYSCALL_SCRIPT='i=0; while [ $i -lt 5000 ]; do i=$((i+1)); done'
PATH_SCRIPT='i=0; while [ $i -lt 200 ]; do cat /etc/hostname > /tmp/out; i=$((i+1)); done'
NATIVE_PATH_SCRIPT="i=0; while [ \$i -lt 200 ]; do cat '$ROOT/etc/hostname' > '$ROOT/tmp/out'; i=\$((i+1)); done"
REDIR_SCRIPT='i=0; while [ $i -lt 1000 ]; do : < /etc/hostname; i=$((i+1)); done'
NATIVE_REDIR_SCRIPT="i=0; while [ \$i -lt 1000 ]; do : < '$ROOT/etc/hostname'; i=\$((i+1)); done"
FIND_SCRIPT='i=0; while [ $i -lt 10 ]; do find /etc/tree -type f > /tmp/out; i=$((i+1)); done'
NATIVE_FIND_SCRIPT="i=0; while [ \$i -lt 10 ]; do find '$ROOT/etc/tree' -type f > '$ROOT/tmp/out'; i=\$((i+1)); done"

CHROOT_PREFIX=()
CHROOT_OK=0
if [ "$(id -u)" -eq 0 ]; then
	CHROOT_PREFIX=()
	CHROOT_OK=1
elif command -v sudo >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
	CHROOT_PREFIX=(sudo -n)
	CHROOT_OK=1
fi

run_engine() { # engine workload
	local eng=$1 wl=$2
	local -a cmd
	case "$eng" in
	native)
		case "$wl" in
		startup) "$ROOT/bin/busybox" true ;;
		syscalls)
			env "PATH=$ROOT/bin:$PATH" "$ROOT/bin/busybox" sh -c "$SYSCALL_SCRIPT"
			;;
		paths)
			env "PATH=$ROOT/bin:$PATH" "$ROOT/bin/busybox" sh -c "$NATIVE_PATH_SCRIPT"
			;;
		redirects)
			env "PATH=$ROOT/bin:$PATH" "$ROOT/bin/busybox" sh -c "$NATIVE_REDIR_SCRIPT"
			;;
		find)
			env "PATH=$ROOT/bin:$PATH" "$ROOT/bin/busybox" sh -c "$NATIVE_FIND_SCRIPT"
			;;
		probe) "$ROOT/bin/benchprobe" "$ROOT" ;;
		esac
		return
		;;
	chroot) cmd=("${CHROOT_PREFIX[@]}" chroot "$ROOT") ;;
	proot) cmd=("${PROOT_CMD[@]}") ;;
	tawcroot) cmd=("$TAWCROOT" -r "$ROOT" --) ;;
	xyzroot) cmd=("$ENGINE" -r "$ROOT" --) ;;
	*) echo "bench.sh: unknown engine $eng" >&2; return 1 ;;
	esac
	case "$wl" in
	startup) "${cmd[@]}" /bin/true ;;
	syscalls) "${cmd[@]}" /bin/sh -c "$SYSCALL_SCRIPT" ;;
	paths) "${cmd[@]}" /bin/sh -c "$PATH_SCRIPT" ;;
	redirects) "${cmd[@]}" /bin/sh -c "$REDIR_SCRIPT" ;;
	find) "${cmd[@]}" /bin/sh -c "$FIND_SCRIPT" ;;
	probe) "${cmd[@]}" /bin/benchprobe ;;
	*) echo "bench.sh: unknown workload $wl" >&2; return 1 ;;
	esac
}

engines=(native)
[ "$CHROOT_OK" = 1 ] && engines+=(chroot)
[ -n "$PROOT" ] && [ ${#PROOT_CMD[@]} -gt 0 ] && engines+=(proot)
[ -n "$TAWCROOT" ] && engines+=(tawcroot)
engines+=(xyzroot)

engine_label() {
	case "$1" in
	native) echo "native" ;;
	chroot) echo "chroot" ;;
	proot) echo "proot" ;;
	tawcroot) echo "tawcroot" ;;
	xyzroot) echo "xyzroot" ;;
	esac
}

BENCH_FAILURES=0

run_workload() { # workload label
	local wl=$1 desc=$2
	echo
	echo "== $wl: $desc ($RUNS runs interleaved, median ms/run, ratio vs native)"
	rm -f "$WORK"/t.* "$WORK"/failed.* "$WORK"/sorted.*
	for eng in "${engines[@]}"; do
		: > "$WORK/t.$eng"
	done
	for _ in $(seq "$RUNS"); do
		for eng in "${engines[@]}"; do
			[ -e "$WORK/failed.$eng" ] && continue
			local t
			if t=$(time_ms run_engine "$eng" "$wl"); then
				echo "$t" >> "$WORK/t.$eng"
			else
				touch "$WORK/failed.$eng"
			fi
		done
	done
	local base=0
	for eng in "${engines[@]}"; do
		if [ -e "$WORK/failed.$eng" ]; then
			echo "$(engine_label "$eng"): FAILED"
			BENCH_FAILURES=$((BENCH_FAILURES + 1))
			continue
		fi
		sort -n "$WORK/t.$eng" > "$WORK/sorted.$eng"
		local median min max mean
		read -r median min max mean < <(awk '
			{ a[NR] = $1; sum += $1 }
			END {
				if (NR == 0) exit 1
				if (NR % 2) med = a[(NR + 1) / 2]
				else med = (a[NR / 2] + a[NR / 2 + 1]) / 2
				printf "%.2f %d %d %.2f", med, a[1], a[NR], sum / NR
			}' "$WORK/sorted.$eng")
		if [ "$base" = 0 ]; then
			base=$median
		fi
		local ratio
		ratio=$(awk -v e="$median" -v n="$base" 'BEGIN { if (n < 1) n = 1; printf "%.2f", e / n }')
		printf '%-20s %8s ms/run  x%-6s (min %d, max %d, mean %s)\n' \
			"$(engine_label "$eng")" "$median" "$ratio" "$min" "$max" "$mean"
	done
}

if [ -z "$PROOT" ]; then
	echo "bench.sh: proot not found; skipping proot" >&2
fi
if [ -z "$TAWCROOT" ]; then
	echo "bench.sh: TAWCROOT not set; skipping tawcroot" >&2
fi
if [ "$CHROOT_OK" != 1 ]; then
	echo "bench.sh: no root/sudo; skipping chroot" >&2
fi

run_workload startup "exec /bin/true"
run_workload syscalls "shell loop, 5000 iterations"
run_workload paths "200x cat /etc/hostname"
run_workload redirects "1000x shell redirection open /etc/hostname"
run_workload find "10x find /etc/tree -type f (40 files)"
run_workload probe "compiled benchprobe: 900x stat/open/readlink"

if [ "$BENCH_FAILURES" -ne 0 ]; then
	echo
	echo "bench.sh: $BENCH_FAILURES engine/workload combination(s) failed" >&2
	exit 1
fi
