// SPDX-License-Identifier: MIT
/*
 * g4pvk2q [N]: two threads, each with a queue, an image and a buffer of its own, submit N (400) command buffers each: a
 * render that clears a 64 x 64 target to one colour and 16 rectangles to others, and a copy to the buffer, which is
 * checked. The queues share one hardware, and the driver one set of static job memory (winsys/g4p/pvr_g4p.c): a job
 * built while the other queue's is on its way shows as the other thread's colours, or as a lost device.
 */
#include <pthread.h>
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

static int n = 400;

struct ctx {
	pthread_t t;
	VkQueue q;
	int id, bad_px, bad_runs;
};

static uint32_t colour(int id, int run, int rect)
{
	return 0xff000000u | (id ? 0xc0 : 0x20) | (run & 255) << 8 | (rect * 8 + 16) << 16;
}

static void fcol(uint32_t c, float *f)
{
	for (int i = 0; i < 4; i++)
		f[i] = (c >> (8 * i) & 255) / 255.0f;
}

static void *work(void *arg)
{
	struct ctx *c = arg;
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
	VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
				       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));

	VkCommandBuffer cb;
	VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					   .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	CHECK(vkAllocateCommandBuffers(dev, &ai, &cb));
	for (int k = 0; k < n; k++) {
		VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		CHECK(vkBeginCommandBuffer(cb, &b));
		VkClearValue cv;
		fcol(colour(c->id, k, 0), cv.color.float32);
		VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
					     .renderArea = { { 0, 0 }, { S, S } }, .clearValueCount = 1, .pClearValues = &cv };
		vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
		for (int r = 1; r <= 16; r++) {
			VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0 };
			fcol(colour(c->id, k, r), ca.clearValue.color.float32);
			VkClearRect cr = { { { (r - 1) % 4 * 16, (r - 1) / 4 * 16 }, { 8, 8 } }, 0, 1 };
			vkCmdClearAttachments(cb, 1, &ca, 1, &cr);
		}
		vkCmdEndRenderPass(cb);
		VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { S, S, 1 } };
		vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &r);
		CHECK(vkEndCommandBuffer(cb));
		memset(px, 0x5a, 4 * S * S);
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
		CHECK(vkQueueSubmit(c->q, 1, &si, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(c->q));
		int bad = 0;
		for (int i = 0; i < S * S; i++) {
			const int x = i % S, y = i / S;
			bad += px[i] != colour(c->id, k, x % 16 < 8 && y % 16 < 8 ? y / 16 * 4 + x / 16 + 1 : 0);
		}
		c->bad_px += bad;
		c->bad_runs += bad != 0;
	}
	return NULL;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	n = argc > 1 ? atoi(argv[1]) : 400;
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t np = 1;
	VkPhysicalDevice pd;
	vkEnumeratePhysicalDevices(inst, &np, &pd);
	vkGetPhysicalDeviceMemoryProperties(pd, &mp);
	uint32_t nf = 1;
	VkQueueFamilyProperties qf;
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &nf, &qf);
	if (qf.queueCount < 2) {
		printf("one queue only\n");
		return 0;
	}
	float prio[2] = { 1, 1 };
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 2, .pQueuePriorities = prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	struct ctx c[2] = { { .id = 0 }, { .id = 1 } };
	for (int i = 0; i < 2; i++) {
		vkGetDeviceQueue(dev, 0, i, &c[i].q);
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setstacksize(&at, 8 << 20); /* the shader compiler; musl gives a thread 128 KB */
		pthread_create(&c[i].t, &at, work, &c[i]);
	}
	int bad = 0;
	for (int i = 0; i < 2; i++) {
		pthread_join(c[i].t, NULL);
		printf("queue %d: %s, %d of %d renders wrong, %d pixels\n", i, c[i].bad_runs ? "BAD" : "OK", c[i].bad_runs, n,
		       c[i].bad_px);
		bad += c[i].bad_runs;
	}
	return bad != 0;
}
