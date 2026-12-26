#include "cache_affinity.hpp"
#include "frontend_config.hpp"
#include "dol_patch.hpp"
#include "moderngekko/game.hpp"
#include "moderngekko/game_id.hpp"
#include "moderngekko/runtime.hpp"
#include "netplay_session.hpp"

#include "Common/StringUtil.h"
#include "DiscIO/DiscExtractor.h"
#include "DiscIO/Filesystem.h"
#include "DiscIO/Volume.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(MODERNGEKKO_DISC_PREPARER_FILENAME) && \
    defined(MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID) && \
    defined(MODERNGEKKO_REQUIRED_DISC_ID)
#include <SDL3/SDL.h>
#endif

#if defined(_WIN32)
// For the affinity/priority setup in main(). WIN32_LEAN_AND_MEAN keeps the
// winsock and GDI surface out of a translation unit that only needs the
// processor-topology and process calls.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
#ifndef MODERNGEKKO_RUNNER_NAME
#define MODERNGEKKO_RUNNER_NAME "ColorsRecomp"
#endif

#ifndef MODERNGEKKO_USER_DIRECTORY_NAME
#define MODERNGEKKO_USER_DIRECTORY_NAME "ColorsRecomp"
#endif

volatile std::sig_atomic_t s_stop_requested = 0;

void HandleStopSignal(int) { s_stop_requested = 1; }

void Usage() {
  std::cerr << "usage: " MODERNGEKKO_RUNNER_NAME
               " [--install <disc-image>] [--game <extracted-root>] [--module <path>]\n"
               "       [--user-dir <path>] [--title <text>] [--load-state <path>]\n"
               "       [--graphics <backend>] [--audio <backend>]\n"
               "       [--mods <directory>] [--no-mods]\n"
               "       [--wayland] [-X11] [--headless] [--allow-interpreter]\n"
               "       [--cache-affinity | --no-cache-affinity]\n"
               "       [--60fps | --no-60fps]\n"
               "       [--graphics-mods | --no-graphics-mods]\n"
               "       [--custom-textures | --no-custom-textures]\n"
               "       [--anti-aliasing <None|MSAAx2/4/8|SSAAx2/4/8>]\n"
               "       [--netplay-host | --netplay-join <host>] "
               "[--netplay-port <port>]\n"
               "       [--nickname <name>] [--buffer <auto|1-20>] "
               "[--controller <device>]...\n"
               "       --install <disc-image> extracts a supported ROM image "
               "into the user directory and exits.\n"
               "       With no --game, boots <user-dir>/Game, or the path in "
               "<user-dir>/default-game.txt when present.\n";
}

std::filesystem::path
DefaultGameFile(const std::filesystem::path &user_directory,
                const std::filesystem::path &executable_directory) {
#ifdef MODERNGEKKO_PORTABLE_DEFAULT_GAME
  return executable_directory / "default-game.txt";
#else
  return user_directory / "default-game.txt";
#endif
}

std::filesystem::path
ReadDefaultGame(const std::filesystem::path &user_directory,
                const std::filesystem::path &executable_directory) {
  const std::filesystem::path default_file =
      DefaultGameFile(user_directory, executable_directory);
  std::ifstream file(default_file);
  std::string path;
  std::getline(file, path);
  if (!path.empty() && path.back() == '\r')
    path.pop_back();
  if (path.empty())
    return {};
  std::filesystem::path result(path);
  if (result.is_relative())
    result = executable_directory / result;
  return result;
}

std::filesystem::path
DefaultGameRoot(const std::filesystem::path &user_directory,
                const std::filesystem::path &executable_directory) {
#ifdef MODERNGEKKO_PORTABLE_DEFAULT_GAME
  const std::filesystem::path root = executable_directory / "Game";
  (void)user_directory;
#else
  const std::filesystem::path root = user_directory / "Game";
  (void)executable_directory;
#endif
  return root;
}

std::filesystem::path DefaultUserDirectory() {
#ifdef MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS
#if defined(_WIN32)
  if (const char *user_profile = std::getenv("USERPROFILE"))
    return std::filesystem::path(user_profile) / "Documents" /
           MODERNGEKKO_USER_DIRECTORY_NAME;
#endif
  if (const char *home = std::getenv("HOME"))
    return std::filesystem::path(home) / "Documents" /
           MODERNGEKKO_USER_DIRECTORY_NAME;
#endif
#if defined(_WIN32)
  if (const char *app_data = std::getenv("APPDATA"))
    return std::filesystem::path(app_data) /
           MODERNGEKKO_USER_DIRECTORY_NAME;
#endif
  if (const char *xdg = std::getenv("XDG_DATA_HOME"))
    return std::filesystem::path(xdg) / MODERNGEKKO_USER_DIRECTORY_NAME;
  if (const char *home = std::getenv("HOME"))
    return std::filesystem::path(home) / ".local" / "share" /
           MODERNGEKKO_USER_DIRECTORY_NAME;
  return std::string(MODERNGEKKO_USER_DIRECTORY_NAME) + "-user";
}

std::string LibrarySuffix() {
#if defined(_WIN32)
  return ".dll";
#elif defined(__APPLE__)
  return ".dylib";
#else
  return ".so";
#endif
}

bool IsAcceptedDiscId(const std::string &disc_id) {
#ifdef MODERNGEKKO_REQUIRED_DISC_ID
  return moderngekko::GameIdsMatch(disc_id, MODERNGEKKO_REQUIRED_DISC_ID);
#else
  (void)disc_id;
  return true;
#endif
}

std::vector<std::string> ModuleGameIdsFor(const std::string &disc_id) {
  std::vector<std::string> ids;
  const auto add = [&](const std::string &id) {
    for (const auto &existing : ids)
      if (existing == id)
        return;
    ids.push_back(id);
  };
  add(disc_id);
  if (moderngekko::IsConfiguredDiscId(disc_id)) {
    for (const std::string_view configured : moderngekko::ConfiguredDiscIds())
      add(std::string(configured));
  }
  return ids;
}

std::filesystem::path ExecutableDirectory(const char *argv0) {
  std::error_code ec;
#if defined(__linux__)
  const std::filesystem::path proc_executable =
      std::filesystem::read_symlink("/proc/self/exe", ec);
  if (!ec)
    return proc_executable.parent_path();
  ec.clear();
#endif
  const std::filesystem::path executable =
      std::filesystem::weakly_canonical(argv0, ec);
  return ec ? std::filesystem::current_path() : executable.parent_path();
}

bool WriteDefaultGame(const std::filesystem::path &user_directory,
                      const std::filesystem::path &executable_directory,
                      const std::filesystem::path &game,
                      std::string *error) {
  const std::filesystem::path destination =
      DefaultGameFile(user_directory, executable_directory);
  std::error_code ec;
  std::filesystem::create_directories(destination.parent_path(), ec);
  std::ofstream file(destination, std::ios::trunc);
  if (!file) {
    if (error)
      *error = "can't save default-game.txt";
    return false;
  }
  std::filesystem::path stored = game;
#ifdef MODERNGEKKO_PORTABLE_DEFAULT_GAME
  const std::filesystem::path relative =
      std::filesystem::relative(game, executable_directory, ec);
  if (!ec && !relative.empty())
    stored = relative;
#endif
  file << stored.string() << '\n';
  return static_cast<bool>(file);
}

std::string RequiredGameError(const moderngekko::GameMetadata &metadata) {
#ifdef MODERNGEKKO_REQUIRED_DISC_ID
  if (!IsAcceptedDiscId(metadata.disc_id)) {
    return "expected disc ID " MODERNGEKKO_REQUIRED_DISC_ID ", found " +
           metadata.disc_id;
  }
#endif
#ifdef MODERNGEKKO_REQUIRED_DOL_SHA256
  if (metadata.dol_sha256 != MODERNGEKKO_REQUIRED_DOL_SHA256)
    return "main DOL does not match the pinned release";
#endif
#ifdef MODERNGEKKO_REQUIRED_REL_SHA256
  if (metadata.rel_sha256 != MODERNGEKKO_REQUIRED_REL_SHA256)
    return "_Main.rel does not match the pinned release";
#endif
#ifdef MODERNGEKKO_REQUIRED_ASSETS_SHA256
  if (metadata.assets_sha256 != MODERNGEKKO_REQUIRED_ASSETS_SHA256)
    return "game assets do not match the pinned release";
#endif
  return {};
}

bool ApplyBundledDolPatch(const std::filesystem::path &game_root,
                          const std::filesystem::path &release_directory,
                          bool *changed, std::string *error) {
#ifdef MODERNGEKKO_DOL_PATCH_MANIFEST
  if (game_root.empty() || !std::filesystem::is_directory(game_root)) {
    *changed = false;
    return true;
  }
  return moderngekko::frontend::ApplyDolPatchManifest(
      game_root / "sys" / "main.dol",
      release_directory / MODERNGEKKO_DOL_PATCH_MANIFEST, changed, error);
#else
  (void)game_root;
  (void)release_directory;
  (void)changed;
  (void)error;
  *changed = false;
  return true;
#endif
}

std::optional<std::filesystem::path>
PrepareInstallDisc(const std::filesystem::path &image,
                   const std::filesystem::path &user_directory,
                   const std::filesystem::path &release_directory,
                   std::string *error) {
  std::unique_ptr<DiscIO::Volume> source =
      DiscIO::CreateVolume(image.string());
  if (!source) {
    *error = "Dolphin rejected the selected disc image";
    return std::nullopt;
  }
  const std::string source_id = source->GetGameID(source->GetGamePartition());
#ifdef MODERNGEKKO_REQUIRED_DISC_ID
  if (IsAcceptedDiscId(source_id))
    return image;
#endif
#if defined(MODERNGEKKO_DISC_PREPARER_FILENAME) && \
    defined(MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID) && \
    defined(MODERNGEKKO_REQUIRED_DISC_ID)
  if (source_id != MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID) {
    *error = "expected clean " MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID " or patched " MODERNGEKKO_REQUIRED_DISC_ID
             "; selected " + source_id;
    return std::nullopt;
  }
  const std::filesystem::path output =
      user_directory / "Setup" / "SonicRidersTE-2.4.6.1.iso";
  std::error_code ec;
  std::filesystem::create_directories(output.parent_path(), ec);
  if (ec) {
    *error = "can't create setup directory: " + ec.message();
    return std::nullopt;
  }
  std::cout << "Applying Tournament Edition 2.4.6.1...\n";
  const std::filesystem::path preparer =
      release_directory / MODERNGEKKO_DISC_PREPARER_FILENAME;
  const std::array<std::string, 5> storage = {
      preparer.string(), "--input", image.string(), "--output", output.string()};
  std::array<const char *, 6> arguments{};
  for (std::size_t i = 0; i < storage.size(); ++i)
    arguments[i] = storage[i].c_str();
  SDL_Process *process = SDL_CreateProcess(arguments.data(), false);
  if (!process) {
    *error = "can't start Tournament Edition patcher: " +
             std::string(SDL_GetError());
    return std::nullopt;
  }
  int exit_code = 1;
  const bool waited = SDL_WaitProcess(process, true, &exit_code);
  SDL_DestroyProcess(process);
  if (!waited || exit_code != 0) {
    *error = "Tournament Edition patching failed";
    return std::nullopt;
  }
  return output;
#else
  *error = "this disc is not the pinned patched release";
  return std::nullopt;
#endif
}

int InstallGameFromImage(const std::filesystem::path &image_argument,
                         const std::filesystem::path &user_directory,
                         const std::filesystem::path &release_directory) {
  std::error_code ec;
  const std::filesystem::path image =
      std::filesystem::absolute(image_argument, ec);
  const std::filesystem::path image_path = ec ? image_argument : image;
  ec.clear();
  if (!std::filesystem::is_regular_file(image_path, ec) || ec) {
    std::cerr << "disc image not found: " << image_argument.string() << '\n';
    return 2;
  }

  std::cout << "Opening " << image_path.string() << "...\n";
  std::string preparation_error;
  const std::optional<std::filesystem::path> prepared =
      PrepareInstallDisc(image_path, user_directory, release_directory,
                         &preparation_error);
  if (!prepared) {
    std::cerr << "install failed: " << preparation_error << '\n';
    return 1;
  }
  std::unique_ptr<DiscIO::Volume> volume =
      DiscIO::CreateVolume(prepared->string());
  if (!volume) {
    std::cerr << "install failed: Dolphin rejected the prepared disc image\n";
    return 1;
  }
  const DiscIO::Partition partition = volume->GetGamePartition();
  const DiscIO::FileSystem *filesystem = volume->GetFileSystem(partition);
  if (!filesystem || !filesystem->IsValid()) {
    std::cerr << "install failed: Dolphin could not read the game partition filesystem\n";
    return 1;
  }
  const std::string disc_id = volume->GetGameID(partition);
  if (disc_id.size() != 6) {
    std::cerr << "install failed: the selected image has an invalid disc ID\n";
    return 1;
  }
#ifdef MODERNGEKKO_REQUIRED_DISC_ID
  if (!IsAcceptedDiscId(disc_id)) {
    std::cerr << "install failed: this build requires disc ID "
              << MODERNGEKKO_REQUIRED_DISC_ID
              << " (or a configured regional disc ID); selected " << disc_id
              << '\n';
    return 1;
  }
#endif

#ifdef MODERNGEKKO_PORTABLE_DEFAULT_GAME
  const std::filesystem::path games_directory = release_directory;
  const std::filesystem::path output = games_directory / "Game";
#else
  const std::filesystem::path games_directory = user_directory / "games";
  const std::filesystem::path output = games_directory / disc_id;
#endif
  if (std::filesystem::is_directory(output, ec)) {
    bool changed = false;
    std::string patch_error;
    if (!ApplyBundledDolPatch(output, release_directory, &changed,
                              &patch_error)) {
      std::cerr << "install failed: existing extraction patching failed: "
                << patch_error << '\n';
      return 1;
    }
  }
  const auto existing = moderngekko::InspectGame(output);
  if (existing && RequiredGameError(*existing.metadata).empty()) {
    std::string error;
    if (!WriteDefaultGame(user_directory, release_directory, output, &error)) {
      std::cerr << "install failed: " << error << '\n';
      return 1;
    }
    std::cout << "Game already installed: " << output.string() << '\n';
    return 0;
  }

  // Also accept a manually prepared install already selected by default-game.txt
  // or the legacy <user-dir>/Game location.
  std::filesystem::path default_target =
      ReadDefaultGame(user_directory, release_directory);
  if (default_target.empty())
    default_target = DefaultGameRoot(user_directory, release_directory);
  if (default_target != output) {
    const auto existing_default = moderngekko::InspectGame(default_target);
    if (existing_default && existing_default.metadata->disc_id == disc_id &&
        RequiredGameError(*existing_default.metadata).empty()) {
      std::string error;
      if (!WriteDefaultGame(user_directory, release_directory, default_target,
                            &error)) {
        std::cerr << "install failed: " << error << '\n';
        return 1;
      }
      std::cout << "Game already installed: " << default_target.string()
                << '\n';
      return 0;
    }
  }

  const std::filesystem::path staging =
      games_directory / (disc_id + ".extracting");
  std::filesystem::remove_all(staging, ec);
  ec.clear();
  std::filesystem::create_directories(staging / "files", ec);
  if (ec) {
    std::cerr << "install failed: can't create extraction directory: "
              << ec.message() << '\n';
    return 1;
  }

  std::cout << "Extracting system data...\n";
  if (!DiscIO::ExportSystemData(*volume, partition, staging.string())) {
    std::filesystem::remove_all(staging, ec);
    std::cerr << "install failed: Dolphin failed while extracting the disc system data\n";
    return 1;
  }

  std::cout << "Extracting game files...\n";
  const unsigned total =
      std::max(1u, filesystem->GetRoot().GetTotalChildren());
  unsigned completed = 0;
  DiscIO::ExportDirectory(
      *volume, partition, filesystem->GetRoot(), true, "",
      (staging / "files").string(),
      [&](const std::string &path) {
        (void)path;
        ++completed;
        if (completed % 32u == 0u || completed == total) {
          std::cout << "  Extracted " << completed << " / " << total
                    << " items\n";
        }
        return false;
      });

  bool dol_changed = false;
  std::string dol_patch_error;
  if (!ApplyBundledDolPatch(staging, release_directory, &dol_changed,
                            &dol_patch_error)) {
    std::filesystem::remove_all(staging, ec);
    std::cerr << "install failed: extracted DOL patching failed: "
              << dol_patch_error << '\n';
    return 1;
  }
  const auto inspected = moderngekko::InspectGame(staging);
  if (!inspected) {
    std::filesystem::remove_all(staging, ec);
    std::cerr << "install failed: extracted game validation failed: "
              << inspected.error << '\n';
    return 1;
  }
  const std::string identity_error = RequiredGameError(*inspected.metadata);
  if (!identity_error.empty()) {
    std::filesystem::remove_all(staging, ec);
    std::cerr << "install failed: extracted game validation failed: "
              << identity_error << '\n';
    return 1;
  }

  std::filesystem::remove_all(output, ec);
  ec.clear();
  std::filesystem::rename(staging, output, ec);
  if (ec) {
    std::filesystem::remove_all(staging, ec);
    std::cerr << "install failed: can't publish extracted game: "
              << ec.message() << '\n';
    return 1;
  }
  std::string error;
  if (!WriteDefaultGame(user_directory, release_directory, output, &error)) {
    std::cerr << "install failed: " << error << '\n';
    return 1;
  }
  std::cout << "Installation complete: " << output.string() << '\n';
  return 0;
}

void SetEnvironment(const char *name, const char *value) {
#if defined(_WIN32)
  _putenv_s(name, value);
#else
  setenv(name, value, 1);
#endif
}
} // namespace

int RunMain(int argc, char **argv) {
#if defined(_WIN32)
  if (!std::getenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD"))
    _putenv_s("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD", "0");
#else
  setenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD", "0", 0);
#endif
  moderngekko::RuntimeConfig config;
  config.user_directory = DefaultUserDirectory();
  const std::filesystem::path executable_directory =
      ExecutableDirectory(argv[0]);
#ifdef MODERNGEKKO_DEFAULT_WINDOW_TITLE
  config.window_title = MODERNGEKKO_DEFAULT_WINDOW_TITLE;
#endif
  std::filesystem::path module_path;
  bool use_default_mods = true;
  std::optional<bool> cli_graphics_mods;
  std::optional<bool> cli_custom_textures;
  std::optional<std::string> cli_anti_aliasing;
  std::optional<std::filesystem::path> install_image;
  std::optional<moderngekko::frontend::NetplayRole> netplay_role;
  std::string netplay_address;
  std::optional<std::uint16_t> netplay_port;
  std::string netplay_nickname;
  std::string netplay_buffer;
  std::vector<std::string> netplay_controllers;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    const auto value = [&](const char *option) -> const char * {
      if (i + 1 >= argc) {
        std::cerr << option << " requires a value\n";
        std::exit(2);
      }
      return argv[++i];
    };
    if (arg == "--game")
      config.game_root = value("--game");
    else if (arg == "--install")
      install_image = std::filesystem::path(value("--install"));
    else if (arg == "--module")
      module_path = value("--module");
    else if (arg == "--user-dir")
      config.user_directory = value("--user-dir");
    else if (arg == "--title")
      config.window_title = value("--title");
    else if (arg == "--load-state")
    {
      // Checked here rather than left to the boot path: a state that is not
      // there would otherwise boot to the title screen and look like it worked.
      std::filesystem::path state = StringToPath(value("--load-state"));
      if (!std::filesystem::is_regular_file(state))
      {
        std::cerr << "savestate not found: " << PathToString(state) << '\n';
        return 2;
      }
      config.load_state_path = std::move(state);
    }
    else if (arg == "--graphics")
      config.graphics.backend = value("--graphics");
    else if (arg == "--audio")
      config.audio.backend = value("--audio");
    else if (arg == "--mods")
      config.mod_directories.emplace_back(value("--mods"));
    else if (arg == "--no-mods")
      use_default_mods = false;
    else if (arg == "-X11" || arg == "--x11")
      config.window_system = moderngekko::WindowSystem::X11;
    else if (arg == "--wayland")
      config.window_system = moderngekko::WindowSystem::Wayland;
    else if (arg == "--mute")
      config.audio.mute = true;
    else if (arg == "--automation-dir")
      config.automation.directory = value("--automation-dir");
    else if (arg == "--headless")
      config.headless = true;
    else if (arg == "--allow-interpreter")
      config.allow_interpreter = true;
    else if (arg == "--cache-affinity" || arg == "--no-cache-affinity")
      // Already handled before the run started, in PinProcessToLargestCache().
      // Accepted here so the parse does not reject it, and on every platform so
      // a shared script can pass it without knowing the host.
      ;
    else if (arg == "--60fps")
      SetEnvironment("COLORS_60FPS", "1");
    else if (arg == "--no-60fps")
      SetEnvironment("COLORS_60FPS", "0");
    else if (arg == "--graphics-mods")
      cli_graphics_mods = true;
    else if (arg == "--no-graphics-mods")
      cli_graphics_mods = false;
    else if (arg == "--custom-textures")
      cli_custom_textures = true;
    else if (arg == "--no-custom-textures")
      cli_custom_textures = false;
    else if (arg == "--anti-aliasing") {
      std::string parsed;
      if (!moderngekko::frontend::ParseAntiAliasing(value("--anti-aliasing"),
                                                    &parsed)) {
        std::cerr << "--anti-aliasing must be None, MSAAx2/4/8 or "
                     "SSAAx2/4/8\n";
        return 2;
      }
      cli_anti_aliasing = std::move(parsed);
    } else if (arg == "--netplay-host")
      netplay_role = moderngekko::frontend::NetplayRole::Host;
    else if (arg == "--netplay-join") {
      netplay_role = moderngekko::frontend::NetplayRole::Join;
      netplay_address = value("--netplay-join");
    } else if (arg == "--netplay-port") {
      const std::string port_value = value("--netplay-port");
      unsigned int port = 0;
      const auto parsed = std::from_chars(
          port_value.data(), port_value.data() + port_value.size(), port);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != port_value.data() + port_value.size() || port == 0 ||
          port > 65535) {
        std::cerr << "--netplay-port must be between 1 and 65535\n";
        return 2;
      }
      netplay_port = static_cast<std::uint16_t>(port);
    } else if (arg == "--nickname")
      netplay_nickname = value("--nickname");
    else if (arg == "--buffer")
      netplay_buffer = value("--buffer");
    else if (arg == "--controller")
      netplay_controllers.emplace_back(value("--controller"));
    else if (arg == "--help" || arg == "-h") {
      Usage();
      return 0;
    } else {
      std::cerr << "unknown option: " << arg << '\n';
      Usage();
      return 2;
    }
  }
  if (install_image) {
    return InstallGameFromImage(*install_image, config.user_directory,
                                executable_directory);
  }
  if (config.game_root.empty()) {
    config.game_root =
        ReadDefaultGame(config.user_directory, executable_directory);
    if (config.game_root.empty())
      config.game_root =
          DefaultGameRoot(config.user_directory, executable_directory);
  }
  std::cout << "game root: " << config.game_root.string() << "\nuser directory: "
            << config.user_directory.string() << '\n';
  {
    std::error_code ec;
    std::filesystem::path absolute_game_root =
        std::filesystem::absolute(config.game_root, ec);
    if (ec)
      absolute_game_root = config.game_root;
    const std::string game_root_env = absolute_game_root.string();
    SetEnvironment("COLORS_GAME_ROOT", game_root_env.c_str());
  }

  auto frontend_config =
      moderngekko::frontend::LoadConfig(config.user_directory, true);
  if (!frontend_config) {
    std::cerr << "invalid config.ini: " << frontend_config.error << '\n';
    return 2;
  }
  config.graphics.internal_resolution_scale = frontend_config.resolution_scale;
  if (config.graphics.backend.empty())
    config.graphics.backend = frontend_config.graphics_backend;
  config.fullscreen = frontend_config.fullscreen;
  config.vsync = frontend_config.vsync;
  config.graphics.widescreen_hack = frontend_config.widescreen_hack;
  config.show_fps_in_title = frontend_config.show_fps_in_title;
  config.enable_60fps = frontend_config.enable_60fps;
  config.show_stats = frontend_config.show_stats;
  config.graphics.graphics_mods =
      cli_graphics_mods.value_or(frontend_config.graphics_mods);
  config.graphics.custom_textures =
      cli_custom_textures.value_or(frontend_config.custom_textures);
  config.graphics.anti_aliasing =
      cli_anti_aliasing.value_or(frontend_config.anti_aliasing);
  if (use_default_mods) {
    config.mod_directories.push_back(executable_directory / "Mods");
    config.mod_directories.push_back(config.user_directory / "Mods");
  }

  if (!netplay_role && !frontend_config.controller.empty()) {
    std::string controller_message;
    if (!moderngekko::frontend::EnsureControllerConfig(
            config.user_directory, frontend_config.controller,
            &controller_message)) {
      std::cerr << "controller configuration: " << controller_message << '\n';
      return 2;
    }
    std::cout << "controller configuration: " << controller_message << '\n';
  }

#ifdef MODERNGEKKO_DOL_PATCH_MANIFEST
  bool dol_changed = false;
  std::string dol_patch_error;
  if (!moderngekko::frontend::ApplyDolPatchManifest(
          config.game_root / "sys" / "main.dol",
          executable_directory / MODERNGEKKO_DOL_PATCH_MANIFEST, &dol_changed,
          &dol_patch_error)) {
    std::cerr << "DOL patching failed: " << dol_patch_error << '\n';
    return 2;
  }
  if (dol_changed)
    std::cout << "Applied native DOL patches\n";
#endif
  const auto inspected = moderngekko::InspectGame(config.game_root);
  if (!inspected) {
    std::cerr << "invalid game: " << inspected.error << '\n';
    return 2;
  }

#ifdef MODERNGEKKO_REQUIRED_DISC_ID
  if (!IsAcceptedDiscId(inspected.metadata->disc_id)) {
    std::cerr << "unsupported disc ID: expected "
              << MODERNGEKKO_REQUIRED_DISC_ID;
    if (moderngekko::IsConfiguredDiscId(MODERNGEKKO_REQUIRED_DISC_ID))
      std::cerr << " (or a configured regional disc ID)";
    std::cerr << ", got " << inspected.metadata->disc_id << '\n';
    return 2;
  }
#endif
#ifdef MODERNGEKKO_REQUIRED_DOL_SHA256
  if (inspected.metadata->dol_sha256 != MODERNGEKKO_REQUIRED_DOL_SHA256) {
    std::cerr << "unsupported main DOL: this release requires its pinned game build\n";
    return 2;
  }
#endif
#ifdef MODERNGEKKO_REQUIRED_REL_SHA256
  if (inspected.metadata->rel_sha256 != MODERNGEKKO_REQUIRED_REL_SHA256) {
    std::cerr << "unsupported _Main.rel: this release requires its pinned game build\n";
    return 2;
  }
#endif

  // Compatibility discovery belongs to the runner, never the runtime library.
  if (module_path.empty()) {
    if (const char *env = std::getenv("STATICRECOMP_MODULE"))
      module_path = env;
    else {
      for (const std::string &module_id :
           ModuleGameIdsFor(inspected.metadata->disc_id)) {
        const std::string module_name =
            "g" + module_id + "_recomp" + LibrarySuffix();
        const auto bundled = executable_directory / module_name;
        if (std::filesystem::is_regular_file(bundled)) {
          module_path = bundled;
          break;
        }
        const auto user_module =
            config.user_directory / "StaticRecompModules" / module_name;
        if (std::filesystem::is_regular_file(user_module)) {
          module_path = user_module;
          break;
        }
      }
    }
  }
  if (!module_path.empty())
    config.module =
        moderngekko::ModuleSource::DynamicPath(std::move(module_path));

  if (!config.headless && config.graphics.backend.empty())
#if defined(_WIN32)
    config.graphics.backend = "D3D";
#elif defined(__APPLE__) && defined(__arm64__)
    config.graphics.backend = "Metal";
#elif defined(__APPLE__) && defined(__x86_64__)
    config.graphics.backend = "OGL";
#else
    config.graphics.backend = "Vulkan";
#endif

  if (netplay_role) {
    moderngekko::frontend::NetplayOptions options;
    options.role = *netplay_role;
    options.address = netplay_address.empty() ? frontend_config.netplay_address
                                              : netplay_address;
    options.port = netplay_port.value_or(frontend_config.netplay_port);
    options.nickname = netplay_nickname.empty()
                           ? frontend_config.netplay_nickname
                           : netplay_nickname;
    options.buffer = netplay_buffer.empty() ? frontend_config.netplay_buffer
                                            : netplay_buffer;
    const std::vector<std::string> configured_controllers =
        moderngekko::frontend::ReadConfiguredControllers(config.user_directory);
    options.controllers =
        netplay_controllers.empty()
            ? (configured_controllers.empty() ? frontend_config.controllers
                                              : configured_controllers)
            : netplay_controllers;
    if (options.controllers.empty() && !frontend_config.controller.empty())
      options.controllers.push_back(frontend_config.controller);
    if (options.controllers.empty()) {
      std::cerr << "netplay requires at least one selected controller\n";
      return 2;
    }
    frontend_config.netplay_address = options.address;
    frontend_config.netplay_port = options.port;
    frontend_config.netplay_nickname = options.nickname;
    frontend_config.netplay_buffer = options.buffer;
    frontend_config.controllers = options.controllers;
    frontend_config.controller = options.controllers.front();
    std::string controller_message;
    if (!moderngekko::frontend::EnsureControllerConfig(
            config.user_directory, options.controllers, &controller_message)) {
      std::cerr << "controller configuration: " << controller_message << '\n';
      return 2;
    }
    std::string save_error;
    if (!moderngekko::frontend::SaveConfig(config.user_directory,
                                           frontend_config, &save_error)) {
      std::cerr << "configuration: " << save_error << '\n';
      return 2;
    }
    std::cerr << "netplay: runner started\n";
    return moderngekko::frontend::RunNetplayLobby(
        std::move(config), std::move(frontend_config), std::move(options));
  }

  auto created = moderngekko::Runtime::Create(std::move(config));
  if (!created) {
    std::cerr << "initialization failed: " << created.error->message << '\n';
    return 1;
  }
  std::cout << "audio backend: " << created.runtime->GetConfig().audio.backend
            << '\n';

  std::signal(SIGINT, HandleStopSignal);
  std::signal(SIGTERM, HandleStopSignal);
  std::jthread signal_watcher([&](std::stop_token stop_token) {
    while (!stop_token.stop_requested()) {
      if (s_stop_requested) {
        s_stop_requested = 0;
        created.runtime->RequestStop();
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  });
  const moderngekko::RuntimeRunResult result = created.runtime->Run();
  signal_watcher.request_stop();
  if (result.error) {
    std::cerr << "runtime failed: " << result.error->message << '\n';
    return 1;
  }
  return 0;
}

// Optionally confine the process to the cores that share the largest L3.
//
// The emulated CPU is a single serial instruction stream, so nothing here is
// about parallelism -- core usage stays at 1.00 either way. It is about cache
// residency. A recompiled module is one dispatch switch spanning the whole
// game, which lives or dies on staying in L3, and on a chip with 3D V-Cache on
// one CCD only, Windows migrating the thread between dies makes it repeatedly
// lose its working set. Measured on a 9950X3D: 55.41 -> 70.42 fps, +27%.
//
// This applies to every Dolphin thread, not only the emulated CPU thread, so it
// stays opt-in: enable it with --cache-affinity, or MODERNGEKKO_CACHE_AFFINITY=1
// for callers that cannot add an argument. --no-cache-affinity forces it off
// even when the environment asks for it, which is what an A/B harness wants.
//
// Measured across four titles on a 9950X3D (96 MB L3 on one CCD), C backend,
// three interleaved rounds per scene, same module and savestate throughout:
//
//   Pokemon Colosseum        +20.6%    Mario Kart: Double Dash!!   +32.9%
//   Luigi's Mansion          +11.7%    Skyward Sword               +35.6%
//
// Twelve of twelve scenes improved, +5% to +43%, mean +25.2%. Pinning also cuts
// run-to-run spread sharply -- one Colosseum scene went from +-0.297 to +-0.015
// standard error over three samples -- so it makes benchmarking cheaper as well
// as faster. All of that is one machine and one topology, which is why the flag
// stays default-off: a uniform-L3 part has nothing to gain, and a caller who
// pins the wrong way can only lose.
//
// argv is scanned directly because pinning has to happen before the run starts,
// which is well before the normal argument parse in RunMain().
void PinProcessToLargestCache(int argc, char **argv) {
  bool enabled = moderngekko::frontend::AffinityEnabled(
      std::getenv("MODERNGEKKO_CACHE_AFFINITY"));
  for (int i = 1; i < argc; i++) {
    const std::string_view arg(argv[i]);
    if (arg == "--cache-affinity")
      enabled = true;
    else if (arg == "--no-cache-affinity")
      enabled = false;
  }
  if (!enabled)
    return;

#if defined(_WIN32)

  DWORD length = 0;
  GetLogicalProcessorInformationEx(RelationCache, nullptr, &length);
  if (length == 0)
    return;
  std::vector<char> buffer(length);
  if (!GetLogicalProcessorInformationEx(
          RelationCache,
          reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &length))
    return;

  const moderngekko::frontend::CacheDomain domain =
      moderngekko::frontend::LargestSharedCache(buffer.data(), length);
  if (!domain)
    return;

  if (moderngekko::frontend::ApplyCacheDomain(GetCurrentProcess(), domain).affinity_set) {
    std::cout << "[perf] pinned to the cores sharing the largest L3 (" << (domain.size >> 20)
              << " MB), mask 0x" << std::hex << static_cast<unsigned long long>(domain.mask)
              << std::dec << '\n';
  }

#elif defined(__linux__)
  const moderngekko::frontend::CacheDomain domain =
      moderngekko::frontend::LargestSharedCache();
  if (!domain)
    return;

  // 0, not getpid(): this has to cover the threads Dolphin spawns after it, and
  // a pid argument is documented to move the calling thread only.
  if (moderngekko::frontend::ApplyCacheDomain(0, domain).affinity_set) {
    std::cout << "[perf] pinned to the " << domain.cpus.size()
              << " CPUs sharing the largest L3 (" << (domain.size >> 20) << " MB)"
              << '\n';
  }
#endif
}

int main(int argc, char **argv) {
  try {
    PinProcessToLargestCache(argc, argv);
    return RunMain(argc, argv);
  } catch (const std::exception &error) {
    std::cerr << "fatal error: " << error.what() << '\n';
  } catch (...) {
    std::cerr << "fatal error: unknown exception\n";
  }
  return 1;
}
