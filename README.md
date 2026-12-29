# xyzroot

**xyzroot** is an independent, rootless `chroot` engine for Android. It runs
a real Linux userland (for example the Debian rootfs shipped with
[xyzterm](https://github.com/vxyzview/xyzterm)) inside an ordinary Android
app: no root, no unlocked bootloader, no custom ROM.

It is written from scratch in C23 + per-ABI syscall/register glue, using
only kernel interfaces (seccomp-BPF, `SIGSYS`, `ptrace` as fallback,
`/proc`), and is built with Clang/LLVM (including LLD on the host build). It does **not** contain code from proot, tawcroot or proot-distro,
and it is not a fork of any of them.

```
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

On x86_64 and aarch64 the default path uses **no ptrace at all**: the engine
loads the guest image in-process, installs a `SECCOMP_RET_TRAP` filter, and
emulates intercepted syscalls from its own `SIGSYS` handler. The ptrace
engine (`PTRACE_SEIZE` + `SECCOMP_RET_TRACE`, or `PTRACE_SYSCALL` when
seccomp is unavailable) remains as a fallback for 32-bit ABIs, nested
seccomp-`RET_TRAP` environments, filter-install failure, and explicit
`XYZROOT_NO_SECCOMP=1` / `XYZROOT_NO_SYSTRAP=1` debugging runs.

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
- **Exec support**: `execve`/`execveat` handle `#!` scripts (including an
  optional interpreter argument), dynamically linked ELF binaries
  (PT_INTERP), static PIE and static ET_EXEC images. In the default
  in-process mode the guest's own dynamic loader is mapped and started
  directly, and `argv[0]` is preserved without `--argv0`. In the ptrace
  fallback, exec is rewritten through the guest's loader (using `--argv0` on
  glibc).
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

The host build uses **Clang** and **LLD** (`-std=gnu23`); install them with
`apt-get install clang lld` or equivalent. It is used by the test suite
and the Linux benchmarks.
The Android build uses the NDK's Clang toolchain.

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
fallback, or `XYZROOT_NO_SYSTRAP=1` to force the `PTRACE_SEIZE` +
seccomp-`RET_TRACE` engine (useful for debugging and for benchmarking both
modes side by side). On 32-bit ABIs the ptrace engine is always used.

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
  `fork`, `dirfd`/`fchdir`, stdin/stdout, env, signals and exit codes. With
  `XYZROOT_EXPECT_SYSTRAP=1` it also asserts `TracerPid: 0` from
  `/proc/self/status`, proving the in-process path has no ptrace tracer.

### Verified results

GitHub Actions run [52550455878](https://github.com/vxyzview/xyzroot/actions/runs/52550455878)
(commit `364f988`, all jobs green; both host jobs used **Ubuntu Clang
21.1.8** and **LLD 21.1.8**, Android builds used NDK r30):

- `host` **x86_64** (`ubuntu-latest`):
  - unit tests: `filter unit test ok`, `path unit tests ok`
  - integration tests: **47 passed, 0 failed** in default in-process systrap mode (including the `TracerPid: 0` assertion), **46 passed, 0 failed** with `XYZROOT_NO_SYSTRAP=1` (`PTRACE_SEIZE` + seccomp-`RET_TRACE`), and **46 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1` (pure ptrace).
- `host` **aarch64** (`ubuntu-26.04-arm`):
  - unit tests: `filter unit test ok`, `path unit tests ok`
  - integration tests: **47 passed, 0 failed** in default in-process systrap mode (including `TracerPid: 0`), **46 passed, 0 failed** with `XYZROOT_NO_SYSTRAP=1`, and **46 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1`.
- `android-x86-64-test`: Android/bionic x86_64 static engine (linked at `0x20000000` so it does not collide with the guest at `0x400000`) on the Linux kernel: **47 passed, 0 failed** in the default in-process systrap mode (including `TracerPid: 0`), and **46 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1`.
- `android-x86-32bit-smoke`: Android/bionic i386 static engine with an i386 static guest: `GUESTTEST_OK` in both seccomp and fallback modes.
- `android-emulator`: Android 8.0 (API 26) and Android 11 (API 30) x86_64 emulators with the **dynamic bionic** x86_64 engine and a freestanding raw-syscall guest: `GUESTTEST_OK`, `XYZROOT_REMOTE_EXIT=0`, `EMULATOR_TEST_OK` in both the default in-process mode and the forced ptrace fallback.
- `android-build`: all four ABIs (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`) built and verified in dynamic (shipping) and static (Linux-host CI) modes at API 26; the freestanding x86_64 emulator guest and static i386 guest fixtures compiled with `-Werror`.

All tests and benchmarks were run in GitHub Actions.  Only compilation was checked on
the local aarch64 workspace.

## Continuous integration (GitHub Actions)

`.github/workflows/ci.yml` runs on every push to `main`, on pull requests and manually (`workflow_dispatch`):

| Job | What it verifies |
| --- | --- |
| `host` (x86_64 and aarch64) | Builds with Clang 21/LLD 21 and C23; runs both unit test binaries; runs the end-to-end tests in default in-process systrap mode (`TracerPid: 0` check), `PTRACE_SEIZE` seccomp-TRACE fallback and pure-ptrace fallback; benchmarks native, chroot, proot, tawcroot (x86_64 only) and xyzroot. |
| `android-build` | Installs Android NDK r30 (latest stable; r31 is beta); builds all four ABIs in dynamic (shipping) and static (Linux-host CI) modes at API 26; verifies every output's ELF type and interpreter; compiles the freestanding x86_64 emulator guest and static i386 guest fixtures with `-Werror`. |
| `android-x86-64-test` | Builds the Android/bionic x86_64 static engine on the Linux kernel and runs the full suite in both in-process systrap mode (`TracerPid: 0`) and forced ptrace fallback; benchmarks native, chroot, proot, tawcroot and xyzroot. |
| `android-x86-32bit-smoke` | Builds and runs the Android/bionic i386 static engine with an i386 static guest on the x86_64 kernel in both modes. |
| `android-emulator` | Boots Android 8.0 (API 26) and Android 11 (API 30) x86_64 emulators and runs the dynamic Android x86_64 engine with a freestanding raw-syscall x86_64 guest in both modes. The guest has no libc so it runs on Android 8.0 kernels where static bionic aborts on `MADV_WIPEONFORK` and distro musl may require AVX2. |

Benchmark results (20 interleaved runs, median ms/run) from run
[52550455878](https://github.com/vxyzview/xyzroot/actions/runs/52550455878),
built with Clang 21.1.8.  The benchmark reports the production mode as
`xyzroot`: on both host architectures it is the in-process
`SIGSYS`/`SECCOMP_RET_TRAP` engine with **no ptrace**.

**Host x86_64 (Ubuntu 26.04, Clang 21.1.8, in-process systrap)**

```
bench.sh: arch=x86_64 runs=20
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   3.00 ms/run  x1.00   (min 3, max 3, mean 3.00)
chroot                  10.00 ms/run  x3.33   (min 10, max 11, mean 10.15)
proot                    7.00 ms/run  x2.33   (min 7, max 8, mean 7.15)
tawcroot                 4.00 ms/run  x1.33   (min 4, max 5, mean 4.05)
xyzroot                  4.00 ms/run  x1.33   (min 4, max 4, mean 4.00)

== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                   8.00 ms/run  x1.00   (min 8, max 8, mean 8.00)
chroot                  15.00 ms/run  x1.88   (min 15, max 16, mean 15.05)
proot                   12.00 ms/run  x1.50   (min 12, max 13, mean 12.05)
tawcroot                 9.00 ms/run  x1.12   (min 9, max 9, mean 9.00)
xyzroot                  9.00 ms/run  x1.12   (min 9, max 9, mean 9.00)

== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 169.00 ms/run  x1.00   (min 133, max 806, mean 256.55)
chroot                 161.50 ms/run  x0.96   (min 132, max 2355, mean 289.75)
proot                  700.00 ms/run  x4.14   (min 640, max 1424, mean 757.25)
tawcroot               298.00 ms/run  x1.76   (min 243, max 989, mean 393.70)
xyzroot                281.00 ms/run  x1.66   (min 238, max 622, mean 327.60)
```

**Host aarch64 (Ubuntu 26.04 Arm64, Clang 21.1.8, in-process systrap)**

```
bench.sh: arch=aarch64 runs=20
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   4.00 ms/run  x1.00   (min 3, max 4, mean 3.95)
chroot                  12.00 ms/run  x3.00   (min 12, max 13, mean 12.15)
proot                    8.00 ms/run  x2.00   (min 8, max 9, mean 8.05)
xyzroot                  5.00 ms/run  x1.25   (min 4, max 5, mean 4.75)

== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                  10.00 ms/run  x1.00   (min 10, max 11, mean 10.10)
chroot                  19.00 ms/run  x1.90   (min 18, max 19, mean 18.75)
proot                   15.00 ms/run  x1.50   (min 15, max 16, mean 15.05)
xyzroot                 11.00 ms/run  x1.10   (min 11, max 12, mean 11.05)

== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 246.00 ms/run  x1.00   (min 233, max 269, mean 246.75)
chroot                 241.50 ms/run  x0.98   (min 229, max 440, mean 251.80)
proot                  641.50 ms/run  x2.61   (min 629, max 804, mean 651.65)
xyzroot                319.00 ms/run  x1.30   (min 305, max 335, mean 318.95)
```

tawcroot is omitted on aarch64 because its host build currently rejects aarch64
(`ABI=host only supports x86_64 hosts`).

**Android/bionic x86_64 static build on the Linux kernel (Clang, in-process systrap)**

```
bench.sh: arch=x86_64 runs=20
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   4.00 ms/run  x1.00   (min 4, max 4, mean 4.00)
chroot                  12.00 ms/run  x3.00   (min 12, max 14, mean 12.45)
proot                    8.00 ms/run  x2.00   (min 8, max 9, mean 8.35)
tawcroot                 5.00 ms/run  x1.25   (min 4, max 5, mean 4.95)
xyzroot                  6.00 ms/run  x1.50   (min 5, max 8, mean 5.75)

== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                  11.00 ms/run  x1.00   (min 11, max 12, mean 11.05)
chroot                  19.00 ms/run  x1.73   (min 19, max 20, mean 19.20)
proot                   16.00 ms/run  x1.45   (min 16, max 17, mean 16.05)
tawcroot                12.00 ms/run  x1.09   (min 12, max 12, mean 12.00)
xyzroot                 15.00 ms/run  x1.36   (min 14, max 20, mean 15.45)

== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 144.50 ms/run  x1.00   (min 139, max 165, mean 146.75)
chroot                 144.00 ms/run  x1.00   (min 138, max 161, mean 146.00)
proot                  765.50 ms/run  x5.30   (min 748, max 815, mean 767.10)
tawcroot               270.00 ms/run  x1.87   (min 264, max 287, mean 271.00)
xyzroot                281.00 ms/run  x1.94   (min 274, max 311, mean 283.25)
```

What the numbers mean:

- **Zero ptrace overhead is real on both 64-bit host ABIs.**  The default
  mode has no tracer process and no ptrace attachment (`TracerPid: 0` is
  asserted by the test suite on x86_64, aarch64 and the bionic x86_64 build).
  The guest runs in the engine process itself; exec is handled by the
  in-process ELF loader.
- **xyzroot beats tawcroot on path-heavy work on x86_64 and ties it on
  startup/syscall-only work** (281 vs 298 ms paths; 4 vs 4 ms startup; 9 vs
  9 ms syscall loop).  On the bionic static CI build tawcroot was slightly
  ahead in this run (270 vs 281 ms paths), so the two engines are in the
  same performance class rather than one dominating every run.
- **Native and chroot remain faster than every intercepting sandbox.**  On
  the aarch64 runner xyzroot is 1.25x native on startup, 1.10x on the
  syscall-only loop and 1.30x on the path workload; on x86_64 it is
  1.33x/1.12x/1.66x.  Each translated path syscall necessarily incurs a
  seccomp trap, `SIGSYS` delivery, the handler's own raw syscall, and
  `rt_sigreturn`; native does none of that.  Beating native while preserving
  syscall semantics would require skipping guest work or using privileged
  namespaces/chroot, which are unavailable to an unprivileged Android app
  (and are denied on the GitHub runners: `kernel.apparmor_restrict_unprivileged_userns=1`).
- **32-bit ABIs (`armeabi-v7a`, `x86`) still use the ptrace engine** and are
  smoke-tested; there is no native 32-bit benchmark runner, so only the two
  64-bit ABIs (`arm64-v8a`/aarch64 and `x86_64`) have native benchmark
  results.  The shipping Android target is arm64-v8a.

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
