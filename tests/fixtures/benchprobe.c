/* Small compiled workload for tests/bench.sh: mixed stat/open/readlink on
 * guest paths, avoiding shell and fork/exec noise. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
	unsigned long sum = 0;
	char buf[64];
	char link[128];

	for (int i = 0; i < 300; i++) {
		struct stat st;
		if (stat("/etc/hostname", &st) != 0)
			return 1;
		sum += (unsigned long)st.st_size;
		sum += (unsigned long)st.st_uid;
		int fd = open("/etc/hostname", O_RDONLY);
		if (fd < 0)
			return 2;
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			return 3;
		sum += (unsigned long)n;
		close(fd);
		ssize_t l = readlink("/linkabs", link, sizeof(link));
		if (l <= 0)
			return 4;
		sum += (unsigned long)l;
	}
	printf("%lu\n", sum);
	return 0;
}
