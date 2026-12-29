#include <stdio.h>

int main(int argc, char **argv)
{
	printf("child argv0=%s arg=%s\n", argv[0], argc > 1 ? argv[1] : "");
	fflush(stdout);
	return 42;
}
