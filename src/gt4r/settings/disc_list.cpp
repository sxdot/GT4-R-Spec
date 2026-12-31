#include "gt4r/settings/disc_list.h"

#include "base/file.h"
#include "platform/recent_discs.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace gt4r::settings {

namespace rd = gt3r::platform;

bool take_specii_discs(gt3r::IniDocument& config, gt3r::IniDocument& own) {
    const std::string current = config.get("game", "disc").value_or("");
    std::vector<std::string> list = rd::load_recent_discs(config);
    if (list.empty() && !current.empty()) list.push_back(current);
    std::vector<std::string> ours, theirs;
    std::vector<std::pair<std::string, rd::DiscRecord>> records;
    bool current_is_ours = false;
    for (const std::string& path : list) {
        const std::optional<rd::DiscRecord> record = rd::load_disc_record(config, path);
        if (!record || record->serial != "SCUS_974.36") {
            theirs.push_back(path);
            continue;
        }
        ours.push_back(path), records.emplace_back(path, *record);
        if (rd::same_disc_path(path, current)) current_is_ours = true;
    }
    if (ours.empty()) return false;
    own.set("game", "disc", ours.front());
    rd::save_recent_discs(own, ours);
    for (const auto& [path, record] : records) rd::save_disc_record(own, path, record);
    rd::save_recent_discs(config, theirs);
    if (current_is_ours) {
        if (theirs.empty()) config.remove("game", "disc");
        else config.set("game", "disc", theirs.front());
    }
    return true;
}

std::vector<std::string> discs_in_folder(const std::string& dir, const std::vector<std::string>& known) {
    const auto plain = [](std::string_view path) { // (the picker's paths have /private in front, SDL's have not)
        constexpr std::string_view kPrivate = "/private";
        return path.starts_with("/private/var/") ? path.substr(kPrivate.size()) : path;
    };
    std::string folder = dir;
    if (!folder.empty() && folder.back() != '/' && folder.back() != '\\') folder += '/';
    std::vector<std::string> found;
    for (const gt3r::HostDirEntry& e : gt3r::host_dir_entries(dir)) {
        const std::string name = gt3r::to_lower(e.name);
        if (e.dir || name.starts_with(".") || !(name.ends_with(".iso") || name.ends_with(".chd"))) continue;
        std::string path = folder + e.name;
        if (std::none_of(known.begin(), known.end(), [&](const std::string& k) { return rd::same_disc_path(plain(k), plain(path)); }))
            found.push_back(std::move(path));
    }
    return found;
}

} // namespace gt4r::settings
