// SPDX-License-Identifier: MIT
/*
 * g4pvkmip: renders into every level of a mipmapped 16 x 16 image (first target, cleared, one pixel in another colour)
 * together with a plain image (second target), and checks both. With storage usage the image is linear, and rows of the
 * small levels are 8 and 4 bytes: less than the A8's end of tile stores. arg 1: a load op on the level instead of a clear.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); exit(1); } } while (0)
#define S 16
#define L 5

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


static VkImage image(int levels, VkImageUsageFlags usage, VkImageView *views)
{
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { S, S, 1 }, .mipLevels = levels, .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT,
				 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					  VK_IMAGE_USAGE_TRANSFER_DST_BIT | usage };
	VkImage img;
	VkMemoryRequirements mr;
	CHECK(vkCreateImage(dev, &ii, NULL, &img));
	vkGetImageMemoryRequirements(dev, img, &mr);
	CHECK(vkBindImageMemory(dev, img, mem(mr), 0));
	for (int l = 0; l < levels; l++) {
		VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
					     .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format,
					     .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, l, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &vi, NULL, &views[l]));
	}
	return img;
}

static VkClearValue colour(uint32_t c)
{
	return (VkClearValue){ .color = { .float32 = { (c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f,
						      (c >> 24) / 255.0f } } };
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const int load = argc > 1;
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

	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 8 * S * S, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buf;
	VkMemoryRequirements mr;
	CHECK(vkCreateBuffer(dev, &bi, NULL, &buf));
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	VkDeviceMemory bm = mem(mr);
	CHECK(vkBindBufferMemory(dev, buf, bm, 0));
	uint32_t *px;
	CHECK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&px));

	VkAttachmentDescription ad[2];
	for (int i = 0; i < 2; i++)
		ad[i] = (VkAttachmentDescription){ .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
						   .loadOp = load && !i ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
						   .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
						   .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
	VkAttachmentReference ar[2] = { { 0, VK_IMAGE_LAYOUT_GENERAL }, { 1, VK_IMAGE_LAYOUT_GENERAL } };
	VkSubpassDescription sd = { .colorAttachmentCount = 2, .pColorAttachments = ar };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = ad,
				       .subpassCount = 1, .pSubpasses = &sd };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));
	int bad_all = 0;
	for (int st = 0; st < 2; st++) {
		VkImageView lv[L], ov;
		VkImage img = image(L, st ? VK_IMAGE_USAGE_STORAGE_BIT : 0, lv), other = image(1, 0, &ov);
		for (int l = 0; l < L; l++) {
			const int w = S >> l;
			const uint32_t c0 = 0xff402010u + l * 0x101010, c1 = 0xff10c0f0u, c2 = 0xff3355aau + l;
			VkImageView at[2] = { lv[l], ov };
			VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2,
						       .pAttachments = at, .width = w, .height = w, .layers = 1 };
			VkFramebuffer fb;
			CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fb));
			VkCommandBuffer cb;
			VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
							   .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
			CHECK(vkAllocateCommandBuffers(dev, &ai, &cb));
			VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
			CHECK(vkBeginCommandBuffer(cb, &b));
			if (load) {
				VkClearValue v = colour(c0);
				VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, l, 1, 0, 1 };
				vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_GENERAL, &v.color, 1, &sr);
			}
			VkClearValue cv[2] = { colour(c0), colour(c2) };
			VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
						     .renderArea = { { 0, 0 }, { w, w } }, .clearValueCount = 2, .pClearValues = cv };
			vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
			if (w > 1) {
				VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0, colour(c1) };
				VkClearRect cr = { { { w - 1, w / 2 }, { 1, 1 } }, 0, 1 };
				vkCmdClearAttachments(cb, 1, &ca, 1, &cr);
			}
			vkCmdEndRenderPass(cb);
			for (int i = 0; i < 2; i++) {
				VkBufferImageCopy r = { .bufferOffset = 4 * S * S * i, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, i ? 0 : l, 0, 1 },
							.imageExtent = { w, w, 1 } };
				vkCmdCopyImageToBuffer(cb, i ? other : img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &r);
			}
			CHECK(vkEndCommandBuffer(cb));
			memset(px, 0x5a, 8 * S * S);
			VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
			CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
			CHECK(vkQueueWaitIdle(q));
			int bad[2] = { 0 };
			for (int i = 0; i < w * w; i++) {
				bad[0] += px[i] != (w > 1 && i == w / 2 * w + w - 1 ? c1 : c0);
				bad[1] += px[S * S + i] != c2;
			}
			printf("%s level %d (%dx%d): %s, %d + %d of %d pixels wrong (first %08x)\n", st ? "storage" : "plain  ", l, w, w,
			       bad[0] + bad[1] ? "BAD" : "OK", bad[0], bad[1], w * w, px[0]);
			bad_all += bad[0] + bad[1];
		}
	}
	return bad_all != 0;
}
