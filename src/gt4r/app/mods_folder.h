#pragma once

// GT4 R-Spec shares its data folder with GT4 Revisited. Its mods can be kept apart: r-spec-mods.txt in the data folder names
// the folder (UTF-8, the whole path on a line of its own; lines starting with # are notes). GT Mod Manager writes it. The game
// makes it, naming no folder, when it is not there: that is how GT Mod Manager knows that this version reads it.

#include <string>
#include <string_view>

namespace gt4r {

inline constexpr const char* kModsFolderFile = "r-spec-mods.txt";
inline constexpr std::string_view kModsFolderNote =
    "# The folder of GT4 R-Spec's mods, when it is not the one it shares with GT4 Revisited. GT Mod Manager writes it here.\n";

// The folder the file names, without a separator at its end ("": none, the data folder's mods then). A path that is not
// whole (relative to wherever the game was started) counts as none.
inline std::string named_mods_folder(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3); // (an editor's byte order mark)
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        if (line.empty() || line.front() == '#') continue;
        const bool drive = line.size() > 3 && line[1] == ':' && (line[2] == '/' || line[2] == '\\');
        const bool share = line.size() > 2 && line[0] == '\\' && line[1] == '\\';
        if (!drive && !share && line.front() != '/') return {};
        while (line.size() > 1 && (line.back() == '/' || line.back() == '\\')) line.remove_suffix(1);
        return line.size() > 1 ? std::string(line) : std::string();
    }
    return {};
}

} // namespace gt4r
