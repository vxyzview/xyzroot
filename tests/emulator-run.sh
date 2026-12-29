#!/usr/bin/env bash
# Runs the emulator guest test on the connected Android emulator/device.
# Invoked by the GitHub Actions android-emulator job.
set -euo pipefail

ABI=${ANDROID_ABI:-x86_64}
case "$ABI" in
	x86)
		ENGINE=build/android/jniLibs/x86/libxyzroot.so
		GUEST=build/emulator/guesttest-x86
		;;
	x86_64)
		ENGINE=build/android/jniLibs/x86_64/libxyzroot.so
		GUEST=build/emulator/guesttest-x86_64
		;;
	*)
		echo "unsupported ANDROID_ABI=$ABI" >&2
		exit 2
		;;
esac

echo "== ABI $ABI"
echo "Android version: $(adb shell getprop ro.build.version.release | tr -d '\r') (API $(adb shell getprop ro.build.version.sdk | tr -d '\r'))"
adb shell "rm -rf /data/local/tmp/xyzroot-rootfs /data/local/tmp/xyzroot-bind /data/local/tmp/xyzroot-bind-ro"
adb shell "mkdir -p /data/local/tmp/xyzroot-rootfs/bin /data/local/tmp/xyzroot-rootfs/etc /data/local/tmp/xyzroot-rootfs/tmp"
adb shell "chmod 1777 /data/local/tmp/xyzroot-rootfs/tmp"
adb push "$ENGINE" /data/local/tmp/xyzroot
adb push "$GUEST" /data/local/tmp/xyzroot-rootfs/bin/guesttest
adb shell "chmod 755 /data/local/tmp/xyzroot /data/local/tmp/xyzroot-rootfs/bin/guesttest"
adb shell "echo xyzroot-guest > /data/local/tmp/xyzroot-rootfs/etc/hostname"
adb shell "ln -sf /etc/hostname /data/local/tmp/xyzroot-rootfs/linkabs; ln -sf /etc/passwd /data/local/tmp/xyzroot-rootfs/escape"
adb shell "mkdir -p /data/local/tmp/xyzroot-bind /data/local/tmp/xyzroot-bind-ro; echo bind-data > /data/local/tmp/xyzroot-bind/f; echo bind-ro > /data/local/tmp/xyzroot-bind-ro/f"

run_guest() {
	local prefix="$1"
	local quiet="${2:-0}"
	local out rc
	set +e
	out=$(timeout 90 adb shell "cd /data/local/tmp/xyzroot-rootfs && $prefix /data/local/tmp/xyzroot -r /data/local/tmp/xyzroot-rootfs -b /data/local/tmp/xyzroot-bind:/mnt -b /data/local/tmp/xyzroot-bind-ro:/mntro:ro -b /proc:/proc -- /bin/guesttest 2>&1; echo XYZROOT_REMOTE_EXIT=\$?" | tr -d '\r')
	rc=$?
	set -e
	if [ "$quiet" = 1 ]; then
		printf '%s\n' "$out" | grep -E '^(ok  |FAIL|GUESTTEST|XYZROOT_REMOTE_EXIT)' || true
	else
		printf '%s\n' "$out"
	fi
	if [ "$rc" -ne 0 ]; then
		echo "adb shell command failed/timed out with exit code $rc" >&2
		return 1
	fi
	if [ "$quiet" = 1 ] && ! printf '%s\n' "$out" | grep '^xyzroot:' >/dev/null; then
		echo "debug logging produced no xyzroot: lines" >&2
		return 1
	fi
	printf '%s\n' "$out" | grep '^GUESTTEST_OK$' >/dev/null
	printf '%s\n' "$out" | grep '^XYZROOT_REMOTE_EXIT=0$' >/dev/null
}

echo "== in-process systrap (fallback is used automatically if seccomp is unavailable)"
DEBUG_PREFIX=""
if [ "${XYZROOT_RUN_DEBUG:-0}" = "1" ]; then
	DEBUG_PREFIX="XYZROOT_DEBUG=1 "
fi
if [ "$ABI" = x86_64 ]; then
	run_guest "${DEBUG_PREFIX}XYZROOT_EXPECT_SYSTRAP=1"
else
	run_guest "$DEBUG_PREFIX"
fi
echo "== PTRACE_SEIZE seccomp fallback"
run_guest "XYZROOT_NO_SYSTRAP=1"
echo "== forced ptrace fallback"
run_guest "XYZROOT_NO_SECCOMP=1"
echo "== debug logging"
run_guest "XYZROOT_DEBUG=1" 1
echo "EMULATOR_TEST_OK"
