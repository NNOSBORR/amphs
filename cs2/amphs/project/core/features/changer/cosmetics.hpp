#pragma once

#include <cstdint>
#include <core/settings.hpp>

// ─── stickers e chaveiro (charm) ─────────────────────────────────────────────
// Ambos vivem como ATRIBUTOS do C_EconItemView, nao como campos do schema. O
// jogo monta o composite material da arma lendo essa lista, entao escrever os
// atributos certos e o suficiente pro sticker aparecer — nao existe "fallback"
// de sticker como existe pra paint kit (m_nFallbackPaintKit).
//
// Nomes dos atributos conferidos nas strings da client.dll de 2026-09-07:
//   "sticker slot N id" | "wear" | "scale" | "rotation" | "offset x/y" | "schema"
//   "keychain slot 0 id" | "offset x/y/z" | "seed"
//
// ⚠️ id/schema/seed sao atributos INTEIROS: o valor vai no campo float como os
// BITS CRUS do int (bit_cast), nao como conversao numerica. Escrever 4.0f num
// "sticker slot 0 id" nao pede o sticker 4, pede o sticker 0x40800000.
namespace features::changer::cosmetics {
	using saved_attributes = std::vector<std::pair<std::string, std::uint32_t>>;
	bool capture(std::uintptr_t item_view, saved_attributes& out);
	bool restore(std::uintptr_t item_view, const saved_attributes& attributes);

	// Tamanho da lista viva de atributos do item view (-1 = lista invalida). So diagnostico.
	[[nodiscard]] int attribute_count( std::uintptr_t item_view );

	enum class attribute_scope { attachments, live_weapon, preview_stickers };
	// Same typed attributes for native inventory objects and live item views.
	// def = arma do item: decide a referencia de posicao dos adesivos (sticker_markup.hpp).
	std::vector<std::pair<int, std::uint32_t>> inventory_attributes(const settings::changer::applied_skin& skin, std::int16_t def = 0);

	// Aplica no item view os atributos de todos os stickers ativos + chaveiro,
	// e remove os slots que ficaram desligados. Nao rebuilda material: quem chama
	// decide quando pagar o custo do rebuild (ver guns::rebuild_paint).
	void apply( std::uintptr_t item_view, const settings::changer::applied_skin& skin, attribute_scope scope = attribute_scope::attachments );

	// Remove todo atributo de sticker/chaveiro do item view.
	void clear( std::uintptr_t item_view );

	// Algum adesivo com posicao livre (offset/schema) no item view. O regen da arma
	// so soma deslocamento/rotacao dos atributos com o byte "stickers ja montados"
	// em 0 (guns.cpp rebuild_paint).
	[[nodiscard]] bool has_free_placement( std::uintptr_t item_view );

	// Compara o ESTADO REAL do item view com o desejado. Igual ao resto do
	// changer, o cache por handle nao ve o jogo resetar atributos (respawn, GC),
	// entao a guarda tem que ler o jogo — nao o cache.
	[[nodiscard]] bool matches( std::uintptr_t item_view, const settings::changer::applied_skin& skin, bool pending_keychain = false, attribute_scope scope = attribute_scope::attachments );

	// Paint kit/seed/wear (atributos 6/7/8) da arma viva iguais ao skin. O jogo
	// reinicializa a lista do item view em update de inventario/loadout sem mexer
	// nos fallbacks: o composite sai default, o chaveiro (entidade) continua.
	[[nodiscard]] bool paint_matches( std::uintptr_t item_view, const settings::changer::applied_skin& skin );

	// true quando o skin pede sticker/chaveiro que o item view ainda nao tem.
	// Usado pra decidir rebuild do composite sem reaplicar tudo todo frame.
	[[nodiscard]] bool needs_rebuild( std::uintptr_t item_view, const settings::changer::applied_skin& skin );

	// ── chaveiro: a parte que NAO e atributo ─────────────────────────────────
	// Sticker some no composite material; chaveiro nao — ele e uma ENTIDADE
	// separada pendurada na arma. Escrever "keychain slot 0 id" e necessario mas
	// nao suficiente: sem recriar a entidade e invalidar o addon do viewmodel, o
	// atributo fica lá e nada aparece. Era por isso que o adesivo aplicava e o
	// chaveiro nao.
	//
	// Sequencia (mesma do ChadWare2, validada por eles in-game):
	//   1. no apply normal, zerar o id  -> o refresh de material nao ve o charm
	//   2. numa passada DEPOIS (deferred), restaurar o id
	//   3. chamar AddKeyChainEntity na arma
	//   4. invalidar o addon "keychain" do C_CS2HudModelWeapon
	bool set_keychain_id( std::uintptr_t item_view, int id );

	// Recria a entidade do chaveiro na arma. Passo 3.
	void add_keychain_entity( std::uintptr_t weapon, std::uintptr_t item_view );

	// Limpa o addon de chaveiro do modelo de HUD pra ele ser remontado. Passo 4.
	// hud_weapon vem do find_hud_model_weapon do changer.
	void invalidate_hud_keychain( std::uintptr_t hud_weapon, std::uintptr_t world_weapon );

} // namespace features::changer::cosmetics
