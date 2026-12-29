/*
 * seccomp-BPF filter installed in the tracee.
 *
 * The filter returns SECCOMP_RET_TRACE only for syscall numbers that
 * xyzroot actually intercepts; every other syscall returns
 * SECCOMP_RET_ALLOW and never stops in ptrace.  When seccomp cannot be
 * installed the engine still works by tracing every syscall.
 */
#include "xyzroot.h"

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#ifndef CLONE_VFORK
#define CLONE_VFORK 0x00004000
#endif

#ifndef SECCOMP_SET_MODE_FILTER
#define SECCOMP_SET_MODE_FILTER 1
#endif
#ifndef SECCOMP_MODE_FILTER
#define SECCOMP_MODE_FILTER 2
#endif
#ifndef SECCOMP_RET_KILL
#define SECCOMP_RET_KILL 0x00000000U
#endif
#ifndef SECCOMP_RET_TRACE
#define SECCOMP_RET_TRACE 0x7ff00000U
#endif
#ifndef SECCOMP_RET_TRAP
#define SECCOMP_RET_TRAP 0x00030000U
#endif
#ifndef SECCOMP_RET_ERRNO
#define SECCOMP_RET_ERRNO 0x00050000U
#endif
#ifndef SECCOMP_RET_ALLOW
#define SECCOMP_RET_ALLOW 0x7fff0000U
#endif
#ifndef SECCOMP_FILTER_FLAG_NO_NEW_PRIVS
#define SECCOMP_FILTER_FLAG_NO_NEW_PRIVS 2
#endif

#if defined(__aarch64__)
#define XYZ_AUDIT_ARCH AUDIT_ARCH_AARCH64
#elif defined(__arm__)
#define XYZ_AUDIT_ARCH AUDIT_ARCH_ARM
#elif defined(__x86_64__)
#define XYZ_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__i386__)
#define XYZ_AUDIT_ARCH AUDIT_ARCH_I386
#else
#error "xyzroot: unsupported architecture"
#endif

#define XYZ_FILTER_MAX 2048
#define XYZ_FILTER_NR_MAX 1024

int xyz_filter_build_mode(struct sock_filter *prog, int max, int use_trap,
			   const struct xyz_ip_range *ranges, int nranges)
{
	int n = 0;
	if (max < 8 || nranges < 0)
		return -1;

	/* Load and validate the architecture first.  A wrong ABI is killed
	 * (an attacker could otherwise use the x32 ABI to smuggle numbers). */
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_LD | BPF_W | BPF_ABS,
		(unsigned int)offsetof(struct seccomp_data, arch));
	prog[n++] = (struct sock_filter)BPF_JUMP(
		BPF_JMP | BPF_JEQ | BPF_K, XYZ_AUDIT_ARCH, 1, 0);
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_RET | BPF_K, SECCOMP_RET_KILL);

	/*
	 * In RET_TRAP mode the engine's own libc and syscall helpers run in
	 * the same process as the guest.  Allow syscalls whose instruction
	 * pointer lies in one of the engine's executable mappings so path
	 * resolution and raw-syscall emulation do not recursively trap.
	 */
	if (use_trap && ranges && nranges > 0) {
		for (int ri = 0; ri < nranges; ri++) {
			unsigned long start = ranges[ri].start;
			unsigned long end = ranges[ri].end;
			if (start >= end)
				continue;
#if !defined(__LP64__)
			/* 32-bit tasks only have a 32-bit instruction pointer; compare
			 * its low word and ignore the upper seccomp_data word. */
			if (n + 4 > max)
				return -1;
			int base = n;
			prog[base + 0] = (struct sock_filter)BPF_STMT(
				BPF_LD | BPF_W | BPF_ABS,
				(unsigned int)offsetof(struct seccomp_data,
							 instruction_pointer));
			prog[base + 1] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGE | BPF_K,
				(unsigned int)start, 0, 2);
			prog[base + 2] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGE | BPF_K,
				(unsigned int)end, 1, 0);
			prog[base + 3] = (struct sock_filter)BPF_STMT(
				BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
			n += 4;
			continue;
#else
			if (n + 6 > max)
				return -1;
			unsigned int sh = (unsigned int)(start >> 32);
			unsigned int sl = (unsigned int)(start & 0xffffffffUL);
			unsigned int eh = (unsigned int)(end >> 32);
			unsigned int el = (unsigned int)(end & 0xffffffffUL);
			int base = n;
			int idx;
			/* Most mappings fit in one 4GB window; the high
			 * word only needs one equality check then. */
			if (sh == eh) {
				prog[base + 0] = (struct sock_filter)BPF_STMT(
					BPF_LD | BPF_W | BPF_ABS, 12);
				prog[base + 1] = (struct sock_filter)BPF_JUMP(
					BPF_JMP | BPF_JEQ | BPF_K, sh, 0, 4);
				prog[base + 2] = (struct sock_filter)BPF_STMT(
					BPF_LD | BPF_W | BPF_ABS, 8);
				prog[base + 3] = (struct sock_filter)BPF_JUMP(
					BPF_JMP | BPF_JGE | BPF_K, sl, 0, 2);
				prog[base + 4] = (struct sock_filter)BPF_JUMP(
					BPF_JMP | BPF_JGE | BPF_K, el, 1, 0);
				prog[base + 5] = (struct sock_filter)BPF_STMT(
					BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
				n += 6;
				continue;
			}
			if (n + 11 > max)
				return -1;
			/* ip >= start */
			idx = base + 0;
			prog[idx] = (struct sock_filter)BPF_STMT(
				BPF_LD | BPF_W | BPF_ABS, 12);
			idx = base + 1;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGT | BPF_K, sh,
				(unsigned char)((base + 5) - (idx + 1)), 0);
			idx = base + 2;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JEQ | BPF_K, sh, 0,
				(unsigned char)((base + 11) - (idx + 1)));
			idx = base + 3;
			prog[idx] = (struct sock_filter)BPF_STMT(
				BPF_LD | BPF_W | BPF_ABS, 8);
			idx = base + 4;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGE | BPF_K, sl, 0,
				(unsigned char)((base + 11) - (idx + 1)));
			/* ip < end */
			idx = base + 5;
			prog[idx] = (struct sock_filter)BPF_STMT(
				BPF_LD | BPF_W | BPF_ABS, 12);
			idx = base + 6;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGT | BPF_K, eh,
				(unsigned char)((base + 11) - (idx + 1)), 0);
			idx = base + 7;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JEQ | BPF_K, eh, 0,
				(unsigned char)((base + 10) - (idx + 1)));
			idx = base + 8;
			prog[idx] = (struct sock_filter)BPF_STMT(
				BPF_LD | BPF_W | BPF_ABS, 8);
			idx = base + 9;
			prog[idx] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JGE | BPF_K, el,
				(unsigned char)((base + 11) - (idx + 1)), 0);
			idx = base + 10;
			prog[idx] = (struct sock_filter)BPF_STMT(
				BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
			n += 11;
#endif
		}
	}

	if (n + 1 > max)
		return -1;
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_LD | BPF_W | BPF_ABS,
		(unsigned int)offsetof(struct seccomp_data, nr));
#if defined(__x86_64__)
	/* Reject the x32 ABI: it shares AUDIT_ARCH_X86_64 but uses the
	 * high syscall-number bit, which would otherwise bypass all rules. */
	if (n + 2 > max)
		return -1;
	prog[n++] = (struct sock_filter)BPF_JUMP(
		BPF_JMP | BPF_JGE | BPF_K, 0x40000000U, 0, 1);
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_RET | BPF_K, SECCOMP_RET_KILL);
#endif

	/*
	 * Fast-allow the syscalls every process uses to read/write memory,
	 * allocate, and exit.  They are never intercepted, so returning
	 * ALLOW here avoids scanning the whole interception table on the
	 * common hot path.
	 */
	{
		static const unsigned int fast_allow[] = {
#ifdef SYS_read
			SYS_read,
#endif
#ifdef SYS_write
			SYS_write,
#endif
#ifdef SYS_close
			SYS_close,
#endif
#ifdef SYS_lseek
			SYS_lseek,
#endif
#ifdef SYS_mmap
			SYS_mmap,
#endif
#ifdef SYS_mprotect
			SYS_mprotect,
#endif
#ifdef SYS_munmap
			SYS_munmap,
#endif
#ifdef SYS_brk
			SYS_brk,
#endif
#ifdef SYS_rt_sigprocmask
			SYS_rt_sigprocmask,
#endif
#ifdef SYS_rt_sigreturn
			SYS_rt_sigreturn,
#endif
#ifdef SYS_arch_prctl
			SYS_arch_prctl,
#endif
#ifdef SYS_gettid
			SYS_gettid,
#endif
#ifdef SYS_sched_yield
			SYS_sched_yield,
#endif
#ifdef SYS_clock_nanosleep
			SYS_clock_nanosleep,
#endif
#ifdef SYS_exit
			SYS_exit,
#endif
#ifdef SYS_ioctl
			SYS_ioctl,
#endif
#ifdef SYS_getdents64
			SYS_getdents64,
#endif
#ifdef SYS_pread64
			SYS_pread64,
#endif
#ifdef SYS_pwrite64
			SYS_pwrite64,
#endif
#ifdef SYS_futex
			SYS_futex,
#endif
#ifdef SYS_clock_gettime
			SYS_clock_gettime,
#endif
#ifdef SYS_exit_group
			SYS_exit_group,
#endif
#ifdef SYS_getpid
			SYS_getpid,
#endif
#ifdef SYS_getrandom
			SYS_getrandom,
#endif
#ifdef SYS_prlimit64
			SYS_prlimit64,
#endif
#ifdef SYS_set_robust_list
			SYS_set_robust_list,
#endif
#ifdef SYS_rseq
			SYS_rseq,
#endif
#ifdef SYS_madvise
			SYS_madvise,
#endif
		};
		for (size_t i = 0; i < sizeof(fast_allow) /
					 sizeof(fast_allow[0]); i++) {
			if (n + 2 > max)
				return -1;
			prog[n++] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JEQ | BPF_K,
				fast_allow[i], 0, 1);
			prog[n++] = (struct sock_filter)BPF_STMT(
				BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
		}
	}

	/*
	 * The most common intercepted syscalls skip the generic table scan.
	 * They still come after fast_allow so read/write/close keep their
	 * shortest BPF path.
	 */
	int seen[XYZ_FILTER_NR_MAX];
	int nseen = 0;
	{
		static const enum xyz_sc_id hot_ids[] = {
			XYZ_SC_openat, XYZ_SC_openat2,
			XYZ_SC_newfstatat, XYZ_SC_stat, XYZ_SC_lstat,
			XYZ_SC_fstat, XYZ_SC_stat64, XYZ_SC_lstat64,
			XYZ_SC_fstat64, XYZ_SC_statx,
			XYZ_SC_readlinkat, XYZ_SC_readlink,
			XYZ_SC_execve, XYZ_SC_execveat,
			XYZ_SC_access, XYZ_SC_faccessat, XYZ_SC_faccessat2,
			XYZ_SC_getcwd, XYZ_SC_chdir,
		};
		unsigned int hot_action = use_trap ? SECCOMP_RET_TRAP :
						      SECCOMP_RET_TRACE;
		for (size_t hi = 0; hi < sizeof(hot_ids) /
					   sizeof(hot_ids[0]); hi++) {
			enum xyz_sc_id id = hot_ids[hi];
			int nr = xyz_sc_to_nr(id);
			if (nr < 0)
				continue;
			int dup = 0;
			for (int j = 0; j < nseen; j++) {
				if (seen[j] == nr) {
					dup = 1;
					break;
				}
			}
			if (dup)
				continue;
			if (n + 2 > max)
				return -1;
			const struct xyz_sc_info *info = xyz_sc_info(id);
			unsigned int action = hot_action;
			if (info && (info->fake_skip ||
				      info->post == XYZ_POST_RET0))
				action = SECCOMP_RET_ERRNO;
			seen[nseen++] = nr;
			prog[n++] = (struct sock_filter)BPF_JUMP(
				BPF_JMP | BPF_JEQ | BPF_K,
				(unsigned int)nr, 0, 1);
			prog[n++] = (struct sock_filter)BPF_STMT(
				BPF_RET | BPF_K, action);
		}
	}

	/*
	 * vfork()/posix_spawn() use clone(CLONE_VM|CLONE_VFORK,...).  In
	 * in-process mode an exec must not leave the vfork parent sleeping
	 * forever (we do not call the kernel's execve), so trap only the
	 * CLONE_VFORK clones and turn them into ordinary fork-like clones.
	 * Plain fork()/pthread_create() stay completely untrapped.
	 */
	if (use_trap) {
		if (n + 5 > max)
			return -1;
		int base = n;
		prog[base + 0] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_clone,
			0, 4);
		prog[base + 1] = (struct sock_filter)BPF_STMT(
			BPF_LD | BPF_W | BPF_ABS,
			(unsigned int)offsetof(struct seccomp_data, args[0]));
		prog[base + 2] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JSET | BPF_K,
			(unsigned int)CLONE_VFORK, 0, 1);
		prog[base + 3] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, SECCOMP_RET_TRAP);
		prog[base + 4] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
		n += 5;
#ifdef SYS_vfork
		if (n + 2 > max)
			return -1;
		prog[n++] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_vfork,
			0, 1);
		prog[n++] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, SECCOMP_RET_TRAP);
#endif
#ifdef SYS_rt_sigaction
		/* Track guest signal handlers so in-process exec can reset
		 * caught dispositions like the kernel's execve does. */
		if (n + 2 > max)
			return -1;
		prog[n++] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K,
			(unsigned int)SYS_rt_sigaction, 0, 1);
		prog[n++] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, SECCOMP_RET_TRAP);
#endif
#ifdef SYS_clone3
		/* Reject clone3 with ENOSYS and let libc fall back to clone(),
		 * whose CLONE_VFORK path is handled in-process.  Do not use
		 * RET_TRAP here: pthread_create can call clone3 while SIGSYS is
		 * blocked, and a blocked seccomp SIGSYS kills the process. */
		if (n + 2 > max)
			return -1;
		prog[n++] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_clone3,
			0, 1);
		prog[n++] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS);
#endif
	}

	for (int nr = 0; nr < XYZ_FILTER_NR_MAX; nr++) {
		int id = xyz_sc_from_nr(nr);
		if (id < 0)
			continue;
		int dup = 0;
		for (int j = 0; j < nseen; j++) {
			if (seen[j] == nr) {
				dup = 1;
				break;
			}
		}
		if (dup)
			continue;
		if (n + 3 > max)
			return -1;
		seen[nseen++] = nr;
		/* Simple fake syscalls can return 0 without ever stopping the
		 * tracee: SECCOMP_RET_ERRNO with data 0 makes the syscall fail
		 * with errno 0, i.e. return 0, without executing it.  Paths,
		 * stat buffers, getresuid and capget still need the tracer. */
		const struct xyz_sc_info *info =
			xyz_sc_info((enum xyz_sc_id)id);
		unsigned int action = use_trap ? SECCOMP_RET_TRAP :
						  SECCOMP_RET_TRACE;
		if (info && (info->fake_skip ||
			      info->post == XYZ_POST_RET0))
			action = SECCOMP_RET_ERRNO;
		/* If nr matches: fall through to the action; else skip it. */
		prog[n++] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)nr, 0, 1);
		prog[n++] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, action);
	}
	if (n + 1 > max)
		return -1;
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
	return n;
}

int xyz_filter_build(struct sock_filter *prog, int max)
{
	return xyz_filter_build_mode(prog, max, 0, NULL, 0);
}

int xyz_filter_install_mode(int use_trap, const struct xyz_ip_range *ranges,
			     int nranges)
{
	struct sock_filter prog[XYZ_FILTER_MAX];
	struct sock_fprog fp;
	int n;

	/* Required for unprivileged filter installation. */
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	n = xyz_filter_build_mode(prog, XYZ_FILTER_MAX, use_trap,
				   ranges, nranges);
	if (n < 0)
		return -EINVAL;
	fp.len = (unsigned short)n;
	fp.filter = prog;

	if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &fp) == 0)
		return 0;
	if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &fp) == 0)
		return 0;
	return -errno;
}

int xyz_filter_install(void)
{
	return xyz_filter_install_mode(0, NULL, 0);
}
