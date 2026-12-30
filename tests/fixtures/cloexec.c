#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc > 1) {
		int fd = atoi(argv[1]);
		if (fcntl(fd, F_GETFD) == -1 && errno == EBADF) {
			puts("cloexec-ok");
			return 0;
		}
		puts("cloexec-bad");
		return 1;
	}
	int p[2];
	if (pipe(p) != 0)
		return 2;
	if (fcntl(p[0], F_SETFD, FD_CLOEXEC) != 0)
		return 3;
	char fdbuf[32];
	snprintf(fdbuf, sizeof(fdbuf), "%d", p[0]);
	char *av[] = { argv[0], fdbuf, NULL };
	execv(argv[0], av);
	return 4;
}
