#!/usr/bin/env bash
# Builds the freestanding/static guest fixtures used by GitHub Actions.
# Usage: tests/build-emulator-fixtures.sh <NDK dir> [output dir]
set -euo pipefail

ndk=$(cd "${1:?usage: $0 <NDK dir> [output dir]}" && pwd)
out=${2:-build/emulator}
here=$(cd "$(dirname "$0")/.." && pwd)
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"

mkdir -p "$out"

# Freestanding baseline x86_64 guest for the Android emulator: no libc,
# no PT_INTERP and no AVX2, so it runs on Android 8.0 kernels where static
# bionic (MADV_WIPEONFORK) and x86-64-v3 musl (SIGILL) fail.
"$bin/x86_64-linux-android26-clang" -nostdlib -static -fno-pie \
	-fno-stack-protector -fno-builtin -ffreestanding -O2 \
	-Wall -Wextra -Werror -Wdeprecated-declarations -Wl,-no-pie -Wl,--build-id=none \
	-Wl,-z,noexecstack \
	-o "$out/guesttest-x86_64" "$here/tests/emulator/guesttest_raw.c"

# Same freestanding guest for 32-bit x86 Android emulators.
"$bin/i686-linux-android26-clang" -nostdlib -static -fno-pie \
	-fno-stack-protector -fno-builtin -ffreestanding -O2 \
	-Wall -Wextra -Werror -Wdeprecated-declarations -Wl,-no-pie -Wl,--build-id=none \
	-Wl,-z,noexecstack \
	-o "$out/guesttest-x86" "$here/tests/emulator/guesttest_raw.c"

# Same freestanding guest for 32-bit ARM (AArch32 compat / Android armeabi-v7a).
"$bin/armv7a-linux-androideabi26-clang" -nostdlib -static -fno-pie -marm \
	-fno-stack-protector -fno-builtin -ffreestanding -O2 \
	-Wall -Wextra -Werror -Wdeprecated-declarations -Wl,-no-pie -Wl,--build-id=none \
	-Wl,-z,noexecstack \
	-o "$out/guesttest-arm" "$here/tests/emulator/guesttest_raw.c"

# Static bionic guests for running the bionic i386 engine on the Linux runner.
"$bin/i686-linux-android26-clang" -static -O2 -Wall -Wextra -Werror -Wdeprecated-declarations \
	-o "$out/guesttest-x86-static" "$here/tests/emulator/guesttest.c"
"$bin/i686-linux-android26-clang" -static -O2 -Wall -Wextra -Werror -Wdeprecated-declarations \
	-o "$out/child-x86-static" "$here/tests/emulator/child.c"

ls -l "$out"
