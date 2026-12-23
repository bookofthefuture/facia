/* backlight [0-255]: get or set the F900CAN LCD backlight via the sunxi disp ioctls. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define DISP_LCD_SET_BRIGHTNESS 0x102
#define DISP_LCD_GET_BRIGHTNESS 0x103

int main(int argc, char **argv)
{
	unsigned long arg[4] = {0, 0, 0, 0};	/* screen 0 */
	int fd = open("/dev/disp", O_RDWR);

	if (fd < 0) { perror("/dev/disp"); return 1; }
	if (argc > 1) {
		arg[1] = strtoul(argv[1], NULL, 0);
		if (arg[1] > 255) { fprintf(stderr, "0-255\n"); return 1; }
		if (ioctl(fd, DISP_LCD_SET_BRIGHTNESS, arg) < 0) { perror("set"); return 1; }
	}
	printf("%d\n", ioctl(fd, DISP_LCD_GET_BRIGHTNESS, arg));
	close(fd);
	return 0;
}
