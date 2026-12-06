#include <pch/pch.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/inventory_item.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/features/changer/loadout.hpp>
#include <core/features/changer/inventory_binding.hpp>
#include <core/features/changer/refresh_state.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/memory/memory.hpp>
#include <intrin.h>

// ─── inventario local do changer ────────────────────────────────────────────
// Quem decide o que o jogador ve e settings::g_changer.skins (guns/knives/
// gloves carimbam a arma viva a partir dele). Os itens locais no SOC existem
// pro inventario do jogo mostrar e trocar as skins. Tres regras:
//  1. So um equip FEITO PELO USUARIO no inventario do jogo mexe nos overrides.
//     Antes isso era deduzido diffando o snapshot do Panorama, e qualquer
//     oscilacao (GC reenviando o inventario, a varredura de validacao do jogo
//     devolvendo o slot pro default) apagava a skin do menu: "skin some do nada".
//     Agora vem do proprio equip nativo (detour), separando a varredura interna.
//  2. O GC recarregando o inventario apaga os nossos itens do cache. A colecao
//     (salva DENTRO da config: settings::g_changer.inventory_items) e os
//     overrides recriam tudo e reequipam nos slots em que estavam.
//  3. Item adicionado pelo usuario ganha o selo "New" do inventario.
namespace features::changer::equipment {
namespace {
using category = econ_item_system::item_category;
using clock = std::chrono::steady_clock;
using skin_type = settings::changer::applied_skin;

struct local_entry { std::int16_t def{}; skin_type skin{}; std::string key; };
std::mutex local_mutex;
std::unordered_map<std::uint64_t, local_entry> local_skins;
// ids que ja adicionamos; reset_skin_registry NAO limpa (ver is_local_item)
std::unordered_set<std::uint64_t> local_ids;
hooking::jmp unlock_hook;
std::uintptr_t unlock_caller{};
bool unlock_attempted{};

// ── equip nativo (CCSInventoryManager vfunc 69: this, team, slot, item id) ──
hooking::jmp equip_hook;
struct equip_event {
    int team{}, slot{};
    std::uint64_t id{};
    bool sweep{};
    std::uintptr_t caller{};
};
std::vector<equip_event> equip_events; // local_mutex

// ── colecao persistida ───────────────────────────────────────────────────────
struct owned_item {
    std::int16_t def{};
    skin_type skin{};
    std::string key;
    std::array<int, 2> slot{ -1, -1 }; // ultimo slot nativo equipado (CT, T); -1 = nao
    std::uint64_t used{};
};
constexpr std::size_t k_owned_limit{ 300 };
std::vector<owned_item> owned; // local_mutex
std::uint64_t owned_clock{};
bool owned_loaded{}, owned_dirty{};
clock::time_point owned_save_due{};

std::uint32_t restored_generation{};
clock::time_point restore_wait_since{};
// Overrides que o equip_pass ja viu: config carregada depois da restauracao
// (ou trocada no meio do jogo) muda isto e os itens daquele slot sao equipados.
std::string override_signature;
clock::time_point next_override_check{};

// ── contrato de troca local ──────────────────────────────────────────────────
// InventoryAPI.CraftIngredients (binding resolvida pelo nome) manda a lista de
// ingredientes (CUtlVector<uint64> no objeto do InventoryAPI) pro GC, que nao
// conhece item local. Com item do changer na lista o pedido fica aqui.
hooking::jmp craft_hook;
std::ptrdiff_t craft_list_offset{};
std::vector<std::uint64_t> craft_request;          // local_mutex
std::optional<local_item> craft_result;            // esperando o equipment ficar livre
bool craft_reveal{};                               // local_mutex
std::vector<std::string> panorama_scripts;         // local_mutex

int team_index(int team) { return team == 2 ? 1 : 0; }

__declspec(noinline) bool __fastcall allow_loadout(void* session) {
    // Limit the override to the inventory manager's match-lock check. Other
    // consumers of the session-mode predicate retain the original result.
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == unlock_caller) return true;
    return unlock_hook.call<bool>(session);
}

// Os dois lacos internos que revalidam o loadout (time 0..3 x slot 0..57:
// manager vfunc 3 = client+0x83b980 e +0x8431a0 no build 10-14) reequipam o
// default onde sub_83d1d0 reprova o item: "expiration date" vencida ou pet sem
// racao. Voltam do equip num `inc r16; cmp r16, 3Ah`; o LoadoutAPI.EquipItemInSlot
// (UI, client+0xf91bb0) nao. Skin do changer nao tem expiracao: nunca cai nisso.
bool is_loadout_sweep(std::uintptr_t caller) {
    const auto bytes = memory::safe_read<std::array<std::uint8_t, 12>>(caller);
    if (!bytes) return false;
    for (std::size_t i = 0; i + 2 < bytes->size(); ++i)
        if ((*bytes)[i] == 0x83 && ((*bytes)[i + 1] & 0xf8) == 0xf8 && (*bytes)[i + 2] == 0x3a) return true;
    return false;
}

__declspec(noinline) bool __fastcall equip_detour(std::uintptr_t manager, std::uint32_t team, std::uint32_t slot, std::uint64_t id) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool equipped = equip_hook.call<bool>(manager, team, slot, id);
    // Qualquer equip (nosso, do usuario ou da varredura) regenera o material das armas.
    if (equipped) note_loadout_change();
    if (equipped && !equipping_locally()) {
        const bool sweep = is_loadout_sweep(caller);
        std::lock_guard lock(local_mutex);
        if (equip_events.size() < 512)
            equip_events.push_back({ static_cast<int>(team & 0xffff), static_cast<int>(slot & 0xffff), id, sweep, caller });
    }
    return equipped;
}

// ── persistencia: dentro da config (settings::g_changer.inventory_items) ───────
// Nada vai pro disco sozinho: a colecao so sobrevive a reinjecao se o usuario
// salvar a config, e carregar outra config troca a colecao.
std::uint32_t loads_seen{};
bool force_restore{};

nlohmann::json encode_skin(std::int16_t def, const skin_type& skin) {
    settings::changer::skin_map_field::map_type one{ { def, skin } };
    auto encoded = settings::changer::skin_map_field::encode(one);
    const auto it = encoded.find(std::to_string(def));
    return it != encoded.end() ? *it : nlohmann::json::object();
}

// Escreve a colecao no campo da config. Config carregada entre o ultimo
// load_owned e agora vence: nao sobrescreve (o proximo tick le a nova).
void publish_owned() {
    auto items = nlohmann::json::array();
    {
        std::lock_guard lock(local_mutex);
        for (const auto& o : owned)
            items.push_back({ { "d", o.def }, { "s", encode_skin(o.def, o.skin) },
                { "ct", o.slot[0] }, { "t", o.slot[1] }, { "u", o.used } });
        owned_dirty = false;
    }
    auto& field = settings::g_changer.inventory_items;
    std::lock_guard lock(field.mutex);
    if (field.loads != loads_seen) return;
    field.data = std::move(items);
}

void mark_owned_dirty() {
    owned_dirty = true;
    owned_save_due = clock::now() + std::chrono::milliseconds(250);
}

// Chamado com local_mutex. Fica com os mais usados; equipado nunca sai.
void trim_owned() {
    while (owned.size() > k_owned_limit) {
        auto victim = owned.end();
        for (auto it = owned.begin(); it != owned.end(); ++it)
            if (it->slot[0] < 0 && it->slot[1] < 0 && (victim == owned.end() || it->used < victim->used)) victim = it;
        if (victim == owned.end()) victim = std::min_element(owned.begin(), owned.end(),
            [](const auto& a, const auto& b) { return a.used < b.used; });
        owned.erase(victim);
    }
}

std::optional<local_item> build_skin_item(std::int16_t def, const skin_type& source, int team, bool slot_hint, skin_type* normalized = nullptr);

void load_owned(const nlohmann::json& items) {
    std::vector<owned_item> loaded;
    for (const auto& entry : items) {
        if (!entry.is_object()) continue;
        using codec = settings::changer::skin_map_field;
        const auto def = codec::field(entry, "d", 0);
        const auto skin_json = entry.find("s");
        skin_type skin{};
        if (def <= 0 || def > 32767 || skin_json == entry.end() || !codec::read_skin(*skin_json, skin)) continue;
        const auto* definition = g_econ_item_system.find_def(static_cast<std::int16_t>(def));
        if (!definition) continue;
        // A chave sai do mesmo construtor do Add item: atributo novo/removido
        // num update nao deixa entrada orfa.
        const int team = definition->team() ? definition->team() : def == 49 ? 2 : 3;
        const auto item = build_skin_item(static_cast<std::int16_t>(def), skin, team, false, &skin);
        if (!item) continue;
        if (std::any_of(loaded.begin(), loaded.end(), [&](const auto& o) { return o.key == item->fingerprint; })) continue;
        owned_item o{ static_cast<std::int16_t>(def), skin, item->fingerprint };
        o.slot = { codec::field(entry, "ct", -1), codec::field(entry, "t", -1) };
        for (auto& slot : o.slot) if (slot < 0 || slot >= 57) slot = -1;
        o.used = codec::field(entry, "u", std::uint64_t{});
        loaded.push_back(std::move(o));
    }
    std::lock_guard lock(local_mutex);
    owned = std::move(loaded);
    for (const auto& o : owned) owned_clock = std::max(owned_clock, o.used);
    trim_owned();
    owned_dirty = false;
    logging::console::print("[inventory] config loaded: {} changer items in the collection", owned.size());
}

// Config carregada (ou primeira vez com o econ pronto): a colecao vem do campo.
void sync_owned_with_config() {
    if (g_econ_item_system.item_defs().empty()) return;
    auto& field = settings::g_changer.inventory_items;
    nlohmann::json items;
    {
        std::lock_guard lock(field.mutex);
        if (owned_loaded && field.loads == loads_seen) return;
        loads_seen = field.loads;
        items = field.data;
    }
    const bool first = !owned_loaded;
    owned_loaded = true;
    load_owned(items);
    force_restore = !first || !items.empty();
}

void remember_owned(std::int16_t def, const skin_type& skin, const std::string& key) {
    std::lock_guard lock(local_mutex);
    auto it = std::find_if(owned.begin(), owned.end(), [&](const auto& o) { return o.key == key; });
    if (it == owned.end()) {
        owned.push_back({ def, skin, key });
        it = std::prev(owned.end());
    }
    it->used = ++owned_clock;
    trim_owned();
    mark_owned_dirty();
}

// Item `key` passou a ocupar (team, slot); quem estava la sai. key vazia = slot
// ficou com item que nao e nosso.
void note_slot(const std::string& key, int team, int slot) {
    if ((team != 2 && team != 3) || slot < 0) return;
    const auto t = team_index(team);
    std::lock_guard lock(local_mutex);
    for (auto& o : owned) {
        if (o.key == key) { o.slot[t] = slot; o.used = ++owned_clock; }
        else if (o.slot[t] == slot) o.slot[t] = -1;
    }
    mark_owned_dirty();
}

void register_local(std::uint64_t id, std::int16_t def, const skin_type& skin, const std::string& key) {
    std::lock_guard lock(local_mutex);
    local_skins.insert_or_assign(id, local_entry{ def, skin, key });
    local_ids.insert(id);
}

bool find_local(std::uint64_t id, local_entry& out) {
    std::lock_guard lock(local_mutex);
    const auto it = local_skins.find(id);
    if (it == local_skins.end()) return false;
    out = it->second;
    return true;
}

// ── overrides do menu ────────────────────────────────────────────────────────
void erase_category(int team, category kind, std::string& log) {
    auto& committed = settings::g_changer.skins.for_team(team);
    for (auto it = committed.begin(); it != committed.end();) {
        const auto* existing = g_econ_item_system.find_def(it->first);
        if (existing && existing->category == kind) {
            log += ' ' + std::to_string(it->first);
            it = committed.erase(it);
        } else ++it;
    }
}

// Commit no menu: o que o jogador escolheu (Add item ou equip no inventario).
void commit_override(std::int16_t def, const skin_type& skin, int team) {
    const auto* definition = g_econ_item_system.find_def(def);
    if (!definition) return;
    const auto kind = definition->category;
    if (kind == category::agent) {
        (team == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def) = def;
        return;
    }
    std::string ignored;
    if (kind == category::knife || kind == category::glove) erase_category(team, kind, ignored);
    settings::g_changer.skins.for_team(team).insert_or_assign(def, skin);
}

// LOADOUT_SLOT_*: 0 melee, 1 c4, 2..18 armas por posicao, 38 agente, 41 luvas.
bool gun_slot(int slot) { return slot >= 2 && slot <= 18; }

void process_equip_events() {
    std::vector<equip_event> events;
    {
        std::lock_guard lock(local_mutex);
        events.swap(equip_events);
    }
    if (events.empty()) return;
    const auto base = native::verified_client();
    for (const auto& event : events) {
        if (event.team != 2 && event.team != 3) continue; // noteam: musica/medalha/grafite/pet
        const auto t = team_index(event.team);
        const auto rva = base && event.caller > base ? event.caller - base : event.caller;

        // Quem o nosso registro diz que estava no slot.
        std::optional<owned_item> previous;
        {
            std::lock_guard lock(local_mutex);
            for (const auto& o : owned) if (o.slot[t] == event.slot) { previous = o; break; }
        }

        if (event.sweep) {
            // Validacao interna do jogo (item expirado): NAO e escolha do usuario.
            logging::console::print("[inventory] loadout sweep team={} slot={} id={:#x} ours_before={} (client+{:#x}): overrides kept",
                event.team, event.slot, event.id, previous.has_value(), rva);
            continue;
        }

        local_entry entry;
        std::string removed;
        if (find_local(event.id, entry)) {
            commit_override(entry.def, entry.skin, event.team);
            // Outro modelo tomou a posicao (M4A4 -> M4A1-S): o antigo nao e mais escolha.
            const auto* old_def = previous ? g_econ_item_system.find_def(previous->def) : nullptr;
            if (gun_slot(event.slot) && previous && previous->def != entry.def && old_def && old_def->category == category::gun)
                if (settings::g_changer.skins.for_team(event.team).erase(previous->def)) removed = ' ' + std::to_string(previous->def);
            note_slot(entry.key, event.team, event.slot);
            logging::console::print("[inventory] game equip team={} slot={} id={:#x}: changer item def={} pk={} -> override set{}{}",
                event.team, event.slot, event.id, entry.def, entry.skin.paint_kit_id, removed.empty() ? "" : ", removed", removed);
            continue;
        }

        // Item real/default escolhido no inventario: ele vence o override do slot.
        const auto def = item_definition(event.id);
        auto& committed = settings::g_changer.skins.for_team(event.team);
        if (event.slot == 0) erase_category(event.team, category::knife, removed);
        else if (event.slot == 41) erase_category(event.team, category::glove, removed);
        else if (event.slot == 38) {
            auto& agent = event.team == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
            if (agent) removed = " agent " + std::to_string(std::exchange(agent, 0));
        } else if (event.slot == 1) {
            if (committed.erase(49)) removed = " 49";
        } else if (gun_slot(event.slot)) {
            if (def > 0 && committed.erase(def)) removed += ' ' + std::to_string(def);
            if (previous && previous->def != def && committed.erase(previous->def)) removed += ' ' + std::to_string(previous->def);
        }
        note_slot({}, event.team, event.slot);
        logging::console::print("[inventory] game equip team={} slot={} id={:#x}: game item def={} -> {}{}",
            event.team, event.slot, event.id, def, removed.empty() ? "no override changed" : "override removed", removed);
    }
}

// ── construcao do item local (Add item e restauracao) ───────────────────────
std::optional<local_item> build_skin_item(std::int16_t def, const skin_type& source, int team, bool slot_hint, skin_type* normalized) {
    const auto* definition = g_econ_item_system.find_def(def);
    if (!definition || (team != 2 && team != 3) ||
        (definition->team() && definition->team() != team)) return std::nullopt;
    // C4 (49) e "other" mas a prefab dela suporta sticker/chaveiro: entra so com eles
    const bool is_c4 = def == 49;
    if (definition->category == category::other && !is_c4) return std::nullopt;
    if (is_c4 && (team != 2 || source.paint_kit_id)) return std::nullopt;
    if (source.paint_kit_id && std::none_of(g_econ_item_system.skins().begin(), g_econ_item_system.skins().end(),
        [&](const auto& s){return s.def_index == def && s.paint_kit_id == source.paint_kit_id;})) return std::nullopt;
    auto skin = source;
    if (!std::isfinite(skin.wear)) return std::nullopt;
    skin.wear = std::clamp(skin.wear, 0.f, 1.f);
    skin.seed = std::clamp(skin.seed, 0, 1000);
    for (auto& s : skin.stickers) {
        if (!s.active()) { s = {}; continue; }
        // sticker de imagem do usuario (kit local) vale mesmo com o arquivo ausente:
        // so aquele slot fica vazio, o resto do item nao e recusado
        if ((!s.custom() && !g_econ_item_system.find_sticker_kit(s.kit)) || !std::isfinite(s.wear) || !std::isfinite(s.scale) ||
            !std::isfinite(s.rotation) || !std::isfinite(s.offset_x) || !std::isfinite(s.offset_y)) return std::nullopt;
    }
    auto& charm = skin.keychain;
    if (!charm.active()) charm = {};
    else {
        if (!g_econ_item_system.find_keychain(charm.id) || !std::isfinite(charm.offset_x) ||
            !std::isfinite(charm.offset_y) || !std::isfinite(charm.offset_z)) return std::nullopt;
        // Keep the finite model-space point selected in the preview unchanged.
        charm.seed = std::clamp(charm.seed,0,100000);
    }
    local_item item;
    item.item.def = def;
    item.item.kit = skin.paint_kit_id;
    item.item.rarity = g_econ_item_system.combined_rarity(def,skin.paint_kit_id);
    item.skin = true;
    item.team = team;
    item.attributes = cosmetics::inventory_attributes(skin, def);
    item.fingerprint = "skin:" + std::to_string(def);
    for (const auto& [attribute,bits] : item.attributes)
        item.fingerprint += ':' + std::to_string(attribute) + '=' + std::to_string(bits);
    item.fingerprint += skin.custom_colors ? ":color" : ":default";
    if (skin.custom_colors) for (auto color : skin.colors) item.fingerprint += ':' + std::to_string(color);

    // Native indices verified in client.dll's loadout-name table (57 entries).
    constexpr std::array<int,23> native_slots{2,3,4,5,6,8,9,10,11,12,14,15,16,17,18,38,41,0,34,1,54,55,56};
    int slot = definition->loadout_slot;
    if (slot >= 20 && slot <= 25) slot = 8; // shotguns/heavy weapons share Mid-Tier
    if (slot == 7) slot = 6;
    if (slot == 13) slot = 12;
    if (slot == 19) slot = 18;
    if (is_c4) slot = 1; // LOADOUT_POSITION_C4 (items_game loadout_slots "1")
    const auto current = loadout::get();
    if (current.valid) {
        const auto& items = current.for_team(team);
        for (std::size_t i=0; i<items.size(); ++i)
            if (items[i].def == def && items[i].id) { slot = native_slots[i]; break; }
    }
    if (slot_hint) {
        // Restauracao: volta exatamente pro slot em que o item estava.
        std::lock_guard lock(local_mutex);
        for (const auto& o : owned)
            if (o.key == item.fingerprint && o.slot[team_index(team)] >= 0) { slot = o.slot[team_index(team)]; break; }
    }
    if (slot < 0 || slot >= 57 || (slot == 1 && team != 2)) return std::nullopt;
    item.slot = slot;
    if (normalized) *normalized = skin;
    item.on_added = [skin, def, key = item.fingerprint](std::uint64_t id) { register_local(id, def, skin, key); };
    return item;
}

// ── restauracao ──────────────────────────────────────────────────────────────
bool restorable_override(std::int16_t def, const skin_type& skin) {
    const auto* definition = g_econ_item_system.find_def(def);
    if (!definition) return false;
    // Arma sem kit e sem cosmetico nao e equipamento (ver guns.cpp "configured").
    if (definition->category == category::gun && !skin.paint_kit_id && !skin.has_cosmetics()) return false;
    return true;
}

local_item restore_job(local_item item, bool equip, std::int16_t def, const skin_type& skin) {
    item.equip = equip;
    item.restore = true;
    if (equip) item.on_equipped = [def, skin, key = item.fingerprint, team = item.team, slot = item.slot] {
        remember_owned(def, skin, key);
        note_slot(key, team, slot);
    };
    return item;
}

void restore_pass() {
    const auto generation = inventory_generation();
    if (generation == restored_generation && !force_restore) return;
    if (settings::g_changer.inventory.no_restore.value) { restored_generation = generation; force_restore = false; return; }
    if (!inventory_settled() || restores_pending() || !idle() || g_econ_item_system.item_defs().empty()) return;
    // O slot das armas de posicao vem do snapshot do loadout: espera ate 3 s por ele.
    loadout::touch();
    const auto now = clock::now();
    if (!loadout::get().valid) {
        if (restore_wait_since == clock::time_point{}) restore_wait_since = now;
        if (now - restore_wait_since < std::chrono::seconds(3)) return;
    }
    restore_wait_since = {};
    restored_generation = generation;
    force_restore = false;

    std::vector<local_item> jobs;
    std::unordered_set<std::string> scheduled;
    std::size_t equips{};
    for (const int team : { 3, 2 }) {
        const auto overrides = settings::g_changer.skins.for_team(team);
        for (const auto& [def, skin] : overrides) {
            if (!restorable_override(def, skin)) continue;
            skin_type normalized{};
            auto item = build_skin_item(def, skin, team, true, &normalized);
            if (!item) continue;
            scheduled.insert(item->fingerprint);
            jobs.push_back(restore_job(std::move(*item), true, def, normalized));
            ++equips;
        }
        const auto agent = team == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
        if (agent > 0) if (auto item = build_skin_item(agent, {}, team, true)) {
            scheduled.insert(item->fingerprint);
            jobs.push_back(restore_job(std::move(*item), true, agent, {}));
            ++equips;
        }
    }
    std::vector<owned_item> collection;
    {
        std::lock_guard lock(local_mutex);
        collection = owned;
    }
    std::sort(collection.begin(), collection.end(), [](const auto& a, const auto& b) { return a.used > b.used; });
    for (const auto& o : collection) {
        if (scheduled.contains(o.key)) continue;
        const auto* definition = g_econ_item_system.find_def(o.def);
        if (!definition) continue;
        const int team = definition->team() ? definition->team() : o.def == 49 ? 2 : 3;
        if (auto item = build_skin_item(o.def, o.skin, team, false)) {
            scheduled.insert(item->fingerprint);
            jobs.push_back(restore_job(std::move(*item), false, o.def, o.skin));
        }
    }
    if (jobs.empty()) return;
    logging::console::print("[inventory] restoring changer items (generation {}): {} equipped, {} in collection",
        generation, equips, jobs.size() - equips);
    submit_restore(std::move(jobs));
}

// Override do menu sem o item local correspondente no slot (config carregada
// depois que o inventario subiu, perfil trocado): equipa. So reage a MUDANCA
// do conjunto de overrides; o que ja esta no slot nao gera equip.
void equip_pass() {
    if (settings::g_changer.inventory.no_restore.value) return;
    const auto now = clock::now();
    if (now < next_override_check) return;
    next_override_check = now + std::chrono::seconds(1);
    if (restored_generation != inventory_generation() || !inventory_settled() || restores_pending() || !idle()) return;
    struct wanted { local_item item; std::int16_t def; skin_type skin; };
    std::vector<wanted> candidates;
    std::string signature;
    for (const int team : { 3, 2 }) {
        const auto overrides = settings::g_changer.skins.for_team(team);
        for (const auto& [def, skin] : overrides) {
            if (!restorable_override(def, skin)) continue;
            skin_type normalized{};
            if (auto item = build_skin_item(def, skin, team, true, &normalized))
                candidates.push_back({ std::move(*item), def, normalized });
        }
        const auto agent = team == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
        if (agent > 0) if (auto item = build_skin_item(agent, {}, team, true)) candidates.push_back({ std::move(*item), agent, {} });
    }
    for (const auto& c : candidates) signature += std::to_string(c.item.team) + '|' + c.item.fingerprint + '#';
    if (signature == override_signature) return;
    override_signature = std::move(signature);
    std::vector<local_item> jobs;
    for (auto& c : candidates) {
        bool in_slot{};
        {
            std::lock_guard lock(local_mutex);
            in_slot = std::any_of(owned.begin(), owned.end(), [&](const auto& o) {
                return o.key == c.item.fingerprint && o.slot[team_index(c.item.team)] == c.item.slot;
            });
        }
        if (!in_slot) jobs.push_back(restore_job(std::move(c.item), true, c.def, c.skin));
    }
    if (jobs.empty()) return;
    logging::console::print("[inventory] menu skins changed: equipping {} changer items", jobs.size());
    submit_restore(std::move(jobs));
}

}

namespace {
// Panorama registra cada metodo: `lea rdx,[metodo]; lea rcx,["Nome"]; call`.
// Resolve pelo nome pra nao virar mais um RVA cravado a cada update.
std::uintptr_t panorama_binding(std::uintptr_t base, std::string_view name) {
    const auto pe = base + memory::safe_read<std::uint32_t>(base + 0x3c).value_or(0);
    const auto sections = memory::safe_read<std::uint16_t>(pe + 6).value_or(0);
    const auto optional_size = memory::safe_read<std::uint16_t>(pe + 20).value_or(0);
    const auto table = pe + 24 + optional_size;
    if (!sections || sections > 96) return 0;
    std::string needle;
    needle.push_back('\0');
    needle.append(name);
    needle.push_back('\0');
    std::uintptr_t text{}, text_end{}, string{};
    for (std::uint16_t i = 0; i < sections; ++i) {
        const auto header = table + i * 40;
        const auto va = memory::safe_read<std::uint32_t>(header + 12).value_or(0);
        const auto size = memory::safe_read<std::uint32_t>(header + 8).value_or(0);
        const auto flags = memory::safe_read<std::uint32_t>(header + 36).value_or(0);
        if (!va || !size) continue;
        if (flags & 0x20000000) { text = base + va; text_end = text + size; continue; }
        if (string || !(flags & 0x40000000)) continue;
        const std::string_view data{ reinterpret_cast<const char*>(base + va), size };
        if (const auto at = data.find(needle); at != std::string_view::npos) string = base + va + at + 1;
    }
    if (!text || !string) return 0;
    for (auto at = text; at + 7 <= text_end; ++at) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(at);
        if (bytes[0] != 0x48 || bytes[1] != 0x8d || bytes[2] != 0x0d) continue;
        if (at + 7 + *reinterpret_cast<const std::int32_t*>(at + 3) != string) continue;
        for (auto back = at - 7; back + 0x20 >= at && back > text; --back) {
            const auto* lea = reinterpret_cast<const std::uint8_t*>(back);
            if (lea[0] == 0x48 && lea[1] == 0x8d && lea[2] == 0x15)
                return back + 7 + *reinterpret_cast<const std::int32_t*>(back + 3);
        }
    }
    return 0;
}
void resolve_bindings(std::uintptr_t base, std::uintptr_t* craft, std::uintptr_t* count) {
    *craft = panorama_binding(base, "CraftIngredients");
    *count = panorama_binding(base, "GetCraftIngredientCount");
}
bool guarded_bindings(std::uintptr_t base, std::uintptr_t* craft, std::uintptr_t* count) {
    __try { resolve_bindings(base, craft, count); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

__declspec(noinline) std::uintptr_t __fastcall craft_detour(std::uintptr_t api, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4) {
    const auto count = memory::safe_read<int>(api + craft_list_offset).value_or(0);
    const auto data = memory::safe_read<std::uintptr_t>(api + craft_list_offset + 8).value_or(0);
    if (count > 0 && count <= 10 && data) {
        std::vector<std::uint64_t> ids;
        bool ours{};
        for (int i = 0; i < count; ++i) {
            const auto id = memory::safe_read<std::uint64_t>(data + i * 8).value_or(0);
            ids.push_back(id);
            ours |= is_local_item(id);
        }
        if (ours) {
            std::lock_guard lock(local_mutex);
            craft_request = std::move(ids);
            return 1;
        }
    }
    return craft_hook.call<std::uintptr_t>(api, a2, a3, a4);
}

void notice(std::string_view text) { popup("Trade Up Contract", text); }

// Regra da Valve: 10 itens da mesma raridade; cada ingrediente poe na urna todos
// os resultados da raridade seguinte da colecao dele; sorteio uniforme na urna.
// Desgaste = media do desgaste normalizado dos ingredientes na faixa do resultado.
std::optional<std::pair<std::int16_t, skin_type>> roll_trade_up(const std::vector<local_entry>& inputs, std::string& why) {
    if (inputs.size() != 10) { why = "The local trade up uses 10 changer items (Covert to knife is not supported)."; return std::nullopt; }
    const int rarity = g_econ_item_system.combined_rarity(inputs.front().def, inputs.front().skin.paint_kit_id);
    const bool stattrak = inputs.front().skin.stattrak;
    for (const auto& input : inputs) {
        const auto* definition = g_econ_item_system.find_def(input.def);
        if (!definition || definition->category != category::gun || !input.skin.paint_kit_id) { why = "Only weapon skins can be traded up."; return std::nullopt; }
        if (g_econ_item_system.combined_rarity(input.def, input.skin.paint_kit_id) != rarity) { why = "All 10 items need the same rarity."; return std::nullopt; }
        if (input.skin.stattrak != stattrak) { why = "Do not mix StatTrak and normal items."; return std::nullopt; }
    }
    if (rarity < 1 || rarity > 5) { why = "This rarity has no trade up."; return std::nullopt; }
    std::vector<econ_item_system::skin_entry> urn;
    for (const auto& input : inputs) {
        const auto* set = g_econ_item_system.find_collection(input.def, input.skin.paint_kit_id);
        if (!set) continue;
        for (const auto& outcome : set->items)
            if (g_econ_item_system.combined_rarity(outcome.def_index, outcome.paint_kit_id) == rarity + 1) urn.push_back(outcome);
    }
    if (urn.empty()) { why = "None of these collections has a higher rarity skin."; return std::nullopt; }
    std::random_device device;
    std::mt19937 random{ device() };
    const auto pick = urn[std::uniform_int_distribution<std::size_t>{ 0, urn.size() - 1 }(random)];
    float normalized{};
    for (const auto& input : inputs) {
        const auto* kit = g_econ_item_system.find_paint_kit(input.skin.paint_kit_id);
        const float low = kit ? kit->wear_min : 0.f, high = kit ? kit->wear_max : 1.f;
        normalized += high > low ? std::clamp((input.skin.wear - low) / (high - low), 0.f, 1.f) : 0.f;
    }
    normalized /= static_cast<float>(inputs.size());
    const auto* kit = g_econ_item_system.find_paint_kit(pick.paint_kit_id);
    const float low = kit ? kit->wear_min : 0.f, high = kit ? std::max(kit->wear_max, low) : 1.f;
    skin_type result{};
    result.paint_kit_id = pick.paint_kit_id;
    result.wear = std::clamp(low + normalized * (high - low), 0.f, 1.f);
    result.seed = std::uniform_int_distribution<int>{ 0, 1000 }(random);
    result.stattrak = stattrak;
    return std::pair{ pick.def_index, result };
}

// Ingrediente consumido: some do registry e da colecao; se estava equipado, o
// override daquele slot sai junto (o item nao existe mais).
void forget_consumed(std::uint64_t id, const local_entry& entry) {
    std::array<int, 2> slots{ -1, -1 };
    {
        std::lock_guard lock(local_mutex);
        local_skins.erase(id);
        const auto it = std::find_if(owned.begin(), owned.end(), [&](const auto& o) { return o.key == entry.key; });
        if (it != owned.end()) { slots = it->slot; owned.erase(it); }
        mark_owned_dirty();
    }
    for (const int team : { 3, 2 }) {
        if (slots[team_index(team)] < 0) continue;
        auto& overrides = settings::g_changer.skins.for_team(team);
        if (const auto it = overrides.find(entry.def); it != overrides.end() && it->second == entry.skin) overrides.erase(it);
    }
}

void process_craft() {
    if (craft_result) {
        if (submit_skin(*craft_result)) craft_result.reset();
        return;
    }
    std::vector<std::uint64_t> ids;
    {
        std::lock_guard lock(local_mutex);
        ids.swap(craft_request);
    }
    if (ids.empty()) return;
    std::vector<local_entry> inputs;
    for (const auto id : ids) {
        local_entry entry;
        if (!find_local(id, entry)) {
            logging::console::print("[inventory] trade up refused: {:#x} is not a changer item", id);
            notice("All 10 items must come from the changer inventory.");
            return;
        }
        inputs.push_back(std::move(entry));
    }
    std::string why;
    const auto rolled = roll_trade_up(inputs, why);
    if (!rolled) {
        logging::console::print("[inventory] trade up refused: {}", why);
        notice(why);
        return;
    }
    const auto& [def, skin] = *rolled;
    const auto* definition = g_econ_item_system.find_def(def);
    const int team = definition && definition->team() ? definition->team() : 3;
    skin_type normalized{};
    auto item = build_skin_item(def, skin, team, false, &normalized);
    if (!item) {
        logging::console::print("[inventory] trade up result def={} pk={} could not be built", def, skin.paint_kit_id);
        notice("The trade up result could not be created.");
        return;
    }
    const auto removed = consume(ids);
    if (!removed) {
        notice("The ingredients could not be removed. Try again.");
        return;
    }
    for (std::size_t i = 0; i < ids.size(); ++i) forget_consumed(ids[i], inputs[i]);
    item->equip = false;
    item->on_added = [def, normalized, key = item->fingerprint](std::uint64_t id) {
        register_local(id, def, normalized, key);
        remember_owned(def, normalized, key);
    };
    {
        std::lock_guard lock(local_mutex);
        craft_reveal = true;
    }
    logging::console::print("[inventory] trade up: {} ingredients -> def={} pk={} wear={:.4f} seed={} st={}",
        removed, def, normalized.paint_kit_id, normalized.wear, normalized.seed, normalized.stattrak);
    if (!submit_skin(*item)) craft_result = std::move(*item);
}
}

void install_unlock() {
    if (unlock_attempted) return;
    unlock_attempted = true;
    const auto base = native::verified_client();
    if (!base) {
        logging::console::print("[inventory] hooks unavailable: unsupported client binding");
        return;
    }
    if (equip_hook.create(reinterpret_cast<void*>(base + native::equip_item), reinterpret_cast<void*>(&equip_detour))) {
        equip_hook.enable();
        logging::console::print("[inventory] equip tracking enabled={}", equip_hook.is_enabled());
    } else logging::console::print("[inventory] equip hook creation failed: game inventory equips will not update the menu");
    std::uintptr_t craft{}, count{};
    if (guarded_bindings(base, &craft, &count) && craft && count) {
        // GetCraftIngredientCount = `mov eax,[rcx+disp32]; ret`: o disp e a lista.
        const auto code = memory::safe_read<std::array<std::uint8_t, 7>>(count);
        if (code && (*code)[0] == 0x8b && (*code)[1] == 0x81 && (*code)[6] == 0xc3)
            craft_list_offset = memory::safe_read<std::int32_t>(count + 2).value_or(0);
    }
    if (craft && craft_list_offset > 0 && craft_list_offset < 0x10000 &&
        craft_hook.create(reinterpret_cast<void*>(craft), reinterpret_cast<void*>(&craft_detour))) {
        craft_hook.enable();
        logging::console::print("[inventory] local trade up enabled={} (client+{:#x}, list +{:#x})",
            craft_hook.is_enabled(), craft - base, craft_list_offset);
    } else logging::console::print("[inventory] local trade up unavailable (craft={:#x} count={:#x} list={:#x})",
        craft ? craft - base : 0, count ? count - base : 0, craft_list_offset);
    if (!native::verified_unlock(base)) {
        logging::console::print("[inventory] match unlock unavailable: unsupported client binding");
        return;
    }
    unlock_caller = base + native::unlock_return;
    if (unlock_hook.create(reinterpret_cast<void*>(base + native::unlock_target), reinterpret_cast<void*>(&allow_loadout))) {
        unlock_hook.enable();
        logging::console::print("[inventory] match unlock enabled={} client={:#x}", unlock_hook.is_enabled(), native::client_timestamp);
    } else logging::console::print("[inventory] match unlock hook creation failed");
}

void reset_skin_registry() {
    std::lock_guard lock(local_mutex);
    local_skins.clear();
}
void popup(std::string_view title, std::string_view text) {
    std::string script = "(function(){try{UiToolkitAPI.ShowGenericPopupOk('";
    script.append(title);
    script += "','";
    script.append(text);
    script += "','',function(){});}catch(e){}})();";
    std::lock_guard lock(local_mutex);
    if (panorama_scripts.size() < 16) panorama_scripts.push_back(std::move(script));
}
std::vector<std::string> take_scripts() {
    std::lock_guard lock(local_mutex);
    return std::exchange(panorama_scripts, {});
}
bool take_craft_reveal() {
    std::lock_guard lock(local_mutex);
    return std::exchange(craft_reveal, false);
}

void shutdown() {
    craft_hook.reset();
    equip_hook.reset();
    unlock_hook.reset();
    unlock_attempted = false;
    if (owned_dirty) publish_owned();
    reset_skin_registry();
    std::lock_guard lock(local_mutex);
    local_ids.clear();
    equip_events.clear();
}

bool is_local_item(std::uint64_t id) {
    if (!id) return false;
    std::lock_guard lock(local_mutex);
    return local_ids.contains(id);
}

bool local_skin(std::uint64_t id, settings::changer::applied_skin& skin) {
    local_entry entry;
    if (!find_local(id, entry)) return false;
    skin = entry.skin;
    return true;
}

std::size_t owned_count() {
    std::lock_guard lock(local_mutex);
    return owned.size();
}

void clear_owned() {
    {
        std::lock_guard lock(local_mutex);
        owned.clear();
        owned_loaded = true;
    }
    {
        auto& field = settings::g_changer.inventory_items;
        std::lock_guard lock(field.mutex);
        loads_seen = field.loads;
    }
    mark_owned_dirty();
    logging::console::print("[inventory] changer collection cleared");
}

void inventory_tick() {
    sync_owned_with_config();
    process_equip_events();
    if (owned_loaded) {
        restore_pass();
        equip_pass();
        process_craft();
    }
    if (owned_dirty && clock::now() >= owned_save_due) publish_owned();
}

bool request_skin(std::int16_t def, const settings::changer::applied_skin& source, int team) {
    skin_type skin{};
    auto built = build_skin_item(def, source, team, false, &skin);
    if (!built) return false;
    auto item = std::move(*built);
    const auto key = item.fingerprint;
    const int slot = item.slot;
    item.on_equipped = [skin, def, team, key, slot] {
        // Commit once on the game thread, after native equip succeeds, even if
        // the menu has already closed. Failed Add item leaves the player intact.
        commit_override(def, skin, team);
        remember_owned(def, skin, key);
        note_slot(key, team, slot);
    };
    return submit_skin(std::move(item));
}
}
