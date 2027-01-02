#include "gt4r/store/store.h"

#include "gt4r/menu/jpeg.h"
#include "gt4r/save/host_files.h"

#include "base/log.h"
#include "base/sha256.h"
#include "formats/json.h"
#include "vfs/mod_archive.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <set>
#include <thread>

namespace gt4r::store {

namespace {

constexpr u64 kListLimit = 24u << 20, kPageLimit = 1u << 20, kPictureLimit = 12u << 20;
constexpr int kPages = 400;
constexpr s64 kListAge = 12 * 3600;
constexpr u64 kSpare = 32u << 20;
constexpr int kPictureLongest = 4200;
constexpr u64 kPictureRetryMs = 20000;

std::string trouble(const http::Response& r) {
    if (!r.error.empty()) return r.error;
    if (r.status == 429) return "The site is busy. Try again in a moment.";
    if (r.status >= 500) return "The site has a problem at the moment (" + std::to_string(r.status) + ").";
    return "The site refused (" + std::to_string(r.status) + ").";
}

// Waits, in short steps, unless told to stop.
bool pause(int ms, const std::function<bool()>& stop) {
    for (; ms > 0; ms -= 50) {
        if (stop()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !stop();
}

std::filesystem::path fs_path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

struct ListAnswer {
    std::vector<Mod> mods;
    std::string error;
};

// The whole list: the store's own route, or on a site without it the mods' pages, one after the other.
ListAnswer ask_list(http::Client& client, const std::string& site, const std::function<bool()>& stop) {
    ListAnswer out;
    std::string text;
    http::Response r = http::get_text(client, site + "/api/v1/store/" + kGame, kListLimit, text, stop);
    try {
        if (r.ok()) return out.mods = parse_store(text), out;
        if (r.status != 404 && r.status != 405) return out.error = trouble(r), out;
        std::set<std::string> seen;
        std::string before;
        for (int page = 0; page < kPages; ++page) {
            r = http::get_text(client, site + "/api/v1/mods?game=" + kGame + (before.empty() ? "" : "&before=" + before), kPageLimit * 4, text, stop);
            if (!r.ok()) return out.error = trouble(r), out;
            for (Mod& m : parse_mods_page(text))
                if (seen.insert(m.slug).second) out.mods.push_back(std::move(m));
            if (r.cursor.empty() || r.cursor == before || r.cursor.size() > 20 || r.cursor.find_first_not_of("0123456789") != std::string::npos) break;
            before = r.cursor;
        }
    } catch (const std::exception& e) {
        LOG_WARN("Mod store: the list: %s", e.what());
        out.error = "The site's list could not be read.";
    }
    return out;
}

} // namespace

std::string site_address() {
    if (const char* e = std::getenv("GT4R_STORE_URL"); e && *e) {
        std::string s = e;
        while (!s.empty() && s.back() == '/') s.pop_back();
        if (http::allowed(s)) return s;
        LOG_WARN("GT4R_STORE_URL is not https: not used");
    }
    return kSite;
}

Picture open_picture(ByteSpan file, int side) {
    const std::optional<PictureSize> size = jpeg_size(file);
    if (!size || size->width < 1 || size->height < 1 || size->width > kPictureLongest || size->height > kPictureLongest) throw FormatError("not a picture to show");
    menu::JpegPicture j = menu::decode_jpeg(file);
    Picture p{j.width, j.height, std::move(j.rgba)};
    shrink(p.rgba, p.width, p.height, side);
    return p;
}

struct Job::Progress {
    Progress() { unpack.cancel = &cancel; }
    std::atomic<u64> done{0}, total{0};
    std::atomic<bool> cancel{false}, checking{false};
    gt3r::ModInstallProgress unpack;
    std::atomic<bool> unpacking{false};
};
u64 Job::done() const { return !progress ? 0 : progress->unpacking ? progress->unpack.done.load() : progress->done.load(); }
u64 Job::total() const { return !progress ? 0 : progress->unpacking ? progress->unpack.total.load() : progress->total.load(); }

// A downloaded archive and what is in it. (The plan points into the archive.)
struct Store::Pending {
    std::string file;
    std::unique_ptr<gt3r::ZipArchive> zip;
    std::optional<gt3r::ModArchivePlan> plan;
    ~Pending() {
        plan.reset(), zip.reset();
        if (!file.empty()) host::remove(file);
    }
};

Store::Store(std::string data_dir, std::string mods_dir, std::string site) : data_dir_(std::move(data_dir)), mods_dir_(std::move(mods_dir)), site_(std::move(site)) {
    if (host::is_dir(data_dir_ + "mods-download")) host::remove_all(data_dir_ + "mods-download"); // (what a game that was closed left)
}

Store::~Store() {
    for (Job& j : jobs_)
        if (j.progress) j.progress->cancel = true;
}

void Store::poll(bool may_install) {
    lists_.poll(), pictures_.poll(), files_.poll();
    bool working = false;
    for (Job& j : jobs_) {
        if (j.stage == Job::Stage::Downloading && j.progress->checking) j.stage = Job::Stage::Checking;
        if (j.stage == Job::Stage::Ready && may_install) unpack(j);
        working = working || (!j.ended() && j.stage != Job::Stage::Waiting);
    }
    if (working) return;
    for (Job& j : jobs_)
        if (j.stage == Job::Stage::Waiting) return download(j);
}

// ---- the list

void Store::take_list(std::vector<Mod> mods) {
    mods_ = std::move(mods);
    places_.clear();
    for (size_t i = 0; i < mods_.size(); ++i) places_.emplace(mods_[i].slug, int(i));
    rates_ = std::any_of(mods_.begin(), mods_.end(), [](const Mod& m) { return m.votes >= 0; });
    list_ = List::Ready;
    ++list_serial_;
}

void Store::refresh() {
    if (loading_) return;
    loading_ = true;
    if (list_ != List::Ready) list_ = List::Loading;
    lists_.add([this, site = site_, file = data_dir_ + "mod-store-list.json"](http::Client& client, const Worker::Stop& stop) -> Worker::Done {
        auto answer = std::make_shared<ListAnswer>(ask_list(client, site, stop));
        if (answer->error.empty() && !stop()) {
            const std::string text = write_store(answer->mods);
            if (!host::write_safely(file, ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()))) LOG_WARN("Mod store: could not write %s", file.c_str());
        }
        return [this, answer] {
            loading_ = false, list_error_ = answer->error;
            ++list_serial_;
            if (answer->error.empty()) take_list(std::move(answer->mods)), pages_.clear(), answered_ = std::max<u64>(SDL_GetTicks(), 1);
            else if (list_ != List::Ready) list_ = List::Failed;
            LOG_INFO("Mod store: %s", list_error_.empty() ? (std::to_string(mods_.size()) + " mods").c_str() : list_error_.c_str());
        };
    });
}

void Store::open_saved(bool and_check) {
    if (list_ == List::Ready || loading_) return;
    loading_ = true, list_ = List::Loading;
    lists_.add([this, and_check, file = data_dir_ + "mod-store-list.json"](http::Client&, const Worker::Stop&) -> Worker::Done {
        auto mods = std::make_shared<std::vector<Mod>>();
        bool old = true;
        if (const std::optional<std::string> text = host::read_text(file)) try {
                *mods = parse_store(*text);
                const std::optional<std::time_t> written = host::mtime(file);
                const s64 age = written ? s64(std::time(nullptr)) - s64(*written) : kListAge;
                old = age < 0 || age >= kListAge;
            } catch (const std::exception& e) {
                LOG_INFO("Mod store: the list kept is not read: %s", e.what());
            }
        return [this, mods, old, and_check] {
            loading_ = false, list_ = List::None;
            if (!mods->empty()) take_list(std::move(*mods));
            if (and_check && (old || list_ != List::Ready)) refresh();
        };
    });
}

bool Store::fresh() const { return answered_ && SDL_GetTicks() - answered_ < 600'000; }

const Mod* Store::find(const std::string& slug) const {
    const auto it = places_.find(slug);
    return it == places_.end() ? nullptr : &mods_[size_t(it->second)];
}

// ---- a mod's page

const Store::Page& Store::page(const Mod& mod, bool again) {
    if (pages_.size() > 60 && !pages_.count(mod.slug)) pages_.clear();
    Page& p = pages_[mod.slug];
    if (p.asked || p.ready || (!p.error.empty() && !again)) return p;
    p.asked = true, p.error.clear();
    lists_.add([this, slug = mod.slug, url = site_ + "/api/v1/mods/" + kGame + "/" + mod.slug](http::Client& client, const Worker::Stop& stop) -> Worker::Done {
        auto got = std::make_shared<Page>();
        std::string text;
        const http::Response r = http::get_text(client, url, kPageLimit, text, stop);
        if (r.status == 404) got->error = "This mod is no longer on the site.";
        else if (!r.ok()) got->error = trouble(r);
        else try {
                got->details = parse_details(text), got->details.slug = slug, got->ready = true;
            } catch (const std::exception&) {
                got->error = "The mod's page could not be read.";
            }
        return [this, slug, got] {
            if (const auto it = pages_.find(slug); it != pages_.end()) it->second = std::move(*got);
        };
    });
    return p;
}

// ---- the player's stars

Votes& Store::votes() {
    if (!votes_) votes_ = read_votes(host::read_text(data_dir_ + "mod-store-votes.json").value_or(""));
    return *votes_;
}
bool Store::keep_votes() {
    const std::string text = write_votes(votes());
    return host::write_safely(data_dir_ + "mod-store-votes.json", ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()));
}

Store::Vote Store::vote(const std::string& slug) {
    Vote v;
    if (const auto it = voting_.find(slug); it != voting_.end()) v = it->second;
    if (const auto it = votes().given.find(slug); it != votes().given.end() && !v.sending) v.stars = it->second;
    return v;
}

void Store::rate(const Mod& mod, int stars) {
    Vote& v = voting_[mod.slug];
    if (v.sending || stars < 0 || stars > 5) return;
    v = {stars, false, false, ""};
    // (kept before it is used: with another secret at the next start the player would count twice)
    if (votes().secret.empty()) {
        votes().secret = new_secret();
        if (!keep_votes()) {
            votes().secret.clear(), v.stars = 0, v.error = "Your rating cannot be kept: the data folder cannot be written.";
            return;
        }
    }
    v.sending = true;
    const std::string json = "{\"stars\":" + std::to_string(stars) + ",\"voter\":\"" + voter_key(votes().secret, mod.slug) + "\"}";
    lists_.add([this, slug = mod.slug, stars, json, url = site_ + "/api/v1/mods/" + kGame + "/" + mod.slug + "/rating"](http::Client& client, const Worker::Stop& stop) -> Worker::Done {
        struct Answer {
            std::string error;
            Mod rating;
        };
        auto a = std::make_shared<Answer>();
        std::string text;
        const http::Response r = http::post_json(client, url, json, kPageLimit, text, stop);
        try {
            if (r.ok()) (void)parse_rating(text, a->rating);
            else if (r.status == 429) a->error = plain_text(gt3r::json::Value::parse(r.body)["error"].string().substr(0, 200)) + ".";
            else if (r.status == 404) a->error = "This mod is no longer on the site.";
            else a->error = trouble(r);
        } catch (const std::exception&) {
            a->error = r.ok() ? "The site's answer could not be read." : "The site is busy. Try again in a moment.";
        }
        return [this, slug, stars, a] {
            Vote& done = voting_[slug];
            done.sending = false, done.sent = a->error.empty(), done.error = a->error;
            if (!done.sent) return void((done.stars = 0, LOG_WARN("Mod store: %s: the rating: %s", slug.c_str(), a->error.c_str())));
            if (stars) votes().given[slug] = stars;
            else votes().given.erase(slug);
            if (!keep_votes()) LOG_WARN("Mod store: the vote for %s will not be remembered", slug.c_str());
            if (const auto it = places_.find(slug); it != places_.end()) {
                Mod& m = mods_[size_t(it->second)];
                m.votes = a->rating.votes, m.rating = a->rating.rating, m.score = a->rating.score;
            }
        };
    });
}

// ---- pictures

Store::PictureState Store::picture(const PictureKey& key, Picture& out) {
    const u64 now = SDL_GetTicks();
    if (const auto it = shelf_.find(key); it != shelf_.end()) {
        Shelf& s = it->second;
        if (s.loading) return PictureState::Loading;
        if (!s.missing) {
            out = std::move(s.picture);
            shelf_.erase(it);
            return PictureState::Ready;
        }
        if (s.kept || now - s.at < kPictureRetryMs) return PictureState::Missing;
        shelf_.erase(it);
    }
    if (fetching_ >= 4) return PictureState::Loading; // (asked again next frame, if still wanted)
    // What was fetched and scrolled away before it was taken goes, and what was missing long ago.
    if (shelf_.size() > 400)
        std::erase_if(shelf_, [](const auto& e) { return !e.second.loading; });
    for (auto it = shelf_.begin(); it != shelf_.end();)
        if (!it->second.loading && !it->second.missing && now - it->second.at > 2000) it = shelf_.erase(it);
        else ++it;
    shelf_[key], ++fetching_;
    const std::string url = site_ + "/api/v1/versions/" + std::to_string(key.version) + (key.number ? "/screenshot?picture=" + std::to_string(key.number) : "/thumbnail");
    pictures_.add([this, key, url](http::Client& client, const Worker::Stop& stop) -> Worker::Done {
        auto got = std::make_shared<Shelf>();
        got->loading = false, got->missing = true;
        std::string file;
        const http::Response r = http::get_text(client, url, kPictureLimit, file, stop);
        if (r.ok()) {
            try {
                got->picture = open_picture(ByteSpan(reinterpret_cast<const u8*>(file.data()), file.size()), key.number ? kPictureSide : kCardSide);
                got->missing = false;
            } catch (const std::exception& e) {
                LOG_INFO("Mod store: picture %d of version %lld: %s", key.number, (long long)key.version, e.what());
                got->kept = true;
            }
        } else got->kept = r.status == 404;
        return [this, key, got] {
            --fetching_;
            got->at = SDL_GetTicks();
            shelf_[key] = std::move(*got);
        };
    });
    return PictureState::Loading;
}

// ---- installing

Job* Store::find_job(const std::string& slug) {
    for (Job& j : jobs_)
        if (j.mod.slug == slug) return &j;
    return nullptr;
}
const Job* Store::job(const std::string& slug) const { return const_cast<Store*>(this)->find_job(slug); }

bool Store::busy() const {
    return std::any_of(jobs_.begin(), jobs_.end(), [](const Job& j) { return !j.ended(); });
}

void Store::install(const Mod& mod, std::vector<std::string> before) {
    if (Job* j = find_job(mod.slug)) {
        if (!j->ended()) return;
        forget(mod.slug);
    }
    Job j;
    j.mod = mod, j.before = std::move(before), j.progress = std::make_shared<Job::Progress>();
    j.progress->total = mod.size;
    jobs_.push_back(std::move(j));
}

void Store::forget(const std::string& slug) {
    std::erase_if(jobs_, [&](const Job& j) { return j.mod.slug == slug && j.ended(); });
}

void Store::cancel(const std::string& slug) {
    Job* j = find_job(slug);
    if (!j || j->ended()) return;
    j->progress->cancel = true;
    if (j->stage == Job::Stage::Waiting || j->stage == Job::Stage::Asking || j->stage == Job::Stage::Ready) j->stage = Job::Stage::Cancelled, pending_.erase(slug);
}

void Store::answer(const std::string& slug, bool replace) {
    Job* j = find_job(slug);
    if (!j || j->stage != Job::Stage::Asking) return;
    if (replace) j->stage = Job::Stage::Ready;
    else cancel(slug);
}

namespace {

struct Fetch {
    std::string error;
    bool cancelled = false;
};

// One of the site's files onto the disk: whole and with the checksum the list gave, or not at all. A connection that breaks is taken
// up again where it broke.
Fetch fetch(http::Client& client, const std::string& url, const std::string& path, const Mod& mod, Job::Progress& progress, const std::function<bool()>& stop) {
    Fetch out;
    SDL_IOStream* io = nullptr;
    gt3r::Sha256 sum;
    u64 at = 0;
    bool written = true, longer = false;
    const auto restart = [&] {
        if (io) SDL_CloseIO(io);
        io = SDL_IOFromFile(path.c_str(), "wb");
        sum = gt3r::Sha256(), at = 0, progress.done = 0;
        return io != nullptr;
    };
    if (!restart()) return out.error = std::string("The download cannot be written: ") + SDL_GetError(), out;
    int tries = 0, waits = 0;
    while (out.error.empty() && !out.cancelled) {
        const u64 from = at;
        http::Request r;
        r.url = url, r.from = from, r.limit = mod.size - from + 1, r.stop = stop;
        r.begins = [&](int status, s64) {
            if (status == 200 && at) written = restart(), r.limit = mod.size + 1;
        };
        r.sink = [&](ByteSpan b) {
            if (!written) return false;
            if (at + b.size() > mod.size) return longer = true, false;
            if (SDL_WriteIO(io, b.data(), b.size()) != b.size()) return written = false, false;
            sum.update(b);
            at += b.size(), progress.done = at;
            return true;
        };
        const http::Response a = client.ask(r);
        if (stop()) out.cancelled = true;
        else if (!written) out.error = "The download cannot be written. Is the storage full?";
        else if (longer) out.error = "The site's file is not the one its list names. Look at the list again.";
        else if (a.ok() && at == mod.size) break;
        else if (a.status == 429 && ++waits <= 8) out.cancelled = !pause(5000, stop);
        else if (a.status == 429) out.error = "The site gives one download at a time to a connection, and another is running. Try again when it is done.";
        else if (a.status == 404 || a.status == 410) out.error = "This version is no longer on the site. Look at the list again.";
        else if (a.status && a.status < 500 && a.status != 200 && a.status != 206) out.error = trouble(a);
        else {
            if (at > from + (1u << 20)) tries = 0; // (it got on)
            if (++tries > 4) out.error = a.ok() ? "The download ended early." : trouble(a);
            else out.cancelled = !pause(500 << tries, stop);
        }
    }
    if (!SDL_CloseIO(io) && out.error.empty()) out.error = "The download cannot be written. Is the storage full?";
    if (!out.error.empty() || out.cancelled) return out;
    const auto digest = sum.finish();
    std::string hex;
    for (const u8 b : digest) hex += "0123456789abcdef"[b >> 4], hex += "0123456789abcdef"[b & 15];
    if (hex != mod.sha256) out.error = "The download arrived damaged (its checksum is not the site's).";
    return out;
}

// What a folder of the mods folder says of where it came from.
std::optional<Record> record_of(const std::string& dir) {
    const std::optional<std::string> text = host::read_text(dir + "/" + kRecordFile);
    return text ? read_record(*text) : std::nullopt;
}

} // namespace

void Store::download(Job& j) {
    j.stage = Job::Stage::Downloading;
    LOG_INFO("Mod store: downloading %s %s (%s)", j.mod.slug.c_str(), j.mod.version.c_str(), size_text(j.mod.size).c_str());
    struct Answer {
        std::string error;
        bool cancelled = false;
        std::vector<std::string> replaces;
        std::shared_ptr<Pending> pending = std::make_shared<Pending>();
    };
    files_.add([this, mod = j.mod, before = j.before, progress = j.progress, dir = data_dir_ + "mods-download", mods_dir = mods_dir_,
                url = site_ + "/api/v1/versions/" + std::to_string(j.mod.id) + "/download"](http::Client& client, const Worker::Stop& quit) -> Worker::Done {
        auto a = std::make_shared<Answer>();
        const auto stop = [&] { return quit() || progress->cancel; };
        const auto work = [&] {
            if (!host::make_dirs(dir)) return void(a->error = "The folder for downloads cannot be made: " + dir);
            // Room for the file, and for what is in it (mods hardly shrink in a .zip).
            std::error_code ec;
            if (const std::filesystem::space_info space = std::filesystem::space(fs_path(dir), ec); !ec && space.available < mod.size * 2 + kSpare)
                return void(a->error = "Not enough free space: this mod needs about " + size_text(mod.size * 2 + kSpare) + ", " + size_text(space.available) + " is free.");
            Pending& p = *a->pending;
            p.file = dir + "/" + mod.slug + ".zip"; // (a mod at the archive's top takes its folder's name from it)
            const Fetch f = fetch(client, url, p.file, mod, *progress, stop);
            if (a->cancelled = f.cancelled; f.cancelled || !f.error.empty()) return void(a->error = f.error);
            progress->checking = true;
            std::string error;
            p.zip = gt3r::ZipArchive::open(p.file, &error);
            if (p.zip) p.plan = gt3r::plan_mod_install(*p.zip, mod.slug + ".zip", mods_dir, &error);
            if (!p.plan) return void(a->error = "This one cannot be installed by the game: " + error + ". Its web page may say how it is used.");
            for (const gt3r::ArchiveMod& m : p.plan->mods) {
                if (!m.replaces || std::find(before.begin(), before.end(), m.id) != before.end()) continue; // (known as this mod)
                const std::optional<Record> r = record_of(mods_dir + "/" + m.id);
                if (r && r->slug == mod.slug && r->own_version == m.installed_version) continue;
                a->replaces.push_back((m.installed_name.empty() ? m.id : plain_text(m.installed_name)) + (m.installed_version.empty() ? "" : " " + plain_text(m.installed_version)));
            }
        };
        try {
            work();
        } catch (const std::exception& e) {
            a->error = std::string("The download failed: ") + e.what();
        }
        a->cancelled = a->cancelled || progress->cancel;
        if (a->cancelled || !a->error.empty()) a->pending.reset(); // (the file goes, on this thread)
        return [this, slug = mod.slug, a] {
            Job* job = find_job(slug);
            if (!job) return;
            if (a->cancelled || job->progress->cancel) job->stage = Job::Stage::Cancelled;
            else if (!a->error.empty()) job->stage = Job::Stage::Failed, job->error = a->error;
            else {
                pending_[slug] = a->pending;
                job->replaces = a->replaces;
                job->stage = a->replaces.empty() ? Job::Stage::Ready : Job::Stage::Asking;
            }
            if (job->stage == Job::Stage::Failed) LOG_WARN("Mod store: %s: %s", slug.c_str(), a->error.c_str());
        };
    });
}

void Store::unpack(Job& j) {
    const auto it = pending_.find(j.mod.slug);
    if (it == pending_.end()) return void((j.stage = Job::Stage::Failed, j.error = "The download is gone."));
    j.stage = Job::Stage::Unpacking;
    j.progress->unpack.total = it->second->plan->bytes;
    j.progress->unpacking = true;
    std::shared_ptr<Pending> pending = std::move(it->second);
    pending_.erase(it);
    struct Answer {
        std::string error;
        std::vector<std::string> folders;
    };
    files_.add([this, pending = std::move(pending), mod = j.mod, before = j.before, progress = j.progress, mods_dir = mods_dir_,
                staging = mods_dir_ + "-store-staging"](http::Client&, const Worker::Stop&) mutable -> Worker::Done {
        auto a = std::make_shared<Answer>();
        std::string error;
        if (gt3r::install_mod_archive(*pending->zip, *pending->plan, mods_dir, staging, &progress->unpack, &error)) {
            for (const gt3r::ArchiveMod& m : pending->plan->mods) {
                a->folders.push_back(m.id);
                const std::string text = write_record({mod.id, mod.slug, mod.name, mod.version, mod.sha256, m.version});
                if (!host::write_text(mods_dir + "/" + m.id + "/" + kRecordFile, text)) LOG_WARN("Mod store: %s will not be known for its updates", m.id.c_str());
            }
            // Folders of the version before that the new one has under another name: else both would be in the game.
            for (const std::string& id : before) {
                if (std::find(a->folders.begin(), a->folders.end(), id) != a->folders.end()) continue;
                const std::optional<Record> r = record_of(mods_dir + "/" + id);
                // (one installed by hand: only with cars, which the game would have twice; another mod may use the same wheels)
                const bool ours = r ? r->slug == mod.slug : host::is_dir(mods_dir + "/" + id + "/cars");
                if (ours && !gt3r::remove_mod_folder(mods_dir, id, &error)) LOG_WARN("Mod store: %s", error.c_str());
            }
        } else a->error = error.empty() ? "unknown trouble" : error;
        pending.reset();
        return [this, slug = mod.slug, a] {
            installed_ = installed_ || !a->folders.empty();
            Job* job = find_job(slug);
            if (!job) return;
            if (a->error.empty()) job->stage = Job::Stage::Installed, job->folders = a->folders;
            else if (job->progress->cancel) job->stage = Job::Stage::Cancelled;
            else job->stage = Job::Stage::Failed, job->error = "Not installed: " + a->error;
        };
    });
}

} // namespace gt4r::store
