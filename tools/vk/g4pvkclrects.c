// SPDX-License-Identifier: MIT
/*
 * g4pvkclrects: vkCmdClearAttachments with 40 rectangles in one call (8 x 8 cells of a 64 x 64 target, a render pass
 * object with load op LOAD), on a framebuffer of one or two layers: every named cell of every named layer has the
 * clear colour, the rest what was loaded.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); exit(1); } } while (0)
#define S 64

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;

static VkDeviceMemory mem(VkMemoryRequirements mr)
{
	uint32_t t = 0;
	while (t < mp.memoryTypeCount && !((mr.memoryTypeBits >> t) & 1 &&
					  (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
		t++;
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t };
	VkDeviceMemory m;
	CHECK(vkAllocateMemory(dev, &ai, NULL, &m));
	return m;
}


#define N 40
#define LAYERS 2

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t np = 1;
	VkPhysicalDevice pd;
	vkEnumeratePhysicalDevices(inst, &np, &pd);
	vkGetPhysicalDeviceMemoryProperties(pd, &mp);
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);

	VkMemoryRequirements mr;
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { S, S, 1 }, .mipLevels = 1, .arrayLayers = LAYERS,
				 .samples = VK_SAMPLE_COUNT_1_BIT,
				 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					  VK_IMAGE_USAGE_TRANSFER_DST_BIT };
	VkImage img;
	CHECK(vkCreateImage(dev, &ii, NULL, &img));
	vkGetImageMemoryRequirements(dev, img, &mr);
	CHECK(vkBindImageMemory(dev, img, mem(mr), 0));
	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4 * S * S * LAYERS, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buf;
	CHECK(vkCreateBuffer(dev, &bi, NULL, &buf));
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	VkDeviceMemory bm = mem(mr);
	CHECK(vkBindBufferMemory(dev, buf, bm, 0));
	uint32_t *px;
	CHECK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&px));

	VkAttachmentDescription ad = { .format = ii.format, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
				       .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
				       .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
	VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sd = { .colorAttachmentCount = 1, .pColorAttachments = &ar };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad,
				       .subpassCount = 1, .pSubpasses = &sd };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
				       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));

	VkCommandBuffer cb;
	VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					   .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	CHECK(vkAllocateCommandBuffers(dev, &ai, &cb));
	static const struct { int fb_layers, base, count; } t[] = { { 1, 0, 1 }, { 2, 0, 2 }, { 2, 0, 1 }, { 2, 1, 1 } };
	int bad_all = 0;
	for (unsigned k = 0; k < sizeof(t) / sizeof(t[0]); k++) {
		VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
					     .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = ii.format,
					     .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, t[k].fb_layers } };
		VkImageView view;
		CHECK(vkCreateImageView(dev, &vi, NULL, &view));
		VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
					       .attachmentCount = 1, .pAttachments = &view, .width = S, .height = S,
					       .layers = t[k].fb_layers };
		VkFramebuffer fb;
		CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fb));
		VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
					     .framebuffer = fb, .renderArea = { { 0, 0 }, { S, S } } };
		VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, LAYERS }, .imageExtent = { S, S, 1 } };
		VkClearColorValue green = { .float32 = { 0, 1, 0, 1 } };
		VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, LAYERS };
		VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0, { .color = { .float32 = { 0, 0, 1, 1 } } } };
		VkClearRect cr[N];
		for (int i = 0; i < N; i++)
			cr[i] = (VkClearRect){ { { i % 8 * 8, i / 8 * 8 }, { 8, 8 } }, t[k].base, t[k].count };
		CHECK(vkBeginCommandBuffer(cb, &b));
		vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_GENERAL, &green, 1, &sr);
		vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdClearAttachments(cb, 1, &ca, N, cr);
		vkCmdEndRenderPass(cb);
		vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &r);
		CHECK(vkEndCommandBuffer(cb));
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
		memset(px, 0x5a, 4 * S * S * LAYERS);
		CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(q));
		int bad[LAYERS] = { 0 };
		for (int i = 0; i < S * S * LAYERS; i++) {
			const int l = i / (S * S), x = i % S, y = i / S % S;
			const int in = l >= t[k].base && l < t[k].base + t[k].count && y / 8 * 8 + x / 8 < N;
			bad[l] += px[i] != (in ? 0xffff0000u : 0xff00ff00u);
		}
		printf("%d-layer target, layers %d+%d: %s, %d and %d of %d pixels wrong\n", t[k].fb_layers, t[k].base, t[k].count,
		       bad[0] + bad[1] ? "BAD" : "OK", bad[0], bad[1], S * S);
		bad_all += bad[0] + bad[1];
	}
	return bad_all != 0;
}
