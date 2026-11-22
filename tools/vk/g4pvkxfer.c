// SPDX-License-Identifier: MIT
/*
 * g4pvkxfer - Vulkan buffer transfers on the A8 (Mesa pvr, apple-g4p): vkCmdFillBuffer, vkCmdCopyBuffer (word
 * offsets) and vkCmdUpdateBuffer in one command buffer, then (after a barrier) a copy of the filled buffer,
 * checked on the CPU. g4pvkxfer [WORDS] (default 1000).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); return 1; } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;

static int mkbuf(VkDeviceSize size, VkBuffer *b, uint32_t **map)
{
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
				   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	CHECK(vkCreateBuffer(dev, &bci, NULL, b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, *b, &mr);
	uint32_t type = 0;
	while (type < mp.memoryTypeCount && !((mr.memoryTypeBits >> type) & 1 &&
					     (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
		type++;
	VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
				     .memoryTypeIndex = type };
	VkDeviceMemory mem;
	CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
	CHECK(vkBindBufferMemory(dev, *b, mem, 0));
	CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)map));
	memset(*map, 0x5a, size);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const uint32_t n = argc > 1 ? atoi(argv[1]) : 1000, pad = 8, total = n + 2 * pad;
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "g4pvkxfer",
				  .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t np = 1;
	VkPhysicalDevice pd;
	CHECK(vkEnumeratePhysicalDevices(inst, &np, &pd));
	vkGetPhysicalDeviceMemoryProperties(pd, &mp);
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
					.pQueuePriorities = &prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci };
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);

	VkBuffer a, f, c, u, d;
	uint32_t *am, *fm, *cm, *um, *dm;
	if (mkbuf(4 * total, &a, &am) || mkbuf(4 * total, &f, &fm) || mkbuf(4 * total, &c, &cm) || mkbuf(4 * 64, &u, &um) ||
	    mkbuf(4 * total, &d, &dm))
		return 1;
	for (uint32_t i = 0; i < total; i++)
		am[i] = 0x10000 * i + 0x77;
	uint32_t upd[16];
	for (unsigned i = 0; i < 16; i++)
		upd[i] = 0xc0de0000 + i;

	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool cp;
	CHECK(vkCreateCommandPool(dev, &cpci, NULL, &cp));
	VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp,
					     .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
	VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &cbbi));
	vkCmdFillBuffer(cb, f, 4 * pad, 4 * n, 0xdeadbeef);
	VkBufferCopy reg = { .srcOffset = 4 * 3, .dstOffset = 4 * pad, .size = 4 * n };
	vkCmdCopyBuffer(cb, a, c, 1, &reg);
	vkCmdUpdateBuffer(cb, u, 4 * 4, sizeof(upd), upd);
	VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			       .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT };
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0,
			     NULL);
	VkBufferCopy all = { .size = 4 * total };
	vkCmdCopyBuffer(cb, f, d, 1, &all);
	/* vkCmdClearColorImage on a 20 x 7 linear RGBA8 image (rows padded: a strided fill) */
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { 20, 7, 1 }, .mipLevels = 1, .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
				 .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED };
	VkImage img;
	CHECK(vkCreateImage(dev, &ii, NULL, &img));
	VkMemoryRequirements imr;
	vkGetImageMemoryRequirements(dev, img, &imr);
	VkMemoryAllocateInfo iai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = imr.size,
				     .memoryTypeIndex = 0 };
	VkDeviceMemory imem;
	CHECK(vkAllocateMemory(dev, &iai, NULL, &imem));
	CHECK(vkBindImageMemory(dev, img, imem, 0));
	uint8_t *im;
	CHECK(vkMapMemory(dev, imem, 0, VK_WHOLE_SIZE, 0, (void **)&im));
	memset(im, 0x5a, imr.size);
	VkImageSubresource isr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
	VkSubresourceLayout il;
	vkGetImageSubresourceLayout(dev, img, &isr, &il);
	VkClearColorValue cc = { .float32 = { 1, 0.5f, 0, 1 } };
	VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &rr);
	CHECK(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
	CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(q));

	unsigned okf = 0, okc = 0, oku = 0, okd = 0, bad = 0;
	for (uint32_t i = 0; i < total; i++) {
		const int in = i >= pad && i < pad + n;
		const uint32_t ef = in ? 0xdeadbeef : 0x5a5a5a5a, ec = in ? am[i - pad + 3] : 0x5a5a5a5a;
		okf += fm[i] == ef;
		okc += cm[i] == ec;
		okd += dm[i] == ef;
		if ((fm[i] != ef || cm[i] != ec) && bad++ < 3)
			printf("  [%u] fill %#x (want %#x) copy %#x (want %#x)\n", i, fm[i], ef, cm[i], ec);
	}
	for (unsigned i = 0; i < 64; i++)
		oku += um[i] == (i >= 4 && i < 20 ? upd[i - 4] : 0x5a5a5a5a);
	unsigned okc2 = 0, padok = 0;
	for (unsigned y = 0; y < 7; y++)
		for (unsigned x = 0; x < il.rowPitch / 4; x++) {
			const uint32_t v = ((uint32_t *)(im + il.offset + y * il.rowPitch))[x];
			if (x < 20)
				okc2 += v == 0xff0080ff;
			else
				padok += v == 0x5a5a5a5a;
		}
	printf("clear image (pitch %llu): %u/140 texels, %u/%llu padding untouched\n", (unsigned long long)il.rowPitch,
	       okc2, padok, (unsigned long long)(7 * (il.rowPitch / 4 - 20)));
	printf("transfer %u words: fill %u/%u, copy %u/%u, update %u/64, copy of the fill %u/%u\n", n, okf, total, okc,
	       total, oku, okd, total);
	return okf == total && okc == total && oku == 64 && okd == total && okc2 == 140 ? 0 : 2;
}
