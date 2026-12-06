#include <pch/pch.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/inventory_item.hpp>
#include <core/features/changer/changer.hpp>
#include <core/features/changer/loadout.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/features/changer/inventory_binding.hpp>
#include <core/features/changer/refresh_state.hpp>

namespace features::changer::equipment {
namespace native {
template<class T> T read(std::uintptr_t address) { return memory::safe_read<T>(address).value_or(T{}); }
std::uintptr_t verified_client() {
    const auto base = memory::get_module_base("client.dll");
    if (!base || read<std::uint16_t>(base) != IMAGE_DOS_SIGNATURE) return 0;
    const auto pe = read<std::uint32_t>(base + 0x3c);
    if (pe < 0x40 || pe > 0x1000 || read<std::uint32_t>(base + pe) != IMAGE_NT_SIGNATURE) return 0;
    if (read<std::uint32_t>(base + pe + 8) != client_timestamp ||
        read<std::uint32_t>(base + pe + 24 + 56) != client_size) return 0;
    // Independent vtable checks protect against a modified binary with the same header.
    if (read<std::uintptr_t>(base + manager_vtable + 69 * 8) != base + equip_item ||
        read<std::uintptr_t>(base + manager_vtable + 72 * 8) != base + local_inventory ||
        read<std::uintptr_t>(base + item_vtable + 8) != base + item_type ||
        read<std::uintptr_t>(base + cache_vtable + 8) != base + cache_add) return 0;
    // Validate the allocator/attribute entry points too: the hotfix moved both.
    constexpr std::array<std::uint8_t,9> allocator{0x48,0x83,0xec,0x28,0xb9,0x48,0,0,0};
    constexpr std::array<std::uint8_t,10> attribute{0x48,0x89,0x6c,0x24,0x20,0x57,0x41,0x56,0x41,0x57};
    if (read<std::array<std::uint8_t,9>>(base + create_item) != allocator ||
        read<std::array<std::uint8_t,10>>(base + set_attribute) != attribute) return 0;
    return base;
}
bool verified_unlock(std::uintptr_t base) {
    if (!base) return false;
    const auto call = base + unlock_return - 5;
    return read<std::uint8_t>(call) == 0xe8 &&
        static_cast<std::int64_t>(unlock_return) + read<std::int32_t>(call + 1) == unlock_target &&
        read<std::array<std::uint8_t,13>>(base + unlock_return) == unlock_branch &&
        read<std::array<std::uint8_t,15>>(base + unlock_target) == unlock_prologue;
}
}
namespace {
using namespace native;
using clock = std::chrono::steady_clock;
std::mutex mutex;
std::optional<local_item> pending;
// Recriacao depois do GC recarregar o inventario: sem commit no menu, sem "New".
std::deque<local_item> restores;
clock::time_point restore_hold{};
// Itens adicionados pelo usuario: o Panorama marca como "New" (session property).
std::vector<std::uint64_t> fresh;
std::string message;
bool busy{};
bool native_fault{};
// Equip nativo disparado por NOS: o detour do equip (inventory_skins) ignora.
std::atomic<bool> self_equip{};
struct identity { std::uint64_t id; std::uint32_t type, padding; };
struct added_item { std::uint64_t id; std::uintptr_t object; };
std::unordered_map<std::string, added_item> added;
std::uintptr_t previous_cache{};
std::uint64_t previous_owner{};
// Ids nunca se repetem na sessao: com o GC recarregando o inventario, "maior id
// real + 1" devolvia o MESMO id para outro item (registry e menu confundiam os dois).
std::uint64_t last_id{};
// Sonda do inventario: a geracao sobe quando o cache troca ou os nossos somem.
std::uint32_t generation{};
int last_count{-1};
clock::time_point count_changed{};
clock::time_point next_probe{};
bool inventory_ready{};
// Pedido do usuario esperando o inventario do jogo: sem sessao no GC (rede do
// CS2 fora, Steam recem-aberta) o inventario local fica sem dono/SO cache e nada
// pode ser criado. O pedido fica em `pending` e e tentado de novo 1x/s. (mutex)
constexpr auto k_wait_limit = std::chrono::minutes(5);
bool waiting{};
clock::time_point wait_retry{}, wait_deadline{}, wait_notice{};
// Motivo do "not ready": so loga quando muda (resolve roda 1x/s na sonda).
std::uint32_t inventory_state{~0u};

// Inventory owns successfully inserted objects. Destroy only an uninserted one.
struct item_owner {
    std::uintptr_t pointer{};
    ~item_owner() { if (pointer) memory::call_vfunc<void>(pointer, 0, 1); }
};

struct inventory_view {
    std::uintptr_t base{}, manager{}, inventory{}, cache{};
    identity owner{};
};

std::string resolve(inventory_view& view) {
    view.base = verified_client();
    if (!view.base) return "This game build needs an inventory compatibility update.";
    view.manager = view.base + manager_rva;
    if (read<std::uintptr_t>(view.manager) != view.base + manager_vtable) return "Inventory is not ready. Try again.";
    view.inventory = memory::call_vfunc<std::uintptr_t>(view.manager, 72);
    if (!view.inventory || read<std::uintptr_t>(view.inventory) != view.base + inventory_vtable)
        return "Inventory is not ready. Try again.";
    view.owner = read<identity>(view.inventory + 0x10);
    const auto shared_cache = read<std::uintptr_t>(view.inventory + 0x68);
    const auto type_count = read<int>(shared_cache + 0x10);
    const auto types = read<std::uintptr_t>(shared_cache + 0x18);
    // bit0 sem dono, bit1 dono nao e conta, bit2 sem SO cache, bit3/4 cache sem
    // tipos, bit5 sem o tipo CEconItem. 1..31 = o GC nunca entregou o inventario.
    const auto note_state = [&](std::uint32_t state) {
        if (state == inventory_state) return;
        inventory_state = state;
        if (!state) logging::console::print("[equipment] game inventory ready ({} object types)", type_count);
        else logging::console::print("[equipment] game inventory not ready: owner_set={} owner_type={} so_cache={} types={} type_count={} item_cache={} "
            "(no owner/SO cache = the game has no CS2 network (GC) session; local items need it)",
            view.owner.id != 0, view.owner.type, shared_cache != 0, types != 0, type_count, !(state & 32u));
    };
    const std::uint32_t missing = (!view.owner.id ? 1u : 0u) | (view.owner.type != 1 ? 2u : 0u) | (!shared_cache ? 4u : 0u) |
        (!types ? 8u : 0u) | (type_count < 1 || type_count > 256 ? 16u : 0u);
    if (missing) { note_state(missing); return "Inventory is still loading. Try again."; }
    for (int i = 0; i < type_count; ++i) {
        const auto candidate = read<std::uintptr_t>(types + i * 8);
        if (candidate && read<std::uintptr_t>(candidate) == view.base + cache_vtable && read<int>(candidate + 0x78) == 1) {
            view.cache = candidate; break;
        }
    }
    if (!view.cache) { note_state(32u); return "Item cache is not ready. Try again."; }
    note_state(0u);
    if (previous_cache != view.cache || previous_owner != view.owner.id) {
        if (previous_cache || !added.empty())
            logging::console::print("[equipment] item cache changed ({} local items dropped)", added.size());
        reset_skin_registry();
        added.clear(); previous_cache = view.cache; previous_owner = view.owner.id;
        ++generation; last_count = -1; count_changed = clock::now();
    }
    return {};
}

bool not_ready(const std::string& result) {
    return result.starts_with("Inventory is") || result.starts_with("Item cache");
}

std::string apply(const local_item& work) {
    const auto& item = work.item;
    inventory_view view{};
    if (auto error = resolve(view); !error.empty()) return error;
    const auto base = view.base;
    const auto manager = view.manager;
    const auto inventory = view.inventory;
    const auto owner = view.owner;
    const auto cache = view.cache;
    const auto count = read<int>(cache + 8);
    const auto objects = read<std::uintptr_t>(cache + 0x10);
    if (count < 0 || count > 20000 || (count && !objects)) return "Invalid item cache. No item was changed.";
    std::uint64_t highest_id{}, existing_id{};
    std::uint32_t highest_position{};
    const auto existing = added.find(work.key());
    for (int i = 0; i < count; ++i) {
        const auto object = read<std::uintptr_t>(objects + i * 8);
        if (!object || read<std::uintptr_t>(object) != base + item_vtable) return "Item cache changed. Try again.";
        const auto id = read<std::uint64_t>(object + 0x10);
        if (id >> 60 == 0xf) continue;
        highest_id = std::max(highest_id, id);
        highest_position = std::max(highest_position, read<std::uint32_t>(object + 0x2c) & 0x3fffffffu);
        if (existing != added.end() && existing->second.id == id && existing->second.object == object)
            existing_id = id;
    }
    if (!existing_id) {
        if (existing != added.end()) added.erase(existing);
        if (added.size() >= 512 || std::max(highest_id, last_id) >= 0xeffffffffffffffeull || highest_position >= 0x3ffffffe)
            return "Local item limit reached.";
        const auto system = memory::call<std::uintptr_t>(addresses::globals::item_system);
        const auto schema = read<std::uintptr_t>(system + 8);
        const auto attribute_count = read<int>(schema + 0x150);
        const auto attributes = read<std::uintptr_t>(schema + 0x158);
        auto values = work.attributes;
        if (!work.skin && item.type == category::music) values.emplace_back(166, item.kit);
        if (!work.skin && item.type == category::graffiti) {
            values.emplace_back(113, item.kit);
            values.emplace_back(232, 50);
            values.emplace_back(233, 1);
        }
        if (!values.empty() && (!schema || !attributes || attribute_count < 234 || attribute_count > 10000))
            return "Item attributes are not ready. Try again.";
        for (const auto& [attribute, value] : values)
            if (attribute < 0 || attribute >= attribute_count || !read<std::uintptr_t>(attributes + attribute * 8)) return "Required item attribute " + std::to_string(attribute) + " is unavailable.";
        item_owner created{memory::call<std::uintptr_t>(base + create_item)};
        if (!created.pointer || read<std::uintptr_t>(created.pointer) != base + item_vtable)
            return "Could not create the local item.";
        const auto id = std::max(highest_id, last_id) + 1;
        const bool stattrak = std::any_of(values.begin(), values.end(), [](const auto& v){return v.first == 80;});
        const auto quality = static_cast<std::uint16_t>(((stattrak ? 9 : 4) << 5) | (std::clamp(item.rarity, 0, 7) << 11));
        if (!memory::safe_write(created.pointer + 0x10, id) ||
            !memory::safe_write(created.pointer + 0x28, static_cast<std::uint32_t>(owner.id)) ||
            !memory::safe_write(created.pointer + 0x2c, highest_position + 1) ||
            !memory::safe_write(created.pointer + 0x30, static_cast<std::uint16_t>(item.def)) ||
            !memory::safe_write(created.pointer + 0x32, quality)) return "Could not initialize the local item.";
        for (const auto& [attribute, value] : values)
            memory::call<void>(base + set_attribute, created.pointer, read<std::uintptr_t>(attributes + attribute * 8), &value);
        if (!memory::call_vfunc<bool>(cache, 1, created.pointer)) return "Inventory rejected the local item.";
        const auto object = std::exchange(created.pointer, 0);
        last_id = id;
        added[work.key()] = {id, object};
        if (work.on_added) work.on_added(id);
        memory::call_vfunc<void>(inventory, 0, &owner, object, 4);
        note_loadout_change(); // SOCreated -> inventory_updated -> composite das armas regenerado
        if (!work.restore) {
            std::lock_guard lock(mutex);
            if (fresh.size() >= 64) fresh.erase(fresh.begin());
            fresh.push_back(id);
        }
        existing_id = id;
    } else if (work.restore && work.on_added) {
        // Mesmo item reaproveitado por outra restauracao (outro time).
        work.on_added(existing_id);
    }
    if (!work.equip) return "Added locally.";
    const auto* definition = g_econ_item_system.find_def(static_cast<std::int16_t>(item.def));
    const int equip_slot = work.slot >= 0 ? work.slot : definition ? definition->loadout_slot : -1;
    // LOADOUT_SLOT_COUNT = 58 desde o pet (LOADOUT_SLOT_PET = 57).
    if (equip_slot < 0 || equip_slot >= 58 || (!definition && work.slot < 0))
        return "Added locally. This item has no equip slot.";
    self_equip.store(true);
    const bool equipped = memory::call_vfunc<bool>(manager, 69, work.team, equip_slot, existing_id);
    self_equip.store(false);
    if (!equipped) return "Added locally. Equipping was rejected; try selecting it again.";
    if (work.on_equipped) work.on_equipped();
    loadout::touch();
    return "Added and equipped locally for this game session.";
}

// Sonda periodica: o GC reenviando o inventario (reconexao, troca de sessao)
// apaga do cache tudo que ele nao conhece — os nossos itens junto.
void probe() {
    inventory_view view{};
    if (!resolve(view).empty()) { inventory_ready = false; return; }
    const auto count = read<int>(view.cache + 8);
    const auto objects = read<std::uintptr_t>(view.cache + 0x10);
    if (count < 0 || count > 20000 || (count && !objects)) { inventory_ready = false; return; }
    if (!inventory_ready) { inventory_ready = true; count_changed = clock::now(); }
    if (count != last_count) { last_count = count; count_changed = clock::now(); }
    if (added.empty()) return;
    std::unordered_set<std::uintptr_t> live;
    live.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
        if (const auto object = read<std::uintptr_t>(objects + i * 8)) live.insert(object);
    std::size_t vanished{};
    for (auto it = added.begin(); it != added.end();) {
        if (live.contains(it->second.object) && read<std::uint64_t>(it->second.object + 0x10) == it->second.id) ++it;
        else { it = added.erase(it); ++vanished; }
    }
    if (vanished) {
        ++generation;
        count_changed = clock::now();
        logging::console::print("[equipment] {} local items vanished from the item cache (inventory reload), generation {}", vanished, generation);
    }
}

std::int16_t lookup_definition(std::uint64_t id) {
    inventory_view view{};
    if (!resolve(view).empty()) return 0;
    const auto count = read<int>(view.cache + 8);
    const auto objects = read<std::uintptr_t>(view.cache + 0x10);
    if (count < 0 || count > 20000 || (count && !objects)) return 0;
    for (int i = 0; i < count; ++i) {
        const auto object = read<std::uintptr_t>(objects + i * 8);
        if (object && read<std::uint64_t>(object + 0x10) == id) return static_cast<std::int16_t>(read<std::uint16_t>(object + 0x30));
    }
    return 0;
}

// Contrato de troca local: tira os ingredientes do cache como o GC faria
// (CGCClientSharedObjectTypeCache vfunc 3 = RemoveObject, devolve o objeto sem
// apagar; inventario vfunc 2 = SODestroyed, que solta item view e loadout).
// O objeto NAO e destruido de proposito: painel/tooltip do Panorama ainda pode
// segurar o ponteiro neste frame; ~0x48 bytes por item vale mais que um UAF.
std::size_t consume_items(const std::vector<std::uint64_t>& ids) {
    inventory_view view{};
    if (!resolve(view).empty()) return 0;
    const auto count = read<int>(view.cache + 8);
    const auto objects = read<std::uintptr_t>(view.cache + 0x10);
    if (count < 0 || count > 20000 || (count && !objects)) return 0;
    std::vector<std::uintptr_t> victims;
    for (int i = 0; i < count; ++i) {
        const auto object = read<std::uintptr_t>(objects + i * 8);
        if (!object || read<std::uintptr_t>(object) != view.base + item_vtable) continue;
        const auto id = read<std::uint64_t>(object + 0x10);
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) victims.push_back(object);
    }
    std::size_t removed{};
    for (const auto object : victims) {
        const auto id = read<std::uint64_t>(object + 0x10);
        if (memory::call_vfunc<std::uintptr_t>(view.cache, 3, object) != object) continue;
        // 4o argumento = tipo do evento: sub_181176E20 so tira o item da lista com 4
        // (igual o SOCreated do apply). Sem ele o item sai do SOC e fica na tela.
        memory::call_vfunc<void>(view.inventory, 2, &view.owner, object, 4);
        std::erase_if(added, [&](const auto& entry) { return entry.second.object == object || entry.second.id == id; });
        ++removed;
    }
    if (removed) note_loadout_change();
    return removed;
}

void consume_to(const std::vector<std::uint64_t>* ids, std::size_t* result) { *result = consume_items(*ids); }
bool guarded_consume(const std::vector<std::uint64_t>* ids, std::size_t* result) {
    __try { consume_to(ids, result); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void apply_to(const local_item* item, std::string* result) { *result = apply(*item); }
bool guarded_apply(const local_item* item, std::string* result) {
    // No C++ objects in this SEH frame (manual-mapped module).
    __try { apply_to(item, result); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guarded_probe() {
    __try { probe(); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void lookup_to(std::uint64_t id, std::int16_t* result) { *result = lookup_definition(id); }
bool guarded_lookup(std::uint64_t id, std::int16_t* result) {
    __try { lookup_to(id, result); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
}

bool request(const entry& item) {
    // Validate against the immutable catalog; UI/queue cannot inject arbitrary definitions.
    const auto& catalog = g_econ_item_system.equipment_items();
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const entry& e) {
        return e.type == item.type && e.def == item.def && e.kit == item.kit;
    });
    if (found == catalog.end()) return false;
    std::lock_guard lock(mutex);
    if (native_fault) return false;
    // Pedido que so esta esperando o inventario pode ser trocado por um novo.
    if (busy || (pending && !waiting)) return false;
    pending = local_item{.item = *found};
    waiting = false;
    message = "Adding item...";
    return true;
}
bool submit_skin(local_item item) {
    if (!item.skin || item.item.def <= 0 || (item.team != 2 && item.team != 3) ||
        item.slot < 0 || item.slot >= 57 || item.attributes.size() > 64 || item.fingerprint.empty()) return false;
    std::lock_guard lock(mutex);
    if (native_fault || busy || (pending && !waiting)) return false;
    pending = std::move(item);
    waiting = false;
    message = "Adding item...";
    return true;
}
bool request_pet(int pet_id, int stage, std::uint32_t seed, std::function<void(std::uint64_t)> on_added) {
    if (pet_id < 1 || pet_id > 5 || stage < 0 || stage > 3) return false;
    local_item item{};
    item.item.def = 4681;          // "pet" (flexible_loadout_slot pet, noteam)
    item.item.rarity = 3;
    item.skin = true;              // chave = fingerprint: cada combinacao vira um item
    item.team = 0;                 // noteam
    item.slot = 57;                // LOADOUT_SLOT_PET (o parser do catalogo nao le flexible_loadout_slot)
    // Validade da racao bem no futuro, senao o vanity mostra "precisa de comida".
    const auto expiry = static_cast<std::uint32_t>(std::time(nullptr) + 5ll * 365 * 24 * 3600);
    item.attributes = { { 296, static_cast<std::uint32_t>(pet_id) }, { 268, static_cast<std::uint32_t>(stage) },
                        { 313, seed }, { 303, expiry } };
    item.fingerprint = "pet:" + std::to_string(pet_id) + ":" + std::to_string(stage) + ":" + std::to_string(seed);
    item.on_added = std::move(on_added);
    std::lock_guard lock(mutex);
    if (native_fault || busy || (pending && !waiting)) return false;
    pending = std::move(item);
    waiting = false;
    message = "Adding pet...";
    return true;
}
bool submit_restore(std::vector<local_item> items) {
    std::lock_guard lock(mutex);
    if (native_fault) return false;
    for (auto& item : items) {
        if (!item.skin || item.item.def <= 0 || item.attributes.size() > 64 || item.fingerprint.empty()) continue;
        if (item.equip && ((item.team != 2 && item.team != 3) || item.slot < 0 || item.slot >= 57)) continue;
        if (restores.size() >= 512) break;
        item.restore = true;
        restores.push_back(std::move(item));
    }
    return true;
}
std::size_t restores_pending() { std::lock_guard lock(mutex); return restores.size(); }
std::uint32_t inventory_generation() { return generation; }
bool inventory_settled() {
    return inventory_ready && clock::now() - count_changed >= std::chrono::seconds(2);
}
bool equipping_locally() { return self_equip.load(); }
std::int16_t item_definition(std::uint64_t id) {
    if (!id) return 0;
    // Item default do jogo: 0xF... | (paint << 16) | def (ver o equip nativo).
    if (id >> 60 == 0xf) return static_cast<std::int16_t>(id & 0xffff);
    std::int16_t result{};
    return guarded_lookup(id, &result) ? result : 0;
}
std::size_t consume(const std::vector<std::uint64_t>& ids) {
    {
        std::lock_guard lock(mutex);
        if (busy || native_fault) return 0;
    }
    std::size_t removed{};
    if (!guarded_consume(&ids, &removed)) {
        logging::console::print("[equipment] consuming {} items faulted", ids.size());
        return 0;
    }
    logging::console::print("[equipment] consumed {}/{} local items", removed, ids.size());
    return removed;
}
std::vector<std::uint64_t> take_fresh() {
    std::lock_guard lock(mutex);
    return std::exchange(fresh, {});
}
bool idle() { std::lock_guard lock(mutex); return !busy && !pending; }
bool failed() {
    std::lock_guard lock(mutex);
    return !message.empty() && !message.starts_with("Adding") && !message.starts_with("Added and equipped");
}
std::string status() { std::lock_guard lock(mutex); return message; }
void tick() {
    std::optional<local_item> work;
    bool restoring{}, retrying{};
    {
        std::lock_guard lock(mutex);
        if (busy) return;
        // Pedido do usuario sempre antes da fila de restauracao.
        if (pending) {
            if (!waiting || clock::now() >= wait_retry) { work = std::move(pending); pending.reset(); retrying = waiting; }
        } else if (!restores.empty() && !native_fault && clock::now() >= restore_hold) {
            work = std::move(restores.front()); restores.pop_front(); restoring = true;
        }
        if (work) busy = true;
    }
    if (!work) {
        if (const auto now = clock::now(); now >= next_probe) {
            next_probe = now + std::chrono::seconds(1);
            if (!guarded_probe()) inventory_ready = false;
        }
        return;
    }
    std::string result;
    const bool completed = guarded_apply(&*work, &result);
    if (!completed) result = "Inventory operation failed. Restart the game before trying again.";
    const bool stalled = completed && not_ready(result);
    // Nova tentativa que continua esperando: nao repete a linha a cada segundo.
    if (!(retrying && stalled))
        logging::console::print("[equipment] {}def={} kit={} team={} slot={}: {}{}", restoring ? "restore " : "",
            work->item.def, work->item.kit, work->team, work->slot, result,
            stalled && !restoring ? " (queued; retrying every 1 s)" : retrying ? " (after waiting for the inventory)" : "");
    bool notify{};
    {
        std::lock_guard lock(mutex);
        const auto now = clock::now();
        native_fault = !completed;
        if (restoring) {
            // Inventario ainda subindo: tenta o mesmo item de novo em 1 s.
            if (stalled) {
                restore_hold = now + std::chrono::seconds(1);
                restores.push_front(std::move(*work));
            }
        } else if (stalled) {
            // Antes o pedido morria aqui com "Try again" e o menu nao mostra o
            // status: o clique parecia nao fazer nada. Agora fica na fila.
            if (!waiting) { waiting = true; wait_deadline = now + k_wait_limit; }
            if (now < wait_deadline) {
                wait_retry = now + std::chrono::seconds(1);
                pending = std::move(*work);
                message = "Waiting for the CS2 inventory (the game is not connected to the CS2 network yet)...";
                if (now >= wait_notice) { wait_notice = now + std::chrono::minutes(1); notify = true; }
            } else {
                waiting = false;
                message = "CS2 inventory unavailable: the game is not connected to the CS2 network. Add the item again when your inventory loads.";
                logging::console::print("[equipment] def={} kit={}: gave up after {} min without the game inventory",
                    work->item.def, work->item.kit, std::chrono::duration_cast<std::chrono::minutes>(k_wait_limit).count());
            }
        } else { waiting = false; message = std::move(result); }
        busy = false;
    }
    // Fora do mutex: popup() pega o lock do inventory_skins.
    if (notify)
        popup("Skin Changer", "The CS2 inventory is offline: the game is not connected to the CS2 network yet. "
            "Your item is queued and will be added automatically as soon as the inventory loads.");
}
}
