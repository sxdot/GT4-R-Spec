// The online lobby (docs/specs/net.md "Lobby") on this machine alone: the records, the program's conditions, the cars'
// descriptors, the relay path through a server of the test's own, finding a lobby on the loopback.

#include "test_framework.h"

#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/menu/game.h"
#include "gt4r/net/car_choice.h"
#include "gt4r/net/discovery.h"
#include "base/sha256.h"
#include "gt4r/net/identity.h"
#include "gt4r/net/lobby.h"
#include "gt4r/sim/ai/grid.h"
#include "gt4r/sim/ai/run.h"
#include "gt4r/sim/car_spec.h"
#include "gt4r/sim/program.h"
#include "gt4r/sim/race_tires.h"

#include "net/relay_server.h"
#include "net_ports.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

using namespace gt4r;
using gt3r::net::Session;

namespace {

void nap() { std::this_thread::sleep_for(std::chrono::milliseconds(2)); }

// One machine.
struct Machine {
    Session session;
    net::Lobby lobby{session};
    explicit Machine(const char* disc = "gt4") { session.set_disc({disc, "another game"}); }
};

bool pump(std::vector<Machine*> all, const std::function<bool()>& done, int ms = 8000) {
    for (int t = 0; t < ms; t += 2) {
        for (Machine* m : all) m->lobby.poll();
        if (done()) return true;
        nap();
    }
    return false;
}

struct Pair {
    Machine a, b;
    bool ok = false;
    // `before`: what the machines' lobbies are given before they begin (our_disc, its functions).
    explicit Pair(const std::function<void(net::Lobby& host, net::Lobby& guest)>& before = {}) {
        if (before) before(a.lobby, b.lobby);
        Session::set_advertise_lan(false);
        std::string error;
        ok = test::on_free_port([&](u16 port) { return a.session.host(port, "One", "", 0, &error); });
        a.lobby.begin("One");
        ok = ok && b.session.join("127.0.0.1:" + std::to_string(a.session.port()), "Two", "", 0, &error);
        b.lobby.begin("Two");
        ok = ok && pump({&a, &b}, [this] { return b.lobby.active() && a.lobby.count() == 2 && b.lobby.count() == 2 && a.lobby.heard(1) && b.lobby.heard(0); });
        if (!error.empty()) std::printf("  %s\n", error.c_str());
    }
    // Pumped until each lobby has taken the race it was given.
    bool races(std::optional<net::OnlineRace>& ra, std::optional<net::OnlineRace>& rb) {
        return pump({&a, &b}, [&] {
            if (!ra) ra = a.lobby.take_race();
            if (!rb) rb = b.lobby.take_race();
            return ra && rb;
        });
    }
};

net::CarChoice some_choice(const char* label = "nsx_r_02") {
    net::CarChoice c;
    c.label = label, c.paint = 2, c.tire = 4, c.automatic = false, c.asm_on = false, c.driver = 1, c.digest = 0x1122334455667788ull;
    return c;
}

} // namespace

TEST(net_lobby_records) {
    net::Member m;
    m.account = "Player1", m.course = "r_tsukuba", m.car = "nsx_r_02", m.paint = 3, m.sequence = 7, m.client_count = 4, m.time = 0x89ABCDEF, m.sync = 3, m.ended = 2;
    m.entry = {1, 0, 1, 1, 0, 4, 2, 1};
    m.round = 9, m.closed = true, m.rules = {5, true, -3, 2, 1, 1, 200}, m.limits = {250, false, true};
    m.choice = some_choice();
    const Bytes host = net::encode_member(m, true), guest = net::encode_member(m, false);
    const std::optional<net::Member> back = net::decode_member(host);
    CHECK(back && *back == m && *back->choice == *m.choice && back->rules.handicap == -3 && back->rules.ghost_ping_ms == 200 && back->limits == m.limits);
    CHECK(net::decode_member(guest) && net::decode_member(guest)->round == 1 && net::decode_member(guest)->choice);
    // A garage car: its parts, settings and condition; still within the session's block.
    m.choice->garage = true;
    for (size_t i = 0; i < m.choice->equipment.bytes.size(); ++i) m.choice->equipment.bytes[i] = u8(i * 7);
    m.choice->condition[5] = 9;
    const Bytes big = net::encode_member(m, true);
    CHECK(big.size() <= 1024 && net::decode_member(big) && *net::decode_member(big)->choice == *m.choice);
    // Cut short or of another version: nothing.
    for (size_t n = 0; n < big.size(); n += 13) CHECK(!net::decode_member(ByteSpan(big.data(), n)));
    Bytes other = host;
    other[0] = 99;
    CHECK(!net::decode_member(other));
}

// The host's CPU tires rule (ours) rides as its own section: read back, none at the default, none on a guest's record.
TEST(net_lobby_records_cpu_tire_rule) {
    for (const bool with_car : {false, true}) {
        net::Member m;
        m.account = "Host", m.limits.cpu_tire = 9;
        { // the rules on a car's build: last, and a reader that knows none has the rest
            net::Member r = m;
            r.limits.min_weight = 900, r.limits.max_weight = 1250, r.limits.drives = 0b01001, r.limits.max_downforce = {s16(0), s16(60)};
            r.lobby_name = "A cup", r.player_limit = 6;
            const Bytes with = net::encode_member(r, true);
            const std::optional<net::Member> back = net::decode_member(with);
            CHECK(back && *back == r && back->limits == r.limits);
            r.limits = m.limits;
            const Bytes without = net::encode_member(r, true);
            CHECK(with.size() == without.size() + 11 && std::equal(without.begin(), without.end(), with.begin()));
            // The time of day after them (or alone), the same way; a time this build has no name for is the course's own.
            net::Member d = r;
            d.rules.day_time = 5, d.rules.day_speed = 3;
            const Bytes alone = net::encode_member(d, true);
            CHECK(alone.size() == without.size() + 4 && std::equal(without.begin(), without.end(), alone.begin()));
            std::optional<net::Member> sky = net::decode_member(alone);
            CHECK(sky && *sky == d && sky->rules.day_time == 5 && sky->rules.day_speed == 3 && sky->lobby_name == "A cup");
            d.limits = back->limits;
            const Bytes both = net::encode_member(d, true);
            CHECK(both.size() == with.size() + 4 && std::equal(with.begin(), with.end(), both.begin()));
            sky = net::decode_member(both);
            CHECK(sky && *sky == d && sky->limits == d.limits && sky->rules.day_time == 5);
            Bytes unknown = both;
            unknown[unknown.size() - 2] = 200;
            sky = net::decode_member(unknown);
            CHECK(sky && sky->rules.day_time == 0 && sky->rules.day_speed == 3 && sky->limits == d.limits);
            const std::optional<net::Member> guest = net::decode_member(net::encode_member(d, false));
            CHECK(guest && guest->rules.day_time == 0 && guest->rules.day_speed == 0); // (the host's alone)
            // Each rule on its own.
            net::LobbyLimits l;
            const net::CarBuilder::Build mr{3, {10, 40}};
            CHECK(net::build_problem(l, 1000, mr).empty() && !l.more());
            l.min_weight = 1000, l.max_weight = 1000;
            CHECK(net::build_problem(l, 1000, mr).empty() && !net::build_problem(l, 999, mr).empty() && !net::build_problem(l, 1001, mr).empty());
            l = {}, l.drives = 0b11001;
            CHECK(net::build_problem(l, 0, mr).empty() && !net::build_problem(l, 0, {2, {}}).empty() && !net::build_problem(l, 0, {}).empty());
            l = {}, l.max_downforce = {s16(10), s16(-1)};
            CHECK(net::build_problem(l, 0, mr).empty());
            l.max_downforce = {s16(-1), s16(39)};
            CHECK(!net::build_problem(l, 0, mr).empty());
            CHECK(net::drives_text(0b11001) == "RWD" && net::drives_text(0b01001) == "FR or MR" && net::drives_text(0b00100) == "AWD");
            CHECK(net::drives_text(0b00010) == "FWD" && net::drives_text(0b00010 | net::kDriveByEngine) == "FF");
        }
        if (with_car) m.choice = some_choice();
        const Bytes b = net::encode_member(m, true);
        const std::optional<net::Member> back = net::decode_member(b);
        CHECK(back && back->limits.cpu_tire == 9 && *back == m);
        net::Member own = m;
        own.limits.cpu_tire = -1;
        const Bytes plain = net::encode_member(own, true);
        CHECK(plain.size() + 2 == b.size());
        CHECK(net::decode_member(plain) && net::decode_member(plain)->limits.cpu_tire == -1);
        CHECK(net::decode_member(net::encode_member(m, false))->limits.cpu_tire == -1);
        // With the other host sections around it (tire rule, player limit).
        m.limits.tires = 5, m.player_limit = 8;
        const std::optional<net::Member> all = net::decode_member(net::encode_member(m, true));
        CHECK(all && all->limits.cpu_tire == 9 && all->limits.tires == 5 && all->player_limit == 8);
    }
}

// The host's tire rule travels after the rest of its record; a guest's record and an all-tires rule carry none, and a
// reader that stops after the car (an older copy) still reads the record.
TEST(net_lobby_records_tire_rule) {
    net::Member m;
    m.account = "Host", m.limits.tires = u16((1u << 3) | (1u << 7));
    for (const bool with_car : {false, true}) {
        for (const bool with_package : {false, true}) {
            if (!with_car && with_package) continue;
            if (with_car) {
                m.choice = some_choice();
                if (with_package) m.choice->package = std::string(64, 'a'), m.choice->package_size = 1234, m.choice->donor = "nsx_r_02";
            } else {
                m.choice.reset();
            }
            const Bytes b = net::encode_member(m, true);
            const std::optional<net::Member> back = net::decode_member(b);
            CHECK(back && back->limits.tires == m.limits.tires && *back == m);
            // The same record with all tires allowed: no section, and nothing else differs.
            net::Member all = m;
            all.limits.tires = net::kAllTires;
            const Bytes plain = net::encode_member(all, true);
            CHECK(plain.size() + 3 == b.size() && std::equal(plain.begin(), plain.end(), b.begin()));
            CHECK(net::decode_member(plain) && net::decode_member(plain)->limits.tires == net::kAllTires);
            // A guest's record has no rules.
            CHECK(net::decode_member(net::encode_member(m, false))->limits.tires == net::kAllTires);
            // What a reader that knows no tire rule reads of it: the car up to its package, then nothing.
            if (with_car) {
                gt3r::net::Writer w;
                net::write_choice(w, *m.choice);
                gt3r::net::Reader r(ByteSpan(b.data() + (plain.size() - w.data.size()), w.data.size() + 3));
                net::CarChoice got;
                CHECK(net::read_choice(r, got) && got == *m.choice);
            }
        }
    }
    // Bits past the kinds are dropped.
    Bytes b = net::encode_member(m, true);
    b[b.size() - 1] |= 0xE0;
    CHECK(net::decode_member(b) && net::decode_member(b)->limits.tires == m.limits.tires);
}


// Chat rides the record's end as a 'C' extension: every combination with the disc, tire rule and
// player limit round-trips, an older reader (one that stops at an extension it does not know)
// still reads the record, and two machines exchange messages both ways.
// The host's lobby name ('L', after the chat) and the No nitrous rule reach the players; a guest's record carries no name.
TEST(net_lobby_name_and_nitrous) {
    net::Member m;
    m.account = "Host", m.course = "tsukuba", m.limits.no_nitrous = true, m.lobby_name = "Friday Night Cup";
    m.chat.push_back({5, "hello"});
    const std::optional<net::Member> back = net::decode_member(net::encode_member(m, true));
    CHECK(back && back->lobby_name == "Friday Night Cup" && back->limits.no_nitrous);
    CHECK(back && back->chat.size() == 1 && back->chat[0].text == "hello"); // (the chat before it still read)
    const std::optional<net::Member> guest = net::decode_member(net::encode_member(m, false));
    CHECK(guest && guest->lobby_name.empty());
    m.lobby_name = std::string(60, 'x'); // (cut to the lobby list's 32)
    const std::optional<net::Member> cut = net::decode_member(net::encode_member(m, true));
    CHECK(cut && cut->lobby_name.size() == 32);
}

TEST(net_lobby_chat) {
    CHECK(net::clean_chat_text("  hello \t world \n") == "hello world");
    CHECK(net::clean_chat_text(std::string("a\x01\x7f" "b")) == "ab");
    CHECK(net::clean_chat_text("   ").empty());
    CHECK(net::clean_chat_text(std::string(200, 'x')).size() == net::kChatMaxText);
    for (const bool host : {false, true})
        for (const bool with_car : {false, true})
            for (const bool disc : {false, true})
                for (const bool tires : {false, true})
                    for (const bool limit : {false, true}) {
                        net::Member m;
                        m.account = "Chatter", m.sequence = 7;
                        if (with_car) m.choice = some_choice();
                        if (disc) m.disc = net::SpecIIDisc::PspCars;
                        if (tires) m.limits.tires = 5;
                        if (limit) m.player_limit = 8;
                        m.chat = {{41, "ready?"}, {42, "one more lap"}};
                        const Bytes b = net::encode_member(m, host);
                        CHECK(b.size() <= 1024);
                        const std::optional<net::Member> back = net::decode_member(b);
                        CHECK(back && back->chat == m.chat && back->account == "Chatter");
                        if (host) CHECK(back && back->player_limit == (limit ? 8 : net::kMaxLobbyPlayers) &&
                                        back->limits.tires == (tires ? 5 : net::kAllTires));
                        // The same record without chat is a prefix of it: an older build reads
                        // everything up to the chat and ignores the rest.
                        net::Member quiet = m;
                        quiet.chat.clear();
                        const Bytes plain = net::encode_member(quiet, host);
                        CHECK(plain.size() < b.size() && std::equal(plain.begin(), plain.end(), b.begin()));
                        CHECK(b[plain.size()] == 'C');
                    }
    // A record too big for all its chat drops the oldest messages, never the car.
    net::Member big;
    big.account = "Big";
    big.choice = some_choice();
    big.choice->garage = true;
    for (size_t i = 0; i < big.choice->equipment.bytes.size(); ++i) big.choice->equipment.bytes[i] = u8(i);
    big.chat = {{1, std::string(120, 'a')}, {2, std::string(120, 'b')}, {3, "last"}};
    const Bytes bb = net::encode_member(big, true);
    CHECK(bb.size() <= 1024);
    const std::optional<net::Member> big_back = net::decode_member(bb);
    CHECK(big_back && big_back->choice && !big_back->chat.empty() && big_back->chat.back().text == "last");
    // Two machines: messages both ways, a fast double-send, no duplicates on later polls.
    Pair p;
    CHECK(p.ok);
    CHECK(p.a.lobby.send_chat("ready?"));
    CHECK(p.a.lobby.send_chat("one more lap"));
    CHECK(p.b.lobby.send_chat("GG"));
    CHECK(!p.a.lobby.send_chat("   "));
    CHECK(pump({&p.a, &p.b}, [&] {
        return p.a.lobby.chat_history().size() == 3 && p.b.lobby.chat_history().size() == 3;
    }));
    // Each machine lists lines as they reach it, so Two's own "GG" may come before One's
    // lines on Two's side; check that One's lines arrived, in their sent order.
    {
        const auto& h = p.b.lobby.chat_history();
        int ready = -1, lap = -1;
        for (int i = 0; i < int(h.size()); ++i) {
            if (h[i].sender == "One" && h[i].text == "ready?" && !h[i].mine) ready = i;
            if (h[i].sender == "One" && h[i].text == "one more lap" && !h[i].mine) lap = i;
        }
        CHECK(ready >= 0 && lap > ready);
    }
    CHECK(p.a.lobby.chat_history()[2].sender == "Two" && p.a.lobby.chat_history()[2].text == "GG");
    CHECK(p.a.lobby.chat_history()[0].mine && !p.a.lobby.chat_history()[2].mine);
    for (int i = 0; i < 50; ++i) p.a.lobby.poll(), p.b.lobby.poll(), nap();
    CHECK(p.a.lobby.chat_history().size() == 3 && p.b.lobby.chat_history().size() == 3);
}

// GT4 uses the member's sequence for readiness. Even sequence 8 on both machines
// must wait for confirmation of the currently advertised course.

// The host's order of the grid in the records: a guest's says only that its game knows one, an older game's nothing.
TEST(net_lobby_records_grid_order) {
    net::Member m;
    m.account = "Host", m.choice = some_choice(), m.choice->livery = std::string(64, 'a'), m.choice->livery_size = 1234, m.choice->colour = 0x123456;
    const auto old = net::decode_member(net::encode_member(m, true));
    CHECK(old && old->grid == net::GridRule{});
    m.grid.by = net::GridOrder::Manual, m.grid.order = {3, 0, 5};
    const std::optional<net::Member> back = net::decode_member(net::encode_member(m, true));
    CHECK(back && *back == m && back->grid == m.grid && back->choice->colour == m.choice->colour);
    const std::optional<net::Member> guest = net::decode_member(net::encode_member(m, false));
    CHECK(guest && guest->grid == net::GridRule{});
}

// Preview and Load must agree, including a CPU car placed between two people.
TEST(net_lobby_grid_order) {
    {
        Pair p;
        CHECK(p.ok);
        if (!p.ok) return;
        net::Lobby &a = p.a.lobby, &b = p.b.lobby;
        a.build_car = b.build_car = [](const net::CarChoice&, const std::string&) { return std::optional<sim::Equipment>(sim::Equipment{}); };
        a.digest_car = b.digest_car = [](const net::CarChoice& c) { return c.digest; };
        a.set_cpu_cars({some_choice("ka_01")});
        const u8 one = a.id_of(0), two = a.id_of(1), car = gt3r::net::kCpuId;
        const std::vector<u8> joined{one, two, car}, expected{two, car, one};
        CHECK(a.grid_for_race() == joined);
        a.change([&](net::Member& m) { m.grid = {net::GridOrder::Manual, expected}; });
        CHECK(pump({&p.a, &p.b}, [&] {
            return p.b.session.settings().cpu.size() == 1 && p.b.session.car_info(car) &&
                   a.grid_for_race() == expected && b.grid_for_race() == expected && b.host_member().grid.by == net::GridOrder::Manual;
        }));
        a.enter_sync(), b.enter_sync();
        a.change([](net::Member& m) { m.choice = some_choice("nsx_r_02"), m.sequence = 8; });
        b.change([](net::Member& m) { m.choice = some_choice("gto_90"), m.sequence = 8; });
        CHECK(pump({&p.a, &p.b}, [&] { return a.member(1).sequence == 8 && a.member(1).sync == a.round(); }));
        a.want_race("tsukuba");
        std::optional<net::OnlineRace> ra, rb;
        CHECK(p.races(ra, rb));
        if (!ra || !rb) return;
        for (const net::OnlineRace* r : {&*ra, &*rb}) {
            CHECK(r->cars.size() == expected.size());
            if (r->cars.size() != expected.size()) return;
            for (size_t i = 0; i < expected.size(); ++i)
                CHECK(r->cars[i].id == expected[i] && r->cars[i].cpu == (expected[i] == car));
            CHECK(r->cars.at(size_t(r->ours)).id == (r == &*ra ? one : two));
        }
    }
}

TEST(net_lobby_grid_rounds) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    auto& a = p.a.lobby;
    const u8 one = a.id_of(0), two = a.id_of(1), car = gt3r::net::kCpuId;
    const auto mode = [&](net::GridOrder by) { a.change([&](net::Member& m) { m.grid = {by, {}}; }); };
    mode(net::GridOrder::Reversed);
    CHECK(a.grid_for_race() == std::vector<u8>({one, two}));
    a.note_result({one, two});
    a.end_race();
    CHECK(a.grid_for_race() == std::vector<u8>({two, one}));
    a.set_cpu_cars({some_choice("ka_01")});
    CHECK(a.grid_for_race() == std::vector<u8>({two, one, car}));
    a.note_result({two, car, one});
    mode(net::GridOrder::Results);
    CHECK(a.grid_for_race() == std::vector<u8>({two, car, one}));
    mode(net::GridOrder::Reversed);
    CHECK(a.grid_for_race() == std::vector<u8>({one, car, two}));
    mode(net::GridOrder::Random);
    const auto draw = a.grid_for_race();
    CHECK(pump({&p.a, &p.b}, [&] { return p.b.lobby.grid_for_race() == draw && p.b.lobby.host_member().grid.by == net::GridOrder::Random; }));
    a.change([](net::Member& m) { m.sequence = 8; });
    CHECK(a.grid_for_race() == draw);
    a.change([&](net::Member& m) { m.grid = {net::GridOrder::Manual, {two, two, 77, one}}; });
    CHECK(a.grid_for_race() == std::vector<u8>({two, one, car}));
    a.set_cpu_cars({});
    CHECK(a.grid_for_race() == std::vector<u8>({two, one}));
    a.change([](net::Member& m) { m.grid.by = net::GridOrder::Joined; });
    CHECK(a.grid_for_race() == std::vector<u8>({one, two}));
    a.begin("New room");
    mode(net::GridOrder::Results);
    CHECK(a.grid_for_race() == std::vector<u8>({one, two}));
}

TEST(net_lobby_grid_reused_id) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    auto& a = p.a.lobby;
    const u8 host = a.id_of(0), guest = a.id_of(1);
    a.note_result({guest, host});
    a.change([](net::Member& m) { m.grid.by = net::GridOrder::Results; });
    CHECK(a.grid_for_race() == std::vector<u8>({guest, host}));
    p.a.session.kick(guest);
    CHECK(pump({&p.a, &p.b}, [&] { return a.count() == 1 && p.b.lobby.closed(); }));
    CHECK(a.grid_for_race() == std::vector<u8>({host}));
    Machine newcomer;
    std::string error;
    CHECK(newcomer.session.join("127.0.0.1:" + std::to_string(p.a.session.port()), "New", "", 0, &error));
    newcomer.lobby.begin("New");
    CHECK(pump({&p.a, &newcomer}, [&] { return a.count() == 2 && a.heard(1) && newcomer.lobby.heard(0); }));
    CHECK(a.id_of(1) == guest);
    CHECK(a.grid_for_race() == std::vector<u8>({host, guest}));
    CHECK(newcomer.lobby.grid_for_race() == a.grid_for_race());
}

TEST(net_lobby_conditions) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    net::Lobby &a = p.a.lobby, &b = p.b.lobby;
    CHECK(a.host() && !b.host() && a.my_index() == 0 && b.my_index() == 1 && a.name(1) == "Two" && b.name(0) == "One");
    // The matching page: the host asks for two players from 300 ms from now.
    CHECK(!a.all_connected() && !b.all_connected());
    a.change([&](net::Member& m) { m.sequence = 2, m.client_count = 2, m.time = a.game_time() + 300; });
    b.change([](net::Member& m) { m.sequence = 2; });
    CHECK(!a.all_connected());
    CHECK(pump({&p.a, &p.b}, [&] { return a.all_connected() && b.all_connected(); }));
    CHECK(std::abs(s32(a.game_time() - b.game_time())) < 60);
    CHECK(a.style_count("play") == 2 && a.style_count("live") == 0);
    // The barrier: the first to enter waits for the other, and an old sequence is forgotten with it.
    b.change([](net::Member& m) { m.sequence = 8; });
    a.enter_sync();
    CHECK(a.mine().sequence == 2);
    pump({&p.a, &p.b}, [] { return false; }, 60);
    a.change([](net::Member& m) { m.sequence = 3; });
    b.enter_sync();
    CHECK(pump({&p.a, &p.b}, [&] { return a.synced() && b.synced() && a.member(1).sequence == 2; }));
    // A guest proposes a course, the host takes it.
    b.change([](net::Member& m) { m.course = "suzuka", m.sequence = 4; });
    CHECK(pump({&p.a, &p.b}, [&] { return a.member(1).sequence == 4 && a.member(1).course == "suzuka"; }));
    CHECK(a.changed() && !a.changed());
    // Their cars; the host wants its race once every player's menus are through and their cars can race.
    int checks = 0;
    a.check_car = b.check_car = [&](const net::CarChoice& c, const net::LobbyLimits& l) {
        ++checks;
        return l.max_power && c.label == "too_fast" ? std::string("over the power limit") : std::string();
    };
    a.build_car = b.build_car = [](const net::CarChoice& c, const std::string&) {
        sim::Equipment e;
        e.set_b(0x18, c.paint);
        return std::optional<sim::Equipment>(e);
    };
    a.change([](net::Member& m) { m.rules = {7, true, 0, 1, 0, 0, 150}, m.limits.max_power = 300, m.choice = some_choice("nsx_r_02"), m.sequence = 8; });
    a.want_race("r_suzuka");
    pump({&p.a, &p.b}, [] { return false; }, 60);
    CHECK(a.waiting_for() == "Two" && p.a.session.in_lobby());
    b.change([](net::Member& m) { m.choice = some_choice("too_fast"), m.sequence = 8; });
    CHECK(pump({&p.a, &p.b}, [&] { return a.waiting_for() == "Two: over the power limit"; }));
    CHECK(checks > 0 && checks < 8 && p.a.session.in_lobby()); // (a record's check is kept)
    CHECK(b.car_problem(1) == "over the power limit" && b.car_problem(0).empty());
    b.change([](net::Member& m) { m.choice = some_choice("gto_90"), m.choice->paint = 5; });
    std::optional<net::OnlineRace> ra, rb;
    CHECK(p.races(ra, rb));
    if (!ra || !rb) return;
    CHECK(ra->course == "r_suzuka" && rb->course == "r_suzuka" && ra->rules.laps == 7 && rb->rules.laps == 7 && rb->rules.tire_wear && rb->rules.boost == 1);
    CHECK(ra->cars.size() == 2 && rb->cars.size() == 2 && ra->ours == 0 && rb->ours == 1);
    CHECK(rb->cars[0].label == "nsx_r_02" && rb->cars[1].label == "gto_90" && rb->cars[1].paint == 5 && rb->cars[1].equipment && rb->cars[1].equipment->b(0x18) == 5);
    CHECK(rb->cars[0].player == "One" && !rb->cars[0].automatic && !rb->cars[0].asm_on && rb->cars[0].driver == 1);
    // After the race: the host takes everybody back, a new round; the guest is back first and waits at the barrier.
    b.end_race();
    b.enter_sync();
    CHECK(b.mine().sync == 2 && !b.mine().choice);
    pump({&p.b}, [] { return false; }, 40);
    CHECK(!b.synced());
    a.end_race();
    CHECK(a.round() == 2);
    a.enter_sync();
    CHECK(pump({&p.a, &p.b}, [&] { return a.synced() && b.synced() && b.round() == 2 && a.member(1).sync == 2; }));
    // The guest leaves: the host alone knows it lost everyone.
    a.change([](net::Member& m) { m.sequence = 3; });
    CHECK(!a.lost());
    b.end();
    CHECK(pump({&p.a}, [&] { return a.lost() && a.count() == 1; }));
    // He comes back to the host's lobby of round 2, entering the barrier as he joins (the lobby page's way), and readies:
    // he takes the host's round, and the host's race waits for nobody.
    std::string error;
    CHECK(p.b.session.join("127.0.0.1:" + std::to_string(p.a.session.port()), "Two", "", 0, &error));
    b.begin("Two");
    b.enter_sync();
    b.change([](net::Member& m) { m.choice = some_choice("gto_90"), m.sequence = 8; });
    a.change([](net::Member& m) { m.choice = some_choice("nsx_r_02"), m.sequence = 8; });
    CHECK(pump({&p.a, &p.b}, [&] { return a.count() == 2 && a.member(1).sequence == 8 && a.member(1).choice && b.heard(0); }));
    CHECK(pump({&p.a, &p.b}, [&] { return b.mine().sync == 2 && a.member(1).sync == 2 && a.waiting_for().empty(); }));
}

// Spec II with the PSP cars patch beside Spec II without it: the patch's cars race only once every player has it.
TEST(net_lobby_psp_cars) {
    CHECK(net::psp_patch_car("enzo_ferrari_02") && net::psp_patch_car("slr_mclaren_03") && !net::psp_patch_car("nsx_r_02"));
    net::Member m;
    m.disc = net::SpecIIDisc::PspCars, m.choice = some_choice(), m.player_limit = 8, m.limits.tires = 5;
    for (const bool host : {true, false}) {
        const std::optional<net::Member> back = net::decode_member(net::encode_member(m, host));
        CHECK(back && back->disc == m.disc && back->choice && (!host || (back->player_limit == 8 && back->limits.tires == 5)));
    }
    const std::string psp = "enzo_ferrari_02";
    for (const bool guest_has_it : {false, true}) {
        Pair p;
        CHECK(p.ok);
        if (!p.ok) return;
        p.a.lobby.our_disc = net::SpecIIDisc::PspCars, p.b.lobby.our_disc = guest_has_it ? net::SpecIIDisc::PspCars : net::SpecIIDisc::Plain;
        p.a.lobby.change([&](net::Member& x) { x.disc = p.a.lobby.our_disc, x.choice = some_choice(psp.c_str()), x.sequence = 8; });
        p.b.lobby.change([&](net::Member& x) { x.disc = p.b.lobby.our_disc, x.choice = some_choice(), x.sequence = 8; });
        CHECK(pump({&p.a, &p.b}, [&] { return p.a.lobby.member(1).choice && p.b.lobby.member(0).choice; }));
        for (Machine* x : {&p.a, &p.b}) {
            CHECK(x->lobby.car_problem(0).empty() == guest_has_it);
            CHECK(x->lobby.car_problem(1).empty() && x->lobby.patch_problem("nsx_r_02").empty());
        }
        p.a.lobby.change([&](net::Member& x) { x.choice = some_choice(); });
        p.a.lobby.set_cpu_cars({some_choice(), some_choice(psp.c_str())});
        CHECK(p.a.lobby.car_problem(0).empty() && p.a.lobby.cpu_problem().empty() == guest_has_it);
    }
}

// Which discs race which cars: LM Restoration's changed cars, and the two that it and the PSP cars patch change alike.
TEST(net_lobby_lm_restoration_cars) {
    using D = net::SpecIIDisc;
    net::Member m;
    for (const D d : {D::LmRestoration, D::PspLm}) {
        m.disc = d;
        const std::optional<net::Member> back = net::decode_member(net::encode_member(m, false));
        CHECK(back && back->disc == d);
    }
    struct Case {
        D host, guest;
        bool lm, both, psp; // may race: rx8_lm_01, slr_mclaren_03, enzo_ferrari_02
    };
    for (const Case& c : {Case{D::LmRestoration, D::LmRestoration, true, true, true}, Case{D::LmRestoration, D::Plain, false, false, true},
                          Case{D::Plain, D::LmRestoration, false, false, true}, Case{D::LmRestoration, D::PspCars, false, true, false},
                          Case{D::Plain, D::Plain, true, true, true}, Case{D::PspCars, D::PspCars, true, true, true},
                          Case{D::PspCars, D::Plain, true, false, false}, Case{D::PspLm, D::PspLm, true, true, true},
                          Case{D::PspLm, D::Plain, false, false, false}, Case{D::PspLm, D::PspCars, false, true, true},
                          Case{D::LmRestoration, D::PspLm, true, true, false}}) {
        Pair p;
        CHECK(p.ok);
        if (!p.ok) return;
        p.a.lobby.our_disc = c.host, p.b.lobby.our_disc = c.guest;
        p.a.lobby.change([&](net::Member& x) { x.disc = c.host, x.choice = some_choice("rx8_lm_01"), x.sequence = 8; });
        p.b.lobby.change([&](net::Member& x) { x.disc = c.guest, x.choice = some_choice(), x.sequence = 8; });
        CHECK(pump({&p.a, &p.b}, [&] { return p.a.lobby.member(1).choice && p.b.lobby.member(0).choice; }));
        for (Machine* x : {&p.a, &p.b}) {
            CHECK(x->lobby.patch_problem("rx8_lm_01").empty() == c.lm && x->lobby.car_problem(0).empty() == c.lm);
            CHECK(x->lobby.patch_problem("slr_mclaren_03").empty() == c.both);
            CHECK(x->lobby.patch_problem("enzo_ferrari_02").empty() == c.psp);
            CHECK(x->lobby.patch_problem("nsx_r_02").empty() && x->lobby.car_problem(1).empty());
        }
    }
}

// The cars only LM Restoration changes race between discs of both makes once the host's specifications have come, on every
// machine; the cars the PSP patch adds or changes go by the discs as before, and a guest of an older game holds the 11 back.
TEST(net_lobby_host_specs) {
    using D = net::SpecIIDisc;
    net::Member m;
    m.specs = std::string(64, 'c'), m.disc = D::Plain;
    for (const bool host : {true, false}) {
        const std::optional<net::Member> back = net::decode_member(net::encode_member(m, host));
        CHECK(back && back->specs == m.specs);
    }
    struct Case {
        D host, guest;
        bool taken, both, psp; // the host's taken; may race: slr_mclaren_03, enzo_ferrari_02
    };
    for (const Case& c : {Case{D::LmRestoration, D::Plain, true, false, true}, Case{D::Plain, D::LmRestoration, true, false, true},
                          Case{D::Plain, D::PspLm, true, false, false}, Case{D::PspLm, D::PspCars, true, true, true},
                          Case{D::Plain, D::Plain, false, true, true}, Case{D::LmRestoration, D::PspLm, false, true, false}})
        for (const bool older : {false, true}) {
            const Bytes sent{1, 2, 3, 4};
            Bytes came;
            int used = 0, dropped = 0;
            Pair p([&](net::Lobby& host, net::Lobby& guest) {
                host.our_disc = c.host, guest.our_disc = c.guest;
                host.own_specs = guest.own_specs = [&]() -> std::optional<Bytes> { return sent; };
                if (older) return;
                guest.use_specs = [&](ByteSpan b) { return came.assign(b.begin(), b.end()), ++used, std::string(); };
                guest.drop_specs = [&] { ++dropped; };
                guest.digest_car = [&](const net::CarChoice&) { return u64(used ? 77 : 7); };
            });
            CHECK(p.ok);
            if (!p.ok) return;
            p.a.lobby.change([&](net::Member& x) { x.choice = some_choice("rx8_lm_01"), x.sequence = 8; });
            // (the host's may have come already, or come after: the digest is taken as the car is chosen, as the lobby's pages do)
            net::CarChoice fto = some_choice("fto_lm_race_00");
            if (p.b.lobby.digest_car) fto.digest = p.b.lobby.digest_car(fto);
            p.b.lobby.change([&](net::Member& x) { x.choice = fto, x.sequence = 8; });
            const bool races = !c.taken || !older;
            CHECK(pump({&p.a, &p.b}, [&] {
                return p.a.lobby.member(1).choice && p.b.lobby.member(0).choice && (!c.taken || older || !p.a.lobby.member(1).specs.empty());
            }));
            CHECK(used == (c.taken && !older ? 1 : 0) && (!used || came == sent));
            CHECK(p.a.lobby.member(1).specs == (used ? p.a.lobby.mine().specs : std::string()));
            if (used) CHECK(p.a.lobby.member(1).choice->digest == 77); // (the guest's car as it is built now)
            for (Machine* x : {&p.a, &p.b}) {
                for (const char* car : {"rx8_lm_01", "_350z_lm_us_02"}) CHECK(x->lobby.patch_problem(car).empty() == races);
                CHECK(x->lobby.patch_problem("a_mod", "rx7_lm_race_00").empty() == races);
                CHECK(x->lobby.car_problem(0).empty() == races && x->lobby.car_problem(1).empty() == races);
                CHECK(x->lobby.patch_problem("slr_mclaren_03").empty() == c.both && x->lobby.patch_problem("enzo_ferrari_02").empty() == c.psp);
            }
            p.b.lobby.end();
            CHECK(dropped == used);
        }
}

// A mod car goes by the cars it is made of, as those cars themselves do; one made from a car no Spec II disc has never races.
TEST(net_lobby_mod_car_bases) {
    using D = net::SpecIIDisc;
    struct Case {
        D host, guest;
        bool psp, lm; // may race: a mod made from enzo_ferrari_02, from rx8_lm_01
    };
    for (const Case& c : {Case{D::Plain, D::Plain, true, true}, Case{D::PspCars, D::Plain, false, true}, Case{D::Plain, D::PspCars, false, true},
                          Case{D::PspCars, D::PspCars, true, true}, Case{D::LmRestoration, D::Plain, true, false},
                          Case{D::LmRestoration, D::LmRestoration, true, true}, Case{D::PspLm, D::PspCars, true, false}}) {
        Pair p;
        CHECK(p.ok);
        if (!p.ok) return;
        p.a.lobby.our_disc = c.host, p.b.lobby.our_disc = c.guest;
        // The host has the mods installed; the guest knows the donor by the record alone.
        p.a.lobby.car_bases = [](const std::string& label) -> std::optional<net::CarBases> {
            if (label == "mod_plain") return net::CarBases{false, {"nsx_r_02"}};
            if (label == "mod_psp") return net::CarBases{false, {"enzo_ferrari_02"}};
            if (label == "mod_body") return net::CarBases{false, {"nsx_r_02", "enzo_ferrari_02"}};
            if (label == "mod_lm") return net::CarBases{false, {"rx8_lm_01"}};
            if (label == "mod_foreign") return net::CarBases{true, {"_328ci_00"}};
            return std::nullopt;
        };
        net::CarChoice mod = some_choice("mod_psp");
        mod.package = std::string(64, 'a'), mod.package_size = 1, mod.donor = "enzo_ferrari_02";
        p.a.lobby.change([&](net::Member& x) { x.disc = c.host, x.choice = mod, x.sequence = 8; });
        p.b.lobby.change([&](net::Member& x) { x.disc = c.guest, x.choice = some_choice(), x.sequence = 8; });
        CHECK(pump({&p.a, &p.b}, [&] { return p.a.lobby.member(1).choice && p.b.lobby.member(0).choice; }));
        net::Lobby& a = p.a.lobby;
        CHECK(a.patch_problem("mod_plain").empty() && a.patch_problem("nsx_r_02").empty());
        CHECK(a.patch_problem("mod_psp").empty() == c.psp && a.patch_problem("mod_body").empty() == c.psp);
        CHECK(a.patch_problem("mod_lm").empty() == c.lm && !a.patch_problem("mod_foreign").empty());
        CHECK(p.b.lobby.patch_problem("mod_psp", "enzo_ferrari_02").empty() == c.psp);
        for (Machine* x : {&p.a, &p.b}) CHECK(x->lobby.car_problem(0).empty() == c.psp && x->lobby.car_problem(1).empty());
        a.set_cpu_cars({some_choice("mod_plain"), some_choice("mod_lm")});
        CHECK(a.cpu_problem().empty() == c.lm);
    }
}

// Only the mod store's mod cars race: each machine refuses another, its own, the other's and the CPU's.
TEST(net_lobby_mod_cars_of_the_store) {
    for (const bool listed : {true, false}) {
        Pair p;
        CHECK(p.ok);
        if (!p.ok) return;
        for (Machine* x : {&p.a, &p.b})
            x->lobby.store_problem = [listed](const std::string& label, const std::string& donor) -> std::string {
                if (label != "a_mod" && donor.empty()) return {};
                return listed ? "" : "a mod car that is not in the mod store";
            };
        net::CarChoice mod = some_choice("a_mod");
        mod.package = std::string(64, 'a'), mod.package_size = 1, mod.donor = "nsx_r_02";
        p.a.lobby.change([&](net::Member& x) { x.choice = mod, x.sequence = 8; });
        p.b.lobby.change([&](net::Member& x) { x.choice = some_choice(), x.sequence = 8; });
        CHECK(pump({&p.a, &p.b}, [&] { return p.a.lobby.member(1).choice && p.b.lobby.member(0).choice; }));
        for (Machine* x : {&p.a, &p.b}) {
            CHECK(x->lobby.car_problem(0).empty() == listed && x->lobby.car_problem(1).empty());
            CHECK(x->lobby.patch_problem("a_mod").empty() == listed && x->lobby.patch_problem("nsx_r_02").empty());
        }
        p.a.lobby.set_cpu_cars({some_choice(), mod});
        CHECK(p.a.lobby.cpu_problem().empty() == listed);
    }
}

TEST(net_lobby_host_leaves) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    p.a.lobby.end();
    CHECK(pump({&p.b}, [&] { return p.b.lobby.closed() && p.b.lobby.lost(); }));
    CHECK(!p.b.lobby.take_error().empty() && p.b.lobby.take_error().empty());
}

// A player kicked until after the next race stays out under that name, comes back after it; a plain kick keeps nobody out.
TEST(net_lobby_kicked_until_raced) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    const auto join = [&](Machine& m, const char* name) {
        std::string error;
        CHECK(m.session.join("127.0.0.1:" + std::to_string(p.a.session.port()), name, "", 0, &error));
        m.lobby.begin(name);
    };
    p.a.lobby.remove_player(1);
    CHECK(pump({&p.a, &p.b}, [&] { return p.b.lobby.closed(); }) && p.a.lobby.kept_out_count() == 0);
    p.b.lobby.end();
    join(p.b, "Two");
    CHECK(pump({&p.a, &p.b}, [&] { return p.a.lobby.count() == 2 && p.b.lobby.active() && p.b.lobby.count() == 2; }));
    p.a.lobby.remove_player(1, true);
    CHECK(p.a.lobby.count() == 1 && p.a.lobby.kept_out_count() == 1);
    CHECK(pump({&p.a, &p.b}, [&] { return p.b.lobby.closed(); }));
    CHECK(p.b.lobby.take_error().find("until after the next race") != std::string::npos);
    p.b.lobby.end();
    Machine again, other;
    join(again, "TWO");
    CHECK(pump({&p.a, &again}, [&] { return again.lobby.closed(); }) && p.a.lobby.count() == 1);
    join(other, "Three");
    CHECK(pump({&p.a, &other}, [&] { return p.a.lobby.count() == 2 && other.lobby.active() && other.lobby.count() == 2; }));
    p.a.lobby.end_race();
    CHECK(p.a.lobby.kept_out_count() == 0);
    join(p.b, "Two");
    CHECK(pump({&p.a, &other, &p.b}, [&] { return p.a.lobby.count() == 3 && p.b.lobby.active(); }));
}

// A player joining while the others are past the matching page; the seventeenth, over the lobby limit; one the host
// removes; two of one name.
TEST(net_lobby_comers) {
    Session::set_advertise_lan(false);
    Machine host;
    std::string error;
    CHECK(test::on_free_port([&](u16 port) { return host.session.host(port, "Ann", "", 0, &error); }));
    host.lobby.begin("Ann");
    std::vector<std::unique_ptr<Machine>> guests;
    std::vector<Machine*> all{&host};
    auto join = [&](const char* name) {
        guests.push_back(std::make_unique<Machine>());
        CHECK(guests.back()->session.join("127.0.0.1:" + std::to_string(host.session.port()), name, "", 0, &error));
        guests.back()->lobby.begin(name);
        all.push_back(guests.back().get());
    };
    join("Bob");
    CHECK(pump(all, [&] { return host.lobby.heard(1) && guests[0]->lobby.heard(0); }));
    host.lobby.change([&](net::Member& m) { m.sequence = 2, m.client_count = 2, m.time = host.lobby.game_time(); });
    for (Machine* m : all) m->lobby.enter_sync();
    for (Machine* m : all) m->lobby.change([](net::Member& r) { r.sequence = 3; });
    CHECK(pump(all, [&] { return host.lobby.synced() && guests[0]->lobby.synced(); }));
    join("Bob");
    CHECK(pump(all, [&] { return host.lobby.count() == 3 && host.lobby.heard(2) && guests[1]->lobby.heard(0) && guests[1]->lobby.heard(1); }));
    // Nobody waits for him at the barrier, and the matching page lets him through at once.
    CHECK(host.lobby.synced() && guests[0]->lobby.synced());
    CHECK(pump(all, [&] { return guests[1]->lobby.all_connected(); }));
    CHECK(host.lobby.name(1) == "Bob" && host.lobby.name(2) == "Bob (2)" && guests[1]->lobby.name(2) == "Bob (2)");
    for (const char* n : {"Cid", "Dee", "Eve", "Fay"}) join(n);
    while (all.size() < size_t(net::kMaxLobbyPlayers)) join("Guest");
    join("Too many");
    CHECK(pump(all, [&] { return host.lobby.count() == net::kMaxLobbyPlayers && guests.back()->lobby.closed(); }, 12000));
    CHECK(guests.back()->lobby.take_error().find("full") != std::string::npos && !guests[guests.size() - 2]->lobby.closed());
    host.session.kick(host.lobby.id_of(1));
    CHECK(pump(all, [&] { return guests[0]->lobby.closed() && host.lobby.count() == net::kMaxLobbyPlayers - 1 && guests[1]->lobby.count() == net::kMaxLobbyPlayers - 1; }));
    CHECK(guests[0]->lobby.take_error().find("emoved by the host") != std::string::npos);
    CHECK(host.lobby.name(1) == "Bob");
}

TEST(net_lobby_identity) {
    DiscInfo gt4, changed, pro;
    gt4.verified = true, gt4.digest = "0011";
    changed.modified = true, changed.digest = "0022";
    pro.game = Game::Prologue;
    const auto a = net::online_disc(gt4), b = net::online_disc(changed);
    CHECK(a && a->id == "gt4" && b && b->id == "gt4:0022" && !net::online_disc(pro));
    for (const auto& d : {a, b}) CHECK(d && d->name.find("Gran") == std::string::npos && d->name.find("4") == std::string::npos);
    // Every Spec II disc meets every other, tested or not, and no Gran Turismo 4 disc.
    for (DiscInfo specii : {gt4, changed}) {
        specii.specii = true;
        CHECK(net::online_disc(specii)->id == "gt4-specii");
    }
    CHECK(net::refusal_text("the host plays a copy of another game, you another game (Spec II); discs must match", false).find("newest") != std::string::npos);
    // The releases meet by region group: the US and Korean releases together, every other region on its own; a modified
    // copy of any of them meets only its own files.
    const auto release = [](const char* region, bool modified = false) {
        DiscInfo d;
        d.verified = !modified, d.modified = modified, d.digest = "0033", d.region = region;
        return net::online_disc(d);
    };
    CHECK(release("us")->id == "gt4" && release("kr")->id == "gt4");
    std::vector<std::string> ids{"gt4"};
    for (const char* r : {"uk", "jp", "cn", "tw"}) {
        const auto d = release(r);
        CHECK(d && std::find(ids.begin(), ids.end(), d->id) == ids.end());
        CHECK(d->name.find("Gran") == std::string::npos && d->name.find("4") == std::string::npos);
        ids.push_back(d->id);
    }
    CHECK(release("uk", true)->id == "gt4:0033");
    // Two of our discs that do not meet: the player reads both.
    CHECK(net::refusal_text(gt3r::net::disc_mismatch(*release("uk"), *release("us")), false) ==
          "The host's disc is the European release, this one the US or Korean release: only discs of one region race each other.");
    CHECK(net::refusal_text(gt3r::net::disc_mismatch(*release("jp"), *b), false) ==
          "The host's disc is the Japanese release, this one a modified or untested copy: only discs of one region race each other.");
    // A lobby of the shared engine's other game and ours never meet, either way round, and neither message names ours.
    for (const bool we_host : {true, false}) {
        Session::set_advertise_lan(false);
        Machine ours, theirs("gt3");
        ours.session.set_disc(*a);
        theirs.session.set_disc({"gt3", "a Gran Turismo 3 release"});
        Machine &h = we_host ? ours : theirs, &g = we_host ? theirs : ours;
        std::string error;
        CHECK(test::on_free_port([&](u16 port) { return h.session.host(port, "Host", "", 0, &error); }));
        h.lobby.begin("Host");
        CHECK(g.session.join("127.0.0.1:" + std::to_string(h.session.port()), "Guest", "", 0, &error));
        g.lobby.begin("Guest");
        std::string why;
        CHECK(pump({&h, &g}, [&] { return why.empty() ? (why = g.lobby.take_error(), !why.empty()) : true; }));
        CHECK(why.find("another game") != std::string::npos && why.find("Gran Turismo 4") == std::string::npos && why.find("discs must match") != std::string::npos);
    }
    // A copy the relay calls too old is told so, with no other game's name and no download.
    const std::string old = net::refusal_text("update required to play online: version 9.9.9", true);
    CHECK(old.find("must be updated") != std::string::npos && old.find("GT3") == std::string::npos && old.find("http") == std::string::npos);
    CHECK(net::refusal_text("update required: the host has a newer version of the game (online protocol 9, yours 6). Please update GT3 Revisited to play online", false)
              .find("GT3") == std::string::npos);
    CHECK(net::refusal_text("the session is full", false) == "The lobby is full.");
}

// The name the others see is the player's own setting ([online] name), never the Gran Turismo mode player's: none chosen, it
// is a new game's LAN machine name.
TEST(net_lobby_online_name_is_its_own) {
    menu::GameState g;
    g.option_defaults("US");
    g.username = "Somebody";
    CHECK(g.option_text("LAN_machine_name") == net::kDefaultOnlineName);
    CHECK(net::online_name(std::nullopt) == "Player1");
    CHECK(net::online_name(std::string()) == "Player1" && net::online_name(std::string("   ")) == "Player1");
    CHECK(net::online_name(std::string("  Ann  ")) == "Ann");
    CHECK(net::online_name(std::string("ABCDEFGHIJKLMNOPQRST")) == "ABCDEFGHIJKLMNOP");
    // (A cut through a letter of several bytes drops the letter: 15 letters, then "e" with an acute accent.)
    CHECK(net::online_name(std::string("ABCDEFGHIJKLMNO\xC3\xA9Z")) == "ABCDEFGHIJKLMNO");
}

// A lobby through a rendezvous server of the test's own on the loopback: registered, found by its code, joined; and with
// the direct path closed, joined and loaded through the relay.
TEST(net_lobby_relay) {
    for (const bool direct : {true, false}) {
        Session::set_advertise_lan(false);
        gt3r::net::RelayServer server;
        std::string error;
        CHECK(test::on_free_port([&](u16 port) { return server.open(port, &error); }));
        const std::string at = "127.0.0.1:" + std::to_string(server.port());
        Machine h, g;
        if (!direct) h.session.set_block_direct(true), g.session.set_block_direct(true), h.session.set_punch_give_up_ms(300), g.session.set_punch_give_up_ms(300);
        CHECK(h.session.host_via(at, "One", "", 0, &error));
        h.lobby.begin("One");
        auto step = [&](const std::function<bool()>& done, int ms = 12000) {
            for (int t = 0; t < ms; t += 2) {
                server.step(0);
                h.lobby.poll(), g.lobby.poll();
                if (done()) return true;
                nap();
            }
            return false;
        };
        CHECK(step([&] { return gt3r::net::valid_code(h.session.code()); }));
        CHECK(g.session.join_code(at, gt3r::net::format_code(h.session.code()), "Two", "", 0, &error));
        g.lobby.begin("Two");
        CHECK(step([&] { return g.lobby.active() && h.lobby.count() == 2 && h.lobby.heard(1) && g.lobby.heard(0); }));
        CHECK(g.session.link(0).known && g.session.link(0).relay == !direct);
        // A race through it (the relay's link slots are asked for first).
        for (Machine* m : {&h, &g}) m->lobby.enter_sync();
        CHECK(step([&] { return h.lobby.synced() && g.lobby.synced(); }));
        for (Machine* m : {&h, &g}) m->lobby.change([](net::Member& r) { r.choice = some_choice(), r.sequence = 8; });
        h.lobby.want_race("tsukuba");
        std::optional<net::OnlineRace> ra, rb;
        CHECK(step([&] {
            if (!ra) ra = h.lobby.take_race();
            if (!rb) rb = g.lobby.take_race();
            return ra && rb;
        }));
        CHECK(ra && rb && rb->cars.size() == 2 && rb->course == "tsukuba");
        // A wrong code is refused.
        Machine x;
        CHECK(x.session.join_code(at, "ABCD-EFGH", "Three", "", 0, &error));
        x.lobby.begin("Three");
        std::string why;
        for (int t = 0; t < 4000 && why.empty(); t += 2) server.step(0), x.lobby.poll(), why = x.lobby.take_error(), nap();
        CHECK(!why.empty());
        g.lobby.end(), h.lobby.end();
    }
}

// A server that asks for a newer copy: the message says so (and the session's kept release page is not shown).
TEST(net_lobby_update_required) {
    Session::set_advertise_lan(false);
    gt3r::net::RelayServer server;
    std::string error;
    CHECK(test::on_free_port([&](u16 port) { return server.open(port, &error); }));
    server.set_versions({*gt3r::net::parse_game_version("99.0.0"), *gt3r::net::parse_game_version("99.0.0"), "https://example.invalid/releases"});
    Machine h;
    CHECK(h.session.host_via("127.0.0.1:" + std::to_string(server.port()), "One", "", 0, &error));
    h.lobby.begin("One");
    std::string why;
    for (int t = 0; t < 4000 && why.empty(); t += 2) server.step(0), h.lobby.poll(), why = h.lobby.take_error(), nap();
    CHECK(why.find("must be updated") != std::string::npos && why.find("example") == std::string::npos);
}

TEST(net_lobby_discovery) {
    net::Discovery host, guest;
    if (!host.host(true)) SKIP("no free discovery port");
    CHECK(guest.search(true));
    net::Discovery::Answer answer;
    answer.port = 5555, answer.name = "One", answer.disc = "gt4", answer.players = 2, answer.open = false;
    for (int t = 0; t < 2000 && guest.found().empty(); t += 2) host.poll(answer), guest.poll(), nap();
    bool seen = false; // (another lobby of this machine may answer too)
    for (const net::FoundLobby& f : guest.found()) seen = seen || (f.address == "127.0.0.1:5555" && f.name == "One" && f.disc == "gt4" && f.players == 2 && f.limit == gt3r::net::kMaxPlayers && !f.open);
    CHECK(seen);
}

namespace {

struct DiscCars {
    Disc* disc = nullptr;
    std::unique_ptr<db::SpecDb> db;
    sim::Program program;
    std::unique_ptr<net::CarBuilder> builder;
    sim::FileReader read;
    explicit DiscCars() {
        for (Disc* d : gt4r::test::reference_discs())
            if (d->info().game == Game::GT4) disc = d;
        if (!disc) return;
        db = std::make_unique<db::SpecDb>(sim::ai::open_specdb(*disc));
        program = sim::Program::load(*disc);
        read = test::reader(*disc);
        builder = std::make_unique<net::CarBuilder>(*db, program, read);
    }
};

} // namespace

// Every car of the disc as an arcade car and as a garage car: through the wire it is the same car to another machine (a
// second builder on its own database), and the digest tells any change of a part, a setting or the condition.
TEST(disc_net_cars) {
    DiscCars a;
    if (!a.disc || !a.program.known()) SKIP("needs the Gran Turismo 4 disc");
    DiscCars b;
    int cars = 0, garage = 0, dirt = 0, snow = 0, tires = 0, fitted = 0;
    for (const db::CarEntry& e : a.db->cars()) {
        net::CarChoice c;
        c.label = e.label, c.paint = 1;
        sim::Equipment stock;
        if (!sim::stock_car(*a.db, a.program, e.label, stock)) continue;
        c.digest = a.builder->digest(c);
        if (!c.digest) continue;
        ++cars;
        gt3r::net::Writer w;
        net::write_choice(w, c);
        gt3r::net::Reader r(w.data);
        net::CarChoice got;
        CHECK(net::read_choice(r, got) && got == c);
        const std::string why = b.builder->problem(got);
        CHECK(why.empty());
        // The tires a race puts on: dirt's and snow's where the car has them.
        for (const int kind : {2, 3}) {
            const std::optional<sim::Equipment> eq = b.builder->raced(got, kind);
            CHECK(eq.has_value());
            if (eq && sim::tire_kind(*b.db, *eq, 0) == (kind == 2 ? 11 : 12)) ++(kind == 2 ? dirt : snow);
        }
        got.tire = sim::tire_kind(*b.db, stock, 0) <= 5 ? 3 : 8;
        if (const auto eq = b.builder->raced(got, 0); eq && sim::tire_kind(*b.db, *eq, 0) == got.tire && sim::tire_kind(*b.db, *eq, 1) == got.tire) ++tires;
        if (cars % 7) continue;
        // The garage's: its record.
        c.garage = true, c.equipment = stock, c.condition[0x14] = 0, c.condition[4] = 0x40;
        c.digest = a.builder->digest(c);
        CHECK(b.builder->problem(c).empty());
        net::CarChoice d = c;
        d.condition[6] ^= 1;
        CHECK(b.builder->problem(d) == "the car is different on this disc");
        d = c, d.equipment.set_b(sim::Equipment::Ballast, 20); // (another car than the digest's)
        CHECK(b.builder->problem(d) == "the car is different on this disc");
        // Settings no page gives, with a digest of their own.
        auto refused = [&](const std::function<void(sim::Equipment&)>& change) {
            net::CarChoice x = c;
            change(x.equipment);
            x.digest = a.builder->digest(x);
            return b.builder->problem(x).find("out of its range") != std::string::npos;
        };
        CHECK(refused([](sim::Equipment& e) { e.set_h(sim::Equipment::OutputFactor, 1500); }));
        CHECK(refused([](sim::Equipment& e) { e.set_b(sim::Equipment::PowerPct, 120); }));
        CHECK(refused([](sim::Equipment& e) { e.set_b(sim::Equipment::WeightPct, 80); }));
        CHECK(refused([](sim::Equipment& e) { e.set_b(sim::Equipment::GripAdd, 20); }));
        CHECK(refused([](sim::Equipment& e) { e.set_b(sim::Equipment::Ballast, 230); }));
        CHECK(refused([](sim::Equipment& e) { e.set_b(sim::Equipment::SpringFront, 255); }));
        CHECK(refused([](sim::Equipment& e) { e.set_h(sim::Equipment::GearRatios + 2, 60000); }));
        // Every part that fits it, one at a time with its default settings: a car the game can make.
        for (const sim::FittingPart& f : sim::fitting_parts(b.read, *b.db, stock.part(sim::Equipment::Car))) {
            const u32 table = db::part_table(f.part);
            std::optional<db::CarParts> parts = db::car_parts(*b.db, e.label);
            if (!parts || table < 1 || table > 26) continue;
            parts->parts[table - 1] = f.part;
            sim::Equipment tuned;
            if (!sim::parts_equipment(*b.db, *parts, tuned)) continue;
            sim::computed_gears(*b.db, b.program, tuned);
            const std::string p = net::settings_problem(*b.db, b.program, tuned);
            if (!p.empty()) std::printf("  %s with %s: %s\n", e.label.c_str(), db::part_table_name(table), p.c_str());
            CHECK(p.empty());
            ++fitted;
        }
        // Another car's engine.
        d = c;
        sim::Equipment other;
        if (sim::stock_car(*a.db, a.program, e.label == "nsx_r_02" ? "gto_90" : "nsx_r_02", other) && other.part(sim::Equipment::Engine) != stock.part(sim::Equipment::Engine)) {
            d.equipment.set_part(sim::Equipment::Engine, other.part(sim::Equipment::Engine));
            d.digest = a.builder->digest(d);
            CHECK(b.builder->problem(d).find("does not fit") != std::string::npos);
        }
        ++garage;
    }
    std::printf("  %d cars, %d as garage cars with %d parts fitted, dirt tires on %d, snow on %d, chosen tires on %d\n", cars, garage, fitted, dirt, snow, tires);
    CHECK(fitted > 2000 && cars > 600 && tires > 400);
}


// There is no offer in the host's session. Only the guest's verified copy can satisfy this request.

// A fitted rim shares the garage record with the car, its livery and the grid.
TEST(net_lobby_wheel_offer) {
    net::Member m;
    m.account = "One", m.course = std::string(44, 'a'), m.car = "net_coupe", m.choice = some_choice("net_coupe");
    auto& c = *m.choice;
    c.garage = true, c.package = std::string(64, 'a'), c.package_size = 7000, c.donor = "nsx_r_02";
    c.wheel = std::string(32, 'r'), c.wheels = {{c.wheel, std::string(64, 'b'), 3000}};
    c.equipment.set_part(sim::Equipment::Wheel, db::part_id(u32(db::PartTable::Wheel), db::mod_row_id(c.wheel, "WHEEL", 0)));
    c.livery = std::string(64, 'c'), c.livery_size = 6000, c.colour = 0xAABBCC;
    m.limits.tires = 3;
    m.grid = {net::GridOrder::Manual, {0, 1, 2, 3, 4, 5}};
    Bytes data = net::encode_member(m, true);
    const auto back = net::decode_member(data);
    CHECK(data.size() <= 1024 && back && *back == m);
    data[0] = 1;
    CHECK(!net::decode_member(data));
    const auto invalid = [&](auto change) {
        net::Member bad = m;
        change(*bad.choice);
        CHECK(!net::decode_member(net::encode_member(bad, false)));
    };
    invalid([](net::CarChoice& v) { v.wheel = "another_rim"; }); // the row must be this rim's
    invalid([](net::CarChoice& v) { v.garage = false, v.wheel = "../rim"; });
    invalid([](net::CarChoice& v) { v.wheels[0].hash[0] = 'G'; });
    invalid([](net::CarChoice& v) { v.wheels[0].size = 0; });
    invalid([](net::CarChoice& v) { v.wheels[0].size = gt3r::net::kMaxPackage + 1; });
    invalid([](net::CarChoice& v) { v.package_size = gt3r::net::kMaxPackage + 1; });
    invalid([](net::CarChoice& v) { v.livery_size = gt3r::net::kMaxPackage + 1; });
    c.package_size = c.wheels[0].size = c.livery_size = gt3r::net::kMaxPackage;
    const auto large = net::decode_member(net::encode_member(m, true));
    CHECK(large && *large == m);
    c.wheels.clear(); // label alone for an unshareable rim
    const auto label = net::decode_member(net::encode_member(m, false));
    CHECK(label && label->choice == m.choice);
}

// Each axle's rim is fetched from its owner once; nothing waits for one.
TEST(net_lobby_wheel_offers) {
    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    auto& a = p.a.lobby;
    auto& b = p.b.lobby;
    const Bytes front(1700, 1), rear(2300, 2);
    const gt3r::game::WheelOffer f{"front", gt3r::sha256_hex(front), u32(front.size())};
    const gt3r::game::WheelOffer r{"rear", gt3r::sha256_hex(rear), u32(rear.size())};
    a.session().offer_package(f.hash, front);
    a.session().offer_package(r.hash, rear);
    a.describe_wheels = [&](net::CarChoice& c) {
        c.wheels = c.label == "coupe" ? gt3r::game::WheelOffers{f, r} : gt3r::game::WheelOffers{};
    };
    b.wants_wheel = [](const std::string&) { return true; };
    int installed = 0;
    b.on_wheel = [&](const gt3r::game::WheelOffer& w, const Bytes& blob, const std::string& from) {
        CHECK(from == "One" && ((w == f && blob == front) || (w == r && blob == rear)));
        ++installed;
        return std::string();
    };
    a.change([](net::Member& m) { m.choice = some_choice("coupe"); });
    CHECK(pump({&p.a, &p.b}, [&] { return installed == 2; }));
    a.change([](net::Member& m) { m.choice = some_choice(); });
    CHECK(pump({&p.a, &p.b}, [&] {
        return b.host_member().choice && b.host_member().choice->wheels.empty();
    }));
}

// A livery travels in the record beside its car's own paint, and is fetched and shown by the others.
TEST(net_lobby_liveries) {
    net::Member m;
    m.account = "Host", m.choice = some_choice();
    const Bytes plain = net::encode_member(m, true);
    m.choice->livery = std::string(64, 'c'), m.choice->livery_size = 4321;
    const Bytes worn = net::encode_member(m, true);
    CHECK(worn.size() == plain.size() + 1 + 32 + 4 && std::equal(plain.begin(), plain.end(), worn.begin()));
    const std::optional<net::Member> back = net::decode_member(worn);
    CHECK(back && *back == m && back->choice->livery == m.choice->livery && back->choice->livery_size == 4321);
    for (size_t n = plain.size() + 1; n < worn.size(); n += 7) CHECK(!net::decode_member(ByteSpan(worn.data(), n)));
    net::Member bad = m;
    bad.choice->livery = std::string(64, 'G'); // (no digest: left out, the car goes in its own paint)
    const std::optional<net::Member> without = net::decode_member(net::encode_member(bad, false));
    CHECK(without && without->choice && without->choice->livery.empty());
    // A colour of a mod's: after the livery, u8 'K' and its bytes R, G, B; alone too.
    m.choice->colour = 0x30C010u;
    const Bytes coloured = net::encode_member(m, true);
    CHECK(coloured.size() == worn.size() + 4 && std::equal(worn.begin(), worn.end(), coloured.begin()));
    const std::optional<net::Member> with = net::decode_member(coloured);
    CHECK(with && *with == m && with->choice->colour == 0x30C010u && with->choice->livery == m.choice->livery);
    CHECK(!net::decode_member(ByteSpan(coloured.data(), coloured.size() - 1)));
    m.choice->livery.clear(), m.choice->livery_size = 0;
    const std::optional<net::Member> alone = net::decode_member(net::encode_member(m, true));
    CHECK(alone && alone->choice->colour == 0x30C010u && alone->choice->livery.empty());

    Pair p;
    CHECK(p.ok);
    if (!p.ok) return;
    net::Lobby &a = p.a.lobby, &b = p.b.lobby;
    a.check_car = b.check_car = [](const net::CarChoice&, const net::LobbyLimits&) { return std::string(); };
    a.build_car = b.build_car = [](const net::CarChoice&, const std::string&) { return std::optional<sim::Equipment>(sim::Equipment{}); };
    const Bytes blob(3000, 0x5A);
    const std::string hash = gt3r::sha256_hex(blob);
    p.a.session.offer_package(hash, blob);
    bool installed = false;
    Bytes got;
    b.wants_livery = [&](const net::CarChoice& c) { return !installed && c.label == "nsx_r_02"; };
    b.on_livery = [&](const std::string& h, const Bytes& data, const net::CarChoice& c, const std::string& from) {
        got = data, installed = h == hash && c.label == "nsx_r_02" && from == "One";
        return std::string();
    };
    b.local_paint = [&](const net::CarChoice& c) { return u8(installed && c.livery == hash ? 17 : c.paint); };
    a.change([&](net::Member& m) {
        m.choice = some_choice("nsx_r_02"), m.choice->livery = hash, m.choice->livery_size = u32(blob.size());
    });
    CHECK(pump({&p.a, &p.b}, [&] { return installed; }));
    CHECK(b.car_problem(0).empty()); // (a livery not here holds no one up)
    CHECK(installed && got == blob);
    // The race: the guest shows the host's car in the livery, the host its own choice's paint (no local_paint there).
    a.enter_sync(), b.enter_sync();
    a.change([&](net::Member& m) {
        m.choice = some_choice("nsx_r_02"), m.choice->livery = hash, m.choice->livery_size = u32(blob.size()), m.sequence = 8;
    });
    b.change([](net::Member& m) { m.choice = some_choice("gto_90"), m.sequence = 8; });
    CHECK(pump({&p.a, &p.b}, [&] { return a.member(1).sequence == 8 && a.member(1).sync == a.round(); }));
    a.want_race("tsukuba");
    std::optional<net::OnlineRace> ra, rb;
    CHECK(p.races(ra, rb));
    CHECK(ra && rb && ra->cars.size() == 2 && rb->cars.size() == 2);
    if (!ra || !rb || ra->cars.size() != 2 || rb->cars.size() != 2) return;
    CHECK(ra->cars[0].label == "nsx_r_02" && ra->cars[0].paint == 2 && rb->cars[0].paint == 17);
}
