// SPDX-License-Identifier: GPL-2.0-only
#include <linux/interconnect-provider.h>
#include <linux/interconnect.h>
#include <linux/of_platform.h>

/* Firmware exposes two qualified floors. A nonzero reservation requires
 * the active floor. Do not infer bus traffic from the power state.
 */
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

/* One kB/s is the smallest active reservation, not a measured rate.
 * Lock order: genpd -> ICC -> DDR. Never call ICC under the DDR lock.
 */
static int reserve_path(unsigned int index, bool active)
{
	if (!paths[index])
		return 0;
	return icc_set_bw(paths[index], 0, active ? 1 : 0);
}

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
