// A stand-in for vulkan-1.dll. libmpv-2.dll cannot be loaded without a file of that name, but only
// graphics drivers bring the real one, so SyncPlay would not start on a PC with a basic driver.
// We draw with Direct3D 11 only; here every question gets the answer "there is no Vulkan".
// Exactly what libmpv imports (dumpbin /imports:vulkan-1.dll). x64: the arguments can be left out.

#define FAILED_ (-3) // VK_ERROR_INITIALIZATION_FAILED
#define EXPORT extern "C" __declspec(dllexport)

EXPORT void* vkGetInstanceProcAddr(void) { return 0; }
EXPORT int vkEnumeratePhysicalDevices(void) { return FAILED_; }
EXPORT int vkCreateDisplayPlaneSurfaceKHR(void) { return FAILED_; }
EXPORT int vkGetDisplayModePropertiesKHR(void) { return FAILED_; }
EXPORT int vkGetDisplayPlaneSupportedDisplaysKHR(void) { return FAILED_; }
EXPORT int vkGetPhysicalDeviceDisplayPlanePropertiesKHR(void) { return FAILED_; }
EXPORT int vkGetPhysicalDeviceDisplayPropertiesKHR(void) { return FAILED_; }
EXPORT void vkGetPhysicalDeviceProperties(void) {}
EXPORT void vkGetPhysicalDeviceProperties2(void) {}
