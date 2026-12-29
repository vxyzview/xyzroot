#include "xyzroot.h"

#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdio.h>

int main(void)
{
	struct sock_filter prog[512];
	int n = xyz_filter_build(prog, 512);
	if (n <= 0 || n > 512) {
		printf("filter build failed (n=%d)\n", n);
		return 1;
	}
	for (int id = 0; id < XYZ_SC_COUNT; id++) {
		int nr = xyz_sc_to_nr((enum xyz_sc_id)id);
		if (nr < 0)
			continue;
		const struct xyz_sc_info *info =
			xyz_sc_info((enum xyz_sc_id)id);
		unsigned int want = (info && (info->fake_skip ||
						info->post == XYZ_POST_RET0))
					      ? SECCOMP_RET_ERRNO
					      : SECCOMP_RET_TRACE;
		int found = 0;
		for (int i = 0; i + 1 < n; i++) {
			if (prog[i].code == (BPF_JMP | BPF_JEQ | BPF_K) &&
			    prog[i].k == (unsigned int)nr &&
			    prog[i].jt == 0 && prog[i].jf == 1 &&
			    prog[i + 1].code == (BPF_RET | BPF_K) &&
			    prog[i + 1].k == want) {
				found = 1;
				break;
			}
		}
		if (!found) {
			printf("filter missing syscall nr %d (id %d)\n", nr, id);
			return 1;
		}
	}
	if (prog[n - 1].code != (BPF_RET | BPF_K) ||
	    prog[n - 1].k != SECCOMP_RET_ALLOW) {
		printf("filter does not end with ALLOW\n");
		return 1;
	}
	printf("filter unit test ok (%d instructions)\n", n);

	/* In-process (RET_TRAP) filter with an executable-IP allow range. */
	struct xyz_ip_range range = {
		.start = 0x400000,
		.end = 0x500000,
	};
	n = xyz_filter_build_mode(prog, 512, 1, &range, 1);
	if (n <= 0 || n > 512) {
		printf("systrap filter build failed (n=%d)\n", n);
		return 1;
	}
	for (int id = 0; id < XYZ_SC_COUNT; id++) {
		int nr = xyz_sc_to_nr((enum xyz_sc_id)id);
		if (nr < 0)
			continue;
		const struct xyz_sc_info *info =
			xyz_sc_info((enum xyz_sc_id)id);
		unsigned int want = (info && (info->fake_skip ||
						info->post == XYZ_POST_RET0))
					      ? SECCOMP_RET_ERRNO
					      : SECCOMP_RET_TRAP;
		int found = 0;
		for (int i = 0; i + 1 < n; i++) {
			if (prog[i].code == (BPF_JMP | BPF_JEQ | BPF_K) &&
			    prog[i].k == (unsigned int)nr &&
			    prog[i].jt == 0 && prog[i].jf == 1 &&
			    prog[i + 1].code == (BPF_RET | BPF_K) &&
			    prog[i + 1].k == want) {
				found = 1;
				break;
			}
		}
		if (!found) {
			printf("systrap filter missing syscall nr %d (id %d)\n",
			       nr, id);
			return 1;
		}
	}
	if (prog[n - 1].code != (BPF_RET | BPF_K) ||
	    prog[n - 1].k != SECCOMP_RET_ALLOW) {
		printf("systrap filter does not end with ALLOW\n");
		return 1;
	}
	printf("systrap filter unit test ok (%d instructions)\n", n);
	return 0;
}
