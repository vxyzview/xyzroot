# Changelog

All notable changes to xyzroot are documented here.
The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- In-process `SECCOMP_RET_TRAP` + `SIGSYS` execution mode (zero ptrace) on x86_64 and aarch64, with native x86_64 and aarch64 host tests and benchmarks.
- In-process ELF loader supporting ET_EXEC, ET_DYN, static PIE, PT_INTERP and `#!` chains.
- Native aarch64 GitHub Actions runner and benchmarks.
- Six benchmark workloads, including the compiled `benchprobe` fixture.
- Full Android emulator matrix for every supported API level on x86_64, plus debug logging and fallback modes; the default mode asserts `TracerPid: 0` on every emulator.
- ASan/UBSan CI job.
- Apache-2.0, MIT and GPL-3.0-or-later licensing and GitHub community health files.

### Changed

- Host and Android builds use Clang/LLVM; host links with LLD and compiles as C23 (`-std=gnu23`).
- Android dynamic engine keeps SysV `DT_HASH` for Android 5.x linker compatibility.
- Same-file static execs reuse read-only code pages, cache parsed ELF metadata, reset writable segments with `madvise(MADV_DONTNEED)` and reuse two guest stacks; x86_64 uses FSGSBASE TLS switching when available.
- Filter fast-allows common non-intercepted syscalls.
- Systrap skips the 64-bit ptrace-seccomp stat/readlink synthesis checks in systrap mode.
- Path resolution cache is now 2-way set-associative (4096 entries), the seccomp filter uses an O(log n) BPF decision tree, and host/Android builds enable LTO (`-fno-plt` on host). Fault-safe direct memory copies avoid `process_vm_readv/writev` on valid self addresses while preserving `EFAULT` behavior for invalid guest pointers; the handler chains over a runtime-installed `SIGSEGV`/`SIGBUS` handler (such as Android bionic's debuggerd handler) so direct copies also stay enabled on Android. Readlink post-processing avoids a duplicate host readlink and guest write when the mapped result is unchanged.
- Systrap handlers now run concurrently across guest threads with per-thread syscall state and guarded-copy contexts, while exec remains serialized; fork children reset inherited engine locks/state on first trap. The path cache is sharded and generation-invalidated, with a resolved directory prefix cache. The seccomp filter has a small fast-allow prefix for `rt_sigreturn`, `read`, `write`, `close` and `futex`. Hot paths use raw `stat`/`readlink`/`process_vm_*` syscalls and pure path joins so concurrent handlers do not share engine libc TLS writes.
- Systrap handles nested `SIGSYS` from an outer `SECCOMP_RET_TRAP` filter by returning `ENOSYS` for the blocked inner syscall instead of terminating the process.
- Systrap also fast-paths `fstat` (uid/gid patch only), reuses one register capture per trap, tracks nested `SIGSYS` state per thread instead of a global active table, and only invalidates the path cache when a mutation can change symlink/directory resolution. The path cache is shared across fork children and executable files are opened once per exec.
- Upstreamed xyzterm integration fixes: SIGSYS is unblocked and cannot be replaced or blocked by the guest (with a shadowed query mask), hard-link failures under SELinux fall back to a copy with emulated `st_nlink` values, in-process exec closes `FD_CLOEXEC` descriptors, `CLONE_VFORK` uses a null child stack, and the SIGSYS handler no longer uses or claims the guest alternate signal stack.
- Whole-repo audit hardening: fault-safe self memory access, statx uid/gid at the correct offsets, guest getcwd synthesis, full-path readlink mapping, ELF32/64 overflow and PT_INTERP validation, x32 and legacy syscall filter coverage, clone3 ENOSYS fallback, root-bind path resolution, ptrace-fallback error propagation, and long argv/env string support.
- Seccomp hot intercepted syscalls are matched before the generic table scan, and executable-IP ranges within one 4GB window use a shorter BPF check.
- Fixed overlapping `memcpy` in path resolution, loader error handling, aarch64 syscall-skip handling, Android bionic-linker SIGSYS detection, and SELinux-safe executable segment mapping.
- Startup no longer zeroes the ~22 MB path cache: anonymous `mmap`/BSS is already zero, and empty entries are rejected by generation. All trap-path path/exec buffers now live in per-thread scratch instead of the signal stack, reducing SIGSYS handler stack use from 96–128 KB to under 4 KB and fixing Go programs with small stacks.
- The path-cache generation is shared across engine processes through `$XYZROOT_CACHE_DIR/xyzroot.cache.gen` (default `<rootfs>/.xyzroot-cache.gen`), so a guest mutation in one terminal tab invalidates the caches of the other tabs without wiping their arrays.
- CI benchmarks compare against tawcroot again, built from pinned `wmww/tawc` commit `dbbb0028b95c229b61c32f65f5d3138e68b210e1` on x86_64 Linux.
- The seccomp filter now checks the syscall decision before the engine-IP allowlist, so non-intercepted syscalls (read/write/close/futex and CPU/pipe workloads) do not pay engine-range comparisons. Hot-path path/stat validation uses raw syscalls instead of libc wrappers.
- Added `tests/unixbench.sh` and a manual `UnixBench` GitHub Actions workflow for running the same UnixBench tree natively and under xyzroot with rootfs `/` (identity translation), so the overhead of syscall interception can be measured directly.

### Removed

- 32-bit ARM (`armeabi-v7a`) and 32-bit x86 (`x86`/i386) support. xyzroot now supports only the 64-bit Android ABIs `arm64-v8a` and `x86_64`.

### Known limitations

- Native and chroot remain faster on path-heavy workloads; xyzroot cannot beat native while preserving full syscall interception.
- tawcroot has no runnable aarch64 host build.
