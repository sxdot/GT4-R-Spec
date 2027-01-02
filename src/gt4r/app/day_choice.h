#pragma once

// A race's time of day as the menus offer it (race/time_of_day.h): Quick race, the event creator and the campaign creator.

#include "gt4r/race/time_of_day.h"

#include <cstdlib>
#include <functional>
#include <string>

namespace gt4r {

class App;
class PageRows;

// The time of day a race is drawn at (race/time_of_day.h): its start, by a named time or an hour, and its clock's speed.
struct DayChoice {
    int time = 0, speed = 0; // TimeOfDay::time_name's and speed_name's indices
    static DayChoice parse(const std::string& time, const std::string& speed) {
        DayChoice d;
        d.time = race::TimeOfDay::time_index(time);
        if (!speed.empty()) d.speed = race::TimeOfDay::speed_index(std::atoi(speed.c_str()));
        return d;
    }
    std::string time_text() const { return race::TimeOfDay::time_key(time); }
    std::string speed_text() const { return std::to_string(race::TimeOfDay::speed_value(speed)); }
    // Into the race's options (they go with it into its replays): nothing for the course's own.
    template <class Options> void put(Options& options) const { race::TimeOfDay::put(options, time, speed); }
};

// Whether a course can take another time of day (TimeOfDay::course_can; kept until the mods change).
bool day_course(App& app, const std::string& course);
// The "Time of day" and "Time speed" rows; a course made for the evening or the night keeps its own.
void day_rows(App& app, PageRows& r, const std::string& course, DayChoice now, std::function<void(DayChoice)> set);

} // namespace gt4r
