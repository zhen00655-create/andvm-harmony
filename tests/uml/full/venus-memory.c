// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult rc = (call); if (rc != VK_SUCCESS) { \
    fprintf(stderr, "%s returned %d\n", #call, rc); goto done; } } while (0)

static int wait_for(const char *path) {
    for (int second = 0; second < 180; ++second) {
        if (!access(path, F_OK)) return 1;
        sleep(1);
    }
    fprintf(stderr, "timed out waiting for %s\n", path);
    return 0;
}

int main(void) {
    const VkDeviceSize size = 16u << 20;
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    int status = 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    const VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion=VK_API_VERSION_1_1};
    const VkInstanceCreateInfo create = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    CHECK(vkCreateInstance(&create, NULL, &instance));
    uint32_t count = 1;
    VkPhysicalDevice physical;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, &physical));
    if (count != 1) goto done;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical, &props);
    printf("device=%s\n", props.deviceName);
    if (!strstr(props.deviceName, "Venus")) goto done;

    float priority = 1;
    const VkDeviceQueueCreateInfo queue = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=0, .queueCount=1, .pQueuePriorities=&priority};
    const VkDeviceCreateInfo logical = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1, .pQueueCreateInfos=&queue};
    CHECK(vkCreateDevice(physical, &logical, NULL, &device));
    const VkBufferCreateInfo buf = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=size, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vkCreateBuffer(device, &buf, NULL, &buffer));
    VkMemoryRequirements req;
    VkPhysicalDeviceMemoryProperties types;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    vkGetPhysicalDeviceMemoryProperties(physical, &types);
    if (req.size != size) goto done;
    uint32_t type = 0;
    for (; type < types.memoryTypeCount; ++type) {
        VkMemoryPropertyFlags flags = types.memoryTypes[type].propertyFlags;
        if ((req.memoryTypeBits & (1u << type)) && (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
            !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) break;
    }
    if (type == types.memoryTypeCount) { fputs("no device-only memory type\n", stderr); goto done; }
    CHECK(vkDeviceWaitIdle(device));
    printf("ready pid=%ld\n", (long)getpid());
    if (!wait_for("allocate")) goto done;
    const VkMemoryDedicatedAllocateInfo dedicated = {.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .buffer=buffer};
    const VkMemoryAllocateInfo alloc = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext=&dedicated,
        .allocationSize=size, .memoryTypeIndex=type};
    CHECK(vkAllocateMemory(device, &alloc, NULL, &memory));
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    CHECK(vkDeviceWaitIdle(device));
    printf("held=%llu\n", (unsigned long long)size);
    if (!wait_for("release")) goto done;
    vkDestroyBuffer(device, buffer, NULL);
    buffer = VK_NULL_HANDLE;
    vkFreeMemory(device, memory, NULL);
    memory = VK_NULL_HANDLE;
    CHECK(vkDeviceWaitIdle(device));
    puts("freed");
    status = wait_for("finish") ? 0 : 1;
done:
    if (buffer) vkDestroyBuffer(device, buffer, NULL);
    if (memory) vkFreeMemory(device, memory, NULL);
    if (device) vkDestroyDevice(device, NULL);
    if (instance) vkDestroyInstance(instance, NULL);
    return status;
}
