#pragma once

// The discs this game remembers, in a file of their own: specii-discs.ini in the data folder, with the engine's keys
// ([game] disc and recent1.., [disc_library]: platform/recent_discs.h). The data folder is GT4 Revisited's too, and its
// config.ini names the disc that game starts: neither game takes the other's.

#include "base/config.h"

#include <string>
#include <vector>

namespace gt4r::settings {

inline constexpr const char* kDiscListFile = "specii-discs.ini";

// The Spec II discs a version before this file (0.9.9 and earlier) kept in config.ini, moved to `own`: GT4 Revisited is left with
// the discs it plays, and the last of those as its own. Which is which the discs' records say; one without a record stays.
// True when one was moved (for the caller to save both).
bool take_specii_discs(gt3r::IniDocument& config, gt3r::IniDocument& own);

// The disc images (.iso, .chd) in `dir` itself, by name, without those of `known` (paths). For the iPhone's app folder, which the
// player fills in the Files app: the image there needs no file picker. An iOS path is known with /private in front or without.
std::vector<std::string> discs_in_folder(const std::string& dir, const std::vector<std::string>& known);

} // namespace gt4r::settings
