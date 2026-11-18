// m8brk - hold the M8 UART's TX line low (break) for N ms, so a powered-off M8 is not fed through its RX pin
// (iOS parks the TX pin while the M8 rails are off; re/M8-IOS-TRACE.md). usage: m8brk [MS] [TTY]
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	int ms = argc > 1 ? atoi(argv[1]) : 2000;
	const char *tty = argc > 2 ? argv[2] : "/dev/ttySAC8";
	int fd = open(tty, O_RDWR | O_NOCTTY);
	if (fd < 0) { perror(tty); return 1; }
	if (ioctl(fd, TIOCSBRK)) { perror("TIOCSBRK"); return 1; }
	struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&t, NULL);
	ioctl(fd, TIOCCBRK);
	close(fd);
	return 0;
}
