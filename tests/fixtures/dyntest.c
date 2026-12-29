#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
	char cwd[512];
	struct stat st;

	printf("dyn argv0=%s argc=%d uid=%d euid=%d\n",
	       argv[0], argc, (int)getuid(), (int)geteuid());
	if (getcwd(cwd, sizeof(cwd)))
		printf("dyn cwd=%s\n", cwd);
	if (stat("/etc/hostname", &st) == 0)
		printf("dyn hostname uid=%d gid=%d\n",
		       (int)st.st_uid, (int)st.st_gid);
	if (stat("/hello.txt", &st) == 0)
		printf("dyn hello uid=%d gid=%d\n",
		       (int)st.st_uid, (int)st.st_gid);
	return 0;
}
