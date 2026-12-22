// SPDX-License-Identifier: MIT
/*
 * g4pvkfs - do fragment-shader stores land? A 64 x 64 full-screen triangle whose fragment shader writes
 * 0x1000 + (y * 64 + x) to a storage buffer (fss.frag) or, with G4PVKFS_IMAGE=1, to an R32UI storage image
 * (fsi.frag), with an RGBA8 colour attachment or, with G4PVKFS_NOATT=1, with none (an attachment-less render pass,
 * as CTS binding_model.descriptorset_random *.frag and pipeline framebuffer_attachment.no_attachments). Prints how
 * many of the 4096 words are right. G4PVKFS_NEST=12|16|24|32: the buffer store at the end of that many nested
 * pixel-dependent if / else levels (fsnestD.frag, tools/vk/gen-fsnest.py): the fragment if nesting limit.
 *   VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk ./g4pvkfs
 * Build: tools/vk/build-fs.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "fss_frag.h"
#include "fsi_frag.h"
#include "fst_vert.h"
#include "fsnest12_frag.h"
#include "fsnest16_frag.h"
#include "fsnest24_frag.h"
#include "fsnest32_frag.h"

#define N 64
#define CHECK(x)                                                                \
	do {                                                                    \
		VkResult r_ = (x);                                              \
		if (r_ != VK_SUCCESS) {                                         \
			fprintf(stderr, "%s:%d: %s = %d\n", __FILE__, __LINE__, #x, r_); \
			exit(1);                                                \
		}                                                               \
	} while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
			return i;
	fprintf(stderr, "no memory type\n");
	exit(1);
}

static VkDeviceMemory bind_mem(VkMemoryRequirements mr, VkMemoryPropertyFlags want)
{
	VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, want) };
	VkDeviceMemory m;
	CHECK(vkAllocateMemory(dev, &ai, NULL, &m));
	return m;
}

static VkShaderModule module(const uint32_t *code, size_t size)
{
	VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, size, code };
	VkShaderModule m;
	CHECK(vkCreateShaderModule(dev, &ci, NULL, &m));
	return m;
}

int main(void)
{
	const int image = getenv("G4PVKFS_IMAGE") != NULL, noatt = getenv("G4PVKFS_NOATT") != NULL;
	const int nest = getenv("G4PVKFS_NEST") ? atoi(getenv("G4PVKFS_NEST")) : 0;
	VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "g4pvkfs", 1, NULL, 0, VK_API_VERSION_1_1 };
	VkInstance inst;
	ici.pApplicationInfo = &app;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 1;
	VkPhysicalDevice pd;
	vkEnumeratePhysicalDevices(inst, &n, &pd);
	if (!n) {
		fprintf(stderr, "no device\n");
		return 1;
	}
	vkGetPhysicalDeviceMemoryProperties(pd, &mp);
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio };
	VkPhysicalDeviceFeatures feat = { .fragmentStoresAndAtomics = VK_TRUE };
	VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 0, NULL, &feat };
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);

	/* the result: the storage buffer itself, or the image's copy */
	const VkDeviceSize bsz = N * N * 4;
	VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, bsz,
				   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buf;
	CHECK(vkCreateBuffer(dev, &bci, NULL, &buf));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	VkDeviceMemory bmem = bind_mem(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(vkBindBufferMemory(dev, buf, bmem, 0));
	uint32_t *map;
	CHECK(vkMapMemory(dev, bmem, 0, bsz, 0, (void **)&map));
	memset(map, 0xff, bsz);

	VkImage simg = VK_NULL_HANDLE, cimg = VK_NULL_HANDLE;
	VkImageView sview = VK_NULL_HANDLE, cview = VK_NULL_HANDLE;
	if (image) {
		VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R32_UINT,
					 { N, N, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
					 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT };
		CHECK(vkCreateImage(dev, &ii, NULL, &simg));
		vkGetImageMemoryRequirements(dev, simg, &mr);
		CHECK(vkBindImageMemory(dev, simg, bind_mem(mr, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
		VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, simg, VK_IMAGE_VIEW_TYPE_2D,
					     VK_FORMAT_R32_UINT, { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &vi, NULL, &sview));
	}
	if (!noatt) {
		VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM,
					 { N, N, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
					 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT };
		CHECK(vkCreateImage(dev, &ii, NULL, &cimg));
		vkGetImageMemoryRequirements(dev, cimg, &mr);
		CHECK(vkBindImageMemory(dev, cimg, bind_mem(mr, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
		VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, cimg, VK_IMAGE_VIEW_TYPE_2D,
					     VK_FORMAT_R8G8B8A8_UNORM, { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
		CHECK(vkCreateImageView(dev, &vi, NULL, &cview));
	}

	VkAttachmentDescription ad = { 0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
				       VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				       VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
				       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sd = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, noatt ? 0 : 1, noatt ? NULL : &ar };
	VkRenderPassCreateInfo rpci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, noatt ? 0 : 1, &ad, 1, &sd };
	VkRenderPass rp;
	CHECK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
	VkFramebufferCreateInfo fci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, noatt ? 0 : 1, &cview, N, N, 1 };
	VkFramebuffer fb;
	CHECK(vkCreateFramebuffer(dev, &fci, NULL, &fb));

	VkDescriptorSetLayoutBinding lb = { image ? 1 : 0, image ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
					    1, VK_SHADER_STAGE_FRAGMENT_BIT };
	VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &lb };
	VkDescriptorSetLayout dsl;
	CHECK(vkCreateDescriptorSetLayout(dev, &lci, NULL, &dsl));
	VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
	VkPipelineLayout pl;
	CHECK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));
	VkDescriptorPoolSize ps = { lb.descriptorType, 1 };
	VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
	VkDescriptorPool dp;
	CHECK(vkCreateDescriptorPool(dev, &dpci, NULL, &dp));
	VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
	VkDescriptorSet ds;
	CHECK(vkAllocateDescriptorSets(dev, &dsai, &ds));
	VkDescriptorBufferInfo dbi = { buf, 0, bsz };
	VkDescriptorImageInfo dii = { VK_NULL_HANDLE, sview, VK_IMAGE_LAYOUT_GENERAL };
	VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, lb.binding, 0, 1, lb.descriptorType,
				   image ? &dii : NULL, image ? NULL : &dbi };
	vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);

	VkPipelineShaderStageCreateInfo st[2] = {
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT,
		  module(fst_vert_spv, sizeof(fst_vert_spv)), "main" },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
		  nest == 12   ? module(fsnest12_frag_spv, sizeof(fsnest12_frag_spv))
		  : nest == 16 ? module(fsnest16_frag_spv, sizeof(fsnest16_frag_spv))
		  : nest == 24 ? module(fsnest24_frag_spv, sizeof(fsnest24_frag_spv))
		  : nest == 32 ? module(fsnest32_frag_spv, sizeof(fsnest32_frag_spv))
		  : image      ? module(fsi_frag_spv, sizeof(fsi_frag_spv))
			       : module(fss_frag_spv, sizeof(fss_frag_spv)),
		  "main" },
	};
	VkPipelineVertexInputStateCreateInfo vis = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ias = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
						       VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
	VkViewport vp = { 0, 0, N, N, 0, 1 };
	VkRect2D sc = { { 0, 0 }, { N, N } };
	VkPipelineViewportStateCreateInfo vps = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, &vp, 1, &sc };
	VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.lineWidth = 1;
	VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0,
						    VK_SAMPLE_COUNT_1_BIT };
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cbs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, 0,
						    VK_LOGIC_OP_COPY, noatt ? 0 : 1, &cba };
	VkGraphicsPipelineCreateInfo gpci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, NULL, 0, 2, st, &vis, &ias, NULL,
					      &vps, &rs, &ms, NULL, &cbs, NULL, pl, rp, 0 };
	VkPipeline pipe;
	CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

	VkCommandPoolCreateInfo cpci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, 0 };
	VkCommandPool cp;
	CHECK(vkCreateCommandPool(dev, &cpci, NULL, &cp));
	VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, cp,
					     VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
	VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &cbbi));
	VkImageSubresourceRange rng = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	if (image) {
		/* the image to GENERAL, filled with 0xffffffff like the buffer */
		VkImageMemoryBarrier ib = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
					    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED,
					    VK_QUEUE_FAMILY_IGNORED, simg, rng };
		vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
				     1, &ib);
		VkClearColorValue cc = { .uint32 = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu } };
		vkCmdClearColorImage(cb, simg, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &rng);
		ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		ib.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		ib.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0,
				     NULL, 1, &ib);
	}
	VkClearValue cv = { .color = { { 0, 0, 0, 1 } } };
	VkRenderPassBeginInfo rpbi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, sc, noatt ? 0 : 1, &cv };
	vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
	vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
	vkCmdDraw(cb, 3, 1, 0, 0);
	vkCmdEndRenderPass(cb);
	if (image) {
		VkImageMemoryBarrier ib = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT,
					    VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
					    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, simg, rng };
		vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
				     NULL, 1, &ib);
		VkBufferImageCopy bic = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { N, N, 1 } };
		vkCmdCopyImageToBuffer(cb, simg, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &bic);
	}
	VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
			       VK_ACCESS_HOST_READ_BIT };
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
	CHECK(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb };
	CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(q));

	unsigned good = 0, untouched = 0;
	for (unsigned i = 0; i < N * N; i++) {
		good += map[i] == 0x1000u + i;
		untouched += map[i] == 0xffffffffu;
	}
	printf("fragment %s store, %s: %u / %u right, %u untouched (v[0] %08x v[65] %08x v[4095] %08x)\n",
	       image ? "image" : "buffer", noatt ? "no attachment" : "colour attachment", good, N * N, untouched, map[0],
	       map[65], map[N * N - 1]);
	for (unsigned i = 0, shown = 0; i < N * N && shown < 12; i++)
		if (map[i] != 0x1000u + i)
			printf("  wrong: v[%u] (x %u y %u) = %08x\n", i, i % N, i / N, map[i]), shown++;
	return good == N * N ? 0 : 1;
}
