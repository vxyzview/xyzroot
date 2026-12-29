#include <pthread.h>
#include <unistd.h>

static void *worker(void *arg)
{
	(void)arg;
	for (;;)
		usleep(10000);
	return NULL;
}

int main(void)
{
	pthread_t t;
	if (pthread_create(&t, NULL, worker, NULL) != 0)
		return 2;
	usleep(20000);
	execl("/bin/echo", "echo", "mtexec-ok", (char *)0);
	return 3;
}
