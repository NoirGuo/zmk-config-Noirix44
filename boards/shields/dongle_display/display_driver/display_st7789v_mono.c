/*
 * SPDX-License-Identifier: MIT
 *
 * ST7789V direct-SPI panel presented to LVGL as the same 128x64 1-bit
 * monochrome display as the SH1106 dongle. Every logical pixel is expanded
 * to scale x scale RGB565 pixels centred on the physical 280x240 panel; the
 * rest of the panel is cleared to black once at init.
 *
 * Based on the Noirix44 ST7789V driver (boards/shields/dongle_display/
 * display_driver/display_st7789v.c from the st7789v branch, originally
 * Zephyr's st7789v driver by Marc Reilly / PHYTEC / Basalte).
 */

#define DT_DRV_COMPAT noirix_st7789v_mono

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <string.h>

#define LOG_LEVEL CONFIG_DISPLAY_LOG_LEVEL
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(st7789v_mono);

#define ST7789V_CMD_NOP 0x00
#define ST7789V_CMD_SW_RESET 0x01
#define ST7789V_CMD_SLEEP_IN 0x10
#define ST7789V_CMD_SLEEP_OUT 0x11
#define ST7789V_CMD_INV_OFF 0x20
#define ST7789V_CMD_INV_ON 0x21
#define ST7789V_CMD_GAMSET 0x26
#define ST7789V_CMD_DISP_OFF 0x28
#define ST7789V_CMD_DISP_ON 0x29
#define ST7789V_CMD_CASET 0x2a
#define ST7789V_CMD_RASET 0x2b
#define ST7789V_CMD_RAMWR 0x2c
#define ST7789V_CMD_MADCTL 0x36
#define ST7789V_CMD_COLMOD 0x3a
#define ST7789V_CMD_RAMCTRL 0xb0
#define ST7789V_CMD_RGBCTRL 0xb1
#define ST7789V_CMD_PORCTRL 0xb2
#define ST7789V_CMD_CMD2EN 0xdf
#define ST7789V_CMD_DGMEN 0xba
#define ST7789V_CMD_GCTRL 0xb7
#define ST7789V_CMD_VCOMS 0xbb
#define ST7789V_CMD_LCMCTRL 0xc0
#define ST7789V_CMD_VDVVRHEN 0xc2
#define ST7789V_CMD_VRH 0xc3
#define ST7789V_CMD_VDS 0xc4
#define ST7789V_CMD_FRCTRL2 0xc6
#define ST7789V_CMD_PWCTRL1 0xd0
#define ST7789V_CMD_PVGAMCTRL 0xe0
#define ST7789V_CMD_NVGAMCTRL 0xe1
#define ST7789V_CMD_NONE 0xff

#define ST7789V_PIXEL_SIZE 2u
/* Largest physical row this driver will ever emit (280 px * 2 bytes). */
#define ST7789V_MAX_OUT_WIDTH 280u

struct st7789v_config {
	struct spi_dt_spec bus;
	struct gpio_dt_spec cmd_data_gpio;
	struct gpio_dt_spec reset_gpio;
	uint8_t vcom;
	uint8_t gctrl;
	bool vdv_vrh_enable;
	uint8_t vrh_value;
	uint8_t vdv_value;
	uint8_t mdac;
	uint8_t gamma;
	uint8_t colmod;
	uint8_t lcm;
	uint8_t porch_param[5];
	uint8_t cmd2en_param[4];
	uint8_t pwctrl1_param[2];
	uint8_t pvgam_param[14];
	uint8_t nvgam_param[14];
	uint8_t ram_param[2];
	uint8_t rgb_param[3];
	uint16_t panel_width;
	uint16_t panel_height;
	uint16_t logical_width;
	uint16_t logical_height;
	uint8_t scale;
};

struct st7789v_data {
	uint16_t x_offset; /* panel RAM column offset */
	uint16_t y_offset; /* panel RAM row offset */
	uint16_t win_x;    /* top-left of the upscaled logical area, panel coords */
	uint16_t win_y;
	enum display_pixel_format pf;
};

/* 1bpp buffer rows are expanded into this line, one physical row at a time. */
static uint8_t out_line[ST7789V_MAX_OUT_WIDTH * ST7789V_PIXEL_SIZE];
/* Zero line used to blank the panel once at init. */
static const uint8_t blank_line[ST7789V_MAX_OUT_WIDTH * ST7789V_PIXEL_SIZE];

static void st7789v_transmit(const struct device *dev, uint8_t cmd, const uint8_t *tx_data,
			     size_t tx_count)
{
	const struct st7789v_config *config = dev->config;
	uint16_t data = cmd;

	struct spi_buf tx_buf = {.buf = &cmd, .len = 1};
	struct spi_buf_set tx_bufs = {.buffers = &tx_buf, .count = 1};

	if (config->cmd_data_gpio.port != NULL) {
		if (cmd != ST7789V_CMD_NONE) {
			gpio_pin_set_dt(&config->cmd_data_gpio, 1);
			spi_write_dt(&config->bus, &tx_bufs);
		}

		if (tx_data != NULL) {
			tx_buf.buf = (void *)tx_data;
			tx_buf.len = tx_count;
			gpio_pin_set_dt(&config->cmd_data_gpio, 0);
			spi_write_dt(&config->bus, &tx_bufs);
		}
	} else {
		tx_buf.buf = &data;
		tx_buf.len = 2;

		if (cmd != ST7789V_CMD_NONE) {
			spi_write_dt(&config->bus, &tx_bufs);
		}

		if (tx_data != NULL) {
			for (size_t index = 0; index < tx_count; ++index) {
				data = 0x0100 | tx_data[index];
				spi_write_dt(&config->bus, &tx_bufs);
			}
		}
	}
}

static void st7789v_reset_display(const struct device *dev)
{
	const struct st7789v_config *config = dev->config;

	if (config->reset_gpio.port != NULL) {
		k_sleep(K_MSEC(1));
		gpio_pin_set_dt(&config->reset_gpio, 1);
		k_sleep(K_MSEC(6));
		gpio_pin_set_dt(&config->reset_gpio, 0);
		k_sleep(K_MSEC(20));
	} else {
		st7789v_transmit(dev, ST7789V_CMD_SW_RESET, NULL, 0);
		k_sleep(K_MSEC(5));
	}
}

static int st7789v_blanking_on(const struct device *dev)
{
	st7789v_transmit(dev, ST7789V_CMD_DISP_OFF, NULL, 0);
	return 0;
}

static int st7789v_blanking_off(const struct device *dev)
{
	st7789v_transmit(dev, ST7789V_CMD_DISP_ON, NULL, 0);
	return 0;
}

static void st7789v_set_mem_area(const struct device *dev, uint16_t x, uint16_t y, uint16_t w,
				 uint16_t h)
{
	const struct st7789v_data *data = dev->data;
	uint16_t spi_data[2];
	uint16_t ram_x = x + data->x_offset;
	uint16_t ram_y = y + data->y_offset;

	spi_data[0] = sys_cpu_to_be16(ram_x);
	spi_data[1] = sys_cpu_to_be16(ram_x + w - 1);
	st7789v_transmit(dev, ST7789V_CMD_CASET, (const uint8_t *)&spi_data[0], 4);

	spi_data[0] = sys_cpu_to_be16(ram_y);
	spi_data[1] = sys_cpu_to_be16(ram_y + h - 1);
	st7789v_transmit(dev, ST7789V_CMD_RASET, (const uint8_t *)&spi_data[0], 4);
}

static void st7789v_clear_panel(const struct device *dev)
{
	const struct st7789v_config *config = dev->config;

	st7789v_set_mem_area(dev, 0, 0, config->panel_width, config->panel_height);
	for (uint16_t row = 0; row < config->panel_height; row++) {
		st7789v_transmit(dev, row == 0 ? ST7789V_CMD_RAMWR : ST7789V_CMD_NONE,
				 blank_line, (size_t)config->panel_width * ST7789V_PIXEL_SIZE);
	}
}

/*
 * LVGL mono flush buffer layout (SCREEN_INFO_MONO_VTILED): one byte per pixel
 * column per 8-row page, bit 0 = top row of the page. With PIXEL_FORMAT_MONO10
 * a set bit is the LVGL background (white) and a clear bit is foreground, so
 * bit 1 maps to black and bit 0 to white on the panel (matching the inverted
 * SH1106 look: dark background, lit content).
 */
static int st7789v_write(const struct device *dev, uint16_t x, uint16_t y,
			 const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct st7789v_config *config = dev->config;
	const struct st7789v_data *data = dev->data;
	const uint8_t *src = buf;
	uint16_t pages;
	uint16_t out_w;
	uint16_t out_x;
	uint16_t out_y;
	bool first = true;

	if (src == NULL || desc->width == 0u || desc->height == 0u) {
		return -EINVAL;
	}
	if ((y & 0x7u) != 0u || (desc->height & 0x7u) != 0u) {
		LOG_ERR("Unsupported vertical origin/height (%u, %u)", y, desc->height);
		return -EINVAL;
	}
	if (desc->pitch < desc->width) {
		LOG_ERR("Pitch is smaller than width");
		return -EINVAL;
	}
	if ((uint32_t)x + desc->width > config->logical_width ||
	    (uint32_t)y + desc->height > config->logical_height) {
		LOG_ERR("Flush area out of logical bounds");
		return -EINVAL;
	}

	out_w = (uint16_t)(desc->width * config->scale);
	if (out_w > ST7789V_MAX_OUT_WIDTH) {
		LOG_ERR("Expanded row too wide: %u", out_w);
		return -EINVAL;
	}

	pages = desc->height / 8u;
	out_x = (uint16_t)(data->win_x + x * config->scale);
	out_y = (uint16_t)(data->win_y + y * config->scale);
	st7789v_set_mem_area(dev, out_x, out_y, out_w, (uint16_t)(desc->height * config->scale));

	for (uint16_t p = 0; p < pages; p++) {
		const uint8_t *page = src + (size_t)p * desc->width;

		for (uint8_t bit = 0; bit < 8u; bit++) {
			uint8_t *o = out_line;

			for (uint16_t sx = 0; sx < desc->width; sx++) {
				uint8_t px = (uint8_t)((page[sx] >> bit) & 1u);
				bool white = (data->pf == PIXEL_FORMAT_MONO10) ? (px == 0u)
									       : (px == 1u);
				uint16_t color = white ? 0xFFFFu : 0x0000u;
				uint8_t hi = (uint8_t)(color >> 8);
				uint8_t lo = (uint8_t)(color & 0xFFu);

				for (uint8_t k = 0; k < config->scale; k++) {
					*o++ = hi;
					*o++ = lo;
				}
			}

			for (uint8_t r = 0; r < config->scale; r++) {
				st7789v_transmit(dev,
						 first ? ST7789V_CMD_RAMWR : ST7789V_CMD_NONE,
						 out_line,
						 (size_t)out_w * ST7789V_PIXEL_SIZE);
				first = false;
			}
		}
	}

	return 0;
}

static void st7789v_get_capabilities(const struct device *dev,
				     struct display_capabilities *capabilities)
{
	const struct st7789v_config *config = dev->config;
	const struct st7789v_data *data = dev->data;

	memset(capabilities, 0, sizeof(struct display_capabilities));
	capabilities->x_resolution = config->logical_width;
	capabilities->y_resolution = config->logical_height;
	capabilities->supported_pixel_formats = PIXEL_FORMAT_MONO10 | PIXEL_FORMAT_MONO01;
	capabilities->current_pixel_format = data->pf;
	capabilities->screen_info = SCREEN_INFO_MONO_VTILED;
	capabilities->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int st7789v_set_pixel_format(const struct device *dev,
				    const enum display_pixel_format pixel_format)
{
	struct st7789v_data *data = dev->data;

	if (pixel_format == PIXEL_FORMAT_MONO10 || pixel_format == PIXEL_FORMAT_MONO01) {
		data->pf = pixel_format;
		return 0;
	}
	LOG_ERR("Pixel format change not implemented");
	return -ENOTSUP;
}

static int st7789v_set_orientation(const struct device *dev,
				   const enum display_orientation orientation)
{
	if (orientation == DISPLAY_ORIENTATION_NORMAL) {
		return 0;
	}
	LOG_ERR("Orientation change not supported");
	return -ENOTSUP;
}

static void st7789v_lcd_init(const struct device *dev)
{
	const struct st7789v_config *config = dev->config;
	uint8_t tmp;

	st7789v_transmit(dev, ST7789V_CMD_CMD2EN, config->cmd2en_param,
			 sizeof(config->cmd2en_param));
	st7789v_transmit(dev, ST7789V_CMD_PORCTRL, config->porch_param,
			 sizeof(config->porch_param));

	tmp = 0x00;
	st7789v_transmit(dev, ST7789V_CMD_DGMEN, &tmp, 1);

	tmp = 0x0f;
	st7789v_transmit(dev, ST7789V_CMD_FRCTRL2, &tmp, 1);

	st7789v_transmit(dev, ST7789V_CMD_GCTRL, &config->gctrl, 1);
	st7789v_transmit(dev, ST7789V_CMD_VCOMS, &config->vcom, 1);

	if (config->vdv_vrh_enable) {
		tmp = 0x01;
		st7789v_transmit(dev, ST7789V_CMD_VDVVRHEN, &tmp, 1);
		st7789v_transmit(dev, ST7789V_CMD_VRH, &config->vrh_value, 1);
		st7789v_transmit(dev, ST7789V_CMD_VDS, &config->vdv_value, 1);
	}

	st7789v_transmit(dev, ST7789V_CMD_PWCTRL1, config->pwctrl1_param,
			 sizeof(config->pwctrl1_param));
	st7789v_transmit(dev, ST7789V_CMD_MADCTL, &config->mdac, 1);
	st7789v_transmit(dev, ST7789V_CMD_COLMOD, &config->colmod, 1);
	st7789v_transmit(dev, ST7789V_CMD_LCMCTRL, &config->lcm, 1);
	st7789v_transmit(dev, ST7789V_CMD_GAMSET, &config->gamma, 1);
	st7789v_transmit(dev, ST7789V_CMD_INV_ON, NULL, 0);
	st7789v_transmit(dev, ST7789V_CMD_PVGAMCTRL, config->pvgam_param,
			 sizeof(config->pvgam_param));
	st7789v_transmit(dev, ST7789V_CMD_NVGAMCTRL, config->nvgam_param,
			 sizeof(config->nvgam_param));
	st7789v_transmit(dev, ST7789V_CMD_RAMCTRL, config->ram_param, sizeof(config->ram_param));
	st7789v_transmit(dev, ST7789V_CMD_RGBCTRL, config->rgb_param, sizeof(config->rgb_param));
}

static int st7789v_init(const struct device *dev)
{
	const struct st7789v_config *config = dev->config;
	struct st7789v_data *data = dev->data;

	if (!spi_is_ready_dt(&config->bus)) {
		LOG_ERR("SPI device not ready");
		return -ENODEV;
	}
	if (config->reset_gpio.port != NULL) {
		if (!gpio_is_ready_dt(&config->reset_gpio)) {
			LOG_ERR("Reset GPIO device not ready");
			return -ENODEV;
		}
		if (gpio_pin_configure_dt(&config->reset_gpio, GPIO_OUTPUT_INACTIVE)) {
			LOG_ERR("Couldn't configure reset pin");
			return -EIO;
		}
	}
	if (config->cmd_data_gpio.port != NULL) {
		if (!gpio_is_ready_dt(&config->cmd_data_gpio)) {
			LOG_ERR("CMD/DATA GPIO device not ready");
			return -ENODEV;
		}
		if (gpio_pin_configure_dt(&config->cmd_data_gpio, GPIO_OUTPUT)) {
			LOG_ERR("Couldn't configure CMD/DATA pin");
			return -EIO;
		}
	}

	data->pf = PIXEL_FORMAT_MONO10;
	data->win_x = (uint16_t)((config->panel_width - config->logical_width * config->scale) / 2u);
	data->win_y = (uint16_t)((config->panel_height - config->logical_height * config->scale) / 2u);

	st7789v_reset_display(dev);
	st7789v_blanking_on(dev);
	st7789v_lcd_init(dev);
	st7789v_transmit(dev, ST7789V_CMD_SLEEP_OUT, NULL, 0);
	k_sleep(K_MSEC(120));
	st7789v_clear_panel(dev);

	LOG_INF("ST7789V mono %ux%u @%ux upscaled to %ux%u window at (%u,%u)",
		config->logical_width, config->logical_height, config->scale,
		config->logical_width * config->scale, config->logical_height * config->scale,
		data->win_x, data->win_y);

	return 0;
}

#ifdef CONFIG_PM_DEVICE
static int st7789v_pm_action(const struct device *dev, enum pm_device_action action)
{
	switch (action) {
	case PM_DEVICE_ACTION_RESUME:
		st7789v_transmit(dev, ST7789V_CMD_SLEEP_OUT, NULL, 0);
		break;
	case PM_DEVICE_ACTION_SUSPEND:
		st7789v_transmit(dev, ST7789V_CMD_SLEEP_IN, NULL, 0);
		break;
	default:
		return -ENOTSUP;
	}
	return 0;
}
#endif /* CONFIG_PM_DEVICE */

static const struct display_driver_api st7789v_api = {
	.blanking_on = st7789v_blanking_on,
	.blanking_off = st7789v_blanking_off,
	.write = st7789v_write,
	.get_capabilities = st7789v_get_capabilities,
	.set_pixel_format = st7789v_set_pixel_format,
	.set_orientation = st7789v_set_orientation,
};

#define ST7789V_INIT(inst)                                                                         \
	BUILD_ASSERT(DT_INST_PROP(inst, logical_width) * DT_INST_PROP(inst, scale) <=               \
			     DT_INST_PROP(inst, width),                                            \
		     "upscaled logical width exceeds panel width");                                \
	BUILD_ASSERT(DT_INST_PROP(inst, logical_height) * DT_INST_PROP(inst, scale) <=              \
			     DT_INST_PROP(inst, height),                                           \
		     "upscaled logical height exceeds panel height");                              \
	BUILD_ASSERT(DT_INST_PROP(inst, logical_width) * DT_INST_PROP(inst, scale) <=               \
			     ST7789V_MAX_OUT_WIDTH,                                                \
		     "upscaled row exceeds driver line buffer");                                   \
	static const struct st7789v_config st7789v_config_##inst = {                               \
		.bus = SPI_DT_SPEC_INST_GET(                                                       \
			inst, SPI_OP_MODE_MASTER | SPI_WORD_SET(8), 0),                            \
		.cmd_data_gpio = GPIO_DT_SPEC_INST_GET_OR(inst, cmd_data_gpios, {}),               \
		.reset_gpio = GPIO_DT_SPEC_INST_GET_OR(inst, reset_gpios, {}),                     \
		.vcom = DT_INST_PROP(inst, vcom),                                                  \
		.gctrl = DT_INST_PROP(inst, gctrl),                                                \
		.vdv_vrh_enable =                                                                  \
			(DT_INST_NODE_HAS_PROP(inst, vrhs) && DT_INST_NODE_HAS_PROP(inst, vdvs)),  \
		.vrh_value = DT_INST_PROP_OR(inst, vrhs, 0),                                       \
		.vdv_value = DT_INST_PROP_OR(inst, vdvs, 0),                                       \
		.mdac = DT_INST_PROP(inst, mdac),                                                  \
		.gamma = DT_INST_PROP(inst, gamma),                                                \
		.colmod = DT_INST_PROP(inst, colmod),                                              \
		.lcm = DT_INST_PROP(inst, lcm),                                                    \
		.porch_param = DT_INST_PROP(inst, porch_param),                                    \
		.cmd2en_param = DT_INST_PROP(inst, cmd2en_param),                                  \
		.pwctrl1_param = DT_INST_PROP(inst, pwctrl1_param),                                \
		.pvgam_param = DT_INST_PROP(inst, pvgam_param),                                    \
		.nvgam_param = DT_INST_PROP(inst, nvgam_param),                                    \
		.ram_param = DT_INST_PROP(inst, ram_param),                                        \
		.rgb_param = DT_INST_PROP(inst, rgb_param),                                        \
		.panel_width = DT_INST_PROP(inst, width),                                          \
		.panel_height = DT_INST_PROP(inst, height),                                        \
		.logical_width = DT_INST_PROP(inst, logical_width),                                \
		.logical_height = DT_INST_PROP(inst, logical_height),                              \
		.scale = DT_INST_PROP(inst, scale),                                                \
	};                                                                                         \
                                                                                                   \
	static struct st7789v_data st7789v_data_##inst = {                                         \
		.x_offset = DT_INST_PROP(inst, x_offset),                                          \
		.y_offset = DT_INST_PROP(inst, y_offset),                                          \
	};                                                                                         \
                                                                                                   \
	PM_DEVICE_DT_INST_DEFINE(inst, st7789v_pm_action);                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, &st7789v_init, PM_DEVICE_DT_INST_GET(inst),                    \
			      &st7789v_data_##inst, &st7789v_config_##inst, POST_KERNEL,           \
			      CONFIG_DISPLAY_INIT_PRIORITY, &st7789v_api);

DT_INST_FOREACH_STATUS_OKAY(ST7789V_INIT)
