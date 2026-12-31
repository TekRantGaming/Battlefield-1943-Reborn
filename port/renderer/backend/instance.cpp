// The Vulkan loader, the instance, its messages and the window surface (task T-0153).
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // getenv
#endif
#include "backend.h"
#include "trail.h"
#include "pretend.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

namespace bf::render::backend {

namespace {

void default_log(int level, const char* text) {
  static const char* const kLevels[] = {"info", "warning", "error"};
  std::fprintf(stderr, "[backend %s] %s\n", kLevels[level < 0 ? 0 : level > 2 ? 2 : level], text);
}

std::atomic<LogFunction> g_log{default_log};

void* open_library() {
#if defined(_WIN32)
  return reinterpret_cast<void*>(LoadLibraryA("vulkan-1.dll"));
#else
  void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!library) library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  return library;
#endif
}

void close_library(void* library) {
  if (!library) return;
#if defined(_WIN32)
  FreeLibrary(reinterpret_cast<HMODULE>(library));
#else
  dlclose(library);
#endif
}

PFN_vkGetInstanceProcAddr find_entry(void* library) {
#if defined(_WIN32)
  return reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library), "vkGetInstanceProcAddr")));
#else
  return reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
}

// A caller that takes the text says it itself: one that tries again and again would fill the log.
bool fail(std::string* error, const std::string& text) {
  if (error) *error = text;
  else log(2, "%s", text.c_str());
  return false;
}

bool has_extension(const std::vector<VkExtensionProperties>& list, const char* name) {
  for (const VkExtensionProperties& e : list)
    if (std::strcmp(e.extensionName, name) == 0) return true;
  return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                          VkDebugUtilsMessageTypeFlagsEXT types,
                                          const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
  if (types & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) {
    trail_bound(data);
    return VK_FALSE;
  }
  Instance* instance = static_cast<Instance*>(user);
  const char* text = data && data->pMessage ? data->pMessage : "";
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    instance->errors.fetch_add(1);
    log(2, "vulkan: %s", text);
  } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
    instance->warnings.fetch_add(1);
    log(1, "vulkan: %s", text);
  }
  return VK_FALSE;
}

}  // namespace

void set_log(LogFunction function) { g_log.store(function ? function : default_log); }

void log(int level, const char* format, ...) {
  char text[2048];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  g_log.load()(level, text);
}

const char* result_name(VkResult result) {
  switch (result) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_EVENT_SET: return "VK_EVENT_SET";
    case VK_EVENT_RESET: return "VK_EVENT_RESET";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    default: return "VkResult";
  }
}

// ---------------------------------------------------------------------------------------------------------------

bool Instance::create(const InstanceConfig& config, std::string* error) {
  destroy();
  library_ = open_library();
  if (!library_) return fail(error, "no Vulkan loader (vulkan-1.dll or libvulkan.so.1)");
  PFN_vkGetInstanceProcAddr entry = find_entry(library_);
  if (!entry) return fail(error, "the Vulkan loader has no vkGetInstanceProcAddr");

  fn = Functions{};
#define BF_VK_GLOBAL(name) fn.name = reinterpret_cast<PFN_##name>(entry(VK_NULL_HANDLE, #name));
#define BF_VK_INSTANCE(name)
#define BF_VK_INSTANCE_OPTIONAL(name)
#define BF_VK_DEVICE(name)
#define BF_VK_DEVICE_OPTIONAL(name)
#define BF_VK_DEVICE_ALIAS(name, alias, minor)
#include "functions.inc"
  if (!fn.vkCreateInstance || !fn.vkEnumerateInstanceExtensionProperties || !fn.vkEnumerateInstanceLayerProperties)
    return fail(error, "the Vulkan loader lacks a global function");

  loader_api = VK_API_VERSION_1_0;
  if (fn.vkEnumerateInstanceVersion) fn.vkEnumerateInstanceVersion(&loader_api);
  if (VK_API_VERSION_MAJOR(loader_api) == 1 && VK_API_VERSION_MINOR(loader_api) < 1)
    return fail(error, "the Vulkan loader supports only 1.0; the backend needs 1.1");
  api = loader_api < config.max_api ? loader_api : config.max_api;
  api = VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), 0);

  uint32_t count = 0;
  fn.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  if (count) fn.vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
  extensions.resize(count);

  count = 0;
  fn.vkEnumerateInstanceLayerProperties(&count, nullptr);
  std::vector<VkLayerProperties> layers(count);
  if (count) fn.vkEnumerateInstanceLayerProperties(&count, layers.data());
  layers.resize(count);

  static const char kValidation[] = "VK_LAYER_KHRONOS_validation";
  validation_present = false;
  for (const VkLayerProperties& l : layers)
    if (std::strcmp(l.layerName, kValidation) == 0) validation_present = true;
  const char* const asked = std::getenv("BF_RENDER_VALIDATION");  // for every program that has this backend
  const bool wanted = config.validation || (asked && *asked && *asked != '0');
  validation = wanted && validation_present;
  if (wanted && !validation_present)
    log(1, "the validation layer %s is not on this PC: running without it", kValidation);

  std::vector<const char*> enabled;
  debug_utils = (config.debug_utils || config.addresses || validation) && has_extension(extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  if (debug_utils) enabled.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  surface = config.surfaces && has_extension(extensions, VK_KHR_SURFACE_EXTENSION_NAME);
  surface_win32 = surface_xcb = surface_wayland = false;
  surface_capabilities_2 = surface && has_extension(extensions, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
  if (surface_capabilities_2) enabled.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
  if (surface) {
    enabled.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(BF_VK_WIN32)
    surface_win32 = has_extension(extensions, VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    if (surface_win32) enabled.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif
#if defined(BF_VK_XCB)
    surface_xcb = has_extension(extensions, VK_KHR_XCB_SURFACE_EXTENSION_NAME);
    if (surface_xcb) enabled.push_back(VK_KHR_XCB_SURFACE_EXTENSION_NAME);
#endif
#if defined(BF_VK_WAYLAND)
    surface_wayland = has_extension(extensions, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
    if (surface_wayland) enabled.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
#endif
  }

  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = config.application;
  app.applicationVersion = 1;
  app.pEngineName = "bf1943 render layer";
  app.engineVersion = 1;
  app.apiVersion = api;

  // The messenger of the create call itself, so that messages of vkCreateInstance are counted too.
  VkDebugUtilsMessengerCreateInfoEXT messages{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
  messages.messageSeverity =
      VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  messages.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  if (config.addresses) {
    messages.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
    messages.messageType |= VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT;
  }
  messages.pfnUserCallback = on_message;
  messages.pUserData = this;

  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &app;
  info.enabledExtensionCount = uint32_t(enabled.size());
  info.ppEnabledExtensionNames = enabled.data();
  const char* const layer_names[] = {kValidation};
  if (validation) {
    info.enabledLayerCount = 1;
    info.ppEnabledLayerNames = layer_names;
  }
  if (debug_utils) info.pNext = &messages;
  const VkResult made = fn.vkCreateInstance(&info, nullptr, &handle);
  if (made != VK_SUCCESS) {
    handle = VK_NULL_HANDLE;
    return fail(error, std::string("vkCreateInstance failed: ") + result_name(made));
  }

  bool missing = false;
  std::string missing_names;
#define BF_VK_GLOBAL(name)
#define BF_VK_INSTANCE(name)                                                    \
  fn.name = reinterpret_cast<PFN_##name>(entry(handle, #name));                 \
  if (!fn.name) {                                                               \
    missing = true;                                                             \
    missing_names += " " #name;                                                 \
  }
#define BF_VK_INSTANCE_OPTIONAL(name) fn.name = reinterpret_cast<PFN_##name>(entry(handle, #name));
#define BF_VK_DEVICE(name)
#define BF_VK_DEVICE_OPTIONAL(name)
#define BF_VK_DEVICE_ALIAS(name, alias, minor)
#include "functions.inc"
  if (missing) {
    destroy();
    return fail(error, "the Vulkan instance lacks:" + missing_names);
  }
  if (!pretend(fn, config.pretend, error)) {
    destroy();
    return false;
  }

  if (debug_utils && fn.vkCreateDebugUtilsMessengerEXT) {
    if (fn.vkCreateDebugUtilsMessengerEXT(handle, &messages, nullptr, &messenger_) != VK_SUCCESS)
      messenger_ = VK_NULL_HANDLE;
  }
  log(0, "Vulkan instance %u.%u (loader %u.%u.%u), validation %s, debug utils %s", VK_API_VERSION_MAJOR(api),
      VK_API_VERSION_MINOR(api), VK_API_VERSION_MAJOR(loader_api), VK_API_VERSION_MINOR(loader_api),
      VK_API_VERSION_PATCH(loader_api), validation ? "on" : validation_present ? "off" : "absent",
      debug_utils ? "on" : "off");
  return true;
}

void Instance::destroy() {
  if (std::exchange(stays, false)) {
    messenger_ = VK_NULL_HANDLE;
    handle = VK_NULL_HANDLE;
    library_ = nullptr;
    return;
  }
  if (handle) {
    if (messenger_ && fn.vkDestroyDebugUtilsMessengerEXT) fn.vkDestroyDebugUtilsMessengerEXT(handle, messenger_, nullptr);
    messenger_ = VK_NULL_HANDLE;
    fn.vkDestroyInstance(handle, nullptr);
    handle = VK_NULL_HANDLE;
  }
  close_library(library_);
  library_ = nullptr;
}

// ---------------------------------------------------------------------------------------------------------------

void Surface::ask_window() const {
#if defined(BF_VK_WIN32)
  if (asks_window && window.kind == WindowKind::kWin32 && window.window) {
    GetPropW(static_cast<HWND>(window.window), L"bf");
  }
#endif
}

#if defined(BF_VK_WIN32)
// Whether the screen shows another desktop than the one of this thread. A locked PC's cannot even be opened.
static bool screen_is_away() {
  const HDESK shown = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!shown) return true;
  wchar_t its[64] = L"", ours[64] = L"";
  const BOOL known = GetUserObjectInformationW(shown, UOI_NAME, its, sizeof(its), nullptr) &&
                     GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, ours, sizeof(ours), nullptr);
  CloseDesktop(shown);
  return known && lstrcmpiW(its, ours) != 0;
}
#endif

#if defined(BF_VK_WIN32)
static std::atomic<int> g_screen{-1};

static ULONG CALLBACK told_of_screen(PVOID, ULONG kind, PVOID setting) {
  const auto* const said = static_cast<const POWERBROADCAST_SETTING*>(setting);
  DWORD state = 0;
  if (kind == PBT_POWERSETTINGCHANGE && said && said->DataLength == sizeof(state)) {
    std::memcpy(&state, said->Data, sizeof(state));
    g_screen = int(state);
  }
  return ERROR_SUCCESS;
}
#endif

void ask_for_screen() {
#if defined(BF_VK_WIN32)
  static std::atomic<bool> asked{false};
  if (asked.exchange(true)) return;
  static constexpr GUID kDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
  static struct {  // DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS
    ULONG(CALLBACK* told)(PVOID, ULONG, PVOID);
    PVOID context;
  } to{told_of_screen, nullptr};
  using Ask = DWORD(WINAPI*)(LPCGUID, DWORD, HANDLE, PVOID*);
  const HMODULE power = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  const Ask ask =
      power ? reinterpret_cast<Ask>(reinterpret_cast<void*>(GetProcAddress(power, "PowerSettingRegisterNotification")))
            : nullptr;
  static PVOID kept = nullptr;  // for the rest of the program
  if (ask) ask(&kDisplayState, 2 /* DEVICE_NOTIFY_CALLBACK */, &to, &kept);  // tells the state at once
#endif
}

int screen_state() {
  if (pretend_screen_off()) return 0;
#if defined(BF_VK_WIN32)
  return g_screen.load(std::memory_order_relaxed);
#else
  return -1;
#endif
}

bool window_is_seen(void* window) {
#if defined(BF_VK_WIN32)
  const HWND ours = static_cast<HWND>(window);
  return pretend_seen() || !IsWindow(ours) || (IsWindowVisible(ours) && !IsIconic(ours) && !screen_is_away());
#else
  (void)window;
  return true;
#endif
}

Surface::State Surface::state() const {
  State s;
#if defined(BF_VK_WIN32)
  if (const HWND ours = window.kind == WindowKind::kWin32 ? static_cast<HWND>(window.window) : nullptr) {
    RECT client{};
    s.known = true;
    s.shown = IsWindowVisible(ours);
    s.minimized = IsIconic(ours);
    s.front = GetForegroundWindow() == ours;
    s.away = screen_is_away();
    if (GetClientRect(ours, &client)) {
      s.width = uint32_t(client.right), s.height = uint32_t(client.bottom);
      POINT middle{client.right / 2, client.bottom / 2};
      if (ClientToScreen(ours, &middle)) {
        const HWND there = WindowFromPoint(middle);
        s.covered = !there || GetAncestor(there, GA_ROOT) != GetAncestor(ours, GA_ROOT);
      }
    }
  }
#endif
  return s;
}

bool Surface::create(Instance& instance, const Window& from, std::string* error) {
  destroy();
  instance_ = &instance;
  window = from;
  if (!instance.surface) return fail(error, "the instance has no VK_KHR_surface");
  VkResult made = VK_ERROR_EXTENSION_NOT_PRESENT;
  switch (from.kind) {
#if defined(BF_VK_WIN32)
    case WindowKind::kWin32: {
      if (!instance.surface_win32 || !instance.fn.vkCreateWin32SurfaceKHR) break;
      VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
      info.hinstance = static_cast<HINSTANCE>(from.display);
      info.hwnd = static_cast<HWND>(from.window);
      made = instance.fn.vkCreateWin32SurfaceKHR(instance.handle, &info, nullptr, &handle);
      break;
    }
#endif
#if defined(BF_VK_XCB)
    case WindowKind::kXcb: {
      if (!instance.surface_xcb || !instance.fn.vkCreateXcbSurfaceKHR) break;
      VkXcbSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
      info.connection = static_cast<xcb_connection_t*>(from.display);
      info.window = xcb_window_t(from.xcb_window);
      made = instance.fn.vkCreateXcbSurfaceKHR(instance.handle, &info, nullptr, &handle);
      break;
    }
#endif
#if defined(BF_VK_WAYLAND)
    case WindowKind::kWayland: {
      if (!instance.surface_wayland || !instance.fn.vkCreateWaylandSurfaceKHR) break;
      VkWaylandSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
      info.display = static_cast<wl_display*>(from.display);
      info.surface = static_cast<wl_surface*>(from.window);
      made = instance.fn.vkCreateWaylandSurfaceKHR(instance.handle, &info, nullptr, &handle);
      break;
    }
#endif
    default:
      break;
  }
  if (made != VK_SUCCESS) {
    handle = VK_NULL_HANDLE;
    return fail(error, std::string("no surface for this window: ") + result_name(made));
  }
  return true;
}

bool Surface::remake(std::string* error) {
  if (!instance_) return fail(error, "no surface to make again");
  const Window same = window;
  return create(*instance_, same, error);
}

void Surface::destroy() {
  if (handle && instance_ && instance_->handle && instance_->fn.vkDestroySurfaceKHR)
    instance_->fn.vkDestroySurfaceKHR(instance_->handle, handle, nullptr);
  handle = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------------------------------------------

std::vector<int32_t> order_physical_devices(const std::vector<Candidate>& candidates, int32_t wanted) {
  // DiligentCore's priorities. Of two that are alike the first one comes first.
  auto priority = [&](int32_t i) {
    if (i == wanted) return 4;
    if (candidates[size_t(i)].layered) return -1;
    switch (candidates[size_t(i)].type) {
      case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 3;
      case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 2;
      case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
      default: return 0;
    }
  };
  std::vector<int32_t> order;
  for (size_t i = 0; i < candidates.size(); ++i)
    if (candidates[i].graphics_and_compute) order.push_back(int32_t(i));
  std::stable_sort(order.begin(), order.end(), [&](int32_t a, int32_t b) { return priority(a) > priority(b); });
  return order;
}

}  // namespace bf::render::backend
