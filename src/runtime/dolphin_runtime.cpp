#include "moderngekko/runtime.hpp"
#include "moderngekko/game_id.hpp"

#include "AudioCommon/AudioCommon.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/HookableEvent.h"
#include "Common/StringUtil.h"
#include "Core/Boot/Boot.h"
#include "Core/Boot/BootManager.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/StaticRecompSettings.h"
#include "Core/Config/WiimoteSettings.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/GBACore.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/GCPadEmu.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/SI/SI.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/Wiimote.h"
#include "Core/Host.h"
#include "Core/NetPlay/NetPlayClient.h"
#include "Core/PowerPC/JitInterface.h"
#include "Core/PowerPC/MMU.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/State.h"
#include "Core/System.h"
#include "DiscIO/RiivolutionPatcher.h"
#include "DolphinNoGUI/Platform.h"
#include "InputCommon/ControllerEmu/ControlGroup/ControlGroup.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/ControllerInterface/CoreDevice.h"
#include "InputCommon/ControllerInterface/Touch/InputOverrider.h"
#include "InputCommon/InputConfig.h"
#include "UICommon/UICommon.h"
#include "VideoCommon/FrameDumper.h"
#include "VideoCommon/PerformanceMetrics.h"
#include "VideoCommon/Present.h"
#include "VideoCommon/VideoEvents.h"
#include "VideoCommon/VideoConfig.h"
#include "automation_protocol.hpp"
#include "dolphin_runtime_internal.hpp"
#include "frontend_config.hpp"
#include "moderngekko/cpu_state.h"
#include "moderngekko/mod_loader.hpp"
#include "moderngekko/module_loader.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <fmt/format.h>
#include <functional>
#include <mutex>
#include <set>
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern "C" void colors_runtime_update_screen_size(unsigned int width,
                                                  unsigned int height);

namespace {
std::mutex s_runtime_mutex;
bool s_runtime_active = false;
Platform *s_platform = nullptr;
std::string s_window_title;
bool s_show_fps_in_title = true;
bool s_external_ui_common = false;
std::unique_ptr<BootSessionData> s_boot_session_data;
std::filesystem::path s_frontend_config_directory;
std::mutex s_frontend_config_mutex;
std::function<void(bool)> s_fullscreen_changed_callback;
std::function<void(bool)> s_stats_changed_callback;
std::atomic<unsigned long long> s_hle_virtual_ticks{0};
std::atomic<long long> s_hle_virtual_anchor_ns{0};

bool SaveRuntimeFrontendConfig(bool update_fullscreen, bool fullscreen,
                               bool update_stats, bool show_stats) {
  if (s_frontend_config_directory.empty())
    return false;
  std::scoped_lock lock(s_frontend_config_mutex);
  auto config =
      moderngekko::frontend::LoadConfig(s_frontend_config_directory, true);
  if (!config) {
    std::fprintf(stderr, "[config] could not load config.ini: %s\n",
                 config.error.c_str());
    return false;
  }
  if (update_fullscreen)
    config.fullscreen = fullscreen;
  if (update_stats)
    config.show_stats = show_stats;
  std::string error;
  if (!moderngekko::frontend::SaveConfig(s_frontend_config_directory, config,
                                         &error)) {
    std::fprintf(stderr, "[config] could not save config.ini: %s\n",
                 error.c_str());
    return false;
  }
  return true;
}

bool SaveRuntimeWindowSize(int width, int height) {
  if (s_frontend_config_directory.empty() || width <= 0 || height <= 0)
    return false;
  std::scoped_lock lock(s_frontend_config_mutex);
  auto config =
      moderngekko::frontend::LoadConfig(s_frontend_config_directory, true);
  if (!config)
    return false;
  if (config.width == width && config.height == height)
    return true;
  config.width = width;
  config.height = height;
  std::string error;
  if (!moderngekko::frontend::SaveConfig(s_frontend_config_directory, config,
                                         &error)) {
    std::fprintf(stderr, "[config] could not save window size: %s\n",
                 error.c_str());
    return false;
  }
  return true;
}

struct AntiAliasingSelection {
  unsigned int samples = 1;
  bool supersampling = false;
};

// The frontend stores canonical "None"/"MSAAxN"/"SSAAxN" strings, but accept
// lowercase as well for direct RuntimeConfig users.
AntiAliasingSelection ParseAntiAliasingSelection(std::string_view value) {
  AntiAliasingSelection selection;
  std::string lower(value);
  std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });

  bool supersampling = false;
  if (lower.starts_with("msaa")) {
    // Multisampling.
  } else if (lower.starts_with("ssaa")) {
    supersampling = true;
  } else {
    return selection;
  }

  std::string_view suffix(lower);
  suffix.remove_prefix(4);
  if (!suffix.empty() && suffix.front() == 'x')
    suffix.remove_prefix(1);
  unsigned int samples = 0;
  const auto parsed =
      std::from_chars(suffix.data(), suffix.data() + suffix.size(), samples);
  if (suffix.empty() || parsed.ec != std::errc{} ||
      parsed.ptr != suffix.data() + suffix.size() ||
      (samples != 2 && samples != 4 && samples != 8)) {
    return selection;
  }

  selection.samples = samples;
  selection.supersampling = supersampling;
  return selection;
}

std::string FormatWindowTitle(const std::string &title, double fps) {
  if (!std::isfinite(fps) || fps < 0.0)
    fps = 0.0;
  return fmt::format("{} | {:.1f} FPS", title, fps);
}

PowerPC::CPUCore SelectCPUCore() {
  static const bool static_recomp = [] {
    const char *v = std::getenv("MODERNGEKKO_STATICRECOMP");
    return !v || !*v || *v != '0';
  }();
  if (static_recomp)
    return PowerPC::CPUCore::StaticRecomp;
#ifdef _M_ARM_64
  return PowerPC::CPUCore::JITARM64;
#else
  return PowerPC::CPUCore::JIT64;
#endif
}

// Static-recomp idle-loop skipping.
//
// A recompiled game runs its own OS scheduler, so when every guest thread is
// blocked (typically waiting for the next VI field or decrementer tick) the
// CPU sits in the kernel's idle thread spinning on __OSReschedule.  Emulating
// that spin consumes the whole host core for no guest progress: the runtime
// reaches the frame deadline by brute force instead of letting CoreTiming fast
// forward to the next scheduled event.  Pointing the chassis at the idle
// loop's post-reschedule PC turns those spins into CoreTiming::Idle() skips.
//
// The value is per-title (it names an address in the game image).  Sonic
// Colors is the in-tree target; other titles can set COLORS_IDLE_PC (hex or
// decimal, 0 disables) without a rebuild.
u32 DefaultIdlePcForGame(const std::string &game_id) {
  if (moderngekko::IsSonicColorsDiscId(game_id))
    return 0x803EBF50u;
  return 0;
}

// Sonic Colors caps its frame loop at 30 Hz.  The published Action Replay code
// that lifts the cap is two byte writes:
//   008F2D97 00000001
//   0090DB0B 00000001
// The first address lies in the loaded game image; the second is past the
// image's BSS, inside runtime heap state.  That is why the code has to be
// applied again on every VI field instead of once at boot.
constexpr u32 COLORS_60FPS_WRITES[] = {0x808F2D97u, 0x8090DB0Bu};

// The game's update step computes dt = wait_fields / float_at(0x808F2D90) and
// stores the result at 0x808F2D98.  At the native 60 fps cadence wait_fields
// is forced to 1 and the divisor is 60, so every update advances 1/60 s.
// Feeding the measured field time into that divisor keeps the guest simulation
// at real-time speed whether the VI field rate is below or above 60 Hz.  Small
// frame-to-frame timing jitter is filtered so gameplay stays smooth, while
// genuine frame-rate changes snap immediately to avoid speed spikes.
constexpr u32 COLORS_DT_DIVISOR_ADDRESS = 0x808F2D90u;
constexpr u32 COLORS_DT_VALUE_ADDRESS = 0x808F2D98u;
constexpr double COLORS_DT_TICKS_PER_SECOND = 729000000.0;
constexpr double COLORS_DT_NOMINAL_FRAME_SECONDS = 1.0 / 60.0;
constexpr double COLORS_DT_MIN_FRAME_SECONDS = 1.0 / 1000.0;
constexpr double COLORS_DT_MAX_FRAME_SECONDS = 0.25;
constexpr double COLORS_DT_SMOOTHING = 0.125;
constexpr double COLORS_DT_SNAP_RATIO = 0.25;
constexpr long long COLORS_DT_MAX_EXTRAPOLATION_NS =
    static_cast<long long>(COLORS_DT_MAX_FRAME_SECONDS * 1000000000.0);

bool EnvBoolean(const char *name, bool fallback) {
  const char *raw = std::getenv(name);
  if (!raw || !*raw)
    return fallback;
  std::string value(raw);
  std::ranges::transform(value, value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  if (value == "0" || value == "false" || value == "no" || value == "off")
    return false;
  if (value == "1" || value == "true" || value == "yes" || value == "on")
    return true;
  return fallback;
}

// The config.ini value is the normal way to toggle the patch; COLORS_60FPS
// overrides it for scripts (the runner maps --60fps/--no-60fps onto it).
bool Colors60FpsEnabled(bool configured) {
  return EnvBoolean("COLORS_60FPS", configured);
}

// Forward the resolved config.ini widescreen_hack value to the recompiled
// module so its 2D UI/HUD HLE lays out sprites for the same mode Dolphin
// presents.  The module side can be disabled independently with
// COLORS_WIDESCREEN_HLE=0.
void PublishColorsWidescreenHack(bool enabled) {
  const char *value = enabled ? "1" : "0";
#ifdef _WIN32
  _putenv_s("COLORS_WIDESCREEN_HACK", value);
#else
  setenv("COLORS_WIDESCREEN_HACK", value, 1);
#endif
}

class ColorsSaveRedirectLoader final : public DiscIO::Riivolution::FileDataLoader {
public:
  explicit ColorsSaveRedirectLoader(std::string target_path)
      : m_target_path(std::move(target_path)) {}

  std::optional<u64> GetExternalFileSize(std::string_view) override {
    return std::nullopt;
  }
  std::vector<u8> GetFileContents(std::string_view) override { return {}; }
  std::vector<Node> GetFolderContents(std::string_view) override { return {}; }
  DiscIO::BuilderContentSource
  MakeContentSource(std::string_view, u64 external_offset, u64 external_size,
                    u64 disc_offset) override {
    return DiscIO::BuilderContentSource{disc_offset, external_size,
                                        DiscIO::ContentFixedByte{}};
  }
  std::optional<std::string>
  ResolveSavegameRedirectPath(std::string_view) override {
    return m_target_path;
  }

private:
  std::string m_target_path;
};

// Keep Sonic Colors saves in <user folder>/Saves rather than the Dolphin NAND
// title directory.  Routing through Dolphin's existing save-redirect support
// keeps every IOS filesystem operation (including deletes and directory scans)
// on the same host folder while preserving SNCE/SNCP/SNCJ title IDs.
bool ConfigureColorsSaveRedirect(BootParameters* boot, const std::string &game_id,
                                 const std::filesystem::path &user_directory) {
  if (!boot || !moderngekko::IsSonicColorsDiscId(game_id))
    return false;

  std::string user_root = File::GetUserPath(D_USER_IDX);
  if (user_root.empty())
    user_root = PathToString(user_directory);
  while (user_root.size() > 1 && user_root.back() == '/')
    user_root.pop_back();
  if (user_root.empty())
    return false;

  const std::string save_path =
      user_root == "/" ? "/Saves" : user_root + "/Saves";
  const std::string user_prefix = user_root == "/" ? "" : user_root;

  // Migrate saves from the previous user/Save directory, or from the legacy
  // user/Wii/title/.../data directory now that the Wii NAND lives in a
  // temporary workspace, before redirecting the filesystem.
  if (!File::IsDirectory(save_path)) {
    File::CreateDirs(save_path);
    bool migrated = false;
    const std::string previous_save_path = user_prefix + "/Save";
    if (File::IsDirectory(previous_save_path))
      migrated = File::Copy(previous_save_path, save_path);
    if (!migrated && game_id.size() >= 4) {
      const auto *id_bytes =
          reinterpret_cast<const unsigned char *>(game_id.data());
      const u32 title_low = (static_cast<u32>(id_bytes[0]) << 24) |
                            (static_cast<u32>(id_bytes[1]) << 16) |
                            (static_cast<u32>(id_bytes[2]) << 8) |
                            static_cast<u32>(id_bytes[3]);
      const std::string legacy_save_path =
          user_prefix + "/Wii/title/00010000/" +
          fmt::format("{:08x}", title_low) + "/data";
      if (File::IsDirectory(legacy_save_path))
        File::Copy(legacy_save_path, save_path);
    }
  }

  auto loader = std::make_shared<ColorsSaveRedirectLoader>(save_path);
  DiscIO::Riivolution::Patch patch;
  patch.m_id = "ColorsRecompSaveRedirect";
  patch.m_file_data_loader = std::move(loader);
  DiscIO::Riivolution::Savegame savegame;
  savegame.m_external = "Saves";
  savegame.m_clone = false;
  patch.m_savegame_patches.push_back(std::move(savegame));
  boot->riivolution_patches.push_back(std::move(patch));
  std::fprintf(stderr, "[save] redirecting game saves to %s\n",
               save_path.c_str());
  return true;
}

u32 ResolveIdlePc(const std::string &game_id) {
  const char *env = std::getenv("COLORS_IDLE_PC");
  if (env && *env) {
    char *end = nullptr;
    const unsigned long parsed = std::strtoul(env, &end, 0);
    return end != env ? static_cast<u32>(parsed) : 0;
  }

  // Keep the diagnostics faithful: a trace or lockstep replay observes the
  // per-dispatch / per-block schedule, which idle skipping would change.
  if (const char *trace = std::getenv("STATICRECOMP_TRACE_FILE");
      trace && *trace)
    return 0;
  if (std::getenv("STATICRECOMP_DISPATCH_SAMPLES"))
    return 0;
  if (const char *lockstep = std::getenv("STATICRECOMP_LOCKSTEP");
      lockstep && lockstep[0] != '0' && lockstep[0] != '\0')
    return 0;

  const u32 idle_pc = DefaultIdlePcForGame(game_id);
  if (idle_pc != 0) {
    // The module's batched dispatcher stops a batch at the same PC so the
    // chassis sees it and performs the skip.  Publish the resolved value so
    // both sides agree even when the default (not the environment) supplied it.
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", idle_pc);
#ifdef _WIN32
    _putenv_s("COLORS_IDLE_PC", buffer);
#else
    setenv("COLORS_IDLE_PC", buffer, 1);
#endif
  }
  return idle_pc;
}

// ---------------------------------------------------------------------------
// Automatic gamepad input
//
// Sonic Colors is a Wii title, but the recompiled runtime drives it through the
// emulated GameCube pad.  The emulated Wii Remote is a per-title default in
// Dolphin that the game would otherwise prefer; on this runtime it only adds
// input plumbing the title never needs.  Turning it off leaves the GameCube
// pad as the single controller, which is also what the keyboard defaults and
// NetPlay pad buffers expect.
//
// The GameCube pad's default profile is keyboard-only.  To let a user plug in
// an SDL gamepad without losing that keyboard profile, the SDL bindings are
// appended to each existing expression with the logical-or operator rather
// than replacing the expression or changing the pad's default device.
// ---------------------------------------------------------------------------

struct GamepadInputState {
  // Controller qualifier assigned to GameCube pad 1..4. Empty means free.
  std::array<std::string, 4> ports;
  // Every device we have ever auto-bound, so later hotplug events can remove
  // stale SDL terms without disturbing keyboard terms.
  std::set<std::string> auto_devices;
};

struct GamepadBinding {
  PadGroup group;
  std::string_view control;
  std::string_view sdl_control;
};

std::span<const GamepadBinding> GamepadBindings() {
  // Nintendo face-button layout: the physical south/west/east/north buttons
  // are A/B/X/Y. SDL's positional names keep this correct across devices.
  static constexpr std::array<GamepadBinding, 23> bindings{{
      {PadGroup::Buttons, GCPad::A_BUTTON, "Button S"},
      {PadGroup::Buttons, GCPad::B_BUTTON, "Button E"},
      {PadGroup::Buttons, GCPad::X_BUTTON, "Button W"},
      {PadGroup::Buttons, GCPad::Y_BUTTON, "Button N"},
      {PadGroup::Buttons, GCPad::Z_BUTTON, "Shoulder R"},
      {PadGroup::Buttons, GCPad::START_BUTTON, "Start"},
      {PadGroup::MainStick, "Up", "Left Y+"},
      {PadGroup::MainStick, "Down", "Left Y-"},
      {PadGroup::MainStick, "Left", "Left X-"},
      {PadGroup::MainStick, "Right", "Left X+"},
      {PadGroup::CStick, "Up", "Right Y+"},
      {PadGroup::CStick, "Down", "Right Y-"},
      {PadGroup::CStick, "Left", "Right X-"},
      {PadGroup::CStick, "Right", "Right X+"},
      {PadGroup::Triggers, GCPad::L_DIGITAL, "Trigger L"},
      {PadGroup::Triggers, GCPad::R_DIGITAL, "Trigger R"},
      {PadGroup::Triggers, GCPad::L_ANALOG, "Trigger L"},
      {PadGroup::Triggers, GCPad::R_ANALOG, "Trigger R"},
      {PadGroup::DPad, "Up", "Pad N"},
      {PadGroup::DPad, "Down", "Pad S"},
      {PadGroup::DPad, "Left", "Pad W"},
      {PadGroup::DPad, "Right", "Pad E"},
      {PadGroup::Rumble, "Motor", "Motor"},
  }};
  return bindings;
}

std::string QuoteControlExpression(std::string expression) {
  // Control names, and SDL device names, routinely contain spaces and
  // punctuation. Backticks are the expression parser's fully-qualified
  // control delimiter.
  std::ranges::replace(expression, '`', '\'');
  return "`" + expression + "`";
}

std::string MakeSdlControlExpression(const std::string &device,
                                     std::string_view control) {
  return QuoteControlExpression(device + ":" + std::string(control));
}

// Remove one exact top-level OR term, leaving every other term (including the
// keyboard defaults) byte-for-byte intact.
std::string RemoveExpressionTerm(const std::string &expression,
                                 const std::string &term) {
  std::vector<std::string> terms;
  std::size_t start = 0;
  while (true) {
    const std::size_t separator = expression.find(" | ", start);
    terms.push_back(expression.substr(
        start, separator == std::string::npos ? std::string::npos
                                              : separator - start));
    if (separator == std::string::npos)
      break;
    start = separator + 3;
  }

  std::erase(terms, term);

  std::string result;
  for (const std::string &part : terms) {
    if (!result.empty())
      result += " | ";
    result += part;
  }
  return result;
}

void ModifySdlBinding(ControllerEmu::ControlGroup *group,
                      std::string_view control_name, const std::string &device,
                      std::string_view sdl_control, bool add) {
  if (!group)
    return;

  for (const auto &control : group->controls) {
    if (std::string_view(control->name) != control_name)
      continue;

    const std::string binding =
        MakeSdlControlExpression(device, sdl_control);
    std::string expression = control->control_ref->GetExpression();
    if (add) {
      if (expression.find(binding) != std::string::npos)
        return;
      if (!expression.empty())
        expression += " | ";
      expression += binding;
    } else {
      expression = RemoveExpressionTerm(expression, binding);
    }
    control->control_ref->SetExpression(std::move(expression));
    return;
  }
}

void ApplyGamepadBindings(GCPad *pad, const std::string &device, bool add) {
  if (!pad)
    return;
  for (const GamepadBinding &binding : GamepadBindings()) {
    ModifySdlBinding(pad->GetGroup(binding.group), binding.control, device,
                     binding.sdl_control, add);
  }
}

std::vector<std::string> ConnectedSdlGamepads() {
  std::vector<std::string> devices;
  for (const auto &device : g_controller_interface.GetAllDevices()) {
    if (device->GetSource() != "SDL")
      continue;
    ciface::Core::DeviceQualifier qualifier;
    qualifier.FromDevice(device.get());
    devices.push_back(qualifier.ToString());
  }
  return devices;
}

void ApplyAutomaticGamepadMappings(GamepadInputState &state) {
  if (!Pad::IsInitialized())
    return;

  InputConfig *config = Pad::GetConfig();
  if (!config)
    return;

  const std::vector<std::string> gamepads = ConnectedSdlGamepads();

  // Free the ports of controllers that are no longer connected.
  for (std::string &assigned : state.ports) {
    if (!assigned.empty() &&
        std::ranges::find(gamepads, assigned) == gamepads.end())
      assigned.clear();
  }

  // Remember every device we have bound so old SDL terms can be removed later.
  for (const std::string &device : gamepads)
    state.auto_devices.insert(device);

  // Assign newly connected controllers to the lowest free port. Existing
  // assignments are preserved, so connecting a second pad gives it port 2
  // instead of letting it (or the enumeration order) take over port 1.
  bool changed = false;
  for (const std::string &device : gamepads) {
    if (std::ranges::find(state.ports, device) != state.ports.end())
      continue;
    const auto free = std::ranges::find(state.ports, std::string{});
    if (free == state.ports.end())
      break;
    *free = device;
    changed = true;
  }

  // Rebuild the SDL terms on each pad: strip every auto-bound controller,
  // then add the one assigned to this port. Keyboard terms are never touched.
  const auto lock = ControllerEmu::EmulatedController::GetStateLock();
  const int pad_count =
      std::min<int>(config->GetControllerCount(),
                    static_cast<int>(state.ports.size()));
  for (int i = 0; i < pad_count; ++i) {
    auto *pad = static_cast<GCPad *>(config->GetController(i));
    if (!pad)
      continue;
    for (const std::string &device : state.auto_devices)
      ApplyGamepadBindings(pad, device, false);
    const std::string &assigned =
        state.ports[static_cast<std::size_t>(i)];
    if (!assigned.empty())
      ApplyGamepadBindings(pad, assigned, true);
    pad->UpdateReferences(g_controller_interface);
  }

  if (changed) {
    for (std::size_t i = 0; i < state.ports.size(); ++i) {
      if (!state.ports[i].empty())
        std::fprintf(stderr, "[input] gamepad port %zu: %s\n", i + 1,
                     state.ports[i].c_str());
    }
  }
}

void DisableVirtualWiimotes() {
  for (int i = 0; i < 5; ++i)
    Config::SetBase(Config::GetInfoForWiimoteSource(i), WiimoteSource::None);
  std::fprintf(stderr,
               "[input] virtual Wii Remote disabled; using the GameCube pad\n");
}

void EnableGameCubePadPorts() {
  // Dolphin only plugs a GameCube pad into SI channel 0 by default; channels
  // 1-3 are left empty.  The game cannot see a pad on ports 2-4 until the
  // matching SI device exists, even when the GCPad config is fully bound.
  for (int i = 0; i < 4; ++i)
    Config::SetBase(Config::GetInfoForSIDevice(i),
                    SerialInterface::SIDEVICE_GC_CONTROLLER);
  std::fprintf(stderr,
               "[input] GameCube pad ports 1-4 enabled on the serial interface\n");
}
} // namespace

std::vector<std::string> Host_GetPreferredLocales() { return {}; }
void Host_PPCSymbolsChanged() {}
void Host_PPCBreakpointsChanged() {}
bool Host_UIBlocksControllerState() { return false; }
void Host_Message(HostMessageID id) {
  if (id == HostMessageID::WMUserStop && s_platform)
    s_platform->Stop();
}
void Host_UpdateTitle(const std::string &) {
  if (!s_platform)
    return;

  std::string title = s_window_title;
  if (s_show_fps_in_title &&
      s_platform->GetWindowSystemInfo().type != WindowSystemType::Headless)
    title = FormatWindowTitle(
        title, Core::System::GetInstance().GetPerfMetrics().GetFPS());
  s_platform->SetTitle(title);
}
void Host_UpdateDisasmDialog() {}
void Host_JitCacheInvalidation() {}
void Host_JitProfileDataWiped() {}
void Host_RequestRenderWindowSize(int, int) {}
bool Host_RendererHasFocus() {
  return !s_platform || s_platform->IsWindowFocused();
}
bool Host_RendererHasFullFocus() { return Host_RendererHasFocus(); }
bool Host_RendererIsFullscreen() {
  return s_platform && s_platform->IsWindowFullscreen();
}
void Host_FullscreenChanged(bool fullscreen) {
  if (s_fullscreen_changed_callback)
    s_fullscreen_changed_callback(fullscreen);
  SaveRuntimeFrontendConfig(true, fullscreen, false, false);
}
void Host_ToggleStats() {
  const bool enabled = !Config::Get(Config::GFX_SHOW_FPS);
  Config::SetBase(Config::GFX_SHOW_FPS, enabled);
  Config::SetBase(Config::GFX_SHOW_VPS, enabled);
  Config::SetBase(Config::GFX_SHOW_SPEED, enabled);
  Config::SetBase(Config::GFX_SHOW_INTERNAL_RESOLUTION, enabled);
  if (s_stats_changed_callback)
    s_stats_changed_callback(enabled);
  SaveRuntimeFrontendConfig(false, false, true, enabled);
}
bool Host_TASInputHasFocus() { return false; }
void Host_YieldToUI() {}
void Host_TitleChanged() {}
void Host_UpdateDiscordClientID(const std::string &) {}
bool Host_UpdateDiscordPresenceRaw(const std::string &, const std::string &,
                                   const std::string &, const std::string &,
                                   const std::string &, const std::string &,
                                   std::int64_t, std::int64_t, int, int) {
  return false;
}
std::unique_ptr<GBAHostInterface>
Host_CreateGBAHost(std::weak_ptr<HW::GBA::Core>) {
  return nullptr;
}

namespace moderngekko {
namespace {
struct RuntimeAutomationState
{
  mutable std::mutex mutex;
  std::atomic<std::uint64_t> frame_count{0};
  std::atomic<std::uint64_t> present_count{0};
  std::uint64_t processed_commands = 0;
  std::string last_command;
  std::string last_error;
};

void EnsureAutomationDirectories(const std::filesystem::path& root)
{
  if (root.empty())
    return;
  std::error_code ec;
  std::filesystem::create_directories(root / "commands", ec);
  std::filesystem::create_directories(root / "processed", ec);
  std::filesystem::create_directories(root / "failed", ec);
}

void SetAutomationError(RuntimeAutomationState& state, std::string message)
{
  std::lock_guard lock(state.mutex);
  state.last_error = std::move(message);
}

void MarkAutomationCommand(RuntimeAutomationState& state, std::string command_name)
{
  std::lock_guard lock(state.mutex);
  ++state.processed_commands;
  state.last_command = std::move(command_name);
  state.last_error.clear();
}

void ClearAutomationPad(int port)
{
  for (int control = static_cast<int>(ciface::Touch::FIRST_GC_CONTROL);
       control <= static_cast<int>(ciface::Touch::LAST_WII_CONTROL); ++control)
  {
    ciface::Touch::SetControlState(
        port, static_cast<ciface::Touch::ControlID>(control), 0.0);
  }
}

void ApplyAutomationPad(const automation::PadState& pad)
{
  ClearAutomationPad(pad.port);
  for (std::size_t index = 0; index < pad.controls.size(); ++index)
  {
    ciface::Touch::SetControlState(
        pad.port,
        static_cast<ciface::Touch::ControlID>(
            static_cast<int>(ciface::Touch::FIRST_GC_CONTROL) +
            static_cast<int>(index)),
        pad.controls[index]);
  }
}

std::filesystem::path NormalizeScreenshotPath(const std::filesystem::path& path)
{
  if (!path.has_extension())
    return path.string() + ".png";
  return path;
}

void SaveAutomationScreenshot(const std::filesystem::path& path)
{
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  const Core::CPUThreadGuard guard(Core::System::GetInstance());
  if (g_frame_dumper)
    g_frame_dumper->SaveScreenshot(path.string());
}

std::optional<RuntimeError> ReadAutomationMemory(const std::filesystem::path& path, u32 address,
                                                 u32 size)
{
  auto& system = Core::System::GetInstance();
  const Core::CPUThreadGuard guard(system);
  const u8* source = system.GetMemory().GetPointerForRange(address, size);
  if (!source)
  {
    return RuntimeError{RuntimeErrorCode::InvalidState,
                        fmt::format("guest range {:#010x}+{} is not readable", address, size)};
  }

  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec)
  {
    return RuntimeError{RuntimeErrorCode::InitializationFailed,
                        "could not create memory output directory: " + ec.message()};
  }

  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output)
  {
    return RuntimeError{RuntimeErrorCode::InitializationFailed,
                        "could not open memory output file"};
  }
  output.write(reinterpret_cast<const char*>(source), size);
  if (!output)
  {
    return RuntimeError{RuntimeErrorCode::InitializationFailed,
                        "could not write memory output file"};
  }
  return {};
}

std::optional<RuntimeError> WriteAutomationMemory(u32 address,
                                                  const std::vector<std::uint8_t>& data)
{
  auto& system = Core::System::GetInstance();
  const Core::CPUThreadGuard guard(system);
  if (!system.GetMemory().GetPointerForRange(address, data.size()))
  {
    return RuntimeError{
        RuntimeErrorCode::InvalidState,
        fmt::format("guest range {:#010x}+{} is not writable", address, data.size())};
  }
  system.GetMemory().CopyToEmu(address, data.data(), data.size());
  return {};
}

std::optional<RuntimeError> ApplyAutomationCommand(Runtime& runtime,
                                                   RuntimeAutomationState& state,
                                                   const automation::Command& command,
                                                   std::stop_token stop_token)
{
  auto& system = Core::System::GetInstance();
  switch (command.type)
  {
  case automation::CommandType::Pad:
    ApplyAutomationPad(command.pad);
    break;
  case automation::CommandType::PadFrames:
  {
    if (Core::GetState(system) != Core::State::Running)
    {
      return RuntimeError{RuntimeErrorCode::InvalidState,
                          "pad_frames requires a running emulated core"};
    }
    std::uint64_t first_frame = state.frame_count.load(std::memory_order_relaxed);
    ApplyAutomationPad(command.pad);
    while (!stop_token.stop_requested())
    {
      const std::uint64_t current_frame =
          state.frame_count.load(std::memory_order_relaxed);
      if (current_frame < first_frame)
        first_frame = current_frame;
      else if (current_frame - first_frame >= command.frames)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ClearAutomationPad(command.pad.port);
    break;
  }
  case automation::CommandType::ClearPad:
    ClearAutomationPad(command.pad.port);
    break;
  case automation::CommandType::Pause:
    if (auto error = runtime.Pause())
      return error;
    break;
  case automation::CommandType::Resume:
    if (auto error = runtime.Resume())
      return error;
    break;
  case automation::CommandType::SaveState:
    std::filesystem::create_directories(command.path.parent_path());
    State::SaveAs(system, command.path.string());
    break;
  case automation::CommandType::LoadState:
    State::LoadAs(system, command.path.string());
    break;
  case automation::CommandType::Screenshot:
    SaveAutomationScreenshot(NormalizeScreenshotPath(command.path));
    break;
  case automation::CommandType::ReadMemory:
    if (auto error = ReadAutomationMemory(command.path, command.address, command.size))
      return error;
    break;
  case automation::CommandType::WriteMemory:
    if (auto error = WriteAutomationMemory(command.address, command.data))
      return error;
    break;
  case automation::CommandType::Stop:
    runtime.RequestStop();
    break;
  }
  MarkAutomationCommand(state, command.source_name);
  return {};
}

bool AutomationCommandNeedsReadyCore(automation::CommandType type)
{
  switch (type)
  {
  case automation::CommandType::Pause:
  case automation::CommandType::Resume:
  case automation::CommandType::SaveState:
  case automation::CommandType::LoadState:
  case automation::CommandType::Screenshot:
  case automation::CommandType::ReadMemory:
  case automation::CommandType::WriteMemory:
  case automation::CommandType::PadFrames:
    return true;
  case automation::CommandType::Pad:
  case automation::CommandType::ClearPad:
  case automation::CommandType::Stop:
    return false;
  }
  return true;
}

bool AutomationCoreIsReady()
{
  const auto state = Core::GetState(Core::System::GetInstance());
  return state == Core::State::Running || state == Core::State::Paused;
}

void MoveAutomationCommand(const std::filesystem::path& source, const std::filesystem::path& root,
                           const char* destination_directory)
{
  std::error_code ec;
  const std::filesystem::path destination =
      root / destination_directory / source.filename();
  std::filesystem::remove(destination, ec);
  ec.clear();
  std::filesystem::rename(source, destination, ec);
  if (ec)
  {
    ec.clear();
    std::filesystem::copy_file(source, destination,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (!ec)
      std::filesystem::remove(source, ec);
  }
}

template <typename ImplT>
void WriteAutomationStatus(const std::filesystem::path& root, ImplT& impl)
{
  automation::Status status;
  const auto core_state = impl.booted ? Core::GetState(Core::System::GetInstance())
                                      : Core::State::Uninitialized;
  status.state = core_state == Core::State::Paused
                     ? "paused"
                     : (core_state == Core::State::Running ? "running" : "stopped");
  status.booted = impl.booted;
  status.title = impl.title;
  status.game_id = impl.metadata.disc_id;
  status.game_name = impl.metadata.game_name;
  if (impl.booted)
  {
    const auto& perf = Core::System::GetInstance().GetPerfMetrics();
    status.fps = perf.GetFPS();
    status.vps = perf.GetVPS();
    status.speed = perf.GetSpeed();
  }
  status.frame_count =
      impl.automation_state.frame_count.load(std::memory_order_relaxed);
  status.present_count =
      impl.automation_state.present_count.load(std::memory_order_relaxed);
  {
    std::lock_guard lock(impl.automation_state.mutex);
    status.processed_commands = impl.automation_state.processed_commands;
    status.last_command = impl.automation_state.last_command;
    status.last_error = impl.automation_state.last_error;
  }

  const std::filesystem::path status_path = root / "status.txt";
  const std::filesystem::path temp_path = root / "status.tmp";
  std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
  output << automation::FormatStatus(status);
  output.close();
  std::error_code ec;
  std::filesystem::rename(temp_path, status_path, ec);
  if (ec)
  {
    ec.clear();
    std::filesystem::copy_file(temp_path, status_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    std::filesystem::remove(temp_path, ec);
  }
}

template <typename ImplT>
void AutomationLoop(Runtime& runtime, ImplT& impl, std::stop_token stop_token)
{
  const std::filesystem::path root = impl.config.automation.directory;
  if (root.empty())
    return;

  EnsureAutomationDirectories(root);
  auto next_status_write = std::chrono::steady_clock::now();
  while (!stop_token.stop_requested())
  {

    for (const auto& command_path : automation::ListCommandFiles(root / "commands"))
    {
      automation::Command command;
      std::string error;
      if (!automation::ParseCommandFile(command_path, &command, &error))
      {
        SetAutomationError(impl.automation_state,
                           command_path.filename().string() + ": " + error);
        MoveAutomationCommand(command_path, root, "failed");
        continue;
      }

      if (AutomationCommandNeedsReadyCore(command.type) && !AutomationCoreIsReady())
        break;

      if (!command.path.empty())
        command.path = automation::ResolveControlPath(root, command.path);

      if (auto runtime_error =
              ApplyAutomationCommand(runtime, impl.automation_state, command, stop_token))
      {
        SetAutomationError(impl.automation_state,
                           command.source_name + ": " + runtime_error->message);
        MoveAutomationCommand(command_path, root, "failed");
        continue;
      }

      MoveAutomationCommand(command_path, root, "processed");
    }

    const auto now = std::chrono::steady_clock::now();
    if (now >= next_status_write)
    {
      WriteAutomationStatus(root, impl);
      next_status_write = now + std::chrono::milliseconds(200);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  WriteAutomationStatus(root, impl);
}

}  // namespace

extern "C" unsigned long long colors_runtime_hle_virtual_ticks(void) {
  const unsigned long long anchor_ticks =
      s_hle_virtual_ticks.load(std::memory_order_acquire);
  if (anchor_ticks == 0)
    return 0;
  const long long anchor_ns =
      s_hle_virtual_anchor_ns.load(std::memory_order_acquire);
  if (anchor_ns <= 0)
    return anchor_ticks;
  const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now_ns <= anchor_ns)
    return anchor_ticks;
  const unsigned long long elapsed_ns =
      static_cast<unsigned long long>(now_ns - anchor_ns);
  // A gap means pause, state load or a host stall; keep the clock frozen until
  // the next VI field re-anchors it without flooding audio/movie playback.
  if (elapsed_ns > static_cast<unsigned long long>(COLORS_DT_MAX_EXTRAPOLATION_NS))
    return anchor_ticks;
  return anchor_ticks + (elapsed_ns * 729ull) / 1000000ull;
}

struct Runtime::Impl {
  ~Impl() {
    if (!writable_temp_root.empty())
      detail::CleanupRuntimeUserDataPaths(writable_temp_root);
  }

  RuntimeConfig config;
  GameMetadata metadata;
  std::string title;
  std::string writable_temp_root;
  std::unique_ptr<Platform> platform;
  std::unique_ptr<ModManager> mods;
  Common::EventHook state_hook;
  Common::EventHook gamepad_hotplug_hook;
  GamepadInputState gamepad_state;
  bool ui_initialized = false;
  bool controllers_initialized = false;
  bool booted = false;
  bool restore_fast_disc_speed = false;
  bool fast_disc_speed_had_current = false;
  bool fast_disc_speed_current = false;
  int last_present_width = 0;
  int last_present_height = 0;
  int pending_window_width = 0;
  int pending_window_height = 0;
  std::chrono::steady_clock::time_point pending_window_size_since{};
  bool window_size_pending = false;
  std::atomic<bool> running{false};
  RuntimeAutomationState automation_state;
  Common::EventHook present_hook;
  Common::EventHook cheat_hook;
  long long last_vi_field_ns = 0;
  bool have_last_vi_field_time = false;
  double smoothed_field_seconds = COLORS_DT_NOMINAL_FRAME_SECONDS;
  unsigned long long hle_virtual_ticks = 0;
  unsigned long long delta_trace_counter = 0;
  bool automation_registered = false;
  std::jthread automation_thread;
  std::jthread input_sync_thread;
};

namespace detail {
void SetExternalUICommon(bool external) {
  std::lock_guard lock(s_runtime_mutex);
  s_external_ui_common = external;
}

void SetBootSessionData(std::unique_ptr<BootSessionData> boot_session_data) {
  std::lock_guard lock(s_runtime_mutex);
  s_boot_session_data = std::move(boot_session_data);
}

std::string PrepareRuntimeUserDataPaths() {
  std::string temp_root = File::CreateTempDir();
  while (!temp_root.empty() && temp_root.back() == '/')
    temp_root.pop_back();
  if (temp_root.empty())
    return {};
  File::SetUserPath(D_WIIROOT_IDX, temp_root + "/Wii");
  File::SetUserPath(D_BACKUP_IDX, temp_root + "/Backup");
  File::SetUserPath(D_DUMP_IDX, temp_root + "/Dump");
  File::SetUserPath(D_GCUSER_IDX, temp_root + "/GC");
  return temp_root;
}

void ApplyRuntimeUserDataPaths(const std::string &temp_root) {
  if (temp_root.empty())
    return;
  Config::SetCurrent(Config::MAIN_FS_PATH, temp_root + "/Wii");
  Config::SetCurrent(Config::MAIN_DUMP_PATH, temp_root + "/Dump");
}

void CleanupRuntimeUserDataPaths(const std::string &temp_root) {
  if (!temp_root.empty())
    File::DeleteDirRecursively(temp_root);
}
} // namespace detail

ModuleSource ModuleSource::DynamicPath(std::filesystem::path path) {
  ModuleSource source;
  source.kind = Kind::DynamicPath;
  source.path = std::move(path);
  return source;
}

ModuleSource
ModuleSource::AttachedDescriptor(const ModernGekkoModuleDesc *descriptor) {
  ModuleSource source;
  source.kind = Kind::AttachedDescriptor;
  source.descriptor = descriptor;
  return source;
}

Runtime::Runtime(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}

RuntimeCreateResult Runtime::Create(RuntimeConfig config) {
  std::lock_guard lock(s_runtime_mutex);
  if (s_runtime_active)
    return {
        {},
        RuntimeError{RuntimeErrorCode::AlreadyActive,
                     "only one ModernGekko runtime may be active per process"}};

  // Publish this before validating/opening the module: module validation calls
  // staticrecomp_get_module(), which initialises the module-side HLE tables.
  const bool widescreen_hack = config.graphics.widescreen_hack;
  PublishColorsWidescreenHack(widescreen_hack);

  GameInspectResult inspected = InspectGame(config.game_root);
  if (!inspected)
    return {{}, RuntimeError{RuntimeErrorCode::InvalidGame, inspected.error}};

  const ModernGekkoModuleRequirements requirements = {
      MODERNGEKKO_CPU_ABI_VERSION, static_cast<std::uint32_t>(sizeof(CPUState)),
      inspected.metadata->disc_id.c_str()};
  ModuleLibrary validation_library;
  ModuleLoadResult module_result{};
  if (config.module.kind == ModuleSource::Kind::DynamicPath)
    module_result =
        validation_library.Open(config.module.path.string(), requirements);
  else if (config.module.kind == ModuleSource::Kind::AttachedDescriptor)
    module_result =
        validation_library.Attach(config.module.descriptor, requirements);
  else if (!config.allow_interpreter)
    return {
        {},
        RuntimeError{
            RuntimeErrorCode::ModuleRequired,
            "no native module was supplied; use allow_interpreter explicitly"}};

  if (config.module.kind != ModuleSource::Kind::None &&
      module_result.status != ModuleLoadStatus::Ok) {
    if (!config.allow_interpreter) {
      std::string message = "native module was rejected";
      if (module_result.status == ModuleLoadStatus::DescriptorRejected)
        message += ": " + std::string(moderngekko_module_status_string(
                              module_result.validation_status));
      return {
          {},
          RuntimeError{RuntimeErrorCode::ModuleRejected, std::move(message)}};
    }
    config.module = {};
  }
  validation_library.Close();

  auto impl = std::make_unique<Impl>();
  impl->config = std::move(config);
  impl->metadata = std::move(*inspected.metadata);
  impl->title = impl->config.window_title.value_or(
      "ModernGekko - " + impl->metadata.game_name + " [" +
      impl->metadata.disc_id + "]");
  impl->mods = std::make_unique<ModManager>();
  const ModLoadReport mod_report = impl->mods->LoadDirectories(
      impl->config.mod_directories, impl->metadata.disc_id);
  for (const ModLoadIssue &issue : mod_report.issues)
    std::fprintf(stderr, "mod rejected: %s: %s\n", issue.source.c_str(),
                 issue.message.c_str());
  for (const LoadedModInfo &mod : mod_report.loaded)
    std::fprintf(stderr, "mod loaded: %s %s\n", mod.id.c_str(),
                 mod.version.c_str());

  if (!s_external_ui_common) {
    UICommon::SetUserDirectory(impl->config.user_directory.string());
    impl->writable_temp_root = detail::PrepareRuntimeUserDataPaths();
    UICommon::Init();
    impl->ui_initialized = true;
    detail::ApplyRuntimeUserDataPaths(impl->writable_temp_root);
  }
  Config::SetBase(Config::MAIN_FULLSCREEN, impl->config.fullscreen);
  // DolphinNoGUI's fullscreen modes (including the Win32 WS_POPUP window) are
  // borderless windowed modes, never VK_EXT_full_screen_exclusive. Tell the
  // video backend so it does not create an application-controlled exclusive
  // swapchain that is never acquired (which presents a blank/white window on
  // some Windows Vulkan drivers).
  Config::SetBase(Config::GFX_BORDERLESS_FULLSCREEN, true);
  Config::SetBase(Config::GFX_VSYNC, impl->config.vsync);
  if (impl->config.window_width > 0 && impl->config.window_height > 0)
  {
    Config::SetBase(Config::MAIN_RENDER_WINDOW_WIDTH, impl->config.window_width);
    Config::SetBase(Config::MAIN_RENDER_WINDOW_HEIGHT, impl->config.window_height);
  }
  if (widescreen_hack) {
    Config::SetBase(Config::GFX_ASPECT_RATIO, AspectMode::Stretch);
    Config::SetBase(Config::GFX_WIDESCREEN_HACK, true);
  }
  Config::SetBase(Config::GFX_MODS_ENABLE, impl->config.graphics.graphics_mods);
  Config::SetBase(Config::GFX_HIRES_TEXTURES,
                  impl->config.graphics.custom_textures);
  Config::SetBase(Config::GFX_CACHE_HIRES_TEXTURES,
                  impl->config.graphics.custom_textures);
  std::fprintf(stderr, "[video] graphics mods %s; custom textures %s\n",
               impl->config.graphics.graphics_mods ? "enabled" : "disabled",
               impl->config.graphics.custom_textures ? "enabled" : "disabled");

  // Game stats
  Config::SetBase(Config::GFX_SHOW_FPS, impl->config.show_stats);
  Config::SetBase(Config::GFX_SHOW_VPS, impl->config.show_stats);
  Config::SetBase(Config::GFX_SHOW_SPEED, impl->config.show_stats);
  Config::SetBase(Config::GFX_SHOW_INTERNAL_RESOLUTION, impl->config.show_stats);
  
  // Hide Dolphin's on-screen notifications
  Config::SetBase(Config::MAIN_OSD_MESSAGES, false);

#if defined(HAVE_X11) && !defined(HAVE_WAYLAND)
  // The vendored fork no longer ships the Wayland platform; run through
  // XWayland rather than failing to start.
  if (impl->config.window_system == WindowSystem::Wayland) {
    std::fprintf(stderr,
                 "[runtime] the Wayland platform is not built; using X11 "
                 "(XWayland)\n");
    impl->config.window_system = WindowSystem::X11;
  }
#endif

  if (impl->config.headless)
    impl->platform = Platform::CreateHeadlessPlatform();
#ifdef _WIN32
  else
    impl->platform = Platform::CreateWin32Platform();
#endif
#ifdef MODERNGEKKO_HAVE_COCOA
  else impl->platform = Platform::CreateMacOSPlatform();
#endif
#ifdef HAVE_X11
  else if (impl->config.window_system != WindowSystem::Wayland) impl->platform =
      Platform::CreateX11Platform();
#endif
#ifdef HAVE_WAYLAND
  else if (impl->config.window_system != WindowSystem::X11) impl->platform =
      Platform::CreateWaylandPlatform();
#endif
  if (!impl->platform || !impl->platform->Init()) {
    if (impl->ui_initialized)
      UICommon::Shutdown();
    return {{},
            RuntimeError{RuntimeErrorCode::PlatformUnavailable,
                         "the requested Dolphin host platform is unavailable"}};
  }

  const WindowSystemInfo wsi = impl->platform->GetWindowSystemInfo();
  // The recompiled title runs on the emulated GameCube pad; keep the per-title
  // virtual Wii Remote out of the input path before Dolphin creates it, and
  // expose all four SI ports so pads 2-4 reach the game.
  DisableVirtualWiimotes();
  EnableGameCubePadPorts();
  UICommon::InitControllers(wsi);
  impl->controllers_initialized = true;
  // Append SDL bindings to the pad's keyboard defaults (never replacing them),
  // and do the same when a controller is plugged in later. The state keeps
  // each connected controller on the port it was first assigned to.
  ApplyAutomaticGamepadMappings(impl->gamepad_state);
  impl->gamepad_hotplug_hook =
      g_controller_interface.RegisterDevicesChangedCallback(
          [state = &impl->gamepad_state] { ApplyAutomaticGamepadMappings(*state); });
  EnsureAutomationDirectories(impl->config.automation.directory);
  if (!impl->config.automation.directory.empty()) {
    // Automated runs may not own the desktop focus; the pad override should
    // still reach the emulated console.
    Config::SetBase(Config::MAIN_INPUT_BACKGROUND_INPUT, true);
    for (int port = 0; port < 4; ++port)
    {
      ciface::Touch::RegisterGameCubeInputOverrider(port);
      for (int id = ciface::Touch::FIRST_GC_CONTROL; id <= ciface::Touch::LAST_GC_CONTROL; ++id)
        ciface::Touch::SetControlState(port, static_cast<ciface::Touch::ControlID>(id), 0.0);
      ciface::Touch::RegisterWiiInputOverrider(port);
      for (int id = ciface::Touch::FIRST_WII_CONTROL; id <= ciface::Touch::LAST_WII_CONTROL; ++id)
        ciface::Touch::SetControlState(port, static_cast<ciface::Touch::ControlID>(id), 0.0);
    }
    impl->automation_registered = true;
  }
  impl->platform->SetTitle(impl->title);

  Config::SetBase(Config::MAIN_CPU_CORE, SelectCPUCore());
  // Dolphin's "Enable Dual Core" speedhack: put the CPU and the video backend
  // on separate threads. The recompiled module runs as the CPU core, so it
  // stays on the CPU thread while the GPU thread consumes the FIFO in parallel.
  Config::SetBase(Config::MAIN_CPU_THREAD, true);
  std::fprintf(stderr, "[runtime] dual core enabled (separate CPU/GPU threads)\n");
  Config::SetBase(Config::MAIN_STATICRECOMP_IDLE_PC,
                  ResolveIdlePc(impl->metadata.disc_id));
  if (!impl->config.graphics.backend.empty())
    Config::SetBase(Config::MAIN_GFX_BACKEND, impl->config.graphics.backend);
  else if (impl->config.headless)
    Config::SetBase(Config::MAIN_GFX_BACKEND, std::string("Null"));
  Config::SetBase(Config::GFX_CROP_TO_ASPECT_RATIO, true);
  // Render the EFB at the window's draw-rectangle size, then apply the user's
  // fractional scale on top of it. This keeps the picture filling the window
  // while allowing e.g. 1080p at 80% to render internally at 1536x864.
  const float internal_resolution_scale =
      std::clamp(impl->config.graphics.internal_resolution_scale.value_or(1.0f),
                 0.5f, 2.0f);
  Config::SetBase(Config::GFX_EFB_SCALE, EFB_SCALE_EXACT_WINDOW);
  Config::SetBase(Config::GFX_EFB_SCALE_MULTIPLIER, internal_resolution_scale);
  std::fprintf(stderr, "[video] internal resolution: %.0f%% of window size\n",
               internal_resolution_scale * 100.0f);
  const AntiAliasingSelection anti_aliasing =
      ParseAntiAliasingSelection(impl->config.graphics.anti_aliasing);
  Config::SetBase(Config::GFX_MSAA, anti_aliasing.samples);
  Config::SetBase(Config::GFX_SSAA, anti_aliasing.supersampling);
  if (anti_aliasing.samples <= 1)
    std::fprintf(stderr, "[video] anti-aliasing: none\n");
  else
    std::fprintf(stderr, "[video] anti-aliasing: %ux %s\n",
                 anti_aliasing.samples,
                 anti_aliasing.supersampling ? "SSAA" : "MSAA");
  Config::SetBase(Config::GFX_SHADER_CACHE, true);
  Config::SetBase(Config::GFX_SHADER_COMPILATION_MODE,
                  ShaderCompilationMode::AsynchronousUberShaders);
  Config::SetBase(Config::GFX_WAIT_FOR_SHADERS_BEFORE_STARTING, true);
  const std::vector<std::string> audio_backends =
      AudioCommon::GetSoundBackends();
  if (impl->config.headless) {
    impl->config.audio.backend = BACKEND_NULLSOUND;
  } else if (impl->config.audio.backend.empty() ||
             !std::ranges::contains(audio_backends,
                                    impl->config.audio.backend)) {
    constexpr std::array preferred_backends = {
        BACKEND_CUBEB, BACKEND_PULSEAUDIO, BACKEND_ALSA};
    const auto preferred =
        std::ranges::find_if(preferred_backends, [&](const char *backend) {
          return std::ranges::contains(audio_backends, backend);
        });
    impl->config.audio.backend =
        preferred != preferred_backends.end() ? *preferred : BACKEND_NULLSOUND;
  }
  Config::SetBase(Config::MAIN_AUDIO_BACKEND, impl->config.audio.backend);
  if (impl->config.audio.mute)
    Config::SetBase(Config::MAIN_AUDIO_VOLUME, 0);
  Config::SetBase(Config::MAIN_INPUT_BACKGROUND_INPUT,
                  impl->config.input.background_input);

  // The StaticRecomp core now owns module loading: it reads
  // STATICRECOMP_MODULE, or falls back to the user directory's
  // StaticRecompModules/g<game id>_recomp.  Model the runtime's DynamicPath
  // source that way.
  if (impl->config.module.kind == ModuleSource::Kind::DynamicPath)
  {
    const std::string module_path = impl->config.module.path.string();
#ifdef _WIN32
    _putenv_s("STATICRECOMP_MODULE", module_path.c_str());
#else
    setenv("STATICRECOMP_MODULE", module_path.c_str(), 1);
#endif
  }
  else if (impl->config.module.kind == ModuleSource::Kind::AttachedDescriptor)
  {
    // An in-process descriptor cannot be handed to the dlopen-based core.
    return {{}, RuntimeError{RuntimeErrorCode::ModuleRejected,
                             "attached descriptors are not supported by this "
                             "StaticRecomp runtime build; use DynamicPath"}};
  }

  s_frontend_config_directory = impl->config.user_directory;
  s_fullscreen_changed_callback = [impl_ptr = impl.get()](bool fullscreen) {
    impl_ptr->config.fullscreen = fullscreen;
  };
  s_stats_changed_callback = [impl_ptr = impl.get()](bool show_stats) {
    impl_ptr->config.show_stats = show_stats;
  };
  s_runtime_active = true;
  s_platform = impl->platform.get();
  s_window_title = impl->title;
  s_show_fps_in_title = impl->config.show_fps_in_title;
  return {std::unique_ptr<Runtime>(new Runtime(std::move(impl))), {}};
}

Runtime::~Runtime() {
  RequestStop();
  // Drop the per-field cheat write before the CPU thread/core goes away.
  m_impl->cheat_hook = {};
  s_hle_virtual_ticks.store(0, std::memory_order_release);
  s_hle_virtual_anchor_ns.store(0, std::memory_order_release);
  StopAutomation();
  if (m_impl->booted) {
    Core::Stop(Core::System::GetInstance());
    Core::Shutdown(Core::System::GetInstance());
  }
  if (m_impl->automation_registered) {
    for (int port = 0; port < 4; ++port)
    {
      ciface::Touch::UnregisterGameCubeInputOverrider(port);
      ciface::Touch::UnregisterWiiInputOverrider(port);
    }
    m_impl->automation_registered = false;
  }
  m_impl->gamepad_hotplug_hook = {};
  m_impl->state_hook = {};
  if (m_impl->controllers_initialized)
    UICommon::ShutdownControllers();
  if (m_impl->ui_initialized)
    UICommon::Shutdown();
  std::lock_guard lock(s_runtime_mutex);
  s_platform = nullptr;
  s_fullscreen_changed_callback = {};
  s_stats_changed_callback = {};
  s_frontend_config_directory.clear();
  s_window_title.clear();
  s_show_fps_in_title = true;
  s_runtime_active = false;
}

void Runtime::StopAutomation() {
  if (m_impl->automation_thread.joinable()) {
    m_impl->automation_thread.request_stop();
    m_impl->automation_thread.join();
  }
  m_impl->present_hook = {};
}

RuntimeRunResult Runtime::Run() {
  s_hle_virtual_ticks.store(0, std::memory_order_release);
  s_hle_virtual_anchor_ns.store(0, std::memory_order_release);
  m_impl->have_last_vi_field_time = false;
  m_impl->smoothed_field_seconds = COLORS_DT_NOMINAL_FRAME_SECONDS;
  m_impl->hle_virtual_ticks = 0;
  m_impl->delta_trace_counter = 0;
  m_impl->restore_fast_disc_speed = false;
  if (m_impl->running.exchange(true))
    return {RuntimeExitReason::BootFailed,
            RuntimeError{RuntimeErrorCode::InvalidState,
                         "runtime is already running"}};

  std::unique_ptr<BootParameters> boot;
  {
    std::lock_guard lock(s_runtime_mutex);
    if (s_boot_session_data)
      boot = BootParameters::GenerateFromFile(
          PathToString(m_impl->metadata.main_dol), std::move(*s_boot_session_data));
    else if (m_impl->config.load_state_path)
      boot = BootParameters::GenerateFromFile(
          PathToString(m_impl->metadata.main_dol),
          BootSessionData(PathToString(*m_impl->config.load_state_path),
                          DeleteSavestateAfterBoot::No));
    else
      boot =
          BootParameters::GenerateFromFile(PathToString(m_impl->metadata.main_dol));
    s_boot_session_data.reset();
  }
  if (!boot) {
    m_impl->running = false;
    return {RuntimeExitReason::BootFailed,
            RuntimeError{RuntimeErrorCode::BootFailed,
                         "Dolphin rejected the extracted disc"}};
  }
  const bool save_redirect = ConfigureColorsSaveRedirect(
      boot.get(), m_impl->metadata.disc_id, m_impl->config.user_directory);
  if (save_redirect) {
    // BootManager enables fast disc speed for every boot with Riivolution
    // patches.  Ours only carries the save redirect, so preserve the normal
    // disc timing once the emulation thread starts.
    const auto current_layer = Config::GetLayer(Config::LayerType::CurrentRun);
    m_impl->fast_disc_speed_had_current =
        current_layer &&
        current_layer->Exists(Config::MAIN_FAST_DISC_SPEED.GetLocation());
    m_impl->fast_disc_speed_current =
        m_impl->fast_disc_speed_had_current &&
        current_layer->Get(Config::MAIN_FAST_DISC_SPEED);
    m_impl->restore_fast_disc_speed = true;
  }
  const auto restore_fast_disc_speed = [this] {
    if (!m_impl->restore_fast_disc_speed)
      return;
    m_impl->restore_fast_disc_speed = false;
    if (m_impl->fast_disc_speed_had_current) {
      Config::SetCurrent(Config::MAIN_FAST_DISC_SPEED,
                         m_impl->fast_disc_speed_current);
    } else {
      Config::DeleteKey(Config::LayerType::CurrentRun,
                        Config::MAIN_FAST_DISC_SPEED);
    }
  };
  m_impl->state_hook = Core::AddOnStateChangedCallback(
      [this, restore_fast_disc_speed](Core::State state) {
        if (state == Core::State::Starting)
          restore_fast_disc_speed();
        if (state == Core::State::Uninitialized && m_impl->platform)
          m_impl->platform->Stop();
      });
  if (!BootManager::BootCore(Core::System::GetInstance(), std::move(boot),
                             m_impl->platform->GetWindowSystemInfo())) {
    restore_fast_disc_speed();
    m_impl->running = false;
    return {RuntimeExitReason::BootFailed,
            RuntimeError{RuntimeErrorCode::BootFailed,
                         "Dolphin could not boot sys/main.dol"}};
  }
  m_impl->booted = true;
  if (moderngekko::IsSonicColorsDiscId(m_impl->metadata.disc_id) &&
      Colors60FpsEnabled(m_impl->config.enable_60fps)) {
    Core::System *system = &Core::System::GetInstance();
    Runtime::Impl *impl = m_impl.get();
    const bool delta_time_enabled = EnvBoolean("COLORS_DELTA_TIME", true);
    const bool delta_trace = EnvBoolean("COLORS_DELTA_TIME_TRACE", false);
    // vi_end_field_event runs on the CPU thread at the end of every VI field,
    // which is where Dolphin's own Action Replay engine applies codes.  Like
    // ApplyMemoryPatch(), skip the store when the byte already holds 1.
    m_impl->cheat_hook = GetVideoEvents().vi_end_field_event.Register(
        [system, impl, delta_time_enabled, delta_trace] {
          Core::CPUThreadGuard guard(*system);
          for (const u32 address : COLORS_60FPS_WRITES) {
            if (!PowerPC::MMU::HostIsRAMAddress(guard, address))
              continue;
            if (PowerPC::MMU::HostRead<u8>(guard, address) != 1)
              PowerPC::MMU::HostWrite<u8>(guard, 1, address);
          }
          if (!delta_time_enabled)
            return;

          // Measure the actual field interval.  Position first fields and
          // long gaps (pause/state-load stalls) use the nominal 60 Hz step.
          // Otherwise the full range is supported, including frame rates above
          // 60 Hz; only absurd intervals are bounded for numerical safety.
          const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
          double raw_field_seconds = COLORS_DT_NOMINAL_FRAME_SECONDS;
          double clock_seconds = COLORS_DT_NOMINAL_FRAME_SECONDS;
          bool timing_reset = !impl->have_last_vi_field_time;
          if (!timing_reset)
          {
            const long long delta_ns = now_ns - impl->last_vi_field_ns;
            if (delta_ns > 0)
            {
              const double elapsed =
                  static_cast<double>(delta_ns) / 1000000000.0;
              if (elapsed <= COLORS_DT_MAX_FRAME_SECONDS)
              {
                raw_field_seconds = elapsed;
                clock_seconds = elapsed;
              }
              else
              {
                timing_reset = true;
              }
            }
            else
            {
              timing_reset = true;
            }
          }
          impl->last_vi_field_ns = now_ns;
          impl->have_last_vi_field_time = true;

          if (timing_reset)
          {
            impl->smoothed_field_seconds = COLORS_DT_NOMINAL_FRAME_SECONDS;
          }
          else
          {
            const double diff = raw_field_seconds - impl->smoothed_field_seconds;
            // Filter ordinary scheduling jitter, but follow sustained frame
            // rate changes immediately so simulation speed does not lag.
            if (std::fabs(diff) >
                COLORS_DT_SNAP_RATIO * impl->smoothed_field_seconds)
              impl->smoothed_field_seconds = raw_field_seconds;
            else
              impl->smoothed_field_seconds += diff * COLORS_DT_SMOOTHING;
          }
          const double field_seconds = std::clamp(
              impl->smoothed_field_seconds, COLORS_DT_MIN_FRAME_SECONDS,
              COLORS_DT_MAX_FRAME_SECONDS);

          // Audio and movie HLE share a continuous wall-time tick clock
          // anchored at each VI field.  Between fields the bridge extrapolates
          // it from steady_clock so audio requests remain evenly paced.
          if (impl->hle_virtual_ticks == 0)
            impl->hle_virtual_ticks = system->GetCoreTiming().GetTicks();
          const unsigned long long clock_delta =
              static_cast<unsigned long long>(std::llround(
                  clock_seconds * COLORS_DT_TICKS_PER_SECOND));
          impl->hle_virtual_ticks += clock_delta;
          s_hle_virtual_anchor_ns.store(now_ns, std::memory_order_release);
          s_hle_virtual_ticks.store(impl->hle_virtual_ticks,
                                    std::memory_order_release);

          if (PowerPC::MMU::HostIsRAMAddress(guard,
                                             COLORS_DT_DIVISOR_ADDRESS)) {
            const float divisor = static_cast<float>(1.0 / field_seconds);
            u32 bits = 0;
            std::memcpy(&bits, &divisor, sizeof(bits));
            PowerPC::MMU::HostWrite<u32>(guard, bits,
                                         COLORS_DT_DIVISOR_ADDRESS);
          }
          if (delta_trace && (++impl->delta_trace_counter % 60u) == 0u) {
            float guest_dt = 0.0f;
            if (PowerPC::MMU::HostIsRAMAddress(guard,
                                               COLORS_DT_VALUE_ADDRESS)) {
              const u32 dt_bits =
                  PowerPC::MMU::HostRead<u32>(guard, COLORS_DT_VALUE_ADDRESS);
              std::memcpy(&guest_dt, &dt_bits, sizeof(guest_dt));
            }
            std::fprintf(stderr,
                         "[timing] raw_ms=%.2f step_ms=%.2f divisor=%.2f "
                         "guest_dt_ms=%.2f\n",
                         raw_field_seconds * 1000.0, field_seconds * 1000.0,
                         1.0 / field_seconds,
                         static_cast<double>(guest_dt) * 1000.0);
          }
        });
    std::fprintf(stderr, "[cheat] 60 fps Action Replay code enabled (%s)\n",
                 m_impl->metadata.disc_id.c_str());
  }
  // The emu thread calls Pad::LoadConfig() while booting, which replaces every
  // pad expression (and clears the empty pads) after Create() seeded the SDL
  // bindings.  Wait for the boot configuration to be loaded, then apply the
  // automatic gamepad mappings again.  The state leaves Starting only after
  // Pad::LoadConfig() has returned.
  m_impl->input_sync_thread = std::jthread(
      [this](std::stop_token stop_token) {
        using Core::State;
        State state = Core::GetState(Core::System::GetInstance());
        while (!stop_token.stop_requested() &&
               (state == State::Starting || state == State::Uninitialized)) {
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
          state = Core::GetState(Core::System::GetInstance());
        }
        if (stop_token.stop_requested())
          return;
        if (state == State::Running || state == State::Paused) {
          ApplyAutomaticGamepadMappings(m_impl->gamepad_state);
          std::fprintf(stderr,
                       "[input] controller mappings restored after boot\n");
        }
      });
  m_impl->present_hook =
      GetVideoEvents().after_present_event.Register([this](const PresentInfo &info) {
        m_impl->automation_state.frame_count.store(info.frame_count,
                                                   std::memory_order_relaxed);
        m_impl->automation_state.present_count.store(info.present_count,
                                                     std::memory_order_relaxed);
        if (g_presenter) {
          const int width = g_presenter->GetBackbufferWidth();
          const int height = g_presenter->GetBackbufferHeight();
          if (width > 0 && height > 0)
          {
            colors_runtime_update_screen_size(static_cast<unsigned int>(width),
                                              static_cast<unsigned int>(height));
            const bool fullscreen =
                m_impl->platform && m_impl->platform->IsWindowFullscreen();
            if (fullscreen)
            {
              m_impl->window_size_pending = false;
              m_impl->last_present_width = width;
              m_impl->last_present_height = height;
            }
            else if (width != m_impl->last_present_width ||
                     height != m_impl->last_present_height)
            {
              m_impl->last_present_width = width;
              m_impl->last_present_height = height;
              m_impl->pending_window_width = width;
              m_impl->pending_window_height = height;
              m_impl->pending_window_size_since =
                  std::chrono::steady_clock::now();
              m_impl->window_size_pending = true;
            }
            else if (m_impl->window_size_pending &&
                     std::chrono::steady_clock::now() -
                             m_impl->pending_window_size_since >=
                         std::chrono::milliseconds(250))
            {
              m_impl->window_size_pending = false;
              SaveRuntimeWindowSize(m_impl->pending_window_width,
                                    m_impl->pending_window_height);
            }
          }
        }
      });
  if (!m_impl->config.automation.directory.empty()) {
    m_impl->automation_thread =
        std::jthread([this](std::stop_token stop_token) {
          AutomationLoop(*this, *m_impl, std::move(stop_token));
        });
  }
  std::jthread title_thread;
  if (!m_impl->config.headless && m_impl->config.show_fps_in_title) {
    title_thread = std::jthread([](std::stop_token stop_token) {
      while (!stop_token.stop_requested()) {
        Host_UpdateTitle({});
        for (int i = 0; i < 10 && !stop_token.stop_requested(); ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    });
  }
  m_impl->platform->MainLoop();
  if (m_impl->window_size_pending)
  {
    m_impl->window_size_pending = false;
    SaveRuntimeWindowSize(m_impl->pending_window_width,
                          m_impl->pending_window_height);
  }
  m_impl->cheat_hook = {};
  s_hle_virtual_ticks.store(0, std::memory_order_release);
  s_hle_virtual_anchor_ns.store(0, std::memory_order_release);
  title_thread.request_stop();
  if (title_thread.joinable())
    title_thread.join();
  m_impl->platform->SaveWindowGeometry();
  m_impl->input_sync_thread.request_stop();
  if (m_impl->input_sync_thread.joinable())
    m_impl->input_sync_thread.join();
  StopAutomation();
  Core::Stop(Core::System::GetInstance());
  Core::Shutdown(Core::System::GetInstance());
  m_impl->booted = false;
  m_impl->running = false;
  return {};
}

void Runtime::RequestStop() {
  if (m_impl && m_impl->platform)
    m_impl->platform->RequestShutdown();
}

std::optional<RuntimeError> Runtime::Pause() {
  if (!m_impl->running)
    return RuntimeError{RuntimeErrorCode::InvalidState,
                        "runtime is not running"};
  Core::SetState(Core::System::GetInstance(), Core::State::Paused);
  return {};
}

std::optional<RuntimeError> Runtime::Resume() {
  if (!m_impl->running)
    return RuntimeError{RuntimeErrorCode::InvalidState,
                        "runtime is not running"};
  Core::SetState(Core::System::GetInstance(), Core::State::Running);
  return {};
}

const RuntimeConfig &Runtime::GetConfig() const { return m_impl->config; }
const GameMetadata &Runtime::GetGameMetadata() const {
  return m_impl->metadata;
}
const std::string &Runtime::GetWindowTitle() const { return m_impl->title; }
} // namespace moderngekko
