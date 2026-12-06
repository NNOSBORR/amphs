#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <core/player_vote.hpp>
#include <core/features/changer/synchronization.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/security/security.hpp>
#include <core/rendering/rendering.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/movement/recorder.hpp>
#include <core/features/movement/recorder_ghost.hpp>
#include <core/features/movement/pixel_surf_spots.hpp>
#include <core/features/movement/mesh_spots.hpp>
#include <core/features/movement/autotest.hpp>
#include <core/features/movement/view_keep.hpp>
#include <core/features/world/primitive_scope.hpp>
#include <core/features/world/surface_weather.hpp>
#include <core/features/world/world_theme.hpp>
#include <core/features/world/deep_snow.hpp>
#include <core/features/world/frost.hpp>
#include <core/features/world/time_of_day.hpp>
#include <core/features/world/night_lights.hpp>
#include <core/features/world/flashlight.hpp>
#include <core/features/world/nade_trail.hpp>
#include <core/features/movement/player_particles.hpp>
#include <core/features/world/grenade_colors.hpp>
#include <core/features/world/flash_color.hpp>
#include <core/features/world/impl/postfx/postfx_depth.hpp>
#include <core/features/world/scene_layers.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/features/esp/glow_outline.hpp>
#include <core/features/esp/aura.hpp>
#include <core/features/world/smoke_alpha.hpp>
#include <core/features/world/blood_color.hpp>
#include <core/features/world/rain_audio.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/vcompmat_watch.hpp>
#include <core/features/changer/anim_overrides.hpp>
#include <core/features/changer/bomb_code.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/preview/uv_scan.hpp>
#include <core/features/world/bomb_led.hpp>
#include <core/features/misc/game_hud.hpp>
#include <core/features/misc/performance.hpp>
#include <core/features/misc/flash_guard.hpp>
#include <protection/game_addresses.hpp>
#include <core/lua/lua.hpp>
#include "../hooks.hpp"

namespace hooks {

	namespace {

		// Destrutor (slot 0) do protobuf CCSUsrMsg_ReportHit. Pela pattern nao
		// dava: o corpo e identico ao de ~100 outros destrutores de protobuf e so
		// o `lea rax,[vtable]` distingue — deslocamento cravado que quebrava a
		// cada update (morto de 2026-09-09 a 2026-10-08). Pelo RTTI nao quebra.
		// Confere que o slot 0 carrega a PROPRIA vtable (+0xF: lea rax,[rip+d]),
		// senao e um destrutor dobrado/compartilhado e o hook pegaria outra classe.
		std::uintptr_t resolve_report_hit_dtor () {
			const auto client = memory::get_module_base (xs ("client.dll"));
			const auto vtable = client ? memory::find_vtable_by_rtti (client, xs ("CCSUsrMsg_ReportHit")) : 0;
			const auto dtor = vtable ? memory::safe_read<std::uintptr_t> (vtable).value_or (0) : 0;
			if (!dtor) {
				return 0;
			}

			constexpr std::uintptr_t k_lea = 0xF;
			const auto opcode = memory::safe_read<std::uint32_t> (dtor + k_lea).value_or (0) & 0xFFFFFF;
			const auto disp = memory::safe_read<std::int32_t> (dtor + k_lea + 3).value_or (0);
			if (opcode != 0x058D48 || dtor + k_lea + 7 + static_cast<std::intptr_t> (disp) != vtable) {
				logging::console::print (xs ("[hooks] parse_report_hit: CCSUsrMsg_ReportHit dtor layout changed, skipped"));
				return 0;
			}

			return dtor;
		}

		// Fullbright (porte do neverwin, RE 2026-10-28): em vez de mexer em cvar,
		// grava um vec4 de cor (hash 0x8310AEF1) nos atributos do CSceneView —
		// antes/depois do slot 0 dos pipelines csgo e 3d skybox e depois do
		// view_ambient_copy (que reescreve o ambiente da view). O setter e o
		// set_shader_param (mesmo do neverwin), chamado pelo trampolim.
		constexpr std::uint32_t k_fullbright_hash{ 0x8310AEF1 };
		std::uintptr_t g_scene_view_vtable{};
		std::uint32_t g_scene_view_attrs{};

		// Slot 53 do CSceneView = `lea rax,[rcx+disp32]; ret` -> disp = atributos.
		void resolve_scene_view () {
			const auto scenesystem = memory::get_module_base (xs ("scenesystem.dll"));
			const auto vtable = scenesystem ? memory::find_vtable_by_rtti (scenesystem, xs ("CSceneView")) : 0;
			const auto getter = vtable ? memory::safe_read<std::uintptr_t> (vtable + 53 * sizeof (std::uintptr_t)).value_or (0) : 0;
			const auto head = getter ? memory::safe_read<std::uint32_t> (getter).value_or (0) & 0xFFFFFF : 0;
			const auto disp = getter ? memory::safe_read<std::uint32_t> (getter + 3).value_or (0) : 0;
			const auto ret = getter ? memory::safe_read<std::uint8_t> (getter + 7).value_or (0) : 0;
			if (head != 0x818D48 || ret != 0xC3 || !disp || disp > 0x20000) {
				logging::console::print (xs ("[fullbright] CSceneView attributes getter not verified, view path off"));
				return;
			}
			g_scene_view_vtable = vtable;
			g_scene_view_attrs = disp;
		}

		std::uintptr_t resolve_pipeline_slot0 (const char* class_name) {
			const auto client = memory::get_module_base (xs ("client.dll"));
			const auto vtable = client ? memory::find_vtable_by_rtti (client, class_name) : 0;
			return vtable ? memory::safe_read<std::uintptr_t> (vtable).value_or (0) : 0;
		}

		void write_fullbright_view (std::uintptr_t view) {
			if (!view || !g_scene_view_vtable || memory::safe_read<std::uintptr_t> (view).value_or (0) != g_scene_view_vtable) {
				return;
			}
			cheat::write_fullbright (view + g_scene_view_attrs);
		}

	} // namespace

	bool cheat::initialize () {
		if (!hooking::manager::create ({
			{ &m_present, &present, xs ("present"), addresses::functions::present },
			{ &m_resize_buffers, &resize_buffers, xs ("resize_buffers"), addresses::functions::resize_buffers }
			})) {
			return false;
		}

		const hooking::manager::entry feature_hooks[] {
			{ &m_cmd_interpreter, &cmd_interpreter, xs ("cmd_interpreter"), PATTERN (patterns::cmd_interpreter) },
			{ &m_frame_stage_notify, &frame_stage_notify, xs ("frame_stage_notify"), PATTERN (patterns::frame_stage_notify) },
			{ &m_create_move, &create_move, xs ("create_move"), PATTERN (patterns::create_move) },
			{ &m_handle_view_angles, &handle_view_angles, xs ("handle_view_angles"), PATTERN (patterns::handle_view_angles) },
			{ &m_add_entity, &add_entity, xs ("add_entity"), PATTERN (patterns::add_entity) },
			{ &m_remove_entity, &remove_entity, xs ("remove_entity"), PATTERN (patterns::remove_entity) },
			{ &m_render_view, &render_view, xs ("render_view"), PATTERN (patterns::render_view) },
			{ &m_draw_skybox_array, &draw_skybox_array, xs ("draw_skybox_array"), PATTERN (patterns::draw_skybox_array) },
			{ &m_light_scene_object, &light_scene_object, xs ("light_scene_object"), PATTERN (patterns::light_scene_object) },
			{ &m_draw_scene_object_array, &draw_scene_object_array, xs ("draw_scene_object_array"), PATTERN (patterns::draw_scene_object_array) },
			{ &m_draw_scene_object, &draw_scene_object, xs ("draw_scene_object"), PATTERN (patterns::draw_scene_object) },
			{ &m_is_glowing, &is_glowing, xs ("is_glowing"), PATTERN (patterns::is_glowing) },
			{ &m_get_glow_color, &get_glow_color, xs ("get_glow_color"), PATTERN (patterns::get_glow_color) },
			{ &m_glow_pawn_think, &glow_pawn_think, xs ("glow_pawn_think"), PATTERN (patterns::glow_pawn_think) },
			{ &m_glow_near_draw, &glow_near_draw, xs ("glow_near_draw"), PATTERN (patterns::glow_near_draw) },
			{ &m_generate_primitives, &generate_primitives, xs ("generate_primitives"), PATTERN (patterns::generate_primitives) },
			{ &m_parse_report_hit, &parse_report_hit, xs ("parse_report_hit"), resolve_report_hit_dtor () },
			{ &m_setup_fog, &setup_fog, xs ("setup_fog"), PATTERN (patterns::setup_fog) },
			{ &m_set_shader_param, &set_shader_param, xs ("set_shader_param"), PATTERN (patterns::set_shader_param) },
			{ &m_set_postprocess_vec, &set_postprocess_vec, xs ("set_postprocess_vec"), PATTERN (patterns::set_postprocess_vec) },
			{ &m_override_view, &override_view, xs ("override_view"), PATTERN (patterns::override_view) },
			{ &m_update_fov_sensitivity, &update_fov_sensitivity, xs ("update_fov_sensitivity"), PATTERN (patterns::update_fov_sensitivity) },
			{ &m_viewmodel_get_offset, &viewmodel_get_offset, xs ("viewmodel_get_offset"), PATTERN (patterns::viewmodel_get_offset) },
			{ &m_viewmodel_update_setup_view, &viewmodel_update_setup_view, xs ("viewmodel_update_setup_view"), PATTERN (patterns::viewmodel_update_setup_view) },
			{ &m_viewmodel_calc, &viewmodel_calc, xs ("viewmodel_calc"), PATTERN (patterns::viewmodel_calc) },
			{ &m_render_scope, &render_scope, xs ("render_scope"), PATTERN (patterns::render_scope) },
			{ &m_render_crosshair, &render_crosshair, xs ("render_crosshair"), PATTERN (patterns::render_crosshair) },
			{ &m_prepare_scene_material, &prepare_scene_material, xs ("prepare_scene_material"), PATTERN (patterns::prepare_scene_material) },
			// ⛔ REVERTIDO 05/08 (2ª vez): com este hook as skins de ARMA somem de novo
			// e a faca troca de modelo mas fica sem skin. O hook do build (ou o vfunc
			// do item view chamado a partir dele) quebra a montagem. Estado bom =
			// SO o composite_material_from_vars.
			//{ &m_build_composite_material, &build_composite_material, xs ("build_composite_material"), PATTERN (patterns::build_composite_material) },
			{ &m_post_network_data_received, &post_network_data_received, xs ("post_network_data_received"), PATTERN (patterns::post_network_data_received) },
			{ &m_draw_overhead, &draw_overhead, xs ("draw_overhead"), PATTERN (patterns::draw_overhead) },
			{ &m_draw_legs, &draw_legs, xs ("draw_legs"), PATTERN (patterns::draw_legs) },
			{ &m_get_transforms_for_hitbox_list, &get_transforms_for_hitbox_list, xs ("get_transforms_for_hitbox_list"), PATTERN (patterns::get_transforms_for_hitbox_list) },
			{ &m_sort_primitives, &sort_primitives, xs ("sort_primitives"), PATTERN (patterns::sort_primitives) },
			{ &m_level_initialization, &level_initialization, xs ("level_initialization"), PATTERN (patterns::level_initialization) },
			{ &m_level_shutdown, &level_shutdown, xs ("level_shutdown"), PATTERN (patterns::level_shutdown) },
			{ &m_read_frame_input, &read_frame_input, xs ("read_frame_input"), PATTERN (patterns::read_frame_input) },
			{ &m_process_input_event, &process_input_event, xs ("process_input_event"), PATTERN (patterns::process_input_event) },
			{ &m_render_smoke, &render_smoke, xs ("render_smoke"), PATTERN (patterns::render_smoke) },
			{ &m_draw_flash_effect, &draw_flash_effect, xs ("draw_flash_effect"), PATTERN (patterns::draw_flash_effect) },
			{ &m_land_effects, &land_effects, xs ("land_effects"), PATTERN (patterns::land_effects) },
			{ &m_set_info, &set_info, xs ("set_info"), PATTERN (patterns::set_info) },
			{ &m_hud_reticle_apply, &hud_reticle_apply, xs ("hud_reticle_apply"), PATTERN (patterns::hud_reticle_apply) },
			// object snow: gatilho do motor (scene_layers.cpp; RE em ida_work/cs2_20261007/translucent_hook.md)
			{ &m_scene_batch_begin, &scene_batch_begin, xs ("scene_batch_begin"), PATTERN (patterns::scene_batch_begin) },
			{ &m_view_ambient_copy, &view_ambient_copy, xs ("view_ambient_copy"), PATTERN (patterns::view_ambient_copy) },
			// frost nativo: "keep indoors" (features/world/frost.hpp)
			{ &m_frost_sky_test, &frost_sky_test, xs ("frost_sky_test"), PATTERN (patterns::frost_sky_test) }
		};

		// Fullbright: slot 0 dos dois pipelines (por RTTI). Se os dois apontarem
		// pra mesma funcao, um hook so cobre ambos.
		resolve_scene_view ();
		const auto pipeline_csgo = resolve_pipeline_slot0 (xs ("CRenderingPipelineCsgo"));
		const auto pipeline_sky = resolve_pipeline_slot0 (xs ("CRenderingPipelineCsgo3DSkybox"));
		if (pipeline_csgo && !hooking::manager::create ({ { &m_pipeline_csgo, &pipeline_csgo_hook, xs ("pipeline_csgo"), pipeline_csgo } })) {
			logging::console::print (xs ("skipping unavailable hook: pipeline_csgo"));
		}
		if (pipeline_sky && pipeline_sky != pipeline_csgo
			&& !hooking::manager::create ({ { &m_pipeline_csgo_3dsky, &pipeline_csgo_3dsky_hook, xs ("pipeline_csgo_3dsky"), pipeline_sky } })) {
			logging::console::print (xs ("skipping unavailable hook: pipeline_csgo_3dsky"));
		}

		auto unavailable_hooks = 0u;
		for (const auto& entry : feature_hooks) {
			if (!hooking::manager::create ({ entry })) {
				++unavailable_hooks;
				logging::console::print (xs ("skipping unavailable hook: {}"), entry.name);
			}
		}

		// Paintkit colors: 3 MIDHOOKS (nao entram na lista acima — sao ancorados no
		// MEIO das funcoes de composite, e nao na entrada).
        features::changer::g_paintkit_colors.install ();
		// Listener do tier0 pro "vCompMat failed to load" (arma cinza = fallback missing_paintkit)
		features::changer::vcompmat_watch::install( );
		// Blood color: 2 midhooks no FX_CSBloodSpray (em volta do create, nao nele)
		features::world::g_blood_color.install( );
		features::changer::equipment::install_unlock();
		features::esp::player::g_sound.install_hook();

		if (unavailable_hooks) {
			logging::console::print (
				xs ("feature hooks initialized with {} unavailable"),
				unavailable_hooks);
		}

		// Resolve SetGlow + NOPa proximity-fade jnz. Roda 1x aqui pra ter tudo
		// pronto antes do primeiro frame render.
		features::esp::player::g_glow.install_extras( );

		// World Chams: cobre as DrawArray das demais SceneObjectDescs (sem isto
		// parte da geometria do mapa nunca passa pelo nosso draw e nao pinta).
		install_scene_desc_hooks( );

		// Object snow: confere offsets no codigo do Begin + vtable do contexto de
		// software. Falhou => gatilho do motor desligado (heuristica D3D segue).
		(void) features::world::scene_layers::install( reinterpret_cast< std::uintptr_t >( m_scene_batch_begin.get_target( ) ) );

		return true;
	}

	// Porte da arquitetura final do World Chams do vixy antigo (misc.cpp v3,
	// 2026-07-11): cada SceneObjectDesc (Base/CScene/Aggregate/InstancedMesh/
	// Animatable) tem um DrawArray PROPRIO com a MESMA assinatura, e cada uma
	// desenha uma fatia da geometria. O pattern draw_scene_object resolve so UMA
	// delas — dai "world chams pinta parcial" em mapas que desenham pelo resto.
	// As vtables sao achadas em runtime por RTTI e o INDICE do slot de DrawArray
	// e descoberto comparando com o endereco que o pattern ja resolveu: se nada
	// bater (update mudou layout), nao hooka nada e a cobertura fica a atual —
	// degrada seguro, nunca chuta slot. Animatable fica FORA de proposito: e a
	// desc dos meshes skinned (players/ragdolls); material flat nao skina e
	// sobrescreveria a chams dedicada (bug ja vivido no vixy antigo).
	void cheat::install_scene_desc_hooks( )
	{
		const auto hooked_draw = reinterpret_cast< std::uintptr_t >( m_draw_scene_object.get_target( ) );
		if ( !hooked_draw )
		{
			return;
		}

		const auto scene_base = memory::get_module_base( xs( "scenesystem.dll" ) );
		if ( !scene_base )
		{
			return;
		}
		const auto scene_end = scene_base + memory::get_module_size( scene_base );

		// Animatable NAO entra aqui (so as descs de geometria de mundo).
		std::array<std::uintptr_t, 4> vtables{
			memory::find_vtable_by_rtti( scene_base, xs( "CBaseSceneObjectDesc" ) ),
			memory::find_vtable_by_rtti( scene_base, xs( "CSceneObjectDesc" ) ),
			memory::find_vtable_by_rtti( scene_base, xs( "CAggregateSceneObjectDesc" ) ),
			memory::find_vtable_by_rtti( scene_base, xs( "CInstancedMeshSceneObjectDesc" ) )
		};

		// Descobre o slot de DrawArray: e o slot cujo ponteiro em alguma das
		// vtables e exatamente a funcao que o pattern ja hookou. A vtable que
		// bateu vira REFERENCIA pra validar as outras.
		auto slot = std::size_t{ static_cast< std::size_t >( -1 ) };
		auto reference_vtable = std::uintptr_t{};
		for ( const auto vtable : vtables )
		{
			if ( !vtable || reference_vtable )
			{
				continue;
			}

			for ( auto candidate = std::size_t{}; candidate < 16 && slot == static_cast< std::size_t >( -1 ); ++candidate )
			{
				const auto entry = memory::safe_read<std::uintptr_t>( vtable + candidate * sizeof( std::uintptr_t ) );
				if ( entry && *entry == hooked_draw )
				{
					slot = candidate;
					reference_vtable = vtable;
				}
			}
		}

		if ( slot == static_cast< std::size_t >( -1 ) )
		{
			logging::console::print( xs( "world: scene desc draw slot not found, extra coverage off" ) );
			return;
		}

		// Invariante da familia (IDA scenesystem build 28/07): todas as descs
		// compartilham o MESMO stub no slot 2. Uma vtable de sub-objeto (heranca
		// multipla) nao compartilha — e assim que a vtable errada e rejeitada
		// mesmo se o RTTI finder devolver a COL errada.
		const auto shared_stub = memory::safe_read<std::uintptr_t>( reference_vtable + 2 * sizeof( std::uintptr_t ) );
		if ( !shared_stub || !*shared_stub )
		{
			return;
		}

		constexpr std::array<std::uintptr_t( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, int, int, std::uintptr_t, std::uintptr_t, std::uintptr_t ), 4> detours{
			&draw_scene_object_desc_0, &draw_scene_object_desc_1,
			&draw_scene_object_desc_2, &draw_scene_object_desc_3
		};

		std::array<std::uintptr_t, 5> seen{ hooked_draw };
		auto seen_count = std::size_t{ 1 };
		auto hook_index = std::size_t{};

		for ( const auto vtable : vtables )
		{
			if ( !vtable || hook_index >= detours.size( ) )
			{
				continue;
			}

			const auto stub = memory::safe_read<std::uintptr_t>( vtable + 2 * sizeof( std::uintptr_t ) );
			if ( !stub || *stub != *shared_stub )
			{
				continue;
			}

			const auto entry = memory::safe_read<std::uintptr_t>( vtable + slot * sizeof( std::uintptr_t ) );
			if ( !entry || !*entry || *entry < scene_base || *entry >= scene_end )
			{
				continue;
			}

			// Descs podem compartilhar a mesma funcao — nunca hookar 2x.
			auto duplicate = false;
			for ( auto i = std::size_t{}; i < seen_count; ++i )
			{
				if ( seen[ i ] == *entry )
				{
					duplicate = true;
					break;
				}
			}
			if ( duplicate )
			{
				continue;
			}

			if ( hooking::manager::create( {
				{ &m_draw_scene_object_descs[ hook_index ],
				  reinterpret_cast< void* >( detours[ hook_index ] ),
				  xs( "draw_scene_object_desc" ), *entry } } ) )
			{
				seen[ seen_count++ ] = *entry;
				++hook_index;
			}
		}

		logging::console::print( xs( "world: scene desc draw coverage: +{} hooks (slot {})" ), hook_index, slot );

		// Transparent props: slot 4 da desc do aggregate (gerador de primitivas).
		if ( const auto agg_vtable = vtables[ 2 ] )
		{
			const auto gen = memory::safe_read<std::uintptr_t>( agg_vtable + 4 * sizeof( std::uintptr_t ) );
			if ( gen && *gen >= scene_base && *gen < scene_end
				&& hooking::manager::create( { { &m_aggregate_generate, reinterpret_cast< void* >( &aggregate_generate ), xs( "aggregate_generate" ), *gen } } ) )
			{
				logging::console::print( xs( "world: aggregate generate hook ok (scenesystem+{:#x})" ), *gen - scene_base );
			}
		}
	}

	char __fastcall cheat::aggregate_generate( std::uintptr_t a1, std::uintptr_t object, std::uintptr_t ctx, std::uintptr_t a4 )
	{
		{
			diag::exception_scope exception_scope{ "world: aggregate generate" };
			features::world::g_scene.on_aggregate_generate( object, ctx );
		}
		return m_aggregate_generate.call<char>( a1, object, ctx, a4 );
	}

	void cheat::shutdown( )
	{
		features::misc::g_removals.restore_decals( );
		// viewmodel_* sao cvars salvos na config do CS2: nao deixar o nosso gravado
		features::misc::g_other.restore_viewmodel_cvars( );
		features::misc::g_other.release_anti_afk( );
		// Antes dos hooks proprios: o preview desinstala os DELE (panorama RT,
		// preview player) e solta device/context.
		features::preview::shutdown( );
		features::changer::synchronization::shutdown();
		features::changer::equipment::shutdown();
		// vtable do listener mora na DLL: tirar do tier0 antes do unload
		features::changer::vcompmat_watch::shutdown( );

		m_wnd_proc.reset( );
		features::esp::player::g_sound.shutdown_hook();
		// Para de gravar callbacks e espera as display lists que ja os tem.
		features::world::scene_layers::shutdown_drain( );
		m_scene_batch_begin.reset( );
		m_view_ambient_copy.reset( );
		m_frost_sky_test.reset( );
		m_pipeline_csgo.reset( );
		m_pipeline_csgo_3dsky.reset( );
		m_om_set_render_targets.reset( );
		m_om_set_render_targets_and_uavs.reset( );
		m_clear_depth_stencil_view.reset( );
		m_rs_set_viewports.reset( );
		m_ps_set_shader_resources.reset( );
		m_draw_indexed.reset( );
		m_draw.reset( );
		m_draw_indexed_instanced.reset( );
		m_draw_instanced.reset( );
		m_copy_subresource_region.reset( );
		m_copy_resource.reset( );
		m_resolve_subresource.reset( );
		m_om_set_blend_state.reset( );
		m_om_set_depth_stencil_state.reset( );
		m_present.reset( );
		m_resize_buffers.reset( );
		m_cmd_interpreter.reset( );
		m_frame_stage_notify.reset( );
		m_create_move.reset( );
		m_handle_view_angles.reset( );
		m_add_entity.reset( );
		m_remove_entity.reset( );
		m_render_view.reset( );
		m_draw_skybox_array.reset( );
		m_light_scene_object.reset( );
		m_draw_scene_object_array.reset( );
		m_draw_scene_object.reset( );
		m_aggregate_generate.reset( );
		for ( auto& hook : m_draw_scene_object_descs )
		{
			hook.reset( );
		}
		m_is_glowing.reset( );
		m_get_glow_color.reset( );
		m_glow_pawn_think.reset( );
		m_glow_near_draw.reset( );
		m_generate_primitives.reset( );
		m_parse_report_hit.reset( );
		m_setup_fog.reset( );
		m_set_shader_param.reset( );
		m_set_postprocess_vec.reset( );
		m_override_view.reset( );
		m_update_fov_sensitivity.reset( );
		m_viewmodel_get_offset.reset( );
		m_viewmodel_update_setup_view.reset( );
		m_viewmodel_calc.reset( );
		m_render_scope.reset( );
		m_render_crosshair.reset( );
		m_prepare_scene_material.reset( );
		m_post_network_data_received.reset( );
		m_draw_overhead.reset( );
		m_draw_legs.reset( );
		m_get_transforms_for_hitbox_list.reset( );
		m_sort_primitives.reset( );
		m_get_inaccuracy.reset( );
		m_level_initialization.reset( );
		m_level_shutdown.reset( );
		m_read_frame_input.reset( );
		m_process_input_event.reset( );
		m_render_smoke.reset( );
		m_render_smoke_map.reset( );
		m_render_smoke_unmap.reset( );
		m_draw_flash_effect.reset( );
		m_land_effects.reset( );
		m_set_info.reset( );
		m_hud_reticle_apply.reset( );
		// Slot da vtable do C_Inferno volta pro getter original.
		features::world::g_grenade_colors.shutdown( );
		// textura stock da C4 volta antes do codigo da DLL sumir
		features::changer::bomb_code::shutdown( );
		// texturas dos adesivos portadores voltam antes do codigo da DLL sumir
		features::changer::sticker_images::shutdown( );
		features::world::bomb_led::shutdown( );
		// Depois dos hooks: nenhum FSN concorrente mexendo nos mesmos convars.
		features::misc::performance::shutdown( );
		// frost nativo: devolve r_csgo_frost_* (mesma regra, depois dos hooks).
		features::world::frost::shutdown( );
		// Thread de audio da chuva (XAudio2/MF) para antes do codigo da DLL sumir.
		features::world::rain_audio::shutdown( );
	}

	HRESULT __fastcall cheat::present( IDXGISwapChain* thisptr, UINT sync_interval, UINT flags )
	{
		// performance mode: frametime/1% low + custo do amphs (ver performance.hpp)
		if ( !( flags & DXGI_PRESENT_TEST ) )
			features::misc::performance::on_present_begin( );
		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::overlay };
		// Profundidade da cena: tudo que o cheat desenha ate end_present e'
		// ignorado pelos hooks de OM/clear (so o 3D do motor conta).
		features::world::postfx_depth::begin_present( thisptr );
		features::world::scene_layers::on_present( );

		// CPU timing only: Present intervals include the game, pacing and pauses.
		// Keep it separate from our overlay cost; emit one summary per 10 seconds.
		struct present_metrics
		{
			IDXGISwapChain* swap_chain{};
			std::chrono::steady_clock::time_point previous{};
			std::chrono::steady_clock::time_point window_start{};
			double interval_total_ms{};
			double interval_peak_ms{};
			double overlay_peak_ms{};
			std::uint32_t samples{};
			std::uint32_t over_33ms{};
		};
		static utilities::tls_var<present_metrics> metrics_storage{};
		auto& metrics = metrics_storage.get( );
		const auto present_start = std::chrono::steady_clock::now( );
		if ( metrics.swap_chain != thisptr || ( flags & DXGI_PRESENT_TEST ) )
		{
			metrics = {};
			metrics.swap_chain = thisptr;
		}
		if ( metrics.previous != std::chrono::steady_clock::time_point{} )
		{
			const auto interval_ms = std::chrono::duration<double, std::milli>( present_start - metrics.previous ).count( );
			metrics.interval_total_ms += interval_ms;
			metrics.interval_peak_ms = std::max( metrics.interval_peak_ms, interval_ms );
			++metrics.samples;
			metrics.over_33ms += interval_ms > 33.333;
		}
		else
		{
			metrics.window_start = present_start;
		}
		metrics.previous = present_start;
		rendering::g_context.on_present( thisptr );

		if ( !m_wnd_proc.is_enabled( ) && rendering::g_context.get_window( ) )
		{
			if ( m_wnd_proc.create( reinterpret_cast< void* >( GetWindowLongPtrW( rendering::g_context.get_window( ), GWLP_WNDPROC ) ), &wnd_proc ) )
			{
				m_wnd_proc.enable( );
			}
		}

		if ( !m_om_set_render_targets.is_enabled( ) && rendering::g_context.is_initialized( ) )
		{
			const auto om_addr = memory::get_vfunc( reinterpret_cast< std::uintptr_t >( rendering::g_context.get_context( ) ), 33 );
			if ( m_om_set_render_targets.create( reinterpret_cast< void* >( om_addr ), &om_set_render_targets ) )
			{
				m_om_set_render_targets.enable( );
			}
		}

		// postfx_depth: o motor tambem liga DSV pelo ...AndUnorderedAccessViews (34)
		// e o clear (53) diz a convencao do Z. Uma tentativa cada (create falho
		// nao repete todo frame).
		if ( rendering::g_context.is_initialized( ) )
		{
			static bool depth_hooks_attempted{};
			if ( !depth_hooks_attempted )
			{
				depth_hooks_attempted = true;
				const auto ctx_addr = reinterpret_cast< std::uintptr_t >( rendering::g_context.get_context( ) );
				if ( m_om_set_render_targets_and_uavs.create( reinterpret_cast< void* >( memory::get_vfunc( ctx_addr, 34 ) ), &om_set_render_targets_and_uavs ) )
					m_om_set_render_targets_and_uavs.enable( );
				if ( m_clear_depth_stencil_view.create( reinterpret_cast< void* >( memory::get_vfunc( ctx_addr, 53 ) ), &clear_depth_stencil_view ) )
					m_clear_depth_stencil_view.enable( );
				if ( m_rs_set_viewports.create( reinterpret_cast< void* >( memory::get_vfunc( ctx_addr, 44 ) ), &rs_set_viewports ) )
					m_rs_set_viewports.enable( );
			}
			// Draw*/Copy*/Resolve (copia pre-HUD): so quando a captura liga, uma vez.
			// Enderecos repetidos entre slots da vtable nao sao hookados duas vezes.
			static bool draw_hooks_attempted{};
			// Shader sky tambem precisa (troca o PS dentro da layer de ceu do motor).
			if ( !draw_hooks_attempted && ( features::world::postfx_depth::wants_extra_hooks( ) || features::world::sky_shader::wants_draw_hooks( )
				|| features::esp::glow_outline::wants_draw_hooks( ) || features::world::smoke_alpha::wants_draw_hooks( )
				|| features::world::flash_color::wants_draw_hooks( ) || features::esp::aura::wants_draw_hooks( ) ) )
			{
				draw_hooks_attempted = true;
				const auto ctx_addr = reinterpret_cast< std::uintptr_t >( rendering::g_context.get_context( ) );
				std::uintptr_t used[ 16 ]{ memory::get_vfunc( ctx_addr, 33 ), memory::get_vfunc( ctx_addr, 34 ), memory::get_vfunc( ctx_addr, 53 ), memory::get_vfunc( ctx_addr, 44 ) };
				int used_count = 4;
				const auto install = [ & ]( hooking::jmp& hook, int index, void* fn )
					{
						const auto addr = memory::get_vfunc( ctx_addr, index );
						if ( !addr ) return;
						for ( int i = 0; i < used_count; ++i ) if ( used[ i ] == addr ) return;
						used[ used_count++ ] = addr;
						if ( hook.create( reinterpret_cast< void* >( addr ), fn ) ) hook.enable( );
					};
				install( m_draw_indexed, 12, reinterpret_cast< void* >( &draw_indexed ) );
				install( m_draw, 13, reinterpret_cast< void* >( &draw ) );
				install( m_draw_indexed_instanced, 20, reinterpret_cast< void* >( &draw_indexed_instanced ) );
				install( m_draw_instanced, 21, reinterpret_cast< void* >( &draw_instanced ) );
				install( m_copy_subresource_region, 46, reinterpret_cast< void* >( &copy_subresource_region ) );
				install( m_copy_resource, 47, reinterpret_cast< void* >( &copy_resource ) );
				install( m_resolve_subresource, 57, reinterpret_cast< void* >( &resolve_subresource ) );
				install( m_om_set_blend_state, 35, reinterpret_cast< void* >( &om_set_blend_state ) );
				install( m_om_set_depth_stencil_state, 36, reinterpret_cast< void* >( &om_set_depth_stencil_state ) );
				diag::writef( diag::level::info, "[depth] draw/copy hooks: draw_indexed=%d draw=%d dii=%d di=%d copy_region=%d copy=%d resolve=%d",
					m_draw_indexed.is_enabled( ), m_draw.is_enabled( ), m_draw_indexed_instanced.is_enabled( ), m_draw_instanced.is_enabled( ),
					m_copy_subresource_region.is_enabled( ), m_copy_resource.is_enabled( ), m_resolve_subresource.is_enabled( ) );
				diag::writef( diag::level::info, "[depth] state hooks: blend=%d depth_stencil=%d", m_om_set_blend_state.is_enabled( ), m_om_set_depth_stencil_state.is_enabled( ) );
			}
		}

		// Shader materials (sky_shader): PSSetShaderResources (vtable 8) troca o SRV
		// do marcador pela textura do ceu. So instala quando algum preset usa
		// materials/chams/shader/* (uma tentativa).
		if ( rendering::g_context.is_initialized( ) && features::world::sky_shader::wants_srv_hook( ) )
		{
			static bool srv_hook_attempted{};
			if ( !srv_hook_attempted )
			{
				srv_hook_attempted = true;
				const auto ctx_addr = reinterpret_cast< std::uintptr_t >( rendering::g_context.get_context( ) );
				if ( m_ps_set_shader_resources.create( reinterpret_cast< void* >( memory::get_vfunc( ctx_addr, 8 ) ), &ps_set_shader_resources ) )
					m_ps_set_shader_resources.enable( );
				diag::writef( diag::level::info, "[shader materials] PSSetShaderResources hook=%d", m_ps_set_shader_resources.is_enabled( ) );
			}
		}

		// Preview 3d na thread do PRESENT: so mexe em SRV/COM (snapshot, staging e
		// promocao). Init preguicoso porque depende do device do swapchain — e
		// UMA tentativa so: falhar aqui e pattern faltando, e rescanear todo frame
		// custaria mais que o preview inteiro.
		if ( rendering::g_context.is_initialized( ) )
		{
			static auto preview_attempted{ false };
			if ( !preview_attempted )
			{
				preview_attempted = true;
				( void ) features::preview::initialize(
					rendering::g_context.get_device( ),
					rendering::g_context.get_context( ) );
			}

			features::preview::tick_render_thread( );
		}

		const auto overlay_ms = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now( ) - present_start ).count( );
		metrics.overlay_peak_ms = std::max( metrics.overlay_peak_ms, overlay_ms );
		if ( metrics.samples && present_start - metrics.window_start >= std::chrono::seconds{ 10 } )
		{
			diag::writef( diag::level::info,
				"[perf] present samples=%u interval_mean_ms=%.2f interval_peak_ms=%.2f over_33ms=%u overlay_cpu_peak_ms=%.2f foreground=%d",
				metrics.samples, metrics.interval_total_ms / metrics.samples, metrics.interval_peak_ms,
				metrics.over_33ms, metrics.overlay_peak_ms,
				GetForegroundWindow( ) == rendering::g_context.get_window( ) );
			metrics = {};
			metrics.swap_chain = thisptr;
			metrics.previous = present_start;
			metrics.window_start = present_start;
		}
		if ( flags & DXGI_PRESENT_TEST )
			metrics = {};
		perf_cost.pause( );
		features::world::postfx_depth::end_present( );
		return m_present.call<HRESULT>( thisptr, sync_interval, flags );
	}

	HRESULT __fastcall cheat::resize_buffers( IDXGISwapChain* thisptr, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swap_chain_flags )
	{

		rendering::g_context.on_resize_buffers( );

		const auto result = m_resize_buffers.call<long>( thisptr, buffer_count, width, height, new_format, swap_chain_flags );
		if ( SUCCEEDED( result ) )
		{
			rendering::g_context.on_resize_buffers_post( thisptr );
		}

		return result;
	}

	LRESULT __stdcall cheat::wnd_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
	{

		if ( msg == WM_ACTIVATE && LOWORD( wparam ) != WA_INACTIVE && rendering::g_menu.is_open( ) && rendering::g_context.get_window( ) == hwnd )
		{
            rendering::g_menu.sync_mouse_capture();
			if ( addresses::globals::input_system )
			{
				memory::call_vfunc<void>( addresses::globals::input_system, 76, false );
			}

			SetCursor( LoadCursor( nullptr, IDC_ARROW ) );
			rendering::g_menu.apply_saved_cursor( );
		}

		if ( msg == WM_KEYDOWN && !( lparam & ( 1 << 30 ) ) )
		{
			const auto key = static_cast< int >( wparam );
			// Insert always works; also the configurable menu key (default Insert / Delete)
			if ( key == VK_INSERT || key == settings::g_misc.menu_key.value )
			{
				rendering::g_menu.toggle( );
				return 0;
			}
		}

        if(msg==WM_KILLFOCUS || msg==WM_CANCELMODE || (msg==WM_ACTIVATEAPP && !wparam))
            rendering::g_menu.cancel_mouse_interaction();
        xui::wndproc( msg, wparam, lparam );

		if ( rendering::g_menu.is_open( ) )
		{
			switch ( msg )
			{
			case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
			case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
			case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
			case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
			case WM_MOUSEMOVE:
				return 0;
			// Teclado com o menu aberto e do menu: sem isto "y"/"u" abriam o chat,
			// "m" o menu de time etc. enquanto o usuario digitava na busca. O KEYUP
			// passa de proposito: uma tecla apertada ANTES de abrir o menu (W, por
			// exemplo) ficaria presa andando no jogo se o soltar fosse engolido.
			case WM_KEYDOWN: case WM_SYSKEYDOWN:
			case WM_CHAR: case WM_SYSCHAR: case WM_DEADCHAR: case WM_SYSDEADCHAR:
			case WM_UNICHAR:
			case WM_IME_CHAR: case WM_IME_COMPOSITION: case WM_IME_STARTCOMPOSITION: case WM_IME_ENDCOMPOSITION:
				return 0;
			case WM_INPUT:
			{
				// SDL pode estar lendo o teclado por raw input: filtra so o que e
				// teclado (o mouse raw segue pro jogo, ja tratado pelo relative mode).
				// Key-up (RI_KEY_BREAK) passa pelo mesmo motivo do WM_KEYUP acima.
				RAWINPUT raw{};
				UINT size = sizeof( raw );
				if ( GetRawInputData( reinterpret_cast< HRAWINPUT >( lparam ), RID_INPUT, &raw, &size, sizeof( RAWINPUTHEADER ) ) != static_cast< UINT >( -1 )
					&& raw.header.dwType == RIM_TYPEKEYBOARD && !( raw.data.keyboard.Flags & RI_KEY_BREAK ) )
				{
					return DefWindowProcW( hwnd, msg, wparam, lparam );
				}
				break;
			}
			default:
				break;
			}
		}

		// Freecam: as teclas de voo (lidas por GetAsyncKeyState) nao chegam ao
		// jogo. Morto, o espectador andava no roaming / trocava de modo no espaco
		// junto com a camera. KEYUP passa (tecla presa de antes de ligar).
		{
			const auto& camera = features::misc::g_camera;
			if ( ( msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN ) && camera.freecam_owns_key( static_cast< int >( wparam ) ) )
			{
				return 0;
			}
			if ( msg == WM_INPUT && camera.freecam_active( ) )
			{
				RAWINPUT raw{};
				UINT size = sizeof( raw );
				if ( GetRawInputData( reinterpret_cast< HRAWINPUT >( lparam ), RID_INPUT, &raw, &size, sizeof( RAWINPUTHEADER ) ) != static_cast< UINT >( -1 )
					&& raw.header.dwType == RIM_TYPEKEYBOARD && !( raw.data.keyboard.Flags & RI_KEY_BREAK )
					&& camera.freecam_owns_key( raw.data.keyboard.VKey ) )
				{
					return DefWindowProcW( hwnd, msg, wparam, lparam );
				}
			}
		}

		return m_wnd_proc.call<LRESULT>( hwnd, msg, wparam, lparam );
	}

	void __stdcall cheat::om_set_render_targets( ID3D11DeviceContext* ctx, UINT num_views, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv )
	{
		// Antes do original: no bind do backbuffer o DSV da cena ainda tem o 3D.
		features::world::postfx_depth::on_set_render_targets( ctx, num_views, rtvs, dsv );
		m_om_set_render_targets.call<void>( ctx, num_views, rtvs, dsv );
	}

	void __stdcall cheat::om_set_render_targets_and_uavs( ID3D11DeviceContext* ctx, UINT num_rtvs, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv, UINT uav_start, UINT num_uavs, ID3D11UnorderedAccessView* const* uavs, const UINT* uav_counts )
	{
		// KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL = so mexe nas UAVs.
		if ( num_rtvs != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL )
			features::world::postfx_depth::on_set_render_targets( ctx, num_rtvs, rtvs, dsv );
		m_om_set_render_targets_and_uavs.call<void>( ctx, num_rtvs, rtvs, dsv, uav_start, num_uavs, uavs, uav_counts );
	}

	void __stdcall cheat::clear_depth_stencil_view( ID3D11DeviceContext* ctx, ID3D11DepthStencilView* dsv, UINT flags, FLOAT depth, UINT8 stencil )
	{
		// Antes do original: um clear no meio do frame copia o mundo antes de apagar.
		features::world::postfx_depth::on_clear_depth( ctx, dsv, flags, depth );
		m_clear_depth_stencil_view.call<void>( ctx, dsv, flags, depth, stencil );
	}

	// Frost nativo "keep indoors": a geada trata todo lugar como ceu aberto.
	// So le um atomico; desligado = trace original do jogo.
	bool __fastcall cheat::frost_sky_test( std::uintptr_t entity, const float* origin )
	{
		if ( features::world::frost::force_sky_open( ) )
			return true;
		return m_frost_sky_test.call<bool>( entity, origin );
	}

	// THREAD DE JOB: so o gatilho do object snow (leitura crua de layout ja validado).
	std::uintptr_t __fastcall cheat::scene_batch_begin( std::uintptr_t batch, std::uintptr_t view, std::uintptr_t layer, std::uint32_t flags, const char* suffix )
	{
		const auto result = m_scene_batch_begin.call<std::uintptr_t>( batch, view, layer, flags, suffix );
		if ( ( flags & 3u ) != 0u )   // 1o batch da layer
			features::world::scene_layers::on_layer_begin( batch, view, layer );
		return result;
	}

	void __stdcall cheat::om_set_blend_state( ID3D11DeviceContext* ctx, ID3D11BlendState* state, const FLOAT factor[ 4 ], UINT sample_mask )
	{
		features::world::postfx_depth::on_set_blend_state( ctx, state );
		m_om_set_blend_state.call<void>( ctx, state, factor, sample_mask );
	}

	void __stdcall cheat::om_set_depth_stencil_state( ID3D11DeviceContext* ctx, ID3D11DepthStencilState* state, UINT stencil_ref )
	{
		features::world::postfx_depth::on_set_depth_stencil_state( ctx, state );
		m_om_set_depth_stencil_state.call<void>( ctx, state, stencil_ref );
	}

	// Shader materials: marcador -> textura do ceu (sky_shader::remap_shader_resources).
	void __stdcall cheat::ps_set_shader_resources( ID3D11DeviceContext* ctx, UINT start, UINT count, ID3D11ShaderResourceView* const* views )
	{
		ID3D11ShaderResourceView* swapped[ D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT ];
		if ( features::world::sky_shader::remap_shader_resources( ctx, start, count, views, swapped ) )
			views = swapped;
		m_ps_set_shader_resources.call<void>( ctx, start, count, views );
	}

	void __stdcall cheat::rs_set_viewports( ID3D11DeviceContext* ctx, UINT count, const D3D11_VIEWPORT* viewports )
	{
		features::world::postfx_depth::on_set_viewports( ctx, count, viewports );
		m_rs_set_viewports.call<void>( ctx, count, viewports );
	}

	// Depois do original: a copia pre-HUD sai logo depois do draw/copia que
	// trouxe a cena pro alvo.
	void __stdcall cheat::draw_indexed( ID3D11DeviceContext* ctx, UINT index_count, UINT start_index, INT base_vertex )
	{
		features::world::postfx_depth::on_before_draw( ctx );
		features::world::sky_shader::on_before_draw( ctx );
		features::esp::glow_outline::on_before_draw( ctx );
		features::world::smoke_alpha::on_before_draw( ctx );
		features::world::flash_color::on_before_draw( ctx );
		features::esp::aura::on_before_draw( ctx );
		m_draw_indexed.call<void>( ctx, index_count, start_index, base_vertex );
		features::esp::aura::on_after_draw( ctx );
		features::world::flash_color::on_after_draw( ctx );
		features::world::smoke_alpha::on_after_draw( ctx );
		features::esp::glow_outline::on_after_draw( ctx );
		features::world::sky_shader::on_after_draw( ctx );
		features::world::postfx_depth::on_draw( ctx );
	}

	void __stdcall cheat::draw( ID3D11DeviceContext* ctx, UINT vertex_count, UINT start_vertex )
	{
		features::world::postfx_depth::on_before_draw( ctx );
		features::world::sky_shader::on_before_draw( ctx );
		features::esp::glow_outline::on_before_draw( ctx );
		features::world::smoke_alpha::on_before_draw( ctx );
		features::world::flash_color::on_before_draw( ctx );
		features::esp::aura::on_before_draw( ctx );
		m_draw.call<void>( ctx, vertex_count, start_vertex );
		features::esp::aura::on_after_draw( ctx );
		features::world::flash_color::on_after_draw( ctx );
		features::world::smoke_alpha::on_after_draw( ctx );
		features::esp::glow_outline::on_after_draw( ctx );
		features::world::sky_shader::on_after_draw( ctx );
		features::world::postfx_depth::on_draw( ctx );
	}

	void __stdcall cheat::draw_indexed_instanced( ID3D11DeviceContext* ctx, UINT index_count, UINT instance_count, UINT start_index, INT base_vertex, UINT start_instance )
	{
		features::world::postfx_depth::on_before_draw( ctx );
		features::world::sky_shader::on_before_draw( ctx );
		features::esp::glow_outline::on_before_draw( ctx );
		features::world::smoke_alpha::on_before_draw( ctx );
		features::world::flash_color::on_before_draw( ctx );
		features::esp::aura::on_before_draw( ctx );
		m_draw_indexed_instanced.call<void>( ctx, index_count, instance_count, start_index, base_vertex, start_instance );
		features::esp::aura::on_after_draw( ctx );
		features::world::flash_color::on_after_draw( ctx );
		features::world::smoke_alpha::on_after_draw( ctx );
		features::esp::glow_outline::on_after_draw( ctx );
		features::world::sky_shader::on_after_draw( ctx );
		features::world::postfx_depth::on_draw( ctx );
	}

	void __stdcall cheat::draw_instanced( ID3D11DeviceContext* ctx, UINT vertex_count, UINT instance_count, UINT start_vertex, UINT start_instance )
	{
		features::world::postfx_depth::on_before_draw( ctx );
		features::world::sky_shader::on_before_draw( ctx );
		features::esp::glow_outline::on_before_draw( ctx );
		features::world::smoke_alpha::on_before_draw( ctx );
		features::world::flash_color::on_before_draw( ctx );
		features::esp::aura::on_before_draw( ctx );
		m_draw_instanced.call<void>( ctx, vertex_count, instance_count, start_vertex, start_instance );
		features::esp::aura::on_after_draw( ctx );
		features::world::flash_color::on_after_draw( ctx );
		features::world::smoke_alpha::on_after_draw( ctx );
		features::esp::glow_outline::on_after_draw( ctx );
		features::world::sky_shader::on_after_draw( ctx );
		features::world::postfx_depth::on_draw( ctx );
	}

	void __stdcall cheat::copy_subresource_region( ID3D11DeviceContext* ctx, ID3D11Resource* dst, UINT dst_sub, UINT x, UINT y, UINT z, ID3D11Resource* src, UINT src_sub, const D3D11_BOX* box )
	{
		m_copy_subresource_region.call<void>( ctx, dst, dst_sub, x, y, z, src, src_sub, box );
		features::world::postfx_depth::on_copy( ctx, dst, src, 1, DXGI_FORMAT_UNKNOWN );
	}

	void __stdcall cheat::copy_resource( ID3D11DeviceContext* ctx, ID3D11Resource* dst, ID3D11Resource* src )
	{
		m_copy_resource.call<void>( ctx, dst, src );
		features::world::postfx_depth::on_copy( ctx, dst, src, 0, DXGI_FORMAT_UNKNOWN );
	}

	void __stdcall cheat::resolve_subresource( ID3D11DeviceContext* ctx, ID3D11Resource* dst, UINT dst_sub, ID3D11Resource* src, UINT src_sub, DXGI_FORMAT format )
	{
		m_resolve_subresource.call<void>( ctx, dst, dst_sub, src, src_sub, format );
		features::world::postfx_depth::on_copy( ctx, dst, src, 2, format );
	}

	void __fastcall cheat::cmd_interpreter( std::uintptr_t render_thread, std::uintptr_t item, std::uint8_t flag )
	{

		m_cmd_interpreter.call<void>( render_thread, item, flag );
	}

	void __fastcall cheat::frame_stage_notify( std::uintptr_t thisptr, int stage )
	{
		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::game };

		if ( systems::g_entities.is_empty( ) )
		{
			systems::g_entities.force_update( );
		}

		systems::g_local.update( );

		// SEM gate de local: o precache inicial dos custom player models roda no
		// menu principal, logo apos injetar — carrega modelo/materiais/texturas
		// antes do user entrar na partida pra selecao in-game nao travar.
		if ( stage == 7 )
		{
			// Temporary vote names must time out/restore even without a combat pawn.
			features::misc::g_other.update_vote_name( );
			// Auto accept: o popup de partida aparece no menu principal, onde nao
			// ha local/camera — no bloco gated abaixo ele so rodava in-game.
			features::misc::g_other.do_auto_accept( );
			features::misc::g_other.do_viewmodel_adjust( );
			features::misc::g_other.do_anti_afk( );
			features::misc::g_other.do_auto_sv_cheats( );
			features::changer::g_player_models.on_precache_tick( );

			// Mesma razao: o precache do ceu custom (cubemap 2048 BC6H, ~32 MB)
			// e sincrono. Rodando aqui, ele acontece no menu principal logo apos
			// injetar; se ficasse no caminho gated abaixo, o load caia no
			// primeiro frame vivo e travava o spawn.
			features::world::g_scene.warm_skybox_cache( );

			// Preview 3d na thread do JOGO: cria item temporario e conversa com o
			// V8 do Panorama. Sem gate de local — o painel do preview vive na raiz
			// do menu principal tambem, que e onde o usuario escolhe skin.
			features::preview::warm_up( );
			features::preview::process_main_thread( );
			// Presets de material (visuals > materials): recria so quando a
			// revisao muda; sem gate pra o preview do editor funcionar no menu.
			systems::materials::tick_presets( );
			// Pet local no inventario: depois do equipment::tick (dentro do
			// process_main_thread) pra enxergar o item recem-criado.
			features::misc::g_chicken.on_main_thread( );
			// custom game hud: esconde/restaura a HUD nativa via Panorama.
			features::misc::game_hud::on_main_thread( );
			// performance mode: convars (save/restore) + prioridade/timer opt-in.
			features::misc::performance::on_frame_stage( );
		}

		if ( systems::g_local.get( ).is_valid( ) && systems::g_view.has_camera( ) )
		{
			if ( stage == 7 )
			{
				systems::materials::load_deferred( );
				features::world::g_scene.on_frame_stage_notify( );
				// snow cover / puddles: precache das texturas do jogo + clones de chao
				features::world::surface_weather::on_frame_stage( );
				// world theme: texturas do tema + clones dos materiais do mapa
				features::world::world_theme::on_frame_stage( );
				// deep snow: traces da grade + malha 3D da neve (orcamento por frame)
				features::world::deep_snow::on_frame_stage( );
				features::misc::g_other.on_frame_stage_notify( );
				features::misc::g_chat.on_frame_stage_notify( );
				features::misc::g_impacts.on_frame_stage_notify( );
				// removals > flash alpha: clampa m_flFlashMaxAlpha na thread do jogo,
				// com o pawn resolvido pela entity list neste mesmo stage (g_local.update
				// acima). Antes era escrito no hook draw_flash_effect com ponteiro do
				// snapshot e corrompia memoria reciclada depois do pawn morrer (crash
				// ao sair da partida, 2026-10-24). So escreve quando o valor difere.
				apply_flash_max_alpha( );
				// kill shockwave: mascara segue o ragdoll durante o efeito
				features::world::g_kill_wave.on_frame_stage( );
				// sky chams: domo segue a camera
				features::world::g_sky_dome.on_frame_stage( );
			}
		}

		{
			static auto was_active{ false };
			const auto is_active = settings::g_misc.m_removals.skybox_3d.value;

			if ( is_active != was_active && addresses::globals::cvar )
			{
				const auto skybox = CONVAR ("r_draw3dskybox");
				if ( skybox && memory::safe_write<bool>(
					reinterpret_cast<std::uintptr_t>( skybox ) + offsetof( c_convar, m_value ), !is_active ) )
				{
					was_active = is_active;
				}
			}
		}

		// Source 2 copies dynamic-light entries into scene objects during this stage.
		// Publish our entry first, while keeping all manager mutations on the game thread.
		if ( stage == 6 )
		{
			features::misc::g_dlight.on_frame_stage_notify( );
			features::world::night_lights::on_frame_stage( features::misc::g_dlight.active_entries( ) );
			features::world::flashlight::on_frame_stage( );
		}

		// Also runs when local/camera data becomes unavailable, so weather can clean up.
		if (stage == 7)
		{
			// performance mode "pause weather and sky objects": mesmo caminho do
			// desligado (release idempotente, recria sozinho ao despausar).
			if ( features::misc::performance::world_fx_paused( ) )
			{
				features::world::g_weather.release( );
				features::world::g_sky_objects.release( );
			}
			else
			{
				features::world::g_weather.on_frame_stage_notify();
				// sky objects: mesma regra (sem gate, solta tudo fora de jogo)
				features::world::g_sky_objects.on_frame_stage( );
			}
			// frost nativo do CS2 (maos/luvas, armas, players): convars r_csgo_frost_*;
			// sem gate pra devolver os originais mesmo fora de jogo.
			features::world::frost::on_frame_stage( );
			// grenade trail: mesma regra (sem gate, solta tudo fora de jogo/desligado)
			features::world::g_nade_trail.on_frame_stage( );
			// player trail particles: mesma regra (sem gate, solta tudo fora de jogo/desligado)
			features::movement::g_player_particles.on_frame_stage( );
			// grenade colors: precache + troca do efeito do fogo + CP16 da cor
			features::world::g_grenade_colors.on_frame_stage( );
			// blood color: precache do set escolhido + cor viva do rainbow
			features::world::g_blood_color.on_frame_stage( );
			// rain droplets: pulo/queda/flick que o Present usa pra mexer as gotas
			features::world::g_postfx.on_frame_stage( );
		}

        // Reconcile before the native render stage consumes graph inputs.
        const char* knife_phase_before = stage == 6 ? "net6-before" : stage == 7 ? "net7-before" : stage == 12 ? "render-before" : nullptr;
        if ( knife_phase_before ) features::changer::g_knives.trace_inspection_phase( knife_phase_before );
        if ( knife_phase_before ) features::changer::g_knives.reconcile_inspection( );
		perf_cost.pause( );
		m_frame_stage_notify.call<void>( thisptr, stage );
		perf_cost.resume( );
		lua::on_frame_stage( stage );
        const char* knife_phase_after = stage == 6 ? "net6-after" : stage == 7 ? "net7-after" : stage == 12 ? "render-after" : nullptr;
        if ( knife_phase_after ) features::changer::g_knives.trace_inspection_phase( knife_phase_after );
        if ( stage == 6 ) features::changer::g_knives.reconcile_inspection( );

		if (stage == 6 || stage == 7) features::changer::synchronization::tick(stage);
		// custom colors: precache (sincrono, thread do jogo) das texturas de
		// pattern recoloridas; roda tambem no menu principal (preview 3d)
		features::changer::g_paintkit_colors.on_game_frame( );
		// bomb code: gera/precache do atlas da C4 e troca o binding stock
		features::changer::bomb_code::on_game_frame( );
		// adesivo com imagem do usuario: gera/precache da textura e troca o binding do portador
		features::changer::sticker_images::on_game_frame( );
		features::preview::uv_scan::on_game_frame( );
		// bomb light: LED do teclado da C4 (textura de cor recolorida, mesma troca)
		features::world::bomb_led::on_game_frame( );

		// Skin changer DEPOIS do FSN do jogo: o stage 6/7 restaura o item SOC
		// (inventario real). Se aplicarmos antes, o engine reescreve o id e a
		// skin some — e um rebuild a cada drift lagga/quebra o material.
		if ( systems::g_local.get( ).is_valid( ) && systems::g_view.has_camera( ) )
		{
			if ( stage == 6 )
			{
				features::changer::g_guns.on_frame_stage_notify( );
			}

			if ( stage == 7 )
			{
				features::changer::g_agents.on_frame_stage_notify( );
				features::changer::g_player_models.on_frame_stage_notify( );
				features::changer::g_gloves.on_frame_stage_notify( );
				features::changer::g_knives.on_frame_stage_notify( );
				// depois de guns (stage 6) e knives: so troca o modelo por cima
				features::changer::g_weapon_models.on_frame_stage_notify( );
				// EXPERIMENTAL: troca de clip/grafo AG2 por binding (anim_overrides.txt)
				features::changer::anim_overrides::on_frame_stage_notify( );
				// particula na arma/faca de primeira pessoa (depois do knife/model changer)
				features::changer::g_skin_effects.on_frame_stage_notify( );
				// material glow da skin (texturas/materiais na thread do jogo)
				features::changer::g_skin_glow.on_frame_stage_notify( );
				features::misc::g_chicken.on_frame_stage_notify( );
				// pet 3D: pecas client-only posicionadas/animadas todo frame
				features::misc::custom_pet::on_frame_stage_notify( );
			}
		}

		// Chams through walls: igual a neverwin, todo frame depois do FSN original
		// (stage 7 e 12) — o motor re-arma o PVS cull e o stage 6 nao e' por frame.
		if ( stage == 7 || stage == 12 )
			features::esp::player::g_chams.force_pvs_render( );

		// The current frame's world-to-projection matrix is published by the
		// engine during render-start stage 12.
		if ( stage == 12 )
		{
			// Restore toggles even with no local pawn/camera (death, spectator, menu).
			features::misc::g_local_accessories.on_frame_stage_notify( );
#ifdef AMPHS_AUTOTEST
			features::movement::autotest::on_frame( );
#endif
			// particula de skin: reposiciona CPs pelo osso do viewmodel ja no render
			features::changer::g_skin_effects.on_render_stage( );
			features::movement::recorder::ghost_model::on_frame_stage_notify( );
			features::misc::g_removals.on_frame_stage_notify( );
			features::misc::g_server_lagger.on_frame_stage_notify( );
			systems::g_view.update_matrix( );
			// sky objects: CP0 de novo com o olho DESTA matriz (o stage 7 usou a
			// do frame anterior). So reposiciona camadas vivas; nunca cria.
			features::world::g_sky_objects.on_render_stage( );
			systems::g_frame_data.update( );
			player_list::update();
			features::esp::player::g_overlay.update_snapshot();
			features::esp::player::g_sound.update();
			features::esp::player::g_footprints.update();
		}

		if (systems::g_local.get ().is_valid () && systems::g_view.has_camera ()) {
			if (stage == 6) {
				// Capture lag records only after Source 2 has committed this network update,
				// so the simulation timestamp, world origin and evaluated bones agree.
				features::combat::g_shared.lc( ).run( );
				features::esp::player::g_chams.bt( ).update( );
				features::esp::player::g_chams.os ().update ();

				features::misc::g_scoreboard_weapons.on_frame_stage_notify ();
				features::misc::g_other.do_kill_feed_preservation( );
			}
		}
	}

	void __fastcall cheat::create_move( std::uintptr_t thisptr, int slot, bool active )
	{

		const auto local = systems::g_local.get( );

		if ( !local.pawn || !local.controller )
		{
			features::movement::recorder::unavailable();
			return m_create_move.call<void>( thisptr, slot, active );
		}

		const auto cmd = systems::g_input.get_current_cmd( local.controller );
		if ( cmd && systems::g_input.is_subtick_overwrite( cmd ) )
		{
			systems::g_input.set_weapon_select( cmd, thisptr );
			return;
		}

		features::changer::g_knives.trace_inspection_phase( "cmd-before" );
		m_create_move.call<void>( thisptr, slot, active );
		features::changer::g_knives.trace_inspection_phase( "cmd-after" );
		// performance mode: so o nosso pipeline (o original ja rodou acima)
		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::game };

		{
			features::combat::g_shared.invalidate_if_needed( );
			features::combat::g_legit.invalidate_if_needed( );
		}

		if ( !local.is_alive || !systems::g_view.has_camera( ) )
		{
			features::movement::recorder::unavailable();
			return;
		}

		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		if ( !movement_services )
		{
			features::movement::recorder::unavailable("Movement services unavailable - spawn alive before recording");
			return;
		}

		const auto last_cmd_processed = memory::read<std::uint32_t>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_nLastCommandNumberProcessed"_hash ) );
		if ( !last_cmd_processed )
		{
			features::movement::recorder::unavailable("No processed movement command - wait for spawn, then press Record");
			return;
		}

		systems::g_input.update( );
		{
			const auto current_cmd = systems::g_input.get( );
			if ( !current_cmd || !current_cmd->csgo_user_cmd.has_base( ) )
			{
				features::movement::recorder::unavailable("Movement input unavailable - press Record again after joining");
				return;
			}

			static std::atomic_bool first_create_move_traced{};
			const auto trace = !first_create_move_traced.exchange( true, std::memory_order_relaxed );
			diag::exception_scope exception_scope{ "create_move: desubtick" };
			if ( trace )
			{
				diag::step( "create_move: feature pipeline begin" );
			}

            features::changer::g_knives.on_inspect_input( current_cmd->buttons.value );
			systems::g_input.desubtick( current_cmd );
			systems::g_prediction.capture_prestate( local.pawn, movement_services );
			// Feet-only steering: guarda a view REAL do usuario (o que o mouse
			// aponta) antes de qualquer feature mexer no comando. Se pixel surf /
			// texture bug / edgebug dirigirem, o override_view mantem a camera aqui
			// e so os pes vao pro heading (desta style). Ver movement/view_keep.hpp.
			if ( const auto mk_base = current_cmd->csgo_user_cmd.mutable_base( ); mk_base && mk_base->viewangles( ) )
				features::movement::g_view_keep.begin(
					{ mk_base->viewangles( )->x( ), mk_base->viewangles( )->y( ), mk_base->viewangles( )->z( ) } );
			features::movement::recorder::command_begin(current_cmd);
			// Free yaw (2026-11-15): how far Edge Bug / Pixel Surf / Texture Bug
			// turned the command yaw (only their calls are measured, so the legit
			// aim's turn between them stays in the command). Undone before the
			// final subtick block and replayed as subtick turns: the tick still
			// moves on the steered heading, the body keeps the mouse yaw.
			float steer_yaw_delta{};
			const auto command_yaw = [ current_cmd ]( ) -> float
			{
				const auto b = current_cmd->csgo_user_cmd.mutable_base( );
				return b && b->viewangles( ) && std::isfinite( b->viewangles( )->y( ) ) ? b->viewangles( )->y( ) : NAN;
			};
			const auto measure_steer = [ & ]( auto&& run )
			{
				const float before = command_yaw( );
				run( );
				const float after = command_yaw( );
				if ( std::isfinite( before ) && std::isfinite( after ) )
					steer_yaw_delta += std::remainder( after - before, 360.0f );
			};
#ifdef AMPHS_AUTOTEST
			features::movement::autotest::on_create_move( current_cmd );
#endif

			{
				diag::set_exception_phase( "create_move: shared update" );
				// Yaw original do pb, antes de qualquer produtor mexer.
				features::movement::g_airstrafe.store_angles( current_cmd );
				features::combat::g_shared.update( );

				diag::set_exception_phase( "create_move: combat misc" );
				features::combat::g_misc.autostop( ).on_create_move( current_cmd );
			}
			if ( trace )
			{
				diag::step( "create_move: shared and combat misc ready" );
			}

			{
				diag::set_exception_phase( "create_move: pre-combat movement" );
				if constexpr ( features::k_hide_pixel_surf )
				{
					// Ocultos: config velha ou o bind V nao podem religar. key 0 tira
					// o setting do loop de binds do xui (hold_on = armed || held).
					auto& mov = settings::g_movement;
					mov.pixel_surf.value = mov.pixel_surf.armed = mov.pixel_surf.bind.active = false;
					mov.texture_bug.value = mov.texture_bug.armed = mov.texture_bug.bind.active = false;
					mov.pixel_surf.bind.key = mov.texture_bug.bind.key = 0;
				}
				if constexpr ( features::k_hide_texture_bug )
				{
					// Fora do menu: config velha ou o bind V nao religam.
					auto& mov = settings::g_movement;
					mov.texture_bug.value = mov.texture_bug.armed = mov.texture_bug.bind.active = false;
					mov.texture_bug.bind.key = 0;
				}
				measure_steer( [ & ] { features::movement::g_edgebug.on_create_move( current_cmd ); } );
				features::movement::g_edgejump.on_create_move( current_cmd );
				features::movement::g_edgestop.on_create_move( current_cmd );
				features::movement::g_jumpbug.on_create_move( current_cmd );
				// Bhop runs AFTER combat (below): attack subticks injected after the
				// land-jump made the hop miss more often.
				features::movement::g_fastladder.on_create_move( current_cmd );
				if ( trace )
				{
					diag::step( "create_move: pre-combat movement end" );
					diag::step( "create_move: legit begin" );
				}

				{
					diag::set_exception_phase( "create_move: legit" );
					features::combat::g_legit.on_create_move( current_cmd );
					if ( trace )
					{
						diag::step( "create_move: legit end" );
					}
				}

				diag::set_exception_phase( "create_move: post-combat movement" );
                // Surf owns the movement axes only when its independent toggle/bind
                // is active, after edge/jump priority and before other strafers.
                // Movement recorder: pixel surf stretches of the route are driven
                // live by the solver on top of the recorded frame.
                features::movement::g_pixel_surf.set_replay_assist( features::movement::recorder::command_replay_early( current_cmd ) );
                measure_steer( [ & ] { features::movement::g_pixel_surf.on_create_move( current_cmd ); } );
                // Read-only: scans surf spots for the visual, never edits the cmd.
                features::movement::pixel_surf_spots::on_create_move( current_cmd );
                // Mesh spots: micro-steps/folds of the collision mesh (read-only
                // scan) + micro-step climb prototype (edits only while climbing).
                features::movement::mesh_spots::on_create_move( current_cmd );
                // Texture bug (wall strafe, 2026-10-31): after pixel surf / climb,
                // yields to whatever drove the command; strafers yield to it.
                measure_steer( [ & ] { features::movement::g_texture_bug.on_create_move( current_cmd ); } );
				features::movement::g_test_strafer.on_create_move( current_cmd );
				features::movement::g_airstrafe.on_create_move( current_cmd );
				// Land-jump last so combat subticks cannot push hop timing around,
				// then sort so engine processes by `when` (jump mid-tick stays mid-tick).
				features::movement::g_bhop.on_create_move( current_cmd );
				features::misc::g_impacts.on_movement_command( current_cmd );

			}
			if ( trace )
			{
				diag::step( "create_move: post-combat movement end" );
			}

			if ( trace )
			{
				diag::step( "create_move: final subtick begin" );
			}

			// scripts Lua depois de todo o pipeline de movimento/combate (so mexem
			// em forward/side; slowwalk ainda limita a velocidade depois)
			diag::set_exception_phase( "create_move: lua" );
			lua::on_create_move( current_cmd );
			// Blockbot after every other movement producer (bhop, strafers,
			// lua) so it yields to any analog chain already built
			// and keeps bhop's jump pulses; before slowwalk, which then sees
			// blockbot's chain and stays out of the way.
			diag::set_exception_phase( "create_move: blockbot" );
			features::movement::g_blockbot.on_create_move( current_cmd );
			features::movement::g_slowwalk.on_create_move( current_cmd );
			// Quick stop only fills axes nobody drives (keys released, no chain).
			features::movement::g_quickstop.on_create_move( current_cmd );
			// Last movement producer: v2 (2026-10-19) swaps the analog impulse to
			// -wish at when=63/64 and adds the when=0 sync itself when no chain
			// exists (its analog step makes the final block skip the sync).
			features::movement::g_slidewalk.on_create_move( current_cmd );
			// Fireman owns falling ladder input after bhop/fastladder/strafe.
			// features::movement::g_fireman.on_create_move( current_cmd ); // retirado por enquanto (2026-09-27)
			const bool recorder_replayed = features::movement::recorder::command_replay(current_cmd);
			if ( !recorder_replayed )
			{
				// Antes do trajectory: o auto throw dono dos botoes desliga o
				// straight throw dele (que seguraria o ataque pra "corrigir" a mira).
				diag::set_exception_phase( "create_move: grenade helper" );
				features::misc::g_grenade_helper.on_create_move( current_cmd );
				// Grenade aim: depois do auto throw (cede a ele) e antes do trajectory
				// (que cede ao grenade aim quando ha solucao, via owns_input).
				diag::set_exception_phase( "create_move: grenade aim" );
				if ( !features::misc::k_grenade_aim_retired )
					features::misc::g_grenade_aim.on_create_move( current_cmd );
				features::misc::g_projectile_trajectory.on_create_move( current_cmd );
			}
			// Flash warning/dodge: le o in_flight que o trajectory acabou de atualizar.
			diag::set_exception_phase( "create_move: flash guard" );
			features::misc::g_flash_guard.on_create_move( current_cmd );

			// Feet-only steering: se pixel surf / texture bug / edgebug dirigiram o
			// comando este tick, arma o keep pra camera ficar na view real (o mouse)
			// em vez de seguir o heading dos pes. So essas features (nao o aim do
			// legit, que DEVE mover a tela). Ver movement/view_keep.hpp.
			if ( features::movement::g_edgebug.active_this_tick( )
				|| features::movement::g_pixel_surf.active_this_tick( )
				|| features::movement::g_texture_bug.active_this_tick( ) )
				features::movement::g_view_keep.arm( );

			// Replay do recorder e dono do comando inteiro.
			if ( !recorder_replayed )
			{
				// Freecam por cima de tudo: player parado, sem tiro, angulo do corpo
				// congelado (zera os subticks; o bloco final ve 0 steps).
				diag::set_exception_phase( "create_move: freecam" );
				features::misc::g_camera.on_create_move( current_cmd );
			}

			// Free yaw: the tick moves on the steered heading through subtick
			// turns (+d at when 0, then 0 and -d at when 1) and the command angle
			// goes back to the mouse yaw, so neither the camera nor the model
			// (legs) turns with the feet. Not enough subtick room = the heading
			// stays in the command angle as before.
			float free_yaw_delta{};
			if ( !recorder_replayed && !settings::g_movement.steer_command_yaw.value
				&& std::fabs( steer_yaw_delta ) > 1.0e-4f && std::fabs( steer_yaw_delta ) < 180.0f
				&& ( features::movement::g_edgebug.active_this_tick( )
					|| features::movement::g_pixel_surf.active_this_tick( )
					|| features::movement::g_texture_bug.active_this_tick( ) ) )
			{
				diag::set_exception_phase( "create_move: free yaw" );
				const auto fy_base = current_cmd->csgo_user_cmd.mutable_base( );
				auto* const fy_angles = fy_base ? fy_base->mutable_viewangles( ) : nullptr;
				auto* const fy_moves = fy_base ? fy_base->mutable_subtick_moves( ) : nullptr;
				if ( fy_angles && fy_moves && std::isfinite( fy_angles->y( ) ) )
				{
					const auto count = fy_moves->m_current_size;
					proto::subtick_move_step* turns[ 3 ]{};
					auto got{ 0 };
					while ( got < 3 && ( turns[ got ] = systems::g_input.acquire_subtick_step( fy_moves ) ) )
						++got;
					if ( got == 3 )
					{
						constexpr float when[ 3 ]{ 0.0f, 1.0f, 1.0f };
						const float yaw[ 3 ]{ steer_yaw_delta, 0.0f, -steer_yaw_delta };
						for ( auto i = 0; i < 3; ++i )
						{
							turns[ i ]->set_button( 0 );
							turns[ i ]->set_pressed( false );
							turns[ i ]->set_when( when[ i ] );
							turns[ i ]->set_yaw_delta( yaw[ i ] );
							turns[ i ]->set_analog_forward_delta( 0.0f );
							turns[ i ]->set_analog_left_delta( 0.0f );
						}
						fy_angles->set_y( std::remainder( fy_angles->y( ) - steer_yaw_delta, 360.0f ) );
						free_yaw_delta = steer_yaw_delta;
					}
					else
					{
						fy_moves->m_current_size = count;
					}
				}
			}

			diag::set_exception_phase( "create_move: final subtick" );
			const auto final_base = current_cmd->csgo_user_cmd.mutable_base( );
			if ( final_base && !recorder_replayed )
			{
				// Button-only subtick ticks (bhop hop, edgebug, attack) zero the
				// base move fields below, and input::apply skips its compensation step
				// whenever move-subticks exist — so a strafe-key transition on such a
				// tick would reach the server one tick late. Sync the analog
				// accumulator here with a when=0 delta step, but ONLY when no existing
                // step already carries an intentional analog delta, since those
                // chains already synchronize their axes. Yaw-only strafe still
				// needs this sync, including key releases and direction changes.
				if ( final_base->subtick_moves_size( ) > 0 )
				{
					auto has_analog_chain{ false };
					if ( auto* field = final_base->mutable_subtick_moves( ) )
					{
						if ( field->m_rep )
						{
							for ( auto i = 0; i < field->m_current_size; ++i )
							{
								const auto element = field->m_rep->elements[ i ];
								if ( !element )
								{
									continue;
								}

								const auto step = proto::impl_ptr<proto::subtick_move_step>( element );
								if ( step->analog_forward_delta( ) != 0.0f || step->analog_left_delta( ) != 0.0f )
								{
									has_analog_chain = true;
									break;
								}
							}
						}
					}

					if ( !has_analog_chain )
					{
						const auto& prestate = systems::g_prediction.pre( );
						const auto delta_fw = final_base->forwardmove( ) - prestate.last_movement_impulses.x;
						const auto delta_lt = final_base->leftmove( ) - prestate.last_movement_impulses.y;

						if ( std::fabsf( delta_fw ) > 0.001f || std::fabsf( delta_lt ) > 0.001f )
						{
							if ( const auto sync = systems::g_input.acquire_subtick_step( final_base->mutable_subtick_moves( ) ) )
							{
								sync->set_button( 0 );
								sync->set_pressed( false );
								sync->set_when( 0.0f );
								sync->set_analog_forward_delta( delta_fw );
								sync->set_analog_left_delta( delta_lt );
							}
						}
					}
				}

				// Engine walks the list in order; keep steps sorted by `when` so
				// mid-tick bhop jump (and attack release) stay at the right phase
				// even when airstrafe / trigger appended entries out of order.
				if ( auto* field = final_base->mutable_subtick_moves( ) )
				{
					if ( field->m_rep && field->m_current_size > 1 )
					{
						auto** elems = field->m_rep->elements;
						const auto n = field->m_current_size;
						for ( auto i = 1; i < n; ++i )
						{
							auto* key = elems[ i ];
							if ( !key )
							{
								continue;
							}

							const auto key_when = proto::impl_ptr<proto::subtick_move_step>( key )->when( );
							auto j = i - 1;
							while ( j >= 0 && elems[ j ]
								&& proto::impl_ptr<proto::subtick_move_step>( elems[ j ] )->when( ) > key_when )
							{
								elems[ j + 1 ] = elems[ j ];
								--j;
							}
							elems[ j + 1 ] = key;
						}
					}
				}

				if ( final_base->subtick_moves_size( ) > 0 )
				{
					final_base->set_forwardmove( 0.0f );
					final_base->set_leftmove( 0.0f );
				}

				// Ultimo passo do tick: guarda o yaw que esta saindo no pb. E o
				// frame em que os impulsos deste tick foram escritos, entao no
				// tick seguinte ele diz em que base o `last_movement_impulses`
				// (lido do movement services) foi expresso. O airstrafe usa isso
				// para reexpressar a semente da simulacao no yaw novo — sem isso,
				// qualquer yaw que ande entre ticks (mouse) faz o
				// wishdir simulado divergir do aplicado.
				if ( const auto out_angles = final_base->viewangles( ) )
				{
					systems::g_prediction.set_last_applied_yaw( out_angles->y( ) );
				}
				else
				{
					systems::g_prediction.clear_last_applied_yaw( );
				}
			}
			if ( trace )
			{
				diag::step( "create_move: final subtick end" );
			}
			// Free yaw: the impulses of this tick were applied on the steered
			// heading, not on the mouse yaw the command angle went back to.
			if ( free_yaw_delta != 0.0f && final_base && final_base->viewangles( ) )
				systems::g_prediction.set_last_applied_yaw( std::remainder( final_base->viewangles( )->y( ) + free_yaw_delta, 360.0f ) );

			//systems::g_legit_input.on_create_move( current_cmd );
		}
		static std::atomic_bool first_input_apply_traced{};
		const auto trace_apply =
			!first_input_apply_traced.exchange( true, std::memory_order_relaxed );
		if ( trace_apply )
		{
			diag::step( "create_move: input apply begin" );
		}
		diag::exception_scope exception_scope{ "create_move: input apply" };
		systems::g_input.apply( );
		features::movement::recorder::command_capture(systems::g_input.get());
		features::changer::g_knives.trace_inspection_phase( "cmd-features" );
		if ( trace_apply )
		{
			diag::step( "create_move: input apply end" );
		}
	}

	void __fastcall cheat::handle_view_angles( std::uintptr_t thisptr, int a2 )
	{

		const auto view_angles = systems::g_input.get_view_angles( );
		m_handle_view_angles.call<void>( thisptr, a2 );
		systems::g_input.set_view_angles( view_angles );
	}

	void __fastcall cheat::add_entity( std::uintptr_t thisptr, std::uintptr_t entity, std::uint32_t handle )
	{

		m_add_entity.call<void>( thisptr, entity, handle );
		// Publish only after the engine has registered the new identity.
		systems::g_entities.on_add_entity( entity, handle );
	}

	void __fastcall cheat::remove_entity( std::uintptr_t thisptr, std::uintptr_t entity, std::uint32_t handle )
	{

		features::esp::player::g_overlay.clear_snapshot();
		// List publishes values, not entity pointers. Weapon/pawn removal must not
		// erase its selection and scroll state; controller membership refreshes normally.
		// Invalidate snapshots before the engine releases a local/observed entity.
		const auto local = systems::g_local.get( );
		if ( entity && ( entity == local.pawn || entity == local.controller ||
			entity == local.observer_pawn || entity == local.observer_controller ) )
			systems::g_local.reset( );
		systems::g_entities.on_remove_entity( entity, handle );

		m_remove_entity.call<void>( thisptr, entity, handle );
	}

	void __fastcall cheat::render_view( std::uintptr_t thisptr )
	{

		m_render_view.call<void>( thisptr );

		systems::g_view.update( thisptr + 0x10 );
		systems::g_frame_data.update( );
	}

	std::uintptr_t __fastcall cheat::view_ambient_copy( std::uintptr_t attrs, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4 )
	{
		const auto result = m_view_ambient_copy.call<std::uintptr_t>( attrs, a2, a3, a4 );
		write_fullbright( attrs );
		return result;
	}

	std::uintptr_t __fastcall cheat::pipeline_csgo_hook( std::uintptr_t thisptr, std::uintptr_t view, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5, std::uintptr_t a6 )
	{
		write_fullbright_view( view );
		const auto result = m_pipeline_csgo.call<std::uintptr_t>( thisptr, view, a3, a4, a5, a6 );
		write_fullbright_view( view );
		return result;
	}

	std::uintptr_t __fastcall cheat::pipeline_csgo_3dsky_hook( std::uintptr_t thisptr, std::uintptr_t view, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5, std::uintptr_t a6 )
	{
		write_fullbright_view( view );
		const auto result = m_pipeline_csgo_3dsky.call<std::uintptr_t>( thisptr, view, a3, a4, a5, a6 );
		write_fullbright_view( view );
		return result;
	}

	void cheat::write_fullbright( std::uintptr_t attrs )
	{
		if ( !attrs || !settings::g_misc.m_removals.fullbright.value || !m_set_shader_param.is_valid( ) )
		{
			return;
		}
		const auto rgba = settings::g_misc.m_removals.fullbright_color.value.to_float( );
		alignas( 16 ) float color[ 4 ]{ rgba[ 0 ], rgba[ 1 ], rgba[ 2 ], rgba[ 3 ] };
		m_set_shader_param.call<std::uintptr_t>( reinterpret_cast< __m128i* >( attrs ), k_fullbright_hash,
			reinterpret_cast< __m128i* >( color ) );
	}

	bool cheat::fullbright_ready( )
	{
		return m_view_ambient_copy.is_valid( ) && m_set_shader_param.is_valid( );
	}

	void __fastcall cheat::draw_skybox_array( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t mesh_array, int mesh_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{

		// Serialize temporary descriptor changes across render workers. Rotation
		// state lives on this invocation's stack and restores on scope exit.
		auto& sky_scene = features::world::g_scene;
		const std::scoped_lock sky_lock(sky_scene.sky_draw_mutex());
		const auto camera_state = sky_scene.on_sky_camera_pre(mesh_array, mesh_count,
			reinterpret_cast<std::uintptr_t>(m_draw_skybox_array.get_target()));
		struct camera_restore {
			features::world::scene& scene;
			features::world::scene::sky_camera_state state;
			~camera_restore() { scene.on_sky_camera_post(state); }
		} restore{sky_scene, camera_state};
		features::world::g_scene.on_draw_skybox_array_pre( mesh_array, mesh_count );

		m_draw_skybox_array.call<void>( thisptr, a2, mesh_array, mesh_count, a5, a6, a7, a8 );

		features::world::g_scene.on_draw_skybox_array_post( );
	}

	std::uintptr_t __fastcall cheat::light_scene_object( std::uintptr_t thisptr, std::uintptr_t object, std::uintptr_t a3 )
	{
		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::world };
		features::world::g_scene.on_light_scene_object_pre( object );
		features::misc::g_dlight.apply_scene_color( object );
		features::world::night_lights::apply_scene_color( object );

		perf_cost.pause( );
		const auto result = m_light_scene_object.call<std::uintptr_t>( thisptr, object, a3 );
		perf_cost.resume( );

		features::world::g_scene.on_light_scene_object_post( object );

		return result;
	}

	void __fastcall cheat::draw_scene_object_array( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t object_array )
	{

		m_draw_scene_object_array.call<void>( thisptr, a2, object_array );

		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::world };
		diag::exception_scope exception_scope{ "world: aggregate records" };
		features::world::g_scene.on_draw_scene_object_array( object_array );
	}

	namespace {
		[[nodiscard]] features::world::primitive_scope world_primitive_scope(std::uintptr_t batch, int count) {
			const auto& scene = settings::g_world.m_scene;
			return features::world::primitive_scope(batch, count,
				scene.world_setting.value || scene.world_chams.value || scene.skybox.custom_color.value
				|| scene.nightmode.value           // nightmode multiplica a cor corrente (scene.cpp)
				|| scene.prop_transparency.value   // props translucidos (scene.cpp)
				|| scene.skybox.custom_skybox.value || scene.skybox.animated_skybox.value
				|| scene.skybox.shader_sky.value   // nuvens/sol do mapa apagados (scene.cpp)
				// time of day multiplica a cor corrente: sem o restore aqui ela
				// acumularia frame a frame.
				|| features::world::time_of_day::active()
				// snow cover / puddles trocam o material do chao (restaurado aqui).
				|| features::world::surface_weather::active()
				// world theme troca o material do mapa inteiro (restaurado aqui).
				|| features::world::world_theme::active());
		}
	}

	namespace {
		// Copia do batch pro overlay do world chams. Pool por thread de render
		// (tls_var, nunca thread_local); swap pra reentrancia nao pisar no buffer.
		utilities::tls_var<std::vector<std::byte>> world_overlay_pool;

		// Corpo comum do DrawArray de todas as SceneObjectDescs: tint/material do
		// mundo no batch (restaurado pelo primitive_scope), draw original e, com
		// o overlay do world chams ligado, um 2o draw so das primitivas elegiveis
		// com o material do overlay (copia propria, o batch do motor fica intacto).
		template <class Draw>
		std::uintptr_t world_draw( std::uintptr_t batch, int batch_count, std::uintptr_t layer, Draw&& draw )
		{
			features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::world };

			std::vector<std::byte> overlay;
			overlay.swap( world_overlay_pool.get( ) );
			int overlay_count = 0;
			{
				diag::exception_scope exception_scope{ "world: chams overlay build" };
				// Antes do tint: copia o material ORIGINAL (classificacao certa).
				overlay_count = features::world::g_scene.build_world_overlay( batch, batch_count, overlay );
			}

			std::uintptr_t result{};
			{
				auto restore = world_primitive_scope( batch, batch_count );
				if ( restore.ready( ) )
				{
					diag::exception_scope exception_scope{ "world: primitive tint" };
					features::world::g_scene.on_draw_scene_object( batch, batch_count, layer );
					// Neve/molhado de verdade: material do chao trocado neste draw.
					features::world::surface_weather::on_draw( batch, batch_count );
					// World theme depois: chao com neve/molhado ja chega com o clone dele.
					features::world::world_theme::on_draw( batch, batch_count );
				}

				perf_cost.pause( );
				result = draw( batch, batch_count );
			}

			if ( overlay_count > 0 )
			{
				draw( reinterpret_cast< std::uintptr_t >( overlay.data( ) ), overlay_count );
			}

			overlay.clear( );
			auto& pool = world_overlay_pool.get( );
			if ( overlay.capacity( ) > pool.capacity( ) )
			{
				overlay.swap( pool );
			}
			return result;
		}
	}

	std::uintptr_t __fastcall cheat::draw_scene_object( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{
		return world_draw( batch, batch_count, a6, [&]( std::uintptr_t b, int n ) {
			return m_draw_scene_object.call<std::uintptr_t>( a1, a2, b, n, a5, a6, a7, a8 ); } );
	}

	// DrawArray das outras SceneObjectDescs (instaladas em install_scene_desc_hooks):
	// mesmo corpo do draw_scene_object, cada um so devolve pro trampoline certo.
	std::uintptr_t __fastcall cheat::draw_scene_object_desc_0( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{
		return world_draw( batch, batch_count, a6, [&]( std::uintptr_t b, int n ) {
			return m_draw_scene_object_descs[ 0 ].call<std::uintptr_t>( a1, a2, b, n, a5, a6, a7, a8 ); } );
	}

	std::uintptr_t __fastcall cheat::draw_scene_object_desc_1( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{
		return world_draw( batch, batch_count, a6, [&]( std::uintptr_t b, int n ) {
			return m_draw_scene_object_descs[ 1 ].call<std::uintptr_t>( a1, a2, b, n, a5, a6, a7, a8 ); } );
	}

	std::uintptr_t __fastcall cheat::draw_scene_object_desc_2( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{
		return world_draw( batch, batch_count, a6, [&]( std::uintptr_t b, int n ) {
			return m_draw_scene_object_descs[ 2 ].call<std::uintptr_t>( a1, a2, b, n, a5, a6, a7, a8 ); } );
	}

	std::uintptr_t __fastcall cheat::draw_scene_object_desc_3( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t batch, int batch_count, int a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8 )
	{
		return world_draw( batch, batch_count, a6, [&]( std::uintptr_t b, int n ) {
			return m_draw_scene_object_descs[ 3 ].call<std::uintptr_t>( a1, a2, b, n, a5, a6, a7, a8 ); } );
	}

	bool __fastcall cheat::is_glowing( std::uintptr_t glow_property )
	{

		if ( glow_property )
		{
			const auto owner_entity = memory::read<std::uintptr_t>( glow_property + 0x18 );
			if ( owner_entity )
			{
				const auto owner_hash = fnv1a::runtime_hash( systems::g_entities.get_schema_name( owner_entity ) );
				if ( owner_hash )
				{
					if ( features::esp::player::g_glow.on_is_glowing( owner_entity, owner_hash ) )
					{
						return true;
					}

					if ( features::esp::item::g_glow.on_is_glowing( owner_entity, owner_hash ) )
					{
						return true;
					}

					if ( features::misc::g_chicken.on_is_glowing( owner_entity, owner_hash ) )
					{
						return true;
					}
				}
			}
		}

		return m_is_glowing.call<bool>( glow_property );
	}

	// amphs port 2026-08-05: pawn glow think (sub_180C2CCB0 no build antigo do amphs).
	// O jogo tem um think por pawn que roda deciders (spec xray, spotted, spike/decay)
	// e chama SetGlow(type, time) — se so mexemos em m_iGlowType direto sem chamar o
	// setter, o glowProp nao entra na lista do manager → glow "esmaece do nada" +
	// vaza pras armas. Aqui: se o pawn e nosso, chamamos SetGlow com type=visible e
	// pulamos o resto do think; senao, deixa o original rodar.
	void __fastcall cheat::glow_pawn_think( std::uintptr_t comp )
	{

		diag::exception_scope exception_scope{ "glow: pawn think" };

		if ( comp )
		{
			// comp+0x38 = pawn (amphs IDA 14169). Se o offset shiftar, o read falha
			// silencioso via safe_read → cai no fallback do original.
			const auto pawn = memory::safe_read<std::uintptr_t>( comp + 0x38 );
			if ( pawn && *pawn )
			{
				if ( features::esp::player::g_glow.on_glow_pawn_think( *pawn ) )
				{
					return;
				}
			}
		}

		m_glow_pawn_think.call<void>( comp );
	}

	// amphs port 2026-08-05: vfunc de pawn "pode desenhar sem fade" (thunk
	// `return !IsCameraNearEye(this)`). O outline do glow e desenhado a partir da
	// silhueta do modelo — quando o modelo esmaece de perto (near-eye fade), o
	// outline some junto. Forcando true pros nossos pawns o modelo nao esmaece
	// → outline aparece mesmo com camera colada no inimigo.
	bool __fastcall cheat::glow_near_draw( std::uintptr_t pawn )
	{

		diag::exception_scope exception_scope{ "glow: near draw" };

		if ( features::esp::player::g_glow.on_near_draw( pawn ) )
		{
			return true;
		}

		return m_glow_near_draw.call<bool>( pawn );
	}

	void __fastcall cheat::get_glow_color( std::uintptr_t glow_property, float* color )
	{

		if ( glow_property )
		{
			const auto owner_entity = memory::read<std::uintptr_t>( glow_property + 0x18 );
			if ( owner_entity )
			{
				const auto owner_hash = fnv1a::runtime_hash( systems::g_entities.get_schema_name( owner_entity ) );
				if ( owner_hash )
				{
					if ( features::esp::player::g_glow.on_get_glow_color( owner_entity, owner_hash, color ) )
					{
						return;
					}

					if ( features::esp::item::g_glow.on_get_glow_color( owner_entity, owner_hash, color ) )
					{
						return;
					}

					if ( features::misc::g_chicken.on_get_glow_color( owner_entity, owner_hash, color ) )
					{
						return;
					}
				}
			}
		}

		m_get_glow_color.call<void>( glow_property, color );
	}

	void __fastcall cheat::generate_primitives( std::uintptr_t thisptr, std::uintptr_t scene_object, std::uintptr_t scene_view, std::uintptr_t primitive_buffer )
	{

		diag::exception_scope exception_scope{ "chams: generate primitives" };
		features::misc::performance::cost_scope perf_cost{ features::misc::performance::bucket::chams };

		if ( scene_object )
		{
			if ( features::movement::recorder::ghost_model::style ghost{}; features::movement::recorder::ghost_model::lookup( scene_object, ghost ) )
			{
				features::esp::player::g_chams.draw_ghost( primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ),
					thisptr, scene_object, scene_view, xdraw::color{ ghost.r, ghost.g, ghost.b, ghost.a }, ghost.material );
				return;
			}

			if ( features::esp::player::g_chams.bt( ).is_active( scene_object ) )
			{
				return;
			}

			if ( features::esp::player::g_chams.os( ).is_active( scene_object ) ) 
			{
				return;
			}

			const auto owner_handle = memory::read<std::uint32_t>( scene_object + 0xc0 );
			if ( owner_handle )
			{
				const auto owner_entity = systems::g_entities.lookup( owner_handle );
				if ( owner_entity && features::world::g_sky_dome.owns( owner_entity ) )
				{
					// Domo do sky chams: so a camada do cham, nunca o material do nuke.
					const auto& sky = settings::g_world.m_scene.skybox;
					features::esp::player::g_chams.draw_ghost( primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ),
						thisptr, scene_object, scene_view, sky.sky_chams_color.value, settings::esp::to_visible_cham( sky.sky_chams_material.value ) );
					return;
				}
				if ( owner_entity )
				{
					char owner_name[128]{};
					const auto owner_hash = memory::safe_string(systems::g_entities.get_schema_name(owner_entity), owner_name, sizeof(owner_name))
						? fnv1a::runtime_hash(owner_name) : 0u;
					if ( owner_hash )
					{
						if ( features::misc::g_removals.should_hide_viewmodel( owner_entity, owner_hash ) )
							return;
						// aura: passe extra do marcador por cima do que o chams (ou o motor) desenhar
						const auto aura_target = features::esp::aura::classify( owner_entity, owner_hash );
						if ( features::esp::player::g_chams.on_generate_primitives( owner_entity, owner_hash, scene_object, primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ), thisptr, scene_view ) )
						{
							if ( aura_target != features::esp::aura::target::none )
								features::esp::aura::append_pass( primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ), thisptr, scene_object, scene_view );
							return;
						}
						if ( aura_target != features::esp::aura::target::none )
						{
							perf_cost.pause( );
							m_generate_primitives.call<void>( thisptr, scene_object, scene_view, primitive_buffer );
							perf_cost.resume( );
							features::esp::aura::append_pass( primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ), thisptr, scene_object, scene_view );
							return;
						}

						if ( features::esp::item::g_chams.on_generate_primitives( owner_entity, owner_hash, scene_object, primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ), thisptr, scene_view ) )
						{
							return;
						}

						if ( features::misc::g_chicken.on_generate_primitives( owner_entity, owner_hash, scene_object, primitive_buffer, m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ), thisptr, scene_view ) )
						{
							return;
						}

						systems::g_model_preview.on_generate_primitives(
							owner_entity,
							owner_hash,
							scene_object,
							primitive_buffer,
							m_generate_primitives.original<void( __fastcall* )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t )>( ),
							thisptr,
							scene_view
						);
					}
				}
			}
		}

		perf_cost.pause( );
		m_generate_primitives.call<void>( thisptr, scene_object, scene_view, primitive_buffer );
	}

	std::uintptr_t __fastcall cheat::parse_report_hit( std::uintptr_t thisptr, std::uint8_t deleting )
	{

		// Capture the protobuf fields before the deleting destructor can free them.
		features::misc::g_impacts.on_report_hit( thisptr );

		return m_parse_report_hit.call<std::uintptr_t>( thisptr, deleting );
	}

	std::uintptr_t __fastcall cheat::setup_fog( __m128i* output, int* mode )
	{

		if ( features::world::g_scene.on_setup_fog( output, mode ) )
		{
			return 0;
		}

		return m_setup_fog.call<std::uintptr_t>( output, mode );
	}

	std::uintptr_t __fastcall cheat::set_shader_param( __m128i* map, std::uint32_t hash, __m128i* value )
	{

		features::world::g_scene.on_set_shader_param( value, hash );

		const auto result = m_set_shader_param.call<std::uintptr_t>( map, hash, value );
		// Dentro do render_smoke este e o mapa de atributos do draw da smoke:
		// g_vSmokeColor vai junto (o shader do volume le dali).
		if ( const auto* smoke_color = features::world::g_grenade_colors.smoke_color_for( hash ) )
		{
			m_set_shader_param.call<std::uintptr_t>( map, features::world::grenade_colors::k_smoke_color_hash,
				reinterpret_cast< __m128i* >( const_cast< float* >( smoke_color ) ) );
		}
		return result;
	}

	std::uintptr_t __fastcall cheat::set_postprocess_vec( __m128i* map, std::uint32_t hash, __m128i* value )
	{

		constexpr std::uint32_t dof_ranges{ 0x2ACAB07C };

		// The engine only publishes DofRanges when the active camera enables DOF.
		// Insert it alongside any post-process vector, matching Artisan's live path.
		if ( settings::g_world.m_scene.dof.value && hash != dof_ranges )
		{
			__m128i* dof_value{};
			features::world::g_scene.on_set_shader_param( dof_value, dof_ranges );
			if ( dof_value )
			{
				m_set_postprocess_vec.call<std::uintptr_t>( map, dof_ranges, dof_value );
			}
		}

		// smoke color tambem no mapa da view: o compute do volume (smoke_volume_cs)
		// tem o proprio g_vSmokeColor e nao passa pelo mapa do render_smoke.
		if ( const auto* smoke_color = features::world::g_grenade_colors.smoke_color_view( hash ) )
		{
			m_set_postprocess_vec.call<std::uintptr_t>( map, features::world::grenade_colors::k_smoke_color_hash,
				reinterpret_cast< __m128i* >( const_cast< float* >( smoke_color ) ) );
		}

		features::world::g_scene.on_set_shader_param( value, hash );
		return m_set_postprocess_vec.call<std::uintptr_t>( map, hash, value );
	}

	void __fastcall cheat::override_view( std::uintptr_t thisptr, std::uintptr_t view_setup )
	{

		m_override_view.call<void>( thisptr, view_setup );

		features::misc::g_camera.on_override_view( view_setup );
		features::misc::g_removals.on_override_view( view_setup );
		// Last writer wins after FOV/3p/etc.
		features::movement::g_view_keep.on_override_view( view_setup );
	}

	void cheat::refresh_fov_sensitivity( std::uintptr_t pawn )
	{
		if ( pawn )
		{
			m_update_fov_sensitivity.call<void>( pawn );
		}
	}

	void __fastcall cheat::update_fov_sensitivity( std::uintptr_t thisptr )
	{

		m_update_fov_sensitivity.call<void>( thisptr );

		features::misc::g_camera.update_fov_sensitivity( thisptr );
	}

	// amphs ViewmodelHook — engine applies convar clamp; we overwrite after original
	void __fastcall cheat::viewmodel_get_offset( void* pawn, float* out_offsets, float* out_fov )
	{

		m_viewmodel_get_offset.call<void>( pawn, out_offsets, out_fov );

		const auto& cfg = settings::g_misc.m_viewmodel_adjust;
		if ( !cfg.enabled.value || !out_offsets || !out_fov )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn || pawn != reinterpret_cast< void* >( local.pawn ) )
		{
			return;
		}

		out_offsets[ 0 ] = cfg.offset_x.value;
		out_offsets[ 1 ] = cfg.offset_y.value;
		out_offsets[ 2 ] = cfg.offset_z.value;
		*out_fov = cfg.fov.value;
	}

	// Calc do viewmodel (bob/sway/in air/lower/ladder) — os modifiers mexem no
	// resultado depois do original, com o estado do arms ja atualizado pro frame.
	char __fastcall cheat::viewmodel_calc( void* arms, float* origin, float* angles )
	{
		const auto result = m_viewmodel_calc.call<char>( arms, origin, angles );
		features::misc::g_other.apply_viewmodel_modifiers( reinterpret_cast< std::uintptr_t >( arms ), origin, angles );
		return result;
	}

	// amphs HandRotateHook — rotate arms+weapon via UpdateAndSetupView
	void __fastcall cheat::viewmodel_update_setup_view( void* self, float* origin, float* angles, bool arg )
	{

		float saved[ 3 ]{};
		auto patched{ false };

		const auto& cfg = settings::g_misc.m_viewmodel_adjust;
		// rotacao tem toggle proprio, independente do "viewmodel adjust"
		if ( cfg.rotate.value && angles )
		{
			saved[ 0 ] = angles[ 0 ];
			saved[ 1 ] = angles[ 1 ];
			saved[ 2 ] = angles[ 2 ];
			patched = true;

			static float s_spin{};
			static float s_prev_yaw{};
			static bool s_have_prev{};
			static LARGE_INTEGER s_last_qpc{};
			static LARGE_INTEGER s_qpc_freq{};

			if ( !s_qpc_freq.QuadPart )
			{
				QueryPerformanceFrequency( &s_qpc_freq );
			}
			LARGE_INTEGER now{};
			QueryPerformanceCounter( &now );
			auto dt{ 0.0f };
			if ( s_last_qpc.QuadPart && s_qpc_freq.QuadPart )
			{
				dt = static_cast< float >(
					static_cast< double >( now.QuadPart - s_last_qpc.QuadPart ) /
					static_cast< double >( s_qpc_freq.QuadPart ) );
			}
			s_last_qpc = now;
			if ( dt < 0.0f || dt > 0.25f )
			{
				dt = 0.0f;
			}

			switch ( cfg.spin_mode.value )
			{
			case 1: // Constant
				s_spin += cfg.spin_speed.value * dt;
				break;
			case 2: // On Turn
			{
				auto dyaw{ 0.0f };
				if ( s_have_prev )
				{
					dyaw = saved[ 1 ] - s_prev_yaw;
					while ( dyaw > 180.0f ) dyaw -= 360.0f;
					while ( dyaw < -180.0f ) dyaw += 360.0f;
				}
				s_prev_yaw = saved[ 1 ];
				s_have_prev = true;
				s_spin += dyaw * ( cfg.spin_speed.value / 180.0f );
				auto k = 3.0f * dt;
				if ( k > 1.0f ) k = 1.0f;
				s_spin -= s_spin * k;
				break;
			}
			default:
				s_spin = 0.0f;
				s_have_prev = false;
				break;
			}

			if ( s_spin > 3600.0f || s_spin < -3600.0f )
			{
				s_spin = std::fmod( s_spin, 360.0f );
			}

			angles[ 0 ] = saved[ 0 ] + cfg.pitch.value;
			angles[ 1 ] = saved[ 1 ] + cfg.yaw.value;
			angles[ 2 ] = saved[ 2 ] + cfg.roll.value + s_spin;
		}

		m_viewmodel_update_setup_view.call<void>( self, origin, angles, arg );

		if ( patched && angles )
		{
			angles[ 0 ] = saved[ 0 ];
			angles[ 1 ] = saved[ 1 ];
			angles[ 2 ] = saved[ 2 ];
		}
	}

	void __fastcall cheat::render_scope( std::uintptr_t a1, std::uintptr_t a2 )
	{

		m_render_scope.call<void>( a1, a2 );

		if ( settings::g_misc.m_removals.scope.value )
		{
			memory::write<std::uint8_t>( a2 + 4, 0 );
		}
	}

	bool __fastcall cheat::render_crosshair( std::uintptr_t a1 )
	{

		if ( settings::g_misc.m_removals.crosshair.value )
		{
			return false;
		}

		return m_render_crosshair.call<bool>( a1 );
	}

	float __fastcall cheat::prepare_scene_material( std::uintptr_t material, void* a2, float a3 )
	{

		features::misc::g_removals.on_prepare_scene_material( material );

		return m_prepare_scene_material.call<float>( material, a2, a3 );
	}

	// ── Custom paintkit colors ───────────────────────────────────────────────
	// O CUtlVector de loose vars e local de STACK dentro do build, entao nao da
	// pra alcanca-lo de fora. Em vez de midhook (que a base nao tem), marcamos
	// aqui QUAL arma esta sendo montada e deixamos o hook do append — que recebe
	// o vetor de bandeja — injetar as cores. O flag tambem serve de filtro: o
	// append so faz trabalho extra enquanto um build de arma esta na pilha.


	void __fastcall cheat::post_network_data_received( std::uintptr_t thisptr )
	{

		m_post_network_data_received.call<void>( thisptr );
	}

	bool __fastcall cheat::draw_overhead( std::uintptr_t pawn, std::uint32_t player_slot )
	{

		if ( settings::g_misc.m_removals.overhead.value && pawn == systems::g_local.get( ).pawn )
		{
			return false;
		}

		return m_draw_overhead.call<bool>( pawn, player_slot );
	}

	std::uintptr_t __fastcall cheat::draw_legs( std::uintptr_t a1, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4, std::uintptr_t a5 )
	{

		if ( settings::g_misc.m_removals.legs.value )
		{
			return 0;
		}

		return m_draw_legs.call<std::uintptr_t>( a1, a2, a3, a4, a5 );
	}

	bool __fastcall cheat::get_transforms_for_hitbox_list( std::uintptr_t a1, std::uintptr_t a2, int* a3 )
	{

		if ( !features::combat::g_shared.autowalling( ) )
		{
			return m_get_transforms_for_hitbox_list.call<bool>( a1, a2, a3 );
		}

		const auto record = features::combat::g_shared.current_autowall_record( );
		if ( !record || !record->valid )
		{
			return m_get_transforms_for_hitbox_list.call<bool>( a1, a2, a3 );
		}

		const auto count = memory::safe_read<int>( reinterpret_cast< std::uintptr_t >( a3 ) ).value_or( 0 );
		const auto shape_array = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( a3 ) + 8 ).value_or( 0 );
		const auto entity_bone_cache = memory::safe_read<std::uintptr_t>( a1 + 0x1c0 ).value_or( 0 );
		const auto model_handle = memory::safe_read<std::uintptr_t>( a1 + 0x1e0 ).value_or( 0 );
		const auto model = model_handle ? memory::safe_read<std::uintptr_t>( model_handle ).value_or( 0 ) : 0;

		if ( count <= 0 || count > 256 || !shape_array || !entity_bone_cache || !model )
		{
			return false;
		}

		const auto get_bone_index = PATTERN( patterns::get_bone_index );
		if ( !get_bone_index )
		{
			return false;
		}

		// The client dereferences every resolved transform without checking the
		// backing cache. Reject a stale scene node instead of faulting in it.
		for ( auto i = 0; i < count; ++i )
		{
			const auto shape_ptr = shape_array + 16ull * i;
			const auto bone_index = memory::call<int>( get_bone_index, model, shape_ptr );

			if ( bone_index >= 0 &&
				( bone_index >= 256 ||
					!memory::safe_read<systems::bones::data>( entity_bone_cache + sizeof( systems::bones::data ) * bone_index ) ) )
			{
				return false;
			}
		}

		const auto target_scene = record->game_scene_node ? record->game_scene_node : memory::read<std::uintptr_t>( record->pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		const auto target_bone_cache = target_scene ? memory::safe_read<std::uintptr_t>( target_scene + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x80 ).value_or( 0 ) : 0;
		const auto result = m_get_transforms_for_hitbox_list.call<bool>( a1, a2, a3 );

		if ( !result )
		{
			return false;
		}

		const auto is_plausible = [ ]( std::uintptr_t ptr ) noexcept -> bool
			{
				return ptr >= 0x10000ull && ptr < 0x00007FFFFFFFFFFFull;
			};

		if ( !is_plausible( entity_bone_cache ) || !is_plausible( target_bone_cache ) || entity_bone_cache != target_bone_cache )
		{
			return result;
		}

		const auto output_array = memory::safe_read<std::uintptr_t>( a2 + 16 ).value_or( 0 );

		if ( !output_array || count <= 0 )
		{
			return result;
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto shape_ptr = shape_array + 16ull * i;
			const auto bone_index = memory::call<int>( get_bone_index, model, shape_ptr );

			if ( bone_index < 0 || bone_index >= record->bone_count )
			{
				continue;
			}

			const auto dst = output_array + 32ull * i;
			std::memcpy( reinterpret_cast< void* >( dst ), &record->bones[ bone_index ], 32 );
		}

		return true;
	}

	void __fastcall cheat::sort_primitives( std::uintptr_t thisptr, std::uintptr_t a2, std::uintptr_t a3, std::uint32_t a4 )
	{

		m_sort_primitives.call<void>( thisptr, a2, a3, a4 );

		diag::exception_scope exception_scope{ "chams: sort primitives" };
		features::esp::player::g_chams.on_sort_primitives( a3, a4 );
	}

	float __fastcall cheat::get_inaccuracy( std::uintptr_t thisptr, float* a2, float* a3 )
	{

		const auto result = m_get_inaccuracy.call<float>( thisptr, a2, a3 );

#if defined(__clang__) || defined(__GNUC__)
		const auto result_address = reinterpret_cast< std::uintptr_t >( __builtin_return_address( 0 ) );
#else
		const auto result_address = reinterpret_cast< std::uintptr_t >( _ReturnAddress( ) );
#endif

		const auto base_fire_guns_get_inaccuracy = PATTERN( patterns::base_fire_guns_get_inaccuracy );
		if ( base_fire_guns_get_inaccuracy &&
			result_address > base_fire_guns_get_inaccuracy &&
			result_address < base_fire_guns_get_inaccuracy + 0x600 )
		{
			features::misc::g_impacts.on_base_fire_guns_get_inaccuracy( thisptr, result );
		}

		return result;
	}

	std::uintptr_t __fastcall cheat::level_initialization( std::uintptr_t a1, const char* new_map )
	{

		player_list::clear();
        player_vote::clear();
		char checked_map[512]{};
		if ( memory::safe_string(new_map,checked_map,sizeof(checked_map)) && checked_map[0] )
		{
			const std::string map_name{checked_map};
			const auto leaf = map_name.find_last_of("/\\");
			rendering::g_widgets.s_map_name = leaf==std::string::npos ? map_name : map_name.substr(leaf+1);
		}
		else
		{
			rendering::g_widgets.s_map_name.clear( );
		}

		features::world::g_scene.reset_skybox_state( );
		features::movement::recorder::level_changed(rendering::g_widgets.s_map_name);
		features::misc::g_impacts.on_level_change( );
		features::misc::g_grenade_helper.on_level_change( );
		features::misc::g_scoreboard_weapons.on_level_change( );
		features::misc::game_hud::on_level_change( );
		lua::on_level_init( rendering::g_widgets.s_map_name.c_str( ) );

		return m_level_initialization.call<std::uintptr_t>( a1, new_map );
	}

	std::uintptr_t __fastcall cheat::level_shutdown( std::uintptr_t a1 )
	{
		lua::on_level_shutdown( );

		features::esp::player::g_sound.clear();
		features::esp::player::g_footprints.clear();
		features::misc::g_removals.restore_decals( );
        features::esp::player::g_chams.clear_viewmodel_state();
		features::esp::player::g_chams.clear_pvs( );
		features::esp::player::g_overlay.clear_snapshot();
        player_list::clear();
        player_vote::clear();
		rendering::g_widgets.s_map_name.clear();
		features::movement::recorder::level_changed({});

		// Release feature-owned scene objects before Source 2 tears their parents down.
		features::world::g_weather.release();
		features::world::g_sky_objects.release( );
		features::world::g_nade_trail.release( );
		features::movement::g_player_particles.release( );
		features::world::g_grenade_colors.release( );
		features::changer::bomb_code::release( );
		features::changer::sticker_images::release( );
		features::preview::uv_scan::level_shutdown( );
		features::world::bomb_led::release( );
		features::world::g_blood_color.release( );
		features::world::g_kill_wave.on_level_shutdown( );
		features::world::sky_shader::on_level_shutdown( );
		features::world::g_sky_dome.on_level_shutdown( );
		features::misc::g_dlight.on_level_shutdown( );
		features::world::night_lights::on_level_shutdown( );
		features::misc::g_impacts.on_level_shutdown( );
		// Pet: efeitos e acessorios que spawnamos morrem com o mapa.
		features::misc::g_chicken.on_level_shutdown( );
		features::misc::custom_pet::on_level_shutdown( );
		features::changer::g_skin_effects.on_level_shutdown( );
		features::changer::g_skin_glow.on_level_shutdown( );
		features::misc::g_local_accessories.on_level_shutdown( );
		features::movement::recorder::ghost_model::on_level_shutdown( );
		// Reseta o timeout do CCSGO_HudDeathNotice pro default, senao a Panorama
		// killfeed HUD segue iterando entries com IGameEvent* reciclado (AV nativo
		// do CS2 em client.dll+0x988AF1). Bug de lifetime do jogo — coberto pelo
		// VEH shield em entry.cpp.
		features::misc::g_other.on_level_shutdown( );
		// dano em equipe e por partida: mapa novo = contador novo
		features::misc::g_team_damage.reset( );
		features::misc::g_votes.reset( );
		features::misc::g_buy_log.reset( );
		features::movement::g_blockbot.reset( );
		features::misc::g_grenade_aim.reset( );
		features::movement::pixel_surf_spots::reset( );
		features::movement::mesh_spots::reset( );

		// World Chams: vereditos por material morrem com o mapa (ponteiro
		// reciclado no proximo mapa nao pode herdar veredito velho).
		features::world::g_scene.on_level_shutdown( );
		// Snow cover / puddles: slots, vereditos e clones de material do mapa.
		features::world::surface_weather::on_level_shutdown( );
		// World theme: slots, vereditos e clones do mapa.
		features::world::world_theme::on_level_shutdown( );
		// Deep snow: grade/malhas do mapa (GPU solta no proximo draw).
		features::world::deep_snow::on_level_shutdown( );

		// BT chams + onshot chams: os scene objects que criamos precisam ser
		// destruidos AGORA. Se deixarmos pro proximo update() rodar, o engine ja
		// terminou o teardown e nossos ponteiros viram dangling → DeleteSceneObject
		// bate o assert `!pObj->IsDeleted()` porque o obj foi liberado no meio.
		// Mesma solucao do amphs (BTGhostsOnLevelShutdown -> DestroyAllNow, 2026-07-31).
		features::esp::player::g_chams.bt( ).shutdown( );
		features::esp::player::g_chams.os( ).shutdown( );
		// dissolve on death: pawns morrem com o mapa (ponteiro reciclado no
		// proximo nao pode herdar o instante de morte antigo)
		features::esp::player::g_chams.ds( ).clear( );

		// Translucent-chams clone cache is keyed by the game material pointer.
		// Source 2 destroys those materials with the map; if we keep the cache,
		// the next map recycles those addresses and apply_clone hands the render
		// a clone pointing at freed material -> crash on map change. Drop it so
		// clones are re-minted fresh on the new map.
		systems::materials::clear_clones( );

		// Enemy/team custom model: pawns morrem com o mapa; estado guardado
		// apontaria pra pawn reciclado no proximo mapa.
		features::changer::g_player_models.on_level_shutdown( );
		features::changer::synchronization::level_shutdown();
		features::changer::g_guns.on_level_shutdown( );
		features::changer::g_knives.on_level_shutdown( );
		features::changer::g_weapon_models.on_level_shutdown( );
		features::changer::anim_overrides::on_level_shutdown( );
		features::changer::g_gloves.on_level_shutdown( );
		features::changer::g_paintkit_colors.clear_glove_palettes();

		// clear all local player data on level shutdown
		systems::g_local.reset();

		const auto result = m_level_shutdown.call<std::uintptr_t>( a1 );
        return result;
	}

	void __fastcall cheat::read_frame_input( std::uintptr_t a1, std::uint32_t a2 )
	{

		m_read_frame_input.call<void>( a1, a2 );
	}

	void __fastcall cheat::process_input_event( std::uintptr_t csgo_input, int slot, float frametime )
	{

		// flash dodge enfileira o passo do quadro antes do legit_input aplicar
		features::misc::g_flash_guard.on_process_input( csgo_input, slot );
		systems::g_legit_input.on_process_input_event( csgo_input, slot );

		// freecam e dono do mouse: amostra o delta pra camera solta e devolve a
		// mira do corpo (vivo ou morto).
		auto& camera = features::misc::g_camera;
		if ( camera.freecam_active( ) )
		{
			if ( slot == 0 )
			{
				camera.freecam_input_pre( csgo_input );
			}
			m_process_input_event.call<void>( csgo_input, slot, frametime );
			if ( slot == 0 )
			{
				camera.freecam_input_post( csgo_input );
			}
			return;
		}

		m_process_input_event.call<void>( csgo_input, slot, frametime );
	}

	void __fastcall cheat::render_smoke( std::uintptr_t a1, std::uintptr_t a2, int a3, int a4, std::uintptr_t a5, std::uintptr_t a6 )
	{

		static std::once_flag alright;
		std::call_once( alright, [ & ]
			{
				if ( !a2 )
				{
					return;
				}

				if ( m_render_smoke_map.create( reinterpret_cast< void* >( memory::get_vfunc( a2, 32 ) ), &render_smoke_map ) )
				{
					m_render_smoke_map.enable( );
				}

				if ( m_render_smoke_unmap.create( reinterpret_cast< void* >( memory::get_vfunc( a2, 33 ) ), &render_smoke_unmap ) )
				{
					m_render_smoke_unmap.enable( );
				}
			} );

		if ( settings::g_misc.m_removals.smoke.value )
		{
			return;
		}

		features::world::g_grenade_colors.smoke_render_begin( );
		m_render_smoke.call<void>( a1, a2, a3, a4, a5, a6 );
		features::world::g_grenade_colors.smoke_render_end( );
	}

	std::uintptr_t __fastcall cheat::render_smoke_map( std::uintptr_t thisptr, std::size_t size, std::uintptr_t* out_ptr )
	{

		const auto result = m_render_smoke_map.call<std::uintptr_t>( thisptr, size, out_ptr );

		features::world::g_smoke.on_map( result, size, out_ptr && *out_ptr ? *out_ptr : 0 );

		return result;
	}

	void __fastcall cheat::render_smoke_unmap( std::uintptr_t thisptr, std::uintptr_t ctx, std::size_t size )
	{

		features::world::g_smoke.on_unmap( ctx );
		m_render_smoke_unmap.call<void>( thisptr, ctx, size );
	}

	char __fastcall cheat::set_info( std::uintptr_t rcx, std::uintptr_t a2 )
	{

		const auto& cfg = settings::g_misc.m_name_changer;
		const auto should_override = cfg.clantag.value || cfg.override_name.value || features::misc::other::s_name_change_pending || player_vote::has_temporary_name( );
		if ( should_override && a2 )
		{
			const auto arg_list = memory::safe_read<std::uintptr_t>( a2 + 0x440 ).value_or( 0 );
			const auto key = arg_list
				? memory::safe_read<const char*>( arg_list + 0x8 ).value_or( nullptr )
				: nullptr;

			if ( key && _stricmp( key, "name" ) == 0 )
			{
				constexpr std::uint64_t fcvar_protected = 1ull << 5;
				constexpr std::uint64_t fcvar_userinfo = 1ull << 9;
				constexpr std::uint64_t fcvar_registry_restricted = 1ull << 10;

				if ( addresses::globals::cvar )
				{
					if ( const auto name_cvar = addresses::globals::cvar->find( "name"_hash ) )
					{
						const auto flags_address = reinterpret_cast<std::uintptr_t>( name_cvar ) + offsetof( c_convar, m_flags );
						if ( const auto flags = memory::safe_read<std::uint64_t>( flags_address ) )
						{
							static_cast<void>( memory::safe_write<std::uint64_t>( flags_address,
								( *flags | fcvar_userinfo ) & ~( fcvar_protected | fcvar_registry_restricted ) ) );
						}
					}
				}

				const auto& display = features::misc::other::s_display_name;
				if ( !display.empty( ) )
				{
					static_cast<void>( memory::safe_write<const char*>( arg_list + 0x10, display.c_str( ) ) );
				}
			}
		}

		return m_set_info.call<char>( rcx, a2 );
	}

	// CCSGO_HudReticle::Apply — engine escreve o modo (int em *a2) que decide
	// se a crosshair aparece. 1 = escondida (faca/nade/C4/defusa/etc), 2 = nativa
	// do player, 3 = observer. Substituindo 1 por 2 antes do original, forcamos
	// o crosshair a continuar visivel com qualquer arma.
	void* __fastcall cheat::hud_reticle_apply( std::uintptr_t a1, int* a2 )
	{

		// 1.41.8.8: agora hooka o builder que PREENCHE a2 (byte 0 = mostrar crosshair
		// nativo, antes era int modo 1/2/3) — forca depois do original.
		const auto ret = m_hud_reticle_apply.call<void*>( a1, a2 );
		if ( settings::g_misc.m_hud.m_crosshair.force_crosshair.value && a2 )
		{
			const auto show = memory::safe_read<std::uint8_t>( reinterpret_cast<std::uintptr_t>( a2 ) );
			if ( show && *show == 0 )
			{
				(void) memory::safe_write<std::uint8_t>( reinterpret_cast<std::uintptr_t>( a2 ), 1 );
			}
		}
		return ret;
	}

	void __fastcall cheat::land_effects( std::uintptr_t pawn, float fall_velocity )
	{
		// Pixel surf: the catch on the lip runs the landing path with the fall
		// speed (-270 u/s and up) = "fell from high" sound. The ledge solver's
		// engine simulations also land (prediction slot +140 does not gate this
		// path). Local pawn only.
		if ( systems::g_prediction.simulating( ) )
			return;
		if ( features::movement::g_pixel_surf.ledge_engaged( ) && pawn && pawn == systems::g_local.get( ).pawn )
			return;
		m_land_effects.call<void>( pawn, fall_velocity );
	}

	void cheat::apply_flash_max_alpha( )
	{
		const auto alpha = settings::g_misc.m_removals.flash_alpha.value;
		if ( alpha <= 0.0f || alpha >= 100.0f )
		{
			return;
		}

		const auto view_pawn = systems::g_local.get( ).view_pawn( );
		if ( !view_pawn )
		{
			return;
		}

		const auto address = view_pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashMaxAlpha"_hash );
		const auto max = alpha / 100.0f * 255.0f;
		const auto current = memory::safe_read<float>( address );
		if ( current && *current != max )
		{
			( void )memory::safe_write<float>( address, max );
		}
	}

	void __fastcall cheat::draw_flash_effect( std::uintptr_t a1, int a2, std::uintptr_t* a3, std::uintptr_t a4, __m128* a5 )
	{

		// flash color: alphas que o motor passa pra layer FlashbangOverlay
		// (FlashbangAlpha = m_flFlashOverlayAlpha, FlashbangScreenshotAlpha = m_flFlashScreenshotAlpha)
		if ( settings::g_esp.m_projectile.m_overlay.m_grenade_colors.flash.value )
		{
			const auto view_pawn = systems::g_local.get( ).view_pawn( );
			if ( view_pawn )
			{
				features::world::flash_color::set_alphas(
					memory::safe_read<float>( view_pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashOverlayAlpha"_hash ) ).value_or( 0.0f ),
					memory::safe_read<float>( view_pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashScreenshotAlpha"_hash ) ).value_or( 0.0f ) );
			}
		}

		// 2026-10-24: o write de m_flFlashMaxAlpha saiu daqui (ver apply_flash_max_alpha
		// no frame_stage_notify). Este hook roda a cada draw da FlashbangOverlay com o
		// view_pawn do snapshot; ao sair da partida o pawn ja tinha morrido, o
		// animationsystem reaproveitou a memoria e o float 63.75 (25% de 255) caiu em
		// cima do DWORD alto de um ponteiro de no de animgraph -> AV no teardown
		// (dump cs2_2026_1024_124753_0_accessviolation). Aqui so decide se desenha.
		if ( settings::g_misc.m_removals.flash_alpha.value != 0.0f )
		{
			m_draw_flash_effect.call<void>( a1, a2, a3, a4, a5 );
		}
	}

} // namespace hooks
