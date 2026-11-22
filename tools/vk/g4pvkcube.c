// SPDX-License-Identifier: GPL-2.0
/*
 * g4pvkcube - a spinning textured cube on the iPhone 6 panel through Mesa's Vulkan driver (apple-g4p winsys) and
 * VK_KHR_display: a depth buffer, 36 vertices (position + uv), a push-constant MVP matrix (4x4 in the vertex
 * shader), a 64 x 64 checker texture uploaded from a staging buffer (vkCmdCopyBufferToImage), FIFO present.
 *
 *   g4pvkcube [seconds]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#include "cube_vert.h"
#include "tex_frag.h"

#define CHECK(x)                                                                \
	do {                                                                    \
		VkResult _r = (x);                                              \
		if (_r != VK_SUCCESS) {                                         \
			fprintf(stderr, "%s:%d: %s -> %d\n", __FILE__, __LINE__, #x, _r); \
			exit(1);                                                \
		}                                                               \
	} while (0)

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv)
{
	const double seconds = argc > 1 ? atof(argv[1]) : 5;
	const char *iext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME };
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
				     .enabledExtensionCount = 2, .ppEnabledExtensionNames = iext };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 1;
	VkPhysicalDevice pd;
	vkEnumeratePhysicalDevices(inst, &n, &pd);
	if (!n) {
		fprintf(stderr, "no device\n");
		return 1;
	}

	/* the display, its mode, a plane */
	uint32_t nd = 1;
	VkDisplayPropertiesKHR dp;
	CHECK(vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &nd, &dp));
	if (!nd) {
		fprintf(stderr, "no display\n");
		return 1;
	}
	uint32_t nm = 1;
	VkDisplayModePropertiesKHR mp;
	vkGetDisplayModePropertiesKHR(pd, dp.display, &nm, &mp);
	const VkExtent2D ext = mp.parameters.visibleRegion;
	printf("display '%s' %ux%u, mode %ux%u @ %u mHz\n", dp.displayName ? dp.displayName : "?",
	       dp.physicalResolution.width, dp.physicalResolution.height, ext.width, ext.height,
	       mp.parameters.refreshRate);
	VkDisplaySurfaceCreateInfoKHR dsi = { .sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR,
					      .displayMode = mp.displayMode, .planeIndex = 0,
					      .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
					      .alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR, .imageExtent = ext };
	VkSurfaceKHR surf;
	CHECK(vkCreateDisplayPlaneSurfaceKHR(inst, &dsi, NULL, &surf));

	/* device + queue */
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
					.pQueuePriorities = &prio };
	const char *dext[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext };
	VkDevice dev;
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);

	/* swapchain */
	uint32_t nf = 8;
	VkSurfaceFormatKHR fmts[8];
	CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, fmts));
	VkSurfaceFormatKHR fmt = fmts[0];
	for (uint32_t i = 0; i < nf; i++)
		if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM)
			fmt = fmts[i];
	VkSurfaceCapabilitiesKHR caps;
	CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &caps));
	printf("surface format %d, %u..%u images\n", fmt.format, caps.minImageCount, caps.maxImageCount);
	VkSwapchainCreateInfoKHR sci = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surf,
					 .minImageCount = getenv("IMAGES") ? (uint32_t)atoi(getenv("IMAGES")) : caps.minImageCount < 2 ? 2 : caps.minImageCount,
					 .imageFormat = fmt.format, .imageColorSpace = fmt.colorSpace, .imageExtent = ext,
					 .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
					 .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
					 .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
					 .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE };
	VkSwapchainKHR sc;
	CHECK(vkCreateSwapchainKHR(dev, &sci, NULL, &sc));
	uint32_t ni = 8;
	VkImage imgs[8];
	CHECK(vkGetSwapchainImagesKHR(dev, sc, &ni, imgs));
	printf("swapchain: %u images\n", ni);

	/* render pass, framebuffers */
	VkAttachmentDescription att = { .format = fmt.format, .samples = VK_SAMPLE_COUNT_1_BIT,
					.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
					.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
					.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
					.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
					.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
	VkPhysicalDeviceMemoryProperties mprops;
	vkGetPhysicalDeviceMemoryProperties(pd, &mprops);
	uint32_t type = 0;
	for (uint32_t i = 0; i < mprops.memoryTypeCount; i++)
		if (mprops.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
			type = i;
			break;
		}
	/* a memory object for @req */
#define ALLOC(req, mem) do { VkMemoryAllocateInfo _a = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, \
		.allocationSize = (req).size, .memoryTypeIndex = type }; CHECK(vkAllocateMemory(dev, &_a, NULL, &(mem))); } while (0)

	/* depth buffer */
	VkImageCreateInfo di = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_D32_SFLOAT, .extent = { ext.width, ext.height, 1 }, .mipLevels = 1,
				 .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
				 .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT };
	VkImage dimg;
	CHECK(vkCreateImage(dev, &di, NULL, &dimg));
	VkMemoryRequirements dmr;
	vkGetImageMemoryRequirements(dev, dimg, &dmr);
	VkDeviceMemory dmem;
	ALLOC(dmr, dmem);
	CHECK(vkBindImageMemory(dev, dimg, dmem, 0));
	VkImageViewCreateInfo dvi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = dimg,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = di.format,
				      .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
	VkImageView dview;
	CHECK(vkCreateImageView(dev, &dvi, NULL, &dview));

	VkAttachmentDescription atts[2] = { att, { .format = VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL } };
	VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
				     .pColorAttachments = &ref, .pDepthStencilAttachment = &dref };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
				       .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sub };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkImageView views[8];
	VkFramebuffer fbs[8];
	for (uint32_t i = 0; i < ni; i++) {
		VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = imgs[i],
					     .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt.format,
					     .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &vi, NULL, &views[i]));
		VkImageView fv[2] = { views[i], dview };
		VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
					       .attachmentCount = 2, .pAttachments = fv, .width = ext.width,
					       .height = ext.height, .layers = 1 };
		CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fbs[i]));
	}

	/* vertex buffer: the cube's 36 vertices, position + uv */
	static float verts[36][8];
	{
		static const int faces[6][4][3] = {
			{ { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } }, { { 1, -1, -1 }, { -1, -1, -1 }, { -1, 1, -1 }, { 1, 1, -1 } },
			{ { -1, -1, -1 }, { -1, -1, 1 }, { -1, 1, 1 }, { -1, 1, -1 } }, { { 1, -1, 1 }, { 1, -1, -1 }, { 1, 1, -1 }, { 1, 1, 1 } },
			{ { -1, 1, 1 }, { 1, 1, 1 }, { 1, 1, -1 }, { -1, 1, -1 } }, { { -1, -1, -1 }, { 1, -1, -1 }, { 1, -1, 1 }, { -1, -1, 1 } } };
		static const float uvs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
		static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
		for (int f = 0; f < 6; f++)
			for (int k = 0; k < 6; k++) {
				float *v = verts[f * 6 + k];
				const int c = tri[k];
				v[0] = faces[f][c][0]; v[1] = faces[f][c][1]; v[2] = faces[f][c][2]; v[3] = 1;
				v[4] = uvs[c][0] * 2; v[5] = uvs[c][1] * 2; v[6] = f; v[7] = 0;
			}
	}
	VkBufferCreateInfo vbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(verts),
				   .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT };
	VkBuffer vbuf;
	CHECK(vkCreateBuffer(dev, &vbi, NULL, &vbuf));
	VkMemoryRequirements vmr;
	vkGetBufferMemoryRequirements(dev, vbuf, &vmr);
	VkDeviceMemory vmem;
	ALLOC(vmr, vmem);
	CHECK(vkBindBufferMemory(dev, vbuf, vmem, 0));
	void *vm;
	CHECK(vkMapMemory(dev, vmem, 0, VK_WHOLE_SIZE, 0, &vm));
	memcpy(vm, verts, sizeof(verts));
	vkUnmapMemory(dev, vmem);

	/* texture: 64 x 64 checker (8 x 8 squares, warm / cool), optimal tiling, uploaded from a staging buffer */
	VkImageCreateInfo ti = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { 64, 64, 1 }, .mipLevels = 1, .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
				 .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT };
	VkImage timg;
	CHECK(vkCreateImage(dev, &ti, NULL, &timg));
	VkMemoryRequirements tmr;
	vkGetImageMemoryRequirements(dev, timg, &tmr);
	VkDeviceMemory tmem;
	ALLOC(tmr, tmem);
	CHECK(vkBindImageMemory(dev, timg, tmem, 0));
	VkBufferCreateInfo sbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64 * 64 * 4,
				   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
	VkBuffer sbuf;
	CHECK(vkCreateBuffer(dev, &sbi, NULL, &sbuf));
	VkMemoryRequirements smr;
	vkGetBufferMemoryRequirements(dev, sbuf, &smr);
	VkDeviceMemory smem;
	ALLOC(smr, smem);
	CHECK(vkBindBufferMemory(dev, sbuf, smem, 0));
	uint32_t *sm;
	CHECK(vkMapMemory(dev, smem, 0, VK_WHOLE_SIZE, 0, (void **)&sm));
	for (unsigned y = 0; y < 64; y++)
		for (unsigned x = 0; x < 64; x++)
			sm[y * 64 + x] = ((x / 8 + y / 8) & 1) ? 0xffc06020 : 0xfff0f0f0;
	VkImageViewCreateInfo tvi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = timg,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ti.format,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView tview;
	CHECK(vkCreateImageView(dev, &tvi, NULL, &tview));
	VkSamplerCreateInfo smi_s = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
				      .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
				      .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
				      .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT };
	VkSampler smp;
	CHECK(vkCreateSampler(dev, &smi_s, NULL, &smp));
	VkDescriptorSetLayoutBinding lb = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT };
	VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
						.bindingCount = 1, .pBindings = &lb };
	VkDescriptorSetLayout dsl;
	CHECK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
	VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
	VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
					   .poolSizeCount = 1, .pPoolSizes = &dps };
	VkDescriptorPool dpool;
	CHECK(vkCreateDescriptorPool(dev, &dpi, NULL, &dpool));
	VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool,
					    .descriptorSetCount = 1, .pSetLayouts = &dsl };
	VkDescriptorSet ds;
	CHECK(vkAllocateDescriptorSets(dev, &dai, &ds));
	VkDescriptorImageInfo dii = { smp, tview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkWriteDescriptorSet wds = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
				     .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				     .pImageInfo = &dii };
	vkUpdateDescriptorSets(dev, 1, &wds, 0, NULL);

	/* pipeline */
	VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	VkShaderModule vsm, fsm;
	smi.codeSize = sizeof(cube_vert_spv);
	smi.pCode = cube_vert_spv;
	CHECK(vkCreateShaderModule(dev, &smi, NULL, &vsm));
	smi.codeSize = sizeof(tex_frag_spv);
	smi.pCode = tex_frag_spv;
	CHECK(vkCreateShaderModule(dev, &smi, NULL, &fsm));
	VkPipelineShaderStageCreateInfo stages[2] = {
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
		  .module = vsm, .pName = "main" },
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
		  .module = fsm, .pName = "main" } };
	VkVertexInputBindingDescription vbd = { 0, 32, VK_VERTEX_INPUT_RATE_VERTEX };
	VkVertexInputAttributeDescription vad[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
						     { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
	VkPipelineVertexInputStateCreateInfo vis = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vbd,
		.vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = vad };
	VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
	VkViewport vpt = { 0, 0, ext.width, ext.height, 0, 1 };
	VkRect2D scr = { { 0, 0 }, ext };
	VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1, .pViewports = &vpt, .scissorCount = 1, .pScissors = &scr };
	VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE,
		.lineWidth = 1 };
	VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
	VkPipelineDepthStencilStateCreateInfo dss = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		.depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS };
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &cba };
	VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 64 };
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
					   .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr, .setLayoutCount = 1,
					   .pSetLayouts = &dsl };
	VkPipelineLayout pl;
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
		.pStages = stages, .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
		.pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl,
		.pDepthStencilState = &dss, .renderPass = rp };
	VkPipeline pipe;
	CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));

	/* per-frame objects */
	VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
					.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &cpi, NULL, &pool));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cai, &cb));
	VkSemaphoreCreateInfo semi = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	VkSemaphore acquired, rendered;
	CHECK(vkCreateSemaphore(dev, &semi, NULL, &acquired));
	CHECK(vkCreateSemaphore(dev, &semi, NULL, &rendered));
	VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK(vkCreateFence(dev, &fci, NULL, &fence));

	{	/* upload the texture */
		VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		CHECK(vkBeginCommandBuffer(cb, &cbi));
		VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 64, 64, 1 } };
		vkCmdCopyBufferToImage(cb, sbuf, timg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
		CHECK(vkEndCommandBuffer(cb));
		VkSubmitInfo usi = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
		CHECK(vkQueueSubmit(q, 1, &usi, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(q));
	}
	const double t0 = now();
	unsigned frames = 0;
	const float aspect = (float)ext.width / ext.height;
	while (now() - t0 < seconds) {
		uint32_t idx;
		CHECK(vkAcquireNextImageKHR(dev, sc, UINT64_MAX, acquired, VK_NULL_HANDLE, &idx));
		const float a = (float)(now() - t0);
		/* MVP (column-major, as GLSL): perspective (60 deg, aspect, z 0..1) x translate z -4 x rotate y (a) x rotate x (0.7 a) */
		float m[16];
		{
			const float f = 1.0f / tanf(0.5236f), n = 1, fr = 10, cy = cosf(a), sy = sinf(a), cx = cosf(0.7f * a),
				    sx = sinf(0.7f * a);
			/* R = Ry * Rx (row-major r[i][j]) */
			const float r[3][3] = { { cy, sy * sx, sy * cx }, { 0, cx, -sx }, { -sy, cy * sx, cy * cx } };
			const float P[4][4] = { { f / aspect, 0, 0, 0 }, { 0, -f, 0, 0 }, { 0, 0, fr / (n - fr), fr * n / (n - fr) },
						{ 0, 0, -1, 0 } };
			const float MV[4][4] = { { r[0][0], r[0][1], r[0][2], 0 }, { r[1][0], r[1][1], r[1][2], 0 },
						 { r[2][0], r[2][1], r[2][2], -4 }, { 0, 0, 0, 1 } };
			for (int i = 0; i < 4; i++)
				for (int j = 0; j < 4; j++) {
					float acc = 0;
					for (int k = 0; k < 4; k++)
						acc += P[i][k] * MV[k][j];
					m[j * 4 + i] = acc;	/* column-major */
				}
		}
		VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		CHECK(vkResetCommandBuffer(cb, 0));
		CHECK(vkBeginCommandBuffer(cb, &cbi));
		VkClearValue clear[2] = { { .color = { .float32 = { 0.05f, 0.05f, 0.15f, 1 } } },
					  { .depthStencil = { 1.0f, 0 } } };
		VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
					      .framebuffer = fbs[idx], .renderArea = { { 0, 0 }, ext },
					      .clearValueCount = 2, .pClearValues = clear };
		vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		VkDeviceSize zero = 0;
		vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zero);
		vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(m), m);
		vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
		vkCmdDraw(cb, 36, 1, 0, 0);
		vkCmdEndRenderPass(cb);
		CHECK(vkEndCommandBuffer(cb));
		VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
				    .pWaitSemaphores = &acquired, .pWaitDstStageMask = &wait, .commandBufferCount = 1,
				    .pCommandBuffers = &cb, .signalSemaphoreCount = 1, .pSignalSemaphores = &rendered };
		CHECK(vkQueueSubmit(q, 1, &si, fence));
		CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
		CHECK(vkResetFences(dev, 1, &fence));
		VkPresentInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
					.pWaitSemaphores = &rendered, .swapchainCount = 1, .pSwapchains = &sc,
					.pImageIndices = &idx };
		CHECK(vkQueuePresentKHR(q, &pi));
		frames++;
	}
	const double dt = now() - t0;
	printf("%u frames in %.1f s: %.1f fps\n", frames, dt, frames / dt);

	vkDeviceWaitIdle(dev);
	vkDestroyFence(dev, fence, NULL);
	vkDestroySemaphore(dev, acquired, NULL);
	vkDestroySemaphore(dev, rendered, NULL);
	vkFreeCommandBuffers(dev, pool, 1, &cb);
	vkDestroyCommandPool(dev, pool, NULL);
	vkDestroyPipeline(dev, pipe, NULL);
	vkDestroyPipelineLayout(dev, pl, NULL);
	vkDestroyShaderModule(dev, vsm, NULL);
	vkDestroyShaderModule(dev, fsm, NULL);
	vkDestroyBuffer(dev, vbuf, NULL);
	vkFreeMemory(dev, vmem, NULL);
	for (uint32_t i = 0; i < ni; i++) {
		vkDestroyFramebuffer(dev, fbs[i], NULL);
		vkDestroyImageView(dev, views[i], NULL);
	}
	vkDestroyRenderPass(dev, rp, NULL);
	vkDestroySwapchainKHR(dev, sc, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroySurfaceKHR(inst, surf, NULL);
	vkDestroyInstance(inst, NULL);
	return 0;
}
