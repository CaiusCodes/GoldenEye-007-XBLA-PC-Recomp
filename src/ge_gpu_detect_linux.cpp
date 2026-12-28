// ge - ReXGlue Recompiled Project
//
// Linux: the GPU named at the top of every log (LogSessionHeader in
// ge_native_menu.cpp) and NVIDIA's clocks, the counterparts of
// ge_gpu_detect.cpp's DXGI / D3D12 and nvml.dll code. Read without running
// anything on the GPU:
// - the GPU: a throwaway Vulkan instance lists the physical devices. The one
//   reported is the one the SDK's presenter takes, the first unless
//   vulkan_device names another (the native renderer follows the presenter):
//   its name, whether it is integrated (Steam Deck-class, laptops), the size
//   of its own memory heaps, and its driver as the driver names itself (for
//   example "radv Mesa 25.2.6" or "NVIDIA 580.95.05");
// - whether it is old Intel graphics the native renderer hangs on (OldIntelGpu);
// - NVIDIA's clocks: NVML from the driver (libnvidia-ml.so.1).
// The Vulkan loader and NVML are opened at run time; anything that fails just
// reports "unknown" (or false), as on Windows.

#include <dlfcn.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <rex/cvar.h>

#include "ge_gpu_detect.h"

namespace ge {
namespace {

// The driver version from its packed number, for a driver that gives no text:
// NVIDIA packs 10.8.8.6 bits, the others the Vulkan way.
std::string PackedDriverVersion(uint32_t vendor, uint32_t v) {
  if (vendor == 0x10DE) {
    return std::to_string(v >> 22) + "." + std::to_string((v >> 14) & 0xFF) + "." +
           std::to_string((v >> 6) & 0xFF) + "." + std::to_string(v & 0x3F);
  }
  return std::to_string(VK_VERSION_MAJOR(v)) + "." + std::to_string(VK_VERSION_MINOR(v)) + "." +
         std::to_string(VK_VERSION_PATCH(v));
}

bool g_old_intel = false;  // set by Detect

// Mesa's driver for these chips (hasvk) reports 128 sampled images per shader
// stage; the one for Skylake and later (anv) reports millions.
bool IsOldIntel(uint32_t vendor, const VkPhysicalDeviceLimits& limits) {
  return vendor == 0x8086 && limits.maxPerStageDescriptorSampledImages < 1024;
}

GpuForScale Detect() {
  GpuForScale out;
  // Left open: the SDK's renderer loads the same library right after.
  void* loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!loader) return out;
  const auto proc =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"));
  const auto create_instance =
      proc ? reinterpret_cast<PFN_vkCreateInstance>(proc(nullptr, "vkCreateInstance")) : nullptr;
  if (!create_instance) return out;
  // Vulkan 1.1 where the loader has it, for vkGetPhysicalDeviceProperties2
  // (the driver's own name and version).
  uint32_t loader_version = VK_API_VERSION_1_0;
  if (const auto instance_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
          proc(nullptr, "vkEnumerateInstanceVersion"))) {
    instance_version(&loader_version);
  }
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = loader_version >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
  VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  create.pApplicationInfo = &app;
  VkInstance instance = VK_NULL_HANDLE;
  if (create_instance(&create, nullptr, &instance) != VK_SUCCESS || !instance) return out;

  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      proc(instance, "vkEnumeratePhysicalDevices"));
  const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      proc(instance, "vkGetPhysicalDeviceProperties"));
  const auto memory = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      proc(instance, "vkGetPhysicalDeviceMemoryProperties"));
  const auto properties2 = app.apiVersion >= VK_API_VERSION_1_1
                               ? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
                                     proc(instance, "vkGetPhysicalDeviceProperties2"))
                               : nullptr;
  const auto destroy_instance =
      reinterpret_cast<PFN_vkDestroyInstance>(proc(instance, "vkDestroyInstance"));

  uint32_t count = 0;
  std::vector<VkPhysicalDevice> devices;
  if (enumerate && properties && memory && enumerate(instance, &count, nullptr) == VK_SUCCESS &&
      count) {
    devices.resize(count);
    const VkResult listed = enumerate(instance, &count, devices.data());
    if (listed != VK_SUCCESS && listed != VK_INCOMPLETE) count = 0;
  }
  if (count) {
    // vulkan_device (the SDK's setting) picks a device by its place in this list.
    const std::string chosen = rex::cvar::GetFlagByName("vulkan_device");
    const int index = chosen.empty() ? -1 : std::atoi(chosen.c_str());
    const VkPhysicalDevice device = devices[index >= 0 && uint32_t(index) < count ? index : 0];
    VkPhysicalDeviceProperties props{};
    properties(device, &props);
    out.known = props.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;  // not a software renderer
    out.integrated = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    out.name = props.deviceName;
    g_old_intel = IsOldIntel(props.vendorID, props.limits);
    VkPhysicalDeviceMemoryProperties heaps{};
    memory(device, &heaps);
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < heaps.memoryHeapCount; ++i) {
      if (heaps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        bytes += heaps.memoryHeaps[i].size;
      }
    }
    out.video_memory_mb = bytes / (1024 * 1024);
    // Filled in by Vulkan 1.2 drivers and those with VK_KHR_driver_properties;
    // the others leave it empty.
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    if (properties2 && props.apiVersion >= VK_API_VERSION_1_1) {
      VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
      props2.pNext = &driver;
      properties2(device, &props2);
    }
    if (driver.driverName[0]) {
      out.driver = driver.driverName;
      if (driver.driverInfo[0]) out.driver += std::string(" ") + driver.driverInfo;
    } else {
      out.driver = PackedDriverVersion(props.vendorID, props.driverVersion);
    }
  }
  if (destroy_instance) destroy_instance(instance, nullptr);
  return out;
}

}  // namespace

GpuForScale DetectGpuForScale() {
  static const GpuForScale gpu = Detect();  // once: asked again after the setup window
  return gpu;
}

bool OldIntelGpu() {
  DetectGpuForScale();
  return g_old_intel;
}

bool NvidiaGpuClocks(unsigned& memory_mhz, unsigned& graphics_mhz, int& pstate) {
  using NvmlInit = int (*)();
  using NvmlHandleByIndex = int (*)(unsigned, void**);
  using NvmlClockInfo = int (*)(void*, int, unsigned*);
  using NvmlPState = int (*)(void*, int*);
  static bool tried = false;
  static void* device = nullptr;
  static NvmlClockInfo clock_info = nullptr;
  static NvmlPState performance_state = nullptr;
  if (!tried) {
    tried = true;
    void* nvml = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!nvml) return false;
    auto init = reinterpret_cast<NvmlInit>(dlsym(nvml, "nvmlInit_v2"));
    auto by_index =
        reinterpret_cast<NvmlHandleByIndex>(dlsym(nvml, "nvmlDeviceGetHandleByIndex_v2"));
    clock_info = reinterpret_cast<NvmlClockInfo>(dlsym(nvml, "nvmlDeviceGetClockInfo"));
    performance_state =
        reinterpret_cast<NvmlPState>(dlsym(nvml, "nvmlDeviceGetPerformanceState"));
    if (!init || !by_index || !clock_info || !performance_state || init() != 0 ||
        by_index(0, &device) != 0) {
      device = nullptr;
    }
  }
  if (!device) return false;
  constexpr int kClockGraphics = 0, kClockMemory = 2;  // nvmlClockType_t
  return clock_info(device, kClockMemory, &memory_mhz) == 0 &&
         clock_info(device, kClockGraphics, &graphics_mhz) == 0 &&
         performance_state(device, &pstate) == 0;
}

}  // namespace ge
