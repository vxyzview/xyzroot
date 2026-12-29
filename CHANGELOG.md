# Changelog

All notable changes to xyzroot are documented here.
The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- In-process `SECCOMP_RET_TRAP` + `SIGSYS` execution mode (zero ptrace) on x86_64 and aarch64.
- In-process ELF loader supporting ET_EXEC, ET_DYN, static PIE, PT_INTERP and `#!` chains.
- Native aarch64 GitHub Actions runner and benchmarks.
- Six benchmark workloads, including the compiled `benchprobe` fixture.
- Full Android emulator matrix for every supported API level and both x86_64/x86, plus debug logging and fallback modes.
- ASan/UBSan CI job.
- MIT License and GitHub community health files.

### Changed

- Host and Android builds use Clang/LLVM; host links with LLD and compiles as C23 (`-std=gnu23`).
- Android dynamic engine keeps SysV `DT_HASH` for Android 5.x linker compatibility.
- Same-file static execs reuse read-only code pages, cache parsed ELF metadata, reset writable segments with `madvise(MADV_DONTNEED)` and reuse two guest stacks; x86_64 uses FSGSBASE TLS switching when available.
- Filter fast-allows common non-intercepted syscalls.
- Fixed overlapping `memcpy` in path resolution, loader error handling, and aarch64 syscall-skip handling.

### Known limitations

- 32-bit ABIs still use the ptrace fallback.
- Native and chroot remain faster on path-heavy workloads; xyzroot cannot beat native while preserving full syscall interception.
- tawcroot has no runnable aarch64 host build.
