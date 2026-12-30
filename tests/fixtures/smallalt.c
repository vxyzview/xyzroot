#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
	static char alt[16384];
	stack_t ss;
	memset(&ss, 0, sizeof(ss));
	ss.ss_sp = alt;
	ss.ss_size = sizeof(alt);
	if (sigaltstack(&ss, NULL) != 0) {
		perror("sigaltstack");
		return 2;
	}
	struct stat st;
	if (stat("/etc/hostname", &st) != 0) {
		perror("stat");
		return 3;
	}
	char buf[128];
	if (readlink("/linkabs", buf, sizeof(buf)) < 0) {
		perror("readlink");
		return 4;
	}
	puts("smallalt-ok");
	return 0;
}
