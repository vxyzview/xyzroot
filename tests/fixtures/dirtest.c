#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

int main(void)
{
	char buf[256];
	int dfd = open("/etc", O_RDONLY | O_DIRECTORY);
	if (dfd < 0) {
		printf("open /etc failed\n");
		return 1;
	}
	int fd = openat(dfd, "hostname", O_RDONLY);
	if (fd < 0) {
		printf("openat failed\n");
		return 1;
	}
	int n = (int)read(fd, buf, sizeof(buf) - 1);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	printf("hostname=%s", buf);
	close(fd);

	if (chdir("/tmp") != 0) {
		printf("chdir failed\n");
		return 1;
	}
	char cwd[256];
	if (getcwd(cwd, sizeof(cwd)))
		printf("cwd1=%s\n", cwd);
	if (fchdir(dfd) != 0) {
		printf("fchdir failed\n");
		return 1;
	}
	if (getcwd(cwd, sizeof(cwd)))
		printf("cwd2=%s\n", cwd);
	int fd2 = openat(AT_FDCWD, "hostname", O_RDONLY);
	if (fd2 >= 0) {
		n = (int)read(fd2, buf, sizeof(buf) - 1);
		if (n < 0)
			n = 0;
		buf[n] = '\0';
		printf("relative=%s", buf);
	}
	return 0;
}
