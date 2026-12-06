#pragma once

// Custom colors por skin: cada cor PROPRIA do skin vira um picker.
//
// RE dos VPKs (2026-10-01, ver memoria amphs-paintkit-colors-coverage):
//  - slot:    g_vColor0..3 que o csgo_customweapon.vfx le no estilo do kit
//             (solid/hydro/spray/anodized/patina/gunsmith). Vai como loose var
//             COLOR4 no econ_instance. Kits "standalone" (exposed_params
//             copiado DEPOIS do econ_instance) ganham um re-apply do
//             econ_instance pelo hook do executor de mutators do composite.
//  - pattern: cores reais da textura de pattern (custom paint, gunsmith,
//             patina). Paleta detectada por k-means (paintkit_recolor.hpp),
//             recolor gera um vtex_c novo em csgo/materials/amphs_pk e entra no
//             composite como loose var RESOURCE_TEXTURE "g_tPattern".
//  - glove:   canais g_vColorTint1..8 (luvas legacy) ou g_vId1..8Color
//             (volatile_02), pelo resolver.
// O que cada picker pinta vem de paintkit_table.hpp (gerado offline) + paleta.

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace features::changer::recolor {
	struct image;
}

namespace features::changer {

	class paintkit_colors
	{
	public:
		// CompositeMaterialInputLooseVariable_t (schema client.dll 2026-10-01)
		static constexpr int k_var_type_color4{ 9 };
		static constexpr int k_var_type_texture{ 13 };
		static constexpr std::size_t k_loose_var_size{ 0x288 };
		static constexpr std::size_t k_offset_name{ 0x00 };
		static constexpr std::size_t k_offset_type{ 0x40 };
		static constexpr std::size_t k_offset_color{ 0x8C };
		static constexpr std::size_t k_offset_resource_material{ 0x98 };   // CResourceName
		static constexpr std::size_t k_offset_texture_content{ 0x178 };    // CUtlString
		static constexpr std::size_t k_offset_texture_runtime{ 0x180 };    // CResourceName
		static constexpr std::size_t k_offset_texture_type{ 0x268 };       // INPUT_TEXTURE_TYPE_COLOR = 2
		static constexpr std::size_t k_resource_name_flags{ 0x04 };        // CBufferString alloc/flags
		static constexpr std::uint32_t k_resource_name_inline{ 0xC00000C8 }; // valor do ctor nativo
		static constexpr int k_texture_type_color{ 2 };

		static constexpr int k_max{ 8 };

		enum class picker_kind : std::uint8_t
		{
			slot,    // g_vColor<index>
			pattern, // cluster <index> da paleta do pattern
			glove    // canal de luva <index> (0..7)
		};

		struct layout
		{
			int count{};
			std::array<picker_kind, k_max> kind{};
			std::array<std::uint8_t, k_max> index{};
			std::array<std::uint32_t, k_max> defaults{};
			bool pending{};          // paleta do pattern ainda sendo lida
			bool known{};            // kit esta na tabela
			bool standalone{};       // kit com exposed_params (re-apply do econ_instance)
			const char* pattern{};   // resource ".vtex" do pattern, se houver
			const char* mechanism{}; // texto curto pro log/UI
		};

		// Quantas cores o skin tem e o que cada uma pinta. Dispara (uma vez) a
		// leitura da paleta do pattern em worker; enquanto isso pending = true.
		[[nodiscard]] static layout layout_for( std::int16_t def_index, int paint_kit_id );

		// 0xFFFFFFFF = "cor original" (nao sobrescreve). O UI nunca grava esse
		// valor numa cor escolhida (branco puro vira 0xFFFFFFFE).
		static constexpr std::uint32_t k_unset{ 0xFFFFFFFFu };

		// Incrementa quando um vtex recolorido fica pronto: guns/knives/preview
		// remontam o composite pra pegar a textura nova.
		[[nodiscard]] static std::uint32_t pattern_generation( );

		// So o preview: pattern_generation + um "settle" ~350 ms depois da
		// ultima textura pronta. O precache volta antes da textura estar
		// residente (0 ms pra 3,6 MB), entao o build imediato do preview podia
		// pegar a textura vazia/velha; esse segundo build garante a cor final.
		// Separado pra nao remontar arma/faca viva de novo.
		[[nodiscard]] static std::uint32_t preview_generation( );

		// A textura do pattern mudou por fora das cores (desenho do usuario,
		// skin_paint): sobe a geracao pra arma/faca/preview com custom colors
		// remontarem e pedirem a textura da revisao nova.
		static void invalidate( );

		// Editor de desenho: pixels do pattern do kit em size x size (RGBA, alpha
		// 255), lidos do VPK num worker. 0 = kit sem pattern proprio (nada pra
		// desenhar em cima), 1 = lendo, 2 = pronto (out preenchido), 3 = falhou.
		[[nodiscard]] static int pattern_pixels( int paint_kit_id, int size, std::shared_ptr<const recolor::image>& out );

		// Paleta de luva por canal (para glove_tint_registry::publish).
		struct glove_palette
		{
			std::array<std::uint32_t, 8> color{};
			std::uint8_t mask{};
		};
		[[nodiscard]] static glove_palette glove_palette_for( int paint_kit_id, const std::uint32_t* colors, int count );

		// Instala os midhooks (regen / arma+faca / luva) e o resolver. Idempotente.
		void install( );
		void clear_glove_palettes( );

		// Thread do jogo (frame stage): precache das texturas recoloridas que o
		// worker gravou. So depois disso elas entram no composite.
		void on_game_frame( );

		// Weapon colors are resolved exclusively from the build's item view.
		// Glove-only build sites may use the selected glove when unavailable;
		// there is no fallback to the currently held weapon.
		void inject_at( void* vec, std::uintptr_t item_view, bool allow_glove_fallback = false );

		// Cada rebuild explicito do changer (guns/knives rebuild_paint) sobe a
		// geracao do def: entra na loose var amphs_model_key e muda a chave do
		// cache do CCompositeMaterialManager. Sem isto o job do rebuild acha a
		// chave no cache (estado 0, sub_1814E5E80) e entrega o composite ANTIGO
		// sem montar nada — e a entrega renova o timestamp, entao um composite
		// ruim nunca e despejado (RE 10-24).
		void bump_build_generation( std::uint16_t def );
		[[nodiscard]] std::uint32_t build_generation( std::uint16_t def ) const;

	private:
		bool m_installed{};
		static constexpr std::size_t k_generation_slots{ 1024 };
		std::array<std::uint8_t, k_generation_slots> m_build_generation{};
	};

	inline paintkit_colors g_paintkit_colors{};

} // namespace features::changer
