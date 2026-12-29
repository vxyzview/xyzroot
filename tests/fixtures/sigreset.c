#include <signal.h>
#include <stdio.h>
#include <unistd.h>

static void on_sig(int sig)
{
	(void)sig;
}

int main(int argc, char **argv)
{
	if (argc > 1) {
		struct sigaction sa;
		if (sigaction(SIGUSR1, NULL, &sa) != 0)
			return 2;
		if (sa.sa_handler == SIG_DFL) {
			puts("sigreset-ok");
			return 0;
		}
		puts("sigreset-bad");
		return 1;
	}
	signal(SIGUSR1, on_sig);
	char *av[] = { argv[0], (char *)"child", NULL };
	execv(argv[0], av);
	return 3;
}
