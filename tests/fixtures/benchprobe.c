/* Small compiled workload for tests/bench.sh: mixed stat/open/readlink on
 * guest paths, avoiding shell and fork/exec noise.  Optional argv[1] is a
 * host root prefix used by the native baseline. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *root = argc > 1 ? argv[1] : "";
	char host_path[1024];
	char link_path[1024];
	if (snprintf(host_path, sizeof(host_path), "%s/etc/hostname", root) >=
	    (int)sizeof(host_path))
		return 10;
	if (snprintf(link_path, sizeof(link_path), "%s/linkabs", root) >=
	    (int)sizeof(link_path))
		return 11;

	unsigned long sum = 0;
	char buf[64];
	char link[128];

	for (int i = 0; i < 300; i++) {
		struct stat st;
		if (stat(host_path, &st) != 0)
			return 1;
		sum += (unsigned long)st.st_size;
		sum += (unsigned long)st.st_uid;
		int fd = open(host_path, O_RDONLY);
		if (fd < 0)
			return 2;
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			return 3;
		sum += (unsigned long)n;
		close(fd);
		ssize_t l = readlink(link_path, link, sizeof(link));
		if (l <= 0)
			return 4;
		sum += (unsigned long)l;
	}
	printf("%lu\n", sum);
	return 0;
}
