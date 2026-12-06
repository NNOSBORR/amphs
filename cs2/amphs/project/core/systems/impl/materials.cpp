#include <pch/pch.hpp>
#include <core/features/esp/history_material.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <protection/game_addresses.hpp>
#include "../systems.hpp"
#include "../material_presets.hpp"
#include "rose_warp_frames.hpp"
#include "prism_vortex_frames.hpp"
#include "prism_vortex_blobs.hpp"
#include "hq_textures_blobs.hpp"
#include <core/features/world/shader_materials_table.hpp>
#include <core/features/world/sky_shader.hpp>
#include <chrono>
#include <map>
#include <utilities/game_path.hpp>
#include <amphs_weed.hpp>
#include <amphs_dissolve_noise.hpp>
#include <amphs_galaxy_nebula_png_f5bc6f79.hpp>
#include <amphs_galaxy_stars_png_399b72c6.hpp>

namespace systems {

	namespace detail {
		struct wire_color_slot {
			std::uintptr_t material{};
		};
		std::mutex wire_color_mutex;
		std::map<std::uint64_t, wire_color_slot> wire_colors;
		std::mutex clone_creation_mutex;
		unsigned wire_color_logs{};
		std::atomic_uint clone_logs{};

		// Native tools_wireframe supports Default/CsgoForward, skinned geometry,
		// F_NO_ZTEST (not F_DISABLE_Z_BUFFERING). Its COLOR0 input multiplies the
		// instance tint, so player meshes require a separate uniform RGBA override.
		// Zero bias keeps the visible wire at the same wall boundary as the mesh.
		static constexpr char wireframe[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "tools_wireframe.vfx"
				F_WIREFRAME = 1
				F_TRANSLUCENT = 1
				F_ALPHA_TEST = 0
				F_NO_ZTEST = 0
				F_NO_CULLING = 0
				g_DepthBiasAmount = 0.0
				g_LineThickness = 1.0
				g_OverrideColorFactor = 1.0
				g_vOverrideColor = [1.0, 1.0, 1.0, 1.0]
			})#";

		static constexpr char wireframe_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "tools_wireframe.vfx"
				F_WIREFRAME = 1
				F_TRANSLUCENT = 1
				F_ALPHA_TEST = 0
				F_NO_ZTEST = 1
				F_NO_CULLING = 0
				g_DepthBiasAmount = 0.0
				g_LineThickness = 1.0
				g_OverrideColorFactor = 1.0
				g_vOverrideColor = [1.0, 1.0, 1.0, 1.0]
			})#";

        // Published atomically because find() also runs on render workers.
        constexpr std::size_t rose_frame_count = 96;
        static std::array<std::atomic<std::uintptr_t>, rose_frame_count> rose_visible{};
        static std::array<std::atomic<std::uintptr_t>, rose_frame_count> rose_occluded{};
        static std::atomic<std::size_t> rose_ready{0}, rose_current{0};
        static std::atomic_bool rose_requested{false};
        static bool rose_failed = false; // game thread only
        static std::chrono::steady_clock::time_point rose_start{};

        constexpr std::size_t prism_frame_count = 96;
        static std::array<std::atomic<std::uintptr_t>, prism_frame_count> prism_visible{};
        static std::array<std::atomic<std::uintptr_t>, prism_frame_count> prism_occluded{};
        static std::atomic<std::size_t> prism_ready{0}, prism_current{0};
        static std::atomic_bool prism_requested{false};
        static bool prism_failed = false; // game thread only
        static std::chrono::steady_clock::time_point prism_start{};

		// Presets locais (material_presets): um par visivel/ignorez por slot.
		// Publicado atomico porque find() roda nos workers do render. O material
		// antigo NAO e liberado na recriacao (o strong handle fica em m_handles):
		// um worker pode estar desenhando com ele naquele instante.
		static std::array<std::atomic<std::uintptr_t>, material_presets::k_slots> preset_visible{};
		static std::array<std::atomic<std::uintptr_t>, material_presets::k_slots> preset_occluded{};
		static std::array<std::atomic<std::uint32_t>, material_presets::k_slots> preset_built{};
		static std::atomic<std::uint32_t> preset_created{ 0 };
		static bool preset_cap_warned = false; // game thread only
		static std::vector<std::string> preset_precached{}; // game thread only
		static bool galaxy_written{}; // game thread only (prepare_galaxy uma vez por sessao)
		static bool hq_written{};     // game thread only (prepare_hq uma vez por sessao)
		static bool shader_markers_written{}; // game thread only (prepare_shader_markers uma vez por sessao)

		// Shader materials direto no chams (cham ids 256..383, settings::esp::make_shader_cham):
		// par visivel/ignorez por shader, criado na thread do jogo (tick_shader_chams) quando o
		// find( ) pede. Antigo NAO e liberado na recriacao (mesmo motivo dos presets).
		constexpr std::size_t k_shader_chams = static_cast< std::size_t >( settings::esp::k_shader_cham_slots );
		static_assert( features::world::shader_materials::k_slot_count <= settings::esp::k_shader_cham_slots,
			"mais shader materials que ids de chams: subir settings::esp::k_shader_cham_slots" );
		static std::array<std::atomic<std::uintptr_t>, k_shader_chams> shader_visible{};
		static std::array<std::atomic<std::uintptr_t>, k_shader_chams> shader_occluded{};
		static std::array<std::atomic<bool>, k_shader_chams> shader_requested{};
		static std::array<std::uint32_t, k_shader_chams> shader_built{};      // revisao do ajuste + 1 (game thread)
		static std::array<std::uint32_t, k_shader_chams> shader_seen_rev{};   // debounce do slider (game thread)
		static std::array<std::chrono::steady_clock::time_point, k_shader_chams> shader_seen_at{};
		static std::uint32_t shader_created{};                                // game thread

		// Sequencia de quadros (amphs_sequence): mesmo esquema do prism vortex,
		// por slot. Ponteiros publicados atomicos (find roda nos workers).
		constexpr std::size_t k_seq_max = 128;
		struct preset_sequence
		{
			std::array<std::atomic<std::uintptr_t>, k_seq_max> visible{};
			std::array<std::atomic<std::uintptr_t>, k_seq_max> occluded{};
			std::atomic<std::uint32_t> ready{ 0 };
			std::atomic<std::uint32_t> current{ 0 };
			std::atomic_bool requested{ false };
			// thread do jogo
			std::vector<std::string> frames{};
			material_presets::preset preset{};
			float fps{ 24.0f };
			bool failed{};
			std::chrono::steady_clock::time_point start{};
		};
		static std::array<preset_sequence, material_presets::k_slots> preset_seq{};
		static std::array<std::atomic_bool, material_presets::k_slots> preset_seq_enabled{};


		// Dissolve on death (2026-10-01): pool corpo/borda por degrau de threshold.
		// 2026-10-13: o pool nasce na THREAD DO JOGO (warm_dissolve, junto do
		// precache do ruido no mesmo frame, como o prism vortex). Criado antes nos
		// workers do render, bem depois do precache unico, o resource: do ruido
		// resolvia pra textura default do engine → ragdoll todo quadriculado.
		// 2026-10-14: a cor vai GRAVADA no material (csgo_complex ignora a cor
		// por-primitiva; F_PAINT_VERTEX_COLORS le o COLOR do vertice, que o mesh
		// do player nao tem → alpha 0 → alpha test descarta tudo = invisivel).
		// Um pool por alvo (enemy/team/local); chave = escala + cor do corpo +
		// cor da borda. O render pede a chave (wanted), o jogo cunha. find_dissolve
		// so le e so serve pool completo. Material antigo nao e liberado quando a
		// chave muda — cap de criacao por mapa + espera do color picker parar.
		struct dissolve_slot
		{
			std::array<std::atomic<std::uintptr_t>, materials::k_dissolve_steps> body{};
			std::array<std::atomic<std::uintptr_t>, materials::k_dissolve_steps> edge{};
			std::atomic<std::uint64_t> key{ 0 };    // chave com que o pool foi cunhado
			std::atomic<std::uint32_t> built{ 0 };  // degraus prontos (corpo+borda)
			std::atomic<std::uint64_t> wanted{ 0 }; // chave pedida pelo render
			std::uint64_t last_wanted = 0;          // thread do jogo
			std::chrono::steady_clock::time_point wanted_since{}; // thread do jogo
		};
		static std::array<dissolve_slot, materials::k_dissolve_slots> dissolve_slots{};
		static std::uint32_t dissolve_created = 0;                 // thread do jogo
		static bool dissolve_written = false;                      // thread do jogo: ruido gravado no disco
		static bool dissolve_failed = false;                       // thread do jogo: desiste ate o proximo mapa
		static bool dissolve_cap_warned = false;                   // thread do jogo
		constexpr std::uint32_t k_dissolve_cap = 1024;
		constexpr std::uint32_t k_dissolve_steps_per_frame = 8; // 16 materiais por frame
		constexpr auto k_dissolve_debounce = std::chrono::milliseconds( 400 );

		// weed (2026-08-30): textura de folhas compilada via Workshop Tools e
		// embutida na DLL (assets/weed.vtex_c) e gravada em
		// game/csgo/materials/chams/weed_png_695d4a85.vtex_c por prepare_weed().
		static constexpr char weed[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1

				g_vColorTint = [1.0, 1.0, 1.0]
				g_flModelTintAmount = 0.0
				g_flOpacityScale = 1.0

				g_flSelfIllumBrightness = 1.6
				g_flSelfIllumScale = 1.0
				g_vSelfIllumTint = [0.5, 1.0, 0.5]
				g_flSelfIllumAlbedoFactor = 1.0

				g_vTexCoordScale = [3.0, 3.0]
				g_vTexCoordScrollSpeed = [0.02, 0.01]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/chams/weed_png_695d4a85.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/chams/weed_png_695d4a85.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char weed_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0]
				g_flModelTintAmount = 0.0
				g_flOpacityScale = 0.85

				g_flSelfIllumBrightness = 1.6
				g_flSelfIllumScale = 1.0
				g_vSelfIllumTint = [0.5, 1.0, 0.5]
				g_flSelfIllumAlbedoFactor = 1.0

				g_vTexCoordScale = [3.0, 3.0]
				g_vTexCoordScrollSpeed = [0.02, 0.01]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/chams/weed_png_695d4a85.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/chams/weed_png_695d4a85.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		// Dissolve on death (2026-10-01). Dois passes OPACOS alpha-testados sobre
		// o mesmo mesh, ambos csgo_complex (mesmo vertex path → mesma depth):
		//  - borda: F_ALPHA_TEST com referencia (t - largura), emissivo na cor da
		//    borda; desenhado PRIMEIRO (draw_order 0);
		//  - corpo: F_ALPHA_TEST com referencia t, cor do primary layer do ragdoll
		//    (ou a da borda escurecida), desenhado DEPOIS (draw_order 1) e cobre a
		//    borda onde o corpo ainda existe (depth igual passa). O que sobra e o
		//    anel de ruido entre t-largura e t = borda queimando. on_sort_primitives
		//    garante a ordem dos dois (mesma mecanica das layers "ordered").
		// O alpha do ruido e equalizado (histograma uniforme): referencia t queima
		// ~t da superficie → progresso linear. __REF__/__SCALE__/__R__/__G__/__B__
		// sao trocados por warm_dissolve; o corpo escurece conforme queima.
		static constexpr char dissolve_body[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_ALPHA_TEST = 1
				F_RENDER_BACKFACES = 1

				g_flAlphaTestReference = __REF__
				g_flAntiAliasedEdgeStrength = 0.0

				g_vColorTint = [__R__, __G__, __B__, 1.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 1.0

				g_vTexCoordScale = [__SCALE__, __SCALE__]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/chams/dissolve_noise_png.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char dissolve_edge[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_ALPHA_TEST = 1
				F_RENDER_BACKFACES = 1
				F_SELF_ILLUM = 1

				g_flAlphaTestReference = __REF__
				g_flAntiAliasedEdgeStrength = 0.0

				g_vColorTint = [__R__, __G__, __B__, 1.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 1.0

				g_flSelfIllumBrightness = 8.0
				g_flSelfIllumScale = 1.0
				g_vSelfIllumTint = [__R__, __G__, __B__]
				g_flSelfIllumAlbedoFactor = 1.0

				g_vTexCoordScale = [__SCALE__, __SCALE__]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/chams/dissolve_noise_png.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char electric[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1

				g_vColorTint = [0.0, 0.0, 0.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 0.8

				g_flSelfIllumBrightness = 3.0
				g_flSelfIllumScale = 1.5
				g_vSelfIllumTint = [0.4, 0.7, 1.0]
				g_flSelfIllumAlbedoFactor = 0.3
				g_vSelfIllumScrollSpeed = [0.15, 0.1]

				g_vTexCoordScrollSpeed = [0.03, 0.02]
				g_vTexCoordScale = [2.0, 2.0]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/particle/electrical/electrical_cracks.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char liquid[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1

				g_vColorTint = [0.0, 0.0, 0.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 0.8

				g_flSelfIllumBrightness = 3.0
				g_flSelfIllumScale = 1.5
				g_vSelfIllumTint = [0.4, 0.7, 1.0]
				g_flSelfIllumAlbedoFactor = 0.3
				g_vSelfIllumScrollSpeed = [0.05, 0.03]

				g_vTexCoordScrollSpeed = [0.01, 0.005]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

		static constexpr char liquid_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 0.8

				g_flSelfIllumBrightness = 3.0
				g_flSelfIllumScale = 1.5
				g_vSelfIllumTint = [0.4, 0.7, 1.0]
				g_flSelfIllumAlbedoFactor = 0.3
				g_vSelfIllumScrollSpeed = [0.05, 0.03]

				g_vTexCoordScrollSpeed = [0.01, 0.005]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char metallic[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_character.vfx"

                F_IRIDESCENCE = 1
                F_CLOTH_SHADING = 1
                F_RENDER_BACKFACES = 1
                F_DISABLE_Z_PREPASS = 1
                F_TRANSLUCENT = 1
                F_ADDITIVE_BLEND = 1

                g_vColorTint = [1.0, 1.0, 1.0]
                g_flModelTintAmount = 1.0
                g_flOpacityScale = 1.0

                g_vTexCoordScrollSpeed = [0.05, 0.02]
                g_vTexCoordScale = [1.2, 1.2]

                g_flIridescentStrength = 2.0
                g_flIridescentFresnelStrength = 15.0
                g_flIridescentHueShift = 0.5

                g_flSheenScale = 10.0
                g_flSheenTintColor = [1.0, 1.0, 1.0]

                g_fContrast = 0.5
                g_fBrightness = 1.5
                g_fSaturation = 1.5

                g_flAmbientOcclusionMasking = 0.0
                g_bFogEnabled = 0

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tNormal = resource:"materials/dev/water_waves.vtex"
                g_tMetalness = resource:"materials/dev/water_waves.vtex"
                g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tIridescentThickness_Mask = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
            })#";

		static constexpr char matte[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "generic.vfx"

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
            })#";

		// TODO
		static constexpr char matte_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "generic.vfx"

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
            })#";

		static constexpr char flat[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_unlitgeneric.vfx"

                F_RENDER_BACKFACES = 0
                F_DISABLE_Z_BUFFERING = 0
                F_PAINT_VERTEX_COLORS = 1
                F_TRANSLUCENT = 1
                F_BLEND_MODE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
            })#";

		static constexpr char flat_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_unlitgeneric.vfx"

                F_RENDER_BACKFACES = 0
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1
                F_PAINT_VERTEX_COLORS = 1
                F_TRANSLUCENT = 1
                F_BLEND_MODE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
            })#";

		static constexpr char bloom[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "solidcolor.vfx"

                F_DISABLE_Z_WRITE = 0

                g_vColorTint = [8.0, 8.0, 8.0]
            })#";

		static constexpr char bloom_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "solidcolor.vfx"

                F_IGNOREZ = 1
                F_DISABLE_Z_WRITE = 1

                g_vColorTint = [5.0, 5.0, 5.0]
            })#";

		static constexpr char outlines[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1

                g_vColorTint = [1.0, 1.0, 1.0, 0.0]
                g_flOpacityScale = 0.45
                g_flFresnelExponent = 0.75
                g_flFresnelFalloff = 1.0
                g_flFresnelMax = 0.0
                g_flFresnelMin = 1.0
				g_flColorBoost = 2.25
                g_flToolsVisCubemapReflectionRoughness = 1.0
                g_flBeginMixingRoughness = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

		static constexpr char outlines_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 0.0]
                g_flOpacityScale = 0.45
                g_flFresnelExponent = 0.75
                g_flFresnelFalloff = 1.0
                g_flFresnelMax = 0.0
                g_flFresnelMin = 1.0
				g_flColorBoost = 2.25
                g_flToolsVisCubemapReflectionRoughness = 1.0
                g_flBeginMixingRoughness = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

		static constexpr char glow[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 0
                F_DISABLE_Z_BUFFERING = 0
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flFresnelExponent = 1.5
				g_flFresnelFalloff = 5.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0
				g_flColorBoost = 20.0
				g_flOpacityScale = 0.6

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

		static constexpr char glow_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 1
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flFresnelExponent = 1.5
				g_flFresnelFalloff = 5.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0
				g_flColorBoost = 20.0
				g_flOpacityScale = 0.6

                g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

		static constexpr char hologram[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1

				g_vColorTint = [0.0, 0.0, 0.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 0.6

				g_flSelfIllumBrightness = 4.5
				g_flSelfIllumScale = 2.0
				g_vSelfIllumTint = [0.45, 0.85, 1.0]
				g_flSelfIllumAlbedoFactor = 0.55
				g_vSelfIllumScrollSpeed = [0.0, 0.35]

				g_vTexCoordScale = [0.75, 9.0]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char hologram_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_SELF_ILLUM = 1
				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [0.0, 0.0, 0.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 0.6

				g_flSelfIllumBrightness = 4.5
				g_flSelfIllumScale = 2.0
				g_vSelfIllumTint = [0.45, 0.85, 1.0]
				g_flSelfIllumAlbedoFactor = 0.55
				g_vSelfIllumScrollSpeed = [0.0, 0.35]

				g_vTexCoordScale = [0.75, 9.0]

				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char distortion[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flOpacityScale = 0.85
				g_flFresnelExponent = 1.25
				g_flFresnelFalloff = 2.25
				g_flFresnelMax = 0.32
				g_flFresnelMin = 1.0
				g_flColorBoost = 14.0
				g_vTexCoordScrollSpeed = [0.24, 0.17]
				g_vTexCoordScale = [2.75, 2.75]
				g_flToolsVisCubemapReflectionRoughness = 1.0
				g_flBeginMixingRoughness = 1.0

				g_tColor = resource:"materials/dev/water_waves.vtex"
				g_tMask1 = resource:"materials/dev/water_waves.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char distortion_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1
				F_DISABLE_Z_BUFFERING = 1
				F_DISABLE_Z_WRITE = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flOpacityScale = 0.85
				g_flFresnelExponent = 1.25
				g_flFresnelFalloff = 2.25
				g_flFresnelMax = 0.32
				g_flFresnelMin = 1.0
				g_flColorBoost = 14.0
				g_vTexCoordScrollSpeed = [0.24, 0.17]
				g_vTexCoordScale = [2.75, 2.75]
				g_flToolsVisCubemapReflectionRoughness = 1.0
				g_flBeginMixingRoughness = 1.0

				g_tColor = resource:"materials/dev/water_waves.vtex"
				g_tMask1 = resource:"materials/dev/water_waves.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char pearl[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_IRIDESCENCE = 1
				F_CLOTH_SHADING = 1
				F_RENDER_BACKFACES = 1
				F_DISABLE_Z_PREPASS = 1

				g_vColorTint = [1.0, 1.0, 1.0]
				g_flModelTintAmount = 1.0
				g_flOpacityScale = 1.0

				g_vTexCoordScale = [1.0, 1.0]

				g_flIridescentStrength = 3.5
				g_flIridescentFresnelStrength = 4.0
				g_flIridescentHueShift = 1.0

				g_flSheenScale = 6.0
				g_flSheenTintColor = [1.0, 1.0, 1.0]

				g_fContrast = 0.35
				g_fBrightness = 1.25
				g_fSaturation = 1.6

				g_flAmbientOcclusionMasking = 0.0
				g_bFogEnabled = 0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tIridescentThickness_Mask = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
			})#";

		// ═══════════════════════════════════════════════════════════════════
		// amphs port (2026-08-05) — famílias do material_manager.cpp do amphs que
		// esta base não tinha. Pares visible/ignorez já na convenção same-pass
		// validada em 2026-08-02 (F_TRANSLUCENT + F_DISABLE_Z_BUFFERING, F_IGNOREZ=0).
		// A cor vem do tint por-primitiva (replace_primitive), igual aos demais.
		// ═══════════════════════════════════════════════════════════════════

		static constexpr char shaded[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "generic.vfx"

				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 0
				F_DISABLE_Z_BUFFERING = 0
				F_RENDER_BACKFACES = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
			})#";

		// generic.vfx não implementa F_DISABLE_Z_BUFFERING → o gêmeo ignorez usa
		// csgo_character.vfx (fix v31/2026-07-11 do amphs).
		static constexpr char shaded_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_PREPASS = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_bFogEnabled = 0
				g_flMetalness = 0.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
			})#";

		static constexpr char iridescent[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_PAINT_VERTEX_COLORS = 1
				F_METALNESS_TEXTURE = 0

				g_vColorTint = [1.8, 0.6, 2.8, 1.0]
				g_flMetalness = 1.0
				g_flRoughness = 0.0

				g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tNormal = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char iridescent_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_PAINT_VERTEX_COLORS = 1
				F_METALNESS_TEXTURE = 0
				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.8, 0.6, 2.8, 1.0]
				g_flMetalness = 1.0
				g_flRoughness = 0.0

				g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tNormal = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
				g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			})#";

		static constexpr char latex[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_PREPASS = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_bFogEnabled = 0
				g_flMetalness = 0.0

				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
			})#";

		static constexpr char latex_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_PREPASS = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_bFogEnabled = 0
				g_flMetalness = 0.0

				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
			})#";

		// Fresnel apertado (exp/falloff 10) — glow preso na borda; o "glow" da base
		// (exp 1.5 / falloff 5) é o halo largo.
		static constexpr char fresnel_glow[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_BUFFERING = 0
				F_RENDER_BACKFACES = 0

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flColorBoost = 20.0
				g_flOpacityScale = 0.7
				g_flFresnelExponent = 10.0
				g_flFresnelFalloff = 10.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		static constexpr char fresnel_glow_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1
				F_RENDER_BACKFACES = 0

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flColorBoost = 20.0
				g_flOpacityScale = 0.7
				g_flFresnelExponent = 10.0
				g_flFresnelFalloff = 10.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		static constexpr char glass[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 0
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 0
				F_DISABLE_Z_BUFFERING = 0

				g_vColorTint = [1.0, 1.0, 1.0, 0.0]
				g_flOpacityScale = 0.45
				g_flFresnelExponent = 0.75
				g_flFresnelFalloff = 1.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		static constexpr char glass_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 0
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0, 0.0]
				g_flOpacityScale = 0.45
				g_flFresnelExponent = 0.75
				g_flFresnelFalloff = 1.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		// "ghost" (10-16, ref. do user: arma branca vazada / player azul): corpo
		// quase vazado (centro 0.2) + borda acesa (Min 1 = borda, igual ao rim do
		// skin_glow), alpha blend (nao some em fundo claro como o aditivo). Backfaces
		// sem z-write = as arestas internas do modelo aparecem atraves do corpo.
		static constexpr char ghost[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 0
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 0

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flColorBoost = 2.5
				g_flOpacityScale = 1.0
				g_flFresnelExponent = 2.2
				g_flFresnelFalloff = 2.0
				g_flFresnelMax = 0.2
				g_flFresnelMin = 1.0
				g_flFadeMin = 1.0
				g_flFadeMax = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		static constexpr char ghost_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 0
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_RENDER_BACKFACES = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_flColorBoost = 2.5
				g_flOpacityScale = 1.0
				g_flFresnelExponent = 2.2
				g_flFresnelFalloff = 2.0
				g_flFresnelMax = 0.2
				g_flFresnelMin = 1.0
				g_flFadeMin = 1.0
				g_flFadeMax = 1.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			})#";

		// "ghost hp" (10-16): g_tColor = marcador 13x19 (assets/shader_markers/ghost_hp.vtex_c,
		// gravado em csgo/materials/chams/shader). O hook de SRV do sky_shader reconhece o
		// marcador e troca o PS do draw pelo do ghost (corte pela vida). O material so da o
		// estado: translucido, backfaces, sem z-write. Sem a troca = cinza azulado do marcador.
		static constexpr char ghost_hp[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_tColor = resource:"materials/chams/shader/ghost_hp.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
			})#";

		static constexpr char ghost_hp_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_RENDER_BACKFACES = 1
				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_tColor = resource:"materials/chams/shader/ghost_hp.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
			})#";

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
		inline constexpr unsigned char ghost_hp_marker[ ] = {
#embed "../../../../assets/shader_markers/ghost_hp.vtex_c"
		};
#pragma clang diagnostic pop
		constexpr const char* k_ghost_hp_texture{ "materials/chams/shader/ghost_hp.vtex" };
		static std::atomic<bool> ghost_hp_requested{};
		static std::atomic<std::uintptr_t> ghost_hp_visible{};
		static std::atomic<std::uintptr_t> ghost_hp_occluded{};
		static bool ghost_hp_failed{}; // game thread

		// Aura (misc > aura): g_tColor = marcador 14x20 (assets/shader_markers/aura_mask.vtex_c).
		// Passe extra por cima do modelo; o draw nunca chega na cena: o hook de SRV do
		// sky_shader reconhece o marcador e features/esp/aura desvia o draw pra mascara
		// propria. Translucido sem z-write = so a parte visivel do modelo (depth do motor).
		static constexpr char aura_mask[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_DISABLE_Z_WRITE = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_tColor = resource:"materials/chams/shader/aura_mask.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
			})#";


#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
		inline constexpr unsigned char aura_marker[ ] = {
#embed "../../../../assets/shader_markers/aura_mask.vtex_c"
		};
#pragma clang diagnostic pop
		constexpr const char* k_aura_texture{ "materials/chams/shader/aura_mask.vtex" };
		static std::atomic<bool> aura_requested{};
		static std::atomic<std::uintptr_t> aura_material{};
		static bool aura_failed{}; // game thread

		// "chrome" = MAT_METALLIC do amphs (csgo_character c/ cubemap real) — a base já
		// tem um "metallic" (iridescente cloth), então este entra com outro nome.
		static constexpr char chrome[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_METALNESS_TEXTURE = 0

				g_bFogEnabled = 0
				g_flMetalness = 1.0
				g_flRoughness = 0.02
				g_flSpecularTint = 3.0
				g_flSelfIllumStrength = 0.0
				g_vColorTint = [2.5, 2.5, 2.5, 1.0]
				g_vSelfIllumTint = [0.0, 0.0, 0.0]

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
			})#";

		static constexpr char chrome_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_METALNESS_TEXTURE = 0
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_bFogEnabled = 0
				g_flMetalness = 1.0
				g_flRoughness = 0.02
				g_flSpecularTint = 3.0
				g_flSelfIllumStrength = 0.0
				g_vColorTint = [2.5, 2.5, 2.5, 1.0]
				g_vSelfIllumTint = [0.0, 0.0, 0.0]

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
			})#";

		static constexpr char crystal[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_RENDER_BACKFACES = 1
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_PREPASS = 1

				g_bFogEnabled = 0
				g_flMetalness = 0.0
				g_flRoughness = 0.1
				g_flSpecularTint = 2.5
				g_flSelfIllumStrength = 4.0
				g_flSelfIllumScale = 1.0
				g_vColorTint = [0.2, 0.6, 1.5, 0.6]
				g_vSelfIllumTint = [0.2, 0.7, 3.0]
				g_flOpacityScale = 0.55

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
			})#";

		static constexpr char crystal_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_character.vfx"

				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				F_RENDER_BACKFACES = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_bFogEnabled = 0
				g_flMetalness = 0.0
				g_flRoughness = 0.15
				g_flSpecularTint = 2.0
				g_flSelfIllumStrength = 5.0
				g_flSelfIllumScale = 1.0
				g_vColorTint = [0.15, 0.45, 1.8, 0.5]
				g_vSelfIllumTint = [0.3, 0.7, 2.5]
				g_flOpacityScale = 0.45

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
				g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
			})#";

		static constexpr char flow[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_TRANSLUCENT = 1
				F_ADDITIVE_BLEND = 1
				F_NO_CULLING = 1
				F_UNLIT = 1
				F_DISABLE_Z_PREPASS = 0
				F_DISABLE_Z_WRITE = 0
				F_DISABLE_Z_BUFFERING = 0

				g_vTexCoordScrollSpeed = [0.5, 0.0]
				g_flFresnelExponent = 1.0
				g_flFresnelFalloff = 1.0
				g_flFresnelMax = 1.0
				g_vOverrideColor = [1.0, 1.0, 1.0, 1.0]

				g_tColor = resource:"materials/dev/water_waves.vtex"
			})#";

		static constexpr char flow_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_TRANSLUCENT = 1
				F_ADDITIVE_BLEND = 1
				F_NO_CULLING = 1
				F_UNLIT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1

				g_vTexCoordScrollSpeed = [0.5, 0.0]
				g_flFresnelExponent = 1.0
				g_flFresnelFalloff = 1.0
				g_flFresnelMax = 1.0
				g_vOverrideColor = [1.0, 1.0, 1.0, 1.0]

				g_tColor = resource:"materials/dev/water_waves.vtex"
			})#";

		static constexpr char dark_matter[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 0
				F_RENDER_BACKFACES = 0

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_vTexCoordScrollSpeed = [0.13, 0.13]

				g_tColor = resource:"materials/dev/water_waves.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
			})#";

		static constexpr char dark_matter_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1
				F_RENDER_BACKFACES = 0

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_vTexCoordScrollSpeed = [0.13, 0.13]

				g_tColor = resource:"materials/dev/water_waves.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
			})#";

		static constexpr char data[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_DISABLE_Z_PREPASS = 0
				F_DISABLE_Z_WRITE = 0
				F_DISABLE_Z_BUFFERING = 0
				F_TRANSLUCENT = 1
				F_SELF_ILLUM = 1

				g_bFogEnabled = 1
				g_flModelTintAmount = 1.0
				g_flSelfIllumBrightness = 1.2
				g_flSelfIllumScale = 2.0
				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_vSelfIllumTint = [1.0, 1.0, 1.0, 1.0]
				g_vTexCoordScale = [10.0, 2.0]
				g_vTexCoordOffset = [0.0, 0.0]
				g_vTexCoordScrollSpeed = [0.2, 0.2]

				g_tColor = resource:"materials/default/default_color_tga_71e37c58.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7be61377.vtex"
				g_tSelfIllumMask = resource:"materials/default/stickers/squares_glitter_normal_tga_25145674.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_559f1ac6.vtex"
			})#";

		static constexpr char data_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1
				F_TRANSLUCENT = 1
				F_SELF_ILLUM = 1

				g_bFogEnabled = 1
				g_flModelTintAmount = 1.0
				g_flSelfIllumBrightness = 1.2
				g_flSelfIllumScale = 2.0
				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_vSelfIllumTint = [1.0, 1.0, 1.0, 1.0]
				g_vTexCoordScale = [10.0, 2.0]
				g_vTexCoordOffset = [0.0, 0.0]
				g_vTexCoordScrollSpeed = [0.2, 0.2]

				g_tColor = resource:"materials/default/default_color_tga_71e37c58.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7be61377.vtex"
				g_tSelfIllumMask = resource:"materials/default/stickers/squares_glitter_normal_tga_25145674.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_559f1ac6.vtex"
			})#";

		static constexpr char purple_glow[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 0
				F_DISABLE_Z_BUFFERING = 0
				F_RENDER_BACKFACES = 0

				g_flColorBoost = 30.0
				g_flOpacityScale = 245.55
				g_flFresnelExponent = 7.75
				g_flFresnelFalloff = 5.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 9.0
				g_vColorTint = [7.0, 7.0, 7.0, 0.37522]

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
			})#";

		static constexpr char purple_glow_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_effects.vfx"

				F_ADDITIVE_BLEND = 1
				F_BLEND_MODE = 1
				F_TRANSLUCENT = 1
				F_IGNOREZ = 0
				F_DISABLE_Z_WRITE = 1
				F_DISABLE_Z_BUFFERING = 1
				F_RENDER_BACKFACES = 0

				g_flColorBoost = 30.0
				g_flOpacityScale = 245.55
				g_flFresnelExponent = 7.75
				g_flFresnelFalloff = 5.0
				g_flFresnelMax = 0.0
				g_flFresnelMin = 9.0
				g_vColorTint = [7.0, 7.0, 7.0, 0.37522]

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
				g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
				g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
			})#";

		static constexpr char metallic2[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_BLEND_MODE = 1
				F_RENDER_BACKFACES = 0
				F_DISABLE_Z_PREPASS = 1
				F_DISABLE_Z_WRITE = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_bFogEnabled = 0
				g_flMetalness = 1.0
				g_flModelTintAmount = 1.0
				g_nScaleTexCoordUByModelScaleAxis = 0
				g_nScaleTexCoordVByModelScaleAxis = 0
				g_nTextureAddressModeU = 0
				g_nTextureAddressModeV = 0
				g_flTexCoordRotation = 0.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_559f1ac6.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
			})#";

		static constexpr char metallic2_ignorez[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_complex.vfx"

				F_BLEND_MODE = 1
				F_RENDER_BACKFACES = 0
				F_IGNOREZ = 0
				F_DISABLE_Z_BUFFERING = 1
				F_DISABLE_Z_WRITE = 1

				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_bFogEnabled = 0
				g_flMetalness = 1.0
				g_flModelTintAmount = 1.0
				g_nScaleTexCoordUByModelScaleAxis = 0
				g_nScaleTexCoordVByModelScaleAxis = 0
				g_nTextureAddressModeU = 0
				g_nTextureAddressModeV = 0
				g_flTexCoordRotation = 0.0

				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_559f1ac6.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
			})#";

	} // namespace detail

	bool materials::initialize( )
	{
		// So disco (sem engine): os materiais dos presets nascem depois, na
		// thread do jogo (tick_presets, chamado pelo cheat.cpp).
		material_presets::ensure_loaded( );

		m_loaded[ static_cast<std::size_t>( settings::esp::cham_ids::wireframe ) ] = load( detail::wireframe, xs( "materials/dev/amphs_wireframe.vmat" ) );
		m_loaded[ static_cast<std::size_t>( settings::esp::cham_ids::wireframe_ignorez ) ] = load( detail::wireframe_ignorez, xs( "materials/dev/amphs_wireframe_ignorez.vmat" ) );
		// weed: a textura solta em materials/chams/ NAO e precacheada aqui —
		// o initialize roda na thread de init do payload e chamar o resource
		// system do engine fora da thread do jogo crashava o inject
		// (2026-08-30). O renderer resolve o resource: sob demanda no primeiro
		// draw do material, como faz com as texturas de vpk.
		const auto liquid_ignorez_ptr = load( detail::liquid_ignorez, xs( "materials/dev/liquid_ignorez.vmat" ) );
		const auto matte_ignorez_ptr = load( detail::matte_ignorez, xs( "materials/dev/matte_ignorez.vmat" ) );
		const auto flat_ignorez_ptr = load( detail::flat_ignorez, xs( "materials/dev/flat_ignorez.vmat" ) );
		const auto bloom_ignorez_ptr = load( detail::bloom_ignorez, xs( "materials/dev/bloom_ignorez.vmat" ) );
		const auto outlines_ignorez_ptr = load( detail::outlines_ignorez, xs( "materials/dev/outlines_ignorez.vmat" ) );
		const auto glow_ignorez_ptr = load( detail::glow_ignorez, xs( "materials/dev/glow_ignorez.vmat" ) );
		const auto distortion_ignorez_ptr = load( detail::distortion_ignorez, xs( "materials/dev/distortion_ignorez.vmat" ) );
		const auto hologram_ignorez_ptr = load( detail::hologram_ignorez, xs( "materials/dev/hologram_ignorez.vmat" ) );

		const auto liquid_ptr = load( detail::liquid, xs( "materials/dev/liquid.vmat" ) );
		const auto metallic_ptr = load( detail::metallic, xs( "materials/dev/metallic.vmat" ) );
		const auto matte_ptr = load( detail::matte, xs( "materials/dev/matte.vmat" ) );
		const auto flat_ptr = load( detail::flat, xs( "materials/dev/flat.vmat" ) );
		const auto bloom_ptr = load( detail::bloom, xs( "materials/dev/bloom.vmat" ) );
		const auto outlines_ptr = load( detail::outlines, xs( "materials/dev/outlines.vmat" ) );
		const auto glow_ptr = load( detail::glow, xs( "materials/dev/glow.vmat" ) );
		const auto electric_ptr = load( detail::electric, xs( "materials/dev/electric.vmat" ) );
		const auto distortion_ptr = load( detail::distortion, xs( "materials/dev/distortion.vmat" ) );
		const auto hologram_ptr = load( detail::hologram, xs( "materials/dev/hologram.vmat" ) );
		const auto pearl_ptr = load( detail::pearl, xs( "materials/dev/pearl.vmat" ) );

		if ( !liquid_ptr || !metallic_ptr || !matte_ptr || !flat_ptr || !bloom_ptr || !outlines_ptr || !glow_ptr || !electric_ptr || !distortion_ptr || !hologram_ptr || !pearl_ptr || !liquid_ignorez_ptr || !matte_ignorez_ptr || !flat_ignorez_ptr || !bloom_ignorez_ptr || !outlines_ignorez_ptr || !glow_ignorez_ptr || !distortion_ignorez_ptr || !hologram_ignorez_ptr )
		{
			return false;
		}

		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::liquid ) ] = liquid_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::metallic ) ] = metallic_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::matte ) ] = matte_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::flat ) ] = flat_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::bloom ) ] = bloom_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::outlines ) ] = outlines_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::glow ) ] = glow_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::electric ) ] = electric_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::distortion ) ] = distortion_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::hologram ) ] = hologram_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::pearl ) ] = pearl_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::liquid_ignorez ) ] = liquid_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::matte_ignorez ) ] = matte_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::flat_ignorez ) ] = flat_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::bloom_ignorez ) ] = bloom_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::outlines_ignorez ) ] = outlines_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::glow_ignorez ) ] = glow_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::distortion_ignorez ) ] = distortion_ignorez_ptr;
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::hologram_ignorez ) ] = hologram_ignorez_ptr;

		// amphs port — optional: a failed load leaves the slot at 0 (find() returns 0 and
		// apply_layer keeps the original material) instead of aborting initialization.
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::shaded ) ] = load( detail::shaded, xs( "materials/dev/shaded.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::shaded_ignorez ) ] = load( detail::shaded_ignorez, xs( "materials/dev/shaded_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::iridescent ) ] = load( detail::iridescent, xs( "materials/dev/iridescent.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::iridescent_ignorez ) ] = load( detail::iridescent_ignorez, xs( "materials/dev/iridescent_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::latex ) ] = load( detail::latex, xs( "materials/dev/latex.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::latex_ignorez ) ] = load( detail::latex_ignorez, xs( "materials/dev/latex_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::fresnel_glow ) ] = load( detail::fresnel_glow, xs( "materials/dev/fresnel_glow.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::fresnel_glow_ignorez ) ] = load( detail::fresnel_glow_ignorez, xs( "materials/dev/fresnel_glow_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::glass ) ] = load( detail::glass, xs( "materials/dev/glass.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::glass_ignorez ) ] = load( detail::glass_ignorez, xs( "materials/dev/glass_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::ghost ) ] = load( detail::ghost, xs( "materials/dev/amphs_ghost.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::ghost_ignorez ) ] = load( detail::ghost_ignorez, xs( "materials/dev/amphs_ghost_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::chrome ) ] = load( detail::chrome, xs( "materials/dev/chrome.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::chrome_ignorez ) ] = load( detail::chrome_ignorez, xs( "materials/dev/chrome_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::crystal ) ] = load( detail::crystal, xs( "materials/dev/crystal.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::crystal_ignorez ) ] = load( detail::crystal_ignorez, xs( "materials/dev/crystal_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::flow ) ] = load( detail::flow, xs( "materials/dev/flow.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::flow_ignorez ) ] = load( detail::flow_ignorez, xs( "materials/dev/flow_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::dark_matter ) ] = load( detail::dark_matter, xs( "materials/dev/dark_matter.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::dark_matter_ignorez ) ] = load( detail::dark_matter_ignorez, xs( "materials/dev/dark_matter_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::data ) ] = load( detail::data, xs( "materials/dev/data.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::data_ignorez ) ] = load( detail::data_ignorez, xs( "materials/dev/data_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::purple_glow ) ] = load( detail::purple_glow, xs( "materials/dev/purple_glow.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::purple_glow_ignorez ) ] = load( detail::purple_glow_ignorez, xs( "materials/dev/purple_glow_ignorez.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::metallic2 ) ] = load( detail::metallic2, xs( "materials/dev/metallic2.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::metallic2_ignorez ) ] = load( detail::metallic2_ignorez, xs( "materials/dev/metallic2_ignorez.vmat" ) );
		// weed fica de fora: textura solta, criado em load_deferred() na thread
		// do jogo (precache antes do create, como o skybox).

		return true;
	}

	// Grava o vtex_c embutido do weed na pasta do jogo (mesmo esquema do badge
	// do scoreboard). Sem o arquivo o material resolve sem textura.
	static bool prepare_weed( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		const auto path = dir / "weed_png_695d4a85.vtex_c";
		if ( std::filesystem::file_size( path, error ) == sizeof( amphs_weed::texture ) && !error )
			return true;
		std::ofstream file( path, std::ios::binary | std::ios::trunc );
		file.write( reinterpret_cast< const char* >( amphs_weed::texture ), sizeof( amphs_weed::texture ) );
		file.close( );
		return !file.fail( );
	}

	// Dissolve on death: mesmo esquema do weed pro ruido (assets/dissolve_noise.vtex_c,
	// 256x256 RGBA8888, ~89 KB) → game/csgo/materials/chams/dissolve_noise_png.vtex_c.
	static bool prepare_dissolve_noise( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		const auto path = dir / "dissolve_noise_png.vtex_c";
		if ( std::filesystem::file_size( path, error ) == sizeof( amphs_dissolve_noise::texture ) && !error )
			return true;
		std::ofstream file( path, std::ios::binary | std::ios::trunc );
		file.write( reinterpret_cast< const char* >( amphs_dissolve_noise::texture ), sizeof( amphs_dissolve_noise::texture ) );
		file.close( );
		return !file.fail( );
	}

	// Mesmo esquema pros 96 frames do prism vortex (~7,4 MB). So roda quando o
	// material e selecionado, e pula frame que ja esta no disco com o tamanho certo.
	static bool prepare_prism_vortex( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams/prism_vortex";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		bool ok = true;
		for ( const auto& frame : detail::prism_blobs::frames )
		{
			const auto path = dir / frame.file;
			if ( std::filesystem::file_size( path, error ) == frame.size && !error )
				continue;
			std::ofstream file( path, std::ios::binary | std::ios::trunc );
			file.write( reinterpret_cast< const char* >( frame.data ), static_cast< std::streamsize >( frame.size ) );
			file.close( );
			ok &= !file.fail( );
		}
		return ok;
	}

	// Texturas 1024 com mips do "anim galaxy" (assets/galaxy, ~0,8 MB): mesmo
	// esquema do weed. Gravadas na primeira vez que um preset usa
	// materials/chams/galaxy/*, antes do precache.
	static bool prepare_galaxy( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams/galaxy";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		struct blob { const char* file; const unsigned char* data; std::size_t size; };
		const blob blobs[ ]{
			{ "galaxy_nebula_png_f5bc6f79.vtex_c", amphs_galaxy_nebula_png_f5bc6f79::texture, sizeof( amphs_galaxy_nebula_png_f5bc6f79::texture ) },
			{ "galaxy_stars_png_399b72c6.vtex_c", amphs_galaxy_stars_png_399b72c6::texture, sizeof( amphs_galaxy_stars_png_399b72c6::texture ) },
		};
		bool ok = true;
		for ( const auto& b : blobs )
		{
			const auto path = dir / b.file;
			if ( std::filesystem::file_size( path, error ) == b.size && !error )
				continue;
			std::ofstream file( path, std::ios::binary | std::ios::trunc );
			file.write( reinterpret_cast< const char* >( b.data ), static_cast< std::streamsize >( b.size ) );
			file.close( );
			ok &= !file.fail( );
		}
		return ok;
	}

	// Pacote HQ (hq_textures_blobs.hpp, tools/hq_textures/make_hq.py): texturas do
	// VPK que vem SEM mipmaps (tile_*, dev/*, paintkits de 1 mip) e pixelavam nos
	// chams, recompiladas com mips. O preset continua guardando o caminho do VPK;
	// a troca acontece so no KV que vai pro engine (hq_path/apply_hq).
	static bool prepare_hq( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams/hq";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		bool ok = true;
		for ( const auto& b : detail::hq_blobs::k_entries )
		{
			const auto path = dir / b.file;
			if ( std::filesystem::file_size( path, error ) == b.size && !error )
				continue;
			std::ofstream file( path, std::ios::binary | std::ios::trunc );
			file.write( reinterpret_cast< const char* >( b.data ), static_cast< std::streamsize >( b.size ) );
			file.close( );
			ok &= !file.fail( );
		}
		return ok;
	}

	// Shader materials (sky_shader): marcadores minusculos (12 x (20+k), ~5 KB
	// cada) que o PSSetShaderResources troca pela textura do ceu renderizada ao
	// vivo. Mesmo esquema do weed: gravados em csgo/materials/chams/shader.
	static bool prepare_shader_markers( )
	{
		const auto game = game_path::csgo_directory( );
		if ( !game )
			return false;
		const auto dir = *game / "materials/chams/shader";
		std::error_code error;
		std::filesystem::create_directories( dir, error );
		if ( error )
			return false;
		bool ok = true;
		for ( const auto& slot : features::world::shader_materials::k_slots )
		{
			const auto path = dir / slot.file;
			if ( std::filesystem::file_size( path, error ) == slot.vtex_size && !error )
				continue;
			std::ofstream file( path, std::ios::binary | std::ios::trunc );
			file.write( reinterpret_cast< const char* >( slot.vtex ), static_cast< std::streamsize >( slot.vtex_size ) );
			file.close( );
			ok &= !file.fail( );
		}
		{
			const auto path = dir / "ghost_hp.vtex_c";
			if ( std::filesystem::file_size( path, error ) != sizeof( detail::ghost_hp_marker ) || error )
			{
				std::ofstream file( path, std::ios::binary | std::ios::trunc );
				file.write( reinterpret_cast< const char* >( detail::ghost_hp_marker ), static_cast< std::streamsize >( sizeof( detail::ghost_hp_marker ) ) );
				file.close( );
				ok &= !file.fail( );
			}
		}
		{
			const auto path = dir / "aura_mask.vtex_c";
			if ( std::filesystem::file_size( path, error ) != sizeof( detail::aura_marker ) || error )
			{
				std::ofstream file( path, std::ios::binary | std::ios::trunc );
				file.write( reinterpret_cast< const char* >( detail::aura_marker ), static_cast< std::streamsize >( sizeof( detail::aura_marker ) ) );
				file.close( );
				ok &= !file.fail( );
			}
		}
		return ok;
	}

	// starfield vira as estrelas 1024 do galaxy (mesmo papel, ja embutidas)
	constexpr const char* k_hq_starfield_from{ "materials/particle/tile/tile_starfield.vtex" };
	constexpr const char* k_hq_starfield_to{ "materials/chams/galaxy/galaxy_stars_png_399b72c6.vtex" };

	// caminho HQ do recurso (ou vazio se nao tem versao HQ)
	static std::string_view hq_path( std::string_view vpk )
	{
		if ( vpk == k_hq_starfield_from )
			return k_hq_starfield_to;
		for ( const auto& b : detail::hq_blobs::k_entries )
		{
			if ( vpk == b.vpk )
				return b.hq;
		}
		return {};
	}

	static void apply_hq( std::string& kv )
	{
		const auto swap = [ &kv ]( std::string_view from, std::string_view to )
			{
				const auto needle = std::format( "\"{}\"", from );
				const auto with = std::format( "\"{}\"", to );
				for ( auto at = kv.find( needle ); at != std::string::npos; at = kv.find( needle, at + with.size( ) ) )
					kv.replace( at, needle.size( ), with );
			};
		swap( k_hq_starfield_from, k_hq_starfield_to );
		for ( const auto& b : detail::hq_blobs::k_entries )
			swap( b.vpk, b.hq );
	}

	static void precache_texture( const std::string& tex );

	// grava (uma vez) o pacote de onde o caminho vem e faz o precache da versao final
	static void precache_preset_texture( const std::string& tex )
	{
		const auto hq = hq_path( tex );
		const std::string final_tex = hq.empty( ) ? tex : std::string( hq );
		if ( !detail::galaxy_written && final_tex.starts_with( "materials/chams/galaxy/" ) )
		{
			detail::galaxy_written = true; // thread do jogo
			if ( !prepare_galaxy( ) )
				logging::console::print( xs( "[mat presets] galaxy textures could not be written" ) );
		}
		if ( final_tex.starts_with( "materials/chams/shader/" ) )
		{
			if ( !detail::shader_markers_written )
			{
				detail::shader_markers_written = true; // thread do jogo
				if ( !prepare_shader_markers( ) )
					logging::console::print( xs( "[mat presets] shader material markers could not be written" ) );
			}
			features::world::sky_shader::enable_shader_materials( );
		}
		if ( !detail::hq_written && final_tex.starts_with( "materials/chams/hq/" ) )
		{
			detail::hq_written = true; // thread do jogo
			if ( !prepare_hq( ) )
				logging::console::print( xs( "[mat presets] hq textures could not be written" ) );
		}
		precache_texture( final_tex );
	}

	void materials::precache_shader_marker( const std::string& path )
	{
		if ( path.starts_with( "materials/chams/shader/" ) )
			precache_preset_texture( path );
	}

	// ── presets locais: criacao na thread do jogo ───────────────────────────
	//
	// tick_presets( ) roda todo frame na thread do jogo (cheat.cpp, sem gate de
	// local: o preview do editor funciona no menu principal tambem), mas so
	// CRIA material quando:
	//  - a revisao do slot mudou (save/apply/slider do editor, refresh) ou o
	//    mapa trocou: no maximo UM par visivel/ignorez por frame;
	//  - um preset com sequencia (amphs_sequence) esta sendo usado: um quadro
	//    por frame ate completar, igual o prism vortex. Depois disso so troca o
	//    indice do quadro atual — nenhuma criacao por frame.
	// Precache de textura solta (fora de vpk) so pode rodar aqui.

	static void precache_texture( const std::string& tex )
	{
		if ( std::find( detail::preset_precached.begin( ), detail::preset_precached.end( ), tex ) != detail::preset_precached.end( ) )
		{
			return;
		}
		detail::preset_precached.push_back( tex );

		const auto init_path = PATTERN( patterns::init_particle_path_buffer );
		const auto precache = PATTERN( patterns::resource_system_precache );
		if ( !init_path || !precache || !addresses::globals::resource_system )
		{
			return;
		}

		struct buffer_string
		{
			std::uint32_t unknown1{};
			std::uint32_t unknown2{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown3{};
			std::uintptr_t unknown4{};
		} buffer{};
		memory::call<void>( init_path, &buffer, tex.c_str( ) );
		buffer.unknown4 = 'xetv';
		memory::call<void>( precache, addresses::globals::resource_system, &buffer, "" );
	}

	// Quadros de uma pasta (relativa a game/csgo): todos os .vtex_c, em ordem
	// de nome, viram "pasta/nome.vtex". O nome compilado tem hash, por isso
	// pasta em vez de padrao numerado.
	static std::vector<std::string> list_sequence_frames( const std::string& folder )
	{
		std::vector<std::string> frames{};
		if ( folder == "materials/chams/prism_vortex" )
		{
			// quadros embutidos na DLL: grava no disco antes de listar
			static bool written = false; // thread do jogo
			if ( !written )
			{
				written = true;
				if ( !prepare_prism_vortex( ) )
					logging::console::print( xs( "[mat presets] prism vortex frames could not be written" ) );
			}
		}

		const auto game = game_path::csgo_directory( );
		if ( !game )
		{
			return frames;
		}

		std::error_code ec{};
		std::filesystem::directory_iterator it( *game / folder, ec );
		const std::filesystem::directory_iterator end{};
		while ( !ec && it != end && frames.size( ) < 4096 )
		{
			std::error_code fec{};
			if ( it->is_regular_file( fec ) && !fec )
			{
				const auto file = it->path( ).filename( ).string( );
				if ( file.size( ) > 7 && file.ends_with( ".vtex_c" ) )
				{
					frames.push_back( folder + "/" + file.substr( 0, file.size( ) - 2 ) );
				}
			}
			it.increment( ec );
		}
		std::sort( frames.begin( ), frames.end( ) );
		if ( frames.size( ) > detail::k_seq_max )
		{
			// pasta grande: amostra uniforme pra caber no teto mantendo o loop
			std::vector<std::string> picked{};
			for ( std::size_t i = 0; i < detail::k_seq_max; ++i )
				picked.push_back( frames[ i * frames.size( ) / detail::k_seq_max ] );
			frames = std::move( picked );
		}
		return frames;
	}

	static void reset_sequence( std::size_t slot )
	{
		auto& s = detail::preset_seq[ slot ];
		s.ready.store( 0, std::memory_order_release );
		s.current.store( 0, std::memory_order_release );
		for ( auto& m : s.visible )
			m.store( 0, std::memory_order_release );
		for ( auto& m : s.occluded )
			m.store( 0, std::memory_order_release );
		detail::preset_seq_enabled[ slot ].store( false, std::memory_order_release );
		s.frames.clear( );
		s.failed = false;
	}

	static bool rebuild_preset_slot( std::size_t slot, std::uint32_t rev )
	{
		namespace mp = material_presets;

		// marca antes de tentar: falha nao vira retry a cada frame
		detail::preset_built[ slot ].store( rev, std::memory_order_release );
		reset_sequence( slot );

		if ( rev == 0 )
		{
			detail::preset_visible[ slot ].store( 0, std::memory_order_release );
			detail::preset_occluded[ slot ].store( 0, std::memory_order_release );
			return false;
		}

		if ( detail::preset_created.load( std::memory_order_relaxed ) >= 4096 )
		{
			if ( !detail::preset_cap_warned )
			{
				detail::preset_cap_warned = true;
				logging::console::print( xs( "[mat presets] creation cap reached this session (4096 materials); restart the game to apply more edits" ) );
			}
			return false;
		}

		mp::preset p{};
		if ( !mp::get_slot( slot, p ) )
		{
			detail::preset_visible[ slot ].store( 0, std::memory_order_release );
			detail::preset_occluded[ slot ].store( 0, std::memory_order_release );
			return false;
		}

		std::size_t texture_count{};
		for ( const auto& q : p.params )
		{
			if ( q.kind == mp::param_kind::texture && !q.text.empty( ) )
			{
				precache_preset_texture( q.text );
				++texture_count;
			}
		}
		// gemeo atras da parede do csgo_weapon_sticker usa csgo_complex com essa mascara
		if ( p.shader == mp::k_sticker_shader )
			precache_preset_texture( "materials/default/default_ao_tga_559f1ac6.vtex" );

		auto visible_kv = mp::emit( p, false );
		auto occluded_kv = mp::emit( p, true );
		apply_hq( visible_kv );
		apply_hq( occluded_kv );
		const auto serial = detail::preset_created.fetch_add( 2, std::memory_order_relaxed );
		const auto vis_name = std::format( "materials/dev/amphs_preset_{}_{}.vmat", slot, serial );
		const auto occ_name = std::format( "materials/dev/amphs_preset_{}_{}_ignorez.vmat", slot, serial );
		const auto visible = materials::load( visible_kv.c_str( ), vis_name.c_str( ) );
		const auto occluded = materials::load( occluded_kv.c_str( ), occ_name.c_str( ) );

		detail::preset_visible[ slot ].store( visible, std::memory_order_release );
		detail::preset_occluded[ slot ].store( occluded, std::memory_order_release );

		if ( visible && occluded )
		{
			logging::console::print( xs( "[mat presets] created '{}' slot {} rev {}: visible={:x} occluded={:x} textures={} animated={} speed={} dir={} scale={}" ),
				p.name, slot, rev, visible, occluded, texture_count, mp::is_animated( p ), p.anim.speed, p.anim.direction, p.anim.scale );
		}
		else
		{
			logging::console::print( xs( "[mat presets] create FAILED '{}' slot {} rev {}: visible={:x} occluded={:x} -> flat fallback" ),
				p.name, slot, rev, visible, occluded );
		}

		if ( !p.anim.sequence.empty( ) )
		{
			auto& s = detail::preset_seq[ slot ];
			s.frames = list_sequence_frames( p.anim.sequence );
			s.preset = p;
			const auto base_fps = p.anim.fps > 0.0f ? p.anim.fps : 24.0f;
			s.fps = std::max( 0.0f, base_fps * p.anim.speed );
			s.start = std::chrono::steady_clock::now( );
			if ( s.frames.empty( ) )
			{
				logging::console::print( xs( "[mat presets] '{}' sequence '{}': no .vtex_c frames found -> static material" ), p.name, p.anim.sequence );
			}
			else
			{
				logging::console::print( xs( "[mat presets] '{}' sequence '{}': {} frames @ {} fps (built on first use, one per frame)" ),
					p.name, p.anim.sequence, s.frames.size( ), s.fps );
				detail::preset_seq_enabled[ slot ].store( true, std::memory_order_release );
			}
		}
		return true;
	}

	// Um quadro de sequencia por chamada (o primeiro slot pedido que falta).
	static bool warm_sequence_frame( )
	{
		namespace mp = material_presets;
		for ( std::size_t slot = 0; slot < mp::k_slots; ++slot )
		{
			auto& s = detail::preset_seq[ slot ];
			if ( !detail::preset_seq_enabled[ slot ].load( std::memory_order_acquire ) || s.failed
				|| !s.requested.load( std::memory_order_acquire ) )
			{
				continue;
			}
			const auto frame = s.ready.load( std::memory_order_acquire );
			if ( frame >= s.frames.size( ) )
			{
				continue;
			}

			precache_texture( s.frames[ frame ] );
			auto visible_kv = mp::emit( s.preset, false, s.frames[ frame ] );
			auto occluded_kv = mp::emit( s.preset, true, s.frames[ frame ] );
			apply_hq( visible_kv );
			apply_hq( occluded_kv );
			const auto serial = detail::preset_created.fetch_add( 2, std::memory_order_relaxed );
			const auto vis_name = std::format( "materials/dev/amphs_preset_seq_{}_{}.vmat", slot, serial );
			const auto occ_name = std::format( "materials/dev/amphs_preset_seq_{}_{}_ignorez.vmat", slot, serial );
			const auto visible = materials::load( visible_kv.c_str( ), vis_name.c_str( ) );
			const auto occluded = materials::load( occluded_kv.c_str( ), occ_name.c_str( ) );
			if ( !visible || !occluded )
			{
				s.failed = true;
				logging::console::print( xs( "[mat presets] '{}' sequence frame {} FAILED ({}) -> stays on ready frames" ),
					s.preset.name, frame, s.frames[ frame ] );
				return true;
			}
			s.visible[ frame ].store( visible, std::memory_order_release );
			s.occluded[ frame ].store( occluded, std::memory_order_release );
			s.ready.store( frame + 1, std::memory_order_release );
			if ( frame + 1 == s.frames.size( ) )
			{
				logging::console::print( xs( "[mat presets] '{}' sequence ready: {} frames" ), s.preset.name, s.frames.size( ) );
			}
			return true;
		}
		return false;
	}

	static void tick_shader_chams( );

	void materials::tick_presets( )
	{
		namespace mp = material_presets;

		tick_shader_chams( );

		for ( std::size_t slot = 0; slot < mp::k_slots; ++slot )
		{
			const auto rev = mp::revision( slot );
			if ( rev != detail::preset_built[ slot ].load( std::memory_order_acquire ) )
			{
				if ( rebuild_preset_slot( slot, rev ) )
				{
					break; // um par por frame
				}
			}
		}

		warm_sequence_frame( );

		// quadro atual de cada sequencia (so indice; cicla os quadros prontos)
		const auto now = std::chrono::steady_clock::now( );
		for ( std::size_t slot = 0; slot < mp::k_slots; ++slot )
		{
			if ( !detail::preset_seq_enabled[ slot ].load( std::memory_order_acquire ) )
			{
				continue;
			}
			auto& s = detail::preset_seq[ slot ];
			const auto ready = s.ready.load( std::memory_order_acquire );
			if ( !ready )
			{
				continue;
			}
			const auto seconds = std::chrono::duration<double>( now - s.start ).count( );
			const auto index = static_cast< std::size_t >( seconds * static_cast< double >( s.fps ) ) % ready;
			s.current.store( static_cast< std::uint32_t >( index ), std::memory_order_release );
		}
	}

	// ── shader materials no chams ───────────────────────────────────────
	// csgo_unlitgeneric com g_tColor = marcador do shader (o hook de SRV do sky_shader
	// entrega a textura animada ao vivo). Scale/flow do ajuste do shader viram UV do
	// material; speed/intensidade/cores sao da textura (sky_shader).
	static std::string shader_cham_kv( const char* marker, const settings::shader_tune& t, bool occluded )
	{
		const auto scale = std::clamp( t.scale, 0.25f, 8.0f );
		const auto rad = t.flow_angle * std::numbers::pi_v<float> / 180.0f;
		const auto flow = std::clamp( t.flow, 0.0f, 2.0f );
		std::string kv = "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";
		kv += "\tshader = \"csgo_unlitgeneric.vfx\"\n";
		kv += "\tF_RENDER_BACKFACES = 0\n\tF_PAINT_VERTEX_COLORS = 1\n\tF_TRANSLUCENT = 1\n\tF_BLEND_MODE = 1\n";
		if ( occluded )
			kv += "\tF_DISABLE_Z_BUFFERING = 1\n\tF_DISABLE_Z_WRITE = 1\n";
		kv += "\tg_vColorTint = [1.0, 1.0, 1.0, 1.0]\n";
		kv += std::format( "\tg_vTexCoordScale = [{0:.3f}, {0:.3f}]\n", scale );
		// rotacao de UV de verdade (csgo_unlitgeneric VS: graus, -360..360, em volta do centro)
		kv += std::format( "\tg_flTexCoordRotation = {:.2f}\n\tg_vTexCoordCenter = [0.5, 0.5]\n", std::clamp( t.rotation, -180.0f, 180.0f ) );
		kv += std::format( "\tg_vTexCoordScrollSpeed = [{:.4f}, {:.4f}]\n", std::cos( rad ) * flow, std::sin( rad ) * flow );
		kv += std::format( "\tg_tColor = resource:\"{}\"\n", marker );
		kv += "\tg_tNormal = resource:\"materials/default/default_normal_tga_7652cb.vtex\"\n";
		kv += "}\n";
		return kv;
	}

	// Um par por frame, so dos shaders pedidos pelo find( ); mudanca de ajuste espera 250 ms
	// parado (arrastar o slider nao cunha um material por pixel).
	static void tick_shader_chams( )
	{
		namespace sm = features::world::shader_materials;
		constexpr std::uint32_t k_cap{ 2048 };
		const auto now = std::chrono::steady_clock::now( );
		const auto count = std::min<std::size_t>( detail::k_shader_chams, static_cast< std::size_t >( sm::k_slot_count ) );
		for ( std::size_t slot = 0; slot < count; ++slot )
		{
			if ( !detail::shader_requested[ slot ].load( std::memory_order_acquire ) )
				continue;
			const auto rev = settings::g_shader_tunes.tunes.revision( static_cast< int >( slot ) );
			if ( detail::shader_built[ slot ] == rev + 1 )
				continue;
			if ( detail::shader_seen_rev[ slot ] != rev )
			{
				detail::shader_seen_rev[ slot ] = rev;
				detail::shader_seen_at[ slot ] = now;
			}
			// 1a criacao sem espera; recriacao so com o ajuste parado
			if ( detail::shader_built[ slot ] && now - detail::shader_seen_at[ slot ] < std::chrono::milliseconds( 250 ) )
				continue;
			detail::shader_built[ slot ] = rev + 1; // marca antes: falha nao vira retry por frame
			if ( detail::shader_created >= k_cap )
				return;
			detail::shader_created += 2;

			const auto& info = sm::k_slots[ slot ];
			const auto tune = settings::g_shader_tunes.tunes.get( static_cast< int >( slot ) );
			precache_preset_texture( info.path ); // grava marcadores + liga o hook de SRV
			const auto vis_name = std::format( "materials/dev/amphs_shader_cham_{}_{}.vmat", slot, detail::shader_created );
			const auto occ_name = std::format( "materials/dev/amphs_shader_cham_{}_{}_ignorez.vmat", slot, detail::shader_created );
			const auto visible = materials::load( shader_cham_kv( info.path, tune, false ).c_str( ), vis_name.c_str( ) );
			const auto occluded = materials::load( shader_cham_kv( info.path, tune, true ).c_str( ), occ_name.c_str( ) );
			if ( visible ) detail::shader_visible[ slot ].store( visible, std::memory_order_release );
			if ( occluded ) detail::shader_occluded[ slot ].store( occluded, std::memory_order_release );
			logging::console::print( xs( "[shader chams] '{}' slot {} rev {}: visible={:x} occluded={:x} scale={:.2f} rot={:.0f} flow={:.2f}@{:.0f}" ),
				info.label, slot, rev, visible, occluded, tune.scale, tune.rotation, tune.flow, tune.flow_angle );
			return; // um par por frame
		}
	}

	// level_shutdown: os ponteiros saem de circulacao (find cai no flat) e
	// tudo e recriado no mapa novo, como os frames do rose warp/prism vortex.
	static void reset_presets( )
	{
		detail::ghost_hp_visible.store( 0, std::memory_order_release );
		detail::ghost_hp_occluded.store( 0, std::memory_order_release );
		detail::ghost_hp_failed = false;
		detail::aura_material.store( 0, std::memory_order_release );
		detail::aura_failed = false;
		for ( std::size_t slot = 0; slot < detail::k_shader_chams; ++slot )
		{
			detail::shader_visible[ slot ].store( 0, std::memory_order_release );
			detail::shader_occluded[ slot ].store( 0, std::memory_order_release );
			detail::shader_built[ slot ] = 0;
		}
		for ( std::size_t slot = 0; slot < material_presets::k_slots; ++slot )
		{
			detail::preset_seq_enabled[ slot ].store( false, std::memory_order_release );
			detail::preset_seq[ slot ].ready.store( 0, std::memory_order_release );
			detail::preset_visible[ slot ].store( 0, std::memory_order_release );
			detail::preset_occluded[ slot ].store( 0, std::memory_order_release );
			detail::preset_built[ slot ].store( 0, std::memory_order_release );
		}
	}

	// ghost hp: marcador (grava + precache + liga o hook de SRV) e o par de materiais,
	// uma vez por mapa, so depois do find( ) pedir. Thread do jogo.
	static void warm_ghost_hp( )
	{
		if ( !detail::ghost_hp_requested.load( std::memory_order_acquire ) || detail::ghost_hp_failed
			 || detail::ghost_hp_visible.load( std::memory_order_acquire ) )
			return;
		precache_preset_texture( detail::k_ghost_hp_texture );
		const auto visible = materials::load( detail::ghost_hp, xs( "materials/dev/amphs_ghost_hp.vmat" ) );
		const auto occluded = materials::load( detail::ghost_hp_ignorez, xs( "materials/dev/amphs_ghost_hp_ignorez.vmat" ) );
		detail::ghost_hp_failed = !visible || !occluded;
		if ( !detail::ghost_hp_failed )
		{
			detail::ghost_hp_occluded.store( occluded, std::memory_order_release );
			detail::ghost_hp_visible.store( visible, std::memory_order_release );
		}
		logging::console::print( xs( "[ghost hp] materials visible={:x} occluded={:x}" ), visible, occluded );
	}

	// aura: marcador + material, uma vez por mapa, so depois do find_aura( ) pedir.
	static void warm_aura( )
	{
		if ( !detail::aura_requested.load( std::memory_order_acquire ) || detail::aura_failed
			 || detail::aura_material.load( std::memory_order_acquire ) )
			return;
		precache_preset_texture( detail::k_aura_texture );
		const auto material = materials::load( detail::aura_mask, xs( "materials/dev/amphs_aura_mask.vmat" ) );
		detail::aura_failed = !material;
		if ( material )
			detail::aura_material.store( material, std::memory_order_release );
		logging::console::print( xs( "[aura] mask material={:x}" ), material );
	}

	std::uintptr_t materials::find_aura( )
	{
		detail::aura_requested.store( true, std::memory_order_release );
		return detail::aura_material.load( std::memory_order_acquire );
	}

	void materials::load_deferred( )
	{
		warm_ghost_hp( );
		warm_aura( );
		warm_rose_warp( );
		warm_prism_vortex( );
		warm_dissolve( );
		static std::atomic_bool done{ false };
		if ( done.load( std::memory_order_acquire ) )
		{
			return;
		}

		// Mesmo buffer/fluxo do skybox custom (scene::load_skybox_material):
		// precache do vtex solto ANTES do CreateMaterial resolver o resource:.
		struct buffer_string
		{
			std::uint32_t m_unknown1{};
			std::uint32_t m_unknown2{ 0xc00000c8 };

			union
			{
				std::uintptr_t m_str_ptr;
				std::uint8_t data[ 0xc8 ];
			};

			std::uintptr_t m_unknown3{};
			std::uintptr_t m_unknown4{};
		} buffer;

		const auto init_path_buffer = PATTERN( patterns::init_particle_path_buffer );
		const auto precache_resource = PATTERN( patterns::resource_system_precache );
		if ( !init_path_buffer || !precache_resource || !addresses::globals::resource_system )
		{
			// Sem os patterns nao ha o que tentar de novo; marca feito para nao
			// martelar o caminho a cada frame.
			done.store( true, std::memory_order_release );
			return;
		}

		if ( !prepare_weed( ) )
			logging::console::print( xs( "[weed] falha ao gravar textura em csgo/materials/chams\n" ) );

		memory::call<void>( init_path_buffer, &buffer, xs( "materials/chams/weed_png_695d4a85.vtex" ) );
		buffer.m_unknown4 = 'xetv';
		memory::call<void>( precache_resource, addresses::globals::resource_system, &buffer, "" );

		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::weed ) ] = load( detail::weed, xs( "materials/dev/weed.vmat" ) );
		m_loaded[ static_cast< std::size_t >( settings::esp::cham_ids::weed_ignorez ) ] = load( detail::weed_ignorez, xs( "materials/dev/weed_ignorez.vmat" ) );

		// Dissolve on death: pool criado por warm_dissolve (chamado no topo).

		done.store( true, std::memory_order_release );
	}


    void materials::reset_rose_warp( )
    {
        // Called by level_shutdown before engine materials become invalid.
        detail::rose_ready.store(0, std::memory_order_release);
        detail::rose_requested.store(false, std::memory_order_release);
        detail::rose_current.store(0, std::memory_order_release);
        for (std::size_t i=0; i<detail::rose_frame_count; ++i) {
            detail::rose_visible[i].store(0, std::memory_order_release);
            detail::rose_occluded[i].store(0, std::memory_order_release);
        }
        detail::rose_failed = false;
    }

    void materials::warm_rose_warp( )
    {
        if (!detail::rose_requested.load(std::memory_order_acquire) || detail::rose_failed) return;
        const auto frame = detail::rose_ready.load(std::memory_order_acquire);
        if (frame == detail::rose_frame_count) {
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - detail::rose_start).count();
            detail::rose_current.store(static_cast<std::size_t>(seconds * 24.0) % detail::rose_frame_count,
                                       std::memory_order_release);
            return;
        }
        // One small texture and material pair per game frame, only after selection.
        // No resource-system call from Present/render workers or initialization.
        struct buffer_string {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{0xc00000c8};
            union { std::uintptr_t ptr; std::uint8_t data[0xc8]; };
            std::uintptr_t unknown3{};
            std::uintptr_t unknown4{};
        } buffer{};
        const auto init_path = PATTERN(patterns::init_particle_path_buffer);
        const auto precache = PATTERN(patterns::resource_system_precache);
        if (!init_path || !precache || !addresses::globals::resource_system) {
            detail::rose_failed = true;
            logging::console::print(xs("[rose warp] resource system unavailable; keeping original material\n"));
            return;
        }
        memory::call<void>(init_path, &buffer, detail::rose_texture_paths[frame]);
        buffer.unknown4 = 'xetv';
        memory::call<void>(precache, addresses::globals::resource_system, &buffer, "");

        auto make_material = [&](bool occluded) {
            // Use the established flat/unlit material so map lighting, specular
            // reflections and self illumination cannot wash out the animation.
            std::string kv = occluded ? detail::flat_ignorez : detail::flat;
            const std::string base_texture = "materials/dev/primary_white_color_tga_21186c76.vtex";
            const auto texture_pos = kv.find(base_texture);
            if (texture_pos == std::string::npos) return std::uintptr_t{};
            kv.replace(texture_pos, base_texture.size(), detail::rose_texture_paths[frame]);
            const auto name = std::string("materials/dev/rose_warp_") + std::to_string(frame)
                + (occluded ? "_ignorez.vmat" : ".vmat");
            return load(kv.c_str(), name.c_str());
        };
        const auto visible = make_material(false), occluded = make_material(true);
        if (!visible || !occluded) {
            detail::rose_failed = true;
            logging::console::print(xs("[rose warp] material creation failed at frame {}\n"), frame);
            return;
        }
        detail::rose_visible[frame].store(visible, std::memory_order_release);
        detail::rose_occluded[frame].store(occluded, std::memory_order_release);
        if (frame + 1 == detail::rose_frame_count) {
            detail::rose_start = std::chrono::steady_clock::now();
            logging::console::print(xs("[rose warp] ready: 96 frames, 24 fps, 4 second loop\n"));
        }
        detail::rose_ready.store(frame + 1, std::memory_order_release);
    }

    void materials::reset_prism_vortex( )
    {
        // Called by level_shutdown before engine materials become invalid.
        detail::prism_ready.store(0, std::memory_order_release);
        detail::prism_requested.store(false, std::memory_order_release);
        detail::prism_current.store(0, std::memory_order_release);
        for (std::size_t i=0; i<detail::prism_frame_count; ++i) {
            detail::prism_visible[i].store(0, std::memory_order_release);
            detail::prism_occluded[i].store(0, std::memory_order_release);
        }
        detail::prism_failed = false;
    }

    void materials::warm_prism_vortex( )
    {
        if (!detail::prism_requested.load(std::memory_order_acquire) || detail::prism_failed) return;
        const auto frame = detail::prism_ready.load(std::memory_order_acquire);
        if (frame == 0) {
            static bool written = false; // game thread only
            if (!written) {
                written = true;
                if (!prepare_prism_vortex())
                    logging::console::print(xs("[prism vortex] falha ao gravar frames em csgo/materials/chams\n"));
            }
        }
        if (frame == detail::prism_frame_count) {
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - detail::prism_start).count();
            detail::prism_current.store(static_cast<std::size_t>(seconds * 24.0) % detail::prism_frame_count,
                                       std::memory_order_release);
            return;
        }
        // One small texture and material pair per game frame, only after selection.
        // No resource-system call from Present/render workers or initialization.
        struct buffer_string {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{0xc00000c8};
            union { std::uintptr_t ptr; std::uint8_t data[0xc8]; };
            std::uintptr_t unknown3{};
            std::uintptr_t unknown4{};
        } buffer{};
        const auto init_path = PATTERN(patterns::init_particle_path_buffer);
        const auto precache = PATTERN(patterns::resource_system_precache);
        if (!init_path || !precache || !addresses::globals::resource_system) {
            detail::prism_failed = true;
            logging::console::print(xs("[prism vortex] resource system unavailable; keeping original material\n"));
            return;
        }
        memory::call<void>(init_path, &buffer, detail::prism_texture_paths[frame]);
        buffer.unknown4 = 'xetv';
        memory::call<void>(precache, addresses::globals::resource_system, &buffer, "");

        auto make_material = [&](bool occluded) {
            // Use the established flat/unlit material so map lighting, specular
            // reflections and self illumination cannot wash out the animation.
            std::string kv = occluded ? detail::flat_ignorez : detail::flat;
            const std::string base_texture = "materials/dev/primary_white_color_tga_21186c76.vtex";
            const auto texture_pos = kv.find(base_texture);
            if (texture_pos == std::string::npos) return std::uintptr_t{};
            kv.replace(texture_pos, base_texture.size(), detail::prism_texture_paths[frame]);
            const auto name = std::string("materials/dev/prism_vortex_") + std::to_string(frame)
                + (occluded ? "_ignorez.vmat" : ".vmat");
            return load(kv.c_str(), name.c_str());
        };
        const auto visible = make_material(false), occluded = make_material(true);
        if (!visible || !occluded) {
            detail::prism_failed = true;
            logging::console::print(xs("[prism vortex] material creation failed at frame {}\n"), frame);
            return;
        }
        detail::prism_visible[frame].store(visible, std::memory_order_release);
        detail::prism_occluded[frame].store(occluded, std::memory_order_release);
        if (frame + 1 == detail::prism_frame_count) {
            detail::prism_start = std::chrono::steady_clock::now();
            logging::console::print(xs("[prism vortex] ready: 96 frames, 24 fps, 4 second loop\n"));
        }
        detail::prism_ready.store(frame + 1, std::memory_order_release);
    }

	std::uintptr_t materials::find( settings::esp::cham_ids id )
    {
		if ( settings::esp::is_shader_cham( id ) )
		{
			// ainda nao criado (ou shader inexistente): 0 = modelo original ate o material ficar pronto
			const auto slot = static_cast< std::size_t >( settings::esp::shader_cham_slot( id ) );
			if ( slot >= detail::k_shader_chams || slot >= static_cast< std::size_t >( features::world::shader_materials::k_slot_count ) )
				return 0;
			detail::shader_requested[ slot ].store( true, std::memory_order_release );
			return ( settings::esp::is_shader_cham_occluded( id ) ? detail::shader_occluded[ slot ] : detail::shader_visible[ slot ] ).load( std::memory_order_acquire );
		}
		if ( settings::esp::is_custom_cham( id ) )
		{
			// preset ainda nao criado / invalido / sumiu do disco -> flat
			const auto slot = settings::esp::custom_cham_slot( id );
			const auto occluded = settings::esp::is_custom_cham_occluded( id );
			if ( detail::preset_seq_enabled[ slot ].load( std::memory_order_acquire ) )
			{
				auto& seq = detail::preset_seq[ slot ];
				seq.requested.store( true, std::memory_order_release );
				if ( seq.ready.load( std::memory_order_acquire ) )
				{
					const auto index = std::min<std::size_t>( seq.current.load( std::memory_order_acquire ), detail::k_seq_max - 1 );
					const auto frame = ( occluded ? seq.occluded[ index ] : seq.visible[ index ] ).load( std::memory_order_acquire );
					if ( frame )
					{
						return frame;
					}
				}
			}
			const auto material = ( occluded ? detail::preset_occluded[ slot ] : detail::preset_visible[ slot ] ).load( std::memory_order_acquire );
			if ( material )
			{
				return material;
			}
			return m_loaded[ static_cast< std::size_t >( occluded ? settings::esp::cham_ids::flat_ignorez : settings::esp::cham_ids::flat ) ];
		}

        if (id == settings::esp::cham_ids::ghost_hp || id == settings::esp::cham_ids::ghost_hp_ignorez)
        {
            detail::ghost_hp_requested.store(true, std::memory_order_release);
            return (id == settings::esp::cham_ids::ghost_hp ? detail::ghost_hp_visible : detail::ghost_hp_occluded).load(std::memory_order_acquire);
        }

        if (id == settings::esp::cham_ids::rose_warp || id == settings::esp::cham_ids::rose_warp_ignorez)
        {
            detail::rose_requested.store(true, std::memory_order_release);
            const auto ready = detail::rose_ready.load(std::memory_order_acquire);
            if (!ready) return 0; // Keep original model while first frame loads.
            const auto frame = ready == detail::rose_frame_count
                ? detail::rose_current.load(std::memory_order_acquire) : 0;
            return (id == settings::esp::cham_ids::rose_warp ? detail::rose_visible[frame]
                : detail::rose_occluded[frame]).load(std::memory_order_acquire);
        }

        if (id == settings::esp::cham_ids::prism_vortex || id == settings::esp::cham_ids::prism_vortex_ignorez)
        {
            detail::prism_requested.store(true, std::memory_order_release);
            const auto ready = detail::prism_ready.load(std::memory_order_acquire);
            if (!ready) return 0; // Keep original model while first frame loads.
            const auto frame = ready == detail::prism_frame_count
                ? detail::prism_current.load(std::memory_order_acquire) : 0;
            return (id == settings::esp::cham_ids::prism_vortex ? detail::prism_visible[frame]
                : detail::prism_occluded[frame]).load(std::memory_order_acquire);
        }

		const auto index = static_cast< std::size_t >( id );
		if ( index >= m_loaded.size( ) )
		{
			return 0;
		}

		return m_loaded[ index ];
	}


    std::uintptr_t materials::find_history(settings::esp::cham_ids id) {
        using ids=settings::esp::cham_ids;
        std::string kv;
        std::uint32_t frame=0;
        // shader: o mesmo material vivo (a textura e trocada no SRV, nao ha KV pra derivar)
        if (settings::esp::is_shader_cham(id)) return find(id);
        if (settings::esp::is_custom_cham(id)) {
            const auto slot=settings::esp::custom_cham_slot(id);
            const bool hidden=settings::esp::is_custom_cham_occluded(id);
            const auto rev=detail::preset_built[slot].load(std::memory_order_acquire);
            const auto live=(hidden?detail::preset_occluded[slot]:detail::preset_visible[slot]).load(std::memory_order_acquire);
            if(!rev || !live) return find_history(hidden?ids::flat_ignorez:ids::flat);
            const auto key=(static_cast<std::uint64_t>(id)<<32)|rev;
            {
                const std::scoped_lock lock(m_history_mutex);
                if(const auto it=m_history_materials.find(key);it!=m_history_materials.end()) return it->second;
            }
            std::string visible_kv,occluded_kv,name;
            std::vector<std::string> textures;
            if(!material_presets::build(slot,visible_kv,occluded_kv,textures,name))
                return find_history(hidden?ids::flat_ignorez:ids::flat);
            apply_hq(visible_kv);
            apply_hq(occluded_kv);
            kv=features::esp::detail::history_material(hidden?std::move(occluded_kv):std::move(visible_kv));
            const auto hname=std::format("materials/dev/amphs_history_preset_{}_{}_{}.vmat",slot,rev,hidden?1:0);
            const std::scoped_lock lock(m_history_mutex);
            if(const auto it=m_history_materials.find(key);it!=m_history_materials.end()) return it->second;
            const auto material=load(kv.c_str(),hname.c_str());
            m_history_materials.emplace(key,material);
            return material;
        }
        switch(id) {
        case ids::liquid: kv=detail::liquid;break;
        case ids::metallic: kv=detail::metallic;break;
        case ids::matte: kv=detail::matte;break;
        case ids::flat: kv=detail::flat;break;
        case ids::bloom: kv=detail::bloom;break;
        case ids::outlines: kv=detail::outlines;break;
        case ids::glow: kv=detail::glow;break;
        case ids::electric: kv=detail::electric;break;
        case ids::distortion: kv=detail::distortion;break;
        case ids::hologram: kv=detail::hologram;break;
        case ids::pearl: kv=detail::pearl;break;
        case ids::liquid_ignorez: kv=detail::liquid_ignorez;break;
        case ids::matte_ignorez: kv=detail::matte_ignorez;break;
        case ids::flat_ignorez: kv=detail::flat_ignorez;break;
        case ids::bloom_ignorez: kv=detail::bloom_ignorez;break;
        case ids::outlines_ignorez: kv=detail::outlines_ignorez;break;
        case ids::glow_ignorez: kv=detail::glow_ignorez;break;
        case ids::distortion_ignorez: kv=detail::distortion_ignorez;break;
        case ids::hologram_ignorez: kv=detail::hologram_ignorez;break;
        case ids::shaded: kv=detail::shaded;break;
        case ids::shaded_ignorez: kv=detail::shaded_ignorez;break;
        case ids::iridescent: kv=detail::iridescent;break;
        case ids::iridescent_ignorez: kv=detail::iridescent_ignorez;break;
        case ids::latex: kv=detail::latex;break;
        case ids::latex_ignorez: kv=detail::latex_ignorez;break;
        case ids::fresnel_glow: kv=detail::fresnel_glow;break;
        case ids::fresnel_glow_ignorez: kv=detail::fresnel_glow_ignorez;break;
        case ids::glass: kv=detail::glass;break;
        case ids::glass_ignorez: kv=detail::glass_ignorez;break;
        case ids::chrome: kv=detail::chrome;break;
        case ids::chrome_ignorez: kv=detail::chrome_ignorez;break;
        case ids::crystal: kv=detail::crystal;break;
        case ids::crystal_ignorez: kv=detail::crystal_ignorez;break;
        case ids::flow: kv=detail::flow;break;
        case ids::flow_ignorez: kv=detail::flow_ignorez;break;
        case ids::dark_matter: kv=detail::dark_matter;break;
        case ids::dark_matter_ignorez: kv=detail::dark_matter_ignorez;break;
        case ids::data: kv=detail::data;break;
        case ids::data_ignorez: kv=detail::data_ignorez;break;
        case ids::purple_glow: kv=detail::purple_glow;break;
        case ids::purple_glow_ignorez: kv=detail::purple_glow_ignorez;break;
        case ids::metallic2: kv=detail::metallic2;break;
        case ids::metallic2_ignorez: kv=detail::metallic2_ignorez;break;
        case ids::weed: kv=detail::weed;break;
        case ids::weed_ignorez: kv=detail::weed_ignorez;break;
        case ids::wireframe: kv=detail::wireframe;break;
        case ids::wireframe_ignorez: kv=detail::wireframe_ignorez;break;
        case ids::ghost: kv=detail::ghost;break;
        case ids::ghost_ignorez: kv=detail::ghost_ignorez;break;
        case ids::ghost_hp: case ids::ghost_hp_ignorez:
            if(!find(id)) return 0; // marcador ainda nao gravado/precacheado
            kv=id==ids::ghost_hp?detail::ghost_hp:detail::ghost_hp_ignorez;break;

        case ids::rose_warp: case ids::rose_warp_ignorez:
        case ids::prism_vortex: case ids::prism_vortex_ignorez: {
            if(!find(id)) return 0;
            const bool rose=id==ids::rose_warp || id==ids::rose_warp_ignorez;
            const bool hidden=id==ids::rose_warp_ignorez || id==ids::prism_vortex_ignorez;
            frame=rose?(detail::rose_ready.load()==detail::rose_frame_count?detail::rose_current.load():0)
                      :(detail::prism_ready.load()==detail::prism_frame_count?detail::prism_current.load():0);
            kv=hidden?detail::flat_ignorez:detail::flat;
            const std::string white="materials/dev/primary_white_color_tga_21186c76.vtex";
            kv.replace(kv.find(white),white.size(),rose?detail::rose_texture_paths[frame]:detail::prism_texture_paths[frame]);
            break;
        }
        default:return 0;
        }
        const auto key=(static_cast<std::uint64_t>(id)<<32)|frame;
        const std::scoped_lock lock(m_history_mutex);
        if(const auto it=m_history_materials.find(key);it!=m_history_materials.end()) return it->second;
        kv=features::esp::detail::history_material(std::move(kv));
        const auto name=std::format("materials/dev/amphs_history_{}_{}.vmat",static_cast<int>(id),frame);
        const auto material=load(kv.c_str(),name.c_str());
        m_history_materials.emplace(key,material);
        return material;
    }

	// Um material real do CS2 tem dezenas de parametros. O count vem CRU da
	// memoria do engine: com ponteiro reciclado ou material meio destruido
	// ele vira lixo, e o loop original iterava esse lixo derefando
	// kv_array + i*0x40 — travava ou crashava na hora. O teto transforma
	// isso em "nao faz nada".
	constexpr int k_max_material_kvs = 4096;

	bool materials::read_kv_table( std::uintptr_t mat, int& count, std::uintptr_t& table )
	{
		if ( !mat )
		{
			return false;
		}

		const auto kv_count = memory::safe_read<int>( mat + 0x18 );
		const auto kv_array = memory::safe_read<std::uintptr_t>( mat + 0x20 );
		if ( !kv_count || !kv_array || !*kv_array )
		{
			return false;
		}

		if ( *kv_count <= 0 || *kv_count > k_max_material_kvs )
		{
			return false;
		}

		count = *kv_count;
		table = *kv_array;
		return true;
	}

	// Nome do parametro no slot. Valida que o ponteiro e mesmo string antes
	// de qualquer strcmp/strncmp em cima dele.
	bool materials::read_kv_name( std::uintptr_t entry, char* out, std::size_t out_size )
	{
		const auto name = memory::safe_read<const char*>( entry + 0x28 );
		return name && *name && memory::safe_string( *name, out, out_size );
	}

	std::string materials::get_texture_path( std::uintptr_t entry )
	{
		const auto handle = memory::safe_read<std::uintptr_t>( entry + 0x10 );
		if ( !handle || !*handle )
		{
			return {};
		}

		const auto resource = memory::safe_read<std::uintptr_t>( *handle + 0x08 );
		if ( !resource || !*resource )
		{
			return {};
		}

		const auto path = memory::safe_read<const char*>( *resource );
		if ( !path || !*path )
		{
			return {};
		}

		char buffer[ 512 ]{};
		if ( !memory::safe_string( *path, buffer, sizeof( buffer ) ) )
		{
			return {};
		}

		return std::string{ buffer };
	}

	namespace
	{
		// Corpo comum do emit_*_kv: os dois eram copia literal um do outro,
		// diferindo so no cabecalho de flags. Unificados pra a validacao abaixo
		// existir num lugar so.
		[[nodiscard]] std::string emit_clone_kv( std::uintptr_t src_mat, const char* header )
		{
			std::string kv = header;

			int kv_count{};
			std::uintptr_t kv_array{};
			if ( !materials::read_kv_table( src_mat, kv_count, kv_array ) )
			{
				// Never create a seemingly valid clone with all original parameters missing.
				return {};
			}

			auto should_skip = [ ]( const char* name ) -> bool
				{
					if ( std::strcmp( name, "shader" ) == 0 )
					{
						return true;
					}

					if ( std::strncmp( name, "F_", 2 ) == 0 )
					{
						return true;
					}

					return false;
				};

			for ( auto i = 0; i < kv_count; ++i )
			{
				const auto entry = kv_array + static_cast< std::uintptr_t >( i ) * 0x40;

				char name[ 256 ]{};
				if ( !materials::read_kv_name( entry, name, sizeof( name ) ) || should_skip( name ) )
				{
					continue;
				}

				const auto texture_slot = memory::safe_read< std::uintptr_t >( entry + 0x10 );
				if ( texture_slot && *texture_slot )
				{
					const auto path = materials::get_texture_path( entry );
					if ( !path.empty( ) )
					{
						kv += std::format( "{} = resource:\"{}\"\n", name, path );
					}

					continue;
				}

				if ( std::strncmp( name, "g_b", 3 ) == 0 )
				{
					const auto value = memory::safe_read< float >( entry );
					if ( value )
					{
						kv += std::format( "{} = {}\n", name, static_cast< int >( *value ) ? 1 : 0 );
					}
					continue;
				}

				if ( std::strncmp( name, "g_n", 3 ) == 0 )
				{
					const auto value = memory::safe_read< float >( entry );
					if ( value )
					{
						kv += std::format( "{} = {}\n", name, static_cast< int >( *value ) );
					}
					continue;
				}

				if ( std::strncmp( name, "g_fl", 4 ) == 0 || std::strncmp( name, "g_f", 3 ) == 0 )
				{
					const auto value = memory::safe_read< float >( entry );
					if ( value )
					{
						kv += std::format( "{} = {}\n", name, *value );
					}
					continue;
				}

				if ( std::strncmp( name, "g_v", 3 ) == 0 )
				{
					const auto vector = memory::safe_read< std::array< float, 4 > >( entry );
					if ( vector )
					{
						kv += std::format(
							"{} = [{}, {}, {}, {}]\n", name, ( *vector )[ 0 ], ( *vector )[ 1 ], ( *vector )[ 2 ], ( *vector )[ 3 ] );
					}
					continue;
				}
			}

			kv += "}\n";
			return kv;
		}
	}

	std::string materials::emit_translucent_kv( std::uintptr_t src_mat )
	{
		return emit_clone_kv(
			src_mat,
			"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} "
			"format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n"
			"{\n"
			"shader = \"csgo_complex.vfx\"\n"
			"F_TRANSLUCENT = 1\n"
			"F_ALPHA_TEST = 0\n"
			"F_ADDITIVE_BLEND = 0\n" );
	}

	std::string materials::emit_ignorez_kv( std::uintptr_t src_mat )
	{
		return emit_clone_kv(
			src_mat,
			"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} "
			"format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n"
			"{\n"
			"shader = \"csgo_complex.vfx\"\n"
			"F_TRANSLUCENT = 1\n"
			"F_DISABLE_Z_BUFFERING = 1\n"
			"F_ALPHA_TEST = 0\n"
			"F_ADDITIVE_BLEND = 0\n" );
	}


	std::uintptr_t materials::load( const char* vmat_data, const char* name, cstypes::strong_handle* out_handle )
	{
		constexpr auto kv3_id = cstypes::kv3_id{ "generic", 0x41B818518343427E, 0xB5F447C23C0CDF8C };

		if ( !vmat_data || !name )
		{
			return 0;
		}

		const auto kv3_set_type = PATTERN( patterns::kv3_alloc );
		const auto kv3_destroy = PATTERN( patterns::kv3_destroy );
		const auto kv3_load = MODULE_EXPORT( "tier0.dll:?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z" );
		const auto material_create = PATTERN( patterns::material_create );
		if ( !kv3_set_type || !kv3_destroy || !kv3_load || !material_create )
		{
			return 0;
		}

		cstypes::key_values3 kv3{};
		if ( memory::call<cstypes::key_values3*>( kv3_set_type, &kv3, 1u, 6u ) != &kv3 )
		{
			return 0;
		}

		cstypes::strong_handle handle{};
		const auto loaded = memory::call<bool>( kv3_load, &kv3, nullptr, vmat_data, &kv3_id, nullptr, 0u );
		if ( loaded )
		{
			memory::call<void*>( material_create, nullptr, &handle, name, &kv3, 0, true );
		}

		// CreateMaterial copies the parsed tree; release the parser-owned value.
		memory::call<void>( kv3_destroy, &kv3, 0u );

		if ( !loaded || !handle.binding )
		{
			return 0;
		}

		const auto material = *reinterpret_cast< const std::uintptr_t* >( handle.binding );
		if ( material )
		{
			std::scoped_lock lock( m_mtx );
			m_handles.push_back( handle );
		}
		if ( out_handle )
		{
			*out_handle = handle;
		}

		return material;
	}

	std::uintptr_t materials::get_or_create_clone( std::uintptr_t src_mat, clone_type type )
	{
        // GeneratePrimitives runs concurrently for different bots. Keep lookup,
        // creation and publication together; load() separately takes m_mtx.
        const std::scoped_lock creation_lock(detail::clone_creation_mutex);
		const auto key = src_mat ^ ( static_cast< std::uint64_t >( type ) << 48 );

		{
			std::scoped_lock lock( m_mtx );
			const auto it = m_map.find( key );
			if ( it != m_map.end( ) )
			{
				return it->second;
			}

			// Leak guard. The cache is keyed by the game material's pointer.
			// If the engine hands out ephemeral per-frame material instances,
			// that pointer changes every frame, the cache never hits, and —
			// because clones are never freed (clear_clones has no caller) —
			// memory grows without bound until the game dies (observed ~130
			// MB/s -> crash when troca de config liga chams). Cap the cache:
			// past the limit we stop minting clones (apply_clone keeps the
			// original material for that primitive). A whole server's player
			// materials number in the low hundreds, so a stable key never trips
			// this; only the ephemeral-key runaway does.
			static constexpr std::size_t k_max_clones = 1024;
			if ( m_map.size( ) >= k_max_clones )
			{
				static bool s_warned = false;
				if ( !s_warned )
				{
					s_warned = true;
					logging::console::print(
						xs( "[materials] clone cache hit cap ({} entries) — key unstable (ephemeral material), leak suppressed; chams may degrade\n" ),
						m_map.size( ) );
				}
				return 0;
			}
		}

		const auto kv = type == clone_type::ignorez ? emit_ignorez_kv( src_mat ) : emit_translucent_kv( src_mat );
		if (kv.empty()) {
			if (detail::clone_logs.fetch_add(1, std::memory_order_relaxed) < 32)
				logging::console::print(xs("[chams] original material {:x}: invalid parameter table; restoration cancelled"), src_mat);
			return 0;
		}
		const auto prefix = type == clone_type::ignorez ? "_ignorez" : "_clone";
		const auto name = std::format( "materials/{}_{:x}.vmat", prefix, src_mat );
		const auto mat = load( kv.c_str( ), name.c_str( ) );
		if (detail::clone_logs.fetch_add(1, std::memory_order_relaxed) < 32)
			logging::console::print(xs("[chams] original material {:x}: clone={:x} mode={} kv_bytes={}"), src_mat, mat, static_cast<int>(type), kv.size());

		{
			std::scoped_lock lock( m_mtx );
			if (mat) m_map.emplace( key, mat );
		}

		return mat;
	}

	std::uintptr_t materials::get_or_create_translucent_scaled( std::uintptr_t src_mat, std::uint8_t opacity_q )
	{
		if ( !src_mat ) return 0;
		opacity_q = static_cast< std::uint8_t >( std::min<int>( opacity_q, 15 ) );
		std::unique_lock creation_lock( detail::clone_creation_mutex );
		// tipos 0/1 ocupam o bit 48; os clones escalados usam 2..17 no mesmo campo
		const auto key = src_mat ^ ( static_cast< std::uint64_t >( 2u + opacity_q ) << 48 );
		{
			std::scoped_lock lock( m_mtx );
			if ( const auto it = m_map.find( key ); it != m_map.end( ) ) return it->second;
			if ( m_map.size( ) >= 1024 ) return 0;   // mesmo cap do get_or_create_clone
		}
		auto kv = emit_translucent_kv( src_mat );
		if ( kv.empty( ) ) return 0;
		// Substitui o parametro se o original ja o traz (chave duplicada = o
		// parser KV3 recusa o material inteiro), senao insere antes do '}'.
		const auto set_param = [ &kv ]( const char* name, const std::string& value ) -> bool
			{
				const std::string key = std::string( name ) + " = ";
				const auto pos = kv.find( "\n" + key );
				if ( pos != std::string::npos )
				{
					const auto line_start = pos + 1;
					const auto line_end = kv.find( '\n', line_start );
					if ( line_end == std::string::npos ) return false;
					kv.replace( line_start, line_end - line_start, key + value );
					return true;
				}
				const auto close = kv.rfind( '}' );
				if ( close == std::string::npos ) return false;
				kv.insert( close, key + value + "\n" );
				return true;
			};
		// opacidade real + superficie fosca (sem o "espelho" do especular/cubemap
		// que o PBR mantem inteiro quando o difuso some): rugosidade 1, metal 0.
		if ( !set_param( "g_flOpacityScale", std::format( "{:.4f}", opacity_q / 15.0f ) )
			|| !set_param( "g_vRoughnessAdjustBrightnessContrast", "[1.0, 0.0, 0.0, 0.0]" )
			|| !set_param( "g_flMetalness", "0" ) )
			return 0;
		const auto name = std::format( "materials/_clone_a{}_{:x}.vmat", static_cast< int >( opacity_q ), src_mat );
		auto mat = load( kv.c_str( ), name.c_str( ) );
		if ( detail::clone_logs.fetch_add( 1, std::memory_order_relaxed ) < 32 )
			logging::console::print( xs( "[chams] original material {:x}: scaled clone={:x} opacity={}/15 kv_bytes={}" ), src_mat, mat, static_cast< int >( opacity_q ), kv.size( ) );
		if ( !mat )
		{
			// diagnostico 1x: o KV inteiro que o motor recusou
			static std::atomic<bool> s_dumped{};
			if ( !s_dumped.exchange( true ) )
			{
				diag::writef( diag::level::warning, "[chams] scaled clone load FAILED, kv follows (%zu bytes)", kv.size( ) );
				for ( std::size_t off = 0; off < kv.size( ); off += 900 )
					diag::writef( diag::level::warning, "[chams] kv: %s", kv.substr( off, 900 ).c_str( ) );
			}
			// cai no clone translucido normal (opacidade vem do alpha da instancia);
			// solta o lock de criacao: get_or_create_clone pega o mesmo mutex
			creation_lock.unlock( );
			mat = get_or_create_clone( src_mat, clone_type::translucent );
			return mat;
		}
		{
			std::scoped_lock lock( m_mtx );
			m_map.emplace( key, mat );
		}
		return mat;
	}

	std::uintptr_t materials::find_colored(settings::esp::cham_ids id, const xdraw::color& color,
        std::uintptr_t scene_object, unsigned channel, bool historical)
    {
        using ids = settings::esp::cham_ids;
        const bool invisible = id == ids::wireframe_ignorez;
        if (id != ids::wireframe && !invisible)
            return historical ? find_history(id) : find(id);

        const std::scoped_lock lock(detail::wire_color_mutex);
        // Source KV values are not the renderer's compiled constants. Keep
        // compiled materials immutable and share only an EXACT RGBA/depth match.
        const std::uint64_t key = std::uint64_t(color.val) | (std::uint64_t(invisible)<<32) | (std::uint64_t(historical)<<33);
        if (const auto it=detail::wire_colors.find(key);it!=detail::wire_colors.end())
            return it->second.material;
        const auto fallback=invisible ? ids::flat_ignorez : ids::flat;
        if (detail::wire_colors.size()>=4096) {
            if (detail::wire_color_logs++<64)
                logging::console::print(xs("[chams] wireframe RGBA cache full; tinted flat fallback"));
            return historical ? find_history(fallback) : find(fallback);
        }
        // The native parameter expression performs SrgbGammaToLinear(this).
        // Supply sRGB here; pre-converting it would apply gamma twice.
        const auto rgba=color.to_float();
        std::string kv=invisible ? detail::wireframe_ignorez : detail::wireframe;
        const auto begin=kv.find("g_vOverrideColor = ");
        const auto end=kv.find(']',begin);
        kv.replace(begin,end-begin+1,std::format("g_vOverrideColor = [{}, {}, {}, {}]",rgba[0],rgba[1],rgba[2],rgba[3]));
        if(historical)kv=features::esp::detail::history_material(std::move(kv));
        const auto name=std::format("materials/dev/amphs_wire_rgba_{:x}.vmat",key);
        const auto material=load(kv.c_str(),name.c_str());
        if(detail::wire_color_logs++<64)
            logging::console::print(xs("[chams] wireframe compiled rgba={:08x} depth={} history={} material={:x} scene={:x} pass={}"),
                color.val,invisible,historical,material,scene_object,channel);
        if(!material)return historical ? find_history(fallback) : find(fallback);
        detail::wire_colors.emplace(key,detail::wire_color_slot{material});
        return material;
	}

	// chave do pool: escala quantizada em 0,05 (bits 48..56) + RGB do corpo
	// (24..47) + RGB da borda (0..23). Nunca 0 (escala >= 1).
	static std::uint64_t dissolve_key( float noise_scale, const xdraw::color& body, const xdraw::color& edge )
	{
		const auto scale = static_cast< std::uint64_t >( std::clamp( std::lround( noise_scale * 20.0f ), 1l, 400l ) );
		const auto rgb = []( const xdraw::color& c ) { return ( std::uint64_t( c.r ) << 16 ) | ( std::uint64_t( c.g ) << 8 ) | std::uint64_t( c.b ); };
		return ( scale << 48 ) | ( rgb( body ) << 24 ) | rgb( edge );
	}

	// Render workers: registra o pedido e so le. 0 enquanto o pool do alvo com
	// essa chave nao esta completo (o chamador cai no ragdoll chams normal) —
	// servir degrau parcial piscaria entre dissolve e chams durante a queima.
	std::uintptr_t materials::find_dissolve( int slot, bool edge, float threshold, float noise_scale, const xdraw::color& body_color, const xdraw::color& edge_color )
	{
		if ( slot < 0 || slot >= static_cast< int >( k_dissolve_slots ) )
		{
			return 0;
		}
		auto& s = detail::dissolve_slots[ static_cast< std::size_t >( slot ) ];
		const auto key = dissolve_key( noise_scale, body_color, edge_color );
		if ( s.wanted.load( std::memory_order_relaxed ) != key )
		{
			s.wanted.store( key, std::memory_order_release );
		}
		if ( s.built.load( std::memory_order_acquire ) != k_dissolve_steps || s.key.load( std::memory_order_acquire ) != key )
		{
			return 0;
		}

		constexpr auto last = static_cast< int >( k_dissolve_steps ) - 1;
		const auto clamped = std::clamp( threshold, 0.0f, 1.0f );
		const auto step = static_cast< std::size_t >( std::clamp( static_cast< int >( std::lround( clamped * last ) ), 0, last ) );
		return ( edge ? s.edge : s.body )[ step ].load( std::memory_order_acquire );
	}

	// Thread do jogo (load_deferred, stage 7). Pra cada alvo com pedido do
	// render, precacheia o ruido e cunha o pool no MESMO frame,
	// k_dissolve_steps_per_frame degraus por frame (um alvo por vez) — mesmo
	// fluxo do prism vortex / weed.
	void materials::warm_dissolve( )
	{
		if ( detail::dissolve_failed )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		detail::dissolve_slot* target = nullptr;
		for ( auto& s : detail::dissolve_slots )
		{
			const auto wanted = s.wanted.load( std::memory_order_acquire );
			if ( !wanted )
			{
				continue;
			}
			if ( wanted != s.key.load( std::memory_order_relaxed ) )
			{
				if ( wanted != s.last_wanted )
				{
					s.last_wanted = wanted;
					s.wanted_since = now;
				}
				// pool existente: espera a cor/escala parar de mudar (color picker
				// arrastando pediria um pool por frame)
				if ( s.key.load( std::memory_order_relaxed ) && now - s.wanted_since < detail::k_dissolve_debounce )
				{
					continue;
				}
				if ( detail::dissolve_created + 2 * k_dissolve_steps > detail::k_dissolve_cap )
				{
					if ( !detail::dissolve_cap_warned )
					{
						detail::dissolve_cap_warned = true;
						logging::console::print( xs( "[dissolve] cap de {} materiais atingido neste mapa; ragdoll chams normal" ), detail::k_dissolve_cap );
					}
					continue;
				}
				// built cai ANTES de trocar chave/pool: o render para de ler o pool velho
				s.built.store( 0, std::memory_order_release );
				for ( auto& m : s.body )
					m.store( 0, std::memory_order_release );
				for ( auto& m : s.edge )
					m.store( 0, std::memory_order_release );
				s.key.store( wanted, std::memory_order_release );
			}
			if ( s.built.load( std::memory_order_relaxed ) < k_dissolve_steps )
			{
				target = &s;
				break;
			}
		}
		if ( !target )
		{
			return;
		}

		if ( !detail::dissolve_written )
		{
			if ( !prepare_dissolve_noise( ) )
			{
				detail::dissolve_failed = true;
				logging::console::print( xs( "[dissolve] falha ao gravar o ruido em csgo/materials/chams\n" ) );
				return;
			}
			detail::dissolve_written = true;
		}

		struct buffer_string
		{
			std::uint32_t unknown1{};
			std::uint32_t unknown2{ 0xc00000c8 };
			union { std::uintptr_t ptr; std::uint8_t data[ 0xc8 ]; };
			std::uintptr_t unknown3{};
			std::uintptr_t unknown4{};
		} buffer{};
		const auto init_path = PATTERN( patterns::init_particle_path_buffer );
		const auto precache = PATTERN( patterns::resource_system_precache );
		if ( !init_path || !precache || !addresses::globals::resource_system )
		{
			detail::dissolve_failed = true;
			logging::console::print( xs( "[dissolve] resource system indisponivel; ragdoll chams normal\n" ) );
			return;
		}
		memory::call<void>( init_path, &buffer, xs( "materials/chams/dissolve_noise_png.vtex" ) );
		buffer.unknown4 = 'xetv';
		memory::call<void>( precache, addresses::globals::resource_system, &buffer, "" );

		const auto key = target->key.load( std::memory_order_relaxed );
		const auto scale = static_cast< float >( ( key >> 48 ) & 0x1ff ) / 20.0f;
		const auto unpack = []( std::uint64_t rgb ) -> std::array<float, 3>
			{
				return { static_cast< float >( ( rgb >> 16 ) & 0xff ) / 255.0f, static_cast< float >( ( rgb >> 8 ) & 0xff ) / 255.0f, static_cast< float >( rgb & 0xff ) / 255.0f };
			};
		const auto body_rgb = unpack( key >> 24 );
		const auto edge_rgb = unpack( key );
		const auto slot_index = static_cast< std::size_t >( target - detail::dissolve_slots.data( ) );

		constexpr auto last = static_cast< std::uint32_t >( k_dissolve_steps ) - 1;
		const auto built = target->built.load( std::memory_order_relaxed );
		const auto end = std::min<std::uint32_t>( built + detail::k_dissolve_steps_per_frame, k_dissolve_steps );
		for ( auto step = built; step < end; ++step )
		{
			// step 0 = referencia 0 (tudo passa); ultimo = 1.01 (nada passa, alpha <= 1).
			const auto t = static_cast< float >( step ) / static_cast< float >( last );
			const auto reference = step == 0 ? 0.0f : ( step == last ? 1.01f : t );
			const auto char_scale = 1.0f - 0.45f * t; // corpo escurece (carboniza) conforme queima

			for ( const auto edge : { true, false } )
			{
				const auto& rgb = edge ? edge_rgb : body_rgb;
				const auto k = edge ? 1.0f : char_scale;
				std::string kv = edge ? detail::dissolve_edge : detail::dissolve_body;
				const auto replace_all = [ &kv ]( std::string_view token, const std::string& value )
					{
						for ( auto pos = kv.find( token ); pos != std::string::npos; pos = kv.find( token, pos + value.size( ) ) )
							kv.replace( pos, token.size( ), value );
					};
				replace_all( "__REF__", std::format( "{:.4f}", reference ) );
				replace_all( "__SCALE__", std::format( "{:.3f}", scale ) );
				replace_all( "__R__", std::format( "{:.4f}", rgb[ 0 ] * k ) );
				replace_all( "__G__", std::format( "{:.4f}", rgb[ 1 ] * k ) );
				replace_all( "__B__", std::format( "{:.4f}", rgb[ 2 ] * k ) );

				const auto name = std::format( "materials/dev/amphs_dissolve_{}_{}_{}_{:x}.vmat", edge ? "edge" : "body", slot_index, step, key );
				const auto material = load( kv.c_str( ), name.c_str( ) );
				if ( !material )
				{
					detail::dissolve_failed = true;
					logging::console::print( xs( "[dissolve] material {} nao criou (csgo_complex F_ALPHA_TEST); ragdoll chams normal" ), name );
					return;
				}
				++detail::dissolve_created;
				( edge ? target->edge : target->body )[ step ].store( material, std::memory_order_release );
			}
		}

		target->built.store( end, std::memory_order_release );
		if ( end == k_dissolve_steps )
		{
			logging::console::print( xs( "[dissolve] pool pronto: alvo {} escala {:.2f} corpo {:06x} borda {:06x}" ), slot_index, scale, ( key >> 24 ) & 0xffffff, key & 0xffffff );
		}
	}

	// level_shutdown (via clear_clones): os materiais morrem com o mapa. O
	// pedido (wanted) fica: o pool do alvo e recunhado logo no mapa novo.
	void materials::reset_dissolve( )
	{
		for ( auto& s : detail::dissolve_slots )
		{
			s.built.store( 0, std::memory_order_release );
			s.key.store( 0, std::memory_order_release );
			for ( auto& m : s.body )
				m.store( 0, std::memory_order_release );
			for ( auto& m : s.edge )
				m.store( 0, std::memory_order_release );
			s.last_wanted = 0;
		}
		detail::dissolve_created = 0;
		detail::dissolve_failed = false;
		detail::dissolve_cap_warned = false;
	}

	void materials::clear_clones( )
	{
		{const std::scoped_lock lock(detail::wire_color_mutex); detail::wire_colors.clear(); detail::wire_color_logs = 0;}
		detail::clone_logs.store(0, std::memory_order_relaxed);
        {const std::scoped_lock lock(m_history_mutex);m_history_materials.clear();}
		reset_rose_warp( );
		reset_prism_vortex( );
		reset_dissolve( );
		reset_presets( );
        const std::scoped_lock creation_lock(detail::clone_creation_mutex);
		std::scoped_lock lock( m_mtx );
		m_map.clear( );
	}

	// Corpo KV3 dos embutidos para o "export built-in" do editor de presets.
	// So os materiais estaticos (rose warp/prism vortex sao flipbook).
	const char* material_presets::builtin_kv( settings::esp::cham_ids id )
	{
		using ids = settings::esp::cham_ids;
		switch ( settings::esp::to_visible_cham( id ) )
		{
		case ids::liquid: return detail::liquid;
		case ids::metallic: return detail::metallic;
		case ids::matte: return detail::matte;
		case ids::flat: return detail::flat;
		case ids::bloom: return detail::bloom;
		case ids::outlines: return detail::outlines;
		case ids::glow: return detail::glow;
		case ids::electric: return detail::electric;
		case ids::distortion: return detail::distortion;
		case ids::hologram: return detail::hologram;
		case ids::pearl: return detail::pearl;
		case ids::shaded: return detail::shaded;
		case ids::iridescent: return detail::iridescent;
		case ids::latex: return detail::latex;
		case ids::fresnel_glow: return detail::fresnel_glow;
		case ids::glass: return detail::glass;
		case ids::chrome: return detail::chrome;
		case ids::crystal: return detail::crystal;
		case ids::flow: return detail::flow;
		case ids::dark_matter: return detail::dark_matter;
		case ids::data: return detail::data;
		case ids::purple_glow: return detail::purple_glow;
		case ids::metallic2: return detail::metallic2;
		case ids::weed: return detail::weed;
		case ids::wireframe: return detail::wireframe;
		case ids::ghost: return detail::ghost;
		default: return nullptr;
		}
	}

	void materials::set_material_vec3( std::uintptr_t mat, const char* param_name, float x, float y, float z )
	{
		if ( !param_name )
		{
			return;
		}

		int kv_count{};
		std::uintptr_t kv_array{};
		if ( !read_kv_table( mat, kv_count, kv_array ) )
		{
			return;
		}

		for ( auto i = 0; i < kv_count; ++i )
		{
			const auto entry = kv_array + static_cast< std::uintptr_t >( i ) * 0x40;

			char name[ 256 ]{};
			if ( !read_kv_name( entry, name, sizeof( name ) ) || std::strcmp( name, param_name ) != 0 )
			{
				continue;
			}

			// Escrita seguida de retorno: se o slot nao for gravavel, sair sem
			// tentar os proximos preserva o comportamento antigo (primeiro match
			// vence) sem levar um AV.
			(void) memory::safe_write< std::array< float, 3 > >( entry, { x, y, z } );
			return;
		}
	}

} // namespace systems
