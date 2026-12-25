// SPDX-License-Identifier: GPL-2.0-or-later
// Query the native Vulkan driver, submit a transfer and read back its result.
#include <vulkan/vulkan.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    fprintf(stderr, "%s returned %d\n", #call, r); goto finish; } } while (0)

int main(int argc, char **argv) {
    const bool query = argc == 2 && !strcmp(argv[1], "--queue-query");
    const bool copy = argc == 3 && !strcmp(argv[1], "--mapped-copy") && strlen(argv[2]) == 8 &&
        strspn(argv[2], "0123456789abcdefABCDEF") == 8;
    if (argc != 1 && !query && !copy) return 2;
    const uint32_t expected = copy ? (uint32_t)strtoul(argv[2], NULL, 16) : UINT32_C(0x43a7c319);
    int status = 1;
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool timestamps = VK_NULL_HANDLE;
    VkPhysicalDevice *physical = NULL;
    VkQueueFamilyProperties *families = NULL;
    VkExtensionProperties *extensions = NULL;
    void *mapping = NULL;
    uint32_t count = 0;
    const VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName="HarmoSail", .apiVersion=VK_API_VERSION_1_0};
    const VkInstanceCreateInfo create = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo=&app};
    CHECK(vkCreateInstance(&create, NULL, &instance));
    CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (!count || !(physical = calloc(count, sizeof(*physical)))) goto finish;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, physical));
    VkPhysicalDevice gpu = physical[0];
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(gpu, &properties);
    printf("Vulkan device %s, API %u.%u.%u, type %u\n", properties.deviceName,
           VK_VERSION_MAJOR(properties.apiVersion), VK_VERSION_MINOR(properties.apiVersion),
           VK_VERSION_PATCH(properties.apiVersion), properties.deviceType);
    CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, NULL));
    if (count && !(extensions = calloc(count, sizeof(*extensions)))) goto finish;
    CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, extensions));
    for (uint32_t i = 0; i < count; ++i)
        if (strstr(extensions[i].extensionName, "external_memory"))
            printf("Vulkan extension %s\n", extensions[i].extensionName);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
    if (!count || !(families = calloc(count, sizeof(*families)))) goto finish;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    while (family < count) {
        if ((families[family].queueFlags & (VK_QUEUE_TRANSFER_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) &&
            (!query || families[family].timestampValidBits)) break;
        ++family;
    }
    if (family == count) goto finish;
    const float priority = 1.f;
    const VkDeviceQueueCreateInfo queues = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority};
    const VkDeviceCreateInfo dev = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1, .pQueueCreateInfos=&queues};
    CHECK(vkCreateDevice(gpu, &dev, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    const VkBufferCreateInfo info = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=copy ? 512 : 256, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT | (copy ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : 0), .sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vkCreateBuffer(device, &info, NULL, &buffer));
    VkMemoryRequirements req;
    VkPhysicalDeviceMemoryProperties types;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    vkGetPhysicalDeviceMemoryProperties(gpu, &types);
    uint32_t index = 0;
    for (; index < types.memoryTypeCount; ++index)
        if ((req.memoryTypeBits & (1u << index)) &&
            (query || (types.memoryTypes[index].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))) break;
    if (index == types.memoryTypeCount) goto finish;
    const VkMemoryAllocateInfo alloc = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=req.size, .memoryTypeIndex=index};
    CHECK(vkAllocateMemory(device, &alloc, NULL, &memory));
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    const VkCommandPoolCreateInfo poolInfo = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex=family};
    CHECK(vkCreateCommandPool(device, &poolInfo, NULL, &pool));
    VkCommandBuffer command;
    const VkCommandBufferAllocateInfo commandInfo = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(device, &commandInfo, &command));
    const VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    if (query) {
        const VkQueryPoolCreateInfo info = {.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType=VK_QUERY_TYPE_TIMESTAMP, .queryCount=2};
        CHECK(vkCreateQueryPool(device, &info, NULL, &timestamps));
    }
    CHECK(vkBeginCommandBuffer(command, &begin));
    if (query) {
        vkCmdResetQueryPool(command, timestamps, 0, 2);
        vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 0);
    }
    const VkMappedMemoryRange range = {.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory=memory, .size=VK_WHOLE_SIZE};
    if (copy) {
        CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapping));
        uint32_t *words = mapping;
        for (unsigned i = 0; i < 64; ++i) {
            words[i] = expected ^ (UINT32_C(0x9e3779b9) * i);
            words[64+i] = ~words[i];
        }
        CHECK(vkFlushMappedMemoryRanges(device, 1, &range));
        const VkBufferCopy region = {.srcOffset=0, .dstOffset=256, .size=256};
        vkCmdCopyBuffer(command, buffer, buffer, 1, &region);
    } else {
        vkCmdFillBuffer(command, buffer, 0, 256, expected);
    }
    const VkMemoryBarrier hostRead = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &hostRead, 0, NULL, 0, NULL);
    if (query) vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 1);
    CHECK(vkEndCommandBuffer(command));
    const VkFenceCreateInfo fenceInfo = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fenceInfo, NULL, &fence));
    const VkSubmitInfo batch = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1,
        .pCommandBuffers=&command};
    CHECK(vkQueueSubmit(queue, 1, &batch, fence));
    CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_C(5000000000)));
    if (query) {
        struct { uint64_t value, available; } result[2] = {0};
        CHECK(vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof(result), result, sizeof(result[0]),
                                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));
        const uint32_t bits = families[family].timestampValidBits;
        const uint64_t mask = UINT64_MAX >> (64 - bits);
        const uint64_t elapsed = (result[1].value - result[0].value) & mask;
        if (!result[0].available || !result[1].available || !elapsed) goto finish;
        printf("Vulkan queue fence signaled, GPU timestamps %" PRIu64 " -> %" PRIu64 ", delta %" PRIu64 " ticks\n",
               result[0].value, result[1].value, elapsed);
        status = 0;
        goto finish;
    }
    if (!copy) CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapping));
    CHECK(vkInvalidateMappedMemoryRanges(device, 1, &range));
    const uint32_t *readback = (const uint32_t*)mapping + (copy ? 64 : 0);
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t wanted = copy ? expected ^ (UINT32_C(0x9e3779b9) * i) : expected;
        if (readback[i] != wanted) {
            fprintf(stderr, "Vulkan readback at %u expected %08x, got %08x\n", i, wanted, readback[i]);
            goto finish;
        }
    }
    printf(copy ? "Vulkan mapped CPU-GPU-CPU copy verified 64 words seed %08x\n" :
                  "Vulkan transfer read back 64 words %08x\n", expected);
    status = 0;
finish:
    if (device) {
        vkDeviceWaitIdle(device);
        if (mapping) vkUnmapMemory(device, memory);
        if (timestamps) vkDestroyQueryPool(device, timestamps, NULL);
        if (fence) vkDestroyFence(device, fence, NULL);
        if (pool) vkDestroyCommandPool(device, pool, NULL);
        if (buffer) vkDestroyBuffer(device, buffer, NULL);
        if (memory) vkFreeMemory(device, memory, NULL);
        vkDestroyDevice(device, NULL);
    }
    if (instance) vkDestroyInstance(instance, NULL);
    free(extensions);
    free(families);
    free(physical);
    return status;
}
