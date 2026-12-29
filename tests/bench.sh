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
#   startup   /bin/true
#   syscalls  sh loop with 5000 arithmetic iterations (no path lookups)
#   paths      sh loop running `cat /etc/hostname` 200 times
#
# Reported values are total wall-clock milliseconds over RUNS repetitions.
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

PROOT=${PROOT:-$(command -v proot || true)}
TAWCROOT=${TAWCROOT:-}

WORK=$(mktemp -d "${TMPDIR:-/tmp}/xyzroot-bench.XXXXXX")
ROOT="$WORK/rootfs"
mkdir -p "$ROOT/bin" "$ROOT/etc" "$ROOT/tmp"
chmod 1777 "$ROOT/tmp"
cp "$BUSYBOX" "$ROOT/bin/busybox"
chmod 755 "$ROOT/bin/busybox"
for a in sh cat true; do ln -sf busybox "$ROOT/bin/$a"; done
printf 'xyzroot-benchmark\n' > "$ROOT/etc/hostname"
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

total_ms() { # command...
	local sum=0 t
	for _ in $(seq "$RUNS"); do
		t=$(time_ms "$@") || return 1
		sum=$((sum + t))
	done
	echo "$sum"
}

SYSCALL_SCRIPT='i=0; while [ $i -lt 5000 ]; do i=$((i+1)); done'
PATH_SCRIPT='i=0; while [ $i -lt 200 ]; do cat /etc/hostname > /tmp/out; i=$((i+1)); done'
NATIVE_PATH_SCRIPT="i=0; while [ \$i -lt 200 ]; do cat '$ROOT/etc/hostname' > '$ROOT/tmp/out'; i=\$((i+1)); done"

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
		syscalls) "$ROOT/bin/busybox" sh -c "$SYSCALL_SCRIPT" ;;
		paths) "$ROOT/bin/busybox" sh -c "$NATIVE_PATH_SCRIPT" ;;
		esac
		return
		;;
	chroot) cmd=("${CHROOT_PREFIX[@]}" chroot "$ROOT") ;;
	proot) cmd=("${PROOT_CMD[@]}") ;;
	tawcroot) cmd=("$TAWCROOT" -r "$ROOT" --) ;;
	xyzroot) cmd=("$ENGINE" -r "$ROOT" --) ;;
	xyzroot_ptrace) cmd=(env XYZROOT_NO_SECCOMP=1 "$ENGINE" -r "$ROOT" --) ;;
	*) echo "bench.sh: unknown engine $eng" >&2; return 1 ;;
	esac
	case "$wl" in
	startup) "${cmd[@]}" /bin/true ;;
	syscalls) "${cmd[@]}" /bin/sh -c "$SYSCALL_SCRIPT" ;;
	paths) "${cmd[@]}" /bin/sh -c "$PATH_SCRIPT" ;;
	*) echo "bench.sh: unknown workload $wl" >&2; return 1 ;;
	esac
}

engines=(native)
[ "$CHROOT_OK" = 1 ] && engines+=(chroot)
[ -n "$PROOT" ] && [ ${#PROOT_CMD[@]} -gt 0 ] && engines+=(proot)
[ -n "$TAWCROOT" ] && engines+=(tawcroot)
engines+=(xyzroot xyzroot_ptrace)

engine_label() {
	case "$1" in
	native) echo "native" ;;
	chroot) echo "chroot" ;;
	proot) echo "proot" ;;
	tawcroot) echo "tawcroot" ;;
	xyzroot) echo "xyzroot" ;;
	xyzroot_ptrace) echo "xyzroot (ptrace)" ;;
	esac
}

BENCH_FAILURES=0

run_workload() { # workload label
	local wl=$1 desc=$2
	echo
	echo "== $wl: $desc ($RUNS runs, ms/run, ratio vs native)"
	local base=-1
	for eng in "${engines[@]}"; do
		local t
		if ! t=$(total_ms run_engine "$eng" "$wl"); then
			echo "$(engine_label "$eng"): FAILED"
			BENCH_FAILURES=$((BENCH_FAILURES + 1))
			continue
		fi
		if [ "$base" -lt 0 ]; then
			base=$t
		fi
		[ "$base" -lt 1 ] && base=1
		local ratio avg
		ratio=$(awk -v e="$t" -v n="$base" 'BEGIN { printf "%.2f", e / n }')
		avg=$(awk -v t="$t" -v r="$RUNS" 'BEGIN { printf "%.2f", t / r }')
		printf '%-20s %8s ms/run  x%-6s (total %d ms)\n' \
			"$(engine_label "$eng")" "$avg" "$ratio" "$t"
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

if [ "$BENCH_FAILURES" -ne 0 ]; then
	echo
	echo "bench.sh: $BENCH_FAILURES engine/workload combination(s) failed" >&2
	exit 1
fi
