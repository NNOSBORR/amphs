#pragma once

// ─── Material glow (skin editor > material glow) ───────────────────────────────
// Lamina da faca acesa por MATERIAL, igual o video de referencia (changer russo):
// a faca e 1 material/draw, mas a lamina e uma ilha de UV propria em todas as
// facas stock, entao texturas pintadas no espaco de UV acendem SO a lamina
// (degrade ate a ponta, contorno serrilhado, fio fino...).
//
// Como desenha: o hook de generate_primitives do chams (player.chams.cpp,
// apply_viewmodel) emite a faca do HUD (C_CS2HudModelWeapon) mais 1-4 vezes com
// materiais csgo_effects (aditivo ou blend) — mesmo caminho do overlay de chams,
// entao convive com o chams de arma do usuario. Mascaras: g_tMask1..3 (.r,
// multiplicam); cor/brilho/animacao pela cor do primitive (sem material novo
// por frame).
//
// Texturas: tools/skinfx/blade_glow.py mede a lamina de cada faca e embute
// campos compactos (skin_glow_pack.hpp, ~0,5 MB); skin_glow_gen.hpp refaz as
// texturas 512x512 num worker e grava csgo/materials/chams/glow/*.vtex_c. Precache
// e criacao de material SO na thread do jogo (on_frame_stage_notify, stage 7).
// Materiais morrem com o mapa: on_level_shutdown zera o cache.
//
// Arma (ou faca com modelo custom): sem mascara de lamina -> modo "generico"
// (modelo inteiro, bordas por fresnel).
//
// Shader (skin_effect::shader, 10-11): mais um passe csgo_effects com g_tColor =
// marcador do shader material (materials/chams/shader/sky_NN.vtex); o hook de
// PSSetShaderResources do sky_shader troca o SRV pela textura renderizada ao vivo.
// Faca: mascara da lamina (cov) ou faca inteira; arma: modelo inteiro. Desenha
// ANTES das passes do glow (o glow soma por cima).
// ──────────────────────────────────────────────────────────────────────────────

#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>

#include <external/xdraw/xdraw.hpp>
#include <core/features/changer/skin_glow_presets.hpp>

namespace features::changer {

	class skin_glow
	{
	public:
		static constexpr int k_max_passes{ 5 };  // 4 do preset de glow + 1 do shader

		struct draw_pass
		{
			std::uintptr_t material{};
			xdraw::color color{};
			int order{};
		};

		// thread do jogo
		void on_frame_stage_notify( );
		void on_level_shutdown( );

		// threads de render (generate_primitives): essa entidade do HUD tem glow agora?
		[[nodiscard]] bool wants( std::uintptr_t owner_entity ) const;
		// passes deste frame (cor animada ja calculada); devolve quantas
		[[nodiscard]] int passes( std::uintptr_t owner_entity, draw_pass* out, int max ) const;

	private:
		enum class tex_state : int { idle = 0, building, written, ready, failed };

		struct published
		{
			std::uintptr_t hud{};
			int preset{ -1 };
			int count{};
			std::uintptr_t materials[ k_max_passes ]{};
			std::uint32_t c1{}, c2{};
			float brightness{ 1.0f };
			float speed{ 1.0f };
			std::uintptr_t shader_material{};
			float shader_opacity{};
			bool shader_additive{}; // blend "add": a opacidade vai no RGB (o blend aditivo ignora o alpha)
		};

		struct wanted
		{
			std::uintptr_t hud{};
			std::int16_t def{};
			int knife{ -1 };     // indice em skin_glow_pack::k_knives, -1 = generico
			int preset{ -1 };
			int speed_level{ 1 };
			std::uint32_t c1{}, c2{};
			float brightness{ 1.0f };
			float speed{ 1.0f };
			int shader{ -1 };     // indice em shader_materials::k_slots, -1 = sem shader
			int shader_blend{};   // 0 cobre, 1 soma
			int shader_area{};    // faca: 0 lamina, 1 inteira
			float shader_opacity{ 1.0f };
		};

		void kick_textures( int knife );
		[[nodiscard]] bool textures_ready( int knife );
		[[nodiscard]] std::uintptr_t material_for( int knife, int preset, int pass, int speed_level );
		[[nodiscard]] std::uintptr_t shader_material_for( int knife, int shader, int blend );
		// slot 0 = arma do HUD (1a pessoa), 1 = painel de preview do menu (editor de skin)
		[[nodiscard]] wanted resolve( std::uintptr_t entity, std::int16_t def, int team );
		void publish( int slot, const wanted& w, bool ready );

		mutable std::mutex m_mutex{};
		published m_pub[ 2 ]{};
		std::atomic<std::uintptr_t> m_hud[ 2 ]{};
		// ultimo publish (ms steady): o FSN para de rodar sem local valido -> estado velho expira
		std::atomic<std::int64_t> m_stamp_ms[ 2 ]{};

		// thread do jogo
		std::unordered_map<std::uint32_t, std::uintptr_t> m_materials{};
		int m_created{};
		std::uint64_t m_log_key[ 2 ]{ ~0ull, ~0ull };
	};

} // namespace features::changer
