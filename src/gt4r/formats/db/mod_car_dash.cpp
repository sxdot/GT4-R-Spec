#include "gt4r/formats/db/mod_car_dash.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <sstream>

namespace gt4r::db {

namespace {

constexpr std::string_view kDashKeys[] = {
    "tach_pivot", "tach_axis", "tach_sweep_deg", "tach_max", "tach_points",
    "speed_pivot", "speed_axis", "speed_sweep_deg", "speed_max", "speed_points", "speed_units",
    "digits", "speed_digits", "rpm_digits", "gear_digit", "gear_reverse", "leading_zeros",
    "speed_digits_picture", "rpm_digits_picture", "gear_digits_picture",
    "tach_bar", "tach_bar_range", "shift_light", "shift_rpm", "shift_blink"};
constexpr std::string_view kBoxKeys[] = {"digits", "time_format", "time_digits", "time_digits_picture", "lap_digits", "lap_digits_picture", "lap_leading_zeros"};

struct Bad {
    std::string why;
};
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
std::vector<std::string> split(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string word; in >> word;) out.push_back(std::move(word));
    return out;
}

struct Section {
    std::string name;
    const DashText& text;

    [[noreturn]] void bad(const std::string& why) const { throw Bad{"[" + name + "] " + why}; }
    const std::string* find(const std::string& key) const {
        const auto it = text.find(key);
        return it == text.end() ? nullptr : &it->second;
    }
    bool has(const std::string& key) const { return find(key) != nullptr; }
    float number(const std::string& key, const std::string& word) const {
        char* end = nullptr;
        const float x = std::strtof(word.c_str(), &end);
        if (word.empty() || *end || !std::isfinite(x)) bad(key + ": bad number '" + word + "'");
        return x;
    }
    std::vector<float> numbers(const std::string& key, size_t count) const {
        std::vector<float> out;
        for (const std::string& word : split(*find(key))) out.push_back(number(key, word));
        if (out.size() != count) bad(key + " takes " + std::to_string(count) + (count == 1 ? " number" : " numbers"));
        return out;
    }
    bool yes(const std::string& key, bool otherwise) const {
        const std::string* v = find(key);
        if (!v) return otherwise;
        const std::string word = lower(*v);
        if (word != "yes" && word != "no") bad(key + ": yes or no, not '" + *v + "'");
        return word == "yes";
    }
    std::vector<std::string> names(const std::string& key, size_t most) const {
        const std::string* v = find(key);
        if (!v) return {};
        std::vector<std::string> out = split(lower(*v));
        if (out.empty() || out.size() > most) bad(key + (most == 1 ? " takes one object name" : " takes 1 to " + std::to_string(most) + " object names"));
        return out;
    }
    std::string name_of(const std::string& key) const {
        const std::vector<std::string> n = names(key, 1);
        return n.empty() ? std::string() : n.front();
    }
    std::array<float, 3> point(const std::string& key) const {
        const std::vector<float> v = numbers(key, 3);
        return {v[0], v[1], v[2]};
    }

    ModCarDash::Needle needle(const std::string& which, std::optional<float> top) const {
        ModCarDash::Needle n;
        const auto key = [&](const char* s) { return which + s; };
        if (!has(key("_pivot")) && !has(key("_axis")) && !has(key("_sweep_deg")) && !has(key("_points")) && !has(key("_max"))) return n;
        for (const char* need : {"_pivot", "_axis"})
            if (!has(key(need))) bad(key(need) + " is needed for the needle");
        n.pivot = point(key("_pivot")), n.axis = point(key("_axis"));
        for (const float x : n.pivot)
            if (std::fabs(x) > 10) bad(key("_pivot") + " is in meters");
        const float length = std::hypot(n.axis[0], n.axis[1], n.axis[2]);
        if (!(length > 1e-4f) || !std::isfinite(length)) bad(key("_axis") + " has no direction");
        for (float& x : n.axis) x /= length;
        if (const std::string* list = find(key("_points"))) {
            if (has(key("_sweep_deg")) || has(key("_max")))
                bad("give " + key("_points") + ", or " + key("_sweep_deg") + " and " + key("_max") + ", not both");
            for (const std::string& word : split(*list)) {
                const size_t colon = word.find(':');
                if (colon == std::string::npos) bad(key("_points") + ": reading:degrees, not '" + word + "'");
                n.points.emplace_back(number(key("_points"), word.substr(0, colon)), number(key("_points"), word.substr(colon + 1)));
            }
            if (n.points.size() < 2 || n.points.size() > 32) bad(key("_points") + " takes 2 to 32 points");
            for (size_t i = 1; i < n.points.size(); ++i)
                if (n.points[i].first <= n.points[i - 1].first) bad(key("_points") + ": the readings must rise");
            return n;
        }
        if (!has(key("_sweep_deg"))) bad("the needle needs " + key("_sweep_deg") + " or " + key("_points"));
        if (has(key("_max"))) top = numbers(key("_max"), 1)[0];
        if (!top) bad(key("_max") + " is needed: the last number on the dial");
        if (!(*top > 0)) bad(key("_max") + " must be over 0");
        n.points = {{0.0f, 0.0f}, {*top, numbers(key("_sweep_deg"), 1)[0]}};
        return n;
    }
    ModCarDash::Digits digits(const std::string& key, const std::string& picture, size_t most) const {
        ModCarDash::Digits d;
        d.places = names(key, most);
        if (d.places.empty()) return d;
        if (const std::string* own = find(picture)) d.picture = *own;
        else if (const std::string* all = find("digits")) d.picture = *all;
        if (d.picture.empty()) bad(key + " needs a picture: digits = images/digits.png");
        if (!lower(d.picture).ends_with(".png")) bad("the picture '" + d.picture + "' must be a .png file");
        return d;
    }
};

void read_lap_box(const Section& in, ModCarDash& d) {
    // m:ss.t : the minutes' places and the fraction's
    const std::string format = in.has("time_format") ? lower(*in.find("time_format")) : "m:ss.t";
    const size_t colon = format.find(':');
    const std::string rest = colon == std::string::npos ? std::string() : format.substr(colon + 1);
    const std::string minutes = format.substr(0, colon), fraction = rest.size() > 3 ? rest.substr(3) : std::string();
    if ((minutes != "m" && minutes != "mm") || !(rest == "ss" || (rest.starts_with("ss.") && (fraction == "t" || fraction == "tt" || fraction == "ttt"))))
        in.bad("time_format: m or mm, :ss, then nothing, .t, .tt or .ttt (m:ss.t), not '" + format + "'");
    d.minute_places = int(minutes.size()), d.fraction_places = int(fraction.size());
    d.time_digits = in.digits("time_digits", "time_digits_picture", 7);
    const size_t places = size_t(d.minute_places + 2 + d.fraction_places);
    if (!d.time_digits.places.empty() && d.time_digits.places.size() != places)
        in.bad("time_digits: " + format + " takes " + std::to_string(places) + " object names, one for each digit");
    d.lap_digits = in.digits("lap_digits", "lap_digits_picture", 3);
    d.lap_leading_zeros = in.yes("lap_leading_zeros", true);
    if (d.time_digits.places.empty() && d.lap_digits.places.empty()) in.bad("give time_digits, lap_digits or both");
}

} // namespace

bool dash_key(std::string_view key) { return std::find(std::begin(kDashKeys), std::end(kDashKeys), key) != std::end(kDashKeys); }
bool lap_box_key(std::string_view key) { return std::find(std::begin(kBoxKeys), std::end(kBoxKeys), key) != std::end(kBoxKeys); }

std::optional<ModCarDash> read_dash(const DashText& dash, const DashText& lap_box, std::optional<float> max_rpm, std::string* error) try {
    const Section in{"dash", dash};
    ModCarDash d;
    if (const std::string* units = in.find("speed_units")) {
        const std::string word = lower(*units);
        if (word == "kmh" || word == "km/h") d.units = ModCarDash::Units::Kmh;
        else if (word == "mph") d.units = ModCarDash::Units::Mph;
        else if (word == "player") d.units = ModCarDash::Units::Player;
        else in.bad("speed_units: kmh, mph or player, not '" + *units + "'");
    }
    d.tach = in.needle("tach", max_rpm);
    d.speed = in.needle("speed", std::nullopt);
    d.speed_digits = in.digits("speed_digits", "speed_digits_picture", 3);
    d.rpm_digits = in.digits("rpm_digits", "rpm_digits_picture", 5);
    d.gear_digit = in.digits("gear_digit", "gear_digits_picture", 1);
    d.reverse = in.name_of("gear_reverse");
    d.leading_zeros = in.yes("leading_zeros", false);
    d.bar = in.names("tach_bar", 64);
    if (!d.bar.empty()) {
        if (in.has("tach_bar_range")) {
            const std::vector<float> range = in.numbers("tach_bar_range", 2);
            d.bar_from = range[0], d.bar_to = range[1];
        } else if (max_rpm) d.bar_to = *max_rpm;
        else in.bad("tach_bar needs tach_bar_range");
        if (d.bar_from < 0 || d.bar_to <= d.bar_from) in.bad("tach_bar_range: the first segment's rpm, then a higher one");
    }
    d.shift = in.name_of("shift_light");
    if (!d.shift.empty()) {
        if (!in.has("shift_rpm")) in.bad("shift_light needs shift_rpm");
        d.shift_rpm = in.numbers("shift_rpm", 1)[0];
    }
    d.shift_blink = in.yes("shift_blink", false);
    if (!lap_box.empty()) read_lap_box({"lap_box", lap_box}, d);

    std::set<std::string> seen;
    for (const std::string& name : d.objects())
        if (!seen.insert(name).second) in.bad("'" + name + "' is named twice");
    return d;
} catch (const Bad& b) {
    if (error) *error = b.why;
    return std::nullopt;
}

float ModCarDash::Needle::degrees(float reading) const {
    if (points.empty()) return 0;
    if (!(reading > points.front().first)) return points.front().second;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto [x0, y0] = points[i - 1];
        const auto [x1, y1] = points[i];
        if (reading < x1) return y0 + (y1 - y0) * (reading - x0) / (x1 - x0);
    }
    return points.back().second;
}

float ModCarDash::speed_degrees(const Reading& r) const { return speed.degrees(std::fabs(r.speed) * (miles(r) ? 2.2369363f : 3.6f)); }

size_t ModCarDash::places() const {
    size_t n = 0;
    for (const Digits* d : numbers()) n += d->places.size();
    return n;
}

void ModCarDash::show(const Reading& r, std::vector<u16>& out) const {
    out.clear();
    size_t place = 0;
    const auto put = [&](int id) { out.push_back(u16(id)); };
    // `shown`: the last places that always show, so standing still reads 0.
    const auto write = [&](size_t n, s64 value, size_t shown) {
        s64 top = 1;
        for (size_t i = 0; i < n; ++i) top *= 10;
        value = std::clamp<s64>(value, 0, top - 1);
        for (size_t i = 0; i < n; ++i) {
            top /= 10;
            if (value >= top || n - i <= shown) put(digit(place + i, int(value / top % 10)));
        }
        place += n;
    };
    // (rounded as the race display's)
    const s64 speed_shown = std::lround(std::min(std::fabs(r.speed), 1e6f) * (miles(r) ? 2.2369363f : 3.6f));
    write(speed_digits.places.size(), speed_shown, leading_zeros ? 3 : 1);
    write(rpm_digits.places.size(), r.rpm, leading_zeros ? 5 : 1);
    if (!gear_digit.places.empty()) {
        if (r.gear >= 0) put(digit(place, r.gear > 0 ? std::min(r.gear, 9) : kNeutral));
        ++place;
    }
    if (!time_digits.places.empty()) {
        // Cut off, not rounded: 59.99 s is not yet 1:00.0. Past the last time there are places for it stays there.
        const s64 most = (minute_places == 1 ? 10 : 100) * s64(60000) - 1, ms = std::clamp<s64>(r.lap_ms, 0, most);
        write(size_t(minute_places), ms / 60000, 1);
        write(2, ms / 1000 % 60, 2);
        const s64 part = fraction_places == 1 ? 100 : fraction_places == 2 ? 10 : 1;
        write(size_t(fraction_places), ms % 1000 / part, 3);
    }
    write(lap_digits.places.size(), r.lap, lap_leading_zeros ? 3 : 1);
    for (size_t i = 0; i < bar.size(); ++i) {
        const float at = bar.size() == 1 ? bar_from : bar_from + (bar_to - bar_from) * float(i) / float(bar.size() - 1);
        // A range from 0 leaves the bar dark with the engine off.
        if (r.rpm > 0 && float(r.rpm) >= at) put(segment(i));
    }
    if (!shift.empty() && float(r.rpm) >= shift_rpm && (!shift_blink || r.picture / 6 % 2 == 0)) put(light());
    if (!reverse.empty() && r.gear < 0) put(reverse_sign());
}

std::vector<std::string> ModCarDash::objects() const {
    std::vector<std::string> out;
    if (!tach.points.empty()) out.emplace_back(kTach);
    if (!speed.points.empty()) out.emplace_back(kSpeed);
    for (const Digits* d : numbers()) out.insert(out.end(), d->places.begin(), d->places.end());
    out.insert(out.end(), bar.begin(), bar.end());
    for (const std::string* one : {&shift, &reverse})
        if (!one->empty()) out.push_back(*one);
    return out;
}

std::vector<std::string> ModCarDash::pictures() const {
    std::vector<std::string> out;
    for (const Digits* d : numbers())
        if (!d->picture.empty() && std::find(out.begin(), out.end(), d->picture) == out.end()) out.push_back(d->picture);
    return out;
}

} // namespace gt4r::db
