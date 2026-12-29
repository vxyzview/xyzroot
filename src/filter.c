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
#include <sys/prctl.h>
#include <sys/syscall.h>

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

#define XYZ_FILTER_MAX 512

int xyz_filter_build(struct sock_filter *prog, int max)
{
	int n = 0;
	if (max < 8)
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
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_LD | BPF_W | BPF_ABS,
		(unsigned int)offsetof(struct seccomp_data, nr));

	int seen[XYZ_SC_COUNT];
	int nseen = 0;
	for (int id = 0; id < XYZ_SC_COUNT; id++) {
		int nr = xyz_sc_to_nr((enum xyz_sc_id)id);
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
		if (n + 3 > max)
			return -1;
		seen[nseen++] = nr;
		/* Simple fake syscalls can return 0 without ever stopping the
		 * tracee: SECCOMP_RET_ERRNO with data 0 makes the syscall fail
		 * with errno 0, i.e. return 0, without executing it.  Paths,
		 * stat buffers, getresuid and capget still need the tracer. */
		const struct xyz_sc_info *info =
			xyz_sc_info((enum xyz_sc_id)id);
		unsigned int action = SECCOMP_RET_TRACE;
		if (info && (info->fake_skip ||
			      info->post == XYZ_POST_RET0))
			action = SECCOMP_RET_ERRNO;
		/* If nr matches: fall through to the action; else skip it. */
		prog[n++] = (struct sock_filter)BPF_JUMP(
			BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)nr, 0, 1);
		prog[n++] = (struct sock_filter)BPF_STMT(
			BPF_RET | BPF_K, action);
	}
	prog[n++] = (struct sock_filter)BPF_STMT(
		BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
	return n;
}

int xyz_filter_install(void)
{
	struct sock_filter prog[XYZ_FILTER_MAX];
	struct sock_fprog fp;
	int n;

	/* Required for unprivileged filter installation. */
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	n = xyz_filter_build(prog, XYZ_FILTER_MAX);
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
