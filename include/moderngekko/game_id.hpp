#pragma once

#include <string_view>
#include <vector>

// Comma-separated list of equivalent regional disc IDs (same executable),
// supplied by CMake from MODERNGEKKO_REQUIRED_DISK_ID_NTSCU/PAL/NTSCJ.
#ifndef MODERNGEKKO_REQUIRED_DISC_IDS
#define MODERNGEKKO_REQUIRED_DISC_IDS ""
#endif

namespace moderngekko
{
inline std::vector<std::string_view> ConfiguredDiscIds()
{
  std::vector<std::string_view> result;
  constexpr std::string_view ids = MODERNGEKKO_REQUIRED_DISC_IDS;
  std::size_t start = 0;
  while (start < ids.size())
  {
    const std::size_t comma = ids.find(',', start);
    const std::size_t end = comma == std::string_view::npos ? ids.size() : comma;
    if (end > start)
      result.push_back(ids.substr(start, end - start));
    if (comma == std::string_view::npos)
      break;
    start = comma + 1;
  }
  return result;
}

inline bool IsConfiguredDiscId(std::string_view id)
{
  if (id.empty())
    return false;
  for (const std::string_view configured : ConfiguredDiscIds())
    if (configured == id)
      return true;
  return false;
}

inline bool IsSonicColorsDiscId(std::string_view id)
{
  return IsConfiguredDiscId(id);
}

// Regional variants configured for this build are accepted interchangeably.
inline bool GameIdsMatch(std::string_view actual, std::string_view expected)
{
  if (actual == expected)
    return true;
  return IsConfiguredDiscId(actual) && IsConfiguredDiscId(expected);
}
}  // namespace moderngekko

namespace ModernGekko = moderngekko;
