#include "frontend_config.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
constexpr const char *CONTROLLER_CONFIG_NAME = "GCPadNew.ini";
#else
constexpr const char *CONTROLLER_CONFIG_NAME = "WiimoteNew.ini";
#endif

int main() {
  namespace fs = std::filesystem;
  const fs::path directory =
      fs::temp_directory_path() /
      ("moderngekko-frontend-config-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));

  std::string error;
  const std::string controller = "SDL/0/Test Controller";
  if (!moderngekko::frontend::SaveConfig(directory, 0.8f, false,
                                         controller, &error))
    return 1;

  const auto loaded = moderngekko::frontend::LoadConfig(directory, false);
  if (!loaded || std::abs(loaded.resolution_scale - 0.8f) > 1e-4f ||
      loaded.show_fps_in_title ||
      loaded.controller != controller || !loaded.enable_60fps) {
    return 2;
  }

  moderngekko::frontend::ConfigResult netplay_config = loaded;
  netplay_config.graphics_backend = "OpenGL";
  netplay_config.fullscreen = true;
  netplay_config.controllers = {controller, "SDL/1/Second Controller"};
  netplay_config.controller = controller;
  netplay_config.netplay_nickname = "Kirby";
  netplay_config.netplay_address = "192.168.1.50";
  netplay_config.netplay_port = 34567;
  netplay_config.netplay_buffer = "auto";
  netplay_config.enable_60fps = false;
  if (!moderngekko::frontend::SaveConfig(directory, netplay_config, &error))
    return 6;
  const auto netplay_loaded =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!netplay_loaded ||
      netplay_loaded.controllers != netplay_config.controllers ||
      netplay_loaded.netplay_nickname != "Kirby" ||
      netplay_loaded.netplay_address != "192.168.1.50" ||
      netplay_loaded.netplay_port != 34567 ||
      netplay_loaded.netplay_buffer != "auto" ||
      netplay_loaded.graphics_backend != "OGL" ||
      !netplay_loaded.fullscreen || netplay_loaded.enable_60fps) {
    return 7;
  }

  auto invalid_netplay = netplay_config;
  invalid_netplay.netplay_address = "not a host";
  if (moderngekko::frontend::SaveConfig(directory, invalid_netplay, &error))
    return 8;
  invalid_netplay = netplay_config;
  invalid_netplay.netplay_nickname = std::string(31, 'K');
  if (moderngekko::frontend::SaveConfig(directory, invalid_netplay, &error))
    return 9;
  invalid_netplay = netplay_config;
  invalid_netplay.graphics_backend = "Direct3D 9";
  if (moderngekko::frontend::SaveConfig(directory, invalid_netplay, &error))
    return 13;
  invalid_netplay = netplay_config;
  invalid_netplay.resolution_scale = 2.5f;
  if (moderngekko::frontend::SaveConfig(directory, invalid_netplay, &error))
    return 14;
  invalid_netplay.resolution_scale = 0.4f;
  if (moderngekko::frontend::SaveConfig(directory, invalid_netplay, &error))
    return 15;

  // Hand-edited percentages must work too.
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nresolution_scale=80%\n";
  }
  const auto percentage_loaded =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!percentage_loaded ||
      std::abs(percentage_loaded.resolution_scale - 0.8f) > 1e-4f)
    return 16;
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nresolution_scale=120%\n";
  }
  const auto upscaled_loaded =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!upscaled_loaded ||
      std::abs(upscaled_loaded.resolution_scale - 1.2f) > 1e-4f)
    return 17;
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nresolution_scale=abc\n";
  }
  if (moderngekko::frontend::LoadConfig(directory, false))
    return 18;

  // Graphics mods and custom texture loading default to enabled.
  if (!loaded.graphics_mods || !loaded.custom_textures)
    return 19;
  {
    moderngekko::frontend::ConfigResult toggled = netplay_config;
    toggled.graphics_mods = false;
    toggled.custom_textures = false;
    if (!moderngekko::frontend::SaveConfig(directory, toggled, &error))
      return 20;
  }
  const auto toggles_disabled =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!toggles_disabled || toggles_disabled.graphics_mods ||
      toggles_disabled.custom_textures)
    return 21;
  // Hand-edited aliases must work too.
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\ngraphics_mods=off\ncustom_textures=yes\n";
  }
  const auto toggles_text =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!toggles_text || toggles_text.graphics_mods ||
      !toggles_text.custom_textures)
    return 22;
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\ngraphics_mods=maybe\n";
  }
  if (moderngekko::frontend::LoadConfig(directory, false))
    return 23;

  // Anti-aliasing defaults to None and round-trips through the canonical form.
  if (loaded.anti_aliasing != "None")
    return 24;
  {
    moderngekko::frontend::ConfigResult anti_aliased = netplay_config;
    anti_aliased.anti_aliasing = "MSAAx4";
    if (!moderngekko::frontend::SaveConfig(directory, anti_aliased, &error))
      return 25;
  }
  if (moderngekko::frontend::LoadConfig(directory, false).anti_aliasing !=
      "MSAAx4")
    return 26;
  // Hand-edited lowercase spellings are normalized.
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nanti_aliasing=ssaax2\n";
  }
  const auto ssaa_loaded =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!ssaa_loaded || ssaa_loaded.anti_aliasing != "SSAAx2")
    return 27;
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nanti_aliasing=msaa8\n";
  }
  const auto msaa_loaded =
      moderngekko::frontend::LoadConfig(directory, false);
  if (!msaa_loaded || msaa_loaded.anti_aliasing != "MSAAx8")
    return 28;
  {
    std::ofstream output(directory / "config.ini", std::ios::trunc);
    output << "[Video]\nanti_aliasing=MSAAx3\n";
  }
  if (moderngekko::frontend::LoadConfig(directory, false))
    return 29;
  {
    moderngekko::frontend::ConfigResult invalid_aa = netplay_config;
    invalid_aa.anti_aliasing = "FXAA";
    if (moderngekko::frontend::SaveConfig(directory, invalid_aa, &error))
      return 30;
  }
  std::string parsed_aa;
  if (!moderngekko::frontend::ParseAntiAliasing("off", &parsed_aa) ||
      parsed_aa != "None")
    return 31;
  if (!moderngekko::frontend::ParseAntiAliasing("ssaa4", &parsed_aa) ||
      parsed_aa != "SSAAx4")
    return 32;
  if (moderngekko::frontend::ParseAntiAliasing("fxaa", &parsed_aa))
    return 33;
  if (moderngekko::frontend::ParseAntiAliasing("smaa4", &parsed_aa))
    return 34;

  if (!moderngekko::frontend::GenerateControllerConfig(
          directory, netplay_config.controllers, &error))
    return 3;
  if (moderngekko::frontend::ReadConfiguredController(directory) != controller)
    return 4;
  if (moderngekko::frontend::ReadConfiguredControllers(directory) !=
      netplay_config.controllers)
    return 10;

  // Scoped so the handle is closed before the cleanup below. Windows refuses
  // to delete a file that is still open, where POSIX allows it, so leaving
  // these open makes remove_all throw there and only there.
  std::string generated;
  {
    std::ifstream input(directory / "Config" / CONTROLLER_CONFIG_NAME);
    generated.assign(std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>());
  }
#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
  if (!generated.contains("Buttons/A = `Button A`\n") ||
      !generated.contains("Buttons/Z = `Shoulder R`\n") ||
      !generated.contains("Main Stick/Up = `Left Y+`\n") ||
      !generated.contains("C-Stick/Up = `Right Y+`\n") ||
      !generated.contains("Triggers/L-Analog = `Trigger L`\n") ||
      !generated.contains("Rumble/Motor = `Motor L` | `Motor R`\n") ||
      !generated.contains("[GCPad2]\nDevice = SDL/1/Second Controller\n") ||
      generated.contains("[Wiimote") || generated.contains("[BalanceBoard]")) {
    return 5;
  }
#else
  if (!generated.contains("Buttons/A = `Shoulder L`\n") ||
      !generated.contains("Buttons/1 = `Button W`\n") ||
      !generated.contains("Buttons/2 = `Button S`\n") ||
      !generated.contains("Shake/X = `Trigger L`\n") ||
      !generated.contains("D-Pad/Up = `Pad N` | `Left Y+`\n") ||
      !generated.contains("D-Pad/Right = `Pad E` | `Left X+`\n") ||
      !generated.contains("Extension = None\n") ||
      !generated.contains("Options/Sideways Wiimote = True\n") ||
      !generated.contains("[Wiimote2]\nDevice = SDL/1/Second Controller\n") ||
      generated.contains("Nunchuk/")) {
    return 5;
  }
#endif

#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
  const std::string custom =
      "[GCPad1]\nDevice = SDL/9/Custom Controller\nButtons/A = Custom\n";
#else
  const std::string custom =
      "[Wiimote1]\nDevice = SDL/9/Custom Controller\nButtons/1 = Custom\n";
#endif
  {
    std::ofstream output(directory / "Config" / CONTROLLER_CONFIG_NAME,
                         std::ios::trunc);
    output << custom;
  }
  if (!moderngekko::frontend::EnsureControllerConfig(
          directory, netplay_config.controllers, &error))
    return 11;
  std::string preserved;
  {
    std::ifstream custom_input(directory / "Config" / CONTROLLER_CONFIG_NAME);
    preserved.assign(std::istreambuf_iterator<char>(custom_input),
                     std::istreambuf_iterator<char>());
  }
  if (preserved != custom || moderngekko::frontend::ReadConfiguredController(
                                 directory) != "SDL/9/Custom Controller")
    return 12;

  fs::remove_all(directory);
  return 0;
}
