#pragma once

// A mod car's working dash (docs/DASH_MODS.md): its file's [dash] section, with the needles, digits, bar and shift light of a
// body of its own, and [lap_box], a lap timer beside it. Each names objects of the .glb. The keys are those of Tourist Trophy
// R-Spec's mod bikes, less the bike's own (`parent`).

#include "gt4r/base/types.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gt4r::db {

using DashText = std::map<std::string, std::string>; // a section's keys and their text

struct ModCarDash {
    // The needles' own objects have these names. The others are named by the sections.
    static constexpr std::string_view kTach = "tach_needle", kSpeed = "speed_needle";

    struct Needle {
        std::array<float, 3> pivot{}, axis{};        // in the .glb's coordinates, the axis out of the dial
        std::vector<std::pair<float, float>> points; // reading and degrees from the modeled pose. Empty: no needle
        // Counterclockwise as seen from the axis' end. Held at the first and last point.
        float degrees(float reading) const;
    };
    Needle tach, speed;

    enum class Units { Kmh, Mph, Player } units = Units::Kmh;
    // A number's places from left to right, and its picture of 11 cells: 0 to 9, then N.
    struct Digits {
        std::vector<std::string> places;
        std::string picture;
    };
    Digits speed_digits, rpm_digits, gear_digit;
    std::string reverse; // shown in reverse, where the gear's digit is blank
    bool leading_zeros = false;

    std::vector<std::string> bar; // from the first segment to light to the last
    float bar_from = 0, bar_to = 0;

    std::string shift;
    float shift_rpm = 0;
    bool shift_blink = false;

    // [lap_box]: the running lap's time, its digits alone (the colon and the point are the model's), and the lap's number.
    Digits time_digits, lap_digits;
    int minute_places = 1, fraction_places = 1;
    bool lap_leading_zeros = true;

    // What the car is doing.
    struct Reading {
        int rpm = 0;
        int gear = 0;            // 0 neutral, -1 reverse
        float speed = 0;         // m/s
        bool player_mph = false; // the player's units
        int picture = 0;         // counts 60ths, for the blinking light
        s64 lap_ms = 0;          // the running lap's time
        int lap = 0;             // the lap the car is on, 1 the first; 0 none
    };
    bool miles(const Reading& r) const { return units == Units::Mph || (units == Units::Player && r.player_mph); }
    float tach_degrees(const Reading& r) const { return tach.degrees(float(r.rpm)); }
    float speed_degrees(const Reading& r) const;

    // Every lit object is built once, each digit in each of its places. A drawing picks these numbers.
    static constexpr int kCells = 11, kNeutral = 10;
    static constexpr int digit(size_t place, int cell) { return int(place) * kCells + cell; }
    // The numbers in their places' order.
    std::array<const Digits*, 5> numbers() const { return {&speed_digits, &rpm_digits, &gear_digit, &time_digits, &lap_digits}; }
    size_t places() const;
    int segment(size_t i) const { return digit(places(), 0) + int(i); }
    int light() const { return segment(bar.size()); }
    int reverse_sign() const { return light() + 1; }
    void show(const Reading& r, std::vector<u16>& out) const;

    // Every object the sections name, in lower case.
    std::vector<std::string> objects() const;
    // The digits' pictures, each once.
    std::vector<std::string> pictures() const;
    bool lit() const { return places() || !bar.empty() || !shift.empty() || !reverse.empty(); }
};

bool dash_key(std::string_view key);
bool lap_box_key(std::string_view key);
// The two sections' text, either of them empty. `max_rpm`: the car's own, if its file gives it. None, with what is wrong in
// `error`, for a bad section.
std::optional<ModCarDash> read_dash(const DashText& dash, const DashText& lap_box, std::optional<float> max_rpm, std::string* error);

} // namespace gt4r::db
