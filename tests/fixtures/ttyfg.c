#include <stdio.h>
#include <termios.h>

int main(void)
{
	struct termios tio;
	if (tcgetattr(0, &tio) != 0) {
		puts("ttyfg-not-a-tty");
		return 2;
	}
	if (tcsetattr(0, TCSANOW, &tio) != 0) {
		puts("ttyfg-setattr-failed");
		return 3;
	}
	puts("ttyfg-ok");
	return 0;
}
