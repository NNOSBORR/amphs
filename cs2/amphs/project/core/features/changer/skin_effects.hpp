#pragma once

// â”€â”€â”€ Skin particle effects â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// Particula na faca/arma/luva em primeira pessoa (pedido "particle effects on
// skins", video de faca com lamina brilhando). Config por skin no editor de
// skin (settings::g_changer.skin_effects, def + time).
//
// Tres modos de nascimento (tools/skinfx/generate.py, skinfx_<estilo>_<modo>):
//  blade  - faca: CP6..CP21 presos no C_CS2HudModelWeapon com offset LOCAL
//           (matriz do AddControlPoint) nos pontos da lamina medidos offline
//           (skin_effects_blades.hpp). So a lamina acende.
//  mesh   - malha inteira do CP0 (CreateOnModel m_bUseMesh): arma "em volta",
//           faca inteira e luvas (C_CS2HudModelArms).
//  muzzle - arma: CP1 no attachment de cano ("muzzle_flash"; "muzzle_flash2" = ponta do
//           silenciador na USP-S/M4A1-S com silenciador).
// Armas (area do skin_effect, gravado): 0 = cano, 2 = contorno (vpcf do modo blade com o contorno
// lateral da arma, skin_effects_gun_outlines.hpp), 3 = os dois; 1 = "cano" da config v2-v7 (le
// como cano). want::gun_area (interno) = 0 cano / 1 contorno / 2 os dois. Tudo preso pelo motor
// (attachment + matriz local, PATTACH_POINT_FOLLOW) como as facas: sem atraso.
// As particulas andam junto com a arma (C_OP_PositionLock nos CPs presos com
// PATTACH_ROOTBONE_FOLLOW (9) no osso raiz: a entidade do HUD fica no OLHO,
// a arma e bonemerged; RigidAttachToCP sumia com tudo); sem isso
// ficavam no mundo e se espalhavam pela tela quando a camera girava.
//
// CP2 = cor 0..255, CP3.x = densidade, CP4.x = tamanho (sempre setar: CP nao
// setado le 0 = sem emissao / invisivel).
//
// Knife trail (skin_effect::trail, so faca): rastro da lamina seguindo a animacao real de cada
// faca, todo por particula do motor (sem overlay). CPs proprios (generate.py "knife trail"):
// CP3 = (gate de emissao 0..1, vida em s), CP4.x = largura, CP5 = OLHO (absorigin_follow no HUD
// weapon, que fica no olho) onde as particulas ficam presas, CP6..13 = linha central da lamina
// presa pelo motor como o contorno. O gate vem da velocidade da ponta vista do olho (parado = 0).
// â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

#include <cstdint>
#include <string>
#include <utilities/math/math.hpp>
#include <core/features/changer/skin_effects_blades.hpp>
#include <core/features/changer/skin_effects_blade_attachments.hpp>
#include <core/features/changer/skin_effects_gun_outlines.hpp>
#include <core/features/changer/skin_effects_blade_spines.hpp>

namespace features::changer {

	class skin_effects
	{
	public:
		// nomes na ordem do STYLES de tools/skinfx/generate.py (indice persistido)
		static constexpr const char* k_style_names[ ]{ "glow", "flames", "electric", "sparks", "smoke", "stars", "aura", "rim", "plasma", "lightning", "neon", "pulse", "scan", "embers", "frost", "void", "rainbow", "inferno", "spikes" };
		static constexpr int k_style_count{ static_cast< int >( sizeof( k_style_names ) / sizeof( k_style_names[ 0 ] ) ) };
		static constexpr int k_glow_style{ 0 };
		static constexpr int k_aura_style{ 6 };
		// plasma (8) tambem liga a camada glow sempre (nucleo grosso + lamina acesa por baixo)
		static constexpr int k_plasma_style{ 8 };

		// knife trail (so faca): nomes na ordem do TRAILS de tools/skinfx/generate.py (skin_effect::trail,
		// indice persistido). Efeito proprio (skinfx_trail_<nome>), roda junto com qualquer estilo.
		static constexpr const char* k_trail_names[ ]{ "line", "slash" };
		static constexpr int k_trail_count{ static_cast< int >( sizeof( k_trail_names ) / sizeof( k_trail_names[ 0 ] ) ) };

		// faca = contorno da lamina; arma = cano (malha inteira e luvas foram removidas a pedido)
		enum mode : int { blade = 0, muzzle = 1, mode_count = 2 };

		void on_frame_stage_notify( );
		// stage 12 depois do FSN: reposiciona os CPs da arma (menos atraso)
		void on_render_stage( );
		void on_level_shutdown( );

	private:
		static constexpr std::uint32_t k_invalid{ 0xffffffffu };

		// ── armas (cano / contorno), skin_effects.cpp "armas" ──────────────────
		// kind de cada efeito de arma
		enum gun_kind : std::uint8_t { gun_contour = 0, gun_contour_b, gun_contour_glow, gun_muzzle, gun_muzzle_glow };
		static constexpr int k_gun_effects{ 10 }; // 2 partes (dual berettas) x 5 kinds

		struct gun_effect
		{
			std::uint32_t handle{ k_invalid };
			std::uint8_t part{};
			std::uint8_t kind{};
			bool bound{};                  // CPs presos pelo motor (senao place_gun poe a mao)
		};


		struct slot
		{
			std::uintptr_t target{};  // entidade onde as particulas estao presas
			std::uintptr_t source{};  // arma do mundo (ou pawn, nas luvas): identifica a troca
			std::int16_t def{};
			int style{ -1 };
			bool glow{};
			int mode{ -1 };
			// um par de efeitos por lamina (shadow daggers = 2 laminas)
			std::uint32_t main[ 2 ]{ k_invalid, k_invalid };
			std::uint32_t glow_layer[ 2 ]{ k_invalid, k_invalid };
			std::uint64_t retry_ms{};
			bool is_weapon{};
			const skin_effect_blades::blade* blades[ 2 ]{}; // skin_effects_blades.hpp
			int blade_count{};
			// lamina presa pelo motor (attachment + offset, PATTACH_POINT_FOLLOW): o place()
			// nao mexe mais nos CPs dela (skin_effects.cpp, k_engine_bound_blades)
			bool bound[ 2 ]{};
			// portador (lamina sem attachment no proprio osso: navaja): attachment do cabo usado e
			// a posicao do 1o ponto do contorno no espaco do cabo no ultimo bind
			const skin_effect_blade_attachments::attachment* carrier[ 2 ]{};
			math::vector3 carried_sig[ 2 ]{};
			bool mirrored{};               // pawn canhoto (m_bLeftHanded) na criacao = callback canhoto do HUD weapon ligado
			// sinal da escala do osso usado no bind de cada lamina (canhoto: muda -> rebind)
			float bound_sign[ 2 ]{};
			const float* muzzle{};         // (sem uso desde o cano preso pelo motor)
			float root_in_model[ 3 ]{};    // osso raiz no espaco do modelo
			// armas: efeitos de cano/contorno (gun_effect) + chave da troca
			bool is_gun{};
			int gun_area{ -1 };
			bool gun_silencer{};
			const skin_effect_gun_outlines::gun* guns[ 2 ]{};
			int gun_count{};
			gun_effect gun[ k_gun_effects ]{};
			float gun_sign[ 2 ]{};         // sinal do osso de cada parte no bind (canhoto: muda -> rebind)
			// knife trail: um efeito por lamina, CP6..13 = linha central (skin_effects_blade_spines.hpp)
			// presos pelo motor junto com a lamina (bind_knife), CP0/CP5 = olho
			int trail_style{ -1 };
			std::uint32_t trail[ 2 ]{ k_invalid, k_invalid };
			const skin_effect_blade_spines::spine* spines[ 2 ]{};
			// gate da emissao: ponta da lamina no espaco do olho no frame anterior
			math::vector3 tip_eye[ 2 ]{};
			bool tip_eye_ok[ 2 ]{};
			std::uint64_t tip_us{};
			std::uint64_t trail_hold_us[ 2 ]{};
		};

		struct want
		{
			std::uintptr_t target{};
			std::uintptr_t source{};
			std::int16_t def{};
			int style{ -1 };
			bool glow{};
			int mode{};
			std::uint32_t color{};
			float size{};
			float density{};
			bool is_weapon{};
			std::string model{};
			const skin_effect_blades::blade* blades[ 2 ]{};
			int blade_count{};
			const float* muzzle{};
			float root_in_model[ 3 ]{};
			math::vector3 eye{};
			math::vector3 eye_angles{};    // so pro log do trail (C_CSPlayerPawn::m_angEyeAngles)
			bool left_handed{};            // C_CSPlayerPawn::m_bLeftHanded (viewmodel canhoto)
			bool left_handed_known{};
			// armas
			bool is_gun{};
			int gun_area{};                // 0 cano, 1 contorno, 2 os dois (skin_effect::area)
			bool gun_silencer{};           // C_CSWeaponBase::m_bSilencerOn (so modelos com silenciador)
			const skin_effect_gun_outlines::gun* guns[ 2 ]{};
			int gun_count{};
			// knife trail
			int trail{ -1 };
			std::uint32_t trail_color{};
			float trail_width{};
			float trail_length{};
			const skin_effect_blade_spines::spine* spines[ 2 ]{};
		};

		void update_trail_cps( slot& s, const want& w, std::uintptr_t manager );
		void update_gun( slot& s, const want& w, std::uintptr_t manager );
		int bind_gun( slot& s, std::uintptr_t manager );
		void bind_knife( slot& s, std::uintptr_t manager );
		void place_gun( const slot& s, std::uintptr_t manager );
		std::uint32_t create_effect( int style, int mode, std::uintptr_t target, std::uintptr_t manager );

		void update_slot( slot& s, const want& w, std::uintptr_t manager );
		void release( slot& s, std::uintptr_t manager );
		void place( const slot& s, std::uintptr_t manager );

		slot m_weapon{};
		std::uint32_t m_precached[ 2 ]{}; // bit por arquivo (estilo*3+modo) ja precacheado
		std::uint32_t m_precached_trail{}; // bit por knife trail
	};

} // namespace features::changer
