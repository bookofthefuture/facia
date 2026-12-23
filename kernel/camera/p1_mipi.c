// SPDX-License-Identifier: GPL-2.0
/*
 * F900CAN rear road-facing camera ("p1" sensor, SOI JX-style, chip ID 0x0848), MIPI CSI-2 RAW10 1280x720.
 *
 * Rewritten for the gt-display kernel. The vendor's p1_mipi.ko (stock F900CAN firmware) was built
 * against a different sunxi-vin, so it cannot be loaded here. Register table, timing, power
 * sequence and MIPI settings were recovered from that module. Structure follows the TinyVision
 * SDK's gc2053_mipi.c (Allwinner, GPL-2.0).
 *
 * The sensor runs its own AEC/AGC (reg 0x13 = 0x81 in the init table), like the vendor
 * driver, which never writes exposure or gain. Exposure/gain requests from the ISP are recorded
 * only.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/i2c.h>
#include <linux/delay.h>
#include <linux/videodev2.h>
#include <linux/clk.h>
#include <media/v4l2-device.h>
#include <media/v4l2-mediabus.h>
#include <linux/io.h>

#include "camera.h"
#include "sensor_helper.h"

MODULE_DESCRIPTION("F900CAN road camera (p1) sensor (gt-display rewrite)");
MODULE_LICENSE("GPL");

#define MCLK			(24 * 1000 * 1000)
#define ID_REG_HIGH		0x0a
#define ID_REG_LOW		0x0b
#define ID_VAL_HIGH		0x08
#define ID_VAL_LOW		0x48
#define REG_SYS			0x12	/* bit6 soft sleep, bit5 mirror, bit4 flip */
#define REG_VTS_LOW		0x22
#define REG_VTS_HIGH		0x23

#define I2C_ADDR		0x80
#define SENSOR_NUM		2
#define SENSOR_NAME		"p1_mipi"
#define SENSOR_NAME_2		"p1_mipi_2"

/* Number of MIPI data lanes. The vendor driver reports 1 (flags 0x31); 2 is here for experiments. */
static int lanes = 1;
module_param(lanes, int, 0644);
MODULE_PARM_DESC(lanes, "MIPI CSI-2 data lanes (1 or 2)");

#include "p1_mipi_regs.inc"

static struct regval_list sensor_default_regs[] = {
};

static struct regval_list sensor_fmt_raw[] = {
};

static int sensor_vts;

static int sensor_g_exp(struct v4l2_subdev *sd, __s32 *value)
{
	*value = to_state(sd)->exp;
	return 0;
}

static int sensor_g_gain(struct v4l2_subdev *sd, __s32 *value)
{
	*value = to_state(sd)->gain;
	return 0;
}

static int sensor_s_exp_gain(struct v4l2_subdev *sd, struct sensor_exp_gain *exp_gain)
{
	struct sensor_info *info = to_state(sd);

	/* On-sensor AEC/AGC is in charge; record only (as the vendor driver does). */
	info->exp = exp_gain->exp_val < 16 ? 16 : exp_gain->exp_val;
	info->gain = exp_gain->gain_val;
	return 0;
}

static int sensor_s_flipbit(struct v4l2_subdev *sd, data_type bit, int enable)
{
	data_type v = 0;
	int ret = sensor_read(sd, REG_SYS, &v);

	if (ret < 0)
		return ret;
	v = enable ? (v | bit) : (v & ~bit);
	return sensor_write(sd, REG_SYS, v);
}

static int sensor_g_fps(struct v4l2_subdev *sd, struct sensor_fps *fps)
{
	struct sensor_win_size *wsize = to_state(sd)->current_wins;
	data_type lo = 0, hi = 0;
	unsigned int vts;

	sensor_read(sd, REG_VTS_LOW, &lo);
	sensor_read(sd, REG_VTS_HIGH, &hi);
	vts = (hi << 8) | lo;
	fps->fps = vts ? wsize->pclk / (wsize->hts * vts) : 0;
	return 0;
}

static int sensor_power(struct v4l2_subdev *sd, int on)
{
	switch (on) {
	case STBY_ON:
		cci_lock(sd);
		vin_gpio_write(sd, PWDN, CSI_GPIO_HIGH);
		cci_unlock(sd);
		break;
	case STBY_OFF:
		cci_lock(sd);
		vin_set_mclk_freq(sd, MCLK);
		vin_set_mclk(sd, ON);
		usleep_range(10000, 12000);
		vin_gpio_write(sd, PWDN, CSI_GPIO_LOW);
		usleep_range(10000, 12000);
		cci_unlock(sd);
		usleep_range(10000, 12000);
		break;
	case PWR_ON:	/* sequence copied from the vendor driver */
		cci_lock(sd);
		vin_gpio_set_status(sd, PWDN, 1);
		vin_gpio_set_status(sd, RESET, 1);
		vin_gpio_set_status(sd, POWER_EN, 1);
		vin_gpio_write(sd, PWDN, CSI_GPIO_HIGH);
		vin_gpio_write(sd, RESET, CSI_GPIO_LOW);
		usleep_range(1000, 1200);
		vin_set_pmu_channel(sd, AVDD, ON);	/* vendor order: channels 1, 2, 0 */
		usleep_range(100, 120);
		vin_set_pmu_channel(sd, DVDD, ON);
		usleep_range(1000, 1200);
		vin_set_pmu_channel(sd, IOVDD, ON);
		vin_gpio_write(sd, RESET, CSI_GPIO_HIGH);
		vin_set_mclk(sd, ON);
		usleep_range(1000, 1200);
		vin_set_mclk_freq(sd, MCLK);
		usleep_range(1000, 1200);
		vin_gpio_write(sd, RESET, CSI_GPIO_LOW);
		usleep_range(10000, 12000);
		vin_gpio_write(sd, RESET, CSI_GPIO_HIGH);
		usleep_range(1000, 1200);
		vin_gpio_write(sd, PWDN, CSI_GPIO_LOW);
		usleep_range(10000, 12000);
		cci_unlock(sd);
		break;
	case PWR_OFF:
		/* The vendor driver leaves the sensor powered here; do the same. */
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static int sensor_reset(struct v4l2_subdev *sd, u32 val)
{
	if (val > 1)
		return -EINVAL;
	vin_gpio_write(sd, RESET, val ? CSI_GPIO_LOW : CSI_GPIO_HIGH);
	usleep_range(10000, 12000);
	return 0;
}

static int sensor_detect(struct v4l2_subdev *sd)
{
	data_type hi = 0, lo = 0;
	int tries = 3;

	while (sensor_read(sd, ID_REG_HIGH, &hi) < 0 && --tries)
		usleep_range(200, 220);
	sensor_read(sd, ID_REG_LOW, &lo);
	sensor_print("chip id 0x%02x%02x (want 0x%02x%02x)\n", hi, lo, ID_VAL_HIGH, ID_VAL_LOW);
	if (hi != ID_VAL_HIGH || lo != ID_VAL_LOW)
		return -ENODEV;
	return 0;
}

static int sensor_init(struct v4l2_subdev *sd, u32 val)
{
	struct sensor_info *info = to_state(sd);
	int ret = sensor_detect(sd);

	if (ret) {
		sensor_err("p1 sensor not found\n");
		return ret;
	}
	info->focus_status = 0;
	info->low_speed = 0;
	info->width = 1280;
	info->height = 720;
	info->hflip = 0;
	info->vflip = 0;
	info->gain = 0;
	info->exp = 0;
	info->tpf.numerator = 1;
	info->tpf.denominator = 30;
	return 0;
}

static long sensor_ioctl(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct sensor_info *info = to_state(sd);

	switch (cmd) {
	case GET_CURRENT_WIN_CFG:
		if (!info->current_wins) {
			sensor_err("empty wins!\n");
			return -1;
		}
		memcpy(arg, info->current_wins, sizeof(struct sensor_win_size));
		return 0;
	case SET_FPS:
		return 0;
	case VIDIOC_VIN_SENSOR_EXP_GAIN:
		return sensor_s_exp_gain(sd, (struct sensor_exp_gain *)arg);
	case VIDIOC_VIN_SENSOR_GET_FPS:
		return sensor_g_fps(sd, (struct sensor_fps *)arg);
	case VIDIOC_VIN_SENSOR_CFG_REQ:
		sensor_cfg_req(sd, (struct sensor_config *)arg);
		return 0;
	default:
		return -EINVAL;
	}
}

static struct sensor_format_struct sensor_formats[] = {
	{
		.desc = "Raw RGB Bayer",
		.mbus_code = MEDIA_BUS_FMT_SBGGR10_1X10,
		.regs = sensor_fmt_raw,
		.regs_size = ARRAY_SIZE(sensor_fmt_raw),
		.bpp = 1,
	},
};
#define N_FMTS ARRAY_SIZE(sensor_formats)

/* Timing from the vendor module's window table: hts 1600, pclk 36 MHz, MIPI 180 Mbps. */
#define P1_WIN(_vts, _fps) {					\
	.width = 1280, .height = 720, .hoffset = 0, .voffset = 0,	\
	.hts = 1600, .vts = (_vts), .pclk = 36000000,		\
	.mipi_bps = 180000000, .fps_fixed = (_fps),		\
	.bin_factor = 1, .intg_min = 1 << 4,			\
	.intg_max = ((_vts) - 0) << 4,				\
	.gain_min = 1 << 4, .gain_max = 64 << 4,		\
	.regs = sensor_720p_regs,				\
	.regs_size = ARRAY_SIZE(sensor_720p_regs),		\
	.set_size = NULL,					\
}

static struct sensor_win_size sensor_win_sizes[] = {
	P1_WIN(750, 30),
	P1_WIN(803, 28),
	P1_WIN(900, 25),
};
#define N_WIN_SIZES ARRAY_SIZE(sensor_win_sizes)

static int sensor_g_mbus_config(struct v4l2_subdev *sd, struct v4l2_mbus_config *cfg)
{
	cfg->type = V4L2_MBUS_CSI2;
	cfg->flags = (lanes == 2 ? V4L2_MBUS_CSI2_2_LANE : V4L2_MBUS_CSI2_1_LANE) |
		     V4L2_MBUS_CSI2_CHANNEL_0 | V4L2_MBUS_CSI2_CHANNEL_1;
	return 0;
}

static int sensor_g_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sensor_info *info = container_of(ctrl->handler, struct sensor_info, handler);

	switch (ctrl->id) {
	case V4L2_CID_GAIN:
		return sensor_g_gain(&info->sd, &ctrl->val);
	case V4L2_CID_EXPOSURE:
		return sensor_g_exp(&info->sd, &ctrl->val);
	}
	return -EINVAL;
}

static int sensor_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sensor_info *info = container_of(ctrl->handler, struct sensor_info, handler);

	switch (ctrl->id) {
	case V4L2_CID_GAIN:
		info->gain = ctrl->val;
		return 0;
	case V4L2_CID_EXPOSURE:
		info->exp = ctrl->val;
		return 0;
	case V4L2_CID_HFLIP:
		return sensor_s_flipbit(&info->sd, 0x20, ctrl->val);
	case V4L2_CID_VFLIP:
		return sensor_s_flipbit(&info->sd, 0x10, ctrl->val);
	}
	return -EINVAL;
}

static int sensor_reg_init(struct sensor_info *info)
{
	struct v4l2_subdev *sd = &info->sd;
	struct sensor_win_size *wsize = info->current_wins;
	int ret;

	ret = sensor_write_array(sd, sensor_default_regs, ARRAY_SIZE(sensor_default_regs));
	if (ret < 0)
		return ret;
	sensor_write_array(sd, info->fmt->regs, info->fmt->regs_size);
	if (wsize->regs) {
		ret = sensor_write_array(sd, wsize->regs, wsize->regs_size);
		if (ret < 0) {
			sensor_err("init table write failed: %d\n", ret);
			return ret;
		}
	}
	/* Per-mode frame length (the shared table sets 750 = 30 fps). */
	sensor_write(sd, REG_VTS_LOW, wsize->vts & 0xff);
	sensor_write(sd, REG_VTS_HIGH, (wsize->vts >> 8) & 0xff);
	sensor_vts = wsize->vts;
	info->width = wsize->width;
	info->height = wsize->height;
	sensor_print("streaming %ux%u vts %u, %d lane(s)\n", wsize->width, wsize->height, wsize->vts, lanes);
	return 0;
}

static int sensor_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct sensor_info *info = to_state(sd);

	if (!enable)
		return 0;
	return sensor_reg_init(info);
}

static const struct v4l2_ctrl_ops sensor_ctrl_ops = {
	.g_volatile_ctrl = sensor_g_ctrl,
	.s_ctrl = sensor_s_ctrl,
	.try_ctrl = sensor_try_ctrl,
};

static const struct v4l2_subdev_core_ops sensor_core_ops = {
	.reset = sensor_reset,
	.init = sensor_init,
	.s_power = sensor_power,
	.ioctl = sensor_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl32 = sensor_compat_ioctl32,
#endif
};

static const struct v4l2_subdev_video_ops sensor_video_ops = {
	.s_parm = sensor_s_parm,
	.g_parm = sensor_g_parm,
	.s_stream = sensor_s_stream,
	.g_mbus_config = sensor_g_mbus_config,
};

static const struct v4l2_subdev_pad_ops sensor_pad_ops = {
	.enum_mbus_code = sensor_enum_mbus_code,
	.enum_frame_size = sensor_enum_frame_size,
	.get_fmt = sensor_get_fmt,
	.set_fmt = sensor_set_fmt,
};

static const struct v4l2_subdev_ops sensor_ops = {
	.core = &sensor_core_ops,
	.video = &sensor_video_ops,
	.pad = &sensor_pad_ops,
};

static struct cci_driver cci_drv[] = {
	{ .name = SENSOR_NAME, .addr_width = CCI_BITS_8, .data_width = CCI_BITS_8 },
	{ .name = SENSOR_NAME_2, .addr_width = CCI_BITS_8, .data_width = CCI_BITS_8 },
};

static int sensor_init_controls(struct v4l2_subdev *sd, const struct v4l2_ctrl_ops *ops)
{
	struct sensor_info *info = to_state(sd);
	struct v4l2_ctrl_handler *handler = &info->handler;
	struct v4l2_ctrl *ctrl;
	int ret = 0;

	v4l2_ctrl_handler_init(handler, 4);
	ctrl = v4l2_ctrl_new_std(handler, ops, V4L2_CID_GAIN, 1 * 16, 64 * 16, 1, 1 * 16);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_VOLATILE;
	ctrl = v4l2_ctrl_new_std(handler, ops, V4L2_CID_EXPOSURE, 1, 65536 * 16, 1, 1);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_VOLATILE;
	v4l2_ctrl_new_std(handler, ops, V4L2_CID_HFLIP, 0, 1, 1, 0);
	v4l2_ctrl_new_std(handler, ops, V4L2_CID_VFLIP, 0, 1, 1, 0);
	if (handler->error) {
		ret = handler->error;
		v4l2_ctrl_handler_free(handler);
	}
	sd->ctrl_handler = handler;
	return ret;
}

static int sensor_dev_id;

static int sensor_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct v4l2_subdev *sd;
	struct sensor_info *info;
	int i;

	info = kzalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	sd = &info->sd;

	if (client) {
		for (i = 0; i < SENSOR_NUM; i++)
			if (!strcmp(cci_drv[i].name, client->name))
				break;
		cci_dev_probe_helper(sd, client, &sensor_ops, &cci_drv[i]);
	} else {
		cci_dev_probe_helper(sd, client, &sensor_ops, &cci_drv[sensor_dev_id++]);
	}

	sensor_init_controls(sd, &sensor_ctrl_ops);
	mutex_init(&info->lock);

	info->fmt = &sensor_formats[0];
	info->fmt_pt = &sensor_formats[0];
	info->win_pt = &sensor_win_sizes[0];
	info->fmt_num = N_FMTS;
	info->win_size_num = N_WIN_SIZES;
	info->sensor_field = V4L2_FIELD_NONE;
	info->combo_mode = CMB_TERMINAL_RES | CMB_PHYA_OFFSET3 | MIPI_NORMAL_MODE;	/* 0xb0, as vendor */
	info->stream_seq = MIPI_BEFORE_SENSOR;
	info->af_first_flag = 1;
	info->preview_first_flag = 1;
	info->exp = 0;
	info->gain = 0;
	info->first_power_flag = 1;
	return 0;
}

static int sensor_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd;
	int i;

	if (client) {
		for (i = 0; i < SENSOR_NUM; i++)
			if (!strcmp(cci_drv[i].name, client->name))
				break;
		sd = cci_dev_remove_helper(client, &cci_drv[i]);
	} else {
		sd = cci_dev_remove_helper(client, &cci_drv[sensor_dev_id++]);
	}
	kfree(to_state(sd));
	return 0;
}

static const struct i2c_device_id sensor_id[] = { {SENSOR_NAME, 0}, {} };
static const struct i2c_device_id sensor_id_2[] = { {SENSOR_NAME_2, 0}, {} };
MODULE_DEVICE_TABLE(i2c, sensor_id);
MODULE_DEVICE_TABLE(i2c, sensor_id_2);

static struct i2c_driver sensor_driver[] = {
	{
		.driver = { .owner = THIS_MODULE, .name = SENSOR_NAME },
		.probe = sensor_probe,
		.remove = sensor_remove,
		.id_table = sensor_id,
	}, {
		.driver = { .owner = THIS_MODULE, .name = SENSOR_NAME_2 },
		.probe = sensor_probe,
		.remove = sensor_remove,
		.id_table = sensor_id_2,
	},
};

static __init int init_sensor(void)
{
	int i, ret = 0;

	sensor_dev_id = 0;
	for (i = 0; i < SENSOR_NUM; i++)
		ret = cci_dev_init_helper(&sensor_driver[i]);
	return ret;
}

static __exit void exit_sensor(void)
{
	int i;

	sensor_dev_id = 0;
	for (i = 0; i < SENSOR_NUM; i++)
		cci_dev_exit_helper(&sensor_driver[i]);
}

module_init(init_sensor);
module_exit(exit_sensor);
