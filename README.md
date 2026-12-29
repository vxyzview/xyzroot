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
- `tests/run-tests.sh build/host/xyzroot` — 48 end-to-end tests that build a
  throwaway rootfs around a static busybox and run real guest commands:
  confinement, binds, read-only binds, `/dev/shm`, `/proc` magic links,
  scripts, dynamic ELF (glibc loader, `--argv0`), static PIE, repeated
  same-binary exec, threads and `fork`, `dirfd`/`fchdir`, stdin/stdout, env,
  signals and exit codes. With `XYZROOT_EXPECT_SYSTRAP=1` it also asserts
  `TracerPid: 0` from
  `/proc/self/status`, proving the in-process path has no ptrace tracer.

### Verified results

GitHub Actions run [52571088816](https://github.com/vxyzview/xyzroot/actions/runs/52571088816)
(commit `4e8d062`, all 21 jobs green; both host jobs used **Ubuntu Clang
21.1.8** and **LLD 21.1.8**, Android builds used NDK r30):

- `host` **x86_64** (`ubuntu-latest`):
  - unit tests: `filter unit test ok (209 instructions)`, `systrap filter unit test ok (227 instructions)`, `path unit tests ok`
  - integration tests: **49 passed, 0 failed** in default in-process systrap mode (including `TracerPid: 0` and the repeated same-binary exec test), **48 passed, 0 failed** with `XYZROOT_NO_SYSTRAP=1` (`PTRACE_SEIZE` + seccomp-`RET_TRACE`), and **48 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1` (pure ptrace).
- `host` **aarch64** (`ubuntu-26.04-arm`):
  - unit tests: same unit tests pass.
  - integration tests: **49 passed, 0 failed** in default in-process systrap mode (including `TracerPid: 0`), **48 passed, 0 failed** with `XYZROOT_NO_SYSTRAP=1`, and **48 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1`.
- `host-sanitize` (x86_64):
  - ASan + UBSan unit tests pass.
  - ASan + UBSan integration tests pass in both ptrace modes (**48 passed** each).
  - UBSan-only integration tests pass in default in-process systrap mode (**49 passed**) with `timeout 120`.
- `android-emulator`: **every supported Android API level** was booted and tested in four modes each (default in-process systrap, `XYZROOT_NO_SYSTRAP=1`, `XYZROOT_NO_SECCOMP=1`, and `XYZROOT_DEBUG=1` with debug output checked):
  - x86_64 emulators: **API 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36**
  - x86 (32-bit) emulators: **API 26, 27, 28, 29**
  - Each run covers fake uid/gid, rootfs confinement, absolute symlinks, relative paths after chdir, `/proc/self/exe`, writable `/tmp` and `/dev/shm`, read-write and read-only binds, stat uid/gid patching, fake chown, and fork+exec of the same guest binary.
- Android 8.0 (API 26) is the minimum target.
API 21-25 are not supported by the NDK r30/API-26 build (observed missing bionic symbols `__register_atfork` and `process_vm_readv` on Android 5.0).
- `android-x86-64-test`: Android/bionic x86_64 static engine (linked at `0x20000000`) on the Linux kernel: **49 passed, 0 failed** in default in-process systrap mode (including `TracerPid: 0`), and **48 passed, 0 failed** with `XYZROOT_NO_SECCOMP=1`.
- `android-x86-32bit-smoke`: Android/bionic i386 static engine on the Linux x86_64 kernel with both the i386 static bionic guest and the freestanding i386 guest, in seccomp and ptrace fallback modes: passed.
- `android-build`: all four ABIs (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`) built and verified in dynamic, debug (`-O0 -g`) and static (Linux-host CI) modes at API 26; the freestanding x86_64 emulator guest and freestanding i386 emulator guest compiled with `-Werror`.

All tests and benchmarks were run in GitHub Actions. Only compilation was
checked on the local aarch64 workspace.

## Continuous integration (GitHub Actions)

`.github/workflows/ci.yml` runs on every push to `main`, on pull requests and manually (`workflow_dispatch`):

| Job | What it verifies |
| --- | --- |
| `host` (x86_64 and aarch64) | Builds with Clang/LLD and C23; runs both unit test binaries; runs the end-to-end tests in default in-process systrap mode (`TracerPid: 0` check), `PTRACE_SEIZE` seccomp-TRACE fallback and pure-ptrace fallback; benchmarks native, chroot, proot, tawcroot (x86_64 only) and xyzroot across six workloads. |
| `host-sanitize` | Builds x86_64 engines with ASan+UBSan and UBSan; runs sanitized unit tests, ASan+UBSan ptrace/fallback integration tests and UBSan systrap integration tests. |
| `android-build` | Installs Android NDK r30 (latest stable; r31 is beta); builds all four ABIs in dynamic, debug and static (Linux-host CI) modes at API 26; verifies every output's ELF type and interpreter; compiles freestanding/static guest fixtures with `-Werror`. |
| `android-x86-64-test` | Builds the Android/bionic x86_64 static engine on the Linux kernel and runs the full suite in both in-process systrap mode (`TracerPid: 0`) and forced ptrace fallback; benchmarks all six workloads. |
| `android-x86-32bit-smoke` | Builds and runs the Android/bionic i386 static engine with both static bionic and freestanding i386 guests on the x86_64 kernel in both modes. |
| `android-emulator` | Boots every supported x86_64 API level 26-36 and x86 API level 26-29 and runs the dynamic engine in all three execution modes plus debug logging. |

Benchmark results (20 interleaved runs, median ms/run) from run
[52571088816](https://github.com/vxyzview/xyzroot/actions/runs/52571088816),
built with Clang 21.1.8. The benchmark reports the production mode as
`xyzroot`: on both host architectures it is the in-process
`SIGSYS`/`SECCOMP_RET_TRAP` engine with **no ptrace**.

The six workloads are: `startup` (`/bin/true`), `syscalls` (5000-iteration
shell loop), `paths` (200x `cat /etc/hostname`), `redirects` (1000x shell
redirection open), `find` (10x `find /etc/tree -type f` over 40 files), and
`probe` (compiled `tests/fixtures/benchprobe`, 900x stat/open/readlink).

**Host x86_64 (Ubuntu, Clang 21.1.8, in-process systrap)**

```
bench.sh: arch=x86_64 runs=20
bench.sh: proot invocation: no-seccomp
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   4.00 ms/run  x1.00   (min 4, max 4, mean 4.00)
chroot                  13.00 ms/run  x3.25   (min 13, max 15, mean 13.40)
proot                    9.00 ms/run  x2.25   (min 9, max 10, mean 9.20)
tawcroot                 5.00 ms/run  x1.25   (min 5, max 6, mean 5.05)
xyzroot                  5.00 ms/run  x1.25   (min 5, max 6, mean 5.05)
== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                  12.00 ms/run  x1.00   (min 12, max 13, mean 12.25)
chroot                  20.00 ms/run  x1.67   (min 19, max 22, mean 19.85)
proot                   16.00 ms/run  x1.33   (min 16, max 17, mean 16.05)
tawcroot                11.00 ms/run  x0.92   (min 11, max 12, mean 11.30)
xyzroot                 11.00 ms/run  x0.92   (min 11, max 13, mean 11.25)
== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 149.00 ms/run  x1.00   (min 143, max 158, mean 149.15)
chroot                 148.00 ms/run  x0.99   (min 144, max 162, mean 148.95)
proot                  788.00 ms/run  x5.29   (min 777, max 817, mean 790.95)
tawcroot               289.50 ms/run  x1.94   (min 281, max 1203, mean 336.10)
xyzroot                237.00 ms/run  x1.59   (min 230, max 251, mean 238.05)
== redirects: 1000x shell redirection open /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                  15.00 ms/run  x1.00   (min 14, max 16, mean 15.05)
chroot                  22.00 ms/run  x1.47   (min 21, max 23, mean 21.85)
proot                  288.50 ms/run  x19.23  (min 265, max 317, mean 289.20)
tawcroot                31.00 ms/run  x2.07   (min 30, max 32, mean 30.70)
xyzroot                 19.00 ms/run  x1.27   (min 18, max 20, mean 18.85)
== find: 10x find /etc/tree -type f (40 files) (20 runs interleaved, median ms/run, ratio vs native)
native                  15.50 ms/run  x1.00   (min 15, max 17, mean 15.60)
chroot                  19.00 ms/run  x1.23   (min 19, max 21, mean 19.45)
proot                   73.50 ms/run  x4.74   (min 72, max 77, mean 73.65)
tawcroot                20.00 ms/run  x1.29   (min 19, max 23, mean 19.85)
xyzroot                 21.00 ms/run  x1.35   (min 20, max 23, mean 21.10)
== probe: compiled benchprobe: 900x stat/open/readlink (20 runs interleaved, median ms/run, ratio vs native)
native                   6.00 ms/run  x1.00   (min 6, max 7, mean 6.30)
chroot                  16.00 ms/run  x2.67   (min 15, max 16, mean 15.60)
proot                   95.00 ms/run  x15.83  (min 90, max 103, mean 95.70)
tawcroot                16.00 ms/run  x2.67   (min 15, max 16, mean 15.95)
xyzroot                 11.00 ms/run  x1.83   (min 11, max 12, mean 11.05)
```

**Host aarch64 (Ubuntu 26.04 Arm64, Clang 21.1.8, in-process systrap)**

```
bench.sh: arch=aarch64 runs=20
bench.sh: proot invocation: no-seccomp
bench.sh: TAWCROOT not set; skipping tawcroot
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   4.00 ms/run  x1.00   (min 4, max 5, mean 4.20)
chroot                  13.00 ms/run  x3.25   (min 12, max 14, mean 12.95)
proot                    9.00 ms/run  x2.25   (min 8, max 9, mean 8.55)
xyzroot                  5.00 ms/run  x1.25   (min 5, max 6, mean 5.20)
== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                  13.00 ms/run  x1.00   (min 12, max 14, mean 12.65)
chroot                  19.00 ms/run  x1.46   (min 18, max 20, mean 19.20)
proot                   15.00 ms/run  x1.15   (min 15, max 16, mean 15.40)
xyzroot                 11.00 ms/run  x0.85   (min 11, max 12, mean 11.15)
== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 258.50 ms/run  x1.00   (min 241, max 274, mean 256.45)
chroot                 255.00 ms/run  x0.99   (min 231, max 725, mean 307.60)
proot                  636.50 ms/run  x2.46   (min 622, max 673, mean 640.45)
xyzroot                336.50 ms/run  x1.30   (min 306, max 395, mean 337.10)
== redirects: 1000x shell redirection open /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                  11.00 ms/run  x1.00   (min 10, max 12, mean 10.60)
chroot                  17.00 ms/run  x1.55   (min 16, max 18, mean 17.15)
proot                  184.50 ms/run  x16.77  (min 178, max 188, mean 183.90)
xyzroot                 12.00 ms/run  x1.09   (min 12, max 13, mean 12.35)
== find: 10x find /etc/tree -type f (40 files) (20 runs interleaved, median ms/run, ratio vs native)
native                  19.00 ms/run  x1.00   (min 19, max 22, mean 19.60)
chroot                  22.00 ms/run  x1.16   (min 21, max 23, mean 22.00)
proot                   53.00 ms/run  x2.79   (min 51, max 55, mean 52.70)
xyzroot                 23.00 ms/run  x1.21   (min 22, max 25, mean 23.20)
== probe: compiled benchprobe: 900x stat/open/readlink (20 runs interleaved, median ms/run, ratio vs native)
native                   5.00 ms/run  x1.00   (min 5, max 6, mean 5.10)
chroot                  14.00 ms/run  x2.80   (min 13, max 15, mean 13.85)
proot                   60.00 ms/run  x12.00  (min 57, max 62, mean 59.65)
xyzroot                  8.00 ms/run  x1.60   (min 7, max 8, mean 7.95)
```

tawcroot is omitted on aarch64 because its host Makefile rejects aarch64
(`ABI=host only supports x86_64 hosts`); its aarch64 artifact is an
Android/bionic `libtawcroot.so`, not an Ubuntu host binary. tawcroot also has
no 32-bit ABIs.

**Android/bionic x86_64 static build on the Linux kernel (Clang, in-process systrap)**

```
bench.sh: arch=x86_64 runs=20
bench.sh: proot invocation: no-seccomp
== startup: exec /bin/true (20 runs interleaved, median ms/run, ratio vs native)
native                   3.00 ms/run  x1.00   (min 3, max 5, mean 3.15)
chroot                  10.00 ms/run  x3.33   (min 10, max 12, mean 10.35)
proot                    7.00 ms/run  x2.33   (min 7, max 8, mean 7.05)
tawcroot                 4.00 ms/run  x1.33   (min 4, max 4, mean 4.00)
xyzroot                  5.00 ms/run  x1.67   (min 4, max 5, mean 4.55)
== syscalls: shell loop, 5000 iterations (20 runs interleaved, median ms/run, ratio vs native)
native                  10.00 ms/run  x1.00   (min 10, max 12, mean 10.10)
chroot                  15.00 ms/run  x1.50   (min 15, max 15, mean 15.00)
proot                   12.00 ms/run  x1.20   (min 12, max 14, mean 12.10)
tawcroot                 9.00 ms/run  x0.90   (min 9, max 9, mean 9.00)
xyzroot                 10.00 ms/run  x1.00   (min 10, max 11, mean 10.40)
== paths: 200x cat /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                 179.50 ms/run  x1.00   (min 140, max 727, mean 214.70)
chroot                 173.00 ms/run  x0.96   (min 161, max 534, mean 203.00)
proot                  739.50 ms/run  x4.12   (min 681, max 1710, mean 808.65)
tawcroot               314.50 ms/run  x1.75   (min 278, max 623, mean 336.90)
xyzroot                302.00 ms/run  x1.68   (min 257, max 607, mean 333.15)
== redirects: 1000x shell redirection open /etc/hostname (20 runs interleaved, median ms/run, ratio vs native)
native                  11.00 ms/run  x1.00   (min 11, max 12, mean 11.15)
chroot                  16.50 ms/run  x1.50   (min 16, max 19, mean 16.60)
proot                  221.00 ms/run  x20.09  (min 205, max 247, mean 223.70)
tawcroot                23.00 ms/run  x2.09   (min 22, max 24, mean 23.10)
xyzroot                 15.00 ms/run  x1.36   (min 15, max 17, mean 15.65)
== find: 10x find /etc/tree -type f (40 files) (20 runs interleaved, median ms/run, ratio vs native)
native                  14.00 ms/run  x1.00   (min 13, max 39, mean 17.35)
chroot                  16.00 ms/run  x1.14   (min 15, max 34, mean 18.20)
proot                   59.50 ms/run  x4.25   (min 55, max 83, mean 62.75)
tawcroot                16.50 ms/run  x1.18   (min 16, max 32, mean 18.90)
xyzroot                 21.00 ms/run  x1.50   (min 21, max 35, mean 23.95)
== probe: compiled benchprobe: 900x stat/open/readlink (20 runs interleaved, median ms/run, ratio vs native)
native                   5.00 ms/run  x1.00   (min 5, max 5, mean 5.00)
chroot                  12.00 ms/run  x2.40   (min 12, max 13, mean 12.15)
proot                   72.00 ms/run  x14.40  (min 71, max 79, mean 73.20)
tawcroot                13.00 ms/run  x2.60   (min 12, max 13, mean 12.55)
xyzroot                 10.00 ms/run  x2.00   (min 10, max 11, mean 10.15)
```

What the numbers mean:

- **Zero ptrace overhead is real on both 64-bit host ABIs.** The default
  mode has no tracer process and no ptrace attachment (`TracerPid: 0` is
  asserted by the test suite on x86_64, aarch64 and the bionic x86_64 build).
- **Among syscall-intercepting engines, xyzroot is the fastest on the
  path-heavy workloads.** On host x86_64 it beats tawcroot on `paths` (237
  vs 289.5 ms), `redirects` (19 vs 31 ms) and `probe` (11 vs 16 ms), ties it
  on `startup` (5 vs 5 ms) and `syscalls` (11 vs 11 ms), and trails it by
  1 ms on `find` (21 vs 20 ms).
On bionic x86_64 it beats tawcroot on
  `paths` (302 vs 314.5 ms), `redirects` (15 vs 23 ms) and `probe` (10 vs 13
  ms), while tawcroot is faster on `startup`, `syscalls` and `find`.
On
  aarch64 tawcroot has no runnable host build.
- **Native and chroot remain faster on pure path-heavy work.** Host x86_64
  ratios are 1.25x for startup, 0.92x for the syscall loop, 1.59x for
  `paths`, 1.27x for `redirects`, 1.35x for `find` and 1.83x for `probe`.
  Aarch64 ratios are 1.25x/0.85x/1.30x/1.09x/1.21x/1.60x.
Each translated path
  syscall necessarily incurs a seccomp trap, `SIGSYS` delivery, the handler's
  own raw syscall and `rt_sigreturn`; native does none of that.
Beating
  native/chroot while preserving syscall semantics is not possible; it would
  require skipping guest work or privileged namespaces/chroot.
- **32-bit ABIs (`armeabi-v7a`, `x86`) still use the ptrace engine** and
  are smoke-tested; there is no native 32-bit benchmark runner, so only the
  two 64-bit ABIs (`arm64-v8a`/aarch64 and `x86_64`) have native benchmark
  results.
The shipping Android target is arm64-v8a.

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
- **In-process exec semantics.** On 64-bit ABIs, `execve` is implemented by
  loading the new image in the same process. The engine's `SIGSYS` handler
  remains installed, and guest-installed signal dispositions/alternate signal
  stacks are not reset exactly like a kernel `execve`. `/proc/self/cmdline`,
  `/proc/self/status` and `/proc/self/maps` describe the engine process.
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
| `tests/run-tests.sh` | 48 end-to-end tests (49 with `XYZROOT_EXPECT_SYSTRAP=1`) |
| `tests/bench.sh` | benchmark harness comparing native, chroot, proot, tawcroot and xyzroot |
| `android-build.sh` | builds all four Android ABIs with the NDK |
| `.github/workflows/ci.yml` | GitHub Actions build/test/benchmark/emulator jobs |
| `docs/DESIGN.md` | architecture and implementation notes |

## License

xyzroot is an independent implementation. No license file has been added
yet; choose one before distributing the repository.
