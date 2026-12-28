// SPDX-License-Identifier: MIT
/*
 * g4pvksec [N]: N (600) secondary command buffers, each clearing one pixel of a 32 x 32 target to its own colour, called
 * by one primary, then in reverse order by a second one; both images are checked. Each secondary's return is patched
 * for its caller (winsys/g4p/pvr_g4p.c g4p_flatten_vdm_calls): one that still returns to the first primary cuts the
 * second render short.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); exit(1); } } while (0)
#define S 32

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

static uint32_t colour(int i)
{
	return 0xff000000u | (i & 255) | ((i >> 8) * 16 + 40) << 8 | 0x330000;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const int n = argc > 1 ? atoi(argv[1]) : 600;
	if (n < 1 || n > S * S)
		return 2;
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
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { S, S, 1 }, .mipLevels = 1, .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT,
				 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
	VkImage img;
	CHECK(vkCreateImage(dev, &ii, NULL, &img));
	vkGetImageMemoryRequirements(dev, img, &mr);
	CHECK(vkBindImageMemory(dev, img, mem(mr), 0));
	VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
				     .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	CHECK(vkCreateImageView(dev, &vi, NULL, &view));
	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4 * S * S, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buf;
	CHECK(vkCreateBuffer(dev, &bi, NULL, &buf));
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	VkDeviceMemory bm = mem(mr);
	CHECK(vkBindBufferMemory(dev, buf, bm, 0));
	uint32_t *px;
	CHECK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&px));

	VkAttachmentDescription ad = { .format = ii.format, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
				       .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
				       .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
	VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sd = { .colorAttachmentCount = 1, .pColorAttachments = &ar };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad,
				       .subpassCount = 1, .pSubpasses = &sd };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1,
				       .pAttachments = &view, .width = S, .height = S, .layers = 1 };
	VkFramebuffer fb;
	CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fb));
	VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));

	VkCommandBuffer *sec = calloc(n, sizeof(*sec)), prim[2];
	VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					   .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY, .commandBufferCount = n };
	CHECK(vkAllocateCommandBuffers(dev, &ai, sec));
	ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ai.commandBufferCount = 2;
	CHECK(vkAllocateCommandBuffers(dev, &ai, prim));
	for (int i = 0; i < n; i++) {
		VkCommandBufferInheritanceInfo inh = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = rp };
		VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
					       .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, .pInheritanceInfo = &inh };
		CHECK(vkBeginCommandBuffer(sec[i], &b));
		const uint32_t c = colour(i);
		VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0, { .color = { .float32 = {
			(c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f, 1 } } } };
		VkClearRect cr = { { { i % S, i / S }, { 1, 1 } }, 0, 1 };
		vkCmdClearAttachments(sec[i], 1, &ca, 1, &cr);
		CHECK(vkEndCommandBuffer(sec[i]));
	}
	int bad_all = 0;
	for (int k = 0; k < 2; k++) {
		VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		CHECK(vkBeginCommandBuffer(prim[k], &b));
		VkClearValue cv = { 0 };
		VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
					     .renderArea = { { 0, 0 }, { S, S } }, .clearValueCount = 1, .pClearValues = &cv };
		vkCmdBeginRenderPass(prim[k], &rb, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
		for (int i = 0; i < n; i++)
			vkCmdExecuteCommands(prim[k], 1, &sec[k ? n - 1 - i : i]);
		vkCmdEndRenderPass(prim[k]);
		VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { S, S, 1 } };
		vkCmdCopyImageToBuffer(prim[k], img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &r);
		CHECK(vkEndCommandBuffer(prim[k]));
		memset(px, 0x5a, 4 * S * S);
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &prim[k] };
		CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(q));
		int bad = 0;
		for (int i = 0; i < S * S; i++)
			bad += px[i] != (i < n ? colour(i) : 0);
		printf("primary %d: %s, %d of %d pixels wrong\n", k + 1, bad ? "BAD" : "OK", bad, S * S);
		bad_all += bad;
	}
	return bad_all != 0;
}
