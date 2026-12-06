#pragma once
#include <core/features/changer/equipment_catalog.hpp>
#include <core/settings.hpp>
#include <functional>

namespace features::changer::equipment {
// UI submits values only. All engine operations run on the game thread.
bool request(const entry& item);
bool request_skin(std::int16_t def, const settings::changer::applied_skin& skin, int team);
bool local_skin(std::uint64_t id, settings::changer::applied_skin& skin);
// Item de skin que NOS adicionamos nesta sessao. Sobrevive ao reset do registry
// (troca de cache/owner, GC reenviando): sumir dele nao e equip do usuario.
bool is_local_item(std::uint64_t id);
// Pet local (def 4681 "pet"): pet_id = pet_definitions (1 ovo, 2 pintinho,
// 3 catalana, 4 silkie, 5 polish), stage = "upgrade level" 0..3, seed = cor.
// on_added roda na thread do jogo com o id do item novo (nao roda se ja existia).
bool request_pet(int pet_id, int stage, std::uint32_t seed, std::function<void(std::uint64_t)> on_added);
void install_unlock();
void shutdown();
// ── estado do inventario local (equipment.cpp, thread do jogo) ──────────────
// Sobe quando o cache de itens troca ou os nossos itens somem dele (GC recarregou).
std::uint32_t inventory_generation();
// Cache pronto e sem mudar de tamanho ha 2 s (fim do reenvio do GC).
bool inventory_settled();
std::size_t restores_pending();
// true durante o equip nativo que NOS chamamos (o detour ignora).
bool equipping_locally();
// def do item no cache (ou do item default 0xF...); 0 = nao achou
std::int16_t item_definition(std::uint64_t id);
// Itens que o usuario acabou de adicionar: o Panorama marca "New".
std::vector<std::uint64_t> take_fresh();
// Remove itens locais do cache (contrato de troca). Devolve quantos sairam.
std::size_t consume(const std::vector<std::uint64_t>& ids);
// ── contrato de troca local (inventory_skins.cpp) ───────────────────────────
// Scripts Panorama pendentes (avisos) e se o proximo "New" e resultado de troca.
std::vector<std::string> take_scripts();
bool take_craft_reveal();
// ── inventory_skins.cpp ─────────────────────────────────────────────────────
// Equips feitos no inventario do jogo, persistencia da colecao e recriacao dos
// itens locais. Thread do jogo, logo depois do tick().
void inventory_tick();
std::size_t owned_count();
// Esquece a colecao salva (os itens ja criados ficam ate o jogo recarregar).
void clear_owned();
bool idle();
bool failed();
std::string status();
void tick();
}
