#include "frontend_config.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace fs = std::filesystem;

namespace moderngekko::frontend {
namespace {
std::string Trim(std::string value) {
  const auto not_space = [](unsigned char c) { return !std::isspace(c); };
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(), not_space));
  value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(),
              value.end());
  return value;
}

std::string Lower(std::string value) {
  std::ranges::transform(value, value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

bool ValidNetplayAddress(std::string_view value) {
  if (value.empty() || value.size() > 253)
    return false;
  return std::ranges::all_of(value, [](unsigned char c) {
    return std::isalnum(c) || c == '.' || c == '-' || c == '_';
  });
}

std::string NormalizeGraphicsBackend(std::string value) {
  const std::string lower = Lower(Trim(std::move(value)));
  if (lower == "vulkan")
    return "Vulkan";
  if (lower == "opengl" || lower == "ogl")
    return "OGL";
#if defined(_WIN32)
  if (lower == "direct3d" || lower == "d3d")
    return "D3D";
  if (lower == "direct3d12" || lower == "d3d12")
    return "D3D12";
#elif defined(__APPLE__) && defined(__arm64__)
  if (lower == "metal")
    return "Metal";
#endif
  return {};
}

std::string UnnormalizeGraphicsBackend(std::string value) {
  const std::string lower = Lower(Trim(std::move(value)));
  if (lower == "vulkan")
    return "Vulkan";
  if (lower == "opengl" || lower == "ogl")
    return "OpenGL";
#if defined(_WIN32)
  if (lower == "direct3d" || lower == "d3d")
    return "Direct3D";
  if (lower == "direct3d12" || lower == "d3d12")
    return "Direct3D12";
#elif defined(__APPLE__) && defined(__arm64__)
  if (lower == "metal")
    return "Metal";
#endif
  return {};
}

bool ParseBoolean(const std::string &value, bool *result) {
  if (value == "true" || value == "1" || value == "yes" || value == "on") {
    *result = true;
    return true;
  }
  if (value == "false" || value == "0" || value == "no" || value == "off") {
    *result = false;
    return true;
  }
  return false;
}

// Accepts both fractions ("0.8") and percentages ("80%") so hand-edited
// configs stay convenient.
bool ParseResolutionScale(std::string value, float *result) {
  value = Trim(std::move(value));
  bool percent = false;
  if (!value.empty() && value.back() == '%') {
    percent = true;
    value.pop_back();
  }
  if (value.empty())
    return false;
  errno = 0;
  char *end = nullptr;
  const float parsed = std::strtof(value.c_str(), &end);
  if (errno == ERANGE || end != value.c_str() + value.size() ||
      !std::isfinite(parsed))
    return false;
  *result = percent ? parsed / 100.0f : parsed;
  return true;
}

std::string FormatFloat(float value, int precision) {
  std::ostringstream output;
  output << std::setprecision(precision) << std::defaultfloat << value;
  return output.str();
}

fs::path ControllerConfigPath(const fs::path &user_directory) {
#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
  return user_directory / "Config" / "GCPadNew.ini";
#else
  return user_directory / "Config" / "WiimoteNew.ini";
#endif
}

std::string_view ControllerSectionPrefix() {
#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
  return "[GCPad";
#else
  return "[Wiimote";
#endif
}

} // namespace

bool ParseAntiAliasing(std::string value, std::string *result) {
  const std::string lower = Lower(Trim(std::move(value)));
  if (lower == "none" || lower == "off" || lower == "disabled") {
    *result = "None";
    return true;
  }

  bool msaa = false;
  std::string_view suffix;
  if (lower.starts_with("msaa")) {
    msaa = true;
    suffix = std::string_view(lower).substr(4);
  } else if (lower.starts_with("ssaa")) {
    suffix = std::string_view(lower).substr(4);
  } else {
    return false;
  }

  if (!suffix.empty() && suffix.front() == 'x')
    suffix.remove_prefix(1);
  if (suffix.empty())
    return false;
  unsigned int scale = 0;
  const auto parsed =
      std::from_chars(suffix.data(), suffix.data() + suffix.size(), scale);
  if (parsed.ec != std::errc{} ||
      parsed.ptr != suffix.data() + suffix.size())
    return false;
  if (scale != 2 && scale != 4 && scale != 8)
    return false;

  *result = (msaa ? "MSAAx" : "SSAAx") + std::to_string(scale);
  return true;
}

const std::vector<GraphicsBackendOption> &SupportedGraphicsBackends() {
  static const std::vector<GraphicsBackendOption> backends = {
      {"Vulkan", "Vulkan"},
      {"OpenGL", "OGL"},
#if defined(_WIN32)
      {"Direct3D", "D3D"},
      {"Direct3D12", "D3D12"},
#elif defined(__APPLE__) && defined(__arm64__)
      {"Metal", "Metal"},
#endif
  };
  return backends;
}

ConfigResult LoadConfig(const fs::path &user_directory,
                        bool create_if_missing) {
  const fs::path path = user_directory / "config.ini";
  if (!fs::exists(path) && create_if_missing) {
    std::string error;
    if (!SaveConfig(user_directory, 1, true, {}, &error))
      return {.error = std::move(error)};
  }

  std::ifstream file(path);
  if (!file)
    return {.error = "can't open " + path.string()};

  ConfigResult config;
  std::string line;
  while (std::getline(file, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::string trimmed = Trim(line);
    if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';' ||
        trimmed[0] == '[')
      continue;
    const std::size_t separator = trimmed.find('=');
    if (separator == std::string::npos)
      return {.error = "invalid config.ini line: " + trimmed};
    const std::string key = Lower(Trim(trimmed.substr(0, separator)));
    const std::string raw_value = Trim(trimmed.substr(separator + 1));
    const std::string value = Lower(raw_value);
    if (key == "width") {
      unsigned int parsed = 0;
      const auto result =
          std::from_chars(raw_value.data(), raw_value.data() + raw_value.size(), parsed);
      if (result.ec != std::errc{} || result.ptr != raw_value.data() + raw_value.size())
        return {.error = "width must be a non-negative integer"};
      config.width = static_cast<int>(parsed);
    } else if (key == "height") {
      unsigned int parsed = 0;
      const auto result =
          std::from_chars(raw_value.data(), raw_value.data() + raw_value.size(), parsed);
      if (result.ec != std::errc{} || result.ptr != raw_value.data() + raw_value.size())
        return {.error = "height must be a non-negative integer"};
      config.height = static_cast<int>(parsed);
    } else if (key == "resolution_scale") {
      if (!ParseResolutionScale(raw_value, &config.resolution_scale))
        return {.error = "resolution_scale must be a number between 0.5 and 2.0"};
    } else if (key == "backend" || key == "graphics_backend") {
      config.graphics_backend = NormalizeGraphicsBackend(raw_value);
      if (config.graphics_backend.empty())
#if defined(_WIN32)
        return {.error = "graphics backend must be Direct3D, Direct3D12, Vulkan or OpenGL"};
#elif defined(__APPLE__) && defined(__arm64__)
        return {.error = "graphics backend must be Metal, Vulkan or OpenGL"};
#else
        return {.error = "graphics backend must be Vulkan or OpenGL"};
#endif
    }
    else if (key == "controller")
      config.controller = raw_value;
    else if (key.starts_with("controller") && key.size() == 11 &&
             key.back() >= '1' && key.back() <= '4') {
      const std::size_t index = static_cast<std::size_t>(key.back() - '1');
      if (config.controllers.size() <= index)
        config.controllers.resize(index + 1);
      config.controllers[index] = raw_value;
    } else if (key == "show_fps_in_title") {
      if (!ParseBoolean(value, &config.show_fps_in_title))
        return {.error = "show_fps_in_title must be true or false"};
    } else if (key == "fullscreen") {
      if (!ParseBoolean(value, &config.fullscreen))
        return {.error = "fullscreen must be true or false"};
    } else if (key == "vsync") {
      if (!ParseBoolean(value, &config.vsync))
        return {.error = "vsync must be true or false"};
    } else if (key == "widescreen_hack") {
      if (!ParseBoolean(value, &config.widescreen_hack))
        return {.error = "widescreen_hack must be true or false"};
    } else if (key == "60fps" || key == "enable_60fps") {
      if (!ParseBoolean(value, &config.enable_60fps))
        return {.error = "60fps must be true or false"};
    } else if (key == "graphics_mods" || key == "enable_graphics_mods") {
      if (!ParseBoolean(value, &config.graphics_mods))
        return {.error = "graphics_mods must be true or false"};
    } else if (key == "custom_textures" || key == "enable_custom_textures" ||
               key == "texture_loading") {
      if (!ParseBoolean(value, &config.custom_textures))
        return {.error = "custom_textures must be true or false"};
    } else if (key == "anti_aliasing") {
      if (!ParseAntiAliasing(raw_value, &config.anti_aliasing))
        return {.error = "anti_aliasing must be None, MSAAx2/4/8 or "
                         "SSAAx2/4/8"};
    } else if (key == "show_stats") {
      if (!ParseBoolean(value, &config.show_stats))
        return {.error = "show_stats must be true or false"};
    } else if (key == "nickname")
      config.netplay_nickname = raw_value;
    else if (key == "address")
      config.netplay_address = raw_value;
    else if (key == "port") {
      unsigned int port = 0;
      const auto parsed = std::from_chars(
          raw_value.data(), raw_value.data() + raw_value.size(), port);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != raw_value.data() + raw_value.size() || port == 0 ||
          port > 65535)
        return {.error = "netplay port must be between 1 and 65535"};
      config.netplay_port = static_cast<std::uint16_t>(port);
    } else if (key == "buffer") {
      if (value != "auto") {
        unsigned int frames = 0;
        const auto parsed =
            std::from_chars(value.data(), value.data() + value.size(), frames);
        if (parsed.ec != std::errc{} ||
            parsed.ptr != value.data() + value.size() || frames < 1 ||
            frames > 20)
          return {.error =
                      "netplay buffer must be auto or a value from 1 to 20"};
      }
      config.netplay_buffer = value;
    }
  }

  std::erase(config.controllers, std::string{});
  if (config.controllers.empty() && !config.controller.empty())
    config.controllers.push_back(config.controller);
  if (config.controller.empty() && !config.controllers.empty())
    config.controller = config.controllers.front();
  if (config.netplay_nickname.empty())
    return {.error = "netplay nickname cannot be empty"};
  if (config.netplay_nickname.size() > 30)
    return {.error = "netplay nickname cannot exceed 30 characters"};
  if (!ValidNetplayAddress(config.netplay_address))
    return {.error = "netplay address must be an IPv4 address or hostname"};

  if (!std::isfinite(config.resolution_scale) || config.resolution_scale < 0.5f ||
      config.resolution_scale > 2.0f) {
    return {.error =
                "resolution_scale must be between 0.5 (50%) and 2.0 (200%)"};
  }

  return config;
}

bool SaveConfig(const fs::path &user_directory, const ConfigResult &config,
                std::string *error) {
  const std::string graphics_backend =
      UnnormalizeGraphicsBackend(config.graphics_backend);
  std::string anti_aliasing;
  if (!ParseAntiAliasing(config.anti_aliasing, &anti_aliasing)) {
    if (error)
      *error = "anti_aliasing must be None, MSAAx2/4/8 or SSAAx2/4/8";
    return false;
  }
  if (!std::isfinite(config.resolution_scale) || config.resolution_scale < 0.5f ||
      config.resolution_scale > 2.0f) {
    if (error)
      *error = "resolution_scale must be between 0.5 (50%) and 2.0 (200%)";
    return false;
  }
  if (graphics_backend.empty() ||
      config.netplay_nickname.empty() ||
      config.netplay_nickname.size() > 30 ||
      config.netplay_nickname.find_first_of("\r\n") != std::string::npos ||
      !ValidNetplayAddress(config.netplay_address) ||
      config.netplay_address.find_first_of("\r\n") != std::string::npos ||
      config.netplay_port == 0) {
    if (error)
      *error = "invalid frontend settings";
    return false;
  }
  if (config.netplay_buffer != "auto") {
    unsigned int frames = 0;
    const auto parsed = std::from_chars(
        config.netplay_buffer.data(),
        config.netplay_buffer.data() + config.netplay_buffer.size(), frames);
    if (parsed.ec != std::errc{} ||
        parsed.ptr !=
            config.netplay_buffer.data() + config.netplay_buffer.size() ||
        frames < 1 || frames > 20) {
      if (error)
        *error = "netplay buffer must be auto or a value from 1 to 20";
      return false;
    }
  }
  std::error_code ec;
  fs::create_directories(user_directory, ec);
  if (ec) {
    if (error)
      *error = "can't create user directory: " + ec.message();
    return false;
  }
  std::ofstream file(user_directory / "config.ini", std::ios::trunc);
  if (!file) {
    if (error)
      *error = "can't write " + (user_directory / "config.ini").string();
    return false;
  }
  file << "# Colors Recompiled settings\n"
          "\n[Video]\n"
          "backend=" << graphics_backend << '\n'
       << "width=" << config.width << '\n'
       << "height=" << config.height << '\n'
       << "resolution_scale=" << FormatFloat(config.resolution_scale, 2) << '\n'
       << "fullscreen=" << (config.fullscreen ? "true" : "false") << '\n'
       << "vsync=" << (config.vsync ? "true" : "false") << '\n'
       << "widescreen_hack=" << (config.widescreen_hack ? "true" : "false") << '\n'
       << "60fps=" << (config.enable_60fps ? "true" : "false") << '\n'
       << "anti_aliasing=" << anti_aliasing << '\n'
       << "graphics_mods=" << (config.graphics_mods ? "true" : "false") << '\n'
       << "custom_textures=" << (config.custom_textures ? "true" : "false") << '\n'
       << "\n[Input]\n";
  for (std::size_t i = 0; i < config.controllers.size() && i < 4; ++i) {
    if (config.controllers[i].find_first_of("\r\n") != std::string::npos) {
      if (error)
        *error = "controller device cannot contain a newline";
      return false;
    }
    file << "controller" << i + 1 << '=' << config.controllers[i] << '\n';
  }
  file << "\n[Debug]\n"
       << "show_stats=" << (config.show_stats ? "true" : "false") << '\n'
       << "show_fps_in_title=" << (config.show_fps_in_title ? "true" : "false") << '\n'
       << "\n[Netplay]\n"
       << "nickname=" << config.netplay_nickname << '\n'
       << "address=" << config.netplay_address << '\n'
       << "port=" << config.netplay_port << '\n'
       << "buffer=" << config.netplay_buffer << '\n';
  return true;
}

bool SaveConfig(const fs::path &user_directory, float resolution_scale,
                bool show_fps_in_title, std::string_view controller,
                std::string *error) {
  ConfigResult config = LoadConfig(user_directory, false);
  if (!config)
    config = {};
  config.resolution_scale = resolution_scale;
  config.show_fps_in_title = show_fps_in_title;
  config.controller = controller;
  config.controllers.clear();
  if (!controller.empty())
    config.controllers.emplace_back(controller);
  return SaveConfig(user_directory, config, error);
}

std::string ReadConfiguredController(const fs::path &user_directory) {
  const std::vector<std::string> controllers =
      ReadConfiguredControllers(user_directory);
  return controllers.empty() ? std::string{} : controllers.front();
}

std::vector<std::string>
ReadConfiguredControllers(const fs::path &user_directory) {
  std::ifstream input(ControllerConfigPath(user_directory));
  std::vector<std::string> controllers;
  std::string line;
  std::size_t controller_index = 4;
  const std::string_view section_prefix = ControllerSectionPrefix();
  while (std::getline(input, line)) {
    const std::string trimmed = Trim(line);
    if (trimmed.starts_with('[') && trimmed.ends_with(']')) {
      controller_index = 4;
      if (trimmed.size() == section_prefix.size() + 2 &&
          trimmed.starts_with(section_prefix) &&
          trimmed[section_prefix.size()] >= '1' &&
          trimmed[section_prefix.size()] <= '4')
        controller_index = static_cast<std::size_t>(
            trimmed[section_prefix.size()] - '1');
      continue;
    }
    if (controller_index >= 4)
      continue;
    const std::size_t separator = trimmed.find('=');
    if (separator != std::string::npos &&
        Trim(trimmed.substr(0, separator)) == "Device") {
      const std::string device = Trim(trimmed.substr(separator + 1));
      if (!device.empty()) {
        if (controllers.size() <= controller_index)
          controllers.resize(controller_index + 1);
        controllers[controller_index] = device;
      }
    }
  }
  std::erase(controllers, std::string{});
  return controllers;
}

bool ControllerConfigExists(const fs::path &user_directory) {
  std::error_code ec;
  return fs::is_regular_file(ControllerConfigPath(user_directory), ec);
}

bool GenerateControllerConfig(const fs::path &user_directory,
                              std::span<const std::string> controllers,
                              std::string *message) {
  if (controllers.empty() || controllers.size() > 4) {
    if (message)
      *message = "select between one and four connected SDL gamepads";
    return false;
  }
  for (const std::string &controller : controllers) {
    if (controller.empty() ||
        controller.find_first_of("\r\n") != std::string_view::npos) {
      if (message)
        *message = "select connected SDL gamepads";
      return false;
    }
  }

  const fs::path destination = ControllerConfigPath(user_directory);
  std::error_code ec;
  fs::create_directories(destination.parent_path(), ec);
  if (ec) {
    if (message)
      *message = "can't create controller config directory: " + ec.message();
    return false;
  }
  std::ofstream output(destination, std::ios::trunc);
  if (!output) {
    if (message)
      *message = "can't write " + destination.string();
    return false;
  }
  for (std::size_t i = 0; i < 4; ++i) {
#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
    output << "[GCPad" << i + 1 << "]\n";
    if (i >= controllers.size())
      continue;
    output << "Device = " << controllers[i] << '\n'
           << "Buttons/A = `Button A`\n"
              "Buttons/B = `Button B`\n"
              "Buttons/X = `Button X`\n"
              "Buttons/Y = `Button Y`\n"
              "Buttons/Z = `Shoulder R`\n"
              "Buttons/Start = Start\n"
              "Main Stick/Up = `Left Y+`\n"
              "Main Stick/Down = `Left Y-`\n"
              "Main Stick/Left = `Left X-`\n"
              "Main Stick/Right = `Left X+`\n"
              "Main Stick/Calibration = 100.00\n"
              "C-Stick/Up = `Right Y+`\n"
              "C-Stick/Down = `Right Y-`\n"
              "C-Stick/Left = `Right X-`\n"
              "C-Stick/Right = `Right X+`\n"
              "C-Stick/Calibration = 100.00\n"
              "Triggers/L = `Trigger L`\n"
              "Triggers/R = `Trigger R`\n"
              "Triggers/L-Analog = `Trigger L`\n"
              "Triggers/R-Analog = `Trigger R`\n"
              "D-Pad/Up = `Pad N`\n"
              "D-Pad/Down = `Pad S`\n"
              "D-Pad/Left = `Pad W`\n"
              "D-Pad/Right = `Pad E`\n"
              "Rumble/Motor = `Motor L` | `Motor R`\n";
#else
    output << "[Wiimote" << i + 1 << "]\n";
    if (i >= controllers.size())
      continue;
    output << "Device = " << controllers[i] << '\n'
           << "Buttons/A = `Shoulder L`\n"
              "Buttons/B = `Shoulder R`\n"
              "Buttons/1 = `Button W`\n"
              "Buttons/2 = `Button S`\n"
              "Buttons/- = Back\n"
              "Buttons/+ = Start\n"
              "Buttons/Home = Guide\n"
              "D-Pad/Up = `Pad N` | `Left Y+`\n"
              "D-Pad/Down = `Pad S` | `Left Y-`\n"
              "D-Pad/Left = `Pad W` | `Left X-`\n"
              "D-Pad/Right = `Pad E` | `Left X+`\n"
              "IR/Up = `Cursor Y-`\n"
              "IR/Down = `Cursor Y+`\n"
              "IR/Left = `Cursor X-`\n"
              "IR/Right = `Cursor X+`\n"
              "Shake/X = `Trigger L`\n"
              "Shake/Y = `Trigger R`\n"
              "Shake/Z = `Trigger L`\n"
              "IRPassthrough/Object 1 X = `IR Object 1 X`\n"
              "IRPassthrough/Object 1 Y = `IR Object 1 Y`\n"
              "IRPassthrough/Object 1 Size = `IR Object 1 Size`\n"
              "IRPassthrough/Object 2 X = `IR Object 2 X`\n"
              "IRPassthrough/Object 2 Y = `IR Object 2 Y`\n"
              "IRPassthrough/Object 2 Size = `IR Object 2 Size`\n"
              "IRPassthrough/Object 3 X = `IR Object 3 X`\n"
              "IRPassthrough/Object 3 Y = `IR Object 3 Y`\n"
              "IRPassthrough/Object 3 Size = `IR Object 3 Size`\n"
              "IRPassthrough/Object 4 X = `IR Object 4 X`\n"
              "IRPassthrough/Object 4 Y = `IR Object 4 Y`\n"
              "IRPassthrough/Object 4 Size = `IR Object 4 Size`\n"
              "IMUAccelerometer/Up = `Accel Up`\n"
              "IMUAccelerometer/Down = `Accel Down`\n"
              "IMUAccelerometer/Left = `Accel Left`\n"
              "IMUAccelerometer/Right = `Accel Right`\n"
              "IMUAccelerometer/Forward = `Accel Forward`\n"
              "IMUAccelerometer/Backward = `Accel Backward`\n"
              "IMUGyroscope/Pitch Up = `Gyro Pitch Up`\n"
              "IMUGyroscope/Pitch Down = `Gyro Pitch Down`\n"
              "IMUGyroscope/Roll Left = `Gyro Roll Left`\n"
              "IMUGyroscope/Roll Right = `Gyro Roll Right`\n"
              "IMUGyroscope/Yaw Left = `Gyro Yaw Left`\n"
              "IMUGyroscope/Yaw Right = `Gyro Yaw Right`\n"
              "Rumble/Motor = Motor\n"
              "Extension = None\n"
              "Options/Sideways Wiimote = True\n";
#endif
  }
#ifndef MODERNGEKKO_GAMECUBE_CONTROLLERS
  output << "[BalanceBoard]\n";
#endif
  if (!output) {
    if (message)
      *message = "can't write " + destination.string();
    return false;
  }
  if (message)
    *message = std::to_string(controllers.size()) +
#ifdef MODERNGEKKO_GAMECUBE_CONTROLLERS
               " GameCube controller" +
#else
               " sideways Wii Remote" +
#endif
               (controllers.size() == 1 ? " mapped" : "s mapped");
  return true;
}

bool GenerateControllerConfig(const fs::path &user_directory,
                              std::string_view controller,
                              std::string *message) {
  const std::string value(controller);
  return GenerateControllerConfig(
      user_directory, std::span<const std::string>(&value, 1), message);
}

bool EnsureControllerConfig(const fs::path &user_directory,
                            std::span<const std::string> controllers,
                            std::string *message) {
  if (ControllerConfigExists(user_directory)) {
    if (message)
      *message = "using existing controller profile";
    return true;
  }
  return GenerateControllerConfig(user_directory, controllers, message);
}

bool EnsureControllerConfig(const fs::path &user_directory,
                            std::string_view controller, std::string *message) {
  const std::string value(controller);
  return EnsureControllerConfig(
      user_directory, std::span<const std::string>(&value, 1), message);
}
} // namespace moderngekko::frontend
