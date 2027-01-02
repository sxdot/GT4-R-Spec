#include "gt4r/formats/course/course_lights.h"

#include "formats/json.h"
#include "formats/model/gltf.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace gt4r::course {

using gt3r::FormatError;

namespace {

constexpr float kFade = 0.25f; // hours: a lamp with hours of its own takes a quarter of an hour to come on

std::optional<float> number(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    const float f = std::strtof(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(f)) return std::nullopt;
    return f;
}

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

// "18", "18.5" or "18:30".
std::optional<float> hour_of(const std::string& s) {
    const size_t colon = s.find(':');
    const std::optional<float> h = number(s.substr(0, colon));
    std::optional<float> m = 0.0f;
    if (colon != std::string::npos) m = number(s.substr(colon + 1));
    if (!h || !m || *m < 0 || *m >= 60) return std::nullopt;
    const float v = *h + *m / 60.0f;
    return v >= 0 && v <= 24 ? std::optional<float>(v) : std::nullopt;
}

struct Setting {
    const char* key;
    float CourseLight::*to;
    float low, high;
};
constexpr Setting kSettings[] = {
    {"size", &CourseLight::size, 0, 20},      {"light", &CourseLight::light, 0, 200}, {"bright", &CourseLight::bright, 0, 4},
    {"spread", &CourseLight::spread, 2, 180}, {"flash", &CourseLight::flash, 0, 10},  {"phase", &CourseLight::phase, 0, 1},
};
const Setting* setting(const std::string& key) {
    for (const Setting& s : kSettings)
        if (key == s.key) return &s;
    return nullptr;
}
std::string range_text(const Setting& s) { return std::string(s.key) + " is a number from " + std::to_string(int(s.low)) + " to " + std::to_string(int(s.high)); }

// The word(s) from `at` of a line into `l`; past them. `what`: the line, for an error.
size_t take(CourseLight& l, const std::vector<std::string>& w, size_t at, const std::string& what) {
    const std::string key = gt3r::to_lower(w[at]);
    const auto three = [&](float low, float high) {
        std::array<float, 3> v{};
        for (size_t i = 0; i < 3; ++i) {
            const std::optional<float> f = at + 1 + i < w.size() ? number(w[at + 1 + i]) : std::nullopt;
            if (!f || *f < low || *f > high) throw FormatError("[lights] " + key + " needs three numbers" + (key == "color" ? " from 0 to 1" : "") + ": '" + what + "'");
            v[i] = *f;
        }
        return v;
    };
    if (key == "color") return l.rgb = three(0, 1), at + 4;
    if (key == "faces") {
        const std::array<float, 3> v = three(-1e6f, 1e6f);
        const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (n < 1e-6f) throw FormatError("[lights] faces needs a direction: '" + what + "'");
        return l.dir = {-v[0] / n, v[1] / n, -v[2] / n}, at + 4; // (the .glb's axes to the course's: a half turn about the height)
    }
    const Setting* s = setting(key);
    if (!s) throw FormatError("[lights] does not know '" + w[at] + "' (faces, color, size, light, bright, spread, flash, phase): '" + what + "'");
    const std::optional<float> f = at + 1 < w.size() ? number(w[at + 1]) : std::nullopt;
    if (!f || *f < s->low || *f > s->high) throw FormatError("[lights] " + range_text(*s) + ": '" + what + "'");
    return l.*(s->to) = *f, at + 2;
}

void add(CourseLights& out, CourseLight l) {
    if (out.lamps.size() >= CourseLights::kMax) throw FormatError("[lights] has more than " + std::to_string(CourseLights::kMax) + " lamps");
    out.lamps.push_back(l);
}

} // namespace

float CourseLight::flashing(double seconds) const {
    if (flash <= 0) return 1;
    const double turn = seconds * double(flash) + double(phase);
    return turn - std::floor(turn) < 0.5 ? 1.0f : 0.0f;
}

float CourseLights::level(std::optional<float> hour, float dusk, bool night) const {
    if (when == When::Always) return 1;
    if (!hour) return night ? 1.0f : 0.0f;
    if (when == When::Night) return std::clamp(dusk, 0.0f, 1.0f);
    const auto past = [](float a, float b) { return std::fmod(a - b + 48.0f, 24.0f); }; // hours from b on to a
    const float length = past(off, on), since = past(*hour, on);
    if (since >= length) return 0;
    return std::clamp(std::min(since, length - since) / kFade, 0.0f, 1.0f);
}

CourseLights course_lights(const gt3r::IniDocument& ini, const std::function<std::optional<gt3r::Bytes>(const std::string&)>& file) {
    CourseLights out;
    const gt3r::IniDocument::Section* s = ini.find("lights");
    if (!s) return out;
    CourseLight like; // what the lines so far ask of the lamps after them
    for (const auto& [key, value] : s->entries) {
        const std::string v = gt3r::to_lower(value);
        if (key == "when") {
            if (v == "night") out.when = CourseLights::When::Night;
            else if (v == "always") out.when = CourseLights::When::Always;
            else {
                const size_t dash = v.find('-');
                const auto trimmed = [](const std::string& t) { const std::vector<std::string> w = words(t); return w.size() == 1 ? w[0] : std::string(); };
                const std::optional<float> a = dash == std::string::npos ? std::nullopt : hour_of(trimmed(v.substr(0, dash)));
                const std::optional<float> b = dash == std::string::npos ? std::nullopt : hour_of(trimmed(v.substr(dash + 1)));
                if (!a || !b || *a == *b) throw FormatError("[lights] when is night, always or hours like 18:30-6, not '" + value + "'");
                out.when = CourseLights::When::Hours, out.on = *a, out.off = *b;
            }
        } else if (key == "from") {
            const std::optional<gt3r::Bytes> data = file ? file(value) : std::nullopt;
            if (!data) throw FormatError("[lights] from: the mod has no file '" + value + "'");
            const std::vector<gt3r::GlbLight> lights = gt3r::glb_lights(*data);
            if (lights.empty()) throw FormatError("[lights] from: '" + value + "' has no point or spot lights (export with Punctual Lights on)");
            for (const gt3r::GlbLight& g : lights) {
                CourseLight l = like;
                l.pos = g.pos, l.rgb = g.rgb, l.dir = {0, 0, 0};
                if (g.outer > 0) l.dir = g.dir, l.spread = std::clamp(g.outer * 2 * 57.29578f, 2.0f, 180.0f);
                if (g.range > 0) l.light = std::min(g.range, 200.0f);
                // A 3D program's own properties of the light, by the words of a `lamp` line.
                if (!g.extras.empty()) {
                    const gt3r::json::Value extras = gt3r::json::Value::parse(g.extras);
                    for (const Setting& k : kSettings)
                        if (extras[k.key].is_number()) l.*(k.to) = std::clamp(float(extras[k.key].number()), k.low, k.high);
                }
                add(out, l);
            }
        } else if (key == "lamp") {
            const std::vector<std::string> w = words(v);
            CourseLight l = like;
            for (size_t i = 0; i < 3; ++i) {
                const std::optional<float> f = i < w.size() ? number(w[i]) : std::nullopt;
                if (!f) throw FormatError("[lights] lamp starts with its place, three numbers: '" + value + "'");
                l.pos[i] = i == 1 ? *f : -*f;
            }
            for (size_t at = 3; at < w.size();) at = take(l, w, at, value);
            add(out, l);
        } else if (key == "color" || setting(key)) {
            std::vector<std::string> w = words(v);
            w.insert(w.begin(), key);
            if (take(like, w, 0, key + " = " + value) != w.size()) throw FormatError("[lights] " + key + " = " + value + ": too many values");
        } else {
            throw FormatError("[lights] has no key '" + key + "' (when, from, lamp, color, size, light, bright, spread, flash, phase)");
        }
    }
    return out;
}

} // namespace gt4r::course
