// A mod car's [dash] and [lap_box] sections (formats/db/mod_car_dash.*) and the objects they name in its .glb
// (formats/model/dash_glb.*), without a disc: what they take, what they refuse, what they show.

#include "test_framework.h"

#include "gt4r/formats/db/mod_car_dash.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/model/dash_glb.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

using namespace gt4r;
using db::DashText;
using db::ModCarDash;

namespace {

using Ids = std::vector<u16>;

ModCarDash read(const DashText& dash, const DashText& box = {}, std::optional<float> top = std::nullopt) {
    std::string why;
    const auto d = db::read_dash(dash, box, top, &why);
    CHECK(d);
    if (!d) std::printf("  %s\n", why.c_str());
    return d.value_or(ModCarDash{});
}
bool refuses(const DashText& dash, const DashText& box, const std::string& part) {
    std::string why;
    const bool refused = !db::read_dash(dash, box, std::nullopt, &why) && why.find(part) != std::string::npos;
    if (!refused) std::printf("  '%s' where '%s' was due\n", why.c_str(), part.c_str());
    return refused;
}
DashText with(DashText t, const DashText& more) {
    for (const auto& [k, v] : more) t[k] = v;
    return t;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
Ids shown(const ModCarDash& d, const ModCarDash::Reading& r) {
    Ids out;
    d.show(r, out);
    return out;
}
// A number's digits as a list of (place, cell).
Ids cells(std::initializer_list<std::pair<int, int>> l) {
    Ids out;
    for (const auto& [place, cell] : l) out.push_back(u16(ModCarDash::digit(size_t(place), cell)));
    return out;
}

const DashText kNeedle{{"tach_pivot", "0.35 0.80 0.55"}, {"tach_axis", "0 0.42 -0.91"}, {"tach_sweep_deg", "-240"}};
const DashText kBox{{"digits", "images/box.png"}, {"time_digits", "m s1 s2 t"}, {"lap_digits", "l1 l2"}};

// A .glb of one square (0 to 0.1 in x and y) that several nodes draw.
Bytes square_glb() {
    std::vector<float> f{0, 0, 0, 0.1f, 0, 0, 0.1f, 0.1f, 0, 0, 0.1f, 0, /* uv */ 0, 1, 1, 1, 1, 0, 0, 0};
    const u16 index[6] = {0, 1, 2, 0, 2, 3};
    Bytes bin(f.size() * 4 + sizeof index);
    std::memcpy(bin.data(), f.data(), f.size() * 4);
    std::memcpy(bin.data() + f.size() * 4, index, sizeof index);
    std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2,4,5,6]}],"nodes":[{"name":"body","mesh":0},)"
        R"({"name":"Tach_Needle","mesh":0,"translation":[0.3,0.8,0.5]},{"name":"S1","children":[3]},{"name":"plane","mesh":0},)"
        R"({"name":"b1.001","mesh":0},{"name":"shift","mesh":0},{"name":"case","mesh":0}],)"
        R"("materials":[{"name":"trim","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0}]}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},)"
        R"({"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteOffset":80,"byteLength":12}],)"
        R"("buffers":[{"byteLength":92}]})";
    json.resize((json.size() + 3) & ~size_t(3), ' ');
    Bytes out;
    const auto put = [&](u32 v) {
        for (int i = 0; i < 4; ++i) out.push_back(u8(v >> (8 * i)));
    };
    put(0x46546C67), put(2), put(u32(28 + json.size() + bin.size()));
    put(u32(json.size())), put(0x4E4F534A);
    out.insert(out.end(), json.begin(), json.end());
    put(u32(bin.size())), put(0x004E4942);
    out.insert(out.end(), bin.begin(), bin.end());
    return out;
}

size_t triangles(const gt3r::scene::Model& m) {
    size_t n = 0;
    for (const auto& mesh : m.meshes) n += mesh.indices.size() / 3;
    return n;
}

} // namespace

TEST(mod_car_dash_needles) {
    ModCarDash d = read(kNeedle, {}, 12000.0f);
    CHECK(d.speed.points.empty() && !d.lit() && d.objects() == std::vector<std::string>{"tach_needle"});
    CHECK(near(d.tach_degrees({.rpm = 6000}), -120) && near(d.tach_degrees({.rpm = 13000}), -240) && near(d.tach_degrees({}), 0));
    d = read(with(kNeedle, {{"tach_max", "16000"}}), {}, 12000.0f);
    CHECK(near(d.tach_degrees({.rpm = 8000}), -120));
    d = read({{"speed_pivot", "0 1 0"}, {"speed_axis", "0 0 -2"}, {"speed_points", "0:120 100:0 300:-120"}, {"speed_units", "mph"}});
    CHECK(near(d.speed.axis[2], -1) && near(d.speed_degrees({}), 120) && near(d.speed_degrees({.speed = 44.704f}), 0) &&
          near(d.speed_degrees({.speed = 89.408f}), -60) && near(d.speed_degrees({.speed = -44.704f}), 0));
}

TEST(mod_car_dash_digits_bar_and_shift_light) {
    ModCarDash d = read({{"digits", "images/digits.png"}, {"speed_digits", "S1 s2 s3"}, {"gear_digit", "gear"}, {"gear_reverse", "r"},
                         {"tach_bar", "b1 b2 b3"}, {"tach_bar_range", "2000 4000"}, {"shift_light", "shift"}, {"shift_rpm", "5000"}, {"shift_blink", "yes"}});
    CHECK(shown(d, {}) == cells({{2, 0}, {3, ModCarDash::kNeutral}}));
    Ids want = cells({{1, 8}, {2, 7}, {3, 3}});
    want.push_back(u16(d.segment(0))), want.push_back(u16(d.segment(1)));
    CHECK(shown(d, {.rpm = 3000, .gear = 3, .speed = 87 / 3.6f}) == want);
    want = cells({{0, 9}, {1, 9}, {2, 9}, {3, 6}});
    for (size_t i = 0; i < 3; ++i) want.push_back(u16(d.segment(i)));
    CHECK(shown(d, {.rpm = 5000, .gear = 6, .speed = 400, .picture = 6}) == want); // (the light's dark half)
    want.push_back(u16(d.light()));
    CHECK(shown(d, {.rpm = 5000, .gear = 6, .speed = 400}) == want);
    // Reverse: no digit, its own object.
    want = cells({{2, 4}});
    want.push_back(u16(d.reverse_sign()));
    CHECK(shown(d, {.rpm = 1500, .gear = -1, .speed = -4 / 3.6f}) == want);
    // Every number is its own.
    const std::set<int> ids{ModCarDash::digit(3, 10), d.segment(0), d.segment(2), d.light(), d.reverse_sign()};
    CHECK(ids.size() == 5 && *ids.begin() == ModCarDash::digit(3, 10));
    d.units = ModCarDash::Units::Player, d.leading_zeros = true;
    CHECK(shown(d, {.speed = 54 / 2.2369363f, .player_mph = true}) == cells({{0, 0}, {1, 5}, {2, 4}, {3, ModCarDash::kNeutral}}));
}

TEST(mod_car_dash_lap_box) {
    // As a Racelogic box shows it: 3:22.1, Lap 01.
    ModCarDash d = read({}, kBox);
    CHECK(shown(d, {.lap_ms = 202199, .lap = 1}) == cells({{0, 3}, {1, 2}, {2, 2}, {3, 1}, {4, 0}, {5, 1}}));
    CHECK(shown(d, {}) == cells({{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}}));
    CHECK(shown(d, {.lap_ms = 59999, .lap = 12}) == cells({{0, 0}, {1, 5}, {2, 9}, {3, 9}, {4, 1}, {5, 2}}));
    CHECK(shown(d, {.lap_ms = 60000, .lap = 2}) == cells({{0, 1}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 2}}));
    CHECK(shown(d, {.lap_ms = 11 * 60000, .lap = 100}) == cells({{0, 9}, {1, 5}, {2, 9}, {3, 9}, {4, 9}, {5, 9}})); // (past its places)
    CHECK(shown(d, {.lap_ms = -1, .lap = 1}).front() == ModCarDash::digit(0, 0));
    d = read({}, with(kBox, {{"lap_leading_zeros", "no"}}));
    CHECK(shown(d, {.lap = 3}).back() == ModCarDash::digit(5, 3) && shown(d, {.lap = 3}).size() == 5);
    // Two places for the minutes (the first blank under ten), three for the fraction.
    d = read({}, {{"digits", "images/box.png"}, {"time_format", "MM:SS.TTT"}, {"time_digits", "a b c d e f g"}});
    CHECK(shown(d, {.lap_ms = 83456}) == cells({{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}, {6, 6}}));
    CHECK(shown(d, {.lap_ms = 12 * 60000 + 7}) == cells({{0, 1}, {1, 2}, {2, 0}, {3, 0}, {4, 0}, {5, 0}, {6, 7}}));
    d = read({}, {{"digits", "images/box.png"}, {"time_format", "m:ss"}, {"time_digits", "a b c"}});
    CHECK(shown(d, {.lap_ms = 83456}) == cells({{0, 1}, {1, 2}, {2, 3}}));
    // Beside a dash, after its numbers.
    d = read({{"digits", "images/digits.png"}, {"gear_digit", "gear"}}, kBox);
    CHECK(shown(d, {.gear = 2, .lap_ms = 1100, .lap = 1}) == cells({{0, 2}, {1, 0}, {2, 0}, {3, 1}, {4, 1}, {5, 0}, {6, 1}}));
    CHECK((d.pictures() == std::vector<std::string>{"images/digits.png", "images/box.png"}) && d.objects().size() == 7);
}

TEST(mod_car_dash_refusals) {
    CHECK(refuses(kNeedle, {}, "[dash] tach_max"));
    CHECK(refuses({{"tach_axis", "0 0 -1"}, {"tach_sweep_deg", "-240"}}, {}, "tach_pivot"));
    CHECK(refuses(with(kNeedle, {{"tach_axis", "0 0 0"}, {"tach_max", "9000"}}), {}, "tach_axis"));
    CHECK(refuses(with(kNeedle, {{"tach_points", "0:0 9000:-240"}}), {}, "not both"));
    CHECK(refuses({{"speed_pivot", "0 1 0"}, {"speed_axis", "0 0 -1"}, {"speed_points", "0:0 90:-20 80:-30"}}, {}, "must rise"));
    CHECK(refuses({{"speed_digits", "a b c"}}, {}, "picture"));
    CHECK(refuses({{"digits", "d.jpg"}, {"speed_digits", "a b c"}}, {}, ".png"));
    CHECK(refuses({{"digits", "d.png"}, {"speed_digits", "a b c d"}}, {}, "1 to 3"));
    CHECK(refuses({{"digits", "d.png"}, {"speed_digits", "a a"}}, {}, "named twice"));
    CHECK(refuses({{"tach_bar", "a b"}}, {}, "tach_bar_range"));
    CHECK(refuses({{"shift_light", "a"}}, {}, "shift_rpm"));
    CHECK(refuses({{"shift_light", "a"}, {"shift_rpm", "fast"}}, {}, "bad number"));
    CHECK(refuses({{"speed_units", "knots"}}, {}, "speed_units"));
    CHECK(refuses({}, {{"digits", "d.png"}}, "[lap_box] give time_digits"));
    CHECK(refuses({}, with(kBox, {{"time_digits", "a b c"}}), "4 object names"));
    CHECK(refuses({}, with(kBox, {{"time_format", "h:mm"}}), "time_format"));
    CHECK(refuses({}, with(kBox, {{"time_format", "m:ss.tttt"}}), "time_format"));
    CHECK(refuses({{"digits", "d.png"}, {"gear_digit", "l1"}}, kBox, "named twice"));
}

TEST(mod_car_dash_in_a_car_file) {
    const std::string base = "[car]\nlabel = ok\nname = x\ndonor = y\n", body = "[model]\nfile = models/x.glb\n";
    std::string error;
    std::vector<std::string> warnings;
    const auto parse = [&](const std::string& text) {
        error.clear(), warnings.clear();
        return db::parse_mod_car(base + text, &error, &warnings);
    };
    const auto none = parse(body);
    CHECK(none && !none->dash && warnings.empty());
    const auto car = parse(body + "[powertrain]\nmax_rpm = 9000\n[dash]\ntach_pivot = 0.3 0.8 0.5 ; the hub\ntach_axis = 0 0 -1\ntach_sweep_deg = -270\n"
                                  "[lap_box]\ndigits = images/box.png\ntime_digits = m s1 s2 t\nlap_digits = l1 l2\n");
    CHECK(car && car->dash && warnings.empty());
    if (car && car->dash) CHECK(near(car->dash->tach_degrees({.rpm = 4500}), -135) && car->dash->time_digits.places.size() == 4);
    CHECK(!parse(body + "[dash]\nshift_light = a\n") && error.find("[dash] shift_light needs shift_rpm") != std::string::npos);
    const auto unknown = parse(body + "[dash]\nparent = bars\n[lap_box]\ndigits = images/box.png\nlap_digits = l\nbest = a\n");
    CHECK(unknown && unknown->dash && warnings.size() == 2 && warnings[0].find("parent") != std::string::npos && warnings[1].find("best") != std::string::npos);
    const auto borrowed = parse("[dash]\nshift_light = a\nshift_rpm = 7000\n");
    CHECK(borrowed && !borrowed->dash && warnings.size() == 1);
}

TEST(mod_car_dash_objects_of_a_glb) {
    const Bytes glb = square_glb();
    const ModCarDash d = read(with(kNeedle, {{"tach_max", "8000"}, {"digits", "d.png"}, {"speed_digits", "s1 s2"}, {"tach_bar", "b1"},
                                             {"tach_bar_range", "0 1"}, {"shift_light", "shift"}, {"shift_rpm", "7000"}}));
    // (a digit's square may lie under the named node; Blender's .001 is the same name; `plane` and `case` are the body's)
    CHECK(dash::missing_objects(glb, d.objects()) == std::vector<std::string>{"s2"});
    CHECK(triangles(gt3r::load_glb(glb)) == 12);
    CHECK(triangles(gt3r::load_glb(dash::without_objects(glb, d.objects()))) == 4);

    gt3r::scene::Texture strip;
    strip.width = 22, strip.height = 2, strip.rgba = std::vector<u32>(44, 0xFFFFFFFFu);
    int asked = 0;
    const auto picture = [&](const std::string&) -> std::optional<gt3r::scene::Texture> { return ++asked, strip; };
    const dash::Models m = dash::build(glb, d, picture, {}, "test");
    CHECK(asked == 1 && triangles(m.needle[0]) == 2 && m.needle[1].meshes.empty());
    // The needle stays where it was modeled, in the loader's frame (half a turn about Y).
    CHECK(near(m.needle[0].bounds_max[0], -0.3f) && near(m.needle[0].bounds_min[1], 0.8f) && near(m.needle[0].bounds_min[2], -0.5f));
    // A mesh for each digit in its place, and the lamps'.
    std::set<int> nodes;
    for (const auto& mesh : m.lit.meshes) {
        nodes.insert(mesh.node);
        for (const auto& p : mesh.primitives) CHECK((p.flags & gt3r::scene::kUnlit) != 0);
    }
    CHECK(m.lit.meshes.size() == 13 && nodes.size() == 13 && nodes.count(ModCarDash::digit(0, 10)) && !nodes.count(ModCarDash::digit(1, 0)) &&
          nodes.count(d.segment(0)) && nodes.count(d.light()));
    for (const auto& mesh : m.lit.meshes)
        if (mesh.node == ModCarDash::digit(0, 7)) {
            float lo = 1, hi = 0;
            for (const auto& v : mesh.vertices) lo = std::min(lo, v.uv[0]), hi = std::max(hi, v.uv[0]);
            CHECK(std::fabs(lo - 7 / 11.0f) < 1e-5f && std::fabs(hi - 8 / 11.0f) < 1e-5f);
        }
    // Without its picture a number is left out, the rest is drawn.
    const auto no_picture = [](const std::string&) -> std::optional<gt3r::scene::Texture> { return std::nullopt; };
    CHECK(dash::build(glb, d, no_picture, {}, "test").lit.meshes.size() == 2);
    CHECK(test::throws([&] { dash::missing_objects(ByteSpan(glb).first(30), d.objects()); }));
    CHECK(test::throws([&] { dash::decode_picture(ByteSpan(glb).first(30)); }));
}
