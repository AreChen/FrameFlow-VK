// Headless GPU test. Uploads and the final readback are outside the timed loop.
#include <frameflow/engine.hpp>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
constexpr VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr uint32_t inputCount = 4;
constexpr uint32_t warmup = 6;

void check(VkResult result, const char *where) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(where) + " failed: VkResult " + std::to_string(result));
}

std::vector<uint8_t> readFile(const char *path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size > 64 * 1024 * 1024)
        throw std::runtime_error("Cannot open DLL or invalid file size");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size))
        throw std::runtime_error("Cannot read DLL");
    return bytes;
}

struct Context {
    VkInstance instance{};
    frameflow::Device gpu{};
    VkCommandPool pool{};
    VkCommandBuffer cb{};
    VkBuffer staging{};
    uint8_t *pixels = nullptr;
    std::vector<VkDeviceMemory> allocations;
    std::vector<VkImage> images;

    Context() = default;
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    ~Context() {
        if (gpu.device) {
            vkDeviceWaitIdle(gpu.device);
            vkDestroyCommandPool(gpu.device, pool, nullptr);
            vkDestroyBuffer(gpu.device, staging, nullptr);
            for (auto image : images) vkDestroyImage(gpu.device, image, nullptr);
            for (auto mem : allocations) vkFreeMemory(gpu.device, mem, nullptr);
            vkDestroyDevice(gpu.device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void open(bool fp16) {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "frameflow-bench";
        app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        create.pApplicationInfo = &app;
        check(vkCreateInstance(&create, nullptr, &instance), "vkCreateInstance");
        uint32_t n = 0;
        check(vkEnumeratePhysicalDevices(instance, &n, nullptr), "vkEnumeratePhysicalDevices");
        std::vector<VkPhysicalDevice> devices(n);
        check(vkEnumeratePhysicalDevices(instance, &n, devices.data()), "vkEnumeratePhysicalDevices");
        int best = -1;
        VkPhysicalDeviceProperties selected{};
        for (auto physical : devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical, &props);
            if (props.apiVersion < VK_API_VERSION_1_2) continue;
            const int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 :
                              props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 :
                              props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
            if (score <= best) continue;
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
            std::vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
            for (uint32_t i = 0; i < n; ++i) {
                if (!(families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
                gpu.physical = physical;
                gpu.family = i;
                selected = props;
                best = score;
                break;
            }
        }
        if (!gpu.physical) throw std::runtime_error("No Vulkan 1.2 compute queue");
        std::cout << "device=" << selected.deviceName << " driver=" << selected.driverVersion
                  << " cpu_device=" << (best == 0) << '\n';
        VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        supported.pNext = &features12;
        vkGetPhysicalDeviceFeatures2(gpu.physical, &supported);
        if (!supported.features.shaderStorageImageExtendedFormats)
            throw std::runtime_error("Missing shaderStorageImageExtendedFormats");
        if (fp16 && !features12.shaderFloat16) throw std::runtime_error("Missing shaderFloat16");
        VkPhysicalDeviceFeatures enabled{};
        enabled.shaderStorageImageExtendedFormats = VK_TRUE;
        enabled.shaderSampledImageArrayDynamicIndexing = supported.features.shaderSampledImageArrayDynamicIndexing;
        enabled.shaderStorageImageArrayDynamicIndexing = supported.features.shaderStorageImageArrayDynamicIndexing;
        VkPhysicalDeviceVulkan12Features requested{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        requested.shaderFloat16 = fp16;
        requested.vulkanMemoryModel = features12.vulkanMemoryModel;
        float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = gpu.family;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device.pNext = &requested;
        device.pEnabledFeatures = &enabled;
        device.queueCreateInfoCount = 1;
        device.pQueueCreateInfos = &queue;
        check(vkCreateDevice(gpu.physical, &device, nullptr, &gpu.device), "vkCreateDevice");
        vkGetDeviceQueue(gpu.device, gpu.family, 0, &gpu.queue);
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.queueFamilyIndex = gpu.family;
        cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(gpu.device, &cp, nullptr, &pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool;
        alloc.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(gpu.device, &alloc, &cb), "vkAllocateCommandBuffers");
    }

    VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties properties;
        vkGetPhysicalDeviceMemoryProperties(gpu.physical, &properties);
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            if (!(req.memoryTypeBits & (1u << i)) ||
                (properties.memoryTypes[i].propertyFlags & flags) != flags) continue;
            VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            info.allocationSize = req.size;
            info.memoryTypeIndex = i;
            allocations.emplace_back();
            check(vkAllocateMemory(gpu.device, &info, nullptr, &allocations.back()), "vkAllocateMemory");
            return allocations.back();
        }
        throw std::runtime_error("No compatible Vulkan memory type");
    }

    void prepare(VkExtent2D size, unsigned factor) {
        VkBufferCreateInfo buf{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buf.size = size.width * size.height * 4ull;
        buf.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(gpu.device, &buf, nullptr, &staging), "vkCreateBuffer");
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(gpu.device, staging, &req);
        auto host = allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkBindBufferMemory(gpu.device, staging, host, 0), "vkBindBufferMemory");
        void *mapped = nullptr;
        check(vkMapMemory(gpu.device, host, 0, buf.size, 0, &mapped), "vkMapMemory");
        pixels = static_cast<uint8_t *>(mapped);
        images.resize(inputCount + factor - 1);
        for (auto &image : images) {
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType = VK_IMAGE_TYPE_2D;
            info.format = VK_FORMAT_R8G8B8A8_UNORM;
            info.extent = {size.width, size.height, 1};
            info.mipLevels = info.arrayLayers = 1;
            info.samples = VK_SAMPLE_COUNT_1_BIT;
            info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            check(vkCreateImage(gpu.device, &info, nullptr, &image), "vkCreateImage");
            vkGetImageMemoryRequirements(gpu.device, image, &req);
            check(vkBindImageMemory(gpu.device, image, allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0),
                  "vkBindImageMemory");
        }
    }

    // The host staging buffer is reused only after the transfer queue drains.
    void transfer(VkExtent2D size, unsigned index, bool readback) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(cb, &begin), "vkBeginCommandBuffer");
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = images[index];
        b.subresourceRange = color;
        b.oldLayout = readback ? general : VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = general;
        b.srcAccessMask = readback ? VK_ACCESS_MEMORY_WRITE_BIT : 0;
        b.dstAccessMask = readback ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {size.width, size.height, 1};
        if (readback)
            vkCmdCopyImageToBuffer(cb, b.image, general, staging, 1, &region);
        else if (index < inputCount)
            vkCmdCopyBufferToImage(cb, staging, b.image, general, 1, &region);
        else {
            const VkClearColorValue black{};
            vkCmdClearColorImage(cb, b.image, general, &black, 1, &color);
        }
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        memory.dstAccessMask = readback ? VK_ACCESS_HOST_READ_BIT : (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             readback ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 1, &memory, 0, nullptr, 0, nullptr);
        check(vkEndCommandBuffer(cb), "vkEndCommandBuffer");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cb;
        check(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
        check(vkQueueWaitIdle(gpu.queue), "vkQueueWaitIdle");
    }
};

// A textured red marker moving over a fixed grayscale background. Its red
// excess is constant so that the weighted centroid is known analytically.
constexpr int redExcess = 170;
int markerRadius(VkExtent2D size) { return int(std::min(size.width, size.height)) / 8; }

void pattern(uint8_t *rgba, VkExtent2D size, int center) {
    const int radius = markerRadius(size);
    for (int y = 0; y < int(size.height); ++y) {
        for (int x = 0; x < int(size.width); ++x) {
            const int dx = x - center, dy = y - int(size.height / 2);
            const bool marker = std::abs(dx) <= radius && std::abs(dy) <= radius;
            const int gray = marker ? 15 + ((dx / 9 ^ dy / 9) & 1) * 65 : 16 + ((x / 27 ^ y / 21) & 1) * 24;
            *rgba++ = uint8_t(gray + (marker ? redExcess : 0));
            *rgba++ = uint8_t(gray);
            *rgba++ = uint8_t(gray);
            *rgba++ = 255;
        }
    }
}

// A stationary dark silhouette with a thin brim in front of a translating
// fence. Motion is a multiple of 12 pixels so all 2/3/4x reference times
// land at exact integer coordinates, without resampling or rounding.
struct Occlusion {
    int radius;
    bool foreground(int x, int y) const {
        return (std::abs(y) <= std::max(2, radius / 20) && std::abs(x) <= 2 * radius) ||
               (std::abs(y) < radius && std::abs(x) <= radius - std::abs(y) / 4);
    }

    std::array<uint8_t, 3> reference(int x, int y, int shift) const {
        if (foreground(x, y)) return {21, 27, 42};
        const int u = x - shift + 16384, v = y + 16384;
        const int grain = ((u / 7 ^ v / 5) & 3) * 6;
        if (u % 137 < 23 || v % 91 < 13)
            return {uint8_t(136 + grain), uint8_t(87 + grain), uint8_t(45 + grain)};
        return {uint8_t(168 + grain), uint8_t(207 + grain), uint8_t(219 + grain)};
    }
};

// For shift-only input generation, write the exact reference pixels. For
// readback, travel is the distance from the earlier input to this instant.
void fence(uint8_t *rgba, VkExtent2D size, int shift, int travel = 0) {
    const Occlusion scene{markerRadius(size)};
    struct Region {
        uint64_t sum = 0, pixels = 0;
        void add(unsigned error) { sum += error; ++pixels; }
        double mae() const { return double(sum) / (3 * double(pixels)); }
    } all, edge, outside, reveal, background;
    uint8_t darkest = 255, brightest = 0;
    for (int row = 0; row < int(size.height); ++row) {
        for (int col = 0; col < int(size.width); ++col, rgba += 4) {
            const int x = col - int(size.width / 2), y = row - int(size.height / 2);
            const auto rgb = scene.reference(x, y, shift);
            if (!travel) {
                std::copy(rgb.begin(), rgb.end(), rgba);
                rgba[3] = 255;
                continue;
            }
            unsigned error = 0;
            for (unsigned c = 0; c < 3; ++c) error += unsigned(std::abs(rgba[c] - rgb[c]));
            darkest = std::min(darkest, rgba[0]);
            brightest = std::max(brightest, rgba[0]);
            all.add(error);
            if (!scene.foreground(x, y)) {
                background.add(error);
                if (scene.foreground(x - 3, y) || scene.foreground(x + 3, y) ||
                    scene.foreground(x, y - 3) || scene.foreground(x, y + 3)) outside.add(error);
                if (scene.foreground(x - travel, y)) reveal.add(error);
            } else if (!scene.foreground(x - 3, y) || !scene.foreground(x + 3, y) ||
                       !scene.foreground(x, y - 3) || !scene.foreground(x, y + 3)) {
                edge.add(error);
            }
        }
    }
    if (!travel) return;
    if (!edge.pixels || !outside.pixels || !reveal.pixels || brightest <= darkest)
        throw std::runtime_error("Empty or degenerate occlusion sample");
    std::cout << " travel_px=" << travel << " edge_mae=" << edge.mae()
                  << " outside_mae=" << outside.mae() << " reveal_mae=" << reveal.mae() << " background_mae=" << background.mae()
                  << " full_mae=" << all.mae() << " edge_pixels=" << edge.pixels
                  << " reveal_pixels=" << reveal.pixels << '\n';
}

uint64_t checksum(const uint8_t *rgba, VkExtent2D size) {
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t i = 0; i < size.width * size.height * 4; ++i)
        hash = (hash ^ rgba[i]) * 1099511628211ull;
    return hash;
}

double measure(const uint8_t *rgba, VkExtent2D size, double expected) {
    const int r = markerRadius(size);
    const double idealMass = redExcess * double(2 * r + 1) * (2 * r + 1);
    double mass = 0, moment = 0, error = 0, spill = 0;
    for (uint32_t i = 0; i < size.width * size.height; ++i, rgba += 4) {
        const int x = int(i % size.width), y = int(i / size.width);
        const int weight = std::max(0, int(rgba[0]) - int(rgba[1]));
        mass += weight;
        moment += weight * x;
        // A crossfade can have a perfect centroid but a double outline.
        // Compare the red mask to a box translated by a fractional pixel.
        const double coverage = std::abs(y - int(size.height / 2)) > r ? 0 :
                                std::clamp(r + 1 - std::abs(x - expected), 0., 1.);
        error += std::abs(weight - redExcess * coverage);
        if (coverage == 0) spill += weight;
    }
    if (mass == 0) throw std::runtime_error("No marker in output");
    std::cout << " mask_l1_pct=" << 100 * error / idealMass << " spill_pct=" << 100 * spill / mass;
    return moment / mass;
}

void report(const char *name, std::vector<double> &ms) {
    std::sort(ms.begin(), ms.end());
    const auto percentile = [&](unsigned percent) { return ms[(ms.size() * percent - 1) / 100]; };
    std::cout << name << "_ms mean=" << std::accumulate(ms.begin(), ms.end(), 0.0) / double(ms.size())
              << " p50=" << percentile(50) << " p95=" << percentile(95) << '\n';
}
} // namespace

int main(int argc, char **argv) try {
    const bool help = argc == 2 && std::string(argv[1]) == "--help";
    if (argc < 2 || argc > 12 || help) {
        std::cerr << "Usage: frameflow-bench DLL [width=1280] [height=720] [factor=2] [iterations=60]"
                     " [direct=0] [fp16=0] [mode=balanced|performance|quality] [reuse=0]"
                     " [guard=0] [scene=marker|occlusion]\n";
        return help ? 0 : 2;
    }
    const auto arg = [&](int i, unsigned fallback, unsigned min, unsigned max) {
        if (i >= argc) return fallback;
        const std::string option = argv[i];
        if (max == 1 && (option == "true" || option == "false")) return unsigned(option == "true");
        if (option.empty() || option.find_first_not_of("0123456789") != std::string::npos)
            throw std::runtime_error("Invalid numeric option");
        const unsigned long value = std::stoul(option);
        if (value < min || value > max) throw std::runtime_error("Numeric option out of range");
        return unsigned(value);
    };
    const VkExtent2D size{arg(2, 1280, 128, 8192), arg(3, 720, 128, 8192)};
    const unsigned factor = arg(4, 2, 2, 4), runs = arg(5, 60, 1, 100000);
    const bool direct = arg(6, 0, 0, 1), fp16 = arg(7, 0, 0, 1);
    const std::string mode = argc > 8 ? argv[8] : "balanced";
    if (mode != "balanced" && mode != "performance" && mode != "quality")
        throw std::runtime_error("Invalid mode");
    const float scale = mode == "quality" ? 1.f : mode == "performance" ? .70f : .85f;
    const bool reuse = arg(9, 0, 0, 1), guard = arg(10, 0, 0, 1);
    const std::string scene = argc > 11 ? argv[11] : "marker";
    if (scene != "marker" && scene != "occlusion") throw std::runtime_error("Invalid scene");
    const bool occlusion = scene == "occlusion";
    const frameflow::Config config{size, 1.f / scale, fp16, mode != "quality", direct, reuse, guard};
    const auto bytes = readFile(argv[1]);
    Context ctx;
    ctx.open(fp16);
    ctx.prepare(size, factor);
    const int step = occlusion ? 12 * std::clamp(int(size.width / 720), 1, 3) :
                                 std::clamp(int(size.width / 60), 8, 32);
    const int start = int(size.width / 2) - step * 3 / 2;
    for (unsigned i = 0; i < ctx.images.size(); ++i) {
        if (i < inputCount) {
            if (occlusion) fence(ctx.pixels, size, int(i) * step);
            else pattern(ctx.pixels, size, start + int(i) * step);
        }
        ctx.transfer(size, i, false);
    }
    const std::vector<VkImage> outputs(ctx.images.begin() + inputCount, ctx.images.end());
    frameflow::Engine engine;
    engine.init(ctx.gpu, config, bytes, outputs);
    std::cout << std::fixed << std::setprecision(3) << size.width << 'x' << size.height
              << " factor=" << factor << " runs=" << runs << " direct=" << direct
              << " fp16=" << fp16 << " mode=" << mode << " reuse=" << reuse
              << " guard=" << guard << " scene=" << scene << '\n';
    // Phase the periodic sweep so the final pair is always 1 -> 2.
    constexpr std::array<unsigned, 6> sweep{0, 1, 2, 3, 2, 1};
    std::vector<double> submit(runs), first(runs), total(runs);
    const unsigned end = warmup + runs;
    const auto millis = [](Clock::time_point t) {
        return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
    };
    const auto phase = (2 + sweep.size() - end % sweep.size()) % sweep.size();
    engine.submit(ctx.images[sweep[phase]], 1);
    engine.wait(0);
    for (unsigned i = 1; i <= end; ++i) {
        const auto slot = sweep[(i + phase) % sweep.size()];
        const auto t = Clock::now();
        engine.submit(ctx.images[slot], factor);
        const auto submitted = millis(t);
        engine.wait(0);
        const auto ready = millis(t);
        for (unsigned pass = 1; pass < factor - 1; ++pass) engine.wait(pass);
        if (i <= warmup) continue;
        const auto index = i - warmup - 1;
        total[index] = millis(t);
        submit[index] = submitted;
        first[index] = ready;
    }
    report("submit", submit);
    report("first", first);
    report("total", total);
    bool ordered = true;
    double previous = start + step;
    if (occlusion) std::cout << "step_px=" << step << " mae_units=RGB8\n";
    else std::cout << "source_x=" << previous << " target_x=" << start + 2 * step << '\n';
    for (unsigned i = 0; i < factor - 1; ++i) {
        ctx.transfer(size, inputCount + i, true);
        std::cout << "output=" << i << " fnv1a64=" << std::hex << checksum(ctx.pixels, size) << std::dec;
        if (occlusion) {
            const int travel = step * int(i + 1) / int(factor);
            fence(ctx.pixels, size, step + travel, travel);
            continue;
        }
        const double expected = start + step + step * double(i + 1) / factor;
        const double x = measure(ctx.pixels, size, expected);
        std::cout << " x=" << x << " expected_x=" << expected << " error_px=" << x - expected << '\n';
        ordered &= x > previous && x < start + 2 * step;
        previous = x;
    }
    if (!occlusion) std::cout << "ordered=" << ordered << '\n';
    return ordered ? 0 : 1;
} catch (const std::exception &e) {
    std::cerr << "frameflow-bench: " << e.what() << '\n';
    return 1;
}
