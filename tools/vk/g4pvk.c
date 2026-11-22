// SPDX-License-Identifier: MIT
/*
 * g4pvk - a small Vulkan check for the Mesa pvr driver on the A8 (apple-g4p winsys): instance, physical devices,
 * logical device, a buffer with memory. Built against the phone's Alpine sysroot, run with
 *   VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk ./g4pvk
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>
#include "tri_vert.h"
#include "tri_frag.h"
#include "col_vert.h"
#include "col_frag.h"
#include "xf_vert.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); return 1; } } while (0)

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "g4pvk",
				  .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 0;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, NULL));
	printf("%u physical device(s)\n", n);
	if (!n)
		return 1;
	VkPhysicalDevice pd[4];
	n = n > 4 ? 4 : n;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, pd));
	VkPhysicalDeviceProperties p;
	vkGetPhysicalDeviceProperties(pd[0], &p);
	printf("device: %s, API %u.%u.%u, driver %#x, vendor %#x device %#x\n", p.deviceName, VK_VERSION_MAJOR(p.apiVersion),
	       VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion), p.driverVersion, p.vendorID, p.deviceID);
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(pd[0], &mp);
	printf("%u memory types, %u heaps (heap 0: %llu MiB)\n", mp.memoryTypeCount, mp.memoryHeapCount,
	       (unsigned long long)(mp.memoryHeaps[0].size >> 20));
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
					.pQueuePriorities = &prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci };
	VkDevice dev;
	CHECK(vkCreateDevice(pd[0], &dci, NULL, &dev));
	printf("logical device created\n");
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 65536,
				   .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buf;
	CHECK(vkCreateBuffer(dev, &bci, NULL, &buf));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	uint32_t type = 0;
	while (type < mp.memoryTypeCount && !((mr.memoryTypeBits >> type) & 1 &&
					     (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
		type++;
	VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
				     .memoryTypeIndex = type };
	VkDeviceMemory mem;
	CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
	CHECK(vkBindBufferMemory(dev, buf, mem, 0));
	void *map;
	CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map));
	memset(map, 0x5a, 65536);
	vkUnmapMemory(dev, mem);
	printf("buffer of %llu bytes allocated, bound and mapped\n", (unsigned long long)mr.size);
	vkDestroyBuffer(dev, buf, NULL);
	vkFreeMemory(dev, mem, NULL);

	/* a render pass that clears a 64x64 linear RGBA8 image (host visible), then read it back */
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { 64, 64, 1 }, .mipLevels = 1,
				 .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
				 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
	VkImage img;
	CHECK(vkCreateImage(dev, &ii, NULL, &img));
	vkGetImageMemoryRequirements(dev, img, &mr);
	mai.allocationSize = mr.size;
	VkDeviceMemory imem;
	CHECK(vkAllocateMemory(dev, &mai, NULL, &imem));
	CHECK(vkBindImageMemory(dev, img, imem, 0));
	CHECK(vkMapMemory(dev, imem, 0, VK_WHOLE_SIZE, 0, &map));
	memset(map, 0x5a, mr.size);
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	CHECK(vkCreateImageView(dev, &vci, NULL, &view));
	VkAttachmentDescription ad = { .format = ii.format, .samples = VK_SAMPLE_COUNT_1_BIT,
				       .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
				       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
				       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
	VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sd = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
				    .pColorAttachments = &ar };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
				       .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sd };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
					.attachmentCount = 1, .pAttachments = &view, .width = 64, .height = 64, .layers = 1 };
	VkFramebuffer fb;
	CHECK(vkCreateFramebuffer(dev, &fci, NULL, &fb));
	VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &cpi, NULL, &pool));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cai, &cb));
	VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &cbi));
	VkClearValue clear = { .color = { .float32 = { 1.0f, 0.5f, 0.25f, 1.0f } } };
	VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
				      .renderArea = { { 0, 0 }, { 64, 64 } }, .clearValueCount = 1, .pClearValues = &clear };
	vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdEndRenderPass(cb);
	CHECK(vkEndCommandBuffer(cb));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
	CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(q));
	VkImageSubresource isr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
	VkSubresourceLayout lay;
	vkGetImageSubresourceLayout(dev, img, &isr, &lay);
	const uint32_t *px = (const uint32_t *)((const char *)map + lay.offset);
	unsigned want = 0, poison = 0;
	for (unsigned y = 0; y < 64; y++)
		for (unsigned x = 0; x < 64; x++) {
			uint32_t v = px[y * lay.rowPitch / 4 + x];
			want += v == 0xff4080ff;
			poison += v == 0x5a5a5a5a;
		}
	for (unsigned y = 0; y < 64; y += 8) {
		for (unsigned x = 0; x < 64; x += 4) {
			uint32_t v = px[y * lay.rowPitch / 4 + x];
			putchar(v == 0xff4080ff ? '#' : v == 0x5a5a5a5a ? '.' : '?');
		}
		printf("   %08x\n", px[y * lay.rowPitch / 4]);
	}
	printf("tile (32..63, 32..63): %08x %08x %08x %08x\n", px[32 * lay.rowPitch / 4 + 32], px[33 * lay.rowPitch / 4 + 32],
	       px[40 * lay.rowPitch / 4 + 50], px[63 * lay.rowPitch / 4 + 63]);
	printf("clear: row pitch %llu, %u of 4096 pixels = ff4080ff, %u untouched, first %08x\n",
	       (unsigned long long)lay.rowPitch, want, poison, px[0]);
	/* a triangle: vertex buffer + pipeline (pass-through position, constant green), drawn after the clear */
	int draw_ok = 1;
	if (getenv("G4PVK_TRI")) {
		/* G4PVK_TRI=2: a colour per vertex (red, green, blue), interpolated */
		const int colour = getenv("G4PVK_TRI")[0] == '2';
		/* G4PVK_TRI=3: position scaled and moved by push constants (scale 0.5, offset +0.25 in x) */
		const int xform = getenv("G4PVK_TRI")[0] == '3';
		static const float verts[3][8] = { { -0.5f, -0.5f, 0, 1, 1, 0, 0, 1 }, { 0.5f, -0.5f, 0, 1, 0, 1, 0, 1 },
						   { 0, 0.5f, 0, 1, 0, 0, 1, 1 } };
		VkBufferCreateInfo vbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(verts),
					   .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT };
		VkBuffer vbuf;
		CHECK(vkCreateBuffer(dev, &vbi, NULL, &vbuf));
		VkMemoryRequirements vmr;
		vkGetBufferMemoryRequirements(dev, vbuf, &vmr);
		VkMemoryAllocateInfo vai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = vmr.size,
					     .memoryTypeIndex = type };
		VkDeviceMemory vmem;
		CHECK(vkAllocateMemory(dev, &vai, NULL, &vmem));
		CHECK(vkBindBufferMemory(dev, vbuf, vmem, 0));
		void *vm;
		CHECK(vkMapMemory(dev, vmem, 0, VK_WHOLE_SIZE, 0, &vm));
		memcpy(vm, verts, sizeof(verts));
		vkUnmapMemory(dev, vmem);
		VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		VkShaderModule vsm, fsm;
		smi.codeSize = colour ? sizeof(col_vert_spv) : xform ? sizeof(xf_vert_spv) : sizeof(tri_vert_spv);
		smi.pCode = colour ? col_vert_spv : xform ? xf_vert_spv : tri_vert_spv;
		CHECK(vkCreateShaderModule(dev, &smi, NULL, &vsm));
		smi.codeSize = colour ? sizeof(col_frag_spv) : sizeof(tri_frag_spv);
		smi.pCode = colour ? col_frag_spv : tri_frag_spv;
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
			.vertexAttributeDescriptionCount = colour ? 2 : 1, .pVertexAttributeDescriptions = vad };
		VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
			.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
		VkViewport vpt = { 0, 0, 64, 64, 0, 1 };
		VkRect2D sc = { { 0, 0 }, { 64, 64 } };
		VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
			.viewportCount = 1, .pViewports = &vpt, .scissorCount = 1, .pScissors = &sc };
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
						   .pushConstantRangeCount = xform, .pPushConstantRanges = &pcr };
		VkPipelineLayout pl;
		CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
		VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
			.pStages = stages, .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
			.pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl,
			.renderPass = rp };
		VkPipeline pipe;
		CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));
		printf("pipeline created\n");
		memset(map, 0x5a, mr.size);
		CHECK(vkResetCommandBuffer(cb, 0));
		CHECK(vkBeginCommandBuffer(cb, &cbi));
		vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		VkDeviceSize zero = 0;
		vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zero);
		if (xform) {
			static const float pcv[4] = { 0.5f, 0.5f, 0.25f, 0 };
			vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pcv), pcv);
		}
		vkCmdDraw(cb, 3, 1, 0, 0);
		vkCmdEndRenderPass(cb);
		CHECK(vkEndCommandBuffer(cb));
		CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(q));
		unsigned green = 0, bg = 0;
		for (unsigned y = 0; y < 64; y++)
			for (unsigned x = 0; x < 64; x++) {
				uint32_t v = px[y * lay.rowPitch / 4 + x];
				green += v == 0xff00ff00;
				bg += v == 0xff4080ff;
			}
		for (unsigned y = 0; y < 64; y += 4) {
			for (unsigned x = 0; x < 64; x += 2) {
				uint32_t v = px[y * lay.rowPitch / 4 + x];
				putchar(v == 0xff00ff00 ? '#' : v == 0xff4080ff ? '.' : '?');
			}
			putchar('\n');
		}
		printf("triangle: %u green, %u clear, %u other\n", green, bg, 4096 - green - bg);
		draw_ok = green > 400 && green + bg == 4096;
		if (xform) {
			/* half size (128 px), centred 8 px right of the middle */
			unsigned long sx = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++)
					sx += px[y * lay.rowPitch / 4 + x] == 0xff00ff00 ? x : 0;
			const double cx = green ? (double)sx / green : 0;
			printf("transformed: centre x %.1f (want ~39.5)\n", cx);
			draw_ok = green > 100 && green < 160 && green + bg == 4096 && cx > 37 && cx < 42;
		}
		if (colour) {
			/* near each corner its own colour dominates (RGBA8 in memory: R in the low byte) */
			static const unsigned at[3][2] = { { 18, 17 }, { 46, 17 }, { 32, 45 } };
			draw_ok = 4096 - bg > 400 && 4096 - bg < 600;
			for (unsigned k = 0; k < 3; k++) {
				const uint32_t v = px[at[k][1] * lay.rowPitch / 4 + at[k][0]];
				const unsigned c[3] = { v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff };
				printf("corner %u (%u,%u): %08x\n", k, at[k][0], at[k][1], v);
				draw_ok &= c[k] > 160 && c[(k + 1) % 3] < 100 && c[(k + 2) % 3] < 100;
			}
			const uint32_t mid = px[30 * lay.rowPitch / 4 + 32];
			printf("centre (32,30): %08x\n", mid);
		}
		vkDestroyPipeline(dev, pipe, NULL);
		vkDestroyPipelineLayout(dev, pl, NULL);
		vkDestroyShaderModule(dev, vsm, NULL);
		vkDestroyShaderModule(dev, fsm, NULL);
		vkDestroyBuffer(dev, vbuf, NULL);
		vkFreeMemory(dev, vmem, NULL);
	}
	vkUnmapMemory(dev, imem);
	vkFreeCommandBuffers(dev, pool, 1, &cb);
	vkDestroyCommandPool(dev, pool, NULL);
	vkDestroyFramebuffer(dev, fb, NULL);
	vkDestroyRenderPass(dev, rp, NULL);
	vkDestroyImageView(dev, view, NULL);
	vkDestroyImage(dev, img, NULL);
	vkFreeMemory(dev, imem, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(inst, NULL);
	printf("ok\n");
	return want == 4096 && draw_ok ? 0 : 1;
}
