/*
 * ispload: hand an ISP600 parameter block (registers + tables, up to 0x7700 bytes) to the sunxi-vin ISP.
 *   ispload [-l LIVE] FILE [SUBDEV]
 * -l LIVE: before loading, copy the words our kernel manages from the live block LIVE (normally /proc/physdump,
 *     from kernel/physdump, read while streaming): the top/AHB control area 0x000-0x0ff, the save/load address
 *     0x114 and the D3D buffer addresses 0x140-0x14c. A block captured on another kernel or boot carries
 *     buffer addresses that are wrong here; loading those makes the ISP DMA into random memory.
 * The kernel keeps the block and copies it into the ISP's load buffer at every frame (PARA_LOAD interrupt),
 * replacing the built-in isp_default_reg. SUBDEV defaults to the v4l-subdev whose name is "sunxi_isp.0".
 * Build: arm-linux-gcc -static -O2 -o build/ispload tools/board/ispload.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <linux/videodev2.h>

struct isp_table_reg_map {
	void *addr;
	unsigned int size;
};
#define VIDIOC_VIN_ISP_LOAD_REG _IOWR('V', BASE_VIDIOC_PRIVATE + 70, struct isp_table_reg_map)
#define ISP_LOAD_DRAM_SIZE 0x7700

static int find_isp_subdev(char *path, size_t len)
{
	DIR *d = opendir("/sys/class/video4linux");
	struct dirent *e;
	char fn[256], name[64];

	if (!d)
		return -1;
	while ((e = readdir(d))) {
		FILE *f;

		if (strncmp(e->d_name, "v4l-subdev", 10))
			continue;
		snprintf(fn, sizeof(fn), "/sys/class/video4linux/%s/name", e->d_name);
		f = fopen(fn, "r");
		if (!f)
			continue;
		if (fgets(name, sizeof(name), f) && !strncmp(name, "sunxi_isp.0", 11)) {
			snprintf(path, len, "/dev/%s", e->d_name);
			fclose(f);
			closedir(d);
			return 0;
		}
		fclose(f);
	}
	closedir(d);
	return -1;
}

static int keep_live(unsigned char *buf, const char *live)
{
	static unsigned char lv[ISP_LOAD_DRAM_SIZE];
	FILE *f = fopen(live, "rb");
	size_t n;
	int off;

	if (!f) {
		perror(live);
		return -1;
	}
	n = fread(lv, 1, sizeof(lv), f);
	fclose(f);
	if (n != sizeof(lv) || lv[0] != 0x05) {	/* every ISP600 block we have seen starts with 0x00000005 */
		fprintf(stderr, "%s: %zu bytes, first byte 0x%02x: not an ISP load block\n", live, n, lv[0]);
		return -1;
	}
	for (off = 0; off < 0x100; off += 4)
		memcpy(buf + off, lv + off, 4);
	memcpy(buf + 0x114, lv + 0x114, 4);
	for (off = 0x140; off <= 0x14c; off += 4)
		memcpy(buf + off, lv + off, 4);
	return 0;
}

int main(int argc, char **argv)
{
	static unsigned char buf[ISP_LOAD_DRAM_SIZE];
	const char *live = NULL;
	struct isp_table_reg_map map;
	char dev[64];
	FILE *f;
	size_t n;
	int fd;

	if (argc > 2 && !strcmp(argv[1], "-l")) {
		live = argv[2];
		argv += 2;
		argc -= 2;
	}
	if (argc < 2) {
		fprintf(stderr, "usage: %s [-l LIVE] FILE [SUBDEV]\n", argv[0]);
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	if (live && (n != sizeof(buf) || keep_live(buf, live)))
		return 1;
	if (argc > 2)
		snprintf(dev, sizeof(dev), "%s", argv[2]);
	else if (find_isp_subdev(dev, sizeof(dev))) {
		fprintf(stderr, "no sunxi_isp.0 subdev found\n");
		return 1;
	}
	fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	map.addr = buf;
	map.size = n;
	if (ioctl(fd, VIDIOC_VIN_ISP_LOAD_REG, &map) < 0) {
		perror("VIDIOC_VIN_ISP_LOAD_REG");
		return 1;
	}
	printf("loaded %zu bytes into %s\n", n, dev);
	close(fd);
	return 0;
}
