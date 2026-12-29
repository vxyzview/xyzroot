#!/usr/bin/env bash
# Builds xyzroot for every supported Android ABI and stages a jniLibs tree:
#
#   <out>/arm64-v8a/libxyzroot.so    (aarch64)
#   <out>/armeabi-v7a/libxyzroot.so  (arm)
#   <out>/x86/libxyzroot.so          (i386)
#   <out>/x86_64/libxyzroot.so       (x86_64)
#
# Usage: android-build.sh <NDK dir> <output dir>
#
# The engine is a static executable; it is named libxyzroot.so so Android's
# package extractor ships it with the APK and the app can exec it directly.
# Android 8.0 (API 26) is the minimum target.
#
# Set XYZROOT_LEGACY_NAME=1 to also write libtawcroot.so (a drop-in name for
# apps that still hard-code the old engine filename).
set -euo pipefail

ndk=$(cd "${1:?the NDK directory}" && pwd)
out=${2:?the output directory}
here=$(cd "$(dirname "$0")" && pwd)
api=${ANDROID_API:-26}

toolchain="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
readelf=""
if [ -x "$toolchain/llvm-readelf" ]; then
	readelf="$toolchain/llvm-readelf"
elif [ -x "$toolchain/llvm-readobj" ]; then
	# llvm-readelf is a symlink to llvm-readobj in newer NDKs; use it
	# directly if extraction dropped the symlink.
	readelf="$toolchain/llvm-readobj"
elif command -v readelf >/dev/null 2>&1; then
	readelf=$(command -v readelf)
else
	echo "xyzroot: no readelf/llvm-readelf found" >&2
	exit 1
fi

sources=("$here"/src/*.c)

build_abi() {
	local abi=$1
	local triple=$2
	local cc="$toolchain/${triple}${api}-clang"
	if [ ! -x "$cc" ]; then
		echo "xyzroot: missing compiler $cc" >&2
		exit 1
	fi
	mkdir -p "$out/$abi"
	local target="$out/$abi/libxyzroot.so"
	echo "  [$abi] -> $target"
	"$cc" -static -O2 -std=gnu11 -Wall -Wextra -Werror \
		-fno-strict-aliasing -fno-omit-frame-pointer \
		-Wl,-z,max-page-size=16384 -Wl,--build-id=none -Wl,-s \
		-o "$target" "${sources[@]}"

	# The binary must be a static executable (no PT_INTERP) for these ABIs.
	local type entry
	type=$("$readelf" -h "$target" | awk '/Type:/ {print $2}')
	entry=$("$readelf" -h "$target" | awk '/Entry point/ {print $4}')
	if [ "$type" != "EXEC" ] || [ -z "$entry" ]; then
		echo "xyzroot: $target is not a static executable (type=$type entry=$entry)" >&2
		exit 1
	fi
	if "$readelf" -l "$target" | grep -q 'INTERP'; then
		echo "xyzroot: $target has a PT_INTERP segment (not static)" >&2
		exit 1
	fi
	chmod 755 "$target"

	if [ "${XYZROOT_LEGACY_NAME:-0}" = "1" ]; then
		cp "$target" "$out/$abi/libtawcroot.so"
	fi
}

echo "xyzroot: building Android API $api"
build_abi arm64-v8a aarch64-linux-android
build_abi armeabi-v7a armv7a-linux-androideabi
build_abi x86 i686-linux-android
build_abi x86_64 x86_64-linux-android
echo "xyzroot: done"
