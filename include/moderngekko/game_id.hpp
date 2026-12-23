#pragma once

#include <string_view>

namespace moderngekko
{
// Sonic Colors shipped with three regional disc IDs but the same main DOL.
// Modules and add-on mods built for one region are compatible with the others.
inline bool IsSonicColorsDiscId(std::string_view id)
{
  return id == "SNCE8P" || id == "SNCP8P" || id == "SNCJ8P";
}

inline bool GameIdsMatch(std::string_view actual, std::string_view expected)
{
  if (actual == expected)
    return true;
  return IsSonicColorsDiscId(actual) && IsSonicColorsDiscId(expected);
}
}  // namespace moderngekko

namespace ModernGekko = moderngekko;
