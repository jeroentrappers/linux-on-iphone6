// SPDX-License-Identifier: GPL-2.0
/*
 * g4pvkdisp - a spinning triangle on the iPhone 6 panel through Mesa's Vulkan driver (apple-g4p winsys) and
 * VK_KHR_display: display surface, swapchain, a render pass per frame (clear + one draw with per-vertex colours,
 * rotated by a push-constant 2x2 matrix), present.
 *
 *   g4pvkdisp [seconds]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#include "rot_vert.h"
#include "col_frag.h"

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
					 .minImageCount = caps.minImageCount < 2 ? 2 : caps.minImageCount,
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
	VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
				     .pColorAttachments = &ref };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
				       .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkImageView views[8];
	VkFramebuffer fbs[8];
	for (uint32_t i = 0; i < ni; i++) {
		VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = imgs[i],
					     .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt.format,
					     .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &vi, NULL, &views[i]));
		VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
					       .attachmentCount = 1, .pAttachments = &views[i], .width = ext.width,
					       .height = ext.height, .layers = 1 };
		CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fbs[i]));
	}

	/* vertex buffer: position + colour */
	VkPhysicalDeviceMemoryProperties mprops;
	vkGetPhysicalDeviceMemoryProperties(pd, &mprops);
	static const float verts[3][8] = { { 0, -0.8f, 0, 1, 1, 0, 0, 1 }, { 0.7f, 0.4f, 0, 1, 0, 1, 0, 1 },
					   { -0.7f, 0.4f, 0, 1, 0, 0, 1, 1 } };
	VkBufferCreateInfo vbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(verts),
				   .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT };
	VkBuffer vbuf;
	CHECK(vkCreateBuffer(dev, &vbi, NULL, &vbuf));
	VkMemoryRequirements vmr;
	vkGetBufferMemoryRequirements(dev, vbuf, &vmr);
	uint32_t type = 0;
	for (uint32_t i = 0; i < mprops.memoryTypeCount; i++)
		if ((vmr.memoryTypeBits & 1u << i) &&
		    (mprops.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
			type = i;
			break;
		}
	VkMemoryAllocateInfo vai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = vmr.size,
				     .memoryTypeIndex = type };
	VkDeviceMemory vmem;
	CHECK(vkAllocateMemory(dev, &vai, NULL, &vmem));
	CHECK(vkBindBufferMemory(dev, vbuf, vmem, 0));
	void *vm;
	CHECK(vkMapMemory(dev, vmem, 0, VK_WHOLE_SIZE, 0, &vm));
	memcpy(vm, verts, sizeof(verts));
	vkUnmapMemory(dev, vmem);

	/* pipeline */
	VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	VkShaderModule vsm, fsm;
	smi.codeSize = sizeof(rot_vert_spv);
	smi.pCode = rot_vert_spv;
	CHECK(vkCreateShaderModule(dev, &smi, NULL, &vsm));
	smi.codeSize = sizeof(col_frag_spv);
	smi.pCode = col_frag_spv;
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
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &cba };
	VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
					   .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
	VkPipelineLayout pl;
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
		.pStages = stages, .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
		.pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl,
		.renderPass = rp };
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

	const double t0 = now();
	unsigned frames = 0;
	const float aspect = (float)ext.width / ext.height;
	while (now() - t0 < seconds) {
		uint32_t idx;
		CHECK(vkAcquireNextImageKHR(dev, sc, UINT64_MAX, acquired, VK_NULL_HANDLE, &idx));
		const float a = (float)(now() - t0) * 1.5f;
		/* x' = m0 x + m1 y, y' = m2 x + m3 y; y scaled by the aspect ratio so the triangle keeps its shape */
		const float m[4] = { cosf(a), -sinf(a), sinf(a) * aspect, cosf(a) * aspect };
		VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		CHECK(vkResetCommandBuffer(cb, 0));
		CHECK(vkBeginCommandBuffer(cb, &cbi));
		VkClearValue clear = { .color = { .float32 = { 0.05f, 0.05f, 0.15f, 1 } } };
		VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
					      .framebuffer = fbs[idx], .renderArea = { { 0, 0 }, ext },
					      .clearValueCount = 1, .pClearValues = &clear };
		vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		VkDeviceSize zero = 0;
		vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zero);
		vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(m), m);
		vkCmdDraw(cb, 3, 1, 0, 0);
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
