#pragma once

#include <memory>
#include <string>

class BootSessionData;

namespace moderngekko::detail {
void SetExternalUICommon(bool external);
void SetBootSessionData(std::unique_ptr<BootSessionData> boot_session_data);

// Redirect Dolphin's internal machine data directories (Wii NAND, Backup,
// Dump, GC) into a temporary workspace instead of the user folder.  Call after
// UICommon::SetUserDirectory() and before UICommon::Init(); apply the matching
// Config overrides after UICommon::Init() and clean up once UICommon has shut
// down.
std::string PrepareRuntimeUserDataPaths();
void ApplyRuntimeUserDataPaths(const std::string &temp_root);
void CleanupRuntimeUserDataPaths(const std::string &temp_root);
} // namespace moderngekko::detail
