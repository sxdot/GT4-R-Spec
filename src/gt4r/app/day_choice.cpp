#include "gt4r/app/day_choice.h"

#include "gt4r/app/app.h"
#include "gt4r/app/page.h"

#include "vfs/vfs.h"

#include <map>
#include <vector>

namespace gt4r {

bool day_course(App& app, const std::string& course) {
    gt3r::Vfs* vfs = app.vfs();
    if (!vfs || course.empty() || (app.db() && app.db()->prologue())) return false;
    static std::map<std::string, bool> known;
    static const gt3r::Vfs* of = nullptr;
    static auto generation = app.mods_generation();
    if (of != vfs || generation != app.mods_generation()) known.clear(), of = vfs, generation = app.mods_generation();
    if (const auto it = known.find(course); it != known.end()) return it->second;
    bool can = false;
    try {
        if (const std::optional<Bytes> file = vfs->read("crs/" + course)) can = race::TimeOfDay::course_can(course, *file);
    } catch (const std::exception&) {
    }
    return known[course] = can;
}

void day_rows(App& app, PageRows& r, const std::string& course, DayChoice now, std::function<void(DayChoice)> set) {
    using race::TimeOfDay;
    if (!day_course(app, course)) {
        r.info("Time of day", "The course's own");
        return;
    }
    std::vector<std::string> times, speeds;
    for (int i = 0; i < TimeOfDay::kTimes; ++i) times.push_back(TimeOfDay::time_name(i));
    for (int i = 0; i < TimeOfDay::kSpeeds; ++i) speeds.push_back(TimeOfDay::speed_name(i));
    r.choice("Time of day", times, size_t(now.time), [now, set](size_t i) { set({int(i), now.speed}); });
    r.choice("Time speed", speeds, size_t(now.speed), [now, set](size_t i) { set({now.time, int(i)}); });
}

} // namespace gt4r
