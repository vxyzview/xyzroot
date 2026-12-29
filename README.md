# xyzroot

**xyzroot** is an independent, rootless `chroot` engine for Android. It runs
a real Linux userland (for example the Debian rootfs shipped with
[xyzterm](https://github.com/vxyzview/xyzterm)) inside an ordinary Android
app: no root, no unlocked bootloader, no custom ROM.

It is written from scratch in C11 + per-ABI syscall/register glue, using
only kernel interfaces (`ptrace`, seccomp-BPF, `/proc`). It does **not**
contain code from proot, tawcroot or proot-distro, and it is not a fork of
any of them.

```
Guest process (your rootfs, e.g. Debian arm64)
        │ syscall
        ▼
seccomp-BPF filter (installed in the tracee)
        ├─ path/stat/exec …  ──► SECCOMP_RET_TRACE ──► xyzroot tracer
        ├─ fake identity …   ──► SECCOMP_RET_ERRNO 0 (no stop at all)
        └─ everything else   ──► SECCOMP_RET_ALLOW (native, no stop)
                                             │
                                             ▼
                       xyzroot tracer (one ptrace supervisor)
                       ├─ virtual path resolver: rootfs + binds + symlinks
                       ├─ exec rewriter: #! scripts, ELF PT_INTERP, argv[0]
                       └─ result fixups: stat uid/gid, getcwd, readlink,
                          getresuid, capget, chdir cache invalidation
```

## Features

- **Virtual root**: the guest's `/` is `-r ROOTFS`. Absolute paths,
  symlinks with absolute targets and `..` are resolved with guest-root
  semantics; `..` is clamped at `/`.
- **Bind mounts**: `-b SRC[:DST][:ro]`. System mounts (`/proc`, `/sys`,
  `/dev`, `/system`, `/apex`, ...) are passthrough so procfs magic links
  and device nodes keep working. Regular binds are resolved inside the
  guest tree. Binds can be read-only (`:ro`).
- **Automatic `/dev/shm`**: a writable directory is provided at
  `/dev/shm` even when host `/dev` has none.
- **Fake root identity**: `getuid`/`geteuid`/`getgid`/`getegid` and
  `getresuid`/`getresgid` report `0`; `set*id`, `setgroups`, `capset` and
  `chown` family return success without changing anything; `stat`/`fstat`/
  `statx` results report uid/gid `0`; `capget` reports full capabilities.
- **Exec support**: `execve`/`execveat` are rewritten for `#!` scripts
  (including an optional interpreter argument) and dynamically linked ELF
  binaries (PT_INTERP), so the guest's own loader is used. On glibc,
  `--argv0` is used so `argv[0]` is preserved. Static and static-PIE ELF
  binaries run directly.
- **All four Android ABIs** (one engine binary per ABI, matching the guest
  rootfs ABI):
  `arm64-v8a` (aarch64), `armeabi-v7a` (arm), `x86` (i386), `x86_64`.
- **Android 8.0 (API 26) minimum**.
- **CLI compatible with the interface xyzterm uses**:

  ```text
  xyzroot [-s] -r ROOTFS [-b SRC:DST[:ro]]... -- CMD [ARGS...]
  ```

  - `-s` starts a new session (`setsid` before exec), like a `setsid`
    prefix in the old invocation.
  - `-b SRC:DST` binds a host directory into the guest; `SRC` alone binds
    it at the same path; `:ro` makes it read-only effective.
  - Exits with the guest command's exit status; `128 + signal` if it dies
    by a signal. An unrunnable command exits `127` (missing) or `126`
    (other exec error) and prints an error on stderr.

## Build

### Host (Linux, same architecture)

```bash
make                 # build/host/xyzroot
```

The host build uses the system C compiler (gcc or clang) and is used by
the test suite.

### Android

Requirements: Android NDK (tested layout: `linux-x86_64` prebuilt toolchain,
NDK r30 / `30.0.16248370`), API 26 is the default.

```bash
make android NDK=/path/to/android-ndk
# or:
./android-build.sh /path/to/android-ndk build/android/jniLibs
```

Outputs:

```text
build/android/jniLibs/arm64-v8a/libxyzroot.so
build/android/jniLibs/armeabi-v7a/libxyzroot.so
build/android/jniLibs/x86/libxyzroot.so
build/android/jniLibs/x86_64/libxyzroot.so
```

By default each file is a normal dynamically linked Android executable
(`PT_INTERP` = `/system/bin/linker64` on 64-bit, `/system/bin/linker` on
32-bit; `DT_NEEDED` = `libc.so`, `libdl.so`), about 40 KB. It is named
`libxyzroot.so` so Android's package extractor ships it with the APK; the
app can `exec` it directly.

Dynamic linking against the device's bionic is deliberate: modern static
bionic aborts on kernels before `MADV_WIPEONFORK` with
`arc4random data MADV_WIPEONFORK failed: Invalid argument`, which breaks
static builds on Android 8-era kernels. Set `XYZROOT_STATIC=1` to build
static `ET_EXEC` binaries instead (useful for running a bionic build on a
Linux host in CI).

Set `XYZROOT_LEGACY_NAME=1` to also write `libtawcroot.so` (a drop-in
filename for apps that still hard-code the old name).

The NDK build uses Android API 26 (`aarch64-linux-android26-clang`,
`armv7a-linux-androideabi26-clang`, `i686-linux-android26-clang`,
`x86_64-linux-android26-clang`). Override with `ANDROID_API=27` etc. if
needed.

Set `XYZROOT_NO_SECCOMP=1` in the environment to force the portable ptrace
fallback (useful for debugging and for benchmarking both modes side by side).

## Test

```bash
make test
```

`make test` builds and runs:

- `tests/unit/test_filter` — verifies the generated seccomp-BPF program
  contains every mapped syscall with the expected action and ends with
  `ALLOW`.
- `tests/unit/test_path` — verifies the path resolver against a temporary
  rootfs tree: rootfs/binds, absolute and relative symlinks, escape
  attempts, `..` clamping, symlink loops, `ENOTDIR`, host-to-guest mapping
  and cache invalidation.
- `tests/run-tests.sh build/host/xyzroot` — 46 end-to-end tests that build a
  throwaway rootfs around a static busybox and run real guest commands:
  confinement, binds, read-only binds, `/dev/shm`, `/proc` magic links,
  scripts, dynamic ELF (glibc loader, `--argv0`), static PIE, threads and
  `fork`, `dirfd`/`fchdir`, stdin/stdout, env, signals and exit codes.

### Verified results on this repository

- Host glibc build (`build/host/xyzroot`): `make test` →
  `filter unit test ok (115 instructions)`, path unit tests ok,
  `46 passed, 0 failed`.
- Android/bionic `arm64-v8a` builds (clang against the NDK r30 sysroot,
  API 26; both dynamic and static) pass the same 46 end-to-end tests →
  `46 passed, 0 failed`, executed on the Android device kernel.
- All four Android ABIs (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`)
  compile and link in both dynamic and static modes.

**Not verified by execution on this arm64 host:** the `armeabi-v7a`,
`x86` and `x86_64` binaries cannot run natively here. `.github/workflows/ci.yml`
covers them: Linux x86_64 runs the host and bionic x86_64 builds through all
46 tests (seccomp fast path and forced ptrace fallback), an i386 smoke test
runs the bionic i386 build, and Android 8.0 / 11 emulators run the dynamic
x86_64 Android build. The seccomp fast path could not be exercised on this
arm64 device because the test environment itself is a sealed seccomp sandbox
that intercepts filter installation (local tests run in the
nested-compatibility path); CI runs it on a real Linux kernel.

## Continuous integration (GitHub Actions)

`.github/workflows/ci.yml` runs on every push to `main`, on pull requests and
manually (`workflow_dispatch`):

| Job | What it verifies |
| --- | --- |
| `host` | Host x86_64 build; both unit test binaries; the 46 end-to-end tests with the seccomp fast path and again with `XYZROOT_NO_SECCOMP=1`; benchmarks native, chroot, proot, tawcroot, xyzroot (seccomp) and xyzroot (forced ptrace fallback). |
| `android-build` | Installs Android NDK r30; builds all four ABIs in dynamic (shipping) and static (Linux-host CI) modes at API 26; verifies every output's ELF type, interpreter and ABI; builds the emulator (musl) and Linux-host (bionic) static guest fixtures. |
| `android-x86-64-test` | Runs the Android/bionic x86_64 static build on the Linux kernel through the full 46-test suite in both seccomp and fallback modes; benchmarks native, chroot, proot, tawcroot, xyzroot (seccomp) and xyzroot (ptrace). |
| `android-x86-32bit-smoke` | Runs the Android/bionic i386 static engine with an i386 static guest on the x86_64 kernel in both modes. |
| `android-emulator` | Boots Android 8.0 (API 26) and Android 11 (API 30) x86_64 emulators and runs the dynamic Android x86_64 engine with a static musl guest in both modes. A static bionic guest is not used on the emulator because static bionic from recent NDKs aborts on Android 8-era kernels (MADV_WIPEONFORK). |

Benchmark results are uploaded as artifacts (`bench-host-x86_64`,
`bench-android-x86-64`) and printed in the run's step summary. The
benchmark table compares native execution, `chroot`, `proot`, `tawcroot`
(built from the xyzterm checkout), `xyzroot` and `xyzroot` with
`XYZROOT_NO_SECCOMP=1` on the same rootfs and the same static busybox
workloads.

## Using xyzroot with xyzterm

xyzterm's current engine is the vendored tawcroot at
`features/terminal/tawcroot/engine`, and the app hard-codes the binary name
`libtawcroot.so` in a few places. xyzroot keeps the same argv contract, so
switching is a matter of shipping the right binary and updating those names:

- `features/terminal/src/main/assets/terminal/sandbox.sh`
  (`TAWCROOT` default)
- `features/terminal/src/main/java/com/xyzterm/exec/SandboxEnv.kt`
  (`TAWCROOT`)
- `features/terminal/src/main/java/com/xyzterm/exec/sandboxProcess.kt`
  (`libtawcroot.so`)
- `features/terminal/src/main/java/com/xyzterm/settings/terminal/terminalChecks.kt`
  (`libtawcroot.so`)

Either point those at `libxyzroot.so`, or build with
`XYZROOT_LEGACY_NAME=1` to get a `libtawcroot.so` alias. xyzterm currently
builds only the `arm64-v8a` flavor; xyzroot already produces all four ABI
outputs, but the app's `abiFilters`/splits still need to include the other
ABIs if you want to ship them. The engine's `minSdk` footprint is 26
(Android 8.0); the app's current `minSdk` is 29.

## Compatibility notes and limits

- **Not a security boundary.** The guest still runs under the Android app's
  uid. xyzroot changes path lookup and fakes identity, it does not grant
  privileges.
- **Engine ABI must match the rootfs ABI.** Use the arm64 engine with an
  arm64 rootfs, the x86 engine with an x86 rootfs, etc. A wrong-ABI guest
  is stopped by the seccomp architecture check (or cannot be traced
  correctly).
- **Identity is always fake root.** There is no tracked "dropped privileges"
  identity like a full proot-style `fake_id0`: `setuid(1000)` is accepted
  but subsequent `getuid()` still reports `0`. Daemons that deliberately
  drop privileges and verify the drop may behave differently.
- **`/proc` is mostly passthrough.** `readlink` results and `getcwd` are
  rewritten to guest paths (`/proc/self/exe`, `/proc/self/cwd`), but
  `/proc/self/maps`, `mountinfo`, and similar files still show host paths.
- **SysV IPC** is not brokered; the guest sees the app's kernel IPC
  namespace (and whatever Android's app seccomp policy allows).
- **Hardlinks** are real kernel hardlinks; the tawcroot `tawcroot:link:`
  token format is not interpreted.
- **`chroot(2)`** is not virtualized.
- **Nested compatibility mode**: when xyzroot itself runs inside another
  seccomp `RET_TRAP` sandbox (as on the test device), it detects the outer
  `SIGSYS` traps, forwards them, and re-applies its translated arguments at
  the signal-delivery stop. This keeps it usable nested; it is slower than
  the production seccomp fast path.
- Nested sandboxes and other ptrace-based debuggers can interfere with
  tracing; xyzroot only traces its own descendants.

## Repository layout

| Path | Contents |
| --- | --- |
| `src/main.c` | CLI, rootfs/bind setup, child spawn, error/exit handling |
| `src/trace.c` | ptrace event loop, seccomp/fallback/nested modes, syscall interception, exec rewriting |
| `src/path.c` | virtual rootfs + bind resolver, symlink walk, cache, host↔guest mapping |
| `src/mem.c` | tracee memory read/write, scratch placement, stat/statx patching |
| `src/syscalls.c` | canonical syscall table per ABI and per-syscall metadata |
| `src/filter.c` | seccomp-BPF program builder and installer |
| `src/elf.c` | shebang and ELF `PT_INTERP` inspection for exec |
| `src/arch.h` | per-ABI register layouts and raw syscall entry |
| `tests/unit/` | filter and path resolver unit tests |
| `tests/fixtures/` | small C guest programs used by the end-to-end tests |
| `tests/emulator/` | static guest programs used by the emulator and 32-bit smoke jobs |
| `tests/run-tests.sh` | 46 end-to-end tests |
| `tests/bench.sh` | benchmark harness comparing native, chroot, proot, tawcroot and xyzroot |
| `android-build.sh` | builds all four Android ABIs with the NDK |
| `.github/workflows/ci.yml` | GitHub Actions build/test/benchmark/emulator jobs |
| `docs/DESIGN.md` | architecture and implementation notes |

## License

xyzroot is an independent implementation. No license file has been added
yet; choose one before distributing the repository.
