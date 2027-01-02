// A mod course's own lamps (formats/course/course_lights.*, docs/MODDING.md "Lights at night"): the [lights] section's lines,
// the lights of a .glb, when they are lit, and what is wrong with a section said.

#include "test_framework.h"

#include "gt4r/formats/course/course_lights.h"

#include <cmath>
#include <cstring>

using namespace gt4r;
using course::CourseLight;
using course::CourseLights;
using gt3r::Bytes;

namespace {

Bytes glb_of(std::string json) {
    while (json.size() % 4) json += ' ';
    Bytes out;
    const auto u32le = [&](gt3r::u32 v) { for (int i = 0; i < 4; ++i) out.push_back(gt3r::u8(v >> (8 * i))); };
    u32le(0x46546C67), u32le(2), u32le(gt3r::u32(20 + json.size())), u32le(gt3r::u32(json.size())), u32le(0x4E4F534A);
    out.insert(out.end(), json.begin(), json.end());
    return out;
}

CourseLights read(const std::string& text, const std::string& glb = {}) {
    return course::course_lights(gt3r::IniDocument::parse(text), [&](const std::string& p) { return p == "parts/lights.glb" && !glb.empty() ? std::optional<Bytes>(glb_of(glb)) : std::nullopt; });
}
bool wrong(const std::string& text, const std::string& glb = {}) {
    try {
        read(text, glb);
    } catch (const gt3r::FormatError&) {
        return true;
    }
    return false;
}
bool close_to(float a, float b) { return std::fabs(a - b) < 1e-3f; }

} // namespace

TEST(course_lights_lines) {
    CHECK(!read("[course]\nname = x\n").any() && read("[lights]\nwhen = always\n").when == CourseLights::When::Always);
    const CourseLights l = read("[lights]\nlamp = 1 2 3\ncolor = 0.5 1 0\nsize = 2\nlamp = 4 5 6 faces 0 -2 0 spread 90 light 30 flash 1 phase 0.5\nlamp = 7 8 9 color 1 0 0 bright 2\n");
    CHECK(l.lamps.size() == 3 && l.when == CourseLights::When::Night);
    CHECK((l.lamps[0].pos == std::array<float, 3>{-1, 2, -3}) && !l.lamps[0].faces() && l.lamps[0].size == 1);
    CHECK(l.lamps[1].faces() && close_to(l.lamps[1].dir[1], -1) && l.lamps[1].spread == 90 && l.lamps[1].light == 30 && l.lamps[1].size == 2 && l.lamps[1].rgb[0] == 0.5f);
    CHECK(l.lamps[1].flashing(0) == 0 && l.lamps[1].flashing(0.6) == 1 && l.lamps[0].flashing(5) == 1);
    CHECK(!l.lamps[2].faces() && l.lamps[2].rgb[1] == 0 && l.lamps[2].bright == 2 && l.lamps[2].light == l.lamps[0].light);
    for (const char* bad : {"lamp = 1 2", "lamp = 1 2 x", "lamp = 1 2 3 color 1 1", "lamp = 1 2 3 color 1 1 9", "lamp = 1 2 3 wide 4", "lamp = 1 2 3 faces 0 0 0", "size = big", "size = 1 2",
                            "when = noon", "when = 6-6", "when = 18-25", "lamps = 1 2 3", "from = parts/none.glb"})
        CHECK(wrong(std::string("[lights]\n") + bad + "\n"));
    std::string many = "[lights]\n";
    for (size_t i = 0; i <= CourseLights::kMax; ++i) many += "lamp = 1 2 3\n";
    CHECK(wrong(many));
}

TEST(course_lights_when) {
    const CourseLights night = read("[lights]\nlamp = 1 2 3\n"), always = read("[lights]\nwhen = always\nlamp = 1 2 3\n"), hours = read("[lights]\nwhen = 18:30 - 6\nlamp = 1 2 3\n");
    // The course's own time of day: by whether it is a night course.
    CHECK(night.level(std::nullopt, 0, false) == 0 && night.level(std::nullopt, 0, true) == 1 && always.level(std::nullopt, 0, false) == 1);
    CHECK(hours.level(std::nullopt, 0, false) == 0 && hours.level(std::nullopt, 0, true) == 1);
    // The clock: with the cars' lamps, always, or in its hours over midnight.
    CHECK(night.level(12.0f, 0, false) == 0 && close_to(night.level(18.7f, 0.4f, false), 0.4f) && always.level(12.0f, 0, false) == 1);
    CHECK(hours.level(12.0f, 0, false) == 0 && hours.level(18.4f, 1, false) == 0 && hours.level(23.9f, 0, false) == 1 && hours.level(0.5f, 0, false) == 1);
    CHECK(hours.level(18.625f, 0, false) > 0.4f && hours.level(18.625f, 0, false) < 0.6f && hours.level(6.1f, 1, false) == 0);
}

TEST(course_lights_glb) {
    const std::string lights = R"("extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","color":[1,0,0],"range":12},{"type":"spot","spot":{"outerConeAngle":0.5}},{"type":"directional"}]}})";
    const std::string glb = R"({"asset":{"version":"2.0"},)" + lights +
        R"(,"nodes":[{"translation":[10,0,0],"children":[1]},{"translation":[1,2,3],"extras":{"flash":2,"size":3},"extensions":{"KHR_lights_punctual":{"light":0}}},)"
        R"({"rotation":[-0.70710678,0,0,0.70710678],"extensions":{"KHR_lights_punctual":{"light":1}}},{"extensions":{"KHR_lights_punctual":{"light":2}}}]})";
    const CourseLights l = read("[lights]\nlight = 40\nfrom = parts/lights.glb\n", glb);
    CHECK(l.lamps.size() == 2);
    CHECK(close_to(l.lamps[0].pos[0], -11) && close_to(l.lamps[0].pos[1], 2) && close_to(l.lamps[0].pos[2], -3) && l.lamps[0].light == 12 && l.lamps[0].flash == 2 && l.lamps[0].size == 3);
    CHECK(l.lamps[0].rgb[0] == 1 && l.lamps[0].rgb[1] == 0 && !l.lamps[0].faces());
    CHECK(l.lamps[1].faces() && close_to(l.lamps[1].dir[1], -1) && close_to(l.lamps[1].spread, 57.296f) && l.lamps[1].light == 40);
    CHECK(wrong("[lights]\nfrom = parts/lights.glb\n", R"({"asset":{"version":"2.0"},"nodes":[]})"));
}
