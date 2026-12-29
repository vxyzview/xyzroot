# xyzroot design

## Goal

Run an arbitrary Linux userland from an unprivileged Android app process,
with the same observable contract as a `chroot`/bind-mount setup:

- the guest's `/` is a directory tree (`-r ROOTFS`);
- host directories can be mounted into the guest (`-b SRC:DST[:ro]`);
- the guest sees uid/gid 0 and can run `#!` scripts and dynamically linked
  ELF binaries;
- the guest cannot reach paths outside the virtual tree;
- everything is implemented in user space with kernel facilities available
  to an ordinary app (no root, no user namespace, no `mount(2)`).

Performance matters because this is an interactive terminal. The design
minimizes the number of syscalls that cross the tracer boundary.

## Language and ABI choice

The implementation is **C23 (`gnu23`) plus inline assembly for raw syscall
entry**, built with **Clang/LLVM** (host builds link with LLD; Android builds
use the NDK's Clang/LLD, currently NDK r30, the latest stable NDK). Reasons:

- The core interface is the Linux syscall/register/ptrace ABI. C gives
  direct access to `struct user_regs_struct`, kernel uapi headers and exact
  register layouts without a runtime or FFI.
- The Android NDK ships a complete C toolchain for all four Android ABIs
  (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`). Rust and other languages
  need extra target toolchains/linkage, and the target has to match the
  guest rootfs ABI; a small C binary is the smallest and most predictable
  artifact.
- Only the syscall instruction and the register accessors need assembly.
  Everything else is portable C and is compiled once per ABI.
- The shipped Android engine is a small dynamically linked executable
  (`PT_INTERP` = `/system/bin/linker64`/`linker`, `DT_NEEDED` = `libc.so`,
  `libdl.so`) so it can be exec'd from the app's native library directory
  without a JVM. Dynamic bionic also avoids `MADV_WIPEONFORK` assumptions
  of recent static bionic on Android 8-era kernels. `XYZROOT_STATIC=1`
  produces static `ET_EXEC` binaries for Linux-host CI runs; 64-bit static
  CI engines are linked at `0x20000000` so the in-process loader can map an
  ET_EXEC guest at the conventional `0x400000` address.

No source code is taken from proot, tawcroot or proot-distro. The engine
only uses documented kernel interfaces.

## Execution modes

On x86_64 and aarch64 the normal path is `MODE_SYSTRAP`: there is no tracer
process and no ptrace attachment.  `loader.c` maps the guest ELF (and its
`PT_INTERP` loader, or a `#!` interpreter chain) into the engine process,
builds the initial stack and auxiliary vector, installs a `SIGSYS` handler,
installs a seccomp-BPF filter whose intercepted entries return
`SECCOMP_RET_TRAP`, and jumps to the guest entry point.  Executed guest
`execve`/`execveat` calls are handled by the same loader without a kernel
exec, so the handler survives across exec.

The ptrace engine remains as a fallback.  In that path the tracer forks a
child, the child stops with `SIGSTOP`, the tracer sets ptrace options
(`PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK |
PTRACE_O_TRACECLONE | PTRACE_O_TRACEEXEC | PTRACE_O_TRACESECCOMP |
PTRACE_O_EXITKILL`), and the child proceeds.  The child installs the
seccomp-BPF filter first.  On 64-bit ABIs the parent normally attaches with
`PTRACE_SEIZE` (no `PTRACE_O_TRACEEXEC`) and releases the child, so the first
stop is the `PTRACE_EVENT_SECCOMP` for the guest `execve` itself and
successful execs generate no ptrace exec-event stop.  It falls back to
`PTRACE_TRACEME` + `SIGSTOP` + `PTRACE_SYSCALL` (with
`PTRACE_O_TRACEEXEC`) on 32-bit ABIs, when a `SIGSYS` handler already exists
(outer `RET_TRAP` sandbox), when filter installation fails, or when
`XYZROOT_NO_SECCOMP=1` is set.

| Mode | How it is chosen | Tracing strategy |
| --- | --- | --- |
| `MODE_SYSTRAP` | default on x86_64/aarch64 (unless `XYZROOT_NO_SYSTRAP=1`, `XYZROOT_NO_SECCOMP=1`, an outer `SIGSYS` handler exists, or the initial mapping fails) | engine and guest share one process; intercepted syscalls raise `SIGSYS` via `SECCOMP_RET_TRAP` and are emulated in-process; simple fake identity syscalls use `SECCOMP_RET_ERRNO` 0 and never signal |
| `MODE_SECCOMP` | 64-bit fallback when systrap is disabled or the initial mapping cannot be used (for example static engine at a conflicting address), or the nested path is not taken | only intercepted syscalls trap (`SECCOMP_RET_TRACE`); simple fake identity syscalls use `SECCOMP_RET_ERRNO` with data 0 and never stop |
| `MODE_PTRACE` | no seccomp trap and no outer trap (filter installation unavailable or `XYZROOT_NO_SECCOMP=1`) | every syscall traced with `PTRACE_SYSCALL`, still fully correct |
| `MODE_NESTED` | the first relevant stop is a seccomp `SIGSYS` from an outer `RET_TRAP` sandbox | trace every syscall, forward the outer `SIGSYS`, re-apply translated arguments at the signal-delivery stop, bypass translation while the outer handler runs |

### In-process systrap mode (`MODE_SYSTRAP`)

The engine becomes the guest:

1. `main()` calls `xyz_try_systrap_main()` on 64-bit ABIs.  It records the
   engine's executable mappings, saves the engine TLS pointer, allocates an
   alternate signal stack and installs a `SIGSYS` handler.
2. `loader.c` resolves the initial guest path, parses the ELF and `#!` chain,
   maps `PT_LOAD` segments for the main image and its `PT_INTERP` (or static
   PIE), builds a fresh stack containing `argc`, `argv`, `envp` and an
   auxiliary vector derived from the engine's own auxv, and returns the guest
   entry point and stack pointer.  `xyzroot` itself is a PIE on 64-bit, so its
   mappings do not collide with the conventional `0x400000` ET_EXEC guest;
   static CI engines are linked at `0x20000000` for the same reason.
3. The engine installs the trap filter and jumps to the guest entry.  The
   filter allows syscalls whose `seccomp_data.instruction_pointer` is in one
   of the engine's executable mappings, so the handler can perform its own
   path resolution and raw syscalls without recursively trapping.
4. In the `SIGSYS` handler, the engine switches to its own TLS, reads the
   syscall number/arguments from the signal `ucontext`, runs the shared
   `prepare_syscall()` path resolver, executes the real syscall through a raw
   `syscall` instruction with the translated host path, applies the shared
   post-processing, writes the result into the ucontext, and restores the
   guest TLS.  The handler is serialized by a process lock; `CLONE_VFORK`
   clones are converted to fork-like clones so the vfork parent is resumed
   instead of waiting for a kernel exec that never happens.
5. A successful `execve`/`execveat` calls the loader again.  If the new image
   is the same static ET_EXEC file already mapped (typical for a busybox shell
   re-execing itself or an applet), the loader keeps its read-only code pages
   and remaps only writable data/BSS; otherwise it maps a fresh image.  Before
   jumping to the new image the handler releases its lock, restores the guest's
   signal mask, clears the thread pointer to 0 (as a kernel exec does) and
   then jumps to the new entry point.  `xyz_self_exe_host`/`xyz_self_exe_guest`
   track the current guest executable so `/proc/self/exe` read/open/exec works
   without a kernel exec.

All tests run the systrap mode by default on 64-bit; `XYZROOT_NO_SYSTRAP=1`
explicitly selects the `PTRACE_SEIZE` seccomp fallback and
`XYZROOT_NO_SECCOMP=1` selects pure ptrace.  32-bit ABIs always use the
ptrace engine.

### Seccomp fast path (`MODE_SECCOMP`)

`filter.c` builds a classic BPF program:

1. load `seccomp_data.arch`, compare against the compile-time
   `AUDIT_ARCH_*`; mismatch returns `SECCOMP_RET_KILL`;
2. in `RET_TRAP` mode, check `seccomp_data.instruction_pointer` against the
   engine's executable mappings and return `SECCOMP_RET_ALLOW` for its own
   handler/libc code;
3. load `seccomp_data.nr`; common non-intercepted syscalls (`read`, `write`,
   `close`, `mmap`, `mprotect`, `munmap`, `brk`, `rt_sigaction`,
   `rt_sigreturn`, `arch_prctl`, `futex`, `exit_group`, `getdents64`, ...)
   return `SECCOMP_RET_ALLOW` immediately to avoid scanning the table;
4. for every syscall in the canonical table, emit a `JEQ` + `RET` pair:
   - `SECCOMP_RET_TRACE` for syscalls whose arguments/results the tracer
     must rewrite;
   - `SECCOMP_RET_ERRNO` (data 0) for `set*id`, `setgroups`, `chown`
     family, `capset` and `getuid`/`geteuid`/`getgid`/`getegid`: the kernel
     skips the syscall and returns 0 without a ptrace stop;
5. default `SECCOMP_RET_ALLOW`.

Thus `read`, `write`, `mmap`, `futex`, `clock_gettime` and every other
syscall not in the table run natively and never enter the tracer.

When the tracer receives `PTRACE_EVENT_SECCOMP` for a syscall that needs an
argument rewrite, it modifies the saved registers and resumes the tracee with
`PTRACE_CONT` for a path-only rewrite whose result is returned unchanged
(`openat`, `access`, `chdir`, `execve`, ...): no syscall-exit stop is needed
on x86_64/aarch64 because the path argument registers are caller-saved.
Syscalls whose result must be examined or changed (`newfstatat`, `getcwd`,
`getresuid`, `capget`, `set*id`, forced errors, cache invalidation) use
`PTRACE_SYSCALL`, restore the original registers while keeping the return
value, and then resume with `PTRACE_CONT`. 32-bit ABIs, and 64-bit runs with
`XYZROOT_SAFE_REGS=1`, always take the exit stop and restore registers.

`readlink`/`readlinkat` and, on 64-bit ABIs, the `stat` family are
synthesized in the seccomp stop itself: the tracer resolves the operation,
writes the guest-visible result into the tracee's buffer, skips the kernel
syscall (`orig_rax`/`orig_eax = -1`) and returns the correct result value.
That turns those common post-processed syscalls into a single stop.

Linux 4.4 runs seccomp before the ptrace syscall-entry stop, whereas newer
kernels run ptrace first. The tracer detects which order the first seccomp
event arrived in; on seccomp-first kernels it skips the extra ptrace entry
stop that follows a seccomp event before finishing at the real exit stop.

### Fallback (`MODE_PTRACE`)

If seccomp cannot be installed, all syscalls produce the standard
entry/exit ptrace stops. The same `prepare_syscall()` / `finish_syscall()`
code path handles them; only the stop classification differs. This is the
portable baseline, slower than the filtered mode.

### Nested compatibility (`MODE_NESTED`)

Some environments run xyzroot inside another seccomp `RET_TRAP` sandbox
(for example, the test device used to develop this repository runs inside
the app's tawcroot-based sandbox). In that case, the outer filter intercepts
the tracee's syscalls before the kernel executes them and expects its own
`SIGSYS` handler to emulate them.

xyzroot detects the first such `SIGSYS` (`si_code == SYS_SECCOMP`), switches
to nested mode, and:

1. forwards the `SIGSYS` signal to the tracee so the outer in-process handler
   runs;
2. at the signal-delivery stop, re-applies the translated path/argv register
   values on top of the saved original registers;
3. ignores syscalls originating from the outer handler until `rt_sigreturn`;
4. bypasses translation for syscalls whose PC is inside a mapping containing
   `tawcroot` (the outer engine's own loader);
5. finalizes the syscall (post-fixups and register restore) at the final exit
   stop after the outer handler.

Scratch strings are placed in the tracee's stack mapping below the current
stack pointer (64 KiB first, then smaller offsets, each verified with
`process_vm_writev`). This keeps them alive while the outer signal frame and
handler run.

## Path translation

`path.c` models the guest namespace as:

- root location: `ROOTFS` (canonical host absolute path);
- an ordered list of binds, each with canonical `src`, normalized `dst`,
  `ro` flag, and a `passthrough` flag.

Resolving `(dirfd, path, follow_final)`:

1. Determine the starting guest directory:
   - absolute path → `/`;
   - `AT_FDCWD` → the tracee's cwd, read from `/proc/<tid>/cwd` and mapped
     back into the guest namespace (cached per thread and invalidated on
     `chdir`/`fchdir`);
   - another dirfd → `/proc/<tid>/fd/<fd>`, mapped back to a guest path.
2. Walk components, clamping `..` at `/`, and on each component:
   - map the current guest path to a host path using the longest matching
     bind destination, or the rootfs;
   - for passthrough system binds (`/proc`, `/sys`, `/dev`, `/system`,
     `/system_ext`, `/vendor`, `/product`, `/odm`, `/apex`,
     `/linkerconfig`), stop resolving and let the kernel finish (this keeps
     procfs magic links and device nodes working);
   - otherwise `lstat()` the host path; if it is a symlink and the final
     component should be followed, read it and splice the target into the
     component queue (absolute targets restart at guest `/`, relative
     targets stay in the symlink's directory, max 40 hops → `ELOOP`);
   - a non-directory before the last component returns `ENOTDIR`;
   - a missing component does not abort resolution: remaining components are
     processed textually so that creation syscalls get the right target.
3. Final mapping yields a host absolute path, the location (`rootfs` or bind
   index) and the path relative to that location.

Resolution results are cached in a 2048-entry direct-mapped hash table keyed
by the raw absolute textual guest path and the `follow_final` flag. The cache
is invalidated whenever a path-modifying syscall runs (`open` with
`O_CREAT`/`O_TRUNC`, `mkdir*`, `rmdir`, `unlink*`, `rename*`, `link*`,
`symlink*`, `mknod*`). All translated paths are written into the tracee's
memory and passed as absolute host paths, so the kernel never follows a guest
symlink that we did not resolve.

Host-to-guest mapping is used for `getcwd`, `readlink` results, and cwd/fd
tracking. It has a component-boundary suffix fallback for `/proc` magic links
that expose an outer sandbox's real host path (only relevant in nested
mode).

### Read-only binds

For a write-intent syscall (`open` with write/create/truncate/append flags,
metadata-changing path syscalls, or path-modifying syscalls) whose resolved
location is a bind with `ro`, the syscall is aborted and returns `-EROFS`.

### `/dev/shm`

After binds are loaded, if no bind targets `/dev/shm`, the engine creates
`<ROOTFS>/tmp/.xyzroot-shm` (mode 1777) and adds a bind to `/dev/shm`. This
gives POSIX shared-memory users a writable directory even when `/dev` is
passthrough from an Android host without `/dev/shm`.

## Intercepted syscalls

The canonical table in `src/syscalls.c` covers the path-carrying syscall
surface (`open`/`openat`/`openat2`, `stat`/`lstat`/`fstat`/`newfstatat`/
`stat64`/`lstat64`/`fstat64`/`statx`, `statfs`/`statfs64`, `access`/
`faccessat`/`faccessat2`, `readlink`/`readlinkat`, `chdir`/`fchdir`,
`chmod`/`fchmodat`/`fchmodat2`, `chown` family, `mkdir*`, `rmdir`,
`unlink*`, `rename*`, `link*`, `symlink*`, `mknod*`, `utime`/`utimes`/
`futimesat`/`utimensat`, `truncate`, `execve`/`execveat`, xattr path
syscalls, `name_to_handle_at`, `inotify_add_watch`, `fanotify_mark`) plus
identity and result syscalls (`getuid` family, `getresuid`/`getresgid`,
`set*id`, `setgroups`, `capget`/`capset`, `getcwd`).

Per-ABI syscall numbers come from the target's `<sys/syscall.h>`/`__NR_*`
macros in `syscalls.c`. Unsupported macros on a given ABI are omitted at
compile time (for example 32-bit `stat64` variants only exist on
`arm`/`i386`, while `newfstatat` is used on 64-bit).

## Result fixups

- **stat / fstat / newfstatat / stat64 / fstat64 / stat64**: on success,
  writes 0 to `st_uid` and `st_gid` in the tracee's buffer.
  Offsets: aarch64 24/28; x86_64 28/32; arm/i386 `stat64` 24/28.
- **statx**: writes 0 to `stx_uid` (offset 28) and `stx_gid` (32).
- **getcwd**: maps the returned host path back to a guest path and updates
  the buffer and return length.
- **readlink/readlinkat**: if the returned target is a host path inside the
  rootfs/bind tree (e.g. `/proc/self/exe`), maps it to a guest path and
  updates the buffer and return length. Ordinary symlink targets are left
  untouched.
- **getresuid/getresgid**: writes three zero `u32` values.
- **capget**: writes all-ones capability data for the header version.
- **chdir/fchdir**: invalidates cached guest cwds.

## Exec rewriting

The kernel resolves `#!` interpreters and ELF `PT_INTERP` paths in the host
root namespace, which would bypass the virtual root. `elf.c` inspects the
already translated target and `prepare_exec_block()` in `trace.c` rewrites
the exec arguments:

- **`#!` script**: executes the guest interpreter with
  `argv = [interpreter, (optional shebang arg), script-path, original argv[1..]]`,
  matching the kernel's `binfmt_script` layout.
- **ELF with `PT_INTERP`**: executes the guest interpreter (`ld-linux` or
  another loader) directly with the program path as an argument. For glibc
  loaders (`ld-linux*`) it uses `--argv0 <original argv[0]>` so `argv[0]` is
  preserved; otherwise it uses the plain `[loader, program, args...]` form.
- **Static / static-PIE ELF** and unrecognized files: plain path translation.

The new argv array and strings are placed in the tracee's scratch area by
the same block mechanism used for paths; pointers inside the block are fixed
up after the scratch address is known. If the target is not executable
(`access(X_OK) != 0`), no rewrite is done and the kernel produces the exact
permission error. Failed execs print
`xyzroot: cannot exec <path>: <reason>` and exit `127` (`ENOENT`/`ENOTDIR`)
or `126` (other errors).

## ABI layer (`src/arch.h`)

| ABI | Registers used | Syscall number | Return | `NT_PRSTATUS` payload |
| --- | --- | --- | --- | --- |
| aarch64 | x0–x5 | x8 | x0 | `struct user_pt_regs` (31 regs + sp + pc + pstate) |
| arm | r0–r5 | r7 | r0 | `uregs[18]` |
| x86_64 | rdi, rsi, rdx, r10, r8, r9 | orig_rax | rax | `struct user_regs_struct` |
| i386 | ebx, ecx, edx, esi, edi, ebp | orig_eax | eax | `struct user_regs_struct` |

Registers are read/written with `PTRACE_GETREGSET`/`PTRACE_SETREGSET` and
`NT_PRSTATUS`. Authentication for raw syscall entry uses the per-ABI
syscall instruction (`svc #0`, `syscall`, `int $0x80`).

## Memory access

- `process_vm_readv`/`process_vm_writev` for bulk copies, with a
  `PTRACE_PEEKDATA`/`PTRACE_POKEDATA` fallback.
- Strings are read page-by-page to avoid faulting across an unmapped page.
- Translated arguments are written to the tracee's stack mapping below the
  current stack pointer; the first offset that the kernel accepts is used.
- `getregs`/`setregs` errors are reported, and `ESRCH` (tracee died) is
  treated as a normal race.

## Process and thread tracking

- `PTRACE_O_TRACEFORK`/`TRACEVFORK`/`TRACECLONE`: new task IDs are recorded,
  the child's initial `SIGSTOP` is consumed (not forwarded), and the parent's
  cwd cache is copied.
- `PTRACE_O_TRACEEXEC`: used in the ptrace/nested modes to reset state for
  the exec'ing thread.  It is intentionally omitted in the 64-bit
  `PTRACE_SEIZE` seccomp mode, where the one-stop seccomp event already clears
  pending state; successful execs then need no ptrace stop.  The cached guest
  cwd is kept (execve preserves cwd).
- `PTRACE_EVENT_STOP`: consumed as the initial stop of an auto-attached child
  under `PTRACE_SEIZE`, and never forwarded to the guest.
- Up to 1024 concurrently traced tasks (`XYZ_MAX_TIDS`).
- Engine exit uses `PTRACE_O_EXITKILL`, so tracees cannot survive a dead
  supervisor.

## Known limits

See the "Compatibility notes and limits" section of the README. The main
ones are: fake root identity is not tracked across `setuid`; `/proc` content
other than `getcwd`/`readlink` is not shadowed; SysV IPC is not brokered;
the engine ABI must match the rootfs ABI; both the in-process systrap mode
and the seccomp fast path depend on the kernel allowing unprivileged seccomp
filter installation (otherwise the slower ptrace fallback is used;
`XYZROOT_NO_SECCOMP=1` forces the fallback for debugging/benchmarking, and
`XYZROOT_NO_SYSTRAP=1` forces the `PTRACE_SEIZE` seccomp path).  In
`MODE_SYSTRAP` the guest shares the engine's address space and process, so
its `/proc/self/cmdline`, `/proc/self/status` and `/proc/self/maps` describe
the engine process; `/proc/self/exe` and `/proc/self/cwd` are translated by
the engine.
