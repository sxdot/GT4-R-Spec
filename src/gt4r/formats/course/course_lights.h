#pragma once

// A mod course's own lamps (docs/MODDING.md "Lights at night"): the [lights] section of its INI, lit at night, always or in
// hours of its own. Looks only: nothing of it is in the course file, and it changes no race.

#include "base/bytes.h"
#include "base/config.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gt4r::course {

struct CourseLight {
    std::array<float, 3> pos{};          // the course's own axes, metres
    std::array<float, 3> dir{0, 0, 0};   // the way it shines, a unit vector; all zero: all round
    std::array<float, 3> rgb{1, 0.85f, 0.6f};
    float size = 1;                      // its glow's, 1 a street lamp's (0: no glow drawn)
    float light = 22;                    // how far it lights what is around it, metres (0: a glow only)
    float bright = 1;                    // 0..4
    float spread = 120;                  // a lamp that faces a way: its cone, degrees across
    float flash = 0, phase = 0;          // flashes a second (0: steady), and where in its turn it starts (0..1)
    bool operator==(const CourseLight&) const = default;
    bool faces() const { return dir[0] != 0 || dir[1] != 0 || dir[2] != 0; }
    // Its share of its light `seconds` into the race: 1, or 1 and 0 in turn for a flashing one.
    float flashing(double seconds) const;
};

struct CourseLights {
    static constexpr size_t kMax = 256;
    enum class When { Night, Always, Hours };
    When when = When::Night;
    float on = 0, off = 0; // Hours: the hour they come on and the one they go off
    std::vector<CourseLight> lamps;
    bool operator==(const CourseLights&) const = default;
    bool any() const { return !lamps.empty(); }
    // How far they are lit, 0..1. `hour`: the race's clock (none: the course's own time of day, `night` whether that is night);
    // `dusk`: how far the cars' lamps are on at that hour (race::TodLook::lamps).
    float level(std::optional<float> hour, float dusk, bool night) const;
};

// The [lights] of a mod course's INI; none without the section. `file` reads a file of the mod by its path from the mod's
// folder (`from`, a .glb's point and spot lights). Throws FormatError with what is wrong.
CourseLights course_lights(const gt3r::IniDocument& ini, const std::function<std::optional<gt3r::Bytes>(const std::string&)>& file);

} // namespace gt4r::course
