#include <pch/pch.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <core/features/changer/random_rules.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/loadout.hpp>
#include <random>

namespace features::changer::random_loadout {
namespace {
struct preferences {
    int team{}, rarity{}, wear{}, theme{}, stickers{};
    bool weapons{}, knives{}, gloves{}, agents{}, music{}, medals{}, graffiti{}, charms{};
    std::string tag;
    bool operator==(const preferences&) const = default;
};
struct job { std::int16_t def{}; settings::changer::applied_skin skin{}; int team{}; std::optional<equipment::entry> extra; };
std::mutex mutex;
std::optional<preferences> pending;
std::vector<job> jobs;
std::size_t next{}, total{}, skipped{};
bool awaiting{}, running{}, round_request{};
// Reuse a bounded shuffled wardrobe in round mode. Each outfit keeps its item
// fingerprints, so native Add item deduplicates instead of accumulating clones.
std::optional<preferences> wardrobe_preferences;
std::vector<std::int16_t> wardrobe_slots;
std::vector<std::vector<job>> wardrobe;
std::size_t wardrobe_last{}, wardrobe_skipped{};
std::string message;
std::chrono::steady_clock::time_point started{};
std::mt19937 rng{static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count())};
std::size_t pick(std::size_t n) { return std::uniform_int_distribution<std::size_t>(0,n-1)(rng); }
preferences read_preferences() {
    const auto& p = settings::g_changer.random_loadout;
    return {std::clamp(p.team.value,0,2), std::clamp(p.rarity.value,0,6), std::clamp(p.wear.value,0,5),
        std::clamp(p.theme.value,0,2), std::clamp(p.stickers.value,0,5), p.weapons.value, p.knives.value,
        p.gloves.value, p.agents.value, p.music.value, p.medals.value, p.graffiti.value, p.charms.value, p.tag.value.substr(0,64)};
}
void build(const preferences& p, const loadout::snapshot& current) {
    auto& econ = g_econ_item_system;
    using category = econ_item_system::item_category;
    auto skins_for = [&](std::int16_t def, bool weapon) {
        std::vector<const econ_item_system::paint_kit*> out;
        for (const auto& entry : econ.skins()) {
            if (entry.def_index != def || entry.paint_kit_id <= 0) continue;
            const auto* kit = econ.find_paint_kit(entry.paint_kit_id);
            if (!kit || !wear_range(kit->wear_min,kit->wear_max,p.wear)) continue;
            // UI index 0 means Any; combined_rarity uses the zero-based color
            // table: Consumer=0 ... Covert=5. Knives/gloves bypass this weapon filter.
            if (weapon && p.rarity && econ.combined_rarity(def,kit->id) != p.rarity-1) continue;
            if (!name_matches(kit->name + " " + kit->name_token + " " + kit->localized_name,p.theme,p.tag)) continue;
            if (std::find(out.begin(),out.end(),kit) == out.end()) out.push_back(kit);
        }
        return out;
    };
    auto append = [&](const econ_item_system::item_def* def, int team) {
        if (!def || (def->team() && def->team() != team)) { ++skipped; return; }
        job work; work.def = def->def_index; work.team = team;
        if (def->category != category::agent) {
            const auto kits = skins_for(work.def,def->category == category::gun);
            if (kits.empty()) { ++skipped; return; }
            const auto* kit = kits[pick(kits.size())];
            const auto limits = *wear_range(kit->wear_min,kit->wear_max,p.wear);
            work.skin.paint_kit_id = kit->id;
            work.skin.wear = std::uniform_real_distribution<float>(limits.first,limits.second)(rng);
            work.skin.seed = static_cast<int>(pick(1001));
            if (def->category == category::gun && def->def_index != 49) {
                const auto& stickers = econ.sticker_kits();
                for (int slot=0; slot<p.stickers && !stickers.empty(); ++slot) {
                    auto& sticker = work.skin.stickers[slot];
                    sticker.kit = stickers[pick(stickers.size())].id; sticker.enabled = true;
                }
                if (p.charms && !econ.keychains().empty()) {
                    work.skin.keychain.enabled = true;
                    work.skin.keychain.id = econ.keychains()[pick(econ.keychains().size())].id;
                    work.skin.keychain.seed = static_cast<int>(pick(100001));
                }
            }
        }
        jobs.push_back(std::move(work));
    };
    for (int team : {3,2}) {
        if ((p.team == 1 && team != 3) || (p.team == 2 && team != 2)) continue;
        if (p.weapons) {
            std::unordered_set<std::int16_t> seen;
            for (std::size_t i=0;i<19;++i) {
                if (i>=15 && i!=18) continue; // agents / gloves / knife have separate pools
                const auto def = current.for_team(team)[i].def;
                if (def && seen.insert(def).second) append(econ.find_def(def),team);
            }
        }
        auto choose = [&](const auto& pool, bool enabled) {
            if (!enabled) return;
            std::vector<const econ_item_system::item_def*> candidates;
            for (const auto* def : pool) {
                // The catalog already validates these definitions. Base images are
                // optional (notably for gloves); finish compatibility determines eligibility.
                if (!def || (def->team() && def->team()!=team)) continue;
                if (def->category != category::agent && skins_for(def->def_index,false).empty()) continue;
                candidates.push_back(def);
            }
            if (candidates.empty()) { ++skipped; return; }
            append(candidates[pick(candidates.size())],team);
        };
        choose(econ.knives(),p.knives); choose(econ.gloves(),p.gloves); choose(econ.agents(),p.agents);
    }
    // These inventory slots are shared by both teams: add each only once.
    for (auto type : {equipment::category::music,equipment::category::medal,equipment::category::graffiti}) {
        if (!(type==equipment::category::music ? p.music : type==equipment::category::medal ? p.medals : p.graffiti)) continue;
        std::vector<const equipment::entry*> candidates;
        for (const auto& item : econ.equipment_items()) if (item.type==type) candidates.push_back(&item);
        if (candidates.empty()) { ++skipped; continue; }
        job work; work.extra = *candidates[pick(candidates.size())]; jobs.push_back(std::move(work));
    }
}
}
void request() {
    std::lock_guard lock(mutex);
    if (running) return;
    round_request=false; pending = read_preferences(); jobs.clear(); next=total=skipped=0; awaiting=false; running=true;
    started = std::chrono::steady_clock::now(); message = "Loading loadout..."; loadout::touch();
}
bool equip_both(std::int16_t def, const settings::changer::applied_skin& skin) {
    const auto* item = g_econ_item_system.find_def(def);
    if (!item || item->team() || item->category == econ_item_system::item_category::other || def == 49) return false;
    std::lock_guard lock(mutex);
    if (running) return false;
    round_request=false; pending.reset(); jobs = {{def,skin,3,{}},{def,skin,2,{}}};
    next=skipped=0; total=2; awaiting=false; running=true;
    started=std::chrono::steady_clock::now(); message="Adding to both teams...";
    return true;
}
void on_round_start() {
    if (!settings::g_changer.random_loadout.per_round.value) return;
    std::lock_guard lock(mutex);
    if (running) return;
    round_request=true; pending=read_preferences(); jobs.clear(); next=total=skipped=0;
    awaiting=false; running=true; started=std::chrono::steady_clock::now();
    message="Loading loadout..."; loadout::touch();
}
void cancel() { std::lock_guard lock(mutex); pending.reset(); jobs.clear(); running=false; awaiting=false; message.clear(); }
bool active() { std::lock_guard lock(mutex); return running; }
std::string status() { std::lock_guard lock(mutex); return message; }
void tick() {
    std::lock_guard lock(mutex);
    if (!running) return;
    if (std::chrono::steady_clock::now()-started > std::chrono::seconds(30)) {
        message="Loadout timed out. Try again."; pending.reset(); jobs.clear(); running=false; return;
    }
    if (pending) {
        loadout::touch();
        const auto current = loadout::get();
        if (!current.valid) return;
        if (round_request) {
            std::vector<std::int16_t> slots;
            for(int team : {3,2}) {
                if ((pending->team==1 && team!=3) || (pending->team==2 && team!=2)) continue;
                if (pending->weapons) for(std::size_t i=0;i<19;++i)
                    if(i<15 || i==18) slots.push_back(current.for_team(team)[i].def);
            }
            if (!wardrobe_preferences || *wardrobe_preferences != *pending || wardrobe_slots != slots) {
                wardrobe.clear(); wardrobe_preferences=*pending; wardrobe_slots=std::move(slots);
            }
            if (wardrobe.size()<8) {
                build(*pending,current);
                if (!jobs.empty()) { wardrobe_last=wardrobe.size(); wardrobe.push_back(jobs); wardrobe_skipped=skipped; }
            } else {
                const auto index=(wardrobe_last+1+pick(wardrobe.size()-1))%wardrobe.size();
                jobs=wardrobe[index]; wardrobe_last=index; skipped=wardrobe_skipped;
            }
        } else build(*pending,current);
        pending.reset(); total=jobs.size();
        if (!total) { message="No items match these filters."; running=false; return; }
    }
    if (!equipment::idle()) return;
    if (awaiting) {
        awaiting=false;
        if (equipment::failed()) { message=equipment::status(); jobs.clear(); running=false; return; }
    }
    if (next == jobs.size()) {
        message=skipped ? std::to_string(skipped)+" slots kept (no match)." : "";
        jobs.clear(); running=false; return;
    }
    const auto& work = jobs[next];
    const bool accepted = work.extra ? equipment::request(*work.extra) : equipment::request_skin(work.def,work.skin,work.team);
    if (!accepted) { message="Could not add item. Try again."; jobs.clear(); running=false; return; }
    ++next; awaiting=true; message="Adding " + std::to_string(next) + "/" + std::to_string(total);
}
}
