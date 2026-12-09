/* SPDX-License-Identifier: Apache-2.0 */
/* Upstream Alif gates plus the PER_MST pixel dividers used by CDC/CSI.
 * Divider layout follows Alif's Apache-2.0 clock_control_alif_ensemble.c.
 */
#define DT_DRV_COMPAT alif_apss_media_clock
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/dt-bindings/clock/alif-media.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/device_mmio.h>
#include <zephyr/sys/sys_io.h>
struct media_clock_config
{
    DEVICE_MMIO_NAMED_ROM(per_mst);
    DEVICE_MMIO_NAMED_ROM(phy_power);
    const struct device *parent;
};
struct media_clock_data
{
    DEVICE_MMIO_NAMED_RAM(per_mst);
    DEVICE_MMIO_NAMED_RAM(phy_power);
    struct k_spinlock lock;
};
#define DEV_DATA(dev) ((struct media_clock_data *)(dev)->data)
#define DEV_CFG(dev) ((const struct media_clock_config *)(dev)->config)
/* VBAT PWR_CTRL: documented by Alif's APSS PHY implementation. These
 * controls belong to this application's always-on camera/display pipeline.
 * Preserve USB power/isolation, auxiliary supplies and all unrelated bits.
 */
#define MIPI_POWER_MASK (BIT(0) | BIT(4) | BIT(8))
#define MIPI_ISOLATION (BIT(1) | BIT(5) | BIT(9))
#define MIPI_SUPPLY_OVERRIDE (BIT(12) | BIT(13))
static bool pixel(clock_control_subsys_t id)
{
    return (uintptr_t)id == MEDIA_CDC_PIXEL || (uintptr_t)id == MEDIA_CSI_PIXEL;
}
static unsigned int offset(clock_control_subsys_t id) { return (uintptr_t)id == MEDIA_CDC_PIXEL ? 4 : 8; }
static int on(const struct device *dev, clock_control_subsys_t id)
{
    const struct media_clock_config *cfg = dev->config;
    return clock_control_on(cfg->parent, id);
}
static int off(const struct device *dev, clock_control_subsys_t id)
{
    const struct media_clock_config *cfg = dev->config;
    return clock_control_off(cfg->parent, id);
}
static int configure(const struct device *dev, clock_control_subsys_t id, void *data)
{
    if (!pixel(id) || data)
    {
        return -ENOTSUP;
    }
    return on(dev, id);
}
static int get_rate(const struct device *dev, clock_control_subsys_t id, uint32_t *rate)
{
    const struct media_clock_config *cfg = dev->config;
    int ret = clock_control_get_rate(cfg->parent, id, rate);
    if (ret || !pixel(id))
    {
        return ret;
    }
    uint32_t div = (sys_read32(DEVICE_MMIO_NAMED_GET(dev, per_mst) + offset(id)) >> 16) & 0x1ff;
    if (!div)
    {
        return -EIO;
    }
    *rate /= div;
    return 0;
}
static int set_rate(const struct device *dev, clock_control_subsys_t id, clock_control_subsys_rate_t rate)
{
    const struct media_clock_config *cfg = dev->config;
    struct media_clock_data *data = dev->data;
    uint32_t parent_rate, target = (uintptr_t)rate;
    if (!pixel(id) || !target)
    {
        return -EINVAL;
    }
    int ret = clock_control_get_rate(cfg->parent, id, &parent_rate);
    if (ret)
    {
        return ret;
    }
    uint32_t div = DIV_ROUND_CLOSEST(parent_rate, target);
    if (div < 1 || div > 511)
    {
        return -ERANGE;
    }
    k_spinlock_key_t key = k_spin_lock(&data->lock);
    uintptr_t reg = DEVICE_MMIO_NAMED_GET(dev, per_mst) + offset(id);
    sys_write32((sys_read32(reg) & ~(0x1ffU << 16)) | (div << 16), reg);
    k_spin_unlock(&data->lock, key);
    return 0;
}
static int init(const struct device *dev)
{
    const struct media_clock_config *cfg = dev->config;
    if (!device_is_ready(cfg->parent))
    {
        return -ENODEV;
    }
    DEVICE_MMIO_NAMED_MAP(dev, per_mst, K_MEM_CACHE_NONE);
    DEVICE_MMIO_NAMED_MAP(dev, phy_power, K_MEM_CACHE_NONE);
    uintptr_t power = DEVICE_MMIO_NAMED_GET(dev, phy_power);
    /* Enable the PHY supply before removing the TX/RX/PLL power masks and
     * isolation. Clock gates alone leave all three analog blocks disabled
     * with the current APSS boot profile. No SE mailbox is required for
     * these APSS-accessible controls; this does not implement sleep policy.
     */
    sys_set_bits(power, MIPI_SUPPLY_OVERRIDE);
    k_busy_wait(10);
    sys_clear_bits(power, MIPI_POWER_MASK | MIPI_ISOLATION);
    k_busy_wait(10);
    uint32_t state = sys_read32(power);
    if ((state & (MIPI_POWER_MASK | MIPI_ISOLATION)) || (state & MIPI_SUPPLY_OVERRIDE) != MIPI_SUPPLY_OVERRIDE)
    {
        return -EIO;
    }
    /* DK-E8 E8 CGU: HFOSC reference and 100 MHz configuration clock. */
    int ret = clock_control_on(cfg->parent, (clock_control_subsys_t)ALIF_CLK_CFG(CGU, MEDIA_CGU, 23, 1, 0, 0, 0, 0));
    if (ret)
    {
        return ret;
    }
    ret = clock_control_on(cfg->parent, (clock_control_subsys_t)ALIF_CLK_CFG(CGU, MEDIA_CGU, 7, 1, 0, 0, 0, 0));
    if (ret)
    {
        return ret;
    }
    /* Sensor XVCLK: 400 MHz SYST_ACLK / 20 = 20 MHz on P0.3. */
    uintptr_t reg = DEVICE_MMIO_NAMED_GET(dev, per_mst);
    sys_write32((sys_read32(reg) & ~((0x1ffU << 16) | BIT(4))) | (20U << 16) | BIT(0), reg);
    return 0;
}
static DEVICE_API(clock_control, api) = {
    .on = on,
    .off = off,
    .configure = configure,
    .set_rate = set_rate,
    .get_rate = get_rate,
};
static const struct media_clock_config config = {
    DEVICE_MMIO_NAMED_ROM_INIT_BY_NAME(per_mst, DT_DRV_INST(0)),
    DEVICE_MMIO_NAMED_ROM_INIT_BY_NAME(phy_power, DT_DRV_INST(0)),
    .parent = DEVICE_DT_GET(DT_INST_PHANDLE(0, parent)),
};
static struct media_clock_data data;
DEVICE_DT_INST_DEFINE(0, init, NULL, &data, &config, POST_KERNEL, 38, &api);
