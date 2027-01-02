#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace moderngekko::frontend {
struct GraphicsBackendOption {
  const char *text;
  const char *value;
};

struct ConfigResult {
  // Video
#if defined(_WIN32)
  std::string graphics_backend = "Direct3D";
#elif defined(__APPLE__) && defined(__arm64__)
  std::string graphics_backend = "Metal";
#elif defined(__APPLE__) && defined(__x86_64__)
  std::string graphics_backend = "OpenGL";
#else
  std::string graphics_backend = "Vulkan";
#endif
  int width = 0;
  int height = 0;
  float resolution_scale = 1;
  bool fullscreen = true;
  bool vsync = true;
  bool widescreen_hack = false;
  bool enable_60fps = true;
  std::string anti_aliasing = "None";
  bool graphics_mods = true;
  bool custom_textures = true;

  // Input
  std::string controller;
  std::vector<std::string> controllers;

  // Debug
  bool show_stats = false;
  bool show_fps_in_title = false;

  // Netplay
  std::string netplay_nickname = "Player";
  std::string netplay_address = "127.0.0.1";
  std::uint16_t netplay_port = 2626;
  std::string netplay_buffer = "auto";
  std::string error;

  explicit operator bool() const { return error.empty(); }
};

const std::vector<GraphicsBackendOption> &SupportedGraphicsBackends();

// Canonicalizes anti-aliasing input ("none", "msaa4", "SSAAx2", "ssaax8", ...)
// to "None", "MSAAx{2|4|8}" or "SSAAx{2|4|8}".  Returns false for anything
// else.
bool ParseAntiAliasing(std::string value, std::string *result);

ConfigResult LoadConfig(const std::filesystem::path &user_directory,
                        bool create_if_missing);
bool SaveConfig(const std::filesystem::path &user_directory,
                const ConfigResult &config, std::string *error);
bool SaveConfig(const std::filesystem::path &user_directory,
                float resolution_scale, bool show_fps_in_title,
                std::string_view controller, std::string *error);
std::string
ReadConfiguredController(const std::filesystem::path &user_directory);
std::vector<std::string>
ReadConfiguredControllers(const std::filesystem::path &user_directory);
bool ControllerConfigExists(const std::filesystem::path &user_directory);
bool GenerateControllerConfig(const std::filesystem::path &user_directory,
                              std::span<const std::string> controllers,
                              std::string *message);
bool GenerateControllerConfig(const std::filesystem::path &user_directory,
                              std::string_view controller,
                              std::string *message);
bool EnsureControllerConfig(const std::filesystem::path &user_directory,
                            std::span<const std::string> controllers,
                            std::string *message);
bool EnsureControllerConfig(const std::filesystem::path &user_directory,
                            std::string_view controller, std::string *message);
} // namespace moderngekko::frontend
