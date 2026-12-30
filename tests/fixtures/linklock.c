#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
	struct sock_filter filter[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
			  (unsigned int)offsetof(struct seccomp_data, nr)),
#ifdef SYS_link
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_link, 0, 1),
		BPF_STMT(BPF_RET | BPF_K,
			  SECCOMP_RET_ERRNO | (EACCES & SECCOMP_RET_DATA)),
#endif
#ifdef SYS_linkat
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_linkat, 0, 1),
		BPF_STMT(BPF_RET | BPF_K,
			  SECCOMP_RET_ERRNO | (EACCES & SECCOMP_RET_DATA)),
#endif
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	struct sock_fprog prog = {
		.len = (unsigned short)(sizeof(filter) / sizeof(filter[0])),
		.filter = filter,
	};
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
		return 2;
	if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) != 0)
		return 3;
	const char *src = "/tmp/linklock-src";
	const char *dst = "/tmp/linklock-dst";
	unlink(src);
	unlink(dst);
	int fd = open(src, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return 4;
	if (write(fd, "lockdata", 8) != 8) {
		close(fd);
		return 5;
	}
	close(fd);
	errno = 0;
	if (link(src, dst) != 0) {
		printf("linklock-bad-link errno=%d\n", errno);
		return 6;
	}
	struct stat st;
	if (stat(src, &st) != 0) {
		perror("stat src");
		return 7;
	}
	if (st.st_nlink != 2) {
		printf("linklock-bad-src-nlink=%lu\n",
		       (unsigned long)st.st_nlink);
		return 8;
	}
	if (stat(dst, &st) != 0) {
		perror("stat dst");
		return 9;
	}
	if (st.st_nlink != 2) {
		printf("linklock-bad-dst-nlink=%lu\n",
		       (unsigned long)st.st_nlink);
		return 10;
	}
	char buf[16];
	fd = open(dst, O_RDONLY);
	if (fd < 0)
		return 11;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n != 8 || memcmp(buf, "lockdata", 8) != 0) {
		puts("linklock-bad-content");
		return 12;
	}
	unlink(src);
	unlink(dst);
	puts("linklock-ok");
	return 0;
}
