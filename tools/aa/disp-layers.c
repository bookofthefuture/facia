/* disp-layers: print the display engine's layers (DISP_LAYER_GET_CONFIG2), for debugging.
 *   disp-layers           list the enabled layers
 *   disp-layers off CH    disable layer 0 of channel CH (e.g. a video layer left behind) */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "sunxi_disp.h"

int main(int argc, char **argv)
{
	int fd = open("/dev/disp", O_RDWR);
	if (fd < 0) {
		perror("/dev/disp");
		return 1;
	}
	if (argc == 3 && strcmp(argv[1], "off") == 0) {
		struct disp_layer_config2 c;
		memset(&c, 0, sizeof(c));
		c.channel = (unsigned)atoi(argv[2]);
		c.layer_id = 0;
		c.enable = 0;
		unsigned long args[4] = { 0, (unsigned long)&c, 1, 0 };
		if (ioctl(fd, DISP_LAYER_SET_CONFIG2, args) < 0) {
			perror("DISP_LAYER_SET_CONFIG2");
			return 1;
		}
		return 0;
	}
	for (unsigned ch = 0; ch < 4; ch++) {
		for (unsigned id = 0; id < 4; id++) {
			struct disp_layer_config2 c;
			memset(&c, 0, sizeof(c));
			c.channel = ch;
			c.layer_id = id;
			unsigned long args[4] = { 0, (unsigned long)&c, 1, 0 };
			if (ioctl(fd, DISP_LAYER_GET_CONFIG2, args) < 0)
				continue;
			if (!c.enable)
				continue;
			struct disp_fb_info2 *fb = &c.info.fb;
			printf("ch%u lyr%u z%u fmt 0x%x fd %d size %ux%u crop %lldx%lld+%lld+%lld win %ux%u+%d+%d alpha %u/%u\n",
			       ch, id, c.info.zorder, fb->format, fb->fd, fb->size[0].width, fb->size[0].height,
			       fb->crop.width >> 32, fb->crop.height >> 32, fb->crop.x >> 32, fb->crop.y >> 32,
			       c.info.screen_win.width, c.info.screen_win.height, c.info.screen_win.x,
			       c.info.screen_win.y, c.info.alpha_mode, c.info.alpha_value);
		}
	}
	close(fd);
	return 0;
}
