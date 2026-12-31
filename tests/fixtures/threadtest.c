#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

static volatile int counter;

static void *worker(void *arg)
{
	int id = (int)(long)arg;
	for (int i = 0; i < 200; i++) {
		struct stat st;
		char cwd[256];
		char link[128];
		ssize_t n = readlink("/linkabs", link, sizeof(link));
		if (stat("/etc/hostname", &st) == 0 && st.st_uid == 0 &&
		    getcwd(cwd, sizeof(cwd)) != NULL &&
		    n > 0 && link[0] == '/')
			__sync_fetch_and_add(&counter, 1);
	}
	return (void *)(long)(id + 1000);
}

int main(void)
{
	pthread_t t[8];
	for (long i = 0; i < 8; i++) {
		if (pthread_create(&t[i], NULL, worker, (void *)i) != 0) {
			printf("pthread_create failed\n");
			return 1;
		}
	}
	for (int i = 0; i < 8; i++) {
		void *r;
		pthread_join(t[i], &r);
		printf("join %ld\n", (long)r);
	}
	printf("counter=%d\n", counter);

	pid_t p = fork();
	if (p == 0) {
		char cwd[256];
		if (!getcwd(cwd, sizeof(cwd)))
			cwd[0] = '\0';
		printf("forkchild cwd=%s uid=%d\n", cwd, (int)getuid());
		fflush(stdout);
		_exit(42);
	}
	int st;
	waitpid(p, &st, 0);
	printf("forkexit=%d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
	return 0;
}
