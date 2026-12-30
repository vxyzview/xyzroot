# xyzroot

**A rootless Linux userland for Android, built from scratch in C23.**

xyzroot runs a real Linux rootfs inside an ordinary Android app — no root, no unlocked bootloader, no custom ROM. It is a clean-room implementation: no code from proot, tawcroot or proot-distro, and it is not a fork of any of them.

[![CI](https://img.shields.io/github/actions/workflow/status/vxyzview/xyzroot/ci.yml?branch=main&label=CI)](https://github.com/vxyzview/xyzroot/actions/workflows/ci.yml)
[![License: Apache-2.0 OR MIT OR GPL-3.0-or-later](https://img.shields.io/badge/License-Apache--2.0%20OR%20MIT%20OR%20GPL--3.0--or--later-blue.svg)](LICENSE)
[![C23](https://img.shields.io/badge/Language-C23-blue.svg)](#build)
[![Android API 26+](https://img.shields.io/badge/Android-API%2026%2B-3DDC84.svg)](#supported-platforms)

> **Security model:** xyzroot is a path-translation and identity-faking engine, not a security boundary. The guest still runs with the app's uid. See [SECURITY.md](SECURITY.md).

## Why xyzroot

Android apps cannot call `chroot(2)` or mount a rootfs. xyzroot gives a guest its own virtual root by resolving paths in userspace, while keeping the guest a normal process on the device.

On **x86_64, aarch64 and arm32 (`armeabi-v7a`)**, the default path uses **no ptrace at all**: the engine loads the guest image in-process, installs a `SECCOMP_RET_TRAP` filter, and handles intercepted syscalls in its own `SIGSYS` handler.
The ptrace engine remains as a fallback for 32-bit x86, nested sandboxes, filter-install failure, and debugging.

## Highlights

- **Virtual root** — `-r ROOTFS`; absolute paths, absolute symlinks and `..` are resolved with guest-root semantics, with `..` clamped at `/`.
- **Binds** — `-b SRC[:DST][:ro]`; system mounts (`/proc`, `/sys`, `/dev`, `/system`, `/apex`, ...) pass through.
- **Automatic `/dev/shm`** — writable even when the host has none.
- **Fake root** — uid/gid return `0`; `set*id`, `setgroups`, `capset` and `chown` succeed harmlessly; `stat`/`fstat`/`statx` report `0`; `capget` reports full capabilities.
- **Exec** — `#!` scripts, `PT_INTERP` dynamic ELF, static PIE, static ET_EXEC, and `argv[0]` preservation.
- **Four Android ABIs** — `arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`.
- **Android 8.0 (API 26) minimum**.
- **Zero-ptrace default on x86_64, aarch64 and arm32** (`TracerPid: 0` is asserted in CI, including on Android x86_64 emulators).
- **Fast benchmarked paths** — beating the other intercepting sandbox on path-heavy workloads (see [Performance](#performance)).

## Quick start

### Host build (Linux, same architecture)

Requirements: **Clang** and **LLD** with C23 support (`apt-get install clang lld`).

```bash
make                    # build/host/xyzroot
make unit               # unit tests
make test               # unit + end-to-end tests
```

### Android build

Requirements: Android NDK r30 (`30.0.16248370`) or compatible, API 26 default.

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

Each is a normal dynamically linked Android executable named `libxyzroot.so` so Android's package extractor ships it with the APK. It links against the device's bionic; static bionic breaks on older kernels because of `MADV_WIPEONFORK`.

Useful build options:
- `XYZROOT_STATIC=1` — static `ET_EXEC` binaries (for Linux-host CI).
- `XYZROOT_LEGACY_NAME=1` — also emit `libtawcroot.so`.
- `ANDROID_API=27` — override the API 26 target.
- `ANDROID_OPT='-O0 -g'` — debug build.

### Run

```text
xyzroot [-s] -r ROOTFS [-b SRC:DST[:ro]]... -- CMD [ARGS...]
```

- `-s` starts a new session (`setsid`).
- `-b SRC:DST` binds a host directory at a guest path; omit `:DST` to bind at the same path; `:ro` makes it read-only.
- Exit status is the guest command's status, `128 + signal` on signal death, `127` for a missing command, `126` for other exec errors.

Debugging environment:
- `XYZROOT_NO_SECCOMP=1` — force the portable ptrace fallback.
- `XYZROOT_NO_SYSTRAP=1` — force `PTRACE_SEIZE` + seccomp-`RET_TRACE`.
- `XYZROOT_DEBUG=1` — verbose engine tracing.

On 32-bit **x86** (`x86`/i386) the ptrace engine is used.
32-bit **ARM** (`armeabi-v7a`) uses the in-process systrap engine and falls back to ptrace if needed; ARM32 is also tested natively via AArch32 compatibility on the arm64 runner.

## Architecture

```text
Guest process (your rootfs, e.g. Debian arm64)
        │ syscall
        ▼
seccomp-BPF filter (installed in the engine process)
        ├─ path/stat/exec …  ──► SECCOMP_RET_TRAP ──► in-process SIGSYS handler
        ├─ fake identity …   ──► SECCOMP_RET_ERRNO 0 (no stop at all)
        └─ everything else   ──► SECCOMP_RET_ALLOW (native, no stop)
                                             │
                                             ▼
                       xyzroot engine (same process as the guest)
                       ├─ in-process ELF loader: ET_EXEC/ET_DYN, PT_INTERP,
                       │  static PIE, #! scripts
                       ├─ virtual path resolver: rootfs + binds + symlinks
                       └─ result fixups: stat uid/gid, getcwd, readlink,
                          getresuid, capget, chdir cache invalidation
```

## Supported platforms

| Target | Status |
| --- | --- |
| Android `arm64-v8a` / `aarch64` | supported; native aarch64 Linux host tested; Android build verified (no arm64 Android emulator runner in CI) |
| Android `x86_64` | supported; emulator-tested API 26–36 in all modes |
| Android `armeabi-v7a` / `arm` | supported with in-process systrap (ptrace fallback); host arm32 tested via AArch32 compatibility; Android build verified |
| Android `x86` / `i386` | supported via ptrace fallback; emulator-tested API 26–29 |
| Android API level | **26 minimum**; API 26–36 (`x86_64`), API 26–29 (`x86`); API 21–25 fail on missing API-26 bionic symbols |
| Linux host build | `x86_64`, `aarch64`, and 32-bit ARM (AArch32 compatibility) tested |

## Verification

All tests and benchmarks run in GitHub Actions. A full green run including ARM32 is [52858430797](https://github.com/vxyzview/xyzroot/actions/runs/52858430797) (commit `d99314d`, 22 jobs; the host-arm32 job ran on a Neoverse-N2 runner with AArch32 support). The host-arm32 job probes AArch32 execution first and reports a notice instead of failing on CPUs without AArch32 (for example Neoverse-V3).

- Host x86_64 and aarch64: unit tests; **66/66** systrap; **63/63** `PTRACE_SEIZE` fallback; **64/64** pure ptrace; `TracerPid: 0` asserted.
- Host arm32 (AArch32 compatibility on the arm64 runner): arm32 unit tests; **default systrap, `XYZROOT_NO_SYSTRAP=1` and `XYZROOT_NO_SECCOMP=1`** all print `GUESTTEST_OK`, including in-process fork+exec, read-only binds and `TracerPid: 0` in default systrap mode.
- Sanitizers: ASan+UBSan unit tests; ASan+UBSan **63/63** and **64/64** on the ptrace modes; UBSan **66/66** on systrap.
- Android x86_64 emulators: **every API level 26–36**, each in default systrap (`TracerPid: 0`), `XYZROOT_NO_SYSTRAP=1`, `XYZROOT_NO_SECCOMP=1` and `XYZROOT_DEBUG=1`.
- Android x86 emulators: **API 26–29**, each in all four modes.
- Android/bionic x86_64 static build on the Linux kernel: **66/66** systrap, **64/64** forced ptrace.
- Android i386 Linux-host smoke: static bionic guest and freestanding i386 guest.
- Android build: all four ABIs in dynamic, debug (`-O0 -g`) and static modes.
- All builds use `-Wall -Wextra -Werror -Wdeprecated-declarations`.

Only compilation was checked on the local aarch64 workspace; runtime verification is from GitHub Actions.

## Performance

Raw 20-run medians from a full green run ([52729735457](https://github.com/vxyzview/xyzroot/actions/runs/52729735457)), using `tests/bench.sh <xyzroot-binary> 20`. Host and Android builds use LTO; the seccomp filter uses an O(log n) BPF decision tree and the path resolution cache is 2-way set-associative with 4096 entries:

**Host x86_64**

| Workload | native | chroot | proot | tawcroot | xyzroot |
| --- | ---: | ---: | ---: | ---: | ---: |
| startup | 3 | 10 | 7 | 4 | 4 |
| syscalls | 11 | 16 | 14 | 10 | 10 |
| paths | 178.5 | 180.5 | 933.5 | 286.5 | 232 |
| redirects | 8 | 14 | 339.5 | 15 | 10 |
| find | 12 | 17 | 81.5 | 15 | 17 |
| probe | 4 | 11 | 88 | 8 | 6 |

**Host aarch64**

| Workload | native | chroot | proot | xyzroot |
| --- | ---: | ---: | ---: | ---: |
| startup | 2 | 6 | 4 | 2 |
| syscalls | 8 | 11 | 10 | 7 |
| paths | 92 | 90.5 | 401 | 127 |
| redirects | 6 | 10 | 162 | 8 |
| find | 7 | 11 | 37 | 12 |
| probe | 3 | 7 | 48.5 | 5 |

**Host arm32 (AArch32 compatibility on the arm64 runner; `bench.sh` prints `arch=aarch64` because `uname -m` is the host)**

| Workload | native | chroot | xyzroot |
| --- | ---: | ---: | ---: |
| startup | 3 | 11 | 4 |
| syscalls | 15 | 21 | 14 |
| paths | 138 | 134 | 177 |
| redirects | 10 | 16 | 12 |
| find | 11 | 16 | 17 |
| probe | 4 | 12 | 8 |

In this run xyzroot is faster than both `tawcroot` and `proot` on `paths`, `redirects`, and `probe` on x86_64; `tawcroot` is faster on `find`. On aarch64 xyzroot is faster than `proot` on every workload. It does **not** beat native or chroot on pure path-heavy work: every intercepted path syscall necessarily costs a seccomp trap, `SIGSYS` delivery, a raw syscall, and signal return.
tawcroot has no runnable aarch64 host build and no 32-bit ABIs.
32-bit x86 still uses the ptrace fallback; 32-bit ARM has systrap and is benchmarked above.

## Compatibility notes and limits

- **Not a security boundary.** The guest runs under the Android app's uid. xyzroot changes path lookup and fakes identity; it does not grant privileges.
- **Engine ABI must match the rootfs ABI.** Use the arm64 engine with an arm64 rootfs, x86 with x86, etc.
- **Identity is always fake root.** `setuid(1000)` is accepted but later `getuid()` still reports `0`; daemons that verify a privilege drop may behave differently.
- **`/proc` is mostly passthrough.** `readlink` results and `getcwd` are rewritten to guest paths (`/proc/self/exe`, `/proc/self/cwd`), but `/proc/self/maps`, `mountinfo` and similar files still show host paths.
- **In-process exec semantics.** On 64-bit ABIs, `execve` loads the new image in the same process. Sibling threads are stopped, caught signal handlers are reset to their default dispositions, descriptors marked `FD_CLOEXEC` are closed, and static read-only segments are remapped from the file on reuse. The engine's `SIGSYS` handler remains installed. `/proc/self/cmdline`, `/proc/self/status` and `/proc/self/maps` describe the engine process.
- **SIGSYS protection.** The engine keeps `SIGSYS` unblocked and cannot have its handler replaced by the guest; guest-visible `rt_sigaction`/`rt_sigprocmask` state for `SIGSYS` is shadowed.
- **Hard links under Android SELinux.** If `link()`/`linkat()` is denied with `EACCES`/`EPERM`, xyzroot falls back to copying the file and reports the logical `st_nlink` count through `stat`/`statx`. The content and mode are preserved, but inode identity and other metadata are not.
- **Alternate signal stack.** The engine's `SIGSYS` handler runs on the guest's normal stack, and in-process exec disables the guest alternate signal stack.
- **SysV IPC** is not brokered; the guest sees the app's kernel IPC namespace and Android's seccomp policy.
- **Hardlinks** are real kernel hardlinks; the tawcroot `tawcroot:link:` token format is not interpreted.
- **`chroot(2)`** is not virtualized.
- **Nested compatibility mode**: inside another seccomp `RET_TRAP` sandbox, xyzroot detects the outer `SIGSYS` traps, forwards them, and re-applies translated arguments at the signal-delivery stop. If an outer `RET_TRAP` filter blocks a syscall that xyzroot's in-process handler re-issues, the nested `SIGSYS` now makes that inner syscall return `ENOSYS` instead of terminating the guest. This is slower than the default in-process path.
- Nested sandboxes and other ptrace-based debuggers can interfere; xyzroot only traces its own descendants.

## Use with xyzterm

xyzterm's current engine is the vendored tawcroot and the app hard-codes the
binary name `libtawcroot.so` in a few places:

- `features/terminal/src/main/assets/terminal/sandbox.sh` (`TAWCROOT` default)
- `features/terminal/src/main/java/com/xyzterm/exec/SandboxEnv.kt` (`TAWCROOT`)
- `features/terminal/src/main/java/com/xyzterm/exec/sandboxProcess.kt` (`libtawcroot.so`)
- `features/terminal/src/main/java/com/xyzterm/settings/terminal/terminalChecks.kt` (`libtawcroot.so`)

Either point those at `libxyzroot.so`, or build with
`XYZROOT_LEGACY_NAME=1` to get a `libtawcroot.so` alias.
xyzterm currently
builds only the `arm64-v8a` flavor; xyzroot produces all four ABIs, but the
app's `abiFilters`/splits must include them if you want to ship them.
The
engine's minimum target is API 26; xyzterm's current `minSdk` is 29.

## Documentation

| Document | Purpose |
| --- | --- |
| [SECURITY.md](SECURITY.md) | Security policy and what xyzroot does/does not protect |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Build, test, style and pull-request workflow |
| [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) | Contributor Covenant 2.1 |
| [SUPPORT.md](SUPPORT.md) | Where to get help |
| [CHANGELOG.md](CHANGELOG.md) | Project history |

## Project layout

| Path | Contents |
| --- | --- |
| `src/main.c` | CLI, rootfs/bind setup, child spawn, error/exit handling |
| `src/trace.c` | ptrace loop, seccomp/fallback/nested/systrap modes, syscall interception, exec |
| `src/loader.c` | In-process ELF loader and guest stack/auxv construction |
| `src/path.c` | Virtual rootfs/bind resolver, symlink walk, cache, host↔guest mapping |
| `src/mem.c` | Tracee memory read/write, scratch placement, stat/statx patching |
| `src/syscalls.c` | Canonical syscall table and per-syscall metadata |
| `src/filter.c` | seccomp-BPF builder and installer |
| `src/elf.c` | Shebang and ELF `PT_INTERP` inspection |
| `src/arch.h` | Per-ABI register layouts, TLS and raw syscall entry |
| `tests/unit/` | Filter and path resolver unit tests |
| `tests/fixtures/` | Guest programs for integration tests and benchmarks |
| `tests/emulator/` | Freestanding/static guests for emulator and 32-bit tests |
| `tests/run-tests.sh` | End-to-end test suite |
| `tests/bench.sh` | Benchmark harness (six workloads) |
| `android-build.sh` | Builds all four Android ABIs with the NDK |
| `.github/workflows/ci.yml` | GitHub Actions build, test, sanitizer and emulator matrix |

## License

xyzroot is triple-licensed under your choice of **Apache-2.0**, **MIT**, or **GPL-3.0-or-later**.
See [LICENSE](LICENSE), [LICENSE-APACHE](LICENSE-APACHE), [LICENSE-MIT](LICENSE-MIT) and [LICENSE-GPL-3.0](LICENSE-GPL-3.0).
