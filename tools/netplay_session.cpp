#include "netplay_session.hpp"

#include "netplay_compatibility.hpp"

#include "Core/Boot/Boot.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/IOS/FS/FileSystem.h"
#include "Core/NetPlay/NetPlayClient.h"
#include "Core/NetPlay/NetPlayServer.h"
#include "Core/PowerPC/PowerPC.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"
#include "runtime/dolphin_runtime_internal.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace moderngekko::frontend {
namespace {
struct ControllerOption {
  std::string label;
  std::string device;
};

bool IsVirtualGamepadName(std::string_view name) {
  // Steam Input publishes a "Steam Virtual Gamepad" for each physical pad.
  // Listing both makes the same controller appear twice and occupy two ports.
  std::string lower(name);
  std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return lower.find("virtual") != std::string::npos;
}

std::vector<ControllerOption> EnumerateControllers() {
  std::vector<ControllerOption> result;
  std::unordered_map<std::string, int> device_ids;
  int count = 0;
  SDL_JoystickID *joystick_ids = SDL_GetJoysticks(&count);
  for (int i = 0; i < count; ++i) {
    const SDL_JoystickID joystick_id = joystick_ids[i];
    if (!SDL_IsGamepad(joystick_id))
      continue;
    const char *name_value = SDL_GetGamepadNameForID(joystick_id);
    const std::string name =
        name_value && *name_value ? name_value : "Unknown Controller";
    // Keep the id counter in step with Dolphin's own SDL device ids, including
    // the virtual entries we then skip.
    const int device_id = device_ids[name]++;
    if (IsVirtualGamepadName(name))
      continue;
    result.push_back({device_id == 0
                          ? name
                          : name + " (" + std::to_string(device_id + 1) + ")",
                      "SDL/" + std::to_string(device_id) + "/" + name});
  }
  SDL_free(joystick_ids);
  return result;
}

class SessionUI final : public NetPlay::NetPlayUI {
public:
  explicit SessionUI(std::shared_ptr<UICommon::GameFile> game)
      : m_game(std::move(game)) {}

  void SetClient(NetPlay::NetPlayClient *client) {
    std::lock_guard lock(m_mutex);
    m_client = client;
  }

  void SetHosting(bool hosting) {
    std::lock_guard lock(m_mutex);
    m_hosting = hosting;
  }

  void SetRuntime(Runtime *runtime) {
    std::lock_guard lock(m_mutex);
    m_runtime = runtime;
  }

  bool TakeStartRequest() { return m_start_requested.exchange(false); }

  std::unique_ptr<BootSessionData> TakeBootData() {
    std::lock_guard lock(m_mutex);
    return std::move(m_boot_data);
  }

  std::string Error() {
    std::lock_guard lock(m_mutex);
    return m_error;
  }

  std::string Status() {
    std::lock_guard lock(m_mutex);
    return m_status;
  }

  u32 BufferSize() const { return m_buffer_size.load(); }

  bool ConnectionLost() const { return m_connection_lost.load(); }

  void BootGame(const std::string &,
                std::unique_ptr<BootSessionData> boot_session_data) override {
    std::lock_guard lock(m_mutex);
    m_boot_data = std::move(boot_session_data);
  }

  void StopGame() override {
    std::lock_guard lock(m_mutex);
    if (m_runtime)
      m_runtime->RequestStop();
  }

  bool IsHosting() const override { return m_hosting; }

  void Update() override {}

  void AppendChat(const std::string &msg) override {
    std::lock_guard lock(m_mutex);
    m_status = msg;
  }

  void OnMsgChangeGame(const NetPlay::SyncIdentifier &,
                       const std::string &name) override {
    std::lock_guard lock(m_mutex);
    m_status = "Game: " + name;
  }

  void OnMsgChangeGBARom(int, const NetPlay::GBAConfig &) override {}

  void OnMsgStartGame() override { m_start_requested = true; }

  void OnMsgStopGame() override { StopGame(); }

  void OnMsgPowerButton() override { StopGame(); }

  void OnPlayerConnect(const std::string &player) override {
    std::lock_guard lock(m_mutex);
    m_status = player + " joined";
  }

  void OnPlayerDisconnect(const std::string &player) override {
    std::lock_guard lock(m_mutex);
    m_status = player + " left";
  }

  void OnPadBufferChanged(u32 buffer) override { m_buffer_size = buffer; }

  void OnHostInputAuthorityChanged(bool) override {}

  void OnDesync(u32 frame, const std::string &player) override {
    {
      std::lock_guard lock(m_mutex);
      m_error = "Desync at frame " + std::to_string(frame);
      if (!player.empty())
        m_error += " reported for " + player;
    }
    StopGame();
  }

  void OnConnectionLost() override {
    m_connection_lost = true;
    {
      std::lock_guard lock(m_mutex);
      m_error = "Connection to the netplay host was lost";
    }
    StopGame();
  }

  void OnConnectionError(const std::string &message) override {
    std::lock_guard lock(m_mutex);
    m_error = message;
  }

  void OnTraversalError(Common::TraversalClient::FailureReason) override {
    OnConnectionError("Direct connection failed");
  }

  void OnTraversalStateChanged(Common::TraversalClient::State) override {}

  void OnGameStartAborted() override {
    std::lock_guard lock(m_mutex);
    m_error = "Game start was aborted";
  }

  void OnGolferChanged(bool, const std::string &) override {}
  void OnTtlDetermined(u8) override {}
  bool IsRecording() override { return false; }

  std::shared_ptr<const UICommon::GameFile>
  FindGameFile(const NetPlay::SyncIdentifier &sync_identifier,
               NetPlay::SyncIdentifierComparison *found) override {
    const auto comparison = m_game->CompareSyncIdentifier(sync_identifier);
    if (found)
      *found = comparison;
    return m_game;
  }

  std::string FindGBARomPath(const std::array<u8, 20> &, std::string_view,
                             int) override {
    return {};
  }

  void ShowGameDigestDialog(const std::string &) override {}
  void SetGameDigestProgress(int, int) override {}
  void SetGameDigestResult(int, const std::string &) override {}
  void AbortGameDigest() override {}
  void OnIndexAdded(bool, std::string) override {}
  void OnIndexRefreshFailed(std::string) override {}

  void ShowChunkedProgressDialog(const std::string &title, u64 data_size,
                                 std::span<const int>) override {
    std::lock_guard lock(m_mutex);
    m_status = title;
    m_progress_size = data_size;
    m_progress = 0;
  }

  void HideChunkedProgressDialog() override {
    std::lock_guard lock(m_mutex);
    m_progress_size = 0;
    m_progress = 0;
  }

  void SetChunkedProgress(int, u64 progress) override {
    std::lock_guard lock(m_mutex);
    m_progress = progress;
  }

  void SetHostWiiSyncData(std::vector<u64> titles,
                          std::string redirect_folder) override {
    std::lock_guard lock(m_mutex);
    if (m_client)
      m_client->SetWiiSyncData(nullptr, std::move(titles),
                               std::move(redirect_folder));
  }

private:
  std::shared_ptr<UICommon::GameFile> m_game;
  mutable std::mutex m_mutex;
  NetPlay::NetPlayClient *m_client = nullptr;
  Runtime *m_runtime = nullptr;
  bool m_hosting = false;
  std::atomic<bool> m_start_requested{false};
  std::atomic<bool> m_connection_lost{false};
  std::atomic<u32> m_buffer_size{5};
  std::unique_ptr<BootSessionData> m_boot_data;
  std::string m_error;
  std::string m_status;
  u64 m_progress_size = 0;
  u64 m_progress = 0;
};

class LobbyWindow {
public:
  bool Open(WindowSystem window_system) {
#if defined(__linux__)
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER,
                window_system == WindowSystem::Wayland ? "wayland" : "x11");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
      return false;
    const float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    m_window = SDL_CreateWindow(
        "KirbyRecomp Netplay Lobby", static_cast<int>(820 * scale),
        static_cast<int>(600 * scale),
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!m_window)
      return false;
    m_renderer = SDL_CreateRenderer(m_window, "vulkan");
    if (!m_renderer)
      m_renderer = SDL_CreateRenderer(m_window, nullptr);
    if (!m_renderer)
      return false;
    SDL_SetRenderVSync(m_renderer, 1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetStyle().FontScaleDpi = scale;
    ImGui_ImplSDL3_InitForSDLRenderer(m_window, m_renderer);
    ImGui_ImplSDLRenderer3_Init(m_renderer);
    m_open = true;
    return true;
  }

  ~LobbyWindow() { Close(); }

  void Close() {
    if (!m_open)
      return;
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(m_renderer);
    SDL_DestroyWindow(m_window);
    SDL_Quit();
    m_renderer = nullptr;
    m_window = nullptr;
    m_open = false;
  }

  bool Frame() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        return false;
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    return true;
  }

  void Present() {
    ImGui::Render();
    const ImGuiIO &io = ImGui::GetIO();
    SDL_SetRenderScale(m_renderer, io.DisplayFramebufferScale.x,
                       io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(m_renderer, 18, 20, 28, 255);
    SDL_RenderClear(m_renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), m_renderer);
    SDL_RenderPresent(m_renderer);
  }

private:
  SDL_Window *m_window = nullptr;
  SDL_Renderer *m_renderer = nullptr;
  bool m_open = false;
};

bool RunLobbyWindow(RuntimeConfig &runtime_config,
                    ConfigResult &frontend_config, NetplayOptions &options,
                    SessionUI &ui, NetPlay::NetPlayClient &client,
                    NetPlay::NetPlayServer *server) {
  LobbyWindow window;
  if (!window.Open(runtime_config.window_system))
    return false;

  std::vector<ControllerOption> available = EnumerateControllers();
  auto last_refresh = std::chrono::steady_clock::now();
  bool running = true;
  while (running) {
    if (!window.Frame())
      break;

    const auto now = std::chrono::steady_clock::now();
    if (now - last_refresh >= std::chrono::seconds(1)) {
      available = EnumerateControllers();
      last_refresh = now;
    }

    const std::vector<const NetPlay::Player *> players = client.GetPlayers();
    const NetPlay::PadMappingArray pad_mapping = client.GetPadMapping();
    const NetPlay::PadMappingArray wiimote_mapping = client.GetWiimoteMapping();

    if (ui.TakeStartRequest())
      client.StartGame(runtime_config.game_root.string() + "/sys/main.dol");
    auto boot_data = ui.TakeBootData();
    if (boot_data) {
      detail::SetBootSessionData(std::move(boot_data));
      window.Close();
      return true;
    }

    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("KirbyRecomp Netplay", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted(server ? "Hosting direct-IP netplay"
                                  : "Connected to direct-IP host");
    if (server) {
      ImGui::Text("UDP port: %u", server->GetPort());
      for (const std::string &interface_name : server->GetInterfaceSet())
        ImGui::Text("%s: %s", interface_name.c_str(),
                    server->GetInterfaceHost(interface_name).c_str());
    } else {
      ImGui::Text("Host: %s:%u", options.address.c_str(), options.port);
    }
    ImGui::Text("Input buffer: %u frames%s", ui.BufferSize(),
                server && options.buffer == "auto" ? " (auto)" : "");
    ImGui::Separator();

    if (ImGui::BeginTable("players", 4,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
      ImGui::TableSetupColumn("Player");
      ImGui::TableSetupColumn("Ping");
      ImGui::TableSetupColumn("Controllers");
      ImGui::TableSetupColumn("Game");
      ImGui::TableHeadersRow();
      for (const NetPlay::Player *player : players) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const bool is_local = client.IsLocalPlayer(player->pid);
        ImGui::Text("%s%s", player->name.c_str(), is_local ? " (you)" : "");
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%u ms", player->ping);
        ImGui::TableSetColumnIndex(2);
        std::string slots;
        for (std::size_t i = 0; i < pad_mapping.size(); ++i) {
          if (pad_mapping[i] != player->pid)
            continue;
          if (!slots.empty())
            slots += ", ";
          slots += "Pad " + std::to_string(i + 1);
        }
        for (std::size_t i = 0; i < wiimote_mapping.size(); ++i) {
          if (wiimote_mapping[i] != player->pid)
            continue;
          if (!slots.empty())
            slots += ", ";
          slots += "Wii " + std::to_string(i + 1);
        }
        ImGui::TextUnformatted(slots.empty() ? "None" : slots.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextUnformatted(
            player->game_status == NetPlay::SyncIdentifierComparison::SameGame
                ? "Match"
                : "Mismatch");
      }
      ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Local sideways Wii Remotes");
    for (const ControllerOption &controller : available) {
      bool selected =
          std::ranges::contains(options.controllers, controller.device);
      ImGui::BeginDisabled(!selected && options.controllers.size() >= 4);
      if (ImGui::Checkbox(controller.label.c_str(), &selected)) {
        if (selected)
          options.controllers.push_back(controller.device);
        else if (options.controllers.size() > 1)
          std::erase(options.controllers, controller.device);
        frontend_config.controllers = options.controllers;
        frontend_config.controller = options.controllers.front();
        std::string error;
        if (!GenerateControllerConfig(runtime_config.user_directory,
                                      options.controllers, &error) ||
            !SaveConfig(runtime_config.user_directory, frontend_config,
                        &error)) {
          ui.AppendChat(error);
        }
      }
      ImGui::EndDisabled();
    }

    if (server) {
      const bool can_start = client.DoAllPlayersHaveGame();
      ImGui::BeginDisabled(!can_start);
      if (ImGui::Button("Start", ImVec2(140, 38)))
        server->RequestStartGame();
      ImGui::EndDisabled();
      if (!can_start)
        ImGui::TextDisabled("Every player must have the same game");
    }

    const std::string status = ui.Status();
    const std::string error = ui.Error();
    if (!status.empty())
      ImGui::TextWrapped("%s", status.c_str());
    if (!error.empty())
      ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "%s", error.c_str());
    ImGui::End();
    window.Present();

    if (ui.ConnectionLost())
      running = false;
  }
  return false;
}
} // namespace

int RunNetplayLobby(RuntimeConfig runtime_config, ConfigResult frontend_config,
                    NetplayOptions options) {
  if (options.controllers.empty())
    return static_cast<int>(NetplayExitCode::InvalidConfiguration);

  std::cerr << "netplay: initializing Dolphin services\n";
  UICommon::SetUserDirectory(runtime_config.user_directory.string());
  struct ScopedUserDataPaths {
    std::string root;
    ~ScopedUserDataPaths() { detail::CleanupRuntimeUserDataPaths(root); }
  };
  ScopedUserDataPaths user_data_paths{detail::PrepareRuntimeUserDataPaths()};
  UICommon::Init();
  detail::ApplyRuntimeUserDataPaths(user_data_paths.root);
  detail::SetExternalUICommon(true);

  Config::SetBase(Config::MAIN_CPU_THREAD, true);
  Config::SetBase(Config::MAIN_CPU_CORE, PowerPC::CPUCore::StaticRecomp);
  Config::SetBase(Config::NETPLAY_SAVEDATA_LOAD, true);
  Config::SetBase(Config::NETPLAY_SAVEDATA_WRITE, true);
  Config::SetBase(Config::NETPLAY_SAVEDATA_SYNC_ALL_WII, false);
  Config::SetBase(Config::NETPLAY_SYNC_CODES, false);
  Config::SetBase(Config::NETPLAY_STRICT_SETTINGS_SYNC, true);
  Config::SetBase(Config::NETPLAY_NETWORK_MODE, std::string("fixeddelay"));
  Config::SetBase(Config::NETPLAY_USE_INDEX, false);

  auto game = std::make_shared<UICommon::GameFile>(
      (runtime_config.game_root / "sys/main.dol").string());
  if (!game->IsValid()) {
    detail::SetExternalUICommon(false);
    UICommon::Shutdown();
    return static_cast<int>(NetplayExitCode::InvalidConfiguration);
  }

  const GameInspectResult inspected = InspectGame(runtime_config.game_root);
  if (!inspected) {
    detail::SetExternalUICommon(false);
    UICommon::Shutdown();
    return static_cast<int>(NetplayExitCode::InvalidConfiguration);
  }
  SessionUI ui(game);
  const NetPlay::NetTraversalConfig direct{};
  std::unique_ptr<NetPlay::NetPlayServer> server;
  std::unique_ptr<NetPlay::NetPlayClient> client;
  if (options.role == NetplayRole::Host) {
    std::cerr << "netplay: opening host on UDP port " << options.port << '\n';
    ui.SetHosting(true);
    server = std::make_unique<NetPlay::NetPlayServer>(options.port, false, &ui,
                                                      direct);
    if (!server->is_connected) {
      server.reset();
      detail::SetExternalUICommon(false);
      UICommon::Shutdown();
      return static_cast<int>(NetplayExitCode::Failed);
    }
    server->SetHostInputAuthority(false);
    if (options.buffer != "auto")
      server->AdjustPadBufferSize(
          static_cast<unsigned int>(std::stoul(options.buffer)));
    server->ChangeGame(game->GetSyncIdentifier(),
                       inspected.metadata->game_name);
    client = std::make_unique<NetPlay::NetPlayClient>(
        "127.0.0.1", server->GetPort(), &ui, options.nickname, direct);
  } else {
    std::cerr << "netplay: connecting to " << options.address << ':'
              << options.port << '\n';
    client = std::make_unique<NetPlay::NetPlayClient>(
        options.address, options.port, &ui, options.nickname, direct);
  }

  if (!client->IsConnected()) {
    const std::string error = ui.Error();
    if (!error.empty())
      std::cerr << "netplay: " << error << '\n';
    client.reset();
    server.reset();
    detail::SetExternalUICommon(false);
    UICommon::Shutdown();
    // The refactored NetPlay client reports the server's rejection text through
    // the dialog interface; map it back onto the CLI's exit codes.
    if (error.find("version") != std::string::npos)
      return static_cast<int>(NetplayExitCode::VersionMismatch);
    if (error.find("full") != std::string::npos)
      return static_cast<int>(NetplayExitCode::ServerFull);
    if (error.find("running") != std::string::npos)
      return static_cast<int>(NetplayExitCode::GameRunning);
    if (error.find("Nickname") != std::string::npos)
      return static_cast<int>(NetplayExitCode::NicknameRejected);
    return static_cast<int>(NetplayExitCode::HostUnavailable);
  }
  ui.SetClient(client.get());
  std::cerr << "netplay: connected; opening lobby\n";

  int result = 0;
  bool remain = true;
  while (remain) {
    const bool boot = RunLobbyWindow(runtime_config, frontend_config, options,
                                     ui, *client, server.get());
    if (!boot)
      break;

    auto created = Runtime::Create(runtime_config);
    if (!created) {
      result = 1;
      break;
    }
    ui.SetRuntime(created.runtime.get());
    const RuntimeRunResult run_result = created.runtime->Run();
    ui.SetRuntime(nullptr);
    client->Stop();
    client->StopGame();
    created.runtime.reset();
    if (run_result.error)
      result = 1;
    remain = !ui.ConnectionLost();
  }

  client.reset();
  server.reset();
  detail::SetExternalUICommon(false);
  UICommon::Shutdown();
  return result;
}
} // namespace moderngekko::frontend
