// vkfmt - print a Vulkan device's format features and 2D image-format support for the formats named by number
//   vkfmt FORMAT...   (VkFormat values, e.g. 98 = R16G16_UINT)
// Build: tools/vkfmt/build.sh
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

int main(int argc, char **argv)
{
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	if (vkCreateInstance(&ici, NULL, &inst))
		return 1;
	uint32_t n = 1;
	VkPhysicalDevice pd;
	vkEnumeratePhysicalDevices(inst, &n, &pd);
	if (!n)
		return 1;
	static const struct { VkImageUsageFlags u; const char *name; } uses[] = {
		{ VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "sampled" },
		{ VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, "colour" },
	};
	for (int i = 1; i < argc; i++) {
		VkFormat f = (VkFormat)atoi(argv[i]);
		VkFormatProperties p;
		vkGetPhysicalDeviceFormatProperties(pd, f, &p);
		printf("format %d: optimal %#x linear %#x buffer %#x\n", f, p.optimalTilingFeatures,
		       p.linearTilingFeatures, p.bufferFeatures);
		for (unsigned u = 0; u < 2; u++) {
			VkImageFormatProperties ip;
			VkResult r = vkGetPhysicalDeviceImageFormatProperties(pd, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
									      uses[u].u, 0, &ip);
			printf("  2D %s: %d samples %#x\n", uses[u].name, r, r ? 0 : ip.sampleCounts);
		}
	}
	return 0;
}
