// SPDX-License-Identifier: MIT
/*
 * g4pvkcomp - a Vulkan compute check for the Mesa pvr driver on the A8, checked against the CPU (outputs start as
 * 0x5a5a5a5a). g4pvkcomp [GROUPS [TG]]: TG == 0 (default): o[i] = i * 3 + 1 over GROUPS (default 4) groups of 64;
 * TG > 0: o[i] = (a[i] + k) ^ 0x5555aaaa, two buffers, k a push constant, the workgroup size TG a specialization
 * constant.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>
#include <time.h>
#include "comp_comp.h"
#include "mul2_comp.h"
#include "unorm_comp.h"
#include "map_comp.h"
#include "minmax_comp.h"
#include "sel_comp.h"
#include "mul_comp.h"
#include "div_comp.h"
#include "probe_comp.h"
#include "lst_comp.h"
#include "lst2_comp.h"
#include "branch_comp.h"
#include "loop_comp.h"
#include "nest_comp.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { printf("%s -> %d\n", #x, _r); return 1; } } while (0)

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const uint32_t groups = argc > 1 ? atoi(argv[1]) : 4, tg = argc > 2 ? atoi(argv[2]) : 0;
	const uint32_t n = groups * (tg ? tg : 64), k = 0x1234;
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "g4pvkcomp",
				  .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t np = 1;
	VkPhysicalDevice pd;
	CHECK(vkEnumeratePhysicalDevices(inst, &np, &pd));
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(pd, &mp);
	float prio = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
					.pQueuePriorities = &prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci };
	VkDevice dev;
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);

	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4 * n,
				   .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
	VkBuffer buf, abuf;
	CHECK(vkCreateBuffer(dev, &bci, NULL, &buf));
	CHECK(vkCreateBuffer(dev, &bci, NULL, &abuf));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, buf, &mr);
	uint32_t type = 0;
	while (type < mp.memoryTypeCount && !((mr.memoryTypeBits >> type) & 1 &&
					     (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
		type++;
	VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
				     .memoryTypeIndex = type };
	VkDeviceMemory mem, amem;
	CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
	CHECK(vkAllocateMemory(dev, &mai, NULL, &amem));
	CHECK(vkBindBufferMemory(dev, buf, mem, 0));
	CHECK(vkBindBufferMemory(dev, abuf, amem, 0));
	uint32_t *map, *amap;
	CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)&map));
	CHECK(vkMapMemory(dev, amem, 0, VK_WHOLE_SIZE, 0, (void **)&amap));
	memset(map, 0x5a, 4 * n);
	for (uint32_t i = 0; i < n; i++)
		amap[i] = 0x10000 * i + 7;

	VkDescriptorSetLayoutBinding b[2] = {
		{ .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
		  .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
		{ .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
		  .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT } };
	VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
					       .bindingCount = tg ? 2 : 1, .pBindings = b };
	VkDescriptorSetLayout dsl;
	CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl));
	VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
					   .pSetLayouts = &dsl, .pushConstantRangeCount = tg ? 1 : 0,
					   .pPushConstantRanges = &pcr };
	VkPipelineLayout pl;
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
					 .codeSize = getenv("LST2") ? sizeof(lst2_comp_spv) : getenv("LST") ? sizeof(lst_comp_spv) : getenv("PROBE") ? sizeof(probe_comp_spv) : getenv("DIV") ? sizeof(div_comp_spv) : getenv("UNORM") ? sizeof(unorm_comp_spv) : getenv("MUL2") ? sizeof(mul2_comp_spv) : getenv("MUL") ? sizeof(mul_comp_spv) : getenv("NEST") ? sizeof(nest_comp_spv) : getenv("LOOP") ? sizeof(loop_comp_spv) : getenv("BRANCH") ? sizeof(branch_comp_spv) : getenv("SEL") ? sizeof(sel_comp_spv) : getenv("MINMAX") ? sizeof(minmax_comp_spv) :
						     tg ? sizeof(map_comp_spv) : sizeof(comp_comp_spv),
					 .pCode = getenv("LST2") ? lst2_comp_spv : getenv("LST") ? lst_comp_spv : getenv("PROBE") ? probe_comp_spv : getenv("DIV") ? div_comp_spv : getenv("UNORM") ? unorm_comp_spv : getenv("MUL2") ? mul2_comp_spv : getenv("MUL") ? mul_comp_spv : getenv("NEST") ? nest_comp_spv : getenv("LOOP") ? loop_comp_spv : getenv("BRANCH") ? branch_comp_spv : getenv("SEL") ? sel_comp_spv : getenv("MINMAX") ? minmax_comp_spv :
						  tg ? map_comp_spv : comp_comp_spv };
	/* SPV=file: the shader from a SPIR-V file (bisecting variants without a rebuild); the check is then LST2's */
	static uint32_t spv_file[1 << 20]; /* 4 MiB: big-loop probes (2026-12-04) */
	size_t spv_size = 0;
	if (getenv("SPV")) {
		FILE *f = fopen(getenv("SPV"), "rb");
		if (!f) {
			perror(getenv("SPV"));
			return 1;
		}
		spv_size = fread(spv_file, 1, sizeof(spv_file), f);
		fclose(f);
		smi.codeSize = spv_size;
		smi.pCode = spv_file;
	}
	VkShaderModule sm;
	CHECK(vkCreateShaderModule(dev, &smi, NULL, &sm));
	VkSpecializationMapEntry sme = { 0, 0, 4 };
	VkSpecializationInfo spi = { 1, &sme, 4, &tg };
	VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
			   .module = sm, .pName = "main", .pSpecializationInfo = tg ? &spi : NULL }, .layout = pl };
	VkPipeline pipe;
	CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
	printf("compute pipeline created\n");

	VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
	VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
					   .poolSizeCount = 1, .pPoolSizes = &ps };
	VkDescriptorPool dp;
	CHECK(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
	VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp,
					    .descriptorSetCount = 1, .pSetLayouts = &dsl };
	VkDescriptorSet ds;
	CHECK(vkAllocateDescriptorSets(dev, &dai, &ds));
	VkDescriptorBufferInfo dbi[2] = { { tg ? abuf : buf, 0, VK_WHOLE_SIZE }, { buf, 0, VK_WHOLE_SIZE } };
	VkWriteDescriptorSet wds = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
				     .descriptorCount = tg ? 2 : 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				     .pBufferInfo = dbi };
	vkUpdateDescriptorSets(dev, 1, &wds, 0, NULL);

	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool cp;
	CHECK(vkCreateCommandPool(dev, &cpci, NULL, &cp));
	VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp,
					     .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
	VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &cbbi));
	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
	vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
	if (tg)
		vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &k);
	vkCmdDispatch(cb, getenv("DISPATCH") ? atoi(getenv("DISPATCH")) : groups, getenv("DISPATCHY") ? atoi(getenv("DISPATCHY")) : 1,
		      getenv("DISPATCHZ") ? atoi(getenv("DISPATCHZ")) : 1);
	CHECK(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
	/* REPS=n (throughput probe, tools/limits/flops-*): submit the dispatch n times, print the wall time per dispatch */
	const int reps = getenv("REPS") ? atoi(getenv("REPS")) : 1;
	struct timespec t0, t1;
	double best = 1e30, total = 0;
	for (int r = 0; r < reps; r++) {
		clock_gettime(CLOCK_MONOTONIC, &t0);
		CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
		CHECK(vkQueueWaitIdle(q));
		clock_gettime(CLOCK_MONOTONIC, &t1);
		const double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
		best = ms < best ? ms : best;
		total += ms;
	}
	if (getenv("REPS"))
		printf("time: best %.3f ms, mean %.3f ms over %d dispatches\n", best, total / reps, reps);
	if (getenv("PROBE")) { /* 9.69: the pieces of nir_lower_idiv's udiv, slot by slot, against the CPU */
		unsigned bad[8] = { 0 };
		for (uint32_t i = 0; i < n / 8; i++) {
			const uint32_t d = i + 1, v = amap[i];
			float fd = (float)d, r = 1.0f / fd;
			uint32_t w[8];
			memcpy(&w[0], &fd, 4);
			memcpy(&w[1], &r, 4);
			w[2] = (uint32_t)((float)v * 0.5f);
			w[3] = (uint32_t)-(int32_t)d;
			w[4] = v - d;
			w[5] = v >= d * 0x10000u ? 1 : 2;
			w[6] = v * d;
			w[7] = (v + d) / 3u;
			for (unsigned j = 0; j < 8; j++) {
				const int near = j == 1 && (int32_t)(map[8 * i + j] - w[j]) >= -2 && (int32_t)(map[8 * i + j] - w[j]) <= 2;
				if (map[8 * i + j] != w[j] && !near) {
					if (!bad[j])
						printf("slot %u: i %u got %#x want %#x\n", j, i, map[8 * i + j], w[j]);
					bad[j]++;
				}
			}
		}
		for (unsigned j = 0; j < 8; j++)
			printf("slot %u: %u/%u wrong\n", j, bad[j], n / 8);
		return 0;
	}
	if (getenv("DUMP")) { /* the first DUMP words of the output */
		for (int i = 0; i < atoi(getenv("DUMP")); i++)
			printf("%08x%c", map[i], (i & 7) == 7 ? '\n' : ' ');
		printf("\n");
		return 0;
	}
	unsigned ok = 0, first_bad = n, bad_shown = 0;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t want = tg ? ((amap[i] + k) ^ 0x5555aaaau) : i * 3 + 1;
		if (getenv("MINMAX")) {
			int32_t sv = (int32_t)amap[i] - 0x200000;
			sv = sv < -5 ? -5 : sv > 0x10000 ? 0x10000 : sv;
			uint32_t m = amap[i] < 0x300000u ? amap[i] : 0x300000u;
			m = m > 0x100007u ? m : 0x100007u;
			want = m + (uint32_t)sv + (uint32_t)(i > 100 ? i : 100);
		}
		if (getenv("SEL"))
			want = (amap[i] > 0x200000u ? amap[i] + amap[i] : amap[i] + 1u) + (i < 100 ? 7u : 9u) +
			       ((int)i - 128 >= 0 ? 0x1000u : 0u);
		if (getenv("BRANCH"))
			want = amap[i] > 0x200000u ? amap[i] + amap[i] : amap[i] + 1u;
		if (getenv("LOOP")) {
			uint32_t v = amap[i], c = 0;
			while (v && c < 40) { v >>= 1; c++; }
			want = c;
		}
		if (getenv("NEST")) {
			uint32_t v = amap[i], sm = 0;
			for (uint32_t j = 0; j < (i & 7) + 3; j++) {
				sm += (v & 1) ? j * 3 : 1;
				v >>= 1;
			}
			want = sm > 10 ? ((i & 1) ? sm : sm + 1000) : 7;
		}
		if (getenv("UNORM")) { /* 9.69: the byte back from roundEven (low byte) and floor(s + 0.5) (second byte) */
			const uint32_t by = i & 0xff;
			want = (map[i] & 0xffff0000u) | by | by << 8;
			if (map[i] != want && bad_shown < 12) {
				float s = (float)by * (1.0f / 255.0f) * 255.0f;
				uint32_t sb;
				memcpy(&sb, &s, 4);
				printf("UNORM %3u: roundEven %3u floor(s+.5) %3u s bits lo %04x (cpu %04x)\n", by, map[i] & 0xff,
				       (map[i] >> 8) & 0xff, map[i] >> 16, sb & 0xffff);
				bad_shown++;
			}
		}
		if (getenv("MUL2")) { /* 9.69: both factors full 32-bit (ALU op 00a2 against Apple's 16-bit pieces) */
			const uint32_t x = (amap[i] + k) ^ 0x5a5a1234u, y = (amap[i] << 7) ^ 0x9e3779b9u;
			want = x * y;
			if (map[i] != want && first_bad == n)
				printf("MUL2 o[%u]: x %#x y %#x got %#x want %#x; xl*y %#x x*yl %#x xl*yl %#x\n", i, x, y, map[i],
				       want, (x & 0xffff) * y, x * (y & 0xffff), (x & 0xffff) * (y & 0xffff));
		}
		if (getenv("MUL") && !getenv("MUL2")) { /* 9.69: integer multiply of two variables, division by a constant (umul_high) */
			uint32_t v = amap[i] + k;
			want = v * (i + 3u) + v / 7u;
		}
		if (getenv("LST2") || getenv("SPV")) /* the CTS copy_ssbo_multiple_invocations shader: std140 (every 4th word), one group of 2 x 4 */
			want = (i & 3) ? map[i] : ~amap[i];
		if (getenv("LST")) /* 9.69: stores in a loop with a variable trip count (CTS copy_ssbo_*) */
			want = ~amap[i];
		if (getenv("DIV")) /* 9.69: division by variables, buffer length, gl_NumWorkGroups */
			want = (n / (groups * tg)) * 0x10000u + amap[i] / (i + 1u) + groups * 0x1000000u;
		if (map[i] == want)
			ok++;
		else if (first_bad == n)
			first_bad = i;
	}
	printf("compute: %u/%u correct", ok, n);
	if (first_bad < n)
		printf(", first wrong o[%u] = %#x", first_bad, map[first_bad]);
	printf("\n");
	return ok == n ? 0 : 2;
}
