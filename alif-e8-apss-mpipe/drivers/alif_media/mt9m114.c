/*
 * Copyright (c) 2019, Linaro Limited
 * Copyright 2024 NXP
 *
 * SPDX-License-Identifier: Apache-2.0 AND LicenseRef-Alif-Semiconductor
 * Pack startup adaptation: see licenses/Alif-Semiconductor.txt.
 */

#define DT_DRV_COMPAT aptina_mt9m114_alif_mipi

#include <zephyr/device.h>
#include <zephyr/kernel.h>

#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/video.h>
#include <zephyr/sys/byteorder.h>

#include <zephyr/drivers/gpio.h>

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(mt9m114, CONFIG_VIDEO_LOG_LEVEL);

#define MT9M114_CHIP_ID_VAL 0x2481

/* Sysctl registers */
#define MT9M114_CHIP_ID 0x0000
#define MT9M114_COMMAND_REGISTER 0x0080
#define MT9M114_COMMAND_REGISTER_APPLY_PATCH BIT(0)
#define MT9M114_COMMAND_REGISTER_SET_STATE BIT(1)
#define MT9M114_COMMAND_REGISTER_REFRESH BIT(2)
#define MT9M114_COMMAND_REGISTER_WAIT_FOR_EVENT BIT(3)
#define MT9M114_COMMAND_REGISTER_OK BIT(15)
#define MT9M114_RST_AND_MISC_CONTROL 0x001A
#define MT9M114_MIPI_CONTROL_REGISTER 0x3C40
#define MT9M114_MIPI_CONTROL_REGISTER_CONT_CLK BIT(2)

/* Camera Control registers */
#define MT9M114_CAM_SENSOR_CFG_Y_ADDR_START 0xC800
#define MT9M114_CAM_SENSOR_CFG_X_ADDR_START 0xC802
#define MT9M114_CAM_SENSOR_CFG_Y_ADDR_END 0xC804
#define MT9M114_CAM_SENSOR_CFG_X_ADDR_END 0xC806
#define MT9M114_CAM_SENSOR_CFG_CPIPE_LAST_ROW 0xC818
#define MT9M114_CAM_SENSOR_CTRL_READ_MODE 0xC834
#define MT9M114_CAM_CROP_WINDOW_WIDTH 0xC858
#define MT9M114_CAM_CROP_WINDOW_HEIGHT 0xC85A
#define MT9M114_CAM_OUTPUT_WIDTH 0xC868
#define MT9M114_CAM_OUTPUT_HEIGHT 0xC86A
#define MT9M114_CAM_OUTPUT_FORMAT 0xC86C
#define MT9M114_CAM_STAT_AWB_CLIP_WINDOW_XEND 0xC918
#define MT9M114_CAM_STAT_AWB_CLIP_WINDOW_YEND 0xC91A
#define MT9M114_CAM_STAT_AE_INITIAL_WINDOW_XEND 0xC920
#define MT9M114_CAM_STAT_AE_INITIAL_WINDOW_YEND 0xC922

/* System Manager registers */
#define MT9M114_SYSMGR_NEXT_STATE 0xDC00
#define MT9M114_SYSMGR_CURRENT_STATE 0xDC01

/* System States */
#define MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE 0x28
#define MT9M114_SYS_STATE_START_STREAMING 0x34
#define MT9M114_SYS_STATE_ENTER_SUSPEND 0x40
#define MT9M114_SYS_STATE_ENTER_STANDBY 0x50
#define MT9M114_SYS_STATE_STANDBY 0x52

/* Camera output format */
#define MT9M114_CAM_OUTPUT_FORMAT_FORMAT_YUV (0 << 8)
#define MT9M114_CAM_OUTPUT_FORMAT_FORMAT_RGB BIT(8)
#define MT9M114_CAM_OUTPUT_FORMAT_BAYER (2 << 8)
#define MT9M114_CAM_OUTPUT_FORMAT_FORMAT_Y10P (0 << 10)
#define MT9M114_CAM_OUTPUT_FORMAT_FORMAT_GREY (3 << 10)

/* Camera control masks */
#define MT9M114_CAM_SENSOR_CTRL_HORZ_FLIP_EN BIT(0)
#define MT9M114_CAM_SENSOR_CTRL_VERT_FLIP_EN BIT(1)

struct mt9m114_config
{
    struct i2c_dt_spec i2c;
    const struct gpio_dt_spec power_gpio;
    const struct gpio_dt_spec resetn_gpio; /* Active low Reset */
};

struct mt9m114_data
{
    struct video_format fmt;
};

struct mt9m114_reg
{
    uint16_t addr;
    uint16_t value_size;
    uint32_t value;
};

#if defined(CONFIG_FACE_CAMERA_20FPS)
    /* DK-E8 supplies 20 MHz XVCLK. The pack PLL yields a 40 MHz pixel clock.
     * Keep the 1590-pixel line timing and lengthen vertical blanking:
     * 1258 lines * 1590 pixels / 40 MHz = 50.006 ms.
     */
    #define MT9M114_VGA_PIXEL_CLOCK 40000000U
    #define MT9M114_VGA_FRAME_LINES 1258U
    #define MT9M114_VGA_AE_RATE (20U * 256U)
#else
    #define MT9M114_VGA_PIXEL_CLOCK 0x02dc6c00U
    #define MT9M114_VGA_FRAME_LINES 0x03eeU
    #define MT9M114_VGA_AE_RATE 0x1e02U
#endif

#include "mt9m114_pack.h"

#define MT9M114_VIDEO_FORMAT_CAP(width, height, format)                                                                \
    {.pixelformat = (format),                                                                                          \
     .width_min = (width),                                                                                             \
     .width_max = (width),                                                                                             \
     .height_min = (height),                                                                                           \
     .height_max = (height),                                                                                           \
     .width_step = 0,                                                                                                  \
     .height_step = 0}

static const struct video_format_cap fmts[] = {MT9M114_VIDEO_FORMAT_CAP(640, 480, VIDEO_PIX_FMT_RGB565), {0}};

static int mt9m114_write_reg(const struct device *dev, uint16_t reg_addr, uint8_t reg_size, const void *value)
{
    const struct mt9m114_config *cfg = dev->config;
    uint8_t tx[6];
    uint32_t val = 0;
    if (reg_size != 1 && reg_size != 2 && reg_size != 4)
    {
        return -EINVAL;
    }
    memcpy(&val, value, reg_size);
    sys_put_be16(reg_addr, tx);
    if (reg_size == 1)
    {
        tx[2] = val;
    }
    else if (reg_size == 2)
    {
        sys_put_be16(val, tx + 2);
    }
    else
    {
        sys_put_be32(val, tx + 2);
    }
    return i2c_write_dt(&cfg->i2c, tx, reg_size + 2);
}

static int mt9m114_read_reg(const struct device *dev, uint16_t reg_addr, uint8_t reg_size, void *value)
{
    const struct mt9m114_config *cfg = dev->config;
    int err;

    if (reg_size != 1 && reg_size != 2 && reg_size != 4)
    {
        return -ENOTSUP;
    }

    /* The DK-E8 pack completes the pointer write with STOP before reading. */
    uint8_t addr[2];
    uint8_t rx[4];
    sys_put_be16(reg_addr, addr);
    err = i2c_write_dt(&cfg->i2c, addr, sizeof(addr));
    if (err)
    {
        return err;
    }
    err = i2c_read_dt(&cfg->i2c, rx, reg_size);
    if (err)
    {
        return err;
    }

    switch (reg_size)
    {
    case 2:
        *(uint16_t *)value = sys_get_be16(rx);
        break;
    case 4:
        *(uint32_t *)value = sys_get_be32(rx);
        break;
    case 1:
        *(uint8_t *)value = rx[0];
        break;
    default:
        return -ENOTSUP;
    }

    return 0;
}

static int mt9m114_write_all(const struct device *dev, const struct mt9m114_reg *reg)
{
    int i = 0;

    while (reg[i].value_size)
    {
        int err;

        err = mt9m114_write_reg(dev, reg[i].addr, reg[i].value_size, &reg[i].value);
        if (err)
        {
            return err;
        }

        i++;
    }

    return 0;
}

static int mt9m114_reset(const struct device *dev)
{
    const struct mt9m114_config *cfg = dev->config;
    int ret;
    if (!gpio_is_ready_dt(&cfg->power_gpio) || !gpio_is_ready_dt(&cfg->resetn_gpio))
    {
        return -ENODEV;
    }
    ret = gpio_pin_configure_dt(&cfg->power_gpio, GPIO_OUTPUT_INACTIVE);
    if (ret)
    {
        return ret;
    }

    if (cfg->resetn_gpio.port)
    {
        ret = gpio_pin_configure_dt(&cfg->resetn_gpio, GPIO_OUTPUT_INACTIVE);
        if (ret)
        {
            LOG_ERR("GPIO configuration failed: %d", ret);
            return ret;
        }

        /* Power low, reset high, power high, then assert reset: DK-E8 pack. */
        ret = gpio_pin_set_dt(&cfg->power_gpio, 1);
        if (ret)
        {
            return ret;
        }
        ret = gpio_pin_set_dt(&cfg->resetn_gpio, 1); /* assert reset (pin LOW) */
        if (ret)
        {
            LOG_ERR("Failed to assert reset GPIO: %d", ret);
            return ret;
        }
        k_msleep(50);
        ret = gpio_pin_set_dt(&cfg->resetn_gpio, 0); /* release reset (pin HIGH) */
        if (ret)
        {
            LOG_ERR("Failed to release reset GPIO: %d", ret);
            return ret;
        }
    }
    else
    {
        LOG_DBG("No reset GPIO configured");
    }

    k_msleep(50);
    return 0;
}

static int mt9m114_software_reset(const struct device *dev)
{
    uint16_t value = 1;
    int ret = mt9m114_write_reg(dev, MT9M114_RST_AND_MISC_CONTROL, 2, &value);

    if (ret)
    {
        return ret;
    }
    k_msleep(10);
    value = 0;
    ret = mt9m114_write_reg(dev, MT9M114_RST_AND_MISC_CONTROL, 2, &value);
    if (ret)
    {
        return ret;
    }
    k_msleep(100);
    return 0;
}

static int mt9m114_poll_command(const struct device *dev, uint32_t command)
{
    uint16_t val;
    int err;

    /* Check that the FW is ready to accept a new command. */
    for (int i = 0; i < 2000; i++)
    {
        err = mt9m114_read_reg(dev, MT9M114_COMMAND_REGISTER, 2, &val);
        if (err)
        {
            return err;
        }

        if (!(val & command))
        {
            break;
        }

        k_sleep(K_MSEC(1));
    }

    if (val & command)
    {
        LOG_ERR("Command 0x%x completion timeout!\n", command);
        return -ETIMEDOUT;
    }

    if (!(val & MT9M114_COMMAND_REGISTER_OK))
    {
        LOG_ERR("Command 0x%x failed!\n", command);
        return -EIO;
    }

    return 0;
}

static int mt9m114_set_state(const struct device *dev, uint8_t state)
{
    uint16_t val;
    int err;

    /* Set next state. */
    err = mt9m114_write_reg(dev, MT9M114_SYSMGR_NEXT_STATE, 1, &state);
    if (err)
    {
        return err;
    }

    err = mt9m114_poll_command(dev, MT9M114_COMMAND_REGISTER_SET_STATE);
    if (err)
    {
        return err;
    }

    /* Issue the Set State command. */
    val = MT9M114_COMMAND_REGISTER_SET_STATE | MT9M114_COMMAND_REGISTER_OK;
    err = mt9m114_write_reg(dev, MT9M114_COMMAND_REGISTER, 2, &val);
    if (err)
    {
        return err;
    }
    return mt9m114_poll_command(dev, MT9M114_COMMAND_REGISTER_SET_STATE);
}

static int mt9m114_set_output_format(const struct device *dev, int pixel_format)
{
    int ret = 0;
    uint16_t output_format;

    if (pixel_format == VIDEO_PIX_FMT_RGB565)
    {
        output_format = MT9M114_CAM_OUTPUT_FORMAT_FORMAT_RGB;
    }
    else if (pixel_format == VIDEO_PIX_FMT_YUYV)
    {
        output_format = MT9M114_CAM_OUTPUT_FORMAT_FORMAT_YUV;
    }
    else if (pixel_format == VIDEO_PIX_FMT_Y10P)
    {
        output_format = MT9M114_CAM_OUTPUT_FORMAT_FORMAT_Y10P | MT9M114_CAM_OUTPUT_FORMAT_BAYER;
    }
    else if (pixel_format == VIDEO_PIX_FMT_GREY)
    {
        output_format = MT9M114_CAM_OUTPUT_FORMAT_FORMAT_GREY | MT9M114_CAM_OUTPUT_FORMAT_BAYER;
    }
    else
    {
        return -ENOTSUP;
    }

    LOG_DBG("Setting output format reg 0x%04x = 0x%04x (pixfmt 0x%08x)",
            MT9M114_CAM_OUTPUT_FORMAT,
            output_format,
            pixel_format);
    ret = mt9m114_write_reg(dev, MT9M114_CAM_OUTPUT_FORMAT, sizeof(output_format), &output_format);
    if (ret)
    {
        LOG_ERR("Output format write failed, I2C err: %d", ret);
    }

    return ret;
}

static int mt9m114_set_fmt(const struct device *dev, struct video_format *fmt)
{
    struct mt9m114_data *drv_data = dev->data;
    int ret;
    int i = 0;

    while (fmts[i].pixelformat)
    {
        if (fmt->pixelformat == fmts[i].pixelformat && fmt->width >= fmts[i].width_min &&
            fmt->width <= fmts[i].width_max && fmt->height >= fmts[i].height_min && fmt->height <= fmts[i].height_max)
        {
            break;
        }
        i++;
    }

    if (i == (ARRAY_SIZE(fmts) - 1))
    {
        LOG_ERR("Unsupported pixel format or resolution");
        return -ENOTSUP;
    }

    if (!memcmp(&drv_data->fmt, fmt, sizeof(drv_data->fmt)))
    {
        /* nothing to do */
        return 0;
    }

    LOG_DBG("set_fmt: pixfmt=0x%08x %ux%u", fmt->pixelformat, fmt->width, fmt->height);

    /* Transition out of SUSPEND/any state before writing config registers */
    LOG_DBG("Entering CONFIG_CHANGE before format write");
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE);
    if (ret)
    {
        LOG_ERR("Failed to enter config change state before fmt write");
        return ret;
    }

    /* Set output pixel format */
    ret = mt9m114_set_output_format(dev, fmt->pixelformat);
    if (ret)
    {
        LOG_ERR("Unable to set pixel format");
        return ret;
    }

    /* Apply Config */
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE);
    if (!ret)
    {
        drv_data->fmt = *fmt;
    }
    return ret;
}

static int mt9m114_get_fmt(const struct device *dev, struct video_format *fmt)
{
    struct mt9m114_data *drv_data = dev->data;

    *fmt = drv_data->fmt;

    return 0;
}

static int mt9m114_set_stream(const struct device *dev, bool enable, enum video_buf_type type)
{
    return enable ? mt9m114_set_state(dev, MT9M114_SYS_STATE_START_STREAMING)
                  : mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_SUSPEND);
}

static int mt9m114_get_caps(const struct device *dev, struct video_caps *caps)
{
    caps->format_caps = fmts;
    return 0;
}

static DEVICE_API(video, mt9m114_driver_api) = {
    .set_format = mt9m114_set_fmt,
    .get_format = mt9m114_get_fmt,
    .get_caps = mt9m114_get_caps,
    .set_stream = mt9m114_set_stream,
};

/* Keep the pack's burst boundaries, including the two shorter final bursts. */
static int mt9m114_patch_burst(const struct device *dev, uint16_t addr, const uint16_t *words, size_t count)
{
    const struct mt9m114_config *cfg = dev->config;
    uint8_t tx[2 + 24 * 2];

    if (count > 24)
    {
        return -EINVAL;
    }
    sys_put_be16(addr, tx);
    for (size_t i = 0; i < count; i++)
    {
        sys_put_be16(words[i], tx + 2 + i * 2);
    }
    return i2c_write_dt(&cfg->i2c, tx, 2 + count * 2);
}

static int mt9m114_apply_patch(const struct device *dev, bool adaptive)
{
    const struct mt9m114_reg *load =
        adaptive ? mt9m114_load_patch_adaptive_sensitivity : mt9m114_load_patch_black_level_correction_fix;
    const struct mt9m114_reg *apply =
        adaptive ? mt9m114_apply_patch_adaptive_sensitivity : mt9m114_apply_patch_black_level_correction_fix;
    unsigned first = adaptive ? 7 : 0;
    unsigned end = adaptive ? 29 : 7;
    uint16_t addr = adaptive ? 0xd12c : 0xd000;
    uint16_t command = MT9M114_COMMAND_REGISTER_OK;
    uint8_t status;
    int ret = mt9m114_write_all(dev, load);

    if (ret)
    {
        return ret;
    }
    for (unsigned i = first; i < end; i++)
    {
        size_t count = i == 6 ? 6 : i == 28 ? 10 : 24;
        ret = mt9m114_patch_burst(dev, addr, sensor_patch_reg_burst[i], count);
        if (ret)
        {
            return ret;
        }
        addr += count * 2;
    }
    ret = mt9m114_write_all(dev, apply);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_reg(dev, MT9M114_COMMAND_REGISTER, 2, &command);
    if (ret)
    {
        return ret;
    }
    command |= MT9M114_COMMAND_REGISTER_APPLY_PATCH;
    ret = mt9m114_write_reg(dev, MT9M114_COMMAND_REGISTER, 2, &command);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_poll_command(dev, MT9M114_COMMAND_REGISTER_APPLY_PATCH);
    if (ret)
    {
        return ret;
    }
    /* PATCHLDR_APPLY_STATUS: zero confirms successful patch application. */
    ret = mt9m114_read_reg(dev, 0xe008, 1, &status);
    return ret ? ret : status ? -EIO : 0;
}

static int mt9m114_configure_vga(const struct device *dev)
{
    int ret = mt9m114_poll_command(dev, MT9M114_COMMAND_REGISTER_SET_STATE);

    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_all(dev, mt9m114_cfg_resolution);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_all(dev, mt9m114_init_sensor_optimization);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_apply_patch(dev, false);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_apply_patch(dev, true);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_all(dev, mt9m114_init_awb_ae);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_all(dev, mt9m114_init_mipi);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_SUSPEND);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_START_STREAMING);
    if (ret)
    {
        return ret;
    }
    ret = mt9m114_write_all(dev, mt9m114_speedup_awb_ae);
    if (ret)
    {
        return ret;
    }
    return mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE);
}

static int mt9m114_init(const struct device *dev)
{
    LOG_INF("MT9M114 initialization starting...");

    struct video_format fmt;
    uint16_t val;
    int ret;

    /* Reset */
    LOG_INF("Resetting sensor...");
    ret = mt9m114_reset(dev);
    if (ret)
    {
        LOG_ERR("Unable to reset chip");
        return ret;
    }

    ret = mt9m114_software_reset(dev);
    if (ret)
    {
        LOG_ERR("Software reset failed: %d", ret);
        return ret;
    }

    LOG_DBG("Reading chip ID...");
    ret = mt9m114_read_reg(dev, MT9M114_CHIP_ID, sizeof(val), &val);
    if (ret)
    {
        LOG_ERR("Unable to read chip ID - I2C error");
        return ret;
    }

    if (val != MT9M114_CHIP_ID_VAL)
    {
        LOG_ERR("Wrong ID: %04x (exp %04x)", val, MT9M114_CHIP_ID_VAL);
        return -ENODEV;
    }

    LOG_INF("Chip ID verified: 0x%04x", val);

    ret = mt9m114_configure_vga(dev);
    if (ret)
    {
        LOG_ERR("Unable to initialize mt9m114 config");
        return ret;
    }

    /* Set default format to 640x480 RGB565. */
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = VIDEO_BUF_TYPE_OUTPUT;
    fmt.pixelformat = VIDEO_PIX_FMT_RGB565;
    fmt.width = 640;
    fmt.height = 480;
    fmt.pitch = fmt.width * 2;
    fmt.size = fmt.pitch * fmt.height;

    ret = mt9m114_set_fmt(dev, &fmt);
    if (ret)
    {
        LOG_ERR("Unable to configure default format");
        return -EIO;
    }

    /* Put MT9M114 sensor lanes in LP11 mode. */
    {
        ret = mt9m114_read_reg(dev, MT9M114_MIPI_CONTROL_REGISTER, 2, &val);
        if (ret)
        {
            return ret;
        }

        val &= ~MT9M114_MIPI_CONTROL_REGISTER_CONT_CLK;

        ret = mt9m114_write_reg(dev, MT9M114_MIPI_CONTROL_REGISTER, 2, &val);
        if (ret)
        {
            return ret;
        }
    }

    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_CONFIG_CHANGE);
    if (ret)
    {
        return ret;
    }

    /* Suspend any stream to put lanes in LP11 */
    ret = mt9m114_set_state(dev, MT9M114_SYS_STATE_ENTER_SUSPEND);
    if (ret)
    {
        LOG_ERR("Failed to enter suspend state: %d", ret);
        return ret;
    }

    /* Give time for SUSPEND state and LP11 to stabilize */
    k_msleep(10);

    LOG_INF("Sensor initialized, MIPI lanes in LP11");

    return 0;
}

#if 1 /* Unique Instance */

static const struct mt9m114_config mt9m114_cfg_0 = {
    .i2c = I2C_DT_SPEC_INST_GET(0),
    .resetn_gpio = GPIO_DT_SPEC_INST_GET(0, reset_gpios),
    .power_gpio = GPIO_DT_SPEC_INST_GET(0, power_gpios),
};

static struct mt9m114_data mt9m114_data_0;

static int mt9m114_init_0(const struct device *dev)
{
    const struct mt9m114_config *cfg = dev->config;

    if (!device_is_ready(cfg->i2c.bus))
    {
        LOG_ERR("Bus device is not ready");
        return -ENODEV;
    }

    return mt9m114_init(dev);
}

DEVICE_DT_INST_DEFINE(0,
                      &mt9m114_init_0,
                      NULL,
                      &mt9m114_data_0,
                      &mt9m114_cfg_0,
                      POST_KERNEL,
                      CONFIG_VIDEO_INIT_PRIORITY,
                      &mt9m114_driver_api);
#endif
