// SPDX-License-Identifier: MIT
/*
 * g4pvk - a small Vulkan check for the Mesa pvr driver on the A8 (apple-g4p winsys): instance, physical devices,
 * logical device, a buffer with memory. Built against the phone's Alpine sysroot, run with
 *   VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk ./g4pvk
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>
#include "tri_vert.h"
#include "mrt_frag.h"
#include "mrt4_frag.h"
#include "texu_frag.h"
#include "texa_frag.h"
#include "texa0_frag.h"
#include "uintz_frag.h"
#include "xss_vert.h"
#include "xsl1_vert.h"
#include "xsl2_vert.h"
#include "xsl3_vert.h"
#include "xsl4_vert.h"
#include "xsl5_vert.h"
#include "xsl6_vert.h"
#include "xsl7_vert.h"
#include "xsl8_vert.h"
#include "xsl9_vert.h"
#include "xsl10_vert.h"
#include "xsl11_vert.h"
#include "xsl12_vert.h"
#include "xsl13_vert.h"
#include "xsp_vert.h"
static volatile uint32_t *xss_map;
#include "tri_frag.h"
#include "uint_frag.h"
#include "texf_frag.h"
#include "texd_frag.h"
#include "texu_vert.h"
#include "texnp_vert.h"
#include "texnp_frag.h"
#include "col_vert.h"
#include "col_frag.h"
#include "xf_vert.h"
#include "tex_vert.h"
#include "tex_frag.h"
#include "texcol_vert.h"
#include "texcol_frag.h"
#include "iff_frag.h"
#include "disc_frag.h"
#include "disc2_frag.h" /* solid green, a discard never taken (G4PVK_DISC2) */
#include "loopf_frag.h"
#include "vif_vert.h"
#include "xfu_vert.h"
#include "fsu_frag.h"
#include "msp_frag.h"
#include "vid_vert.h"
#include "col3_vert.h"
#include "col3_frag.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); return 1; } } while (0)


/* G4PVK_FMT: the TRI=4 texture in another format; texel (x, y) = (16x, 16y, 0x80, 0xff) / 255 */
struct tfmt { const char *name; VkFormat vk; unsigned bpp, chans, srgb; };
static const struct tfmt tfmts[] = {
	{ "rgba8", VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 0 }, { "bgra8", VK_FORMAT_B8G8R8A8_UNORM, 4, 4, 0 },
	{ "rgba8srgb", VK_FORMAT_R8G8B8A8_SRGB, 4, 4, 1 }, { "bgra8srgb", VK_FORMAT_B8G8R8A8_SRGB, 4, 4, 1 },
	{ "rgb10a2", VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, 4, 0 }, { "rg8", VK_FORMAT_R8G8_UNORM, 2, 2, 0 },
	{ "r8", VK_FORMAT_R8_UNORM, 1, 1, 0 }, { "565", VK_FORMAT_R5G6B5_UNORM_PACK16, 2, 3, 0 },
	{ "r16f", VK_FORMAT_R16_SFLOAT, 2, 1, 0 }, { "r32f", VK_FORMAT_R32_SFLOAT, 4, 1, 0 },
	{ "rgba16f", VK_FORMAT_R16G16B16A16_SFLOAT, 8, 4, 0 }, { "rgba32f", VK_FORMAT_R32G32B32A32_SFLOAT, 16, 4, 0 },
	{ "r11g11b10f", VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4, 3, 0 }, /* G4PVK_RTFMT only */
	{ "r32ui", VK_FORMAT_R32_UINT, 4, 1, 0 }, /* G4PVK_RTFMT only (9.69): the clear's float bits as the value */
	{ "rgba32ui", VK_FORMAT_R32G32B32A32_UINT, 16, 4, 0 }, /* G4PVK_RTFMT only */
	{ "rg32f", VK_FORMAT_R32G32_SFLOAT, 8, 2, 0 }, { "rg32ui", VK_FORMAT_R32G32_UINT, 8, 2, 0 }, /* G4PVK_RTFMT only */
	{ "rgba8ui", VK_FORMAT_R8G8B8A8_UINT, 4, 4, 0 }, { "rg16ui", VK_FORMAT_R16G16_UINT, 4, 2, 0 }, /* G4PVK_RTFMT only */
	{ "rgba8i", VK_FORMAT_R8G8B8A8_SINT, 4, 4, 0 }, { "r8ui", VK_FORMAT_R8_UINT, 1, 1, 0 }, /* G4PVK_RTFMT only */
	{ "rg8ui", VK_FORMAT_R8G8_UINT, 2, 2, 0 }, { "r16ui", VK_FORMAT_R16_UINT, 2, 1, 0 }, /* G4PVK_RTFMT only */
	{ "rgba16ui", VK_FORMAT_R16G16B16A16_UINT, 8, 4, 0 }, { "rgb10a2ui", VK_FORMAT_A2B10G10R10_UINT_PACK32, 4, 4, 0 },
};
static uint16_t f2h(float f)
{
	union { float f; uint32_t u; } v = { f };
	const uint32_t e = (v.u >> 23) & 0xff, m = v.u & 0x7fffff;
	if (!f)
		return 0;
	return (uint16_t)((v.u >> 16) & 0x8000) | (uint16_t)((e - 112) << 10) | (uint16_t)(m >> 13);
}
static float srgb2lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static void tfmt_texel(const struct tfmt *f, uint8_t *d, unsigned x, unsigned y, float exp[4])
{
	const unsigned R = 16 * x, G = 16 * y, B = 0x80;
	const float r = R / 255.0f, g = G / 255.0f, b = B / 255.0f;
	float e[4] = { r, g, b, 1 };
	if (f->vk == VK_FORMAT_R8G8B8A8_UNORM || f->vk == VK_FORMAT_R8G8B8A8_SRGB) {
		d[0] = R; d[1] = G; d[2] = B; d[3] = 255;
	} else if (f->vk == VK_FORMAT_B8G8R8A8_UNORM || f->vk == VK_FORMAT_B8G8R8A8_SRGB) {
		d[0] = B; d[1] = G; d[2] = R; d[3] = 255;
	} else if (f->vk == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
		const uint32_t v = (uint32_t)(r * 1023 + 0.5f) | (uint32_t)(g * 1023 + 0.5f) << 10 | (uint32_t)(b * 1023 + 0.5f) << 20 | 3u << 30;
		memcpy(d, &v, 4);
	} else if (f->vk == VK_FORMAT_R8G8_UNORM) {
		d[0] = R; d[1] = G;
	} else if (f->vk == VK_FORMAT_R8_UNORM) {
		d[0] = R;
	} else if (f->vk == VK_FORMAT_R5G6B5_UNORM_PACK16) {
		const unsigned r5 = (unsigned)(r * 31 + 0.5f), g6 = (unsigned)(g * 63 + 0.5f), b5 = (unsigned)(b * 31 + 0.5f);
		const uint16_t v = (uint16_t)(r5 << 11 | g6 << 5 | b5);
		memcpy(d, &v, 2);
		e[0] = r5 / 31.0f; e[1] = g6 / 63.0f; e[2] = b5 / 31.0f;
	} else if (f->vk == VK_FORMAT_R16_SFLOAT) {
		const uint16_t h = f2h(r);
		memcpy(d, &h, 2);
	} else if (f->vk == VK_FORMAT_R32_SFLOAT) {
		memcpy(d, &r, 4);
	} else if (f->vk == VK_FORMAT_R16G16B16A16_SFLOAT) {
		const uint16_t h[4] = { f2h(r), f2h(g), f2h(b), f2h(1) };
		memcpy(d, h, 8);
	} else {
		const float v[4] = { r, g, b, 1 };
		memcpy(d, v, 16);
	}
	if (f->srgb)
		for (int k = 0; k < 3; k++)
			e[k] = srgb2lin(e[k]);
	for (unsigned k = f->chans; k < 3; k++)
		e[k] = 0;
	memcpy(exp, e, sizeof(e));
}

/* G4PVK_VSPV / G4PVK_FSPV=FILE: replace the selected stage's SPIR-V with FILE (one-off shader checks, no rebuild) */
static void load_spv(VkShaderModuleCreateInfo *smi, const char *var)
{
	static uint32_t buf[2][16384];
	static unsigned n;
	const char *f = getenv(var);
	if (!f)
		return;
	FILE *fp = fopen(f, "rb");
	if (!fp) {
		perror(f);
		exit(1);
	}
	uint32_t *b = buf[n++ & 1];
	smi->codeSize = fread(b, 1, sizeof(buf[0]), fp);
	smi->pCode = b;
	fclose(fp);
}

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
	/* G4PVK_2D3D=1: VK_EXT_image_2d_view_of_3d enabled, as Zink does (pco then samples 2D images as 3D, 9.69) */
	const char *ext2d3d = VK_EXT_IMAGE_2D_VIEW_OF_3D_EXTENSION_NAME;
	VkPhysicalDeviceImage2DViewOf3DFeaturesEXT f2d3d = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_2D_VIEW_OF_3D_FEATURES_EXT,
							     .image2DViewOf3D = VK_TRUE, .sampler2DViewOf3D = VK_TRUE };
	if (getenv("G4PVK_2D3D")) {
		dci.pNext = &f2d3d;
		dci.enabledExtensionCount = 1;
		dci.ppEnabledExtensionNames = &ext2d3d;
	}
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
	/* G4PVK_RTFMT=<tfmts name>: the cleared target in that format; its first raw bytes are printed (9.67) */
	const struct tfmt *rtf = NULL;
	for (unsigned k = 0; getenv("G4PVK_RTFMT") && k < sizeof(tfmts) / sizeof(tfmts[0]); k++)
		if (!strcmp(getenv("G4PVK_RTFMT"), tfmts[k].name))
			rtf = &tfmts[k];
	VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
				 .format = rtf ? rtf->vk : VK_FORMAT_R8G8B8A8_UNORM, .extent = { 64, 64, 1 }, .mipLevels = 1,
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
	for (VkDeviceSize k = 0; getenv("G4PVK_LOAD") && k + 4 <= mr.size; k += 4)
		*(uint32_t *)((uint8_t *)map + k) = 0x12345678;
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	CHECK(vkCreateImageView(dev, &vci, NULL, &view));
	/* G4PVK_MRT=1: a second linear RGBA8 colour attachment (cleared to 0, 0, 1, 1), read back too (9.69: two targets) */
	/* G4PVK_MRT=4 (with G4PVK_RTFMT=r32f): four R32F targets, cleared to 1, 2, 3, 4; TRI=1 writes 10, 20, 30, 40 */
	const int mrt = getenv("G4PVK_MRT") != NULL;
	const unsigned nmrt = !mrt ? 1 : getenv("G4PVK_MRT")[0] == '4' ? 4 : 2;
	VkImage img2 = VK_NULL_HANDLE, imgx[4] = { 0 };
	VkImageView view2 = VK_NULL_HANDLE, viewx[4] = { 0 };
	void *map2 = NULL, *mapx[4] = { 0 };
	for (unsigned t = 1; t < nmrt; t++) {
		VkImageCreateInfo ii2 = ii;
		ii2.format = nmrt == 4 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
		CHECK(vkCreateImage(dev, &ii2, NULL, &img2));
		VkMemoryRequirements mr2;
		vkGetImageMemoryRequirements(dev, img2, &mr2);
		VkMemoryAllocateInfo mai2 = mai;
		mai2.allocationSize = mr2.size;
		VkDeviceMemory imem2;
		CHECK(vkAllocateMemory(dev, &mai2, NULL, &imem2));
		CHECK(vkBindImageMemory(dev, img2, imem2, 0));
		CHECK(vkMapMemory(dev, imem2, 0, VK_WHOLE_SIZE, 0, &map2));
		memset(map2, 0x5a, mr2.size);
		VkImageViewCreateInfo vci2 = vci;
		vci2.image = img2;
		vci2.format = ii2.format;
		CHECK(vkCreateImageView(dev, &vci2, NULL, &view2));
		imgx[t] = img2, viewx[t] = view2, mapx[t] = map2;
	}
	VkAttachmentDescription ad = { .format = ii.format, .samples = VK_SAMPLE_COUNT_1_BIT,
				       /* G4PVK_LOAD=1: load the target (pre-filled with 0x12345678 words) instead of clearing (9.69) */
				       .loadOp = getenv("G4PVK_LOAD") ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
				       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
				       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
				       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
	/* G4PVK_TRI=7: a D32 depth attachment (cleared to 1.0, not stored) */
	const int depth = getenv("G4PVK_TRI") && getenv("G4PVK_TRI")[0] == '7';
	VkImageView views[4] = { view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	/*
	 * G4PVK_MSAA=1 (2026-11-28, re/MSAA-A8.md): a 4-sample colour attachment resolved into the linear target in the
	 * same subpass (the PBE's box filter); TRI=1's edge pixels then read as "other" (partial coverage)
	 */
	const int msaa = getenv("G4PVK_MSAA") != NULL;
	/*
	 * G4PVK_MSAA=2: the 4x attachment stored instead of resolved (host visible), drawn with the position shader
	 * (msp.frag) through the sample mask 1 << G4PVK_SMASK; its first texels are printed: where sample s of pixel
	 * (x, y) lives in memory
	 */
	const int msstore = msaa && getenv("G4PVK_MSAA")[0] == '2';
	void *msmap = NULL;
	VkImageView msview = VK_NULL_HANDLE;
	if (msaa) {
		VkImageCreateInfo mi = ii;
		mi.samples = VK_SAMPLE_COUNT_4_BIT;
		mi.tiling = VK_IMAGE_TILING_OPTIMAL;
		mi.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (msstore ? 0 : VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
		VkImage mimg;
		CHECK(vkCreateImage(dev, &mi, NULL, &mimg));
		VkMemoryRequirements mmr;
		vkGetImageMemoryRequirements(dev, mimg, &mmr);
		VkMemoryAllocateInfo mmai = mai;
		mmai.allocationSize = mmr.size;
		VkDeviceMemory mmem;
		CHECK(vkAllocateMemory(dev, &mmai, NULL, &mmem));
		CHECK(vkBindImageMemory(dev, mimg, mmem, 0));
		if (msstore) {
			CHECK(vkMapMemory(dev, mmem, 0, VK_WHOLE_SIZE, 0, &msmap));
			memset(msmap, 0, mmr.size);
		}
		VkImageViewCreateInfo mvi = vci;
		mvi.image = mimg;
		CHECK(vkCreateImageView(dev, &mvi, NULL, &msview));
		printf("msaa: 4-sample attachment of %llu bytes\n", (unsigned long long)mmr.size);
	}
	if (depth) {
		VkImageCreateInfo di = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
					 .format = getenv("G4PVK_ZS8") ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D32_SFLOAT,
					 .extent = { 64, 64, 1 }, .mipLevels = 1, .arrayLayers = 1,
					 .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
					 .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
					 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
		VkImage dimg;
		CHECK(vkCreateImage(dev, &di, NULL, &dimg));
		VkMemoryRequirements dmr;
		vkGetImageMemoryRequirements(dev, dimg, &dmr);
		VkMemoryAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = dmr.size,
					     .memoryTypeIndex = type };
		VkDeviceMemory dmem;
		CHECK(vkAllocateMemory(dev, &dai, NULL, &dmem));
		CHECK(vkBindImageMemory(dev, dimg, dmem, 0));
		VkImageViewCreateInfo dvi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = dimg,
					      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = di.format,
					      .subresourceRange = { getenv("G4PVK_ZS8") ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &dvi, NULL, &views[1]));
	}
	/* G4PVK_ZSPLIT=1 (TRI=7): depth stored, the blue triangle drawn in a second render pass loading colour and depth
	 * (9.69: GL depth -1 cells lost across split renders); G4PVK_ZS8=1: a D32S8 depth attachment */
	const int zsplit = getenv("G4PVK_ZSPLIT") != NULL;
	VkAttachmentDescription ads[2] = { ad, { .format = getenv("G4PVK_ZS8") ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D32_SFLOAT,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = zsplit ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL } };
	VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkAttachmentReference ars[4] = { ar, { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
					 { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, { 3, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL } };
	VkAttachmentDescription mads[4] = { ad, ad, ad, ad };
	for (unsigned t = 1; t < nmrt; t++) {
		mads[t].format = nmrt == 4 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
		views[t] = viewx[t];
	}
	VkAttachmentReference dr = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sd = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = nmrt,
				    .pColorAttachments = mrt ? ars : &ar, .pDepthStencilAttachment = depth && !mrt ? &dr : NULL };
	VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = mrt ? nmrt : depth ? 2 : 1,
				       .pAttachments = mrt ? mads : ads, .subpassCount = 1, .pSubpasses = &sd };
	VkAttachmentDescription msads[2] = { ad, ad };
	VkAttachmentReference msref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, rsref = { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	if (msaa) {
		msads[0].samples = VK_SAMPLE_COUNT_4_BIT;
		msads[0].storeOp = msstore ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		msads[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		msads[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		sd.colorAttachmentCount = 1;
		sd.pColorAttachments = &msref;
		sd.pResolveAttachments = msstore ? NULL : &rsref;
		sd.pDepthStencilAttachment = NULL;
		rpi.attachmentCount = 2;
		rpi.pAttachments = msads;
		views[0] = msview;
		views[1] = view;
	}
	VkRenderPass rp, rp2 = VK_NULL_HANDLE;
	CHECK(vkCreateRenderPass(dev, &rpi, NULL, &rp));
	if (zsplit) {
		VkAttachmentDescription ads2[2] = { ads[0], ads[1] };
		ads2[0].loadOp = ads2[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		ads2[0].initialLayout = ads2[0].finalLayout;
		ads2[1].initialLayout = ads2[1].finalLayout;
		VkRenderPassCreateInfo rpi2 = rpi;
		rpi2.pAttachments = ads2;
		CHECK(vkCreateRenderPass(dev, &rpi2, NULL, &rp2));
	}
	VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
					.attachmentCount = msaa ? 2 : mrt ? nmrt : depth ? 2 : 1, .pAttachments = views, .width = 64, .height = 64,
					.layers = 1 };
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
	VkClearValue clears[4] = { { .color = { .float32 = { 1.0f, 0.5f, 0.25f, 1.0f } } }, { .depthStencil = { 1.0f, 0 } } };
	if (mrt)
		clears[1].color = (VkClearColorValue){ .float32 = { 0.0f, 0.0f, 1.0f, 1.0f } };
	for (unsigned t = 0; nmrt == 4 && t < 4; t++)
		clears[t].color = (VkClearColorValue){ .float32 = { (float)(t + 1), 0.0f, 0.0f, 1.0f } };
	VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
				      .renderArea = { { 0, 0 }, { 64, 64 } }, .clearValueCount = mrt ? nmrt : depth ? 2 : 1,
				      .pClearValues = clears };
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
	if (rtf) {
		const uint8_t *b = (const uint8_t *)px;
		printf("rtfmt %s (clear 1.0 0.5 0.25 1.0): pitch %llu, row 0:", rtf->name, (unsigned long long)lay.rowPitch);
		for (unsigned i = 0; i < 24; i++)
			printf(" %02x", b[i]);
		printf(" | row 1:");
		for (unsigned i = 0; i < 8; i++)
			printf(" %02x", b[lay.rowPitch + i]);
		printf(" | row 63 px 60:");
		for (unsigned i = 0; i < 8; i++)
			printf(" %02x", b[63 * lay.rowPitch + 60 * rtf->bpp + i]);
		printf("\n");
	}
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
	if (nmrt == 4) { /* every target's count of its clear value */
		for (unsigned t = 0; t < 4; t++) {
			const float *pf = (const float *)((const char *)(t ? mapx[t] : map) + lay.offset);
			unsigned c = 0;
			for (unsigned k = 0; k < 64 * 64; k++)
				c += pf[(k / 64) * lay.rowPitch / 4 + k % 64] == (float)(t + 1);
			printf("mrt4 target %u: %u of 4096 = %.1f, first %g\n", t, c, (float)(t + 1), pf[0]);
		}
	} else if (mrt) {
		const uint32_t *p2 = (const uint32_t *)((const char *)map2 + lay.offset);
		unsigned w2 = 0, u2 = 0;
		for (unsigned k = 0; k < 64 * 64; k++) {
			const uint32_t v = p2[(k / 64) * lay.rowPitch / 4 + k % 64];
			w2 += v == 0xffff0000;
			u2 += v == 0x5a5a5a5a;
		}
		printf("mrt target 1: %u of 4096 pixels = ffff0000, %u untouched, first %08x %08x, px(40,50) %08x\n", w2,
		       u2, p2[0], p2[1], p2[50 * lay.rowPitch / 4 + 40]);
	}
	printf("clear: row pitch %llu, %u of 4096 pixels = ff4080ff, %u untouched, first %08x\n",
	       (unsigned long long)lay.rowPitch, want, poison, px[0]);
	/* a triangle: vertex buffer + pipeline (pass-through position, constant green), drawn after the clear */
	int draw_ok = 1;
	if (getenv("G4PVK_TRI")) {
		/* G4PVK_TRI=2: a colour per vertex (red, green, blue), interpolated */
		/* G4PVK_TRI=8: vertex colours through a fragment shader with an if / else */
		const int fsif = getenv("G4PVK_TRI")[0] == '8';
		/* G4PVK_TRI=9: discard where r < 0.3 */
		const int disc = getenv("G4PVK_TRI")[0] == '9';
		/* G4PVK_TRI=L: a fragment loop (g = 0.1 x int(b x 8)) */
		const int floop = getenv("G4PVK_TRI")[0] == 'L';
		/* G4PVK_TRI=V: the TRI=2 check with the colours from vertex-shader ifs and a loop */
		const int vif = getenv("G4PVK_TRI")[0] == 'V';
		/* G4PVK_TRI=C: the TRI=2 check through a vec3 varying (3-component iterate, 9.59) */
		const int col3 = getenv("G4PVK_TRI")[0] == 'C';
		const int colour = getenv("G4PVK_TRI")[0] == '2' || vif || col3 || depth || fsif || disc || floop;
		/* G4PVK_TRI=3: position scaled and moved by push constants (scale 0.5, offset +0.25 in x) */
		/* G4PVK_TRI=U: the TRI=3 transform from a uniform buffer (vertex-shader UBO loads) */
		const int xss = getenv("G4PVK_TRI")[0] == 'S'; /* a vertex-shader storage-buffer store (xss.vert) */
		const int vl = getenv("G4PVK_VL") ? atoi(getenv("G4PVK_VL")) : 0; /* xsl1..3.vert: vertex loops / loads */
		const int xubo = getenv("G4PVK_TRI")[0] == 'U' || xss;
		/* G4PVK_TRI=F: the triangle's colour (0, 1, 0, 1) from a uniform buffer in the fragment shader */
		const int fubo = getenv("G4PVK_TRI")[0] == 'F';
		/* G4PVK_TRI=Q: the constant triangle writing uvec4 0x12345678 0x9abcdef0 .. (integer targets, 9.69) */
		const int quint = getenv("G4PVK_TRI")[0] == 'Q';
		/* G4PVK_TRI=I: vertices placed from gl_VertexIndex alone: (-0.5,-0.5) (0,-0.5) (0.5,0.5), 256 px */
		const int vidx = getenv("G4PVK_TRI")[0] == 'I';
		const int xform = getenv("G4PVK_TRI")[0] == '3' || xubo;
		/* G4PVK_TRI=4: a full-target quad sampling a 16 x 16 linear RGBA8 texture (nearest, clamp) */
		/* G4PVK_TRI=6: uv from the position in the vertex shader, texture x a vertex colour (1, 0.5, 1, 1) */
		const int texcol = getenv("G4PVK_TRI")[0] == '6';
		/* G4PVK_TRI=T: the TRI=4 check with texelFetch at gl_FragCoord / 4 (9.69) */
		const int texd = getenv("G4PVK_TRI")[0] == 'D'; /* TRI=T with ivec / 4 (signed division) */
		const int texi = getenv("G4PVK_TRI")[0] == 'I';
		const int texf = getenv("G4PVK_TRI")[0] == 'T' || texd || texi;
		const int textured = getenv("G4PVK_TRI")[0] == '4' || getenv("G4PVK_TRI")[0] == '5' ||
				     getenv("G4PVK_TRI")[0] == 'A' || texcol || texf;
		/* G4PVK_TRI=5: the same with an optimal-tiling texture uploaded from a staging buffer (rows padded to 24
		 * texels: a strided copy), and read back with vkCmdCopyImageToBuffer */
		/* G4PVK_TRI=A: TRI=5 with a two-layer 2D array (optimal tiling), the shader reading layer 1 (9.69, probe P1) */
		const int tarr = getenv("G4PVK_TRI")[0] == 'A';
		const int tarr0 = tarr && getenv("G4PVK_LAYER0"); /* layer 0 instead of 1 */
		const int upload = getenv("G4PVK_TRI")[0] == '5' || tarr;
		const struct tfmt *tf = &tfmts[0];
		for (unsigned k = 0; getenv("G4PVK_FMT") && k < sizeof(tfmts) / sizeof(tfmts[0]); k++)
			if (!strcmp(getenv("G4PVK_FMT"), tfmts[k].name))
				tf = &tfmts[k];
		static float texp[16][16][4];
		VkBuffer stage = VK_NULL_HANDLE, rb = VK_NULL_HANDLE;
		uint32_t *stm = NULL, *rbm = NULL;
		static const float tverts[6][8] = { { -1, -1, 0, 1, 0, 0, 0, 0 }, { 1, -1, 0, 1, 1, 0, 0, 0 }, { -1, 1, 0, 1, 0, 1, 0, 0 },
						    { 1, -1, 0, 1, 1, 0, 0, 0 }, { 1, 1, 0, 1, 1, 1, 0, 0 }, { -1, 1, 0, 1, 0, 1, 0, 0 } };
		static const float tri[3][8] = { { -0.5f, -0.5f, 0, 1, 1, 0, 0, 1 }, { 0.5f, -0.5f, 0, 1, 0, 1, 0, 1 },
						 { 0, 0.5f, 0, 1, 0, 0, 1, 1 } };
		static float cverts[6][8];
		for (unsigned i = 0; i < 6; i++) {
			memcpy(cverts[i], tverts[i], 16);
			cverts[i][4] = 1; cverts[i][5] = 0.5f; cverts[i][6] = 1; cverts[i][7] = 1;
		}
		/* depth: green z 0.5 (big), red z 0.2 (small, centre), blue z 0.8 (medium, centre, drawn last: hidden) */
		static float dverts[9][8] = {
			{ -0.9f, -0.9f, 0.5f, 1, 0, 1, 0, 1 }, { 0.9f, -0.9f, 0.5f, 1, 0, 1, 0, 1 }, { 0, 0.9f, 0.5f, 1, 0, 1, 0, 1 },
			{ -0.2f, -0.2f, 0.2f, 1, 1, 0, 0, 1 }, { 0.2f, -0.2f, 0.2f, 1, 1, 0, 0, 1 }, { 0, 0.2f, 0.2f, 1, 1, 0, 0, 1 },
			{ -0.4f, -0.4f, 0.8f, 1, 0, 0, 1, 1 }, { 0.4f, -0.4f, 0.8f, 1, 0, 0, 1, 1 }, { 0, 0.4f, 0.8f, 1, 0, 0, 1, 1 } };
		/* G4PVK_ZRED / G4PVK_ZBLUE (TRI=7): the red / blue triangles' z (9.69: depth 0.0 writes) */
		for (unsigned i = 0; i < 3; i++) {
			if (getenv("G4PVK_ZGREEN"))
				dverts[i][2] = (float)atof(getenv("G4PVK_ZGREEN"));
			if (getenv("G4PVK_ZRED"))
				dverts[3 + i][2] = (float)atof(getenv("G4PVK_ZRED"));
			if (getenv("G4PVK_ZBLUE"))
				dverts[6 + i][2] = (float)atof(getenv("G4PVK_ZBLUE"));
		}
		/* G4PVK_WRAP=repeat|mirror|clamp|border (TRI=4): uv scaled to [-0.5, 1.5], both axes in that mode */
		const char *wrap = getenv("G4PVK_WRAP");
		static float wverts[6][8];
		for (unsigned i = 0; i < 6; i++) {
			memcpy(wverts[i], tverts[i], sizeof(wverts[i]));
			wverts[i][4] = 2 * tverts[i][4] - 0.5f;
			wverts[i][5] = 2 * tverts[i][5] - 0.5f;
		}
		const VkSamplerAddressMode wmode = !wrap ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE :
			!strcmp(wrap, "repeat") ? VK_SAMPLER_ADDRESS_MODE_REPEAT :
			!strcmp(wrap, "mirror") ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT :
			!strcmp(wrap, "border") ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		const float (*verts)[8] = depth ? dverts : texcol ? (const float (*)[8])cverts : wrap ? (const float (*)[8])wverts :
					 textured ? tverts : tri;
		const size_t vsize = depth ? sizeof(dverts) : textured ? sizeof(tverts) : sizeof(tri);
		VkBufferCreateInfo vbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = vsize,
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
		memcpy(vm, verts, vsize);
		vkUnmapMemory(dev, vmem);
		VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		VkShaderModule vsm, fsm;
		smi.codeSize = textured && getenv("G4PVK_NP") ? sizeof(texnp_vert_spv) : textured && getenv("G4PVK_UVEC") ? sizeof(texu_vert_spv) : vidx ? sizeof(vid_vert_spv) : col3 ? sizeof(col3_vert_spv) : vif ? sizeof(vif_vert_spv) : texcol ? sizeof(texcol_vert_spv) : textured ? sizeof(tex_vert_spv) : colour ? sizeof(col_vert_spv) : xss ? (getenv("G4PVK_PC144") ? sizeof(xsp_vert_spv) : vl == 1 ? sizeof(xsl1_vert_spv) : vl == 2 ? sizeof(xsl2_vert_spv) : vl == 3 ? sizeof(xsl3_vert_spv) : vl == 4 ? sizeof(xsl4_vert_spv) : vl == 5 ? sizeof(xsl5_vert_spv) : vl == 6 ? sizeof(xsl6_vert_spv) : vl == 7 ? sizeof(xsl7_vert_spv) : vl == 8 ? sizeof(xsl8_vert_spv) : vl == 9 ? sizeof(xsl9_vert_spv) : vl == 10 ? sizeof(xsl10_vert_spv) : vl == 11 ? sizeof(xsl11_vert_spv) : vl == 12 ? sizeof(xsl12_vert_spv) : vl == 13 ? sizeof(xsl13_vert_spv) : sizeof(xss_vert_spv)) : xubo ? sizeof(xfu_vert_spv) : xform ? sizeof(xf_vert_spv) : sizeof(tri_vert_spv);
		smi.pCode = textured && getenv("G4PVK_NP") ? texnp_vert_spv : textured && getenv("G4PVK_UVEC") ? texu_vert_spv : vidx ? vid_vert_spv : col3 ? col3_vert_spv : vif ? vif_vert_spv : texcol ? texcol_vert_spv : textured ? tex_vert_spv : colour ? col_vert_spv : xss ? (getenv("G4PVK_PC144") ? xsp_vert_spv : vl == 1 ? xsl1_vert_spv : vl == 2 ? xsl2_vert_spv : vl == 3 ? xsl3_vert_spv : vl == 4 ? xsl4_vert_spv : vl == 5 ? xsl5_vert_spv : vl == 6 ? xsl6_vert_spv : vl == 7 ? xsl7_vert_spv : vl == 8 ? xsl8_vert_spv : vl == 9 ? xsl9_vert_spv : vl == 10 ? xsl10_vert_spv : vl == 11 ? xsl11_vert_spv : vl == 12 ? xsl12_vert_spv : vl == 13 ? xsl13_vert_spv : xss_vert_spv) : xubo ? xfu_vert_spv : xform ? xf_vert_spv : tri_vert_spv;
		load_spv(&smi, "G4PVK_VSPV");
		CHECK(vkCreateShaderModule(dev, &smi, NULL, &vsm));
		smi.codeSize = msstore ? sizeof(msp_frag_spv) : textured && getenv("G4PVK_NP") ? sizeof(texnp_frag_spv) : tarr ? (tarr0 ? sizeof(texa0_frag_spv) : sizeof(texa_frag_spv)) : texi ? sizeof(texu_frag_spv) : texf ? sizeof(texf_frag_spv) : quint ? (getenv("G4PVK_NEGZERO") ? sizeof(uintz_frag_spv) : sizeof(uint_frag_spv)) : fubo ? sizeof(fsu_frag_spv) : col3 ? sizeof(col3_frag_spv) : floop ? sizeof(loopf_frag_spv) : disc ? (getenv("G4PVK_DISC2") ? sizeof(disc2_frag_spv) : sizeof(disc_frag_spv)) : fsif ? sizeof(iff_frag_spv) : texcol ? sizeof(texcol_frag_spv) : textured ? sizeof(tex_frag_spv) : colour ? sizeof(col_frag_spv) : nmrt == 4 ? sizeof(mrt4_frag_spv) : mrt ? sizeof(mrt_frag_spv) : sizeof(tri_frag_spv);
		smi.pCode = msstore ? msp_frag_spv : textured && getenv("G4PVK_NP") ? texnp_frag_spv : tarr ? (tarr0 ? texa0_frag_spv : texa_frag_spv) : texi ? texu_frag_spv : texf ? texf_frag_spv : quint ? (getenv("G4PVK_NEGZERO") ? uintz_frag_spv : uint_frag_spv) : fubo ? fsu_frag_spv : col3 ? col3_frag_spv : floop ? loopf_frag_spv : disc ? (getenv("G4PVK_DISC2") ? disc2_frag_spv : disc_frag_spv) : fsif ? iff_frag_spv : texcol ? texcol_frag_spv : textured ? tex_frag_spv : colour ? col_frag_spv : nmrt == 4 ? mrt4_frag_spv : mrt ? mrt_frag_spv : tri_frag_spv;
		load_spv(&smi, "G4PVK_FSPV");
		CHECK(vkCreateShaderModule(dev, &smi, NULL, &fsm));
		VkPipelineShaderStageCreateInfo stages[2] = {
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
			  .module = vsm, .pName = "main" },
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
			  .module = fsm, .pName = "main" } };
		VkVertexInputBindingDescription vbd = { 0, 32, VK_VERTEX_INPUT_RATE_VERTEX };
		VkVertexInputAttributeDescription vad[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
							     { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
		if (getenv("G4PVK_UVEC") && getenv("G4PVK_UVEC")[0] == '2') /* =2: UINT attribute formats */
			vad[0].format = vad[1].format = VK_FORMAT_R32G32B32A32_UINT;
		VkPipelineVertexInputStateCreateInfo vis = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
			.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vbd,
			.vertexAttributeDescriptionCount = colour || textured ? 2 : 1, .pVertexAttributeDescriptions = vad };
		VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
			.topology = !getenv("G4PVK_TOPO") ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
				    : !strcmp(getenv("G4PVK_TOPO"), "points") ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
				    : !strcmp(getenv("G4PVK_TOPO"), "strip") ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
				    : !strcmp(getenv("G4PVK_TOPO"), "fan") ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN
				    : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
		/* G4PVK_TOPO=points|strip|fan: the primitive topology (flat varyings on points / strips, 9.69) */
		VkViewport vpt = { 0, 0, 64, 64, 0, 1 };
		VkRect2D sc = { { 0, 0 }, { 64, 64 } };
		/* G4PVK_VP=x,y,w,h: viewport and scissor (9.69: GL's per-cell viewports at odd offsets) */
		int vpx, vpy, vpw, vph;
		if (getenv("G4PVK_VP") && sscanf(getenv("G4PVK_VP"), "%d,%d,%d,%d", &vpx, &vpy, &vpw, &vph) == 4) {
			vpt = (VkViewport){ vpx, vpy, vpw, vph, 0, 1 };
			sc = (VkRect2D){ { vpx, vpy }, { vpw, vph } };
		}
		/* G4PVK_VPFLIP=1: a y-flipped viewport (y 64, height -64) as Zink sets for GL, scissor unchanged */
		if (getenv("G4PVK_VPFLIP"))
			vpt = (VkViewport){ 0, 64, 64, -64, 0, 1 };
		VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
			.viewportCount = 1, .pViewports = &vpt, .scissorCount = 1, .pScissors = &sc };
		VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
			.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE,
			.lineWidth = 1 };
		VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
			.rasterizationSamples = msaa ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT };
		static VkSampleMask smask;
		if (msstore) {
			smask = 1u << (getenv("G4PVK_SMASK") ? atoi(getenv("G4PVK_SMASK")) : 0);
			ms.pSampleMask = &smask;
		}
		VkPipelineDepthStencilStateCreateInfo dss = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
			.depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS };
		VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf }, cbas[4] = { cba, cba, cba, cba };
		VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
			.attachmentCount = nmrt, .pAttachments = mrt ? cbas : &cba };
		VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
		/* the texture: linear, host visible, written by the CPU; a combined image sampler at set 0 binding 0 */
		VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
		VkDescriptorSet ds = VK_NULL_HANDLE;
		VkImage timg = VK_NULL_HANDLE;
		if (textured) {
			VkImageCreateInfo ti = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
						 .format = upload ? VK_FORMAT_R8G8B8A8_UNORM : tf->vk, .extent = { 16, 16, 1 }, .mipLevels = 1,
						 .arrayLayers = tarr ? 2 : 1, .samples = VK_SAMPLE_COUNT_1_BIT,
						 .tiling = upload ? VK_IMAGE_TILING_OPTIMAL : VK_IMAGE_TILING_LINEAR,
						 .usage = VK_IMAGE_USAGE_SAMPLED_BIT | (upload ? VK_IMAGE_USAGE_TRANSFER_DST_BIT |
											    VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
						 .initialLayout = upload ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_PREINITIALIZED };
			CHECK(vkCreateImage(dev, &ti, NULL, &timg));
			VkMemoryRequirements tmr;
			vkGetImageMemoryRequirements(dev, timg, &tmr);
			VkMemoryAllocateInfo tai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = tmr.size,
						     .memoryTypeIndex = type };
			VkDeviceMemory tmem;
			CHECK(vkAllocateMemory(dev, &tai, NULL, &tmem));
			CHECK(vkBindImageMemory(dev, timg, tmem, 0));
			VkSubresourceLayout tl;
			vkGetImageSubresourceLayout(dev, timg, &isr, &tl);
			if (!upload) {
				uint8_t *tm;
				CHECK(vkMapMemory(dev, tmem, 0, VK_WHOLE_SIZE, 0, (void **)&tm));
				for (unsigned y = 0; y < 16; y++)
					for (unsigned x = 0; x < 16; x++)
						tfmt_texel(tf, tm + tl.offset + y * tl.rowPitch + x * tf->bpp, x, y, texp[y][x]);
				printf("texture %s: row pitch %llu\n", tf->name, (unsigned long long)tl.rowPitch);
			} else {
				VkBufferCreateInfo sbi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * 24 * 16 * 4,
							   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
				VkBuffer bs[2];
				uint32_t *ms[2];
				for (int k = 0; k < 2; k++) {
					CHECK(vkCreateBuffer(dev, &sbi, NULL, &bs[k]));
					VkMemoryRequirements smr;
					vkGetBufferMemoryRequirements(dev, bs[k], &smr);
					VkMemoryAllocateInfo sai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
								     .allocationSize = smr.size, .memoryTypeIndex = type };
					VkDeviceMemory smem;
					CHECK(vkAllocateMemory(dev, &sai, NULL, &smem));
					CHECK(vkBindBufferMemory(dev, bs[k], smem, 0));
					CHECK(vkMapMemory(dev, smem, 0, VK_WHOLE_SIZE, 0, (void **)&ms[k]));
					memset(ms[k], 0x5a, 2 * 24 * 16 * 4);
				}
				stage = bs[0]; rb = bs[1]; stm = ms[0]; rbm = ms[1];
				for (unsigned y = 0; y < 16; y++)
					for (unsigned x = 0; x < 16; x++)
						stm[y * 24 + x] = 0xff800000 | (16 * y) << 8 | 16 * x,
						stm[24 * 16 + y * 24 + x] = 0xff800000 | (16 * x) << 8 | 16 * y; /* layer 1: R, G swapped */
			}
			VkImageViewCreateInfo tvi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = timg,
						      .viewType = tarr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, .format = ti.format,
						      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, tarr ? 2u : 1u } };
			VkImageView tview;
			CHECK(vkCreateImageView(dev, &tvi, NULL, &tview));
			VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
						    .minFilter = VK_FILTER_NEAREST, .addressModeU = wmode, .addressModeV = wmode,
						    .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
						    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0 };
			VkSampler smp;
			CHECK(vkCreateSampler(dev, &sci, NULL, &smp));
			VkDescriptorSetLayoutBinding lb = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT };
			VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
								.bindingCount = 1, .pBindings = &lb };
			CHECK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
			VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
			VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
							   .poolSizeCount = 1, .pPoolSizes = &dps };
			VkDescriptorPool dp;
			CHECK(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
			VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
							    .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
			CHECK(vkAllocateDescriptorSets(dev, &dai, &ds));
			VkDescriptorImageInfo dii = { smp, tview, VK_IMAGE_LAYOUT_GENERAL };
			VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
						   .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
						   .pImageInfo = &dii };
			vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
		}
		if (xubo || fubo) {	/* the uniform buffer: { scale 0.5 0.5, offset 0.25 0 } / the colour */
			static const float uv4x[4] = { 0.5f, 0.5f, 0.25f, 0 }, uv4f[4] = { 0.2f, 0.4f, 0.6f, 0.8f };
			const float *uv4 = fubo ? uv4f : uv4x;
			const uint32_t cn = getenv("G4PVK_N") ? (uint32_t)atoi(getenv("G4PVK_N")) : 128; /* VL=12: the copy's N */
			/* G4PVK_UBOSZ=bytes (TRI=F): a uniform buffer of that size, word i = 0x1000 + i, bound whole (limit probes) */
			const unsigned ubosz = getenv("G4PVK_UBOSZ") ? (unsigned)atoi(getenv("G4PVK_UBOSZ")) : 0;
			const VkDeviceSize ssz = xss && getenv("G4PVK_VL") && atoi(getenv("G4PVK_VL")) == 12 ? 512 + 16ull * cn * cn
						 : ubosz > 512 ? ubosz : 512;
			VkBufferCreateInfo ubi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = ssz,
						   .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
			VkBuffer ub;
			CHECK(vkCreateBuffer(dev, &ubi, NULL, &ub));
			VkMemoryRequirements umr;
			vkGetBufferMemoryRequirements(dev, ub, &umr);
			VkMemoryAllocateInfo uai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = umr.size,
						     .memoryTypeIndex = type };
			VkDeviceMemory um;
			CHECK(vkAllocateMemory(dev, &uai, NULL, &um));
			CHECK(vkBindBufferMemory(dev, ub, um, 0));
			void *up;
			CHECK(vkMapMemory(dev, um, 0, VK_WHOLE_SIZE, 0, &up));
			/* G4PVK_DYN: a dynamic uniform buffer, the data at a dynamic offset of 256 (Zink's uniform path) */
			const int dyn = getenv("G4PVK_DYN") != NULL;
			const VkDescriptorType ut = xss ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : dyn ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			if (xss) {
				memset(up, 0x5a, ssz);
				xss_map = up;
				if (ssz > 512) { /* VL=12: N, the source pattern, the destination cleared */
					uint32_t *w = up;
					w[125] = cn;
					for (uint32_t i = 0; i < 2 * cn * cn; i++) {
						w[128 + i] = 0x10000000u + i;
						w[128 + 2 * cn * cn + i] = 0;
					}
				}
			} else if (ubosz) {
				for (unsigned i = 0; i < ubosz / 4; i++)
					((uint32_t *)((char *)up + (dyn ? 256 : 0)))[i] = 0x1000 + i;
			} else
				memcpy((char *)up + (dyn ? 256 : 0), uv4, 16);
			VkDescriptorSetLayoutBinding lb = { 0, ut, 1, fubo ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT };
			VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
								.bindingCount = 1, .pBindings = &lb };
			CHECK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
			VkDescriptorPoolSize dps = { ut, 1 };
			VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
							   .poolSizeCount = 1, .pPoolSizes = &dps };
			VkDescriptorPool dp;
			CHECK(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
			VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
							    .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
			CHECK(vkAllocateDescriptorSets(dev, &dai, &ds));
			VkDescriptorBufferInfo dbi = { ub, 0, xss ? ssz : ubosz ? ubosz : 16 };
			VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
						   .descriptorCount = 1, .descriptorType = ut,
						   .pBufferInfo = &dbi };
			vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
		}
		const int pc144 = xss && getenv("G4PVK_PC144");
		const VkPushConstantRange pcr144 = { VK_SHADER_STAGE_VERTEX_BIT, 0, 152 };
		VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
						   .pushConstantRangeCount = (xform && !xubo) || (pc144 && !getenv("G4PVK_NORANGE")),
						   .pPushConstantRanges = pc144 ? &pcr144 : &pcr,
						   .setLayoutCount = textured || xubo || fubo, .pSetLayouts = &dsl };
		VkPipelineLayout pl;
		CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
		VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
			.pStages = stages, .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
			.pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl,
			.pDepthStencilState = depth ? &dss : NULL,
			.renderPass = rp };
		VkPipeline pipe;
		CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));
		printf("pipeline created\n");
		/*
		 * G4PVK_ZMASK0=1 (TRI=7, 9.69): the green triangle drawn first with colour writes off (a depth-only draw,
		 * GLES3 fragment_ops.depth_stencil's base-depth cells): red and blue must then be hidden where it wrote
		 */
		const int zmask0 = depth && getenv("G4PVK_ZMASK0") != NULL;
		VkPipeline pipe0 = VK_NULL_HANDLE;
		if (zmask0) {
			VkPipelineColorBlendAttachmentState cb0 = { .colorWriteMask = 0 };
			VkPipelineColorBlendStateCreateInfo cbs0 = cbs;
			cbs0.pAttachments = &cb0;
			VkGraphicsPipelineCreateInfo gpi0 = gpi;
			gpi0.pColorBlendState = &cbs0;
			CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi0, NULL, &pipe0));
		}
		memset(map, 0x5a, mr.size);
		CHECK(vkResetCommandBuffer(cb, 0));
		CHECK(vkBeginCommandBuffer(cb, &cbi));
		if (upload) {
			VkBufferImageCopy bic = { .bufferRowLength = 24, .bufferImageHeight = 16,
						  .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, tarr ? 2u : 1u },
						  .imageExtent = { 16, 16, 1 } };
			vkCmdCopyBufferToImage(cb, stage, timg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
			VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
					       .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT };
			vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
					     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
			/* TRI=A: both layers, layer 1 at texel 256 (G4PVK_BACK1=1: layer 1 alone, its own copy) */
			VkBufferImageCopy back = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, tarr ? 2u : 1u },
						   .imageExtent = { 16, 16, 1 } };
			if (tarr && getenv("G4PVK_BACK1")) {
				back.imageSubresource.baseArrayLayer = 1;
				back.imageSubresource.layerCount = 1;
				back.bufferOffset = 256 * 4;
			}
			vkCmdCopyImageToBuffer(cb, timg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &back);
		}
		/*
		 * G4PVK_SEC=1 (9.69): the draw recorded in a secondary command buffer that binds the descriptor set itself
		 * (Vulkan binding_model.shader_access.secondary_cmd_buf hung the TA); SEC=2: the set bound in the primary
		 */
		const int sec = getenv("G4PVK_SEC") ? atoi(getenv("G4PVK_SEC")) : 0;
		VkCommandBuffer rc = cb;
		if (sec && !(depth && zsplit)) {
			VkCommandBufferAllocateInfo sai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
							    .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY,
							    .commandBufferCount = 1 };
			CHECK(vkAllocateCommandBuffers(dev, &sai, &rc));
			VkCommandBufferInheritanceInfo inh = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
							       .renderPass = rp, .subpass = 0, .framebuffer = fb };
			VkCommandBufferBeginInfo sbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
							 .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
							 .pInheritanceInfo = &inh };
			CHECK(vkBeginCommandBuffer(rc, &sbi));
			vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
			if (sec == 2 && (textured || xubo || fubo))
				vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
		} else {
			vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
		}
		VkCommandBuffer prim = cb;
		cb = rc;
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		VkDeviceSize zero = 0;
		vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zero);
		if (pc144 && !getenv("G4PVK_NORANGE")) { /* G4PVK_NORANGE: no push-constant range in the layout, none written */
			static const uint32_t pv[2] = { 0xcafe0144, 0xbeef0148 };
			vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 144, sizeof(pv), pv);
		}
		if (xform && !xubo) {
			static const float pcv[4] = { 0.5f, 0.5f, 0.25f, 0 };
			vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pcv), pcv);
		}
		if ((textured || xubo || fubo) && sec != 2) {
			const uint32_t doff = 256;
			const int dynb = (xubo || fubo) && getenv("G4PVK_DYN");
			vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, dynb, dynb ? &doff : NULL);
		}
		if (depth && zsplit) {
			vkCmdDraw(cb, 6, 1, 0, 0);
			vkCmdEndRenderPass(cb);
			const VkMemoryBarrier mbz = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
						      .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
						      .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
			vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mbz,
					     0, NULL, 0, NULL);
			VkRenderPassBeginInfo rbi2 = rbi;
			rbi2.renderPass = rp2;
			vkCmdBeginRenderPass(cb, &rbi2, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdDraw(cb, 3, 1, 6, 0);
		} else if (zmask0) {
			vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe0);
			vkCmdDraw(cb, 3, 1, 0, 0);
			vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
			vkCmdDraw(cb, 6, 1, 3, 0);
		} else
			vkCmdDraw(cb, depth ? 9 : textured ? 6 : 3, 1, 0, 0);
		if (cb != prim) {
			CHECK(vkEndCommandBuffer(cb));
			vkCmdExecuteCommands(prim, 1, &cb);
			cb = prim;
		}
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
		if (getenv("G4PVK_HIST")) { /* the most common pixel values */
			static uint32_t hv[64], hn[64];
			unsigned nh = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					uint32_t v = px[y * lay.rowPitch / 4 + x];
					unsigned k = 0;
					while (k < nh && hv[k] != v)
						k++;
					if (k == nh && nh < 64)
						hv[nh++] = v;
					if (k < nh)
						hn[k]++;
				}
			for (unsigned r = 0; r < 6; r++) {
				unsigned bi = 0;
				for (unsigned k = 1; k < nh; k++)
					if (hn[k] > hn[bi])
						bi = k;
				if (!nh || !hn[bi])
					break;
				printf(" %08x x%u", hv[bi], hn[bi]);
				hn[bi] = 0;
			}
			printf("\n");
		}
		if (msstore && msmap) {
			/* texel i of the stored 4x surface: (x, y) of the pixel it belongs to, or . (not this sample) */
			const uint32_t *m = msmap;
			printf("msaa store, sample mask %s:", getenv("G4PVK_SMASK") ? getenv("G4PVK_SMASK") : "0");
			for (unsigned i = 0; i < 64; i++)
				if ((m[i] >> 16 & 0xff) == 0xff)
					printf(" %u:%u,%u", i, m[i] & 0xff, m[i] >> 8 & 0xff);
			printf("\n");
			unsigned first = ~0u, cnt = 0;
			for (unsigned i = 0; i < 64 * 64 * 4; i++)
				if ((m[i] >> 16 & 0xff) == 0xff) {
					cnt++;
					if (first == ~0u)
						first = i;
				}
			printf("msaa store: %u texels written, first at %u\n", cnt, first);
			/* the first written texels: index, pixel (x, y) */
			unsigned shown = 0;
			for (unsigned i = first; first != ~0u && i < 64 * 64 * 4 && shown < 24; i++)
				if ((m[i] >> 16 & 0xff) == 0xff) {
					printf(" %u:%u,%u", i, m[i] & 0xff, m[i] >> 8 & 0xff);
					shown++;
				}
			printf("\n");
		}
		if (nmrt == 4) { /* per target: 10 (t + 1) where drawn, t + 1 elsewhere; the drawn pixels the same in all */
			const float *p0 = (const float *)((const char *)map + lay.offset);
			for (unsigned t = 0; t < 4; t++) {
				const float *pf = (const float *)((const char *)(t ? mapx[t] : map) + lay.offset);
				unsigned dr = 0, cl = 0, same = 0;
				for (unsigned k = 0; k < 64 * 64; k++) {
					const unsigned i = (k / 64) * lay.rowPitch / 4 + k % 64;
					dr += pf[i] == 10.0f * (t + 1);
					cl += pf[i] == (float)(t + 1);
					same += (pf[i] == 10.0f * (t + 1)) == (p0[i] == 10.0f);
				}
				printf("mrt4 triangle target %u: %u drawn, %u clear, %u other, %u agree with target 0\n", t, dr, cl,
				       4096 - dr - cl, same);
			}
		} else if (mrt) { /* G4PVK_MRT=1 with TRI=1: target 1 magenta (ffff00ff) where target 0 is green, blue elsewhere */
			const uint32_t *p2 = (const uint32_t *)((const char *)map2 + lay.offset);
			unsigned mag = 0, blue = 0, same = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					const uint32_t v = p2[y * lay.rowPitch / 4 + x];
					const uint32_t v0 = px[y * lay.rowPitch / 4 + x];
					mag += v == 0xffff00ff;
					blue += v == 0xffff0000;
					same += (v == 0xffff00ff) == (v0 == 0xff00ff00);
				}
			printf("mrt triangle target 1: %u magenta, %u blue, %u other; %u of 4096 agree with target 0\n", mag, blue,
			       4096 - mag - blue, same);
		}
		if (quint || (fubo && rtf)) { /* the centre texel's channels (want 12345678 9abcdef0 0f1e2d3c 4b5a6978) and a corner */
			const unsigned bpp = rtf ? rtf->bpp : 4;
			const uint8_t *cb = (const uint8_t *)px + 36 * lay.rowPitch + 32 * bpp;
			printf("uint: centre bytes");
			for (unsigned k = 0; k < bpp; k++)
				printf(" %02x", cb[k]);
			printf(", corner %08x\n", px[0]);
		}
		if (fubo)
			printf("fs ubo: centre %08x (want ff00ff00)\n", px[36 * lay.rowPitch / 4 + 32]);
		draw_ok = green > 400 && green + bg == 4096;
		if (xform) {
			/* half size (128 px), centred 8 px right of the middle */
			unsigned long sx = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++)
					sx += px[y * lay.rowPitch / 4 + x] == 0xff00ff00 ? x : 0;
			const double cx = green ? (double)sx / green : 0;
			printf("transformed: centre x %.1f (want ~39.5)\n", cx);
			if (xss && vl) {
				/* the expected words: v[16 + vid * 8 + i] (1, 3) or v[16 + vid] (2), vid 0..2 */
				unsigned ok = 0, nw = vl == 2 || vl == 4 || vl == 5 || vl == 10 || vl == 13 ? 3 : vl == 6 ? 48 : 24;
				if (vl == 12) {
					const uint32_t cn = getenv("G4PVK_N") ? (uint32_t)atoi(getenv("G4PVK_N")) : 128;
					unsigned good = 0;
					for (uint32_t i = 0; i < 2 * cn * cn; i++)
						good += xss_map[128 + 2 * cn * cn + i] == 0x10000000u + i;
					printf("vertex copy %u x %u: %u/%u words right\n", cn, cn, good, 2 * cn * cn);
					nw = 0;
				}
				if (vl == 11) {
					for (unsigned j = 0; j < 3; j++)
						ok += xss_map[16 + j] == 0x5a5a5a5au * (0x5au + j + 1);
					nw = 0;
				}
				if (vl == 10) {
					uint32_t t = 0;
					for (uint32_t i = 0; i < 91; i++)
						t += (0x5a5a5a5au >> (i & 7)) & 0xff;
					for (unsigned j = 0; j < 3; j++)
						ok += xss_map[16 + j] == j + t;
					nw = 0;
				}
				if (vl == 8 || vl == 9) { /* 8: v[16 + k] written by some vertex (0x3000 + k + 0x5a5a5a5a * vid); 9: untouched */
					for (unsigned k = 0; k < 48; k++) {
						const uint32_t x = xss_map[16 + k];
						ok += vl == 9 ? x == 0x5a5a5a5au
							      : (x == 0x3000u + k || x == 0x3000u + k + 0x5a5a5a5au || x == 0x3000u + k + 2u * 0x5a5a5a5au);
					}
					printf("vertex long branch %d: after-branch v[12..14] %08x %08x %08x (want 00004000 00004001 00004002)\n", vl,
					       xss_map[12], xss_map[13], xss_map[14]);
					nw = 0;
				}
				if (vl == 6 || vl == 7) { /* the last i < 91 (7: the last x, any y) with i % 16 == k: v[64 + (i & 31)] + i */
					for (unsigned j = 0; j < 48; j++) {
						uint32_t last = 0;
						for (uint32_t i = 0; i < 91; i++)
							if ((i & 15) == j % 16)
								last = i;
						ok += xss_map[16 + j] == 0x5a5a5a5au + last;
					}
					nw = 0;
				}
				for (unsigned j = 0; j < nw; j++) {
					const uint32_t i = j % 8, vid = vl == 2 || vl >= 4 ? j : j / 8;
					const uint32_t n = vl == 4 ? 0x5au + 1 : vl == 13 ? 0xa5a5au + 1 : 0x5a5au + 1;
					const uint32_t want = vl == 1 ? 0x2000u + i : vl == 2 ? 0x5a5a5a5au + vid
							      : vl >= 4 ? vid + n * 0x5a5a5a5au : 0x5a5a5a5au + i;
					ok += xss_map[16 + j] == want;
				}
				printf("vertex loop %d: %u/%u words right (v[16..19] %08x %08x %08x %08x)\n", vl, ok, vl == 10 || vl == 11 ? 3 : vl >= 6 ? 48 : nw, xss_map[16],
				       xss_map[17], xss_map[18], xss_map[19]);
			}
			if (xss)
				printf("vertex stores: %08x %08x %08x %08x %08x (want 00001000 00001001 00001002 5a5a5a5a / cafe0144 beef0148)\n",
				       xss_map[0], xss_map[1], xss_map[2], xss_map[3], xss_map[4]);
			draw_ok = green > 100 && green < 160 && green + bg == 4096 && cx > 37 && cx < 42;
		}
		if (textured) {
			/* pixel (x, y) = texel (x / 4, y / 4); the target is RGBA8 (R in the low byte) */
			unsigned ok = 0, shown = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					const uint32_t v = px[y * lay.rowPitch / 4 + x];
					uint32_t e = tarr && !tarr0 ? 0xff800000 | 16 * (x / 4) << 8 | 16 * (y / 4) /* layer 1 */
								    : 0xff800000 | (texcol ? 8 : 16) * (y / 4) << 8 | 16 * (x / 4);
					int tol = texcol ? 1 : 0;
					if (wrap) {	/* texel coordinate (x + 0.5) / 2 - 8 per axis, wrapped */
						int c[2] = { (int)floorf((x + 0.5f) / 2 - 8), (int)floorf((y + 0.5f) / 2 - 8) }, out = 0;
						for (int k = 0; k < 2; k++) {
							if (wmode == VK_SAMPLER_ADDRESS_MODE_REPEAT)
								c[k] = (c[k] % 16 + 16) % 16;
							else if (wmode == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT) {
								const int m = (c[k] % 32 + 32) % 32;
								c[k] = m < 16 ? m : 31 - m;
							} else if (c[k] < 0 || c[k] > 15) {
								out |= wmode == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
								c[k] = c[k] < 0 ? 0 : 15;
							}
						}
						e = out ? 0 : tarr && !tarr0 ? 0xff800000 | (16 * c[0]) << 8 | 16 * c[1]
							      : 0xff800000 | (16 * c[1]) << 8 | 16 * c[0];
					} else if (!upload && !texcol && tf != &tfmts[0]) {
						const float *t = texp[y / 4][x / 4];
						e = 0;
						for (int k = 0; k < 4; k++)
							e |= (uint32_t)(t[k] * 255 + 0.5f) << (8 * k);
						tol = 2;
					}
					int good = 1;
					for (int b = 0; b < 32; b += 8) {
						const int dd = (int)((v >> b) & 0xff) - (int)((e >> b) & 0xff);
						good &= dd >= -tol && dd <= tol;
					}
					ok += good;
					if (v != e && shown++ < 4)
						printf("  (%u,%u) = %08x want %08x\n", x, y, v, e);
				}
			printf("textured: %u/4096 exact\n", ok);
			draw_ok = ok == 4096;
			if (upload) {
				unsigned rok = 0;
				for (unsigned i = 0; i < 256; i++)
					rok += rbm[i] == (0xff800000 | (16 * (i / 16)) << 8 | 16 * (i % 16));
				printf("readback (vkCmdCopyImageToBuffer): %u/256 exact\n", rok);
				if (tarr) {
					unsigned r1 = 0;
					for (unsigned i = 0; i < 256; i++)
						r1 += rbm[256 + i] == (0xff800000 | (16 * (i % 16)) << 8 | 16 * (i / 16));
					printf("readback layer 1: %u/256 exact (first %08x)\n", r1, rbm[256]);
				}
				draw_ok &= rok == 256;
			}
		}
		if (depth) {
			unsigned r = 0, g = 0, b = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					const uint32_t v = px[y * lay.rowPitch / 4 + x];
					r += v == 0xff0000ff;
					g += v == 0xff00ff00;
					b += (v & 0xffffff) == 0xff0000;
				}
			const uint32_t mid = px[32 * lay.rowPitch / 4 + 32], ring = px[40 * lay.rowPitch / 4 + 32];
			printf("depth: %u red, %u green, %u blue; centre %08x, (32,40) %08x\n", r, g, b, mid, ring);
			if (getenv("G4PVK_VP")) /* the viewport's pixels: G green, R red, B blue, . other */
				for (int y = vpy; y < vpy + vph; y++) {
					for (int x = vpx; x < vpx + vpw; x++) {
						const uint32_t v = px[y * lay.rowPitch / 4 + x];
						putchar(v == 0xff00ff00 ? 'G' : v == 0xff0000ff ? 'R' : (v & 0xffffff) == 0xff0000 ? 'B' : '.');
					}
					putchar('\n');
				}
			draw_ok = b == 0 && r > 20 && mid == 0xff0000ff && ring == 0xff00ff00;
		} else if (floop) {
			/* every drawn pixel: g = 0.1 x int(b x 8) (b read back in 8 bits: either neighbour count accepted) */
			unsigned drawn = 0, bad = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					const uint32_t v = px[y * lay.rowPitch / 4 + x];
					if (v == px[0])
						continue;
					drawn++;
					const float b = ((v >> 16) & 0xff) / 255.0f, g = ((v >> 8) & 0xff) / 255.0f;
					int ok = 0;
					for (int d = -1; d <= 1; d++) {
						int nn = (int)((b + d / 255.0f) * 8.0f);
						if (nn < 0)
							nn = 0;
						float e = 0.1f * nn;
						ok |= (e > 1 ? 1 : e) - g < 0.012f && g - (e > 1 ? 1 : e) < 0.012f;
					}
					if (!ok && bad++ < 4)
						printf("pixel (%u,%u) %08x: g %.3f for b %.3f\n", x, y, v, g, b);
				}
			draw_ok = drawn > 400 && !bad;
			printf("fragment loop: %u drawn, %u wrong: %s\n", drawn, bad, draw_ok ? "ok" : "WRONG");
		} else if (disc) {
			/* every pixel: R < 0.3 (77) must be the clear colour, others drawn */
			unsigned kept = 0, bad = 0;
			for (unsigned y = 0; y < 64; y++)
				for (unsigned x = 0; x < 64; x++) {
					const uint32_t v = px[y * lay.rowPitch / 4 + x];
					const unsigned r = v & 0xff, a = v >> 24;
					if (v == px[0])
						continue;
					kept++;
					bad += r < 75 || a == 0;
				}
			draw_ok = kept > 100 && !bad;
			printf("discard: %u drawn, %u drawn with r < 0.3: %s\n", kept, bad, draw_ok ? "ok" : "WRONG");
		} else if (fsif) {
			/* red corner: R kept, G = 0; green / blue corners: R = 255 */
			static const unsigned at[3][2] = { { 18, 17 }, { 46, 17 }, { 32, 45 } };
			draw_ok = 1;
			for (unsigned k = 0; k < 3; k++) {
				const uint32_t v = px[at[k][1] * lay.rowPitch / 4 + at[k][0]];
				const unsigned r = v & 0xff, g = (v >> 8) & 0xff;
				printf("corner %u (%u,%u): %08x\n", k, at[k][0], at[k][1], v);
				draw_ok &= k == 0 ? (r > 160 && g == 0) : r == 255;
			}
			printf("fragment if: %s\n", draw_ok ? "ok" : "WRONG");
		} else if (colour) {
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
