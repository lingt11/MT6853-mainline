#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

typedef uint32_t u32;
struct device { void *priv; };
struct drm_device { int unused; };
struct drm_bridge { struct drm_device *dev; void *priv; };
struct drm_atomic_commit { int unused; };
struct mipi_dsi_host { struct device *dev; void *priv; };
struct mipi_dsi_msg { unsigned int type, tx_len, rx_len; void *tx_buf, *rx_buf; };
typedef uint8_t u8;
struct mtk_dsi {
    struct mipi_dsi_host host;
    struct drm_bridge bridge;
    struct { unsigned int pixelclock; } vm;
    const struct {
        int fixed_data_rate, has_shadow_ctl, bypass_shadow, reg_shadow_dbg_off, vm_cmd;
    } *driver_data;
    void *phy, *regs;
    int engine_clk, digital_clk, hs_clk, power_lock, refcount, format, lanes, mode_flags;
    bool bridge_powered, ddp_powered, power_on_failed, enabled, lanes_ready;
    u32 data_rate;
};
enum failure { OK, FAIL_SET_RATE, FAIL_PHY, FAIL_ENGINE, FAIL_DIGITAL };
static enum failure failure;
static int phy_on, engine_on, digital_on, controller_on, lane_calls, output, startup_log;
static int mock_lock;
static int *take_lock(int *p) { assert(!*p && !mock_lock); *p = mock_lock = 1; return p; }
static void release_lock(int **p) { assert(**p && mock_lock); **p = mock_lock = 0; }
#define guard(kind) __attribute__((cleanup(release_lock))) int *scoped_lock = take_lock
#define lockdep_assert_held(lock) assert(*(lock) && mock_lock)
#define WARN_ON(x) (assert(!(x)), (x))
#define DIV_ROUND_UP_ULL(a, b) (((a) + (b) - 1) / (b))
#define FORCE_COMMIT 1
#define BYPASS_SHADOW 2
#define MIPI_DSI_MODE_LPM 4
#define VM_DONE_INT_FLAG 8
#define DSI_TXRX_CTRL 16
#define DSI_MODE_CTRL 20
#define MODE 1
#define DSI_RX_DATA0 24
#define CMD_DONE_INT_FLAG 1
#define LPRX_RD_RDY_INT_FLAG 2
#define MTK_DSI_HOST_IS_READ(t) false
#define MTK_DSI_IS_LONG_RESP(b) false
#define writel(...) do { assert(phy_on && engine_on && digital_on); } while (0)
#define mtk_dsi_mask(...) writel(0, 0)
#define dev_err(device, ...) do { (void)(device); startup_log++; } while (0)
#define drm_err(device, ...) do { (void)(device); startup_log++; } while (0)
#define drm_dbg(device, ...) ((void)(device))
static int mipi_dsi_pixel_format_to_bpp(int format) { return format ? -EINVAL : 24; }
static int clk_set_rate(int c, unsigned long rate) { return failure == FAIL_SET_RATE ? -EIO : 0; }
static int phy_power_on(void *p) { assert(!phy_on); if (failure == FAIL_PHY) return -EIO; phy_on = 1; return 0; }
static void phy_power_off(void *p) { assert(phy_on && !engine_on && !digital_on); phy_on = 0; }
static int clk_prepare_enable(int clk)
{
    assert(phy_on);
    if (clk == 1) {
        assert(!engine_on);
        if (failure == FAIL_ENGINE) return -EIO;
        engine_on = 1;
    } else {
        assert(engine_on && !digital_on);
        if (failure == FAIL_DIGITAL) return -EIO;
        digital_on = 1;
    }
    return 0;
}
static void clk_disable_unprepare(int clk)
{
    assert(phy_on);
    if (clk == 1) { assert(engine_on); engine_on = 0; }
    else { assert(digital_on); digital_on = 0; }
}
static void mtk_dsi_enable(struct mtk_dsi *d) { assert(phy_on && engine_on && digital_on); controller_on = 1; }
static void mtk_dsi_disable(struct mtk_dsi *d) { assert(controller_on); controller_on = 0; }
#define require_power(...) do { assert(controller_on && phy_on && engine_on && digital_on); } while (0)
#define mtk_dsi_reset_engine require_power
#define mtk_dsi_phy_timconfig require_power
#define mtk_dsi_ps_control require_power
#define mtk_dsi_set_vm_cmd require_power
#define mtk_dsi_config_vdo_timing require_power
#define mtk_dsi_set_interrupt_enable require_power
#define mtk_dsi_stop require_power
static int mtk_dsi_switch_to_cmd_mode(struct mtk_dsi *d, u8 irq, int timeout)
{ require_power(d); return 0; }
#define mtk_dsi_set_mode require_power
#define mtk_dsi_start require_power
#define mtk_dsi_lane0_ulp_mode_enter require_power
#define mtk_dsi_clk_ulp_mode_enter require_power
#define mtk_dsi_clk_hs_mode require_power
static bool allow_existing_off_transfer;
static void mtk_dsi_lane_ready(struct mtk_dsi *d)
{
    if (!allow_existing_off_transfer)
        require_power(d);
    lane_calls++;
}
static void mtk_output_dsi_disable(struct mtk_dsi *d) { require_power(d); output = 0; }
static void mtk_output_dsi_enable(struct mtk_dsi *d) { require_power(d); output = 1; }
static struct mtk_dsi *bridge_to_dsi(struct drm_bridge *b) { return b->priv; }
static struct mtk_dsi *dev_get_drvdata(struct device *dev) { return dev->priv; }

static bool target_cannon = true;
static int host_io;
static bool of_machine_is_compatible(const char *s)
{ assert(!strcmp(s, "xiaomi,cannon")); return target_cannon; }
static u32 readl(const void *addr)
{ assert(mock_lock); host_io++; return 0; }
static u8 readb(const void *addr) { assert(mock_lock); return 0; }
static struct mtk_dsi *host_to_dsi(struct mipi_dsi_host *host) { return host->priv; }
static ssize_t mtk_dsi_send_vm_cmd(struct mtk_dsi *dsi, const struct mipi_dsi_msg *msg)
{ require_power(dsi); return msg->tx_len; }
static int mtk_dsi_host_send_cmd(struct mtk_dsi *dsi, const struct mipi_dsi_msg *msg, u8 flags)
{ assert(mock_lock); return 0; }
static u32 mtk_dsi_recv_cnt(u8 type, u8 *data) { return 0; }

/* DRIVER FUNCTIONS */

int main(void)
{
    struct mtk_dsi d = {0};
    struct device dev = { .priv = &d };
    struct drm_bridge bridge = { .priv = &d };
    const typeof(*d.driver_data) data = {0};
    d.driver_data = &data;
    struct mipi_dsi_msg msg = { .tx_len = 1 };
    d.host.dev = &dev;
    d.host.priv = &d;
    d.vm.pixelclock = 35;
    d.lanes = 4;
    d.engine_clk = 1;
    d.digital_clk = 2;

    for (failure = FAIL_SET_RATE; failure <= FAIL_DIGITAL; failure++) {
        mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
        mtk_dsi_bridge_atomic_enable(&bridge, NULL);
        mtk_dsi_bridge_atomic_disable(&bridge, NULL);
        mtk_dsi_bridge_atomic_post_disable(&bridge, NULL);
        mtk_dsi_ddp_start(&dev);
        mtk_dsi_ddp_stop(&dev);
        assert(!d.refcount && !d.bridge_powered && !d.ddp_powered);
        assert(!phy_on && !engine_on && !digital_on && !controller_on && !lane_calls && !output);
        assert(d.power_on_failed);
        assert(mtk_dsi_host_transfer(&d.host, &msg) == -EHOSTDOWN && !host_io);
    }

    // The known-failure gate is Cannon-specific. Do not claim an off-mode
    // hardware transfer works: observe the unchanged software entry path.
    allow_existing_off_transfer = true;
    target_cannon = false;
    assert(mtk_dsi_host_transfer(&d.host, &msg) == 1 && host_io == 1);
    target_cannon = true;
    allow_existing_off_transfer = false;

    failure = OK;
    d.format = 1;
    mtk_dsi_ddp_start(&dev);
    assert(!d.refcount);
    d.format = 0;
    d.lanes = 0;
    mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
    assert(!d.refcount);
    d.lanes = 4;

    // DDP fails, bridge then succeeds: DDP stop must not release bridge's ref.
    failure = FAIL_PHY;
    mtk_dsi_ddp_start(&dev);
    failure = OK;
    mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
    mtk_dsi_bridge_atomic_enable(&bridge, NULL);
    mtk_dsi_ddp_stop(&dev);
    assert(d.refcount == 1 && output && controller_on);
    mtk_dsi_bridge_atomic_disable(&bridge, NULL);
    mtk_dsi_bridge_atomic_post_disable(&bridge, NULL);
    assert(!d.refcount && !controller_on);

    // The converse mixed failure and successful dual-owner teardown.
    failure = FAIL_PHY;
    mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
    failure = OK;
    mtk_dsi_ddp_start(&dev);
    mtk_dsi_bridge_atomic_enable(&bridge, NULL);
    mtk_dsi_bridge_atomic_post_disable(&bridge, NULL);
    assert(d.refcount == 1 && !output && controller_on);
    assert(!d.power_on_failed);
    assert(mtk_dsi_host_transfer(&d.host, &msg) == 1 && host_io == 2);
    // DDP alone really can be the last owner; no failure latch persists.
    mtk_dsi_ddp_stop(&dev);
    assert(!d.refcount && !d.power_on_failed && !controller_on);
    mtk_dsi_ddp_start(&dev);
    mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
    mtk_dsi_ddp_start(&dev);
    mtk_dsi_bridge_atomic_pre_enable(&bridge, NULL);
    assert(d.refcount == 2);
    // Actual MTK modeset shutdown order keeps DDP live for panel unprepare
    // even though bridge.disable cleared video and post-disable released it.
    mtk_dsi_bridge_atomic_disable(&bridge, NULL);
    mtk_dsi_bridge_atomic_post_disable(&bridge, NULL);
    assert(d.refcount == 1 && controller_on && !d.bridge_powered);
    assert(mtk_dsi_host_transfer(&d.host, &msg) == 1 && host_io == 3);
    mtk_dsi_ddp_stop(&dev);
    assert(!d.refcount && !phy_on && !engine_on && !digital_on && !controller_on);
    assert(!mock_lock);
    puts("DSI lifecycle: all modeled failure/owner paths passed");
}
