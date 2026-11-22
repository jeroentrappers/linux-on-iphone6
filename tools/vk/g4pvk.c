// SPDX-License-Identifier: MIT
/*
 * g4pvk - a small Vulkan check for the Mesa pvr driver on the A8 (apple-g4p winsys): instance, physical devices,
 * logical device, a buffer with memory. Built against the phone's Alpine sysroot, run with
 *   VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk ./g4pvk
 */
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan.h>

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
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(inst, NULL);
	printf("ok\n");
	return 0;
}
