// SPDX-License-Identifier: MIT
/*
 * g4pvkblit - vkCmdBlitImage between linear images (the paths of rogue/pvr_blit.c apple_blit_region) and
 * vkCmdCopyQueryPoolResults at the end of a memory object, checked on the CPU:
 *   flip       same size, upside down (more than one row: a wrong row address shows from the first)
 *   half       64 x 32 -> 32 x 16, linear filter: the average of 2 x 2 texels
 *   half-near  the same, nearest filter: one of the 2 x 2 texels
 *   query      four 32-bit results with availability into a buffer that ends with its memory
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;
static VkCommandPool pool;
static VkQueue queue;

struct img {
	VkImage h;
	uint8_t *map;
	uint32_t pitch;
};

static VkDeviceMemory mem(VkMemoryRequirements mr, VkDeviceSize size, void **map)
{
	uint32_t t = 0;
	while (t < mp.memoryTypeCount && !((mr.memoryTypeBits >> t) & 1 &&
					  (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
		t++;
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = size, .memoryTypeIndex = t };
	VkDeviceMemory m;
	CHECK(vkAllocateMemory(dev, &ai, NULL, &m));
	CHECK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, map));
	return m;
}

static struct img image(uint32_t w, uint32_t h)
{
	struct img i;
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
				 .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
	CHECK(vkCreateImage(dev, &ii, NULL, &i.h));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, i.h, &mr);
	void *p;
	CHECK(vkBindImageMemory(dev, i.h, mem(mr, mr.size, &p), 0));
	memset(p, 0x5a, mr.size);
	VkImageSubresource sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
	VkSubresourceLayout l;
	vkGetImageSubresourceLayout(dev, i.h, &sr, &l);
	i.map = (uint8_t *)p + l.offset;
	i.pitch = l.rowPitch;
	return i;
}

static VkCommandBuffer begin(void)
{
	VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					   .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &ai, &cb));
	VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &bi));
	return cb;
}

static void run(VkCommandBuffer cb)
{
	CHECK(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
	CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(queue));
}

#define SW 64
#define SH 32
static uint8_t texel(int x, int y, int c)
{
	return c == 0 ? x * 3 : c == 1 ? y * 7 : c == 2 ? (x ^ y) * 4 : 255 - x;
}

static int blit(const char *name, int half, int flip, VkFilter filter)
{
	const int dw = half ? SW / 2 : SW, dh = half ? SH / 2 : SH;
	struct img s = image(SW, SH), d = image(dw, dh);
	for (int y = 0; y < SH; y++)
		for (int x = 0; x < SW; x++)
			for (int c = 0; c < 4; c++)
				s.map[y * s.pitch + 4 * x + c] = texel(x, y, c);
	VkCommandBuffer cb = begin();
	const VkImageSubresourceLayers l = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	VkImageBlit r = { .srcSubresource = l, .srcOffsets = { { 0, flip ? SH : 0, 0 }, { SW, flip ? 0 : SH, 1 } },
			  .dstSubresource = l, .dstOffsets = { { 0, 0, 0 }, { dw, dh, 1 } } };
	vkCmdBlitImage(cb, s.h, VK_IMAGE_LAYOUT_GENERAL, d.h, VK_IMAGE_LAYOUT_GENERAL, 1, &r, filter);
	run(cb);
	int bad = 0;
	for (int y = 0; y < dh; y++)
		for (int x = 0; x < dw; x++) {
			const uint8_t *g = d.map + y * d.pitch + 4 * x;
			int ok = 0;
			if (!half) {
				ok = 1;
				for (int c = 0; c < 4; c++)
					ok &= g[c] == texel(x, flip ? SH - 1 - y : y, c);
			} else if (filter == VK_FILTER_LINEAR) {
				ok = 1;
				for (int c = 0; c < 4; c++) {
					const int sum = texel(2 * x, 2 * y, c) + texel(2 * x + 1, 2 * y, c) +
							texel(2 * x, 2 * y + 1, c) + texel(2 * x + 1, 2 * y + 1, c);
					ok &= abs(4 * g[c] - sum) <= 6;
				}
			} else {
				for (int k = 0; k < 4 && !ok; k++) {
					ok = 1;
					for (int c = 0; c < 4; c++)
						ok &= g[c] == texel(2 * x + (k & 1), 2 * y + (k >> 1), c);
				}
			}
			if (!ok && !bad++)
				printf("  %s (%d, %d): got %d %d %d %d\n", name, x, y, g[0], g[1], g[2], g[3]);
		}
	printf("%s: %s, %d of %d texels wrong\n", name, bad ? "BAD" : "OK", bad, dw * dh);
	return bad != 0;
}

static int query(void)
{
	VkQueryPoolCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
				     .queryCount = 4 };
	VkQueryPool qp;
	CHECK(vkCreateQueryPool(dev, &qi, NULL, &qp));
	const VkDeviceSize size = 4 * 8, whole = 16384, at = whole - size;
	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = whole, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer b;
	CHECK(vkCreateBuffer(dev, &bi, NULL, &b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, b, &mr);
	void *p;
	CHECK(vkBindBufferMemory(dev, b, mem(mr, whole, &p), 0));
	memset(p, 0x5a, whole);
	VkCommandBuffer cb = begin();
	vkCmdResetQueryPool(cb, qp, 0, 4);
	vkCmdCopyQueryPoolResults(cb, qp, 0, 4, b, at, 8, VK_QUERY_RESULT_PARTIAL_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
	run(cb);
	int bad = 0;
	const uint32_t *w = (const uint32_t *)((uint8_t *)p + at);
	for (int i = 0; i < 8; i++)
		bad += w[i] != 0;
	printf("query: %s, %d of 8 words not written\n", bad ? "BAD" : "OK", bad);
	return bad != 0;
}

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
	vkGetDeviceQueue(dev, 0, 0, &queue);
	VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));
	int bad = query();
	bad += blit("copy", 0, 0, VK_FILTER_NEAREST);
	bad += blit("half", 1, 0, VK_FILTER_LINEAR);
	bad += blit("half-near", 1, 0, VK_FILTER_NEAREST);
	bad += blit("flip", 0, 1, VK_FILTER_NEAREST);
	return bad != 0;
}
