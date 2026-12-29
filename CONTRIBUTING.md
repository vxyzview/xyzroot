# Contributing to xyzroot

Thanks for helping improve xyzroot.
Bug reports, emulator results, documentation fixes and focused patches are welcome.

## Ground rules

- xyzroot is a clean-room C implementation.
Do **not** copy code from proot, tawcroot,
proot-distro, or any other sandbox implementation.
- Keep changes focused and minimal.
Explain the failure mode and the security or compatibility impact.
- Do not weaken path confinement or identity faking to make a test pass.
- Add a regression test whenever you fix a bug.
- All builds must stay warning-free with `-Wall -Wextra -Werror -Wdeprecated-declarations`.

## Requirements

- Linux host with **Clang** and **LLD** (C23 support); tested with Ubuntu Clang 21.1.8 and LLD 21.1.8.
- For Android builds: Android NDK r30 (`30.0.16248370`) and `readelf`.
- For the integration tests: `busybox-static`.
- Optional for benchmarks: `proot`, `chroot`/`sudo`.
- For the Android emulator tests: Android SDK, emulator images, and `adb`.

Install the basic host dependencies on Debian/Ubuntu:

```bash
sudo apt-get update
sudo apt-get install -y clang lld busybox-static
```

## Build

```bash
make                    # build/host/xyzroot
make unit               # build/host/test_filter, build/host/test_path
```

Android:

```bash
./android-build.sh /path/to/android-ndk build/android/jniLibs
XYZROOT_STATIC=1 ./android-build.sh /path/to/android-ndk build/android-static/jniLibs
ANDROID_OPT='-O0 -g' ./android-build.sh /path/to/android-ndk build/android-debug/jniLibs
```

## Tests

```bash
make test
# Explicit modes:
XYZROOT_EXPECT_SYSTRAP=1 tests/run-tests.sh "$PWD/build/host/xyzroot"
XYZROOT_NO_SYSTRAP=1 tests/run-tests.sh "$PWD/build/host/xyzroot"
XYZROOT_NO_SECCOMP=1 tests/run-tests.sh "$PWD/build/host/xyzroot"
```

`tests/run-tests.sh` builds a throwaway rootfs around a static busybox.
It covers
confinement, binds, read-only binds, `/dev/shm`, `/proc` magic links, scripts,
dynamic ELF, static PIE, repeated same-binary exec, threads/fork, dirfd/fchdir,
stdin/stdout, environment, signals and exit codes.

Benchmarks:

```bash
TAWCROOT=/path/to/tawcroot tests/bench.sh "$PWD/build/host/xyzroot" 20
```

The CI workflow in `.github/workflows/ci.yml` runs:

- host x86_64, aarch64 and 32-bit ARM (AArch32 compatibility) tests and benchmarks;
- ASan + UBSan unit and ptrace tests, UBSan systrap tests;
- all four Android ABI builds (dynamic, debug, static);
- Android x86_64 emulators for API 26–36 and x86 emulators for API 26–29, all modes plus debug logging;
- Android/bionic Linux-host tests and 32-bit smoke tests.

Android emulator jobs are slow but required for changes to Android/platform code.

## Code style

- C23 (`-std=gnu23`), built with Clang; host links with LLD (`-fuse-ld=lld`).
- 8-column tab indentation, matching the existing source.
- Keep engine code safe inside the `SIGSYS` handler: avoid locks or allocators that can deadlock, and keep path/stat fast paths small.
- Never call libc while the guest TLS is active inside the in-process handler; use `xyz_tls_get`/`xyz_tls_set` as existing code does.
- Avoid `malloc`/`free` in the `SIGSYS` handler hot path.
- New syscalls must be added to the canonical table in `src/syscalls.c` with correct per-ABI metadata.

## Pull requests

1.
Fork the repository and create a topic branch.
2.
Describe the bug/feature, how you tested it, and exact command lines/results.
3.
Include CI evidence (link to a green GitHub Actions run if possible).
4.
Update `README.md` when behavior or compatibility changes.
5.
Make sure no generated build artifacts are committed (`build/` is ignored).
6.
By contributing you agree your changes are licensed under the project's triple license (Apache-2.0 OR MIT OR GPL-3.0-or-later).

## License

By contributing, you agree that your contributions are licensed under the
project's triple license: your choice of [Apache-2.0](LICENSE-APACHE),
[MIT](LICENSE-MIT), or [GPL-3.0-or-later](LICENSE-GPL-3.0).
