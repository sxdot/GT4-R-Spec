#include "gt4r/app/mod_store.h"

#include "gt4r/app/app.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/db/specdb.h"
#include "gt4r/save/host_files.h"

#include "base/config.h"
#include "base/log.h"
#include "vfs/vfs.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>

namespace gt4r {

// (a car or course fetched for a race online: the races keep those up to date)
static bool of_a_race(const std::string& folder) { return folder.starts_with("dl-"); }

ModStore& mod_store() {
    static ModStore m;
    return m;
}

bool ModStore::checks(App& app) { return gt3r::to_lower(app.config().get("store", "update_check").value_or("on")) != "off"; }
void ModStore::set_checks(App& app, bool on) {
    app.config().set("store", "update_check", on ? "on" : "off");
    app.save_config();
}

store::Store& ModStore::store(App& app) {
    if (!store_) store_ = std::make_unique<store::Store>(app.data_dir(), app.mods_dir());
    return *store_;
}

void ModStore::startup(App& app, bool network) {
    if (!network || !checks(app) || !app.vfs()) return;
    const auto& mods = app.vfs()->mods();
    if (std::any_of(mods.begin(), mods.end(), [](const gt3r::ModInfo& m) { return !of_a_race(m.id); })) store(app).open_saved(true);
}

void ModStore::poll(App& app) {
    const bool may = std::exchange(may_install_, false);
    if (!store_) return;
    if (may)
        for (const store::Job& j : store_->jobs())
            if (j.stage == store::Job::Stage::Ready) app.course_ahead().forget(); // (it may be reading the mod that is replaced)
    store_->poll(may);
    if (store_->take_installed() && app.vfs()) app.rescan_mods();
    match(app);
}

void ModStore::shutdown() { matcher_.reset(), store_.reset(); }

void ModStore::match(App& app) {
    if (matcher_) matcher_->poll();
    if (matching_ || !app.vfs() || store_->list() != store::Store::List::Ready) return;
    if (matched_vfs_ == app.vfs() && matched_generation_ == app.mods_generation() && matched_list_ == store_->list_serial()) return;
    matched_vfs_ = app.vfs(), matched_generation_ = app.mods_generation(), matched_list_ = store_->list_serial();
    std::vector<store::LocalFolder> folders;
    for (const gt3r::ModInfo& m : app.vfs()->mods()) {
        if (of_a_race(m.id)) continue;
        const std::optional<std::string> t = host::read_text(m.root + "/" + store::kRecordFile);
        const std::optional<store::Record> r = t ? store::read_record(*t) : std::nullopt;
        if (!r || r->own_version != m.version) folders.push_back({m.id, m.root, "", "", "", {}});
    }
    if (folders.empty()) return;
    if (!matcher_) matcher_ = std::make_unique<store::Worker>(1);
    matching_ = true;
    matcher_->add([this, folders = std::move(folders), mods = store_->mods(), file = app.data_dir() + "mod-store-known.json"](http::Client&, const store::Worker::Stop& stop) mutable -> store::Worker::Done {
        auto found = std::make_shared<std::map<std::string, store::Match>>();
        const u64 from = SDL_GetTicks();
        try {
            for (store::LocalFolder& f : folders) {
                if (stop()) return {};
                store::look(f);
            }
            const std::string before = host::read_text(file).value_or("");
            store::KnownFolders known = store::read_known(before);
            *found = store::match_folders(mods, folders, known);
            if (const std::string after = store::write_known(known); after != before && !known.empty()) host::write_safely(file, {reinterpret_cast<const u8*>(after.data()), after.size()});
        } catch (const std::exception& e) {
            LOG_WARN("Mod store: the mods installed by hand cannot be compared: %s", e.what());
        }
        LOG_INFO("Mod store: %zu of %zu folders installed by hand are on the site (%d ms)", found->size(), folders.size(), int(SDL_GetTicks() - from));
        return [this, found] { matching_ = false, matches_ = std::move(*found), vfs_ = nullptr; };
    });
}

const std::vector<store::Installed>& ModStore::installed(App& app) {
    if (!app.vfs()) return installed_.clear(), vfs_ = nullptr, installed_;
    if (vfs_ == app.vfs() && generation_ == app.mods_generation()) return installed_;
    vfs_ = app.vfs(), generation_ = app.mods_generation(), updates_list_ = -1;
    std::vector<store::Folder> folders;
    for (const gt3r::ModInfo& m : app.vfs()->mods()) {
        store::Folder f{m.id, m.name, m.version, m.author, std::nullopt, {}};
        if (const std::optional<std::string> t = host::read_text(m.root + "/" + store::kRecordFile)) f.record = store::read_record(*t);
        if (const auto at = matches_.find(m.id); at != matches_.end() && (!f.record || f.record->own_version != m.version)) {
            using Fit = store::Match::Fit;
            using Link = store::Folder::Link;
            f.record = at->second.record, f.record->own_version = m.version;
            f.link = at->second.fit == Fit::Same ? Link::Same : at->second.fit == Fit::Older ? Link::Older : Link::Unsure;
        }
        folders.push_back(std::move(f));
    }
    return installed_ = store::installed_mods(folders);
}

bool ModStore::online_known(App& app) const {
    return store_ && store_->list() == store::Store::List::Ready && !matching_ && matched_vfs_ == app.vfs() && matched_generation_ == app.mods_generation() &&
           matched_list_ == store_->list_serial();
}

void ModStore::look_online(App& app, u32 lobby) {
    store::Store& s = store(app);
    using List = store::Store::List;
    if (!s.loading()) {
        const u64 now = SDL_GetTicks();
        if (s.list() != List::Ready && !online_.opened) online_.opened = true, s.open_saved(false);
        else if (!s.fresh() && (!online_.asked || online_.lobby != lobby || s.list() != List::Ready) && now >= online_.next)
            online_.asked = true, online_.lobby = lobby, online_.next = now + 60'000, s.refresh();
    }
    const bool known = online_known(app);
    if (s.list() != List::Ready) {
        if (online_.list != -1) online_ = {{}, {}, -1, online_.key + 1, 0, false, online_.opened, online_.asked, online_.lobby, online_.next};
        return;
    }
    if (online_.list == s.list_serial() && online_.generation == app.mods_generation() && online_.known == known) return;
    online_.list = s.list_serial(), online_.generation = app.mods_generation(), online_.known = known, ++online_.key;
    online_.site.clear(), online_.ours.clear();
    for (const store::Mod& m : s.mods())
        for (const store::ModFolder& f : m.folders) online_.site.insert(f.cars.begin(), f.cars.end());
    std::set<std::string> folders;
    for (const store::Installed& i : installed(app))
        if (i.record && s.find(i.record->slug)) folders.insert(i.folders.begin(), i.folders.end());
    if (db::SpecDb* sdb = app.db())
        for (const std::string& name : sdb->mod_cars().labels()) {
            const db::ModCarDef* d = sdb->mod_cars().def(name);
            const std::string label = gt3r::to_lower(name);
            // (one fetched for a race was another player's, who answered for it)
            if (d && online_.site.count(label) && (folders.count(d->mod) || of_a_race(d->mod))) online_.ours.insert(label);
        }
}

std::string ModStore::online_problem(App& app, const std::string& label, bool ours, u32 lobby) {
    look_online(app, lobby);
    const store::Store& s = *store_;
    if (s.list() != store::Store::List::Ready)
        return s.loading() ? "a mod car: the mod store's list is being looked at" : "a mod car: the mod store cannot be reached";
    const std::string l = gt3r::to_lower(label);
    if (!online_.site.count(l)) return "a mod car that is not in the mod store";
    if (!ours || online_.ours.count(l)) return {};
    return online_.known ? "a mod car that is not the mod store's" : "a mod car: being compared with the mod store's";
}

int ModStore::online_key(App& app, u32 lobby) {
    if (online_.opened) look_online(app, lobby); // (not before a mod car was asked about)
    return online_.key;
}

const store::Installed* ModStore::installed(App& app, const std::string& slug) {
    for (const store::Installed& i : installed(app))
        if (i.record && i.record->slug == slug) return &i;
    return nullptr;
}

const store::Mod* ModStore::update(App& app, const store::Installed& mod) {
    const store::Mod* site = mod.record ? store(app).find(mod.record->slug) : nullptr;
    return site && !(mod.unsure && mod.record->id) && store::is_update(*site, *mod.record) ? site : nullptr;
}

int ModStore::updates(App& app) {
    if (!store_) return 0;
    const std::vector<store::Installed>& in = installed(app);
    if (updates_list_ != store_->list_serial()) {
        updates_list_ = store_->list_serial();
        updates_ = int(std::count_if(in.begin(), in.end(), [&](const store::Installed& i) { return update(app, i) != nullptr; }));
    }
    return updates_;
}

std::string ModStore::note(App& app) {
    if (!store_) return {};
    for (const store::Job& j : store_->jobs()) {
        if (j.stage == store::Job::Stage::Asking) return "A question";
        if (j.stage == store::Job::Stage::Downloading && j.total()) return "Downloading " + std::to_string(j.done() * 100 / j.total()) + "%";
        if (!j.ended() && j.stage != store::Job::Stage::Waiting) return "Installing";
    }
    const int n = updates(app);
    return !n ? std::string() : std::to_string(n) + (n == 1 ? " update" : " updates");
}

} // namespace gt4r
