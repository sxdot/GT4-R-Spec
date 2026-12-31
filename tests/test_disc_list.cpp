// The discs remembered apart from GT4 Revisited's (settings/disc_list.h).

#include "test_framework.h"

#include "gt4r/settings/disc_list.h"
#include "base/file.h"
#include "platform/recent_discs.h"

#include <filesystem>

using namespace gt4r;
namespace rd = gt3r::platform;

namespace {

const std::string kGt4 = "/discs/Gran Turismo 4.iso", kSpecII = "/discs/Spec II.iso", kPsp = "/discs/Spec II PSP cars.iso";

gt3r::IniDocument shared_config(const std::vector<std::string>& list, const std::string& current) {
    gt3r::IniDocument c;
    c.set("game", "start", "hub");
    c.set("game", "disc", current);
    rd::save_recent_discs(c, list);
    for (const std::string& p : list) rd::save_disc_record(c, p, {p == kGt4 ? "SCUS_973.28" : "SCUS_974.36", "1.00", "", "0", "", "", false, false});
    return c;
}

} // namespace

TEST(disc_list_takes_specii_discs_from_the_shared_config) {
    gt3r::IniDocument config = shared_config({kPsp, kGt4, kSpecII}, kPsp), own;
    CHECK(settings::take_specii_discs(config, own));
    CHECK(own.get("game", "disc") == kPsp);
    CHECK(rd::load_recent_discs(own) == (std::vector<std::string>{kPsp, kSpecII}));
    CHECK(rd::load_disc_record(own, kSpecII) && rd::load_disc_record(own, kPsp));
    // GT4 Revisited starts its own disc, and its other settings are as they were.
    CHECK(config.get("game", "disc") == kGt4 && config.get("game", "start") == "hub");
    CHECK(rd::load_recent_discs(config) == std::vector<std::string>{kGt4});
    CHECK(rd::load_disc_record(config, kGt4) && !rd::load_disc_record(config, kSpecII));
}

TEST(disc_list_leaves_gt4s_disc_alone) {
    gt3r::IniDocument config = shared_config({kGt4, kSpecII}, kGt4), own;
    CHECK(settings::take_specii_discs(config, own));
    CHECK(config.get("game", "disc") == kGt4 && own.get("game", "disc") == kSpecII);

    gt3r::IniDocument only_gt4 = shared_config({kGt4}, kGt4), none;
    const std::string before = only_gt4.serialize();
    CHECK(!settings::take_specii_discs(only_gt4, none));
    CHECK(only_gt4.serialize() == before && !none.get("game", "disc"));
}

TEST(disc_list_only_specii_leaves_no_disc_behind) {
    gt3r::IniDocument config = shared_config({kSpecII}, kSpecII), own;
    CHECK(settings::take_specii_discs(config, own));
    CHECK(config.get("game", "disc").value_or("").empty() && rd::load_recent_discs(config).empty());
}

TEST(disc_list_finds_the_images_in_a_folder) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "gt4r_test_disc_folder";
    fs::remove_all(dir);
    fs::create_directories(dir / "folder.iso");
    for (const char* name : {"Spec II.ISO", "b.chd", "opened.iso", ".hidden.iso", "config.ini", "iso"}) CHECK(gt3r::write_host_file((dir / name).string(), {}));
    const std::string base = dir.string() + "/";
    const std::vector<std::string> want{base + "Spec II.ISO", base + "b.chd"};
    CHECK(settings::discs_in_folder(base, {base + "opened.iso"}) == want);
    CHECK(settings::discs_in_folder(dir.string(), {base + "opened.iso"}) == want); // (no slash at its end)
    fs::remove_all(dir);
    CHECK(settings::discs_in_folder(base, {}).empty());
}
