#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	printf("staticpie argv0=%s argc=%d uid=%d\n", argv[0], argc,
	       (int)getuid());
	return 0;
}
