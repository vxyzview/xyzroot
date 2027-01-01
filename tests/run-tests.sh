#!/usr/bin/env bash
# End-to-end tests for xyzroot.
#
# Usage: tests/run-tests.sh <path to xyzroot binary>
#
# Builds a throwaway rootfs around the host's static busybox, cross-checks
# path translation, binds, identity faking, exec (scripts, ELF interpreters),
# threads/fork, stdin/stdout and exit status.
set -u

ENGINE=${1:?usage: run-tests.sh <xyzroot binary>}
ENGINE=$(cd "$(dirname "$ENGINE")" && pwd)/$(basename "$ENGINE")
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT_SRC=$(cd "$HERE/.." && pwd)
CC=${CC:-clang}

BUSYBOX=${BUSYBOX:-}
if [ -z "$BUSYBOX" ]; then
	for candidate in /usr/bin/busybox /bin/busybox; do
		if [ -x "$candidate" ]; then BUSYBOX=$candidate; break; fi
	done
fi
if [ -z "$BUSYBOX" ] || [ ! -x "$BUSYBOX" ]; then
	echo "run-tests.sh: need a busybox binary (set BUSYBOX=...)" >&2
	exit 2
fi

WORK=$(mktemp -d "${TMPDIR:-/tmp}/xyzroot-test.XXXXXX")
ROOT="$WORK/rootfs"
BINDDIR="$WORK/bind"
FIX="$WORK/fixtures"
mkdir -p "$ROOT/bin" "$ROOT/etc" "$ROOT/tmp" "$ROOT/usr/bin" \
	"$ROOT/home" "$ROOT/mnt" "$BINDDIR" "$FIX"
chmod 1777 "$ROOT/tmp"
HTTP_PID=""
cleanup() {
	if [ -n "$HTTP_PID" ]; then
		kill "$HTTP_PID" 2>/dev/null || true
		wait "$HTTP_PID" 2>/dev/null || true
	fi
	rm -rf "$WORK"
}
trap cleanup EXIT

PASS=0
FAIL=0
ok() { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
no() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; [ -n "${2:-}" ] && printf '     %s\n' "$2"; }

# ---- build fixture programs ------------------------------------------
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/dyntest" "$HERE/fixtures/dyntest.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -pthread -o "$FIX/threadtest" "$HERE/fixtures/threadtest.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/dirtest" "$HERE/fixtures/dirtest.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/sigreset" "$HERE/fixtures/sigreset.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/badptr" "$HERE/fixtures/badptr.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/outertrap" "$HERE/fixtures/outertrap.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/smallalt" "$HERE/fixtures/smallalt.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/sigprotect" "$HERE/fixtures/sigprotect.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/cloexec" "$HERE/fixtures/cloexec.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/linklock" "$HERE/fixtures/linklock.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/ttyfg" "$HERE/fixtures/ttyfg.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -pthread -o "$FIX/mtexec" "$HERE/fixtures/mtexec.c" || exit 2
$CC -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -pthread -o "$FIX/forkmt" "$HERE/fixtures/forkmt.c" || exit 2
HAVE_STATIC_PIE=0
if $CC -static-pie -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/staticpie" "$HERE/fixtures/staticpie.c" 2>/dev/null; then
	HAVE_STATIC_PIE=1
fi
HAVE_STATIC_BIN=0
if $CC -static -O2 -Wall -Wextra -Werror -Wdeprecated-declarations -fuse-ld=lld -o "$FIX/textmod" "$HERE/fixtures/textmod.c" 2>/dev/null; then
	HAVE_STATIC_BIN=1
fi
HAVE_GO=0
if command -v go >/dev/null 2>&1; then
	cat > "$FIX/gostack.go" <<'GO'
package main

import (
	"os"
	"syscall"
)

func main() {
	for i := 0; i < 200; i++ {
		var st syscall.Stat_t
		if err := syscall.Stat("/etc/hostname", &st); err != nil {
			os.Exit(1)
		}
		f, err := os.Open("/etc/hostname")
		if err != nil {
			os.Exit(1)
		}
		f.Close()
	}
}
GO
	if CGO_ENABLED=0 go build -o "$FIX/gostack" "$FIX/gostack.go" 2>/dev/null; then
		HAVE_GO=1
	fi
fi

# ---- assemble the guest rootfs --------------------------------------
cp "$BUSYBOX" "$ROOT/bin/busybox"
chmod 755 "$ROOT/bin/busybox"
for applet in sh cat echo ls id pwd stat chmod mkdir rmdir rm mv cp ln \
	readlink sleep head tail grep env touch test true false uname chown \
	kill wc; do
	ln -sf busybox "$ROOT/bin/$applet"
done
printf 'xyzroot-guest\n' > "$ROOT/etc/hostname"
printf '127.0.0.1 localhost\n' > "$ROOT/etc/hosts"
printf 'hosts: files dns\n' > "$ROOT/etc/nsswitch.conf"
for nss in /lib/*/libnss_files.so.2 /usr/lib/*/libnss_files.so.2; do
	if [ -e "$nss" ]; then
		mkdir -p "$ROOT$(dirname "$nss")"
		cp -L "$nss" "$ROOT$nss"
	fi
done
printf 'hello from rootfs\n' > "$ROOT/hello.txt"
ln -sf /etc/hostname "$ROOT/linkabs"
ln -sf /etc/passwd "$ROOT/escape"
ln -sf loop "$ROOT/loop"
printf '#!/bin/sh\necho "script-ok:$0:$*"\n' > "$ROOT/script.sh"
chmod 755 "$ROOT/script.sh"
printf '#!/bin/sh -e\necho "optscript:$0:$*"\n' > "$ROOT/optscript.sh"
chmod 755 "$ROOT/optscript.sh"
ln -sf /script.sh "$ROOT/linkscript"
printf '#!/bin/sh\necho no\n' > "$ROOT/noexec"
chmod 644 "$ROOT/noexec"
printf 'bind-data\n' > "$BINDDIR/f"

cp "$FIX/dyntest" "$ROOT/bin/dyntest"
cp "$FIX/threadtest" "$ROOT/bin/threadtest"
cp "$FIX/dirtest" "$ROOT/bin/dirtest"
cp "$FIX/sigreset" "$ROOT/bin/sigreset"
cp "$FIX/badptr" "$ROOT/bin/badptr"
cp "$FIX/outertrap" "$ROOT/bin/outertrap"
cp "$FIX/smallalt" "$ROOT/bin/smallalt"
cp "$FIX/sigprotect" "$ROOT/bin/sigprotect"
cp "$FIX/cloexec" "$ROOT/bin/cloexec"
cp "$FIX/linklock" "$ROOT/bin/linklock"
cp "$FIX/ttyfg" "$ROOT/bin/ttyfg"
cp "$FIX/mtexec" "$ROOT/bin/mtexec"
cp "$FIX/forkmt" "$ROOT/bin/forkmt"
[ "$HAVE_STATIC_PIE" = 1 ] && cp "$FIX/staticpie" "$ROOT/bin/staticpie"
[ "$HAVE_STATIC_BIN" = 1 ] && cp "$FIX/textmod" "$ROOT/bin/textmod"
[ "$HAVE_GO" = 1 ] && cp "$FIX/gostack" "$ROOT/bin/gostack"

# Copy every shared library the dynamic fixtures need, at the same paths
# inside the guest, so PT_INTERP and ld.so find them.
copy_deps() {
	ldd "$1" 2>/dev/null | while IFS= read -r line; do
		local p=""
		if [[ "$line" == *"=> /"* ]]; then
			p=$(printf '%s' "$line" | awk '{print $3}')
		elif [[ "$line" =~ ^[[:space:]]*(/[^[:space:]]+) ]]; then
			p="${BASH_REMATCH[1]}"
		fi
		if [ -n "$p" ] && [ -e "$p" ]; then
			local dest="$ROOT$p"
			mkdir -p "$(dirname "$dest")"
			cp -L "$p" "$dest"
		fi
	done
}
copy_deps "$FIX/dyntest"
if [ -x /bin/bash ]; then
	cp /bin/bash "$ROOT/bin/bash"
	copy_deps /bin/bash
fi
if [ -x /bin/dash ]; then
	cp /bin/dash "$ROOT/bin/dash"
	copy_deps /bin/dash
fi
if [ -x /usr/bin/curl ]; then
	cp /usr/bin/curl "$ROOT/bin/curl"
	copy_deps /usr/bin/curl
fi
copy_deps "$FIX/dirtest"
copy_deps "$FIX/threadtest"
copy_deps "$FIX/sigreset"
copy_deps "$FIX/badptr"
copy_deps "$FIX/outertrap"
copy_deps "$FIX/smallalt"
copy_deps "$FIX/sigprotect"
copy_deps "$FIX/cloexec"
copy_deps "$FIX/linklock"
copy_deps "$FIX/ttyfg"
copy_deps "$FIX/mtexec"
copy_deps "$FIX/forkmt"

if [ -x "$ROOT/bin/curl" ] && command -v python3 >/dev/null 2>&1; then
	mkdir -p "$WORK/www"
	printf 'curl-http-ok' > "$WORK/www/index.html"
	python3 - "$WORK/www" "$WORK/http.port" <<'PY' &
import http.server, os, sys
os.chdir(sys.argv[1])
class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
with open(sys.argv[2], "w") as f:
    f.write(str(srv.server_address[1]))
srv.serve_forever()
PY
	HTTP_PID=$!
	for _ in $(seq 1 100); do
		[ -s "$WORK/http.port" ] && break
		sleep 0.05
	done
fi

OUTFILE="$WORK/out"
ERRFILE="$WORK/err"
OUT=""
ERR=""
RC=0
run_engine() {
	"$ENGINE" "$@" >"$OUTFILE" 2>"$ERRFILE"
	RC=$?
	OUT=$(cat "$OUTFILE")
	ERR=$(cat "$ERRFILE")
}
expect_eq() { # name expected
	if [ "$2" = "$3" ]; then ok "$1"; else no "$1" "expected [$2], got [$3] (rc=$RC, err=$ERR)"; fi
}
expect_contains() { # name needle haystack
	if [[ "$3" == *"$2"* ]]; then ok "$1"; else no "$1" "missing [$2] in [$3] (rc=$RC, err=$ERR)"; fi
}
expect_not_contains() {
	if [[ "$3" != *"$2"* ]]; then ok "$1"; else no "$1" "unexpected [$2] in [$3]"; fi
}

# ---- argument handling ----------------------------------------------
"$ENGINE" >/dev/null 2>"$ERRFILE"
rc=$?
if [ $rc -eq 2 ] && grep -q "usage:" "$ERRFILE"; then ok "usage without args exits 2"
else no "usage without args exits 2" "rc=$rc err=$(cat "$ERRFILE")"; fi

# ---- basic exec -----------------------------------------------------
run_engine -r "$ROOT" -- /bin/sh -c 'echo hello'
expect_eq "basic shell echo" "hello" "$OUT"
expect_eq "basic shell exit 0" 0 "$RC"

run_engine -r "$ROOT" -- /bin/sh -c 'exit 7'
expect_eq "exit code propagated" 7 "$RC"

run_engine -r "$ROOT" -- /bin/echo direct
expect_eq "direct applet exec" "direct" "$OUT"

run_engine -r "$ROOT" -- /nope
expect_eq "missing command exits 127" 127 "$RC"
expect_contains "missing command error" "cannot exec /nope" "$ERR"

run_engine -r "$ROOT" -- /noexec
expect_eq "non-executable exits 126" 126 "$RC"
expect_contains "non-executable error" "Permission denied" "$ERR"

# ---- confinement ----------------------------------------------------
run_engine -r "$ROOT" -- /bin/cat /etc/hostname
expect_eq "rootfs /etc/hostname" "xyzroot-guest" "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'if [ -e /etc/os-release ]; then echo leaked; else echo confined; fi'
expect_eq "host files not visible" "confined" "$OUT"

run_engine -r "$ROOT" -- /bin/cat /linkabs
expect_eq "absolute symlink resolves in guest root" "xyzroot-guest" "$OUT"

run_engine -r "$ROOT" -- /bin/cat /escape
if [ $RC -ne 0 ] && [ -z "$OUT" ] && [[ "$ERR" == *"No such file"* ]]; then
	ok "absolute symlink cannot escape rootfs"
else
	no "absolute symlink cannot escape rootfs" "rc=$RC out=[$OUT] err=[$ERR]"
fi

run_engine -r "$ROOT" -- /bin/cat /../../etc/hostname
expect_eq ".. is clamped at guest root" "xyzroot-guest" "$OUT"

run_engine -r "$ROOT" -- /bin/cat /loop
if [ $RC -ne 0 ] && [[ "$ERR" == *"Too many levels of symbolic links"* ]]; then
	ok "symlink loop reports ELOOP"
else
	no "symlink loop reports ELOOP" "rc=$RC err=[$ERR]"
fi

# ---- cwd and relative paths ----------------------------------------
run_engine -r "$ROOT" -- /bin/sh -c 'cd /etc; /bin/pwd; cat hostname'
expect_eq "relative path after chdir" $'/etc\nxyzroot-guest' "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'cd /etc; cat ../hello.txt'
expect_eq ".. from subdirectory" "hello from rootfs" "$OUT"

(cd "$ROOT/etc" && "$ENGINE" -r "$ROOT" -- /bin/sh -c '/bin/pwd; cat hostname') \
	>"$OUTFILE" 2>"$ERRFILE"
RC=$?
OUT=$(cat "$OUTFILE")
ERR=$(cat "$ERRFILE")
expect_eq "engine started with cwd inside rootfs" $'/etc\nxyzroot-guest' "$OUT"

# ---- identity -------------------------------------------------------
run_engine -r "$ROOT" -- /bin/id
expect_contains "guest sees uid 0" "uid=0 gid=0" "$OUT"

run_engine -r "$ROOT" -- /bin/stat -c '%u %g' /hello.txt
expect_eq "stat reports root ownership" "0 0" "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'touch /tmp/f; chown 123:456 /tmp/f; echo rc=$?; stat -c "%u %g" /tmp/f'
expect_eq "chown is faked as root" $'rc=0\n0 0' "$OUT"

# ---- filesystem operations -----------------------------------------
run_engine -r "$ROOT" -- /bin/sh -c '
cd /tmp
mkdir d
printf a > d/x
mv d/x d/y
ln d/y d/z
ln -s d/y d/sl
cat d/z; echo
readlink d/sl
rm d/y d/z d/sl
rmdir d
echo fsdone'
expect_eq "mkdir/rename/link/symlink/unlink" $'a\nd/y\nfsdone' "$OUT"

# ---- bind mounts ----------------------------------------------------
run_engine -r "$ROOT" -b "$BINDDIR:/mnt" -- /bin/cat /mnt/f
expect_eq "bind read" "bind-data" "$OUT"

run_engine -r "$ROOT" -b "$BINDDIR:/mnt" -- /bin/sh -c 'echo made > /mnt/w'
expect_eq "bind write exits 0" 0 "$RC"
expect_eq "bind write reaches host" "made" "$(cat "$BINDDIR/w" 2>/dev/null)"

run_engine -r "$ROOT" -b "$BINDDIR:/mnt" -- /bin/sh -c 'cd /mnt; /bin/pwd'
expect_eq "getcwd inside bind" "/mnt" "$OUT"

rm -f "$BINDDIR/new"
run_engine -r "$ROOT" -b "$BINDDIR:/ro:ro" -- /bin/sh -c 'echo x > /ro/new'
if [ $RC -ne 0 ] && [[ "$ERR" == *"Read-only file system"* ]] && [ ! -e "$BINDDIR/new" ]; then
	ok "read-only bind rejects writes"
else
	no "read-only bind rejects writes" "rc=$RC err=[$ERR]"
fi

# ---- /dev/shm and /proc --------------------------------------------
run_engine -r "$ROOT" -- /bin/sh -c 'echo shmdata > /dev/shm/t; cat /dev/shm/t'
expect_eq "virtual /dev/shm" "shmdata" "$OUT"

run_engine -r "$ROOT" -b /proc:/proc -- /bin/readlink /proc/self/exe
expect_eq "/proc/self/exe shows guest path" "/bin/busybox" "$OUT"

run_engine -r "$ROOT" -b /proc:/proc -- /bin/sh -c 'cd /etc; readlink /proc/self/cwd; cat /proc/self/cwd/hostname'
expect_eq "/proc/self/cwd shows guest path" $'/etc\nxyzroot-guest' "$OUT"

# ---- scripts and dynamic ELF ---------------------------------------
run_engine -r "$ROOT" -- /script.sh a "b c"
expect_eq "shebang script with args" "script-ok:/script.sh:a b c" "$OUT"

run_engine -r "$ROOT" -- /optscript.sh x y
expect_eq "shebang optional interpreter arg" "optscript:/optscript.sh:x y" "$OUT"

run_engine -r "$ROOT" -- /linkscript z
expect_eq "shebang script via symlink preserves argv" "script-ok:/linkscript:z" "$OUT"

printf '#!/bin/sh\necho "chain-ok:$0:$*"\n' > "$ROOT/bin/interp2"
chmod 755 "$ROOT/bin/interp2"
printf '#!/bin/interp2 opt\n' > "$ROOT/chain.sh"
chmod 755 "$ROOT/chain.sh"
run_engine -r "$ROOT" -- /chain.sh a "b c"
expect_eq "chained shebang preserves argv" 	"chain-ok:/bin/interp2:opt /chain.sh a b c" "$OUT"

printf '#!/bin/dyntest scriptarg\n' > "$ROOT/scriptdyn.sh"
chmod 755 "$ROOT/scriptdyn.sh"
run_engine -r "$ROOT" -- /scriptdyn.sh x
expect_contains "script with dynamic ELF interpreter" \
	"dyn argv0=/bin/dyntest argc=4" "$OUT"

if [ -x "$ROOT/bin/bash" ]; then
	run_engine -r "$ROOT" -- /bin/bash -c 'echo bash-ok'
	expect_eq "host bash runs in the guest" "bash-ok" "$OUT"
	run_engine -r "$ROOT" -- /bin/bash -c 'exec /bin/bash -c "echo nested-bash-ok"'
	expect_eq "nested dynamic exec" "nested-bash-ok" "$OUT"
	run_engine -r "$ROOT" -- /bin/bash -c '/bin/bash -c "echo child-bash-ok"'
	expect_eq "child dynamic exec" "child-bash-ok" "$OUT"
fi
if [ -x "$ROOT/bin/dash" ]; then
	run_engine -r "$ROOT" -- /bin/dash -c 'echo dash-ok'
	expect_eq "host dash runs in the guest" "dash-ok" "$OUT"
	run_engine -r "$ROOT" -- /bin/dash -c 'exec /bin/dash -c "echo nested-dash-ok"'
	expect_eq "nested dash exec" "nested-dash-ok" "$OUT"
fi
if [ -x "$ROOT/bin/bash" ] && command -v python3 >/dev/null 2>&1; then
	if pty_out=$(python3 "$HERE/pty-test.py" "native" - "$ROOT/bin/ttyfg" 2>&1); then
		ok "native interactive pty control"
	else
		no "native interactive pty control" "$pty_out"
	fi
	if pty_out=$(python3 "$HERE/pty-test.py" "$ENGINE" "$ROOT" "/bin/ttyfg" 2>&1); then
		ok "interactive pty and job control"
	else
		no "interactive pty and job control" "$pty_out"
	fi
fi

if [ -x "$ROOT/bin/curl" ]; then
	run_engine -r "$ROOT" -- /bin/curl -s file:///etc/hostname
	expect_eq "curl reads a guest file URL" "xyzroot-guest" "$OUT"
	if [ -s "$WORK/http.port" ]; then
		http_port=$(cat "$WORK/http.port")
		run_engine -r "$ROOT" -- /bin/curl -fsS --noproxy '*' \
			"http://127.0.0.1:$http_port/"
		expect_eq "curl fetches over localhost HTTP" "curl-http-ok" "$OUT"
		run_engine -r "$ROOT" -- /bin/curl -fsS --noproxy '*' \
			"http://localhost:$http_port/"
		expect_eq "curl resolves localhost over hostname" "curl-http-ok" "$OUT"
	fi
fi

run_engine -r "$ROOT" -- /bin/dyntest
expect_eq "dynamic ELF (PT_INTERP) runs" \
	$'dyn argv0=/bin/dyntest argc=1 uid=0 euid=0\ndyn cwd=/\ndyn hostname uid=0 gid=0\ndyn hello uid=0 gid=0' "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'exec -a custom0 /bin/dyntest'
expect_contains "argv[0] preserved for dynamic ELF" "dyn argv0=custom0 argc=1" "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'cd /bin; ./dyntest relarg'
expect_contains "relative dynamic exec" "dyn argv0=./dyntest argc=2" "$OUT"
expect_contains "relative dynamic exec cwd" "dyn cwd=/bin" "$OUT"

run_engine -r "$ROOT" -- /bin/sigreset
expect_eq "exec resets caught signal handlers" "sigreset-ok" "$OUT"

run_engine -r "$ROOT" -- /bin/badptr
expect_eq "invalid guest pointer returns EFAULT" "badptr-ok" "$OUT"

if [ "${XYZROOT_EXPECT_SYSTRAP:-0}" = "1" ]; then
	run_engine -r "$ROOT" -- /bin/outertrap
	expect_eq "nested outer seccomp trap returns ENOSYS" "outertrap-ok" "$OUT"
fi

run_engine -r "$ROOT" -- /bin/smallalt
expect_eq "small guest altstack does not break handler" "smallalt-ok" "$OUT"

# The regression is specific to the in-process SIGSYS path (default systrap).
if [ "$HAVE_GO" = 1 ] && [ "${XYZROOT_NO_SYSTRAP:-0}" != "1" ] && [ "${XYZROOT_NO_SECCOMP:-0}" != "1" ]; then
	run_engine -r "$ROOT" -- /bin/gostack
	expect_eq "Go small-stack program runs under handler" 0 "$RC"
fi

run_engine -r "$ROOT" -- /bin/sigprotect
expect_eq "guest cannot block or replace SIGSYS handling" "sigprotect-ok" "$OUT"

run_engine -r "$ROOT" -- /bin/cloexec
expect_eq "exec closes FD_CLOEXEC descriptors" "cloexec-ok" "$OUT"

if [ "${XYZROOT_NO_SYSTRAP:-0}" != "1" ] || [ "${XYZROOT_NO_SECCOMP:-0}" = "1" ]; then
	run_engine -r "$ROOT" -- /bin/linklock
	expect_eq "emulated hard links preserve nlink for locks" "linklock-ok" "$OUT"
fi

if [ "$HAVE_STATIC_BIN" = 1 ]; then
	run_engine -r "$ROOT" -- /bin/textmod
	expect_eq "exec restores modified static text" "textmod=7" "$OUT"
fi

run_engine -r "$ROOT" -- /bin/mtexec
expect_eq "multithreaded exec replaces all threads" "mtexec-ok" "$OUT"

run_engine -r "$ROOT" -- /bin/sh -c 'i=0; while [ $i -lt 10 ]; do /bin/sh -c "echo reuse-$i" || exit 1; i=$((i+1)); done'
expect_eq "repeated same-binary exec" $'reuse-0
reuse-1
reuse-2
reuse-3
reuse-4
reuse-5
reuse-6
reuse-7
reuse-8
reuse-9' "$OUT"
expect_eq "repeated same-binary exec exit" 0 "$RC"

if [ "$HAVE_STATIC_PIE" = 1 ]; then
	run_engine -r "$ROOT" -- /bin/staticpie a b
	expect_eq "static-PIE ELF runs" \
		"staticpie argv0=/bin/staticpie argc=3 uid=0" "$OUT"
fi

run_engine -r "$ROOT" -- /bin/readlink /linkabs
expect_eq "symlink target is not rewritten" "/etc/hostname" "$OUT"

# ---- threads, fork, dirfds -----------------------------------------
run_engine -r "$ROOT" -- /bin/threadtest
expect_contains "pthreads complete" "counter=1600" "$OUT"
expect_contains "fork child exit code" "forkexit=42" "$OUT"
expect_contains "fork child cwd" "forkchild cwd=/ uid=0" "$OUT"
run_engine -r "$ROOT" -- /bin/forkmt
expect_eq "fork while another thread is trapping" $'forkmt-child-ok
forkmt-ok' "$OUT"

run_engine -r "$ROOT" -- /bin/dirtest
expect_eq "dirfd openat, chdir, fchdir, getcwd" \
	$'hostname=xyzroot-guest\ncwd1=/tmp\ncwd2=/etc\nrelative=xyzroot-guest' "$OUT"

# ---- stdin/stdout, env, signals ------------------------------------
printf 'from-stdin\n' | "$ENGINE" -r "$ROOT" -- /bin/cat >"$OUTFILE" 2>"$ERRFILE"
RC=$?
OUT=$(cat "$OUTFILE")
expect_eq "stdin/stdout pass through" "from-stdin" "$OUT"

FOO=bar run_engine -r "$ROOT" -- /bin/sh -c 'echo "$FOO"'
expect_eq "environment is passed through" "bar" "$OUT"

LONG_ENV=$(awk 'BEGIN { for (i = 0; i < 5000; i++) printf "x" }')
LONGENV="$LONG_ENV" run_engine -r "$ROOT" -- /bin/sh -c 'echo "${#LONGENV}"'
expect_eq "long environment value is preserved" "5000" "$OUT"

if [ "${XYZROOT_EXPECT_SYSTRAP:-0}" = "1" ]; then
	run_engine -r "$ROOT" -b /proc:/proc -- /bin/grep '^TracerPid:' /proc/self/status
	expect_eq "in-process mode has no ptrace tracer" $'TracerPid:\t0' "$OUT"
fi

run_engine -r "$ROOT" -- /bin/sh -c 'kill -9 $$'
expect_eq "signal death reported as 128+sig" 137 "$RC"

# ---- cross-process cache invalidation ------------------------------
ln -sf /etc/hostname "$ROOT/crosstest"
rm -f "$ROOT/tmp/cross-ready" "$ROOT/tmp/cross-go"
(
	"$ENGINE" -r "$ROOT" -- /bin/sh -c \
		'cat /crosstest; touch /tmp/cross-ready; i=0;
		 while [ ! -e /tmp/cross-go ] && [ $i -lt 20 ]; do
		   sleep 1; i=$((i+1));
		 done; cat /crosstest' \
		>"$WORK/cross-a.out" 2>"$WORK/cross-a.err"
) &
cross_pid=$!
i=0
while [ ! -e "$ROOT/tmp/cross-ready" ] && [ $i -lt 250 ]; do
	i=$((i+1)); sleep 0.02
done
run_engine -r "$ROOT" -- /bin/sh -c \
	'rm /crosstest; ln -s /hello.txt /crosstest; touch /tmp/cross-go'
wait "$cross_pid"
CROSS_OUT=$(cat "$WORK/cross-a.out")
expect_eq "cross-process cache invalidation" $'xyzroot-guest
hello from rootfs' "$CROSS_OUT"

# ---- summary --------------------------------------------------------
printf '\n%d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
