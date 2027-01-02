#include "gt4r/net/lobby.h"

#include "gt4r/net/identity.h"
#include "gt4r/net/spectate.h"
#include "gt4r/race/time_of_day.h"

#include "base/config.h"
#include "base/log.h"
#include "base/sha256.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>

namespace gt4r::net {

namespace {

constexpr const char* kKeptOut = "The host has kicked you until after the next race."; // (shown as it is, by older versions too)

constexpr u8 kRecordVersion = 2; // protocol 8: the car choice carries wheel offers
constexpr size_t kDayRules = 2;   // the bytes of the time of day ('D')
constexpr size_t kSpecs = 32;     // the bytes of the host's specifications' digest ('E')
constexpr size_t kBuildRules = 9; // the bytes of the rules on a car's build ('R')
constexpr size_t kMaxRecord = 1024; // (Session::set_car_info's limit)
constexpr size_t kLobbyNameMax = 32; // (the lobby list's, relay_directory.cpp)
constexpr size_t kCourseNameMax = 48;
const Member kNobody{};

int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
bool is_digest(const std::string& s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return hex_digit(c) >= 0; });
}
void write_digest(gt3r::net::Writer& w, const std::string& s) {
    for (size_t i = 0; i < 64; i += 2) w.u8_(u8(hex_digit(s[i]) << 4 | hex_digit(s[i + 1])));
}
std::string read_digest(gt3r::net::Reader& r) {
    static const char hex[] = "0123456789abcdef";
    std::string s;
    for (const u8 b : r.bytes(32)) s += hex[b >> 4], s += hex[b & 15];
    return s;
}

// The session owns the roster: ids it does not know are left out, those the order does not name go to the back.
std::vector<u8> ordered_grid(const std::vector<u8>& session, const std::vector<u8>& order) {
    std::vector<u8> out;
    const auto add = [&](u8 id) {
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    };
    for (u8 id : order)
        if (std::find(session.begin(), session.end(), id) != session.end()) add(id);
    for (u8 id : session) add(id);
    return out;
}

} // namespace

std::string drives_text(u8 drives) {
    static constexpr const char* kNames[] = {"FR", "FF", "AWD", "MR", "RR"};
    const bool by_engine = drives & kDriveByEngine;
    drives &= kAllDrives;
    if (drives == kAllDrives) return "Any";
    if (drives == 0b11001) return "RWD";
    if (drives == 0b00010 && !by_engine) return "FWD";
    if (drives == 0b11011) return "2WD";
    std::string out;
    for (int k = 0; k < 5; ++k)
        if ((drives >> k) & 1) out += (out.empty() ? "" : " or ") + std::string(kNames[k]);
    return out.empty() ? "None" : out;
}

std::string build_problem(const LobbyLimits& limits, int weight, const CarBuilder::Build& build) {
    const auto kg = [](int v) { return std::to_string(v) + " kg"; };
    if (limits.min_weight && weight < int(limits.min_weight)) return "the car weighs " + kg(weight) + ": the host asks for " + kg(limits.min_weight) + " or more";
    if (limits.max_weight && weight > int(limits.max_weight)) return "the car weighs " + kg(weight) + ": the host's limit is " + kg(limits.max_weight);
    if ((limits.drives & kAllDrives) != kAllDrives && (build.drive < 0 || !((limits.drives >> build.drive) & 1)))
        return "the host allows " + drives_text(limits.drives) + " cars alone";
    for (size_t axle = 0; axle < 2; ++axle)
        if (limits.max_downforce[axle] >= 0 && build.downforce[axle] > limits.max_downforce[axle])
            return std::string("its ") + (axle ? "rear" : "front") + " downforce is " + std::to_string(build.downforce[axle]) + ": the host's limit is " + std::to_string(limits.max_downforce[axle]);
    return {};
}

std::string limits_problem(const CarBuilder& builder, const CarChoice& c, const LobbyLimits& limits, float unit, const std::string& unit_name) {
    if (c.garage && !limits.garage_cars) return "this race is for cars as sold";
    if (const std::string why = builder.problem(c); !why.empty()) return why;
    if (limits.max_power) {
        const int ps = builder.power(c);
        // (rounded as the cars' cards write it)
        auto text = [&](float v) { return std::to_string(int(v * unit + 0.5f)) + " " + unit_name; };
        if (ps > int(limits.max_power)) return "the car has " + text(builder.power_ps(c)) + ": the host's limit is " + text(limits.max_power);
    }
    if (limits.more())
        if (std::string why = build_problem(limits, limits.min_weight || limits.max_weight ? builder.weight(c) : 0, builder.build(c)); !why.empty()) return why;
    if ((limits.tires & kAllTires) != kAllTires) {
        for (int k : builder.tires(c))
            if (k >= 0 && !((limits.tires >> k) & 1)) return "the host does not allow its tires";
    }
    return {};
}

bool Member::operator==(const Member& o) const {
    return encode_member(*this, true) == encode_member(o, true);
}

std::string clean_chat_text(const std::string& text) {
    std::string out;
    bool space = true; // (leading spaces dropped, runs of them one)
    for (size_t i = 0; i < text.size();) {
        const u8 c = u8(text[i]);
        if (c < 0x80) {
            ++i;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                if (!space) out += ' ', space = true;
                continue;
            }
            if (c < 32 || c == 127) continue; // control characters never reach the screen
            out += char(c), space = false;
        } else { // a UTF-8 sequence whole, or not at all
            const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            if (n == 1 || i + n > text.size()) { ++i; continue; }
            bool whole = true;
            for (size_t k = 1; k < n; ++k) whole = whole && (u8(text[i + k]) & 0xC0) == 0x80;
            if (!whole) { ++i; continue; }
            if (out.size() + n > kChatMaxText) break;
            out.append(text, i, n), i += n, space = false;
        }
        if (out.size() >= kChatMaxText) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > kChatMaxText) out.resize(kChatMaxText);
    return out;
}

Bytes encode_member(const Member& m, bool host) {
    gt3r::net::Writer w;
    w.u8_(kRecordVersion);
    for (const std::string* s : {&m.account, &m.style, &m.target, &m.course, &m.car}) w.str(s->substr(0, 0x3F));
    w.u8_(m.paint);
    w.u8_(u8(m.sequence)), w.u8_(u8(m.client_count)), w.u32_(m.time), w.u8_(u8(m.ready_to_race));
    for (u32 v : m.entry) w.u32_(v);
    w.u16_(m.sync), w.u16_(m.ended);
    w.u8_(u8((host ? 1 : 0) | (m.choice ? 2 : 0) | (m.closed ? 4 : 0)));
    if (host) {
        w.u16_(m.round);
        w.u8_(u8(m.rules.laps)), w.u8_(m.rules.tire_wear ? 1 : 0), w.u8_(u8(m.rules.handicap)), w.u8_(u8(m.rules.boost)), w.u8_(u8(m.rules.penalty)),
            w.u8_(u8(m.rules.heavy)), w.u16_(u16(m.rules.ghost_ping_ms));
        w.u16_(m.limits.max_power), w.u8_(u8((m.limits.garage_cars ? 1 : 0) | (m.limits.any_car ? 2 : 0) | (m.limits.no_nitrous ? 4 : 0)));
    }
    if (m.choice) write_choice(w, *m.choice);
    // The Spec II disc after the car, before the rest: u8 'S', u8 the disc.
    if (m.disc != SpecIIDisc::None) w.u8_('S'), w.u8_(u8(m.disc));
    // The host's tire rule after the rest (a reader that knows none stops before it): u8 'T', u16 the kinds allowed.
    if (host && m.limits.tires != kAllTires) w.u8_('T'), w.u16_(m.limits.tires);
    // The host's CPU tires rule (ours), the same way: u8 'U', u8 the kind.
    if (host && m.limits.cpu_tire >= 0 && m.limits.cpu_tire < kTireKinds) w.u8_('U'), w.u8_(u8(m.limits.cpu_tire));
    // The car's livery: u8 'V', its package's 32 bytes, u32 its size; a colour of a mod's: u8 'K', its bytes R, G, B.
    if (m.choice && is_digest(m.choice->livery)) w.u8_('V'), write_digest(w, m.choice->livery), w.u32_(m.choice->livery_size);
    if (m.choice && m.choice->colour) w.u8_('K'), w.u8_(u8(*m.choice->colour)), w.u8_(u8(*m.choice->colour >> 8)), w.u8_(u8(*m.choice->colour >> 16));
    // The host's order of the grid: u8 'G', u8 GridOrder, u8 count, u8 car ids, pole first.
    if (host && m.grid.by != GridOrder::Joined) {
        const size_t n = std::min<size_t>(m.grid.order.size(), 64);
        w.u8_('G'), w.u8_(u8(m.grid.by)), w.u8_(u8(n));
        for (size_t i = 0; i < n; ++i) w.u8_(m.grid.order[i]);
    }
    // Preserve the existing host record byte-for-byte at the default cap. Older builds read the
    // end of the record as-is; only a non-default cap needs the optional extension.
    const int player_limit = std::clamp(m.player_limit, 2, kMaxLobbyPlayers);
    if (host && player_limit != kMaxLobbyPlayers) {
        // 'P' straight after the car would be read as the car's mod package (also 'P'): with no
        // disc or tire extension before it, a disc extension of None goes first as a guard.
        if (m.disc == SpecIIDisc::None) w.u8_('S'), w.u8_(u8(SpecIIDisc::None));
        w.u8_('P'), w.u8_(u8(player_limit));
    }
    // Chat last of all (a reader that knows none stops before it): u8 'C', u8 the count, then
    // per message u16 its sequence, u8 its length, its bytes. Only the newest that fit the
    // record's 1 KB ride; a big garage-car record drops the oldest chat first.
    // The lobby's name after everything (a reader that knows none stops before it, its chat read): u8 'L', str.
    const std::string lobby_name = host ? m.lobby_name.substr(0, kLobbyNameMax) : std::string();
    // The mod course at the very end: u8 'M', its digest's 32 bytes, str its name, u32 its files' size, u8 1 and its package's
    // 32 bytes when it can be sent, else u8 0 (a guest's: no name, 0, 0).
    const std::string course_name = host ? clean_chat_text(m.course_name.substr(0, kCourseNameMax)) : std::string();
    const size_t course_size = is_digest(m.course_digest) ? 1 + 32 + 1 + course_name.size() + 4 + 1 + (is_digest(m.course_package) ? 32 : 0) : 0;
    // The host's rules on a car's build after everything, so that a reader that knows none has read the rest: u8 'R', u8 the size
    // of what follows, u16 the least and u16 the most weight, u8 the drivetrains, u16 and u16 the most downforce + 1.
    const bool more_rules = host && m.limits.more();
    // The host's time of day after them, the same way: u8 'D', u8 the size of what follows, u8 the time, u8 the clock's speed.
    const bool day_rules = host && (m.rules.day_time || m.rules.day_speed);
    const size_t rules_size = (more_rules ? 2 + kBuildRules : 0) + (day_rules ? 2 + kDayRules : 0) + (is_digest(m.specs) ? 2 + kSpecs : 0);
    const size_t name_size = (lobby_name.empty() ? 0 : 2 + lobby_name.size()) + course_size + rules_size;
    if (!m.chat.empty()) {
        size_t first = m.chat.size() > kChatTail ? m.chat.size() - kChatTail : 0;
        auto ext_size = [&] {
            size_t n = 2;
            for (size_t i = first; i < m.chat.size(); ++i) n += 3 + std::min(m.chat[i].text.size(), kChatMaxText);
            return n;
        };
        while (first < m.chat.size() && w.data.size() + ext_size() + name_size > kMaxRecord) ++first;
        if (first < m.chat.size()) {
            w.u8_('C'), w.u8_(u8(m.chat.size() - first));
            for (size_t i = first; i < m.chat.size(); ++i) {
                const std::string text = clean_chat_text(m.chat[i].text);
                w.u16_(m.chat[i].sequence), w.u8_(u8(text.size()));
                w.bytes(ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()));
            }
        }
    }
    if (!lobby_name.empty() && w.data.size() + name_size <= kMaxRecord) w.u8_('L'), w.str(lobby_name);
    if (course_size && w.data.size() + course_size + rules_size <= kMaxRecord) {
        w.u8_('M');
        write_digest(w, m.course_digest);
        w.str(course_name), w.u32_(host ? m.course_size : 0);
        const bool sent = is_digest(m.course_package);
        w.u8_(sent ? 1 : 0);
        if (sent) write_digest(w, m.course_package);
    }
    if (more_rules) {
        w.u8_('R'), w.u8_(u8(kBuildRules));
        w.u16_(m.limits.min_weight), w.u16_(m.limits.max_weight), w.u8_(u8(m.limits.drives & (kAllDrives | kDriveByEngine)));
        for (const s16 v : m.limits.max_downforce) w.u16_(u16(std::clamp<int>(v, -1, 255) + 1));
    }
    if (day_rules) w.u8_('D'), w.u8_(u8(kDayRules)), w.u8_(m.rules.day_time), w.u8_(m.rules.day_speed);
    // The specifications of the cars LM Restoration alone changes, last: u8 'E', u8 the size of what follows, their digest.
    if (is_digest(m.specs) && w.data.size() + 2 + kSpecs <= kMaxRecord) w.u8_('E'), w.u8_(u8(kSpecs)), write_digest(w, m.specs);
    return w.data;
}

std::optional<Member> decode_member(ByteSpan data) {
    gt3r::net::Reader r(data);
    if (r.u8_() != kRecordVersion) return std::nullopt;
    Member m;
    for (std::string* s : {&m.account, &m.style, &m.target, &m.course, &m.car}) {
        *s = r.str();
        if (s->size() >= 0x40) return std::nullopt;
    }
    m.paint = r.u8_();
    m.sequence = r.u8_(), m.client_count = r.u8_(), m.time = r.u32_(), m.ready_to_race = r.u8_();
    for (u32& v : m.entry) v = r.u32_();
    m.sync = r.u16_(), m.ended = r.u16_();
    const u8 flags = r.u8_();
    m.closed = flags & 4;
    if (flags & 1) {
        m.round = r.u16_();
        m.rules.laps = std::clamp<int>(r.u8_(), 1, 99), m.rules.tire_wear = r.u8_() != 0;
        m.rules.handicap = gt3r::s8(r.u8_()), m.rules.boost = r.u8_(), m.rules.penalty = r.u8_(), m.rules.heavy = r.u8_(), m.rules.ghost_ping_ms = r.u16_();
        m.limits.max_power = r.u16_();
        const u8 l = r.u8_();
        m.limits.garage_cars = l & 1, m.limits.any_car = l & 2, m.limits.no_nitrous = l & 4;
    }
    u8 next = 0;
    if (flags & 2) {
        CarChoice c;
        if (!read_choice(r, c, &next)) return std::nullopt;
        m.choice = c;
    } else if (r.ok() && r.remaining() > 0) {
        next = r.u8_();
    }
    // The optional extensions, in the order they are written. One this reader does not know
    // (or a host's on a guest's record) ends the reading: the rest is simply not for it, which
    // is what lets an older build read a newer record.
    while (next) {
        if (next == 'S') {
            const u8 disc = r.u8_();
            m.disc = disc <= u8(SpecIIDisc::PspLm) ? SpecIIDisc(disc) : SpecIIDisc::None;
        } else if (next == 'T' && (flags & 1)) {
            m.limits.tires = u16(r.u16_() & kAllTires);
        } else if (next == 'U' && (flags & 1)) {
            const int kind = r.u8_();
            m.limits.cpu_tire = kind < kTireKinds ? kind : -1;
        } else if (next == 'V') {
            const std::string hash = read_digest(r);
            const u32 size = r.u32_();
            if (!r.ok() || !size || size > gt3r::net::kMaxPackage) return std::nullopt;
            if (m.choice) m.choice->livery = hash, m.choice->livery_size = size;
        } else if (next == 'K') {
            const u32 red = r.u8_(), green = r.u8_(), blue = r.u8_();
            if (m.choice) m.choice->colour = red | green << 8 | blue << 16;
        } else if (next == 'G' && (flags & 1)) {
            const u8 by = r.u8_(), n = r.u8_();
            if (n > 64) return std::nullopt;
            std::vector<u8> order;
            for (u8 i = 0; i < n; ++i) order.push_back(r.u8_());
            if (by > 0 && by < kGridOrders) m.grid = {GridOrder(by), std::move(order)}; // (else a later build's)
        } else if (next == 'P' && (flags & 1)) {
            m.player_limit = std::clamp<int>(r.u8_(), 2, kMaxLobbyPlayers);
        } else if (next == 'C') {
            const int count = r.u8_();
            if (count > 8) return std::nullopt;
            for (int i = 0; i < count; ++i) {
                ChatLine line;
                line.sequence = r.u16_();
                const size_t len = r.u8_();
                if (len > kChatMaxText) return std::nullopt;
                const ByteSpan bytes = r.bytes(len);
                if (!r.ok()) return std::nullopt;
                line.text = clean_chat_text(std::string(bytes.begin(), bytes.end()));
                if (!line.text.empty() && m.chat.size() < kChatTail) m.chat.push_back(std::move(line));
            }
        } else if (next == 'L' && (flags & 1)) {
            m.lobby_name = clean_chat_text(r.str()).substr(0, kLobbyNameMax);
        } else if (next == 'M') {
            m.course_digest = read_digest(r);
            m.course_name = clean_chat_text(r.str()).substr(0, kCourseNameMax), m.course_size = r.u32_();
            if (r.u8_()) m.course_package = read_digest(r);
            if (!r.ok() || !is_digest(m.course_digest)) return std::nullopt;
        } else if (next == 'E') {
            const size_t size = r.u8_();
            if (size < kSpecs) break;
            m.specs = read_digest(r);
            (void)r.bytes(size - kSpecs); // (a later build's)
            if (!r.ok()) return std::nullopt;
        } else if (next == 'R' && (flags & 1)) {
            const size_t size = r.u8_();
            if (size < kBuildRules) break;
            m.limits.min_weight = r.u16_(), m.limits.max_weight = r.u16_();
            m.limits.drives = u8(r.u8_() & (kAllDrives | kDriveByEngine));
            for (s16& v : m.limits.max_downforce) v = s16(std::min<int>(r.u16_(), 256) - 1);
            (void)r.bytes(size - kBuildRules); // (a later build's)
        } else if (next == 'D' && (flags & 1)) {
            const size_t size = r.u8_();
            if (size < kDayRules) break;
            const u8 time = r.u8_(), speed = r.u8_(); // (one this build has no name for: the course's own, no clock)
            m.rules.day_time = time < race::TimeOfDay::kTimes ? time : 0, m.rules.day_speed = speed < race::TimeOfDay::kSpeeds ? speed : 0;
            (void)r.bytes(size - kDayRules); // (a later build's)
        } else break;
        next = r.ok() && r.remaining() ? r.u8_() : 0;
    }
    if (!r.ok()) return std::nullopt;
    return m;
}

Lobby::Lobby() : Lobby(gt3r::net::online()) {}
Lobby::Lobby(gt3r::net::Session& session) : session_(session) {}

Lobby& lobby() {
    static Lobby l;
    return l;
}

void Lobby::begin(const std::string& account) {
    back_to_own_specs();
    if (prepare) prepare();
    mine_ = Member{};
    mine_.account = account, mine_.disc = our_disc;
    if (session_.is_host() && our_disc != SpecIIDisc::None && own_specs)
        if (std::optional<Bytes> rows = own_specs()) mine_.specs = gt3r::sha256_hex(*rows), session_.offer_package(mine_.specs, std::move(*rows));
    members_.clear(), seen_.clear(), problems_.clear(), packages_.clear(), from_server_.clear(), offered_course_.clear();
    chat_history_.clear(), chat_seen_.clear(), chat_sent_.clear();
    chat_sequence_ = u16(session_.now() / 1000.0) | 1; // (not 0, and not where a last visit left it)
    ++chat_version_;
    last_result_.clear(), kept_out_.clear(), ++sessions_;
    next_round_ = 0;
    wanted_.reset(), race_.reset();
    error_.clear();
    closed_ = alone_ = racing_ = loading_ = false;
    begun_ = true;
    ++version_;
    publish();
}

void Lobby::end() {
    if (session_.active()) session_.close();
    members_.clear(), seen_.clear(), from_server_.clear();
    chat_history_.clear(), chat_seen_.clear(), chat_sent_.clear();
    ++chat_version_;
    wanted_.reset(), race_.reset();
    begun_ = closed_ = alone_ = racing_ = loading_ = false;
    mine_ = Member{};
    back_to_own_specs();
}

void Lobby::back_to_own_specs() {
    if (std::exchange(specs_used_, false) && drop_specs) drop_specs();
}

void Lobby::publish() {
    if (!active() || !begun_) return;
    if (host() && mine_.grid.by != GridOrder::Joined) update_grid();
    else mine_.grid.order.clear();
    Bytes b = encode_member(mine_, session_.is_host());
    if (b.size() > kMaxRecord && mine_.choice && !mine_.choice->wheels.empty()) { // (the rims are looks alone: the car goes without them)
        Member lighter = mine_;
        lighter.choice->wheels.clear();
        b = encode_member(lighter, session_.is_host());
    }
    if (b.size() > kMaxRecord) return;
    const u8 id = u8(session_.my_id());
    if (const auto it = seen_.find(id); it != seen_.end() && it->second == b) return;
    seen_[id] = b;
    members_[id] = mine_;
    session_.set_car_info(b);
    ++version_;
}

void Lobby::change(const std::function<void(Member&)>& f) {
    f(mine_);
    if (mine_.choice && describe_car) describe_car(*mine_.choice);
    if (mine_.choice && describe_wheels) describe_wheels(*mine_.choice);
    if (host()) {
        const CourseId id = identify_course ? identify_course(mine_.course, true) : CourseId{};
        mine_.course_digest = id.digest, mine_.course_name = id.name, mine_.course_size = id.size, mine_.course_package = id.data ? id.package : std::string();
        if (!mine_.course_package.empty() && offered_course_ != id.package) session_.offer_package(id.package, *id.data), offered_course_ = id.package;
    }
    publish();
}

// The course is the record's first: the players answer the record for a mod course (course_problem), so none starts unasked.
void Lobby::want_race(const std::string& course) {
    if (host() && mine_.course != course) change([&](Member& m) { m.course = course; });
    wanted_ = course;
}

void Lobby::set_cpu_cars(std::vector<CarChoice> cars) {
    if (!host()) return;
    if (cars.size() > size_t(gt3r::net::kMaxCpuCars)) cars.resize(size_t(gt3r::net::kMaxCpuCars));
    for (size_t k = 0; k < cpu_cars_.size(); ++k) // (another car: no result of the last race's)
        if (k >= cars.size() || cars[k].label != cpu_cars_[k].label) std::erase(last_result_, u8(gt3r::net::kCpuId + int(k)));
    cpu_cars_ = std::move(cars);
    // (ours: a CPU car that is a mod car travels as a player's does, its package offered by the host)
    if (describe_car)
        for (CarChoice& c : cpu_cars_) describe_car(c);
    if (describe_wheels)
        for (CarChoice& c : cpu_cars_) describe_wheels(c);
    gt3r::net::Settings settings = session_.settings();
    settings.cpu.clear();
    settings.cpu.reserve(cpu_cars_.size());
    for (size_t i = 0; i < cpu_cars_.size(); ++i) {
        const CarChoice& choice = cpu_cars_[i];
        gt3r::net::Settings::CpuCar cpu;
        cpu.paint = choice.paint;
        settings.cpu.push_back(cpu);
        Member member;
        member.account = "CPU " + std::to_string(i + 1);
        member.choice = choice;
        session_.set_cpu_car_info(int(i), encode_member(member, false));
    }
    settings.cpu_place = 0;
    session_.set_settings(settings);
    if (mine_.grid.by != GridOrder::Joined) publish();
}

std::vector<u8> Lobby::default_grid() const {
    // As Session::load has it: the players in the order they joined, the CPU cars after them (cpu_place 0).
    std::vector<u8> ids;
    for (int i = 0; i < count(); ++i) ids.push_back(id_of(i));
    for (size_t i = 0; i < session_.settings().cpu.size(); ++i) ids.push_back(u8(gt3r::net::kCpuId + int(i)));
    return ids;
}

void Lobby::update_grid() {
    const std::vector<u8> ids = default_grid();
    GridRule& grid = mine_.grid;
    if (grid.by == GridOrder::Results || grid.by == GridOrder::Reversed) {
        std::vector<u8> order = last_result_;
        if (grid.by == GridOrder::Reversed) std::reverse(order.begin(), order.end());
        grid.order = ordered_grid(ids, order);
    } else if (grid.by == GridOrder::Random) {
        // Drawn once for a round and a roster: a player's readiness never draws it again.
        if (grid.order.size() != ids.size() || !std::is_permutation(ids.begin(), ids.end(), grid.order.begin())) {
            grid.order = ids;
            std::shuffle(grid.order.begin(), grid.order.end(), std::mt19937{std::random_device{}()});
        }
    } else grid.order = ordered_grid(ids, grid.order);
}

std::vector<u8> Lobby::grid_for_race() const {
    const GridRule& grid = host_member().grid;
    return grid.by == GridOrder::Joined ? default_grid() : ordered_grid(default_grid(), grid.order);
}

// The host's mod course when we lack it: asked of the host, once.
void Lobby::fetch_course() {
    if (host() || !heard(0) || !wants_course || !on_course) return;
    const Member& h = host_member();
    if (h.course_package.empty() || h.course_digest == mine_.course_digest || packages_.count(h.course_package) || !wants_course(h.course)) return;
    LOG_INFO("Online: mod course %s asked of the host (%u KB)", h.course.c_str(), h.course_size / 1024);
    ask(h.course_package, id_of(0), 0); // (course_size is the files' own size, not the package's)
}

void Lobby::ask(const std::string& hash, u8 owner, u32 size) {
    packages_[hash] = "";
    session_.request_package(hash, owner, size);
}

// A car's livery and mod rims this machine lacks: asked of its owner, once each. What the link does not carry is left.
void Lobby::fetch_looks(u8 id, const CarChoice& c) {
    const u32 limit = session_.package_limit(id);
    if (!c.livery.empty() && wants_livery && on_livery && !packages_.count(c.livery) && c.livery_size <= limit && wants_livery(c)) ask(c.livery, id, c.livery_size);
    if (!wants_wheel || !on_wheel) return;
    for (const gt3r::game::WheelOffer& w : c.wheels)
        if (!packages_.count(w.hash) && w.size <= limit && wants_wheel(w.label)) ask(w.hash, id, w.size);
}

// The host's rows of the cars LM Restoration alone changes, when our disc has another make of them: asked of the host, once.
void Lobby::fetch_specs() {
    if (host() || !heard(0) || !use_specs || mine_.disc == SpecIIDisc::None) return;
    const Member& h = host_member();
    if (h.specs.empty() || h.disc == SpecIIDisc::None || same_lm_cars(h.disc, mine_.disc) || h.specs == mine_.specs || packages_.count(h.specs)) return;
    LOG_INFO("Online: the host's specifications of the LM Restoration cars asked for");
    packages_[h.specs] = "";
    session_.request_package(h.specs, id_of(0));
}

// The mod cars of others this disc lacks: their packages asked of the mod server, else of their owners, once each.
void Lobby::fetch_packages() {
    for (const auto& [id, m] : members_)
        if (int(id) != session_.my_id() && m.choice) fetch_looks(id, *m.choice);
    if (!host() && count() >= 1)
        for (const CarChoice& c : remote_cpu_cars()) fetch_looks(id_of(0), c);
    if (!wants_package || !on_package) return;
    for (const auto& [id, m] : members_) {
        if (int(id) == session_.my_id() || !m.choice || m.choice->package.empty() || packages_.count(m.choice->package)) continue;
        if (!wants_package(*m.choice)) continue;
        packages_[m.choice->package] = "";
        if (server.empty()) session_.request_package(m.choice->package, id, m.choice->package_size);
        else from_server_[m.choice->package] = std::make_unique<ServerPackage>(server, m.choice->package, m.choice->package_size);
    }
    // (ours) The host's CPU cars that are mod cars this disc lacks: the same way, their owner the host.
    if (host() || count() < 1) return;
    for (const CarChoice& c : remote_cpu_cars()) {
        if (c.package.empty() || packages_.count(c.package) || !wants_package(c)) continue;
        packages_[c.package] = "";
        if (server.empty()) session_.request_package(c.package, id_of(0), c.package_size);
        else from_server_[c.package] = std::make_unique<ServerPackage>(server, c.package, c.package_size);
    }
}

std::vector<CarChoice> Lobby::remote_cpu_cars() const {
    std::vector<CarChoice> cars;
    const size_t n = session_.settings().cpu.size();
    for (size_t i = 0; i < n; ++i) {
        const Bytes* info = session_.car_info(u8(gt3r::net::kCpuId + int(i)));
        const std::optional<Member> m = info ? decode_member(*info) : std::nullopt;
        cars.push_back(m && m->choice ? *m->choice : CarChoice{});
    }
    return cars;
}

std::string Lobby::remote_cpu_problem() {
    if (host()) return {};
    const std::vector<CarChoice> cars = remote_cpu_cars();
    for (size_t i = 0; i < cars.size(); ++i) {
        const CarChoice& c = cars[i];
        if (c.label.empty()) continue;
        const std::string who = "CPU " + std::to_string(i + 1) + "'s car: ";
        if (const auto p = packages_.find(c.package); !c.package.empty() && p != packages_.end()) {
            if (!p->second.empty()) return who + p->second;
            const auto coming = [&](u32 received, u32 total) {
                return who + "its files are on their way (" + std::to_string(received / 1024) + " of " + std::to_string(std::max<u32>(total, 1) / 1024) + " KB)";
            };
            if (const auto s = from_server_.find(p->first); s != from_server_.end()) return coming(s->second->received(), c.package_size);
            if (const gt3r::net::Session::Download* d = session_.download(p->first); d && !d->done) return coming(d->received, d->total);
        }
        // (built as it races, by no player's rules: only whether this machine has the car)
        if (check_car) {
            gt3r::net::Writer w;
            write_choice(w, c);
            w.u8_(0xC0); // (apart from the players' cars' checks under the host's rules)
            auto it = problems_.find(w.data);
            if (it == problems_.end()) {
                if (problems_.size() > 64) problems_.clear();
                it = problems_.emplace(w.data, check_car(c, LobbyLimits{})).first;
            }
            if (!it->second.empty()) return who + it->second;
        }
    }
    return {};
}

void Lobby::take_from_server() {
    for (auto it = from_server_.begin(); it != from_server_.end();) {
        if (it->second->state() == ServerPackage::State::Coming) {
            ++it;
            continue;
        }
        const std::string hash = it->first;
        const std::unique_ptr<ServerPackage> p = std::move(it->second);
        it = from_server_.erase(it);
        if (p->state() == ServerPackage::State::Done) {
            LOG_INFO("Online: package %s came from %s", hash.c_str(), server.c_str());
            package_came(hash, p->take());
            continue;
        }
        LOG_INFO("Online: package %s not from %s (%s): asked of its owner", hash.c_str(), server.c_str(), p->error().c_str());
        const auto owner = std::find_if(members_.begin(), members_.end(), [&](const auto& m) {
            return int(m.first) != session_.my_id() && m.second.choice && m.second.choice->package == hash;
        });
        bool cpu = false;
        if (owner == members_.end() && !host())
            for (const CarChoice& c : remote_cpu_cars()) cpu = cpu || c.package == hash;
        if (owner != members_.end()) session_.request_package(hash, owner->first);
        else if (cpu) session_.request_package(hash, id_of(0)); // (a CPU car's: the host has it)
        else packages_.erase(hash); // (nobody drives it any more: asked for anew when someone does)
    }
}

void Lobby::package_came(const std::string& hash, const Bytes& blob) {
    problems_.clear();
    ++version_;
    if (!host() && host_member().specs == hash) {
        const std::string why = use_specs ? use_specs(blob) : std::string("not taken");
        if (!why.empty()) LOG_WARN("Online: the host's specifications of the LM Restoration cars: %s", why.c_str());
        packages_[hash] = why;
        if (!why.empty()) return;
        specs_used_ = true;
        LOG_INFO("Online: the LM Restoration cars by the host's specifications");
        change([&](Member& m) {
            m.specs = hash;
            if (m.choice && digest_car) m.choice->digest = digest_car(*m.choice); // (its car as it is built now)
        });
        return;
    }
    if (const Member h = host_member(); !host() && !h.course_package.empty() && h.course_package == hash) { // (a copy, as the cars' below)
        packages_[hash] = on_course ? on_course(hash, blob, h, name(0)) : "";
        return;
    }
    // A livery or a rim (the car and the sender copied, as below).
    const auto looks = [&](const CarChoice& c, const std::string& from) {
        if (!c.livery.empty() && c.livery == hash) {
            const CarChoice car = c;
            packages_[hash] = on_livery ? on_livery(hash, blob, car, from) : "";
            return true;
        }
        for (const gt3r::game::WheelOffer& w : c.wheels)
            if (w.hash == hash) {
                const gt3r::game::WheelOffer wheel = w;
                packages_[hash] = on_wheel ? on_wheel(wheel, blob, from) : "";
                return true;
            }
        return false;
    };
    for (const auto& [id, m] : members_) {
        if (int(id) == session_.my_id() || !m.choice) continue;
        const gt3r::net::Player* p = session_.player(id);
        if (looks(*m.choice, m.account.empty() && p ? p->name : m.account)) return;
    }
    if (!host())
        for (const CarChoice& c : remote_cpu_cars())
            if (looks(c, name(0))) return;
    for (const auto& [id, m] : members_)
        if (int(id) != session_.my_id() && m.choice && m.choice->package == hash) {
            const gt3r::net::Player* p = session_.player(id);
            // (a copy: what is installed may set the lobby's functions, and the record with them, anew)
            const CarChoice car = *m.choice;
            const std::string from = m.account.empty() && p ? p->name : m.account;
            packages_[hash] = on_package ? on_package(hash, blob, car, from) : "";
            return;
        }
    if (!host())
        for (const CarChoice& c : remote_cpu_cars())
            if (c.package == hash) {
                const CarChoice car = c;
                packages_[hash] = on_package ? on_package(hash, blob, car, name(0)) : "";
                return;
            }
    packages_.erase(hash);
}

void Lobby::poll() {
    if (!begun_ || racing_) return;
    if (session_.active()) session_.poll();
    if (!kept_out_.empty() && session_.is_host()) { // (before anyone hears of them: a kick takes them off the roster at once)
        std::vector<u8> back;
        for (const gt3r::net::Player& p : session_.players())
            if (p.id != 0 && kept_out(p)) back.push_back(p.id);
        for (const u8 id : back) session_.kick(id, kKeptOut);
    }
    while (const std::optional<gt3r::net::Event> e = session_.next_event()) on_event(*e);
    if (!session_.active()) {
        if (!closed_) closed_ = true;
        return;
    }
    publish(); // (a guest's record goes out once the host accepted it)
    refresh();
    // A guest enters the barrier as it joins, before the host's record (its round) has come: joining a session past its
    // first race, it takes the host's round once that record is here, or the host would wait for it forever.
    if (!host() && heard(0) && mine_.sync > 0 && mine_.sync < round()) change([r = round()](Member& m) { m.sync = r; });
    // A guest tells the host which course it has where the host's is a mod's (its mods may change while it is here).
    if (!host() && heard(0)) {
        const std::string own = host_member().course_digest.empty() || !identify_course ? std::string() : identify_course(host_member().course, false).digest;
        if (own != mine_.course_digest) change([&](Member& m) { m.course_digest = own; });
    }
    fetch_course();
    fetch_specs();
    fetch_packages();
    if (!loading_) take_from_server();
    if (!host()) return;
    advertise();
    // The host: no more players than the pages hold, none while the menus of this round are over.
    while (count() > host_member().player_limit) {
        const u8 id = session_.players().back().id;
        session_.kick(id, "the host's player limit is full");
        if (session_.players().size() && session_.players().back().id == id) break; // (goes with its connection)
    }
    if (count() >= 2) alone_ = false;
    else if (mine_.sequence >= 3 && session_.in_lobby() && mine_.sync >= 1) alone_ = true;
    if (wanted_ && !loading_ && session_.in_lobby() && waiting_for().empty()) {
        gt3r::net::Settings s = session_.settings();
        s.course = *wanted_, s.laps = mine_.rules.laps, s.tire_wear = mine_.rules.tire_wear, s.ghost_ping_ms = u16(mine_.rules.ghost_ping_ms);
        session_.set_settings(s);
        session_.load();
        loading_ = true;
    }
}

void Lobby::refresh() {
    for (const gt3r::net::Player& p : session_.players()) {
        if (int(p.id) == session_.my_id()) continue;
        const Bytes* info = session_.car_info(p.id);
        if (!info || seen_[p.id] == *info) continue;
        seen_[p.id] = *info;
        if (std::optional<Member> m = decode_member(*info)) {
            take_chat(p.id, *m);
            members_[p.id] = std::move(*m);
        } else members_.erase(p.id);
        ++version_;
    }
}

void Lobby::take_chat(u8 id, const Member& m) {
    for (const ChatLine& line : m.chat) {
        if (!chat_seen_.insert(u32(id) << 16 | line.sequence).second) continue;
        std::string sender = m.account;
        if (sender.empty())
            if (const gt3r::net::Player* p = session_.player(id)) sender = p->name;
        chat_history_.push_back({id, sender.empty() ? "Player" : sender, line.text, false});
        while (chat_history_.size() > kChatHistory) chat_history_.pop_front();
        ++chat_version_;
    }
    if (chat_seen_.size() > 1024) chat_seen_.clear(); // (sequences are per visit; this only bounds it)
}

bool Lobby::send_chat(const std::string& text) {
    const std::string clean = clean_chat_text(text);
    if (clean.empty() || !begun_ || !active()) return false;
    const double now = session_.now();
    while (!chat_sent_.empty() && now - chat_sent_.front() > 5000) chat_sent_.pop_front();
    if (chat_sent_.size() >= 6) return false; // flood limit: six messages in five seconds
    chat_sent_.push_back(now);
    if (++chat_sequence_ == 0) ++chat_sequence_;
    const u16 sequence = chat_sequence_;
    change([&](Member& m) {
        m.chat.push_back({sequence, clean});
        while (m.chat.size() > kChatTail) m.chat.erase(m.chat.begin());
    });
    const u8 id = u8(session_.my_id());
    chat_seen_.insert(u32(id) << 16 | sequence);
    chat_history_.push_back({id, name(my_index()), clean, true});
    while (chat_history_.size() > kChatHistory) chat_history_.pop_front();
    ++chat_version_;
    return true;
}

void Lobby::on_event(const gt3r::net::Event& e) {
    using K = gt3r::net::Event::Kind;
    switch (e.kind) {
    case K::Joined:
        ++version_;
        publish();
        break;
    case K::Rejected:
    case K::Disconnected:
        error_ = refusal_text(e.text.empty() ? std::string("The connection was lost.") : e.text, session_.update_required().has_value());
        closed_ = true;
        break;
    case K::Roster: {
        // Player ids can be reused. A later arrival must not inherit a departed driver's result.
        std::erase_if(last_result_, [&](u8 id) { return !gt3r::net::is_cpu_id(id) && !session_.player(id); });
        // Players gone: their records too.
        for (auto it = members_.begin(); it != members_.end();) {
            if (session_.player(it->first)) ++it;
            else seen_.erase(it->first), it = members_.erase(it);
        }
        ++version_;
        break;
    }
    case K::Queue: // the relay has no free links: still in the lobby
        error_ = refusal_text(e.text, session_.update_required().has_value());
        loading_ = false;
        break;
    case K::Load: {
        refresh();
        OnlineRace race;
        bool ours = false; // our car is in the race's grid
        race.course = e.course;
        race.rules = host_member().rules;
        race.round = round();
        if (e.laps > 0) race.rules.laps = e.laps;
        // The host's No nitrous rule: every car's nitrous strength 0 (no share of the output, no meter), on every machine alike.
        const bool no_nitrous = host_member().limits.no_nitrous;
        WatchCard card; // (what a spectator's machine builds the race of)
        card.disc = disc_id, card.course = race.course, card.rules = race.rules, card.round = race.round, card.no_nitrous = no_nitrous;
        card.course_digest = host_member().course_digest;
        card.lobby = host_member().lobby_name.empty() ? name(0) + "'s lobby" : host_member().lobby_name;
        const GridRule& grid = host_member().grid;
        for (u8 id : grid.by == GridOrder::Joined ? e.grid : ordered_grid(e.grid, grid.order)) {
            if (gt3r::net::is_cpu_id(id)) {
                const int index = int(id - gt3r::net::kCpuId);
                const Bytes* info = session_.car_info(id);
                const std::optional<Member> member = info ? decode_member(*info) : std::nullopt;
                if (!member || !member->choice) {
                    LOG_WARN("Online: CPU car %d has no car", index + 1);
                    continue;
                }
                RaceCar car = race_car(id, "CPU " + std::to_string(index + 1), *member->choice, race.course, no_nitrous, build_car);
                car.cpu = true, car.local_cpu = session_.is_host(), car.paint = paint_here(*member->choice);
                card.cars.push_back({id, car.player, *member->choice});
                race.cars.push_back(std::move(car));
                continue;
            }
            const auto it = members_.find(id);
            if (it == members_.end() || !it->second.choice) {
                LOG_WARN("Online: player %u has no car", unsigned(id));
                continue;
            }
            const CarChoice& c = *it->second.choice;
            std::string player;
            for (int i = 0; i < count(); ++i)
                if (id_of(i) == id) player = name(i);
            RaceCar car = race_car(id, std::move(player), c, race.course, no_nitrous, build_car);
            car.paint = paint_here(c);
            card.cars.push_back({id, car.player, c});
            if (int(id) == session_.my_id()) race.ours = int(race.cars.size()), ours = true;
            race.cars.push_back(std::move(car));
        }
        // A player the host's race left out (not ready when it started) waits in the lobby: taking the race anyway put
        // them in car 0, the host's, driving it on their own screen.
        if (!ours && !session_.is_host()) {
            LOG_INFO("Online: lobby: a race started without us (%zu cars); waiting in the lobby for the next", race.cars.size());
            left_out_ = true, loading_ = false;
            ++version_;
            break;
        }
        if (session_.is_host() && spectators_ && session_.via_server() && !card.cars.empty()) race.card = encode_card(card);
        race_ = std::move(race);
        break;
    }
    case K::PackageDone:
    case K::PackageFailed: {
        if (e.kind == K::PackageFailed) packages_[e.text] = "its files did not come: " + e.course;
        else if (const std::shared_ptr<const Bytes> blob = session_.take_package(e.text)) package_came(e.text, *blob);
        problems_.clear();
        ++version_;
        break;
    }
    case K::Lobby: // (the host went back before our race began)
        loading_ = false;
        race_.reset();
        break;
    default: break;
    }
    if (observe) observe(e);
}

std::string Lobby::take_error() { return std::exchange(error_, {}); }

int Lobby::my_index() const {
    const auto& p = session_.players();
    for (size_t i = 0; i < p.size(); ++i)
        if (int(p[i].id) == session_.my_id()) return int(i);
    return 0;
}

u8 Lobby::id_of(int index) const {
    const auto& p = session_.players();
    return index >= 0 && size_t(index) < p.size() ? p[size_t(index)].id : u8(0xFF);
}

const Member& Lobby::member(int index) const {
    const auto it = members_.find(id_of(index));
    return it == members_.end() ? kNobody : it->second;
}

std::string Lobby::name(int index) const {
    auto own = [this](int i) {
        const Member& m = member(i);
        if (!m.account.empty()) return m.account;
        const gt3r::net::Player* p = session_.player(id_of(i));
        return p ? p->name : std::string();
    };
    // (two players of one name: the second "Player1 (2)")
    const std::string name = own(index);
    int same = 1;
    for (int i = 0; i < index; ++i) same += own(i) == name;
    return same > 1 ? name + " (" + std::to_string(same) + ")" : name;
}

bool Lobby::changed() { return std::exchange(version_seen_, version_) != version_; }

u32 Lobby::game_time() const { return active() ? u32(std::llround(std::fmod(session_.now() + session_.clock_offset_ms(), 4294967296.0))) : 0; }

bool Lobby::all_connected() const {
    u32 time = 0;
    int wanted = 0;
    for (int i = 0; i < count(); ++i) {
        const u8 id = id_of(i);
        if (!members_.count(id)) return false; // (0x1F74B4: a record not there yet)
        time = std::max(time, member(i).time), wanted = std::max(wanted, member(i).client_count);
    }
    return wanted > 0 && wanted <= count() && s32(game_time() - time) > 0;
}

int Lobby::style_count(const std::string& style) const {
    int n = 0;
    for (int i = 0; i < count(); ++i) n += member(i).style == style;
    return n;
}

bool Lobby::menus_ended() const {
    for (int i = 0; i < count(); ++i)
        if (member(i).ended && member(i).ended == round()) return true;
    return false;
}

void Lobby::enter_sync() {
    wanted_.reset();
    loading_ = false;
    const u16 entered = std::max(round(), next_round_);
    change([entered](Member& m) {
        m.sync = entered;
        m.sequence = std::min(m.sequence, 2);
        m.ready_to_race = 0;
        m.choice.reset();
    });
}

bool Lobby::synced() const {
    if (!active()) return true; // (0x1F75D4: an error answers yes)
    for (int i = 0; i < count(); ++i) {
        // (a player who is still on the way in, its record not here or its menus not begun, holds nobody)
        if (member(i).sync < mine_.sync && member(i).sync > 0) return false;
    }
    return true;
}

bool Lobby::heard(int index) const { return members_.count(id_of(index)) != 0; }

// One car of a disc: "" when every player's disc has the same make of it, else when it may race.
std::string Lobby::disc_car_problem(const std::string& label) const {
    const bool psp = psp_patch_car(label), lm = lm_patch_car(label);
    if (!psp && !lm) return {};
    int version = -1;
    bool differs = false;
    const Member& h = host_member();
    const bool by_host = lm_only_car(label) && !h.specs.empty(); // (the host sends its make of it)
    const auto see = [&](const Member& m) {
        const SpecIIDisc d = by_host && m.specs == h.specs ? h.disc : m.disc;
        if (d == SpecIIDisc::None) return;
        const int v = car_version(label, d);
        differs = differs || (version >= 0 && v != version), version = v;
    };
    see(mine_);
    for (int i = 0; i < count(); ++i) see(member(i));
    if (!differs) return {};
    if (by_host) return "the host's version of it has not reached every player's game yet";
    if (psp && lm) return "only when every player has the PSP cars or LM Restoration patch, or nobody has";
    return psp ? "only when every player has the PSP cars patch" : "only when every player has the LM Restoration patch, or nobody has";
}

std::string Lobby::patch_problem(const std::string& label, const std::string& donor) const {
    if (store_problem)
        if (std::string why = store_problem(label, donor); !why.empty()) return why;
    if (std::string why = disc_car_problem(label); !why.empty()) return why;
    const std::optional<CarBases> bases = car_bases ? car_bases(label) : std::nullopt;
    if (bases && bases->foreign) return "a mod made from a car Spec II does not have";
    for (const std::string& car : bases ? bases->cars : std::vector<std::string>{donor})
        if (const std::string why = disc_car_problem(car); !why.empty()) return "a mod made from " + car + ": " + why;
    return {};
}

std::string Lobby::course_problem(int index) const {
    const Member& h = host_member();
    if (h.course_digest.empty()) return h.course_name.empty() ? std::string() : "the mod course " + h.course_name + " cannot be read"; // (the host's own word)
    if (index == 0 || !heard(index)) return {};
    const Member& m = member(index);
    if (m.course_digest == h.course_digest) return {};
    const std::string name = "the mod course " + (h.course_name.empty() ? h.course : h.course_name);
    const std::string mb = std::to_string((h.course_size + (1u << 20) - 1) >> 20) + " MB";
    const bool ours = index == my_index();
    if (ours)
        if (const auto p = packages_.find(h.course_package); !h.course_package.empty() && p != packages_.end()) {
            if (!p->second.empty()) return name + ": " + p->second;
            const gt3r::net::Session::Download* d = session_.download(p->first);
            return name + " is coming" + (d && d->total ? " (" + std::to_string(u64(d->received) * 100 / d->total) + "%)" : "");
        }
    if (!m.course_digest.empty()) return "another version of " + name + " is installed" + (ours && !h.course_package.empty() ? ": turn it off in Mods to get the host's" : "");
    if (!h.course_package.empty()) return name + " is being sent";
    if (h.course_size >= (32u << 20)) return name + " (" + mb + ") must be downloaded beforehand: 32 MB or more is not sent";
    return name + " must be installed beforehand: it cannot be sent";
}

std::string Lobby::cpu_problem() const {
    for (size_t i = 0; i < cpu_cars_.size(); ++i)
        if (const std::string why = patch_problem(cpu_cars_[i].label, cpu_cars_[i].donor); !why.empty()) return "CPU " + std::to_string(i + 1) + "'s car: " + why;
    return {};
}

std::string Lobby::car_problem(int index) {
    const Member& m = member(index);
    if (!m.choice) return {};
    if (std::string why = patch_problem(m.choice->label, m.choice->donor); !why.empty()) return why;
    if (!check_car) return {};
    if (!(problems_for_ == host_member().limits)) problems_.clear(), problems_for_ = host_member().limits;
    if (const auto p = packages_.find(m.choice->package); !m.choice->package.empty() && p != packages_.end()) {
        if (!p->second.empty()) return p->second;
        const auto coming = [](u32 received, u32 total) {
            return "its files are on their way (" + std::to_string(received / 1024) + " of " + std::to_string(std::max<u32>(total, 1) / 1024) + " KB)";
        };
        if (const auto s = from_server_.find(p->first); s != from_server_.end()) return coming(s->second->received(), m.choice->package_size);
        if (const gt3r::net::Session::Download* d = session_.download(p->first); d && !d->done) return coming(d->received, d->total);
    }
    gt3r::net::Writer w;
    write_choice(w, *m.choice);
    const auto it = problems_.find(w.data);
    if (it != problems_.end()) return it->second;
    if (problems_.size() > 64) problems_.clear();
    return problems_[w.data] = check_car(*m.choice, host_member().limits);
}

std::string Lobby::waiting_for() {
    if (!active()) return "the connection";
    if (count() < 2) return "another player";
    for (int i = 0; i < count(); ++i) {
        const Member& m = member(i);
        if (m.sequence < 8 || !m.choice || m.sync != round()) return name(i);
        if (const std::string why = car_problem(i); !why.empty()) return name(i) + ": " + why;
        if (const std::string why = course_problem(i); !why.empty()) return name(i) + ": " + why;
    }
    return cpu_problem();
}

std::optional<OnlineRace> Lobby::take_race() {
    if (!race_) return std::nullopt;
    racing_ = true;
    advertise();
    LOG_INFO("Online: lobby: the race taken (the race's screen services the session until it ends)");
    next_round_ = u16(round() + 1);
    return std::exchange(race_, std::nullopt);
}

Lobby::KeptOut Lobby::identity_of(const gt3r::net::Player& p) {
    KeptOut k{gt3r::to_lower(std::string(gt3r::trim(p.name))), {}};
    if (!p.relayed)
        for (const std::string& ep : p.endpoints) k.hosts.insert(ep.substr(0, ep.rfind(':')));
    return k;
}

bool Lobby::kept_out(const gt3r::net::Player& p) const {
    const KeptOut who = identity_of(p);
    return std::any_of(kept_out_.begin(), kept_out_.end(), [&](const KeptOut& k) {
        // (one address is a household's or a loopback's; the public one and the machine's own together are one machine's)
        if (k.hosts.size() > 1 && k.hosts == who.hosts) return true;
        // (the name many never change tells nobody apart where the addresses can)
        const bool common = k.name == gt3r::to_lower(kDefaultOnlineName) && !k.hosts.empty() && !who.hosts.empty() && k.hosts != who.hosts;
        return k.name == who.name && !common;
    });
}

void Lobby::remove_player(u8 id, bool until_raced) {
    const gt3r::net::Player* p = session_.player(id);
    if (!host() || id == 0 || !p) return;
    if (until_raced && !kept_out(*p)) kept_out_.push_back(identity_of(*p));
    session_.kick(id, until_raced ? kKeptOut : "removed by the host");
}

void Lobby::end_race() {
    kept_out_.clear();
    LOG_INFO("Online: lobby: back from the race (session %s)", session_.active() ? "open" : "closed");
    racing_ = false, loading_ = false;
    wanted_.reset(), race_.reset();
    if (!session_.active()) {
        closed_ = true;
        return;
    }
    if (host()) {
        if (!session_.in_lobby()) session_.lobby();
        change([](Member& m) {
            if (++m.round == 0) m.round = 1;
            if (m.grid.by == GridOrder::Random) m.grid.order.clear(); // (drawn anew)
        });
        advertise();
    }
}

void Lobby::advertise() {
    if (!host()) return;
    const bool racing = racing_ && spectators_;
    session_.set_spectate(u8((spectators_ ? gt3r::net::spectate::kAllowed : 0) | (racing ? gt3r::net::spectate::kRacing : 0)), round());
}

} // namespace gt4r::net
