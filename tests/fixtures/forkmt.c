#include <pthread.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile int stop;
static volatile int errors;

static void *worker(void *arg)
{
	(void)arg;
	while (!stop) {
		struct stat st;
		char link[128];
		if (stat("/etc/hostname", &st) != 0 ||
		    readlink("/linkabs", link, sizeof(link)) <= 0)
			__sync_fetch_and_add(&errors, 1);
	}
	return NULL;
}

int main(void)
{
	pthread_t t;
	if (pthread_create(&t, NULL, worker, NULL) != 0)
		return 2;
	usleep(30000);
	pid_t p = fork();
	if (p < 0)
		return 3;
	if (p == 0) {
		for (int i = 0; i < 200; i++) {
			struct stat st;
			char cwd[256];
			char link[128];
			if (stat("/etc/hostname", &st) != 0 ||
			    getcwd(cwd, sizeof(cwd)) == NULL ||
			    readlink("/linkabs", link, sizeof(link)) <= 0)
				_exit(4);
		}
		puts("forkmt-child-ok");
		fflush(stdout);
		_exit(0);
	}
	stop = 1;
	pthread_join(t, NULL);
	int status = 0;
	waitpid(p, &status, 0);
	if (errors || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
		return 5;
	puts("forkmt-ok");
	return 0;
}
