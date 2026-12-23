// SPDX-License-Identifier: GPL-2.0
/*
 * sh070_gh7702: 7" 1024x600 MIPI-DSI (4-lane, 51 MHz dclk) panel on the F900CAN head unit.
 *
 * Reconstructed from the stock F900CAN kernel (4.9.191, Jul 2025), whose vendor driver is not in the
 * Allwinner SDK. The structure and every call below mirror the stock code:
 *   - open:  power_on (10 ms), panel_init (10 ms), tcon_enable (50 ms), bl_open
 *   - close: bl_close, panel_exit (200 ms), tcon_disable, power_off (500 ms)
 *   - panel_init walks a 176-entry DCS table (sh070_gh7702_init_table.inc, extracted verbatim)
 *   - panel info: identity gamma (gamma enabled) and the template colour map
 * Panel timings come from the board's device tree (lcd0 node), as on stock.
 */
#include "sh070_gh7702.h"

#define SH070_DELAY 0xFFFE
#define SH070_END   0xFFFC

struct sh070_cmd {
	u16 cmd;
	u32 len;
	u8 para[4];
};

static const struct sh070_cmd sh070_init_table[] = {
#include "sh070_gh7702_init_table.inc"
};

static void lcd_power_on(u32 sel);
static void lcd_power_off(u32 sel);
static void lcd_bl_open(u32 sel);
static void lcd_bl_close(u32 sel);
static void lcd_panel_init(u32 sel);
static void lcd_panel_exit(u32 sel);

static void lcd_cfg_panel_info(struct panel_extend_para *info)
{
	u32 i;
	u32 lcd_cmap_tbl[2][3][4] = {
		{
			{LCD_CMAP_G0, LCD_CMAP_B1, LCD_CMAP_G2, LCD_CMAP_B3},
			{LCD_CMAP_B0, LCD_CMAP_R1, LCD_CMAP_B2, LCD_CMAP_R3},
			{LCD_CMAP_R0, LCD_CMAP_G1, LCD_CMAP_R2, LCD_CMAP_G3},
		},
		{
			{LCD_CMAP_B3, LCD_CMAP_G2, LCD_CMAP_B1, LCD_CMAP_G0},
			{LCD_CMAP_R3, LCD_CMAP_B2, LCD_CMAP_R1, LCD_CMAP_B0},
			{LCD_CMAP_G3, LCD_CMAP_R2, LCD_CMAP_G1, LCD_CMAP_R0},
		},
	};

	/* Stock copies a precomputed identity table and sets gamma_en = 1. */
	for (i = 0; i < 256; i++)
		info->lcd_gamma_tbl[i] = (i << 16) | (i << 8) | i;
	info->lcd_gamma_en = 1;
	memcpy(info->lcd_cmap_tbl, lcd_cmap_tbl, sizeof(lcd_cmap_tbl));
}

static s32 lcd_open_flow(u32 sel)
{
	LCD_OPEN_FUNC(sel, lcd_power_on, 10);
	LCD_OPEN_FUNC(sel, lcd_panel_init, 10);
	LCD_OPEN_FUNC(sel, sunxi_lcd_tcon_enable, 50);
	LCD_OPEN_FUNC(sel, lcd_bl_open, 0);
	return 0;
}

static s32 lcd_close_flow(u32 sel)
{
	LCD_CLOSE_FUNC(sel, lcd_bl_close, 0);
	LCD_CLOSE_FUNC(sel, lcd_panel_exit, 200);
	LCD_CLOSE_FUNC(sel, sunxi_lcd_tcon_disable, 0);
	LCD_CLOSE_FUNC(sel, lcd_power_off, 500);
	return 0;
}

static void lcd_power_on(u32 sel)
{
	sunxi_lcd_pin_cfg(sel, 1);
	sunxi_lcd_power_enable(sel, 0);
	sunxi_lcd_delay_ms(10);
	sunxi_lcd_gpio_set_value(sel, 0, 1);	/* reset high */
	sunxi_lcd_delay_ms(100);
	sunxi_lcd_gpio_set_value(sel, 0, 0);	/* reset low */
	sunxi_lcd_delay_ms(100);
	sunxi_lcd_gpio_set_value(sel, 0, 1);	/* reset high */
	sunxi_lcd_gpio_set_value(sel, 1, 1);	/* lcd_gpio_1 high */
	sunxi_lcd_delay_ms(120);
}

static void lcd_power_off(u32 sel)
{
	sunxi_lcd_pin_cfg(sel, 0);
	sunxi_lcd_delay_ms(20);
	sunxi_lcd_gpio_set_value(sel, 1, 0);
	sunxi_lcd_gpio_set_value(sel, 0, 0);
	sunxi_lcd_delay_ms(5);
	sunxi_lcd_power_disable(sel, 0);
}

static void lcd_bl_open(u32 sel)
{
	sunxi_lcd_pwm_enable(sel);
	sunxi_lcd_backlight_enable(sel);
}

static void lcd_bl_close(u32 sel)
{
	sunxi_lcd_backlight_disable(sel);
	sunxi_lcd_pwm_disable(sel);
}

static void lcd_panel_init(u32 sel)
{
	const struct sh070_cmd *c;

	sunxi_lcd_dsi_clk_enable(sel);
	sunxi_lcd_delay_ms(10);
	for (c = sh070_init_table; c->cmd != SH070_END; c++) {
		if (c->cmd == SH070_DELAY)
			sunxi_lcd_delay_ms(c->len);
		else
			sunxi_lcd_dsi_dcs_write(sel, (u8)c->cmd, (u8 *)c->para, c->len);
	}
}

static void lcd_panel_exit(u32 sel)
{
	sunxi_lcd_dsi_dcs_write_0para(sel, DSI_DCS_SET_DISPLAY_OFF);
	sunxi_lcd_delay_ms(10);
	sunxi_lcd_dsi_dcs_write_0para(sel, DSI_DCS_ENTER_SLEEP_MODE);
	sunxi_lcd_delay_ms(10);
}

static s32 lcd_user_defined_func(u32 sel, u32 para1, u32 para2, u32 para3)
{
	return 0;
}

struct __lcd_panel sh070_gh7702_panel = {
	/* panel driver name, must match lcd_driver_name in the device tree */
	.name = "sh070_gh7702",
	.func = {
		.cfg_panel_info = lcd_cfg_panel_info,
		.cfg_open_flow = lcd_open_flow,
		.cfg_close_flow = lcd_close_flow,
		.lcd_user_defined_func = lcd_user_defined_func,
	},
};
