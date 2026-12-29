#!/usr/bin/env bash
# Runs the emulator guest test on the connected Android emulator/device.
# Invoked by the GitHub Actions android-emulator job.
set -euo pipefail

adb shell getprop ro.build.version.release
adb shell "rm -rf /data/local/tmp/xyzroot-rootfs /data/local/tmp/xyzroot-bind"
adb shell "mkdir -p /data/local/tmp/xyzroot-rootfs/bin /data/local/tmp/xyzroot-rootfs/etc /data/local/tmp/xyzroot-rootfs/tmp"
adb shell "chmod 1777 /data/local/tmp/xyzroot-rootfs/tmp"
adb push build/android/jniLibs/x86_64/libxyzroot.so /data/local/tmp/xyzroot
adb push build/emulator/guesttest-x86_64 /data/local/tmp/xyzroot-rootfs/bin/guesttest
adb shell "chmod 755 /data/local/tmp/xyzroot /data/local/tmp/xyzroot-rootfs/bin/guesttest"
adb shell "echo xyzroot-guest > /data/local/tmp/xyzroot-rootfs/etc/hostname"
adb shell "ln -sf /etc/hostname /data/local/tmp/xyzroot-rootfs/linkabs; ln -sf /etc/passwd /data/local/tmp/xyzroot-rootfs/escape"
adb shell "mkdir -p /data/local/tmp/xyzroot-bind; echo bind-data > /data/local/tmp/xyzroot-bind/f"

run_guest() {
	local prefix="$1"
	local out rc
	set +e
	out=$(timeout 90 adb shell "cd /data/local/tmp/xyzroot-rootfs && $prefix /data/local/tmp/xyzroot -r /data/local/tmp/xyzroot-rootfs -b /data/local/tmp/xyzroot-bind:/mnt -b /proc:/proc -- /bin/guesttest 2>&1; echo XYZROOT_REMOTE_EXIT=\$?" | tr -d '\r')
	rc=$?
	set -e
	printf '%s\n' "$out"
	if [ "$rc" -ne 0 ]; then
		echo "adb shell command failed/timed out with exit code $rc" >&2
		return 1
	fi
	printf '%s\n' "$out" | grep -q '^GUESTTEST_OK$'
	printf '%s\n' "$out" | grep -q '^XYZROOT_REMOTE_EXIT=0$'
}

echo "== seccomp fast path (fallback is used automatically if seccomp is unavailable)"
run_guest ""
echo "== forced ptrace fallback"
run_guest "XYZROOT_NO_SECCOMP=1"
echo "EMULATOR_TEST_OK"
