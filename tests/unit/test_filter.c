#include "xyzroot.h"

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <string.h>

#if defined(__aarch64__)
#define TEST_AUDIT_ARCH AUDIT_ARCH_AARCH64
#elif defined(__x86_64__)
#define TEST_AUDIT_ARCH AUDIT_ARCH_X86_64
#else
#error "unsupported architecture"
#endif

#define ACTION_MASK 0xffff0000u

static unsigned int run_bpf(const struct sock_filter *prog, int n,
			      const struct seccomp_data *in)
{
	unsigned int a = 0;
	for (int pc = 0; pc < n; pc++) {
		const struct sock_filter *f = &prog[pc];
		switch (f->code) {
		case BPF_LD | BPF_W | BPF_ABS:
			if (f->k + sizeof(a) > sizeof(*in))
				return 0xffffffffu;
			memcpy(&a, (const unsigned char *)in + f->k,
			       sizeof(a));
			break;
		case BPF_JMP | BPF_JA:
			pc += (int)f->k;
			break;
		case BPF_JMP | BPF_JEQ | BPF_K:
			pc += (a == f->k) ? f->jt : f->jf;
			break;
		case BPF_JMP | BPF_JGT | BPF_K:
			pc += (a > f->k) ? f->jt : f->jf;
			break;
		case BPF_JMP | BPF_JGE | BPF_K:
			pc += (a >= f->k) ? f->jt : f->jf;
			break;
		case BPF_JMP | BPF_JSET | BPF_K:
			pc += (a & f->k) ? f->jt : f->jf;
			break;
		case BPF_RET | BPF_K:
			return f->k;
		default:
			return 0xffffffffu;
		}
	}
	return 0xffffffffu;
}

static int check_action(const char *tag, const struct sock_filter *prog,
			 int n, const struct seccomp_data *sd,
			 unsigned int want)
{
	unsigned int got = run_bpf(prog, n, sd);
	if (want == SECCOMP_RET_ERRNO) {
		if ((got & ACTION_MASK) == SECCOMP_RET_ERRNO)
			return 0;
	} else if (got == want) {
		return 0;
	}
	printf("%s: nr=%d want=0x%x got=0x%x\n", tag, sd->nr, want, got);
	return 1;
}

int main(void)
{
	struct sock_filter prog[512];
	int n = xyz_filter_build(prog, 512);
	if (n <= 0 || n > 512) {
		printf("filter build failed (n=%d)\n", n);
		return 1;
	}
	struct seccomp_data sd;
	memset(&sd, 0, sizeof(sd));
	sd.arch = TEST_AUDIT_ARCH;
	unsigned int bad = 0;
	for (int nr = 0; nr < 1024; nr++) {
		sd.nr = nr;
		unsigned int want = SECCOMP_RET_ALLOW;
		int id = xyz_sc_from_nr(nr);
		if (id >= 0) {
			const struct xyz_sc_info *info =
				xyz_sc_info((enum xyz_sc_id)id);
			want = (info && (info->fake_skip ||
					  info->post == XYZ_POST_RET0))
				       ? SECCOMP_RET_ERRNO
				       : SECCOMP_RET_TRACE;
		}
		bad += (unsigned int)check_action("ptrace", prog, n, &sd, want);
	}
	sd.arch = 0;
	sd.nr = 0;
	if (run_bpf(prog, n, &sd) != SECCOMP_RET_KILL) {
		printf("ptrace filter did not kill on bad arch\n");
		return 1;
	}
#if defined(__x86_64__)
	sd.arch = TEST_AUDIT_ARCH;
	sd.nr = 0x40000000;
	if (run_bpf(prog, n, &sd) != SECCOMP_RET_KILL) {
		printf("ptrace filter did not kill x32 syscall\n");
		return 1;
	}
#endif
	if (bad) {
		printf("filter unit test failed (%u mismatches)\n", bad);
		return 1;
	}
	printf("filter unit test ok (%d instructions)\n", n);

	struct xyz_ip_range range = { .start = 0x400000, .end = 0x500000 };
	n = xyz_filter_build_mode(prog, 512, 1, &range, 1);
	if (n <= 0 || n > 512) {
		printf("systrap filter build failed (n=%d)\n", n);
		return 1;
	}
	bad = 0;
	for (int nr = 0; nr < 1024; nr++) {
		sd.arch = TEST_AUDIT_ARCH;
		sd.nr = nr;
		sd.instruction_pointer = 0x1000;
		sd.args[0] = 0;
		unsigned int want = SECCOMP_RET_ALLOW;
		int special = 0;
#ifdef SYS_clone
		if (nr == SYS_clone)
			special = 1;
#endif
#ifdef SYS_vfork
		if (nr == SYS_vfork) {
			special = 1;
			want = SECCOMP_RET_TRAP;
		}
#endif
#ifdef SYS_rt_sigaction
		if (nr == SYS_rt_sigaction) {
			special = 1;
			want = SECCOMP_RET_TRAP;
		}
#endif
#ifdef SYS_rt_sigprocmask
		if (nr == SYS_rt_sigprocmask) {
			special = 1;
			want = SECCOMP_RET_TRAP;
		}
#endif
#ifdef SYS_clone3
		if (nr == SYS_clone3) {
			special = 1;
			want = SECCOMP_RET_ERRNO;
		}
#endif
		int id = xyz_sc_from_nr(nr);
		if (id >= 0 && !special) {
			const struct xyz_sc_info *info =
				xyz_sc_info((enum xyz_sc_id)id);
			want = (info && (info->fake_skip ||
					  info->post == XYZ_POST_RET0))
				       ? SECCOMP_RET_ERRNO
				       : SECCOMP_RET_TRAP;
		}
		bad += (unsigned int)check_action("systrap", prog, n, &sd, want);
	}
#ifdef SYS_openat
	/* The engine IP allowlist is checked only for syscalls that would
	 * otherwise trap; engine code must still be allowed, guest code must
	 * still trap. */
	sd.arch = TEST_AUDIT_ARCH;
	sd.nr = SYS_openat;
	sd.instruction_pointer = 0x400000;
	bad += (unsigned int)check_action("engine ip intercepted", prog, n,
					   &sd, SECCOMP_RET_ALLOW);
	sd.instruction_pointer = 0x1000;
	bad += (unsigned int)check_action("guest ip intercepted", prog, n,
					   &sd, SECCOMP_RET_TRAP);
#endif
#ifdef SYS_rt_sigaction
	sd.arch = TEST_AUDIT_ARCH;
	sd.nr = SYS_rt_sigaction;
	sd.instruction_pointer = 0x400000;
	bad += (unsigned int)check_action("engine ip special", prog, n,
					   &sd, SECCOMP_RET_ALLOW);
	sd.instruction_pointer = 0x1000;
	bad += (unsigned int)check_action("guest ip special", prog, n,
					   &sd, SECCOMP_RET_TRAP);
#endif
#ifdef SYS_clone
	sd.nr = SYS_clone;
	sd.args[0] = CLONE_VFORK;
	bad += (unsigned int)check_action("vfork clone", prog, n, &sd,
					   SECCOMP_RET_TRAP);
	sd.args[0] = 0;
	bad += (unsigned int)check_action("plain clone", prog, n, &sd,
					   SECCOMP_RET_ALLOW);
#endif
	sd.nr = 123456;
	sd.instruction_pointer = 0x400000;
	bad += (unsigned int)check_action("engine ip allow", prog, n, &sd,
					   SECCOMP_RET_ALLOW);
	sd.arch = 0;
	sd.nr = 0;
	if (run_bpf(prog, n, &sd) != SECCOMP_RET_KILL) {
		printf("systrap filter did not kill on bad arch\n");
		return 1;
	}
#if defined(__x86_64__)
	sd.arch = TEST_AUDIT_ARCH;
	sd.nr = 0x40000000;
	sd.instruction_pointer = 0x1000;
	if (run_bpf(prog, n, &sd) != SECCOMP_RET_KILL) {
		printf("systrap filter did not kill x32 syscall\n");
		return 1;
	}
#endif
	if (bad) {
		printf("systrap filter unit test failed (%u mismatches)\n", bad);
		return 1;
	}
	printf("systrap filter unit test ok (%d instructions)\n", n);
	return 0;
}
