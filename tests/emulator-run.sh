#!/usr/bin/env bash
# Runs the static emulator guest test on the connected Android emulator/device.
# Invoked by the GitHub Actions android-emulator job.
set -euo pipefail

adb shell getprop ro.build.version.release
adb shell "rm -rf /data/local/tmp/xyzroot-rootfs /data/local/tmp/xyzroot-bind"
adb shell "mkdir -p /data/local/tmp/xyzroot-rootfs/bin /data/local/tmp/xyzroot-rootfs/etc /data/local/tmp/xyzroot-rootfs/tmp"
adb shell "chmod 1777 /data/local/tmp/xyzroot-rootfs/tmp"
adb push build/android/jniLibs/x86_64/libxyzroot.so /data/local/tmp/xyzroot
adb push build/emulator/guesttest-x86_64 /data/local/tmp/xyzroot-rootfs/bin/guesttest
adb push build/emulator/child-x86_64 /data/local/tmp/xyzroot-rootfs/bin/child
adb shell "chmod 755 /data/local/tmp/xyzroot /data/local/tmp/xyzroot-rootfs/bin/guesttest /data/local/tmp/xyzroot-rootfs/bin/child"
adb shell "echo xyzroot-guest > /data/local/tmp/xyzroot-rootfs/etc/hostname"
adb shell "ln -sf /etc/hostname /data/local/tmp/xyzroot-rootfs/linkabs; ln -sf /etc/passwd /data/local/tmp/xyzroot-rootfs/escape"
adb shell "mkdir -p /data/local/tmp/xyzroot-bind; echo bind-data > /data/local/tmp/xyzroot-bind/f"
adb shell "id; ls -l /data/local/tmp/xyzroot /data/local/tmp/xyzroot-rootfs/bin"
adb shell "cd /data/local/tmp/xyzroot-rootfs && ./bin/guesttest; echo DIRECT_EXIT=\$?" || true

run_guest() {
	local prefix="$1"
	local out
	out=$(adb shell "cd /data/local/tmp/xyzroot-rootfs && $prefix XYZROOT_DEBUG=1 /data/local/tmp/xyzroot -r /data/local/tmp/xyzroot-rootfs -b /data/local/tmp/xyzroot-bind:/mnt -- /bin/guesttest 2>&1; echo XYZROOT_REMOTE_EXIT=\$?" | tr -d '\r')
	printf '%s\n' "$out"
	printf '%s\n' "$out" | grep -q '^GUESTTEST_OK$'
	printf '%s\n' "$out" | grep -q '^XYZROOT_REMOTE_EXIT=0$'
}

echo "== seccomp fast path (fallback is used automatically if seccomp is unavailable)"
run_guest ""
echo "== forced ptrace fallback"
run_guest "XYZROOT_NO_SECCOMP=1"
echo "EMULATOR_TEST_OK"
