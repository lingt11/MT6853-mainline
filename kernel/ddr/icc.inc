// SPDX-License-Identifier: GPL-2.0-only
#include <linux/interconnect-provider.h>
#include <linux/interconnect.h>
#include <linux/of_platform.h>

#define VIDEO_PATH ARRAY_SIZE(clients)
#define DDR_SINK (VIDEO_PATH + 1)
static const char *const masters[] = {
	"gpu", "display", "camera", "isp", "isp2", "vdec", "venc",
	"audio", "video-session", "dram"
};
static struct icc_path *paths[DDR_SINK];
static struct icc_provider fabric;
static struct delayed_work idle_work;
static bool reserved;

/* Rates are decimal kB/s. Keep the voltage qualification separate:
 * a measured quiet interval must never remove a live domain's floor.
 */
static u32 demand[DDR_SINK], requested[DDR_SINK], bursts[DDR_SINK];
static unsigned int gpu_kbps, mm_kbps, emi_gear;
static bool bw_owned;
module_param(gpu_kbps, uint, 0444);
module_param(mm_kbps, uint, 0444);
module_param(emi_gear, uint, 0444);
module_param(bw_owned, bool, 0444);

#define SW_GPU 0x268
#define SW_MM 0x26c
#define EMI_STATUS 0x708

static void program_bw(void)
{
	u64 mm = 0;

	lockdep_assert_held(&lock);
	for (int i = 1; i < DDR_SINK; i++)
		mm += requested[i];
	gpu_kbps = requested[0];
	mm_kbps = min_t(u64, mm, U32_MAX);
	if (!running || !bw_owned || fault)
		return;
	/* MT6853 DVFSRC SW_BW2/3 use 100 MB/s steps. Never wrap a vote. */
	writel(min_t(u64, DIV_ROUND_UP_ULL(gpu_kbps, 100000), 255), rc + SW_GPU);
	writel(min_t(u64, DIV_ROUND_UP_ULL(mm, 100000), 255), rc + SW_MM);
	readl(rc + SW_MM);
}

static int initial_bw(struct icc_node *node, u32 *avg, u32 *peak)
{
	*avg = *peak = 0;
	return 0;
}

static int apply_bw(struct icc_node *src, struct icc_node *dst)
{
	bool high = dst->avg_bw || dst->peak_bw;

	guard(mutex)(&lock);
	if (running && high && (idle || fault) && vote(false))
		return -EIO;
	reserved = high;
	if (running && !high && !fault)
		mod_delayed_work(system_dfl_wq, &idle_work, HZ);
	return 0;
}

/* Domain lock -> ICC -> DDR. Use conservative defaults until the first
 * mode or utilization report. Video-session holds the voltage floor only:
 * codec bytes are charged to their actual engine, never twice.
 */
static int reserve_path(unsigned int index, bool active)
{
	static const u32 defaults[DDR_SINK] = {
		390000, 606528, 345600, 345600, 345600, 279936, 279936, 1536, 0
	};
	u32 avg = active ? (READ_ONCE(demand[index]) ?: defaults[index]) : 0;
	u32 peak = min_t(u64, (u64)avg * 2, U32_MAX);
	int ret;

	if (!paths[index])
		return 0;
	if (avg == requested[index] && peak == bursts[index])
		return 0;
	ret = icc_set_bw(paths[index], avg, peak);
	if (ret)
		return ret;
	guard(mutex)(&lock);
	requested[index] = avg;
	bursts[index] = peak;
	program_bw();
	return 0;
}

static void refresh_bw(struct work_struct *work);
static DECLARE_WORK(refresh_work, refresh_bw);
static bool bw_ready;

static void refresh_bw(struct work_struct *work)
{
	for (int i = 0; i < ARRAY_SIZE(clients); i++) {
		struct consumer *c = &clients[i];

		guard(mutex)(&c->transition);
		if (c->busy && reserve_path(i, true))
			pr_warn_ratelimited("cannon-ddr: bandwidth update failed for %s\n",
					    masters[i]);
	}
}

/* Input callbacks may run in a DRM commit or under devfreq locks. Never
 * enter genpd, ICC or PMIF from those contexts. */
static void report_bw(unsigned int id, u64 kbps)
{
	u32 value = min_t(u64, kbps, 25500000);

	if (xchg(&demand[id], value) != value && READ_ONCE(bw_ready))
		schedule_work(&refresh_work);
}

void cannon_ddr_display(u32 width, u32 height, u32 hz);
void cannon_ddr_display(u32 width, u32 height, u32 hz)
{
	report_bw(1, DIV_ROUND_UP_ULL((u64)width * height * hz * 4, 1000));
}

void cannon_ddr_gpu(unsigned long hz, unsigned long busy, unsigned long total);
void cannon_ddr_gpu(unsigned long hz, unsigned long busy, unsigned long total)
{
	if (!total)
		return;
	/* Load-weighted budget, four bytes per active cycle. */
	report_bw(0, max_t(u64, 100000, mul_u64_u64_div_u64(hz / 250,
							     min(busy, total), total)));
}

void cannon_ddr_camera(u32 pitch, u32 height);
void cannon_ddr_camera(u32 pitch, u32 height)
{
	u64 raw = DIV_ROUND_UP_ULL((u64)pitch * height * 30, 1000);

	report_bw(2, raw);
	/* ISP reads RAW10 and writes NV12. */
	report_bw(3, raw + div_u64(raw * 6, 5));
	report_bw(4, raw + div_u64(raw * 6, 5));
}
EXPORT_SYMBOL_GPL(cannon_ddr_camera);

void cannon_ddr_codec(bool encode, u32 width, u32 height);
void cannon_ddr_codec(bool encode, u32 width, u32 height)
{
	/* Input, reference and output surfaces at the board's 30 Hz preset. */
	report_bw(encode ? 6 : 5, DIV_ROUND_UP_ULL((u64)width * height * 135, 1000));
}
EXPORT_SYMBOL_GPL(cannon_ddr_codec);

static struct platform_device *find_fabric_device(const char *compat)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, compat);
	struct platform_device *pdev;

	if (!np)
		return NULL;
	pdev = of_find_device_by_node(np);
	of_node_put(np);
	return pdev;
}

static int __init register_fabric(void)
{
	struct platform_device *provider, *consumer;
	struct icc_onecell_data *data;
	int ret = -ENOMEM;
	unsigned int i;

	BUILD_BUG_ON(ARRAY_SIZE(masters) != DDR_SINK + 1);
	provider = find_fabric_device("xiaomi,cannon-ddr-icc");
	if (!provider)
		return -ENODEV;
	consumer = find_fabric_device("xiaomi,cannon-ddr-clients");
	if (!consumer) {
		put_device(&provider->dev);
		return -ENODEV;
	}
	data = kzalloc(struct_size(data, nodes, ARRAY_SIZE(masters)), GFP_KERNEL);
	if (!data)
		goto out;
	data->num_nodes = ARRAY_SIZE(masters);
	fabric.dev = &provider->dev;
	fabric.data = data;
	fabric.set = apply_bw;
	fabric.aggregate = icc_std_aggregate;
	fabric.get_bw = initial_bw;
	fabric.xlate = of_icc_xlate_onecell;
	icc_provider_init(&fabric);
	for (i = 0; i < data->num_nodes; i++) {
		struct icc_node *node = icc_node_create_dyn();

		if (IS_ERR(node)) {
			ret = PTR_ERR(node);
			goto remove;
		}
		ret = icc_node_set_name(node, &fabric, masters[i]);
		if (ret) {
			icc_node_destroy(node->id);
			goto remove;
		}
		icc_node_add(node, &fabric);
		data->nodes[i] = node;
	}
	for (i = 0; i < DDR_SINK; i++) {
		ret = icc_link_create(data->nodes[i], data->nodes[DDR_SINK]->id);
		if (ret)
			goto remove;
	}
	ret = icc_provider_register(&fabric);
	if (ret)
		goto remove;
	for (i = 0; i < DDR_SINK; i++) {
		struct icc_path *path = of_icc_get_by_index(&consumer->dev, i);

		if (IS_ERR_OR_NULL(path)) {
			ret = path ? PTR_ERR(path) : -ENODEV;
			goto unwind;
		}
		paths[i] = path;
	}
	/* Both platform devices and all paths live until shutdown. */
	return 0;
unwind:
	while (i) {
		icc_put(paths[--i]);
		paths[i] = NULL;
	}
	icc_provider_deregister(&fabric);
remove:
	icc_nodes_remove(&fabric);
	kfree(data);
out:
	put_device(&consumer->dev);
	put_device(&provider->dev);
	return ret;
}
