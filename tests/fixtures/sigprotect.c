#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
	sigset_t set;
	sigset_t old;
	sigemptyset(&set);
	sigaddset(&set, SIGSYS);
	if (sigprocmask(SIG_BLOCK, &set, NULL) != 0)
		return 2;
	if (sigprocmask(SIG_SETMASK, NULL, &old) != 0)
		return 3;
	if (!sigismember(&old, SIGSYS)) {
		puts("sigprotect-bad-mask");
		return 4;
	}
	struct stat st;
	if (stat("/etc/hostname", &st) != 0) {
		perror("stat after sigprocmask");
		return 5;
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = SIG_IGN;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGSYS, &sa, NULL) != 0)
		return 6;
	if (stat("/etc/hostname", &st) != 0) {
		perror("stat after sigaction");
		return 7;
	}
	if (sigprocmask(SIG_SETMASK, &old, NULL) != 0)
		return 8;
	puts("sigprotect-ok");
	return 0;
}
