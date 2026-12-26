/* SPDX-License-Identifier: MIT */
/* Embedded SPIR-V regenerated from triangle.vert and triangle.frag with
 * glslangValidator -V --target-env vulkan1.0. */
#include <vulkan/vulkan.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 16, H = 16, BYTES = W * H * 4 };
static const uint32_t tri_vert[] = {
	0x07230203, 0x00010000, 0x0008000b, 0x00000028, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
	0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
	0x0007000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x0000001b, 0x00030003,
	0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00060005, 0x0000000b,
	0x505f6c67, 0x65567265, 0x78657472, 0x00000000, 0x00060006, 0x0000000b, 0x00000000, 0x505f6c67,
	0x7469736f, 0x006e6f69, 0x00070006, 0x0000000b, 0x00000001, 0x505f6c67, 0x746e696f, 0x657a6953,
	0x00000000, 0x00070006, 0x0000000b, 0x00000002, 0x435f6c67, 0x4470696c, 0x61747369, 0x0065636e,
	0x00070006, 0x0000000b, 0x00000003, 0x435f6c67, 0x446c6c75, 0x61747369, 0x0065636e, 0x00030005,
	0x0000000d, 0x00000000, 0x00060005, 0x0000001b, 0x565f6c67, 0x65747265, 0x646e4978, 0x00007865,
	0x00050005, 0x0000001e, 0x65646e69, 0x6c626178, 0x00000065, 0x00030047, 0x0000000b, 0x00000002,
	0x00050048, 0x0000000b, 0x00000000, 0x0000000b, 0x00000000, 0x00050048, 0x0000000b, 0x00000001,
	0x0000000b, 0x00000001, 0x00050048, 0x0000000b, 0x00000002, 0x0000000b, 0x00000003, 0x00050048,
	0x0000000b, 0x00000003, 0x0000000b, 0x00000004, 0x00040047, 0x0000001b, 0x0000000b, 0x0000002a,
	0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
	0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008, 0x00000020, 0x00000000,
	0x0004002b, 0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a, 0x00000006, 0x00000009,
	0x0006001e, 0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a, 0x00040020, 0x0000000c,
	0x00000003, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003, 0x00040015, 0x0000000e,
	0x00000020, 0x00000001, 0x0004002b, 0x0000000e, 0x0000000f, 0x00000000, 0x00040017, 0x00000010,
	0x00000006, 0x00000002, 0x0004002b, 0x00000008, 0x00000011, 0x00000003, 0x0004001c, 0x00000012,
	0x00000010, 0x00000011, 0x0004002b, 0x00000006, 0x00000013, 0xbf400000, 0x0005002c, 0x00000010,
	0x00000014, 0x00000013, 0x00000013, 0x0004002b, 0x00000006, 0x00000015, 0x3f400000, 0x0005002c,
	0x00000010, 0x00000016, 0x00000015, 0x00000013, 0x0004002b, 0x00000006, 0x00000017, 0x00000000,
	0x0005002c, 0x00000010, 0x00000018, 0x00000017, 0x00000015, 0x0006002c, 0x00000012, 0x00000019,
	0x00000014, 0x00000016, 0x00000018, 0x00040020, 0x0000001a, 0x00000001, 0x0000000e, 0x0004003b,
	0x0000001a, 0x0000001b, 0x00000001, 0x00040020, 0x0000001d, 0x00000007, 0x00000012, 0x00040020,
	0x0000001f, 0x00000007, 0x00000010, 0x0004002b, 0x00000006, 0x00000022, 0x3f800000, 0x00040020,
	0x00000026, 0x00000003, 0x00000007, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
	0x000200f8, 0x00000005, 0x0004003b, 0x0000001d, 0x0000001e, 0x00000007, 0x0004003d, 0x0000000e,
	0x0000001c, 0x0000001b, 0x0003003e, 0x0000001e, 0x00000019, 0x00050041, 0x0000001f, 0x00000020,
	0x0000001e, 0x0000001c, 0x0004003d, 0x00000010, 0x00000021, 0x00000020, 0x00050051, 0x00000006,
	0x00000023, 0x00000021, 0x00000000, 0x00050051, 0x00000006, 0x00000024, 0x00000021, 0x00000001,
	0x00070050, 0x00000007, 0x00000025, 0x00000023, 0x00000024, 0x00000017, 0x00000022, 0x00050041,
	0x00000026, 0x00000027, 0x0000000d, 0x0000000f, 0x0003003e, 0x00000027, 0x00000025, 0x000100fd,
	0x00010038,
};
static const uint32_t tri_frag[] = {
	0x07230203, 0x00010000, 0x0008000b, 0x0000000d, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
	0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
	0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
	0x00000007, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000,
	0x00040005, 0x00000009, 0x6f6c6f63, 0x00000072, 0x00040047, 0x00000009, 0x0000001e, 0x00000000,
	0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
	0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007,
	0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x0004002b, 0x00000006, 0x0000000a, 0x00000000,
	0x0004002b, 0x00000006, 0x0000000b, 0x3f800000, 0x0007002c, 0x00000007, 0x0000000c, 0x0000000a,
	0x0000000b, 0x0000000a, 0x0000000b, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
	0x000200f8, 0x00000005, 0x0003003e, 0x00000009, 0x0000000c, 0x000100fd, 0x00010038,
};

static VkResult make_triangle_pipeline(VkDevice dev, VkRenderPass rp,
				       VkPipelineLayout *layout, VkPipeline *pipeline)
{
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkShaderModuleCreateInfo sm = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = sizeof(tri_vert), .pCode = tri_vert,
	};
	VkResult result = vkCreateShaderModule(dev, &sm, NULL, &vs);

	if (result != VK_SUCCESS)
		return result;
	sm.codeSize = sizeof(tri_frag);
	sm.pCode = tri_frag;
	result = vkCreateShaderModule(dev, &sm, NULL, &fs);
	if (result != VK_SUCCESS)
		goto out;

	const VkPipelineLayoutCreateInfo pli = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	};
	result = vkCreatePipelineLayout(dev, &pli, NULL, layout);
	if (result != VK_SUCCESS)
		goto out;

	const VkPipelineShaderStageCreateInfo shader[] = {
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"},
	};
	const VkPipelineVertexInputStateCreateInfo vertex = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	};
	const VkPipelineInputAssemblyStateCreateInfo ia = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	const VkViewport rect = {0.f, 0.f, W, H, 0.f, 1.f};
	const VkRect2D scissor = {{0, 0}, {W, H}};
	const VkPipelineViewportStateCreateInfo viewport = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1, .pViewports = &rect, .scissorCount = 1, .pScissors = &scissor,
	};
	const VkPipelineRasterizationStateCreateInfo rast = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.f,
	};
	const VkPipelineMultisampleStateCreateInfo ms = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	const VkPipelineColorBlendAttachmentState color = {
		.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
				  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
	};
	const VkPipelineColorBlendStateCreateInfo blend = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &color,
	};
	const VkGraphicsPipelineCreateInfo pi = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2, .pStages = shader, .pVertexInputState = &vertex,
		.pInputAssemblyState = &ia, .pViewportState = &viewport, .pRasterizationState = &rast,
		.pMultisampleState = &ms, .pColorBlendState = &blend, .layout = *layout, .renderPass = rp,
	};
	result = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pi, NULL, pipeline);

out:
	if (fs) vkDestroyShaderModule(dev, fs, NULL);
	vkDestroyShaderModule(dev, vs, NULL);
	return result;
}

static bool triangle_pixels(const unsigned char *pixels)
{
	static const struct {
		unsigned x, y;
		unsigned char rgba[4];
	} samples[] = {
		{8, 8, {0, 255, 0, 255}}, {8, 5, {0, 255, 0, 255}},
		{1, 1, {255, 0, 255, 255}}, {14, 1, {255, 0, 255, 255}},
		{1, 14, {255, 0, 255, 255}}, {14, 14, {255, 0, 255, 255}},
	};

	for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
		unsigned x = samples[i].x, y = samples[i].y;

		if (memcmp(pixels + 4 * (W * y + x), samples[i].rgba, 4)) {
			fprintf(stderr, "triangle readback mismatch at %u,%u\n", x, y);
			return false;
		}
	}
	return true;
}

static int memory_type(const VkPhysicalDeviceMemoryProperties *p,
		       uint32_t bits, VkMemoryPropertyFlags need,
		       VkMemoryPropertyFlags prefer)
{
	int fallback = -1;

	for (uint32_t i = 0; i < p->memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = p->memoryTypes[i].propertyFlags;

		if (!(bits & (UINT32_C(1) << i)) || (f & need) != need)
			continue;
		if ((f & prefer) == prefer)
			return (int)i;
		if (fallback < 0)
			fallback = (int)i;
	}
	return fallback;
}

static bool is_g57(const char *name)
{
	const char *p = strstr(name, "Mali-G57");
	size_t prefix = 8;

	if (!p)
		p = strstr(name, "Mali G57");
	if (!p && !strncmp(name, "PanVK-G57", 9)) {
		p = name;
		prefix = 9;
	}
	if (!p || (p != name && p[-1] != ' ' && p[-1] != '('))
		return false;
	p += prefix;
	return !*p || *p == ' ' || *p == '-' || *p == ')' || *p == '(';
}

static bool wanted(const VkPhysicalDeviceProperties *p, bool software)
{
	if (software)
		return p->deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU &&
		       (strstr(p->deviceName, "llvmpipe") ||
			strstr(p->deviceName, "lavapipe"));
	return p->vendorID == 0x13b5 && (p->deviceID >> 16) == 0x9093 &&
	       (p->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||
		p->deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) &&
	       is_g57(p->deviceName);
}

#define VK_DO(expr) do { \
	VkResult r_ = (expr); \
	if (r_ != VK_SUCCESS) { \
		fprintf(stderr, "%s failed: %d\n", #expr, (int)r_); \
		goto out; \
	} \
} while (0)

int main(int argc, char **argv)
{
	bool software = argc == 2 && !strcmp(argv[1], "--allow-lavapipe");
	int rc = 1, type;
	uint32_t n = 0, qf = UINT32_MAX, matches = 0;
	float priority = 1.f;
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE, *list = NULL;
	VkPhysicalDeviceProperties props = {0};
	VkPhysicalDeviceMemoryProperties mem;
	VkDevice dev = VK_NULL_HANDLE;
	VkQueue queue;
	VkImage image = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkDeviceMemory image_mem = VK_NULL_HANDLE, staging_mem = VK_NULL_HANDLE;
	VkBuffer staging = VK_NULL_HANDLE;
	VkRenderPass rp = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline triangle = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkCommandBuffer cmd;
	VkFence fence = VK_NULL_HANDLE;
	VkMemoryRequirements req;
	VkImageFormatProperties image_props;
	void *mapped = NULL;
	bool coherent, in_flight = false;
	const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;

	if (argc != 1 && !software) {
		fprintf(stderr, "usage: %s [--allow-lavapipe]\n", argv[0]);
		return 2;
	}

	const VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "cannon-native-vulkan-triangle",
		.apiVersion = VK_API_VERSION_1_0,
	};
	const VkInstanceCreateInfo ici = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
	};
	VK_DO(vkCreateInstance(&ici, NULL, &instance));
	VK_DO(vkEnumeratePhysicalDevices(instance, &n, NULL));
	if (!n || n > 128 || !(list = calloc(n, sizeof(*list))))
		goto out;
	VK_DO(vkEnumeratePhysicalDevices(instance, &n, list));
	for (uint32_t i = 0; i < n; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(list[i], &p);
		fprintf(stderr, "candidate: %04x:%04x type=%u %s\n",
			p.vendorID, p.deviceID, (unsigned)p.deviceType, p.deviceName);
		if (wanted(&p, software)) {
			physical = list[i];
			props = p;
			matches++;
		}
	}
	if (matches != 1) {
		fprintf(stderr, "need exactly one eligible Vulkan device, got %u\n", matches);
		goto out;
	}
	fprintf(stderr, "%s %04x:%04x API=%08x driver=%08x name=%s\n",
		software ? "software harness, not hardware" : "ARM G57 candidate",
		props.vendorID, props.deviceID, props.apiVersion, props.driverVersion,
		props.deviceName);
	fprintf(stderr, "pipeline-cache UUID: ");
	for (unsigned i = 0; i < VK_UUID_SIZE; i++)
		fprintf(stderr, "%02x", props.pipelineCacheUUID[i]);
	fputc('\n', stderr);
	vkGetPhysicalDeviceMemoryProperties(physical, &mem);
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, NULL);
	if (!n || n > 128)
		goto out;
	VkQueueFamilyProperties queues[128];
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, queues);
	for (uint32_t i = 0; i < n; i++) {
		if (queues[i].queueCount && (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
			qf = i;
			break;
		}
	}
	if (qf == UINT32_MAX)
		goto out;
	VK_DO(vkGetPhysicalDeviceImageFormatProperties(physical, format,
		VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
		0, &image_props));
	if (image_props.maxExtent.width < W || image_props.maxExtent.height < H)
		goto out;

	const VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &priority,
	};
	const VkDeviceCreateInfo dci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
	};
	VK_DO(vkCreateDevice(physical, &dci, NULL, &dev));
	vkGetDeviceQueue(dev, qf, 0, &queue);

	const VkImageCreateInfo ii = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = {W, H, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	VK_DO(vkCreateImage(dev, &ii, NULL, &image));
	vkGetImageMemoryRequirements(dev, image, &req);
	type = memory_type(&mem, req.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (type < 0)
		goto out;
	VkMemoryAllocateInfo ai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size, .memoryTypeIndex = (uint32_t)type,
	};
	VK_DO(vkAllocateMemory(dev, &ai, NULL, &image_mem));
	VK_DO(vkBindImageMemory(dev, image, image_mem, 0));
	const VkImageViewCreateInfo vi = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	VK_DO(vkCreateImageView(dev, &vi, NULL, &view));

	const VkBufferCreateInfo bi = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = BYTES, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	VK_DO(vkCreateBuffer(dev, &bi, NULL, &staging));
	vkGetBufferMemoryRequirements(dev, staging, &req);
	type = memory_type(&mem, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
			   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if (type < 0)
		goto out;
	coherent = !!(mem.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	ai.allocationSize = req.size;
	ai.memoryTypeIndex = (uint32_t)type;
	VK_DO(vkAllocateMemory(dev, &ai, NULL, &staging_mem));
	VK_DO(vkBindBufferMemory(dev, staging, staging_mem, 0));

	const VkAttachmentDescription ad = {
		.format = format, .samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
	};
	const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sub = {
		.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
		.colorAttachmentCount = 1, .pColorAttachments = &ref,
	};
	const VkSubpassDependency dep = {
		.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
		.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
		.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
	};
	const VkRenderPassCreateInfo ri = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &ad,
		.subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &dep,
	};
	VK_DO(vkCreateRenderPass(dev, &ri, NULL, &rp));
	VK_DO(make_triangle_pipeline(dev, rp, &layout, &triangle));
	const VkFramebufferCreateInfo fi = {
		.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
		.renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
		.width = W, .height = H, .layers = 1,
	};
	VK_DO(vkCreateFramebuffer(dev, &fi, NULL, &fb));
	const VkCommandPoolCreateInfo pi = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf,
	};
	VK_DO(vkCreateCommandPool(dev, &pi, NULL, &pool));
	const VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
	};
	VK_DO(vkAllocateCommandBuffers(dev, &cai, &cmd));
	const VkCommandBufferBeginInfo cbi = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	VK_DO(vkBeginCommandBuffer(cmd, &cbi));
	const VkClearValue clear = {.color.float32 = {1.f, 0.f, 1.f, 1.f}};
	const VkRenderPassBeginInfo rbi = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
		.clearValueCount = 1, .pClearValues = &clear,
	};
	vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, triangle);
	vkCmdDraw(cmd, 3, 1, 0, 0);
	vkCmdEndRenderPass(cmd);
	const VkBufferImageCopy copy = {
		.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		.imageExtent = {W, H, 1},
	};
	vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &copy);
	const VkBufferMemoryBarrier host = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.buffer = staging, .offset = 0, .size = BYTES,
	};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
			     0, 0, NULL, 1, &host, 0, NULL);
	VK_DO(vkEndCommandBuffer(cmd));
	const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VK_DO(vkCreateFence(dev, &fence_info, NULL, &fence));
	const VkSubmitInfo submit = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd,
	};
	in_flight = true;
	VK_DO(vkQueueSubmit(queue, 1, &submit, fence));
	VK_DO(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_C(2000000000)));
	in_flight = false;
	VK_DO(vkMapMemory(dev, staging_mem, 0, VK_WHOLE_SIZE, 0, &mapped));
	if (!coherent) {
		const VkMappedMemoryRange range = {
			.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
			.memory = staging_mem, .offset = 0, .size = VK_WHOLE_SIZE,
		};
		VK_DO(vkInvalidateMappedMemoryRanges(dev, 1, &range));
	}
	if (!triangle_pixels(mapped))
		goto out;
	puts(software ? "PASS_SOFTWARE_SHADER_TRIANGLE" : "PASS_ARM_G57_VULKAN_SHADER_TRIANGLE");
	rc = 0;
out:
	if (in_flight) {
		/* A failed submit/wait cannot prove resources are idle. */
		fprintf(stderr, "submission completion unconfirmed; exiting without explicit Vulkan teardown\n");
		free(list);
		return 3;
	}
	if (mapped) vkUnmapMemory(dev, staging_mem);
	if (fence) vkDestroyFence(dev, fence, NULL);
	if (pool) vkDestroyCommandPool(dev, pool, NULL);
	if (fb) vkDestroyFramebuffer(dev, fb, NULL);
	if (triangle) vkDestroyPipeline(dev, triangle, NULL);
	if (layout) vkDestroyPipelineLayout(dev, layout, NULL);
	if (rp) vkDestroyRenderPass(dev, rp, NULL);
	if (view) vkDestroyImageView(dev, view, NULL);
	if (image) vkDestroyImage(dev, image, NULL);
	if (image_mem) vkFreeMemory(dev, image_mem, NULL);
	if (staging) vkDestroyBuffer(dev, staging, NULL);
	if (staging_mem) vkFreeMemory(dev, staging_mem, NULL);
	if (dev) vkDestroyDevice(dev, NULL);
	if (instance) vkDestroyInstance(instance, NULL);
	free(list);
	return rc;
}
