#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
	struct sigaction sa;
	if (sigaction(SIGSEGV, NULL, &sa) != 0) {
		perror("sigaction");
		return 2;
	}
	if (sa.sa_handler != SIG_DFL) {
		puts("badptr-bad-signal-disposition");
		return 3;
	}
	errno = 0;
	long r = syscall(SYS_openat, AT_FDCWD, (const char *)1, O_RDONLY, 0);
	if (r != -1 || errno != EFAULT) {
		printf("badptr-bad-call r=%ld errno=%d\n", r, errno);
		return 4;
	}
	puts("badptr-ok");
	return 0;
}
