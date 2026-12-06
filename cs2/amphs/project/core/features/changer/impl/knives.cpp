#include <pch/pch.hpp>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/skin_paint.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
namespace features::changer {

	namespace detail {

		static bool knife_model_matches( std::uintptr_t weapon, const char* target )
		{
			const auto node = memory::safe_read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return false;
			const auto name = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash )
				+ SCHEMA( "CModelState", "m_ModelName"_hash ) ).value_or( 0 );
			char current[512]{};
			return name && memory::safe_string( reinterpret_cast<const char*>( name ), current, sizeof( current ) )
				&& std::string_view{ current } == target;
		}

		inline static std::uint32_t murmurhash2_lower( const char* str, int len, std::uint32_t seed )
		{
			constexpr auto m{ 0x5bd1e995 };
			constexpr auto r{ 24 };

			auto h = seed ^ len;
			auto i{ 0 };

			while ( len >= 4 )
			{
				auto k =
					static_cast< std::uint32_t >( ( str[ i ] >= 'A' && str[ i ] <= 'Z' ) ? str[ i ] + 32 : str[ i ] ) |
					( static_cast< std::uint32_t >( ( str[ i + 1 ] >= 'A' && str[ i + 1 ] <= 'Z' ) ? str[ i + 1 ] + 32 : str[ i + 1 ] ) << 8 ) |
					( static_cast< std::uint32_t >( ( str[ i + 2 ] >= 'A' && str[ i + 2 ] <= 'Z' ) ? str[ i + 2 ] + 32 : str[ i + 2 ] ) << 16 ) |
					( static_cast< std::uint32_t >( ( str[ i + 3 ] >= 'A' && str[ i + 3 ] <= 'Z' ) ? str[ i + 3 ] + 32 : str[ i + 3 ] ) << 24 );

				k *= m;
				k ^= k >> r;
				k *= m;

				h *= m;
				h ^= k;

				i += 4;
				len -= 4;
			}

			switch ( len )
			{
			case 3: h ^= static_cast< std::uint32_t >( ( str[ i + 2 ] >= 'A' && str[ i + 2 ] <= 'Z' ) ? str[ i + 2 ] + 32 : str[ i + 2 ] ) << 16; [[fallthrough]];
			case 2: h ^= static_cast< std::uint32_t >( ( str[ i + 1 ] >= 'A' && str[ i + 1 ] <= 'Z' ) ? str[ i + 1 ] + 32 : str[ i + 1 ] ) << 8; [[fallthrough]];
			case 1: h ^= static_cast< std::uint32_t >( ( str[ i ] >= 'A' && str[ i ] <= 'Z' ) ? str[ i ] + 32 : str[ i ] ); h *= m;
			}

			h ^= h >> 13;
			h *= m;
			h ^= h >> 15;

			return h;
		}

		inline static std::uint32_t make_subclass_token( std::int16_t def_index )
		{
			const auto s = std::to_string( def_index );
			return murmurhash2_lower( s.c_str( ), static_cast< int >( s.length( ) ), 0x31415926 );
		}

		// Mesmo faux id das luvas — m_iItemID (64 bits) e campo SEPARADO de
		// high/low; sem escreve-lo o jogo resolve o item SOC real quando o GC
		// restaura o inventario e ignora os fallbacks.
		constexpr std::uint64_t k_faux_item_id{ 0xf000000000000010ull };

	} // namespace detail

	void knives::on_frame_stage_notify( )
	{
        if (systems::g_local.is_in_cinematic()) return;
        const auto local = systems::g_local.get();
        update_player(local, settings::g_changer.skins.for_team(local.team));
        reconcile_inspection( );
        trace_inspection_phase( "changer-after" );
    }

	void knives::on_level_shutdown( )
	{
		*this = {};
	}

    void knives::on_inspect_input( std::uint64_t buttons )
    {
        // Capture native input before command feature edits, honoring game binds.
        const auto local = systems::g_local.get( );
        const auto services_offset = SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash );
        const auto active_offset = SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash );
        if ( !local.is_alive || !local.pawn || !services_offset || !active_offset )
        {
            m_inspection_input = {};
            m_inspection_progress = {};
            return;
        }
        const auto services = memory::safe_read<std::uintptr_t>( local.pawn + services_offset ).value_or( 0 );
        const auto handle = services ? memory::safe_read<std::uint32_t>( services + active_offset ).value_or( 0 ) : 0;
        if ( !handle || handle == 0xffffffffu )
        {
            m_inspection_input = {};
            m_inspection_progress = {};
            return;
        }
        constexpr std::uint64_t inspect_button = 1ull << 35;
        // A new held command or an intentional cancel starts a new lifecycle.
        if ( buttons & ( inspect_button | 1ull | ( 1ull << 11 ) | ( 1ull << 13 ) ) )
            m_inspection_progress = {};
        auto& diagnostic = m_inspection_diagnostics;
        if ( handle == m_tracked_handle && local.pawn == m_tracked_pawn )
        {
            const auto held = ( buttons & inspect_button ) != 0;
            const auto was_held = ( diagnostic.buttons & inspect_button ) != 0;
            diagnostic.presses += held && ( !diagnostic.input_seen || !was_held );
            diagnostic.releases += !held && diagnostic.input_seen && was_held;
            // Only inspect/reload/attack affect this diagnostic; movement does not.
            diagnostic.buttons = buttons & ( inspect_button | 1ull | ( 1ull << 11 ) | ( 1ull << 13 ) );
            diagnostic.input_seen = true;
        }
        else
        {
            diagnostic.input_seen = false;
            diagnostic.buttons = 0;
            m_inspection_progress = {};
        }
        m_inspection_input = { local.pawn, handle, ( buttons & inspect_button ) != 0,
            std::chrono::steady_clock::now( ) };
        trace_inspection_phase( "input-native" );
        reconcile_inspection( );
    }

    void knives::trace_inspection_phase( const char* phase )
    {
        // Read-only phase evidence: the previous loop-only repair ran in the
        // reported match but did not resolve the visible restart. Do not infer
        // a new press from an animation transition or suppress that transition.
        const auto local = systems::g_local.get( );
        if ( m_remote || !m_overridden || !local.is_alive || !local.pawn ||
            local.pawn != m_tracked_pawn || !m_tracked_handle ) return;
        const auto services_offset = SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash );
        const auto active_offset = SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash );
        const auto activity_offset = SCHEMA( "C_CSWeaponBase", "m_iWeaponGameplayAnimState"_hash );
        const auto stamp_offset = SCHEMA( "C_CSWeaponBase", "m_flWeaponGameplayAnimStateTimestamp"_hash );
        const auto cancel_offset = SCHEMA( "C_CSWeaponBase", "m_flInspectCancelCompleteTime"_hash );
        const auto loop_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectShouldLoop"_hash );
        const auto pending_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectPending"_hash );
        const auto definition_offset = SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash );
        const auto manager_offset = SCHEMA( "C_EconEntity", "m_AttributeManager"_hash );
        if ( !services_offset || !active_offset || !activity_offset || !stamp_offset ||
            !cancel_offset || !loop_offset || !pending_offset || !definition_offset || !manager_offset ) return;
        const auto services = memory::safe_read<std::uintptr_t>( local.pawn + services_offset ).value_or( 0 );
        if ( !services || memory::safe_read<std::uint32_t>( services + active_offset ).value_or( 0 ) != m_tracked_handle ) return;
        const auto weapon = systems::g_entities.lookup( m_tracked_handle );
        if ( !weapon ) return;
        const auto activity = memory::safe_read<std::uint16_t>( weapon + activity_offset );
        const auto stamp = memory::safe_read<float>( weapon + stamp_offset );
        const auto cancel = memory::safe_read<float>( weapon + cancel_offset );
        const auto loop = memory::safe_read<bool>( weapon + loop_offset );
        const auto pending = memory::safe_read<bool>( weapon + pending_offset );
        const auto definition = memory::safe_read<std::uint16_t>( weapon + manager_offset +
            SCHEMA( "C_AttributeContainer", "m_Item"_hash ) + definition_offset );
        if ( !activity || !stamp || !cancel || !loop || !pending || !definition ||
            !std::isfinite( *stamp ) || !std::isfinite( *cancel ) ) return;
        const auto now = std::chrono::steady_clock::now( );
        const bool input_valid = m_inspection_input.pawn == local.pawn &&
            m_inspection_input.handle == m_tracked_handle && now >= m_inspection_input.sampled &&
            now - m_inspection_input.sampled <= std::chrono::milliseconds( 250 );
        auto& d = m_inspection_diagnostics;
        const inspection_diagnostics::sample current{ *activity, *definition, *stamp, *cancel,
            *loop, *pending, m_inspection_input.held, input_valid, d.buttons, d.presses, d.releases };
        if ( d.initialized && d.last == current ) return;
        d.last = current;
        d.initialized = true;
        if ( now - d.window >= std::chrono::seconds( 1 ) )
        {
            d.window = now;
            d.emitted = 0;
        }
        if ( d.emitted >= 32 ) { ++d.suppressed; return; }
        ++d.emitted;
        const auto age_ms = input_valid ? std::chrono::duration_cast<std::chrono::milliseconds>( now - m_inspection_input.sampled ).count( ) : -1;
        logging::console::print( xs( "[changer] knife phase={} handle={:#x} selected={} native={} activity={} stamp={} cancel={} loop={} pending={} input_valid={} held={} buttons={:#x} presses={} releases={} age_ms={} suppressed={}\n" ),
            phase, m_tracked_handle, m_applied_definition, *definition, *activity, *stamp, *cancel,
            *loop, *pending, input_valid, m_inspection_input.held, d.buttons, d.presses, d.releases, age_ms, d.suppressed );
        d.suppressed = 0;
    }

    void knives::reconcile_inspection( )
    {
        // Only repair continuation of the active, locally overridden knife.
        // A server snapshot must not keep the cosmetic graph looping after
        // local release. Preserve native pending/cancel and unrelated activity.
        const auto local = systems::g_local.get( );
        if ( m_remote || !m_overridden || !m_model_ready || !local.is_alive ||
            local.pawn != m_tracked_pawn || m_inspection_input.pawn != local.pawn ||
            !m_inspection_input.handle || m_inspection_input.handle != m_tracked_handle ||
            m_inspection_input.held ) { m_inspection_progress = {}; return; }
        const auto now = std::chrono::steady_clock::now( );
        if ( now < m_inspection_input.sampled ||
            now - m_inspection_input.sampled > std::chrono::milliseconds( 250 ) ) { m_inspection_progress = {}; return; }
        const auto services_offset = SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash );
        const auto active_offset = SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash );
        const auto loop_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectShouldLoop"_hash );
        if ( !services_offset || !active_offset || !loop_offset ) return;
        const auto services = memory::safe_read<std::uintptr_t>( local.pawn + services_offset ).value_or( 0 );
        if ( !services || memory::safe_read<std::uint32_t>( services + active_offset ).value_or( 0 ) != m_tracked_handle )
        { m_inspection_progress = {}; return; }
        const auto weapon = systems::g_entities.lookup( m_tracked_handle );
        if ( !weapon ) return;
        const auto had_loop = memory::safe_read<bool>( weapon + loop_offset ).value_or( false );
        if ( had_loop && memory::safe_write<bool>( weapon + loop_offset, false ) )
        {
            trace_inspection_phase( "release-repair" );
            if ( now - m_last_inspect_fix_log >= std::chrono::seconds( 1 ) )
            {
                m_last_inspect_fix_log = now;
                logging::console::print( xs( "[changer] knife inspect released def={} stale_loop_cleared=true\n" ), m_applied_definition );
            }
        }

        // Observed online: the same 1000/start timestamp is replayed after
        // 1001/end, causing a new end timestamp and graph restart every frame.
        // Retain progress only for that exact released inspection. Never pin
        // arbitrary activities, a new start timestamp, or held/cancel input.
        const auto activity_offset = SCHEMA( "C_CSWeaponBase", "m_iWeaponGameplayAnimState"_hash );
        const auto stamp_offset = SCHEMA( "C_CSWeaponBase", "m_flWeaponGameplayAnimStateTimestamp"_hash );
        const auto cancel_offset = SCHEMA( "C_CSWeaponBase", "m_flInspectCancelCompleteTime"_hash );
        const auto pending_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectPending"_hash );
        if ( !activity_offset || !stamp_offset || !cancel_offset || !pending_offset ) return;
        const auto activity = memory::safe_read<std::uint16_t>( weapon + activity_offset );
        const auto stamp = memory::safe_read<float>( weapon + stamp_offset );
        const auto cancel = memory::safe_read<float>( weapon + cancel_offset );
        const auto pending = memory::safe_read<bool>( weapon + pending_offset );
        if ( !activity || !stamp || !cancel || !pending || !std::isfinite( *stamp ) || !std::isfinite( *cancel ) ) return;
        auto& progress = m_inspection_progress;
        if ( *cancel != 0.f || *pending || ( m_inspection_diagnostics.buttons & ( 1ull | ( 1ull << 11 ) | ( 1ull << 13 ) ) ) )
        {
            progress = {};
            return;
        }
        if ( *activity == 1000 && ( !progress.active || *stamp != progress.start ) )
        {
            progress = { true, *stamp, 1000, *stamp };
            return;
        }
        if ( !progress.active ) return;
        if ( *activity == 1001 && progress.activity == 1000 && *stamp >= progress.start )
        {
            progress.activity = 1001;
            progress.stamp = *stamp;
            return;
        }
        if ( *activity == 50 && progress.activity == 1001 )
        {
            progress.activity = 50;
            progress.stamp = *stamp;
            return;
        }
        const bool replay = ( progress.activity == 1001 || progress.activity == 50 ) &&
            ( ( *activity == 1000 && *stamp == progress.start ) ||
              ( *activity == 1001 && *stamp >= progress.start ) );
        if ( replay && ( *activity != progress.activity || *stamp != progress.stamp ) )
        {
            // Both fields are graph inputs. The inspect pending/cancel fields
            // and command buttons remain owned by the native input pipeline.
            if ( memory::safe_write<float>( weapon + stamp_offset, progress.stamp ) &&
                memory::safe_write<std::uint16_t>( weapon + activity_offset, progress.activity ) )
                trace_inspection_phase( "inspect-progress-repair" );
        }
        else if ( *activity != 1000 && *activity != 1001 && *activity != 50 ) progress = {};
    }

	void knives::trace_inspection( std::uintptr_t weapon )
	{
		// Read-only evidence at frame stage 7. Model refresh counts alone cannot
		// reveal activity/timestamp corrections driving the native weapon graph.
		const auto activity_offset = SCHEMA( "C_CSWeaponBase", "m_iWeaponGameplayAnimState"_hash );
		const auto stamp_offset = SCHEMA( "C_CSWeaponBase", "m_flWeaponGameplayAnimStateTimestamp"_hash );
		const auto loop_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectShouldLoop"_hash );
		const auto pending_offset = SCHEMA( "C_CSWeaponBase", "m_bInspectPending"_hash );
		if ( !activity_offset || !stamp_offset || !loop_offset || !pending_offset ) return;
		const auto activity = memory::safe_read<std::uint16_t>( weapon + activity_offset );
		const auto stamp = memory::safe_read<float>( weapon + stamp_offset );
		const auto loop = memory::safe_read<bool>( weapon + loop_offset );
		const auto pending = memory::safe_read<bool>( weapon + pending_offset );
		if ( !activity || !stamp || !loop || !pending || !std::isfinite( *stamp ) ) return;
		const auto now = std::chrono::steady_clock::now( );
		auto& trace = m_inspection_trace;
		if ( trace.handle != m_tracked_handle )
		{
			trace = { m_tracked_handle, *activity, *stamp, 0, 0, now };
			return;
		}
		const auto inspecting = []( std::uint16_t value ) { return value == 1000 || value == 1001; };
		if ( ( inspecting( *activity ) || inspecting( trace.activity ) )
			&& ( *activity != trace.activity || *stamp != trace.stamp ) )
		{
			++trace.changes;
			trace.rewinds += *stamp < trace.stamp;
		}
		trace.activity = *activity;
		trace.stamp = *stamp;
		if ( trace.changes && now - trace.last_log >= std::chrono::seconds( 1 ) )
		{
			logging::console::print( xs( "[changer] knife inspect def={} activity={} stamp={} loop={} pending={} changes={} rewinds={}\n" ),
				m_applied_definition, trace.activity, trace.stamp, *loop, *pending, trace.changes, trace.rewinds );
			trace.last_log = now;
			trace.changes = trace.rewinds = 0;
		}
	}

    void knives::update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins, std::span<const std::uint32_t> remote_handles)
    {
        m_remote = local.pawn != systems::g_local.get().pawn;
        if (!m_remote) process_hud_clear();

		if ( !local.is_alive || !local.pawn || !local.controller )
		{
			this->on_level_shutdown( );
			return;
		}

		const auto spawn_offset = SCHEMA( "C_CSPlayerPawnBase", "m_flLastSpawnTimeIndex"_hash );
		const auto spawn = spawn_offset > 0 ? memory::safe_read<float>( local.pawn + spawn_offset ) : std::nullopt;
		if ( this->m_life.observe( local.pawn, local.team, spawn ) )
		{
			this->m_original = {};
			this->m_overridden = false;
			this->m_tracked_handle = 0;
			this->m_model_ready = false;
			this->m_applied_definition = 0;
			this->m_last_active_handle = 0;
			this->m_material_refresh = {};
			this->m_material_retries = 0;
		}

		const auto weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
		if ( !weapon_services )
		{
			return;
		}

		const settings::changer::applied_skin* selected_skin{ nullptr };
		const econ_item_system::item_def* selected_knife_def{ nullptr };

		for ( const auto& [def_idx, skin] : skins )
		{
			const auto def = g_econ_item_system.find_def( def_idx );
			if ( !def || def->category != econ_item_system::item_category::knife )
			{
				continue;
			}

			selected_skin = &skin;
			selected_knife_def = def;
			break;
		}

		const auto weapons_base = weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hMyWeapons"_hash );
		const auto weapons_size = memory::safe_read<int>( weapons_base ).value_or(-1);
		const auto weapons_data = memory::read<std::uintptr_t>( weapons_base + 0x8 );

		if ( !m_remote && (!weapons_data || weapons_size <= 0 || weapons_size > 64) )
		{
			return;
		}

		const auto active_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
		const auto active_weapon = systems::g_entities.lookup( active_handle );

		// Relogio da arma ativa ANTES do loop (ver guns): o frame do swap nunca conta.
		const auto now = std::chrono::steady_clock::now( );
		if ( active_handle != this->m_active_tracked )
		{
			this->m_active_tracked = active_handle;
			this->m_active_since = now;
		}
		const auto active_settled = now - this->m_active_since >= std::chrono::milliseconds( 750 );

		// Equip no loadout regenerou o composite com o faux id (ver refresh_state.hpp).
		if ( !m_remote && this->m_overridden && now - this->m_active_since >= std::chrono::milliseconds( 250 )
			&& loadout_refresh_due( this->m_loadout_seen ) )
		{
			logging::console::print( xs( "[changer] loadout changed: repainting knife\n" ) );
			this->m_paint_pending = true;
		}

		if ( this->m_tracked_pawn != local.pawn )
		{
			this->m_original = {};
			this->m_overridden = false;
			this->m_last_active_handle = 0;
			this->m_tracked_pawn = local.pawn;
		}

		const auto handle_count=m_remote?static_cast<int>(remote_handles.size()):weapons_size;
		for ( auto i = 0; i < handle_count; ++i )
		{
			const auto handle = m_remote?remote_handles[i]:memory::read<std::uint32_t>( weapons_data + i * sizeof( std::uint32_t ) );
			const auto weapon = systems::g_entities.lookup( handle );

			if ( !weapon )
			{
				continue;
			}

			const auto iv = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			const auto current_def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
			const auto current_def = g_econ_item_system.find_def( static_cast< std::int16_t >( current_def_index ) );

			if ( !current_def || current_def->category != econ_item_system::item_category::knife )
			{
				continue;
			}

			if ( this->m_tracked_handle != handle )
			{
				// Handles include the entity serial. A new knife on the same pawn
				// must never restore the previous knife's inventory snapshot.
				this->m_original = {};
				this->m_overridden = false;
				this->m_material_refresh = {};
				this->m_material_retries = 0;
				this->m_composite_empty_since = {};
				this->m_composite_building_since = {};
				this->m_composite_next_try = {};
				this->m_tracked_handle = handle;
				this->m_model_ready = false;
				this->m_applied_definition = 0;
				this->m_inspection_trace = {};
				this->m_inspection_input = {};
				this->m_inspection_diagnostics = {};
				this->m_inspection_progress = {};
			}

			if ( !selected_knife_def )
			{
				this->restore( weapon, iv, active_weapon, local.pawn );
				break;
			}

			if ( !this->m_overridden )
			{
				this->capture_original( weapon, iv );
			}
			if ( !m_remote && weapon == active_weapon && this->m_overridden )
				this->trace_inspection( weapon );

			const auto target_token = detail::make_subclass_token( selected_knife_def->def_index );
			const auto current_subclass = memory::read<std::uint32_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) );
			const auto current_pk = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );

			// ⚠️ wear/seed/stattrak entram na comparacao: so o paint kit fazia mudar
			// esses valores no menu bater como "ja aplicado" e nunca reaplicar.
			const auto current_seed = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ) );
			const auto current_wear = memory::read<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ) );
			const auto current_stattrak = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ) );

			const auto colors_match = ( this->m_last_custom_colors == selected_skin->custom_colors )
				&& std::equal( std::begin( this->m_last_colors ), std::end( this->m_last_colors ), std::begin( selected_skin->colors ) )
				&& ( !selected_skin->custom_colors || this->m_last_pattern_generation == paintkit_colors::pattern_generation( ) )
				&& this->m_last_paint_stamp == skin_paint::kit_stamp( selected_skin->paint_kit_id );

			// Mesmo caso das armas: o jogo pode re-inicializar o item view
			// (id_high volta ao real) sem mexer nos fallbacks — a faca voltava
			// ao modelo/skin default ate um respawn ou drop reaplicar.
			// E como nas armas, nao basta id_high: o guard confere TUDO que o
			// apply escreve (def index do view, id_low, account, initialized),
			// senao um reset parcial do jogo passa batido e a skin some.
			const auto current_id_high = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ) );
			const auto current_id_low = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ) );
			const auto current_item_id = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
			const auto current_account = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
			const auto current_initialized = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ) );
			const auto current_disallow_soc = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ) );

			const auto steam_id = memory::read<std::uintptr_t>( local.controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) );
			const auto account_id = static_cast< std::uint32_t >( steam_id & 0xffffffff );

			const auto paint_ok = current_pk == selected_skin->paint_kit_id
				&& current_seed == selected_skin->seed
				&& std::fabs( current_wear - selected_skin->wear ) < 0.0001f
				&& current_stattrak == ( selected_skin->stattrak ? 0 : -1 );

			const auto expected_id = m_remote ? synchronization::item_id(account_id,static_cast<std::uint16_t>(selected_knife_def->def_index)) : detail::k_faux_item_id;
			const auto identity_ok = current_id_high == static_cast<std::uint32_t>(expected_id >> 32)
				&& current_id_low == static_cast<std::uint32_t>(expected_id)
				&& current_item_id == expected_id
				&& current_account == account_id
				&& current_initialized
				&& current_disallow_soc;

			const auto model_ok = current_def_index == static_cast< std::uint16_t >( selected_knife_def->def_index )
				&& current_subclass == target_token && this->m_model_ready
				// custom weapon model por cima da faca e nosso tambem: sem isto os
				// dois brigavam pelo SetModel a cada frame
				&& ( detail::knife_model_matches( weapon, this->m_model_path.c_str( ) ) || g_weapon_models.owns( weapon ) )
				&& memory::safe_read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ).value_or( 0 );

			// Sticker/chaveiro moram na lista de atributos do item view — nenhum
			// dos fallbacks acima os enxerga. Sem isto, editar sticker no menu
			// batia como "ja aplicado" e a faca so atualizava no respawn.
			const auto cosmetics_ok = cosmetics::matches( iv, *selected_skin );
			// m_paint_pending: a troca pediu pintura mas ela nao saiu (modelo novo ainda
			// nao pronto, ou rebuild segurado pelo m_material_refresh). Sem isto a
			// selecao ja contava como aplicada e, se as duas facas tinham a MESMA
			// pintura (ex.: Case Hardened nas duas), nada mais diferia -> a faca nova
			// ficava sem skin pra sempre.
			const auto selection_ok = this->m_applied_definition == selected_knife_def->def_index
				&& this->m_applied_skin == *selected_skin && !this->m_paint_pending;

			auto material_lost = false;
			if ( colors_match && paint_ok && identity_ok && model_ok && cosmetics_ok && this->m_overridden
				&& selection_ok && !this->m_material_refresh.pending )
			{
				// Rebuild confirmado (mesma regra das armas, guns.cpp): weapon_update_skin
				// pula o build calado depois de limparmos o material (vazio), e um job
				// que o manager nunca entrega deixa building>0 pra sempre (regen pula,
				// HUD nao copia): faca cinza. Os dois casos remontam — so faca ativa,
				// assentada, 1 s apos o ultimo refresh; sem teto, 1 s entre as 5
				// primeiras e 5 s depois.
				if ( !m_remote && weapon == active_weapon && active_settled && this->m_material_refresh.applied
					&& selected_skin->paint_kit_id > 0 && now - this->m_material_refresh.last >= std::chrono::seconds( 1 ) )
				{
					int live_count{}, building_count{};
					if ( composite_counts( weapon, live_count, building_count ) )
					{
						using clock_point = std::chrono::steady_clock::time_point;
						const auto empty = live_count <= 0 && building_count <= 0;
						if ( building_count > 0 )
						{
							if ( this->m_composite_building_since == clock_point{} ) this->m_composite_building_since = now;
						}
						else
						{
							this->m_composite_building_since = {};
						}
						if ( empty )
						{
							if ( this->m_composite_empty_since == clock_point{} ) this->m_composite_empty_since = now;
						}
						else
						{
							this->m_composite_empty_since = {};
							if ( live_count > 0 ) this->m_material_retries = 0;
						}

						const auto lost = empty && now - this->m_composite_empty_since >= std::chrono::milliseconds( 150 );
						const auto stuck = building_count > 0 && now - this->m_composite_building_since >= std::chrono::seconds( 3 );
						if ( ( lost || stuck ) && now >= this->m_composite_next_try )
						{
							material_lost = true;
							++this->m_material_retries;
							this->m_composite_next_try = now + ( this->m_material_retries <= 5 ? std::chrono::seconds( 1 ) : std::chrono::seconds( 5 ) );
							if ( this->m_material_retries <= 5 || this->m_material_retries % 10 == 0 )
							{
								logging::console::print( xs( "[changer] knife composite {} def={} handle={:#x} live={} building={} retry={} attrs={}\n" ),
									lost ? "empty" : "stuck", current_def_index, handle, live_count, building_count,
									this->m_material_retries, cosmetics::attribute_count( iv ) );
							}
						}
					}
				}

				if ( !material_lost )
				{
					break;
				}
			}

			const auto first_apply = !this->m_overridden;
			// A network definition/subclass correction alone is not a paint edit.
			// In particular, do not send PostDataUpdate every 300 ms just because
			// the server still owns the original knife definition.
			const auto material_change = first_apply || !selection_ok || material_lost;
			const auto do_rebuild = this->m_material_refresh.request( std::chrono::steady_clock::now( ), material_change,
				!identity_ok || !paint_ok || !cosmetics_ok );
			if ( do_rebuild ) mark_update_pending( update_source::knives );

			if ( this->m_overridden && ( !identity_ok || !paint_ok || !model_ok ) )
			{
				const auto now = std::chrono::steady_clock::now( );
				if ( now - this->m_last_drift_log > std::chrono::seconds( 1 ) )
				{
					this->m_last_drift_log = now;
					logging::console::print(
						xs( "[changer] knife drift def={} sub={:#x} pk={} seed={} wear={} st={} idhi={:#x} rebuild={}\n" ),
						current_def_index, current_subclass, current_pk, current_seed, current_wear, current_stattrak,
						current_id_high, do_rebuild );
				}
			}

			const auto painted = this->apply( weapon, iv, selected_knife_def, selected_skin, account_id, active_weapon, local.pawn, !model_ok || first_apply, do_rebuild );
			if ( painted ) this->m_paint_pending = false;
			else if ( material_change ) this->m_paint_pending = true;
			break;
		}

		if ( this->m_overridden && this->m_model_ready && this->m_tracked_handle )
		{
			this->enforce_mesh_group( local.pawn, active_handle );
		}

		if ( active_handle != this->m_last_active_handle )
		{
			this->m_last_active_handle = active_handle;

			if ( this->m_overridden && active_weapon )
			{
				const auto iv = active_weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
				const auto def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
				const auto def = g_econ_item_system.find_def( static_cast< std::int16_t >( def_index ) );

				if ( def && def->category == econ_item_system::item_category::knife )
				{
					const auto paint_kit_id = memory::read<int>( active_weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );
					const auto pk = g_econ_item_system.find_paint_kit( paint_kit_id );
					this->update_view_model( local.pawn, pk );
				}
			}
		}
	}

	void knives::capture_original( std::uintptr_t weapon, std::uintptr_t iv )
	{
		if ( this->m_original.captured )
		{
			return;
		}

		this->m_original.def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
		this->m_original.item_id = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
		this->m_original.id_high = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ) );
		this->m_original.id_low = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ) );
		this->m_original.account_id = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
		this->m_original.initialized = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ) );
		this->m_original.disallow_soc = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ) );
		this->m_original.paint_kit = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );
		this->m_original.seed = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ) );
		this->m_original.wear = memory::read<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ) );
		this->m_original.stattrak = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ) );
		this->m_original.captured = true;
	}

	void knives::stamp( std::uintptr_t weapon, std::uintptr_t iv, const econ_item_system::item_def* def, const settings::changer::applied_skin* skin, std::uint32_t account_id )
	{
        const auto id=m_remote?synchronization::item_id(account_id,static_cast<std::uint16_t>(def->def_index)):detail::k_faux_item_id;
		memory::write<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ), static_cast< std::uint16_t >( def->def_index ) );
		memory::write<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), id );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), static_cast<std::uint32_t>(id >> 32) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), static_cast<std::uint32_t>(id) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), account_id );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), true );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ), true );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), true );

		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ), skin->paint_kit_id );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ), skin->seed );
		memory::write<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ), skin->wear );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ), skin->stattrak ? 0 : -1 );
	}

	bool knives::apply( std::uintptr_t weapon, std::uintptr_t iv, const econ_item_system::item_def* def, const settings::changer::applied_skin* skin, std::uint32_t account_id, std::uintptr_t active_weapon, std::uintptr_t pawn, bool rebuild_model, bool rebuild_paint )
	{
		auto painted{ false };
		this->m_pending_hud_iv = 0;
		this->stamp( weapon, iv, def, skin, account_id );
		cosmetics::apply( iv, *skin );

		if ( rebuild_model )
		{
			this->update_model( weapon, iv, static_cast< std::uint16_t >( def->def_index ) );
		}

		if ( rebuild_paint && this->m_model_ready )
		{
			const auto pk = g_econ_item_system.find_paint_kit( skin->paint_kit_id );
			this->rebuild_paint( weapon, active_weapon, pawn, pk );
			this->schedule_hud_clear( iv );
			this->m_material_refresh.complete( std::chrono::steady_clock::now( ) );
			painted = true;
		}

		this->m_last_custom_colors = skin->custom_colors;
		std::copy( std::begin( skin->colors ), std::end( skin->colors ), std::begin( this->m_last_colors ) );
		this->m_last_pattern_generation = paintkit_colors::pattern_generation( );
		this->m_last_paint_stamp = skin_paint::kit_stamp( skin->paint_kit_id );

		this->m_overridden = true;
		this->m_applied_definition = static_cast<std::uint16_t>( def->def_index );
		this->m_applied_skin = *skin;
		return painted;
	}

	void knives::restore( std::uintptr_t weapon, std::uintptr_t iv, std::uintptr_t active_weapon, std::uintptr_t pawn )
	{
		if ( !this->m_overridden || !this->m_original.captured )
		{
			return;
		}

		this->m_pending_hud_iv = 0;

		memory::write<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ), this->m_original.def_index );
		memory::write<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), this->m_original.item_id );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), this->m_original.id_high );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), this->m_original.id_low );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), this->m_original.account_id );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), this->m_original.initialized );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), this->m_original.disallow_soc );

		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ), this->m_original.paint_kit );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ), this->m_original.seed );
		memory::write<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ), this->m_original.wear );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ), this->m_original.stattrak );

		const auto pk = g_econ_item_system.find_paint_kit( this->m_original.paint_kit );

		this->update_model( weapon, iv, this->m_original.def_index );
		if ( !this->m_model_ready ) return; // Keep the original snapshot for a retry.
		this->rebuild_paint( weapon, active_weapon, pawn, pk );
		this->schedule_hud_clear( iv );

		this->m_overridden = false;
		this->m_original = {};
		this->m_material_refresh = {};
		this->m_model_ready = false;
		this->m_applied_definition = 0;
	}

	void knives::update_model( std::uintptr_t weapon, std::uintptr_t iv, std::uint16_t def_index )
	{
		this->m_inspection_progress = {};
		this->m_model_ready = false;
		const auto token = detail::make_subclass_token( static_cast< std::int16_t >( def_index ) );

		const auto subclass = weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash );
		const bool subclass_changed = memory::safe_read<std::uint32_t>( subclass ).value_or( 0 ) != token
			|| !memory::safe_read<std::uintptr_t>( subclass + 0x8 ).value_or( 0 );
		if ( subclass_changed )
		{
			const auto update_subclass = PATTERN( patterns::weapon_get_viewmodel );
			if ( !update_subclass ) return;
			memory::write<std::uint32_t>( subclass, token );
			// This is a subclass notification, NOT a getter. The native callback
			// can delete/recreate the HUD model. Never call it for item-ID drift.
			memory::call<void>( update_subclass, weapon );
		}

		const auto get_path = PATTERN( patterns::weapon_get_model_path );
		const auto set_model = PATTERN( patterns::set_player_model );
		if ( !get_path || !set_model ) return;
		const auto model_path = memory::call<const char*>( get_path, iv );
		char target[512]{};
		bool model_changed = false;
		if ( memory::safe_string( model_path, target, sizeof( target ) ) && target[0] )
		{
			model_changed = !detail::knife_model_matches( weapon, target );
			this->m_material_refresh.pending |= model_changed;
			if ( model_changed )
				memory::call<void>( set_model, weapon, target );
			this->m_model_ready = detail::knife_model_matches( weapon, target )
				&& memory::safe_read<std::uintptr_t>( subclass + 0x8 ).value_or( 0 );
			if ( this->m_model_ready ) this->m_model_path = target;
		}
		const auto now = std::chrono::steady_clock::now( );
		if ( ( subclass_changed || model_changed || !this->m_model_ready ) && now - this->m_last_model_log >= std::chrono::seconds( 1 ) )
		{
			this->m_last_model_log = now;
			logging::console::print( xs( "[changer] knife model def={} subclass_notify={} set_model={} ready={} remote={}\n" ),
				def_index, subclass_changed, model_changed, this->m_model_ready, m_remote );
		}
	}

	void knives::rebuild_paint( std::uintptr_t weapon, std::uintptr_t active_weapon, std::uintptr_t pawn, const econ_item_system::paint_kit* pk )
	{
		const auto is_legacy = pk && pk->legacy_model;
		const auto mesh_group = is_legacy ? std::uint64_t{ 2 } : std::uint64_t{ 1 };

		// Chave nova no cache do composite (ver guns::rebuild_paint).
		{
			const auto iv = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			g_paintkit_colors.bump_build_generation( memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ) );
		}

		if ( weapon == active_weapon )
		{
			this->update_view_model( pawn, pk );
		}

		const auto weapon_scene_node = memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( weapon_scene_node )
		{
			if ( const auto set_mask = PATTERN( patterns::weapon_set_mesh_group_mask ) )
			{
				memory::call<void>( set_mask, weapon_scene_node, mesh_group );
			}
		}

		if ( const auto update_comp = PATTERN( patterns::weapon_update_composite_material ) )
		{
			memory::call<void>( update_comp, weapon + 0x610, true );
		}

		memory::call_vfunc<void>( weapon, 10, 1 );

		if ( const auto update_skin = PATTERN( patterns::weapon_update_skin ) )
		{
			memory::call<void>( update_skin, weapon, true );
		}
	}

	// ⚠️ Kit legacy (use_legacy_model: Case Hardened 44, Crimson Web, Blue Steel,
	// Marble Fade, Tiger Tooth...) so aparece com o mesh group body_legacy
	// (mascara 2). O SetModel do CModelState (client sub_180AC34F0, RE
	// 2026-10-04) sobrescreve m_MeshGroupMask com 0x8000000000000000 (default
	// do modelo = body, mascara 1) — o mesmo campo que weapon_set_mesh_group_mask
	// grava (sub_180AC3F90, node+0x348). Na troca de tipo de faca o rebuild_paint
	// roda no MESMO frame do SetModel da faca, mas o C_CS2HudModelWeapon e
	// entidade separada e so recebe o modelo novo depois: a mascara 2 que
	// pusemos nele morre e a faca em primeira pessoa fica com o body sem skin.
	// Kit nao-legacy usa mascara 1 = default, por isso so os legacy quebravam.
	// Nada reaplicava (selecao/pintura/identidade continuam "ok"). Aqui confere
	// a mascara todo frame e so chama o setter quando diverge, e so em node que
	// ja mostra o modelo da faca (custom weapon model fica de fora sozinho).
	// ⚠️ CORRECAO 2026-10-04 (Source2Viewer no weapon_knife_bayonet.vmdl_c): faca
	// do CS2 tem UMA malha so (nome "body_legacy"), m_meshGroups = [] e
	// m_nDefaultMeshGroupMask = 0xFFFFFFFFFFFFFFFF — a mascara nao escolhe UV
	// nenhuma em faca e NAO era a causa da skin sumir. A causa real era o cache
	// do composite sem o modelo na chave (ver amphs_model_key em
	// paintkit_colors.cpp). Isto fica so como diagnostico/inofensivo.
	void knives::enforce_mesh_group( std::uintptr_t pawn, std::uint32_t active_handle )
	{
		const auto set_mask = PATTERN( patterns::weapon_set_mesh_group_mask );
		const auto node_offset = SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash );
		const auto state_offset = SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
		const auto mask_offset = SCHEMA( "CModelState", "m_MeshGroupMask"_hash );
		if ( !set_mask || !node_offset || !state_offset || !mask_offset || this->m_model_path.empty( ) )
		{
			return;
		}

		const auto weapon = systems::g_entities.lookup( this->m_tracked_handle );
		if ( !weapon )
		{
			return;
		}

		const auto pk = g_econ_item_system.find_paint_kit( this->m_applied_skin.paint_kit_id );
		const auto desired = ( pk && pk->legacy_model ) ? std::uint64_t{ 2 } : std::uint64_t{ 1 };

		const auto fix = [ & ]( std::uintptr_t entity, const char* what )
		{
			const auto model_ok = entity && detail::knife_model_matches( entity, this->m_model_path.c_str( ) );
			const auto node = entity ? memory::safe_read<std::uintptr_t>( entity + node_offset ).value_or( 0 ) : 0;
			const auto mask = node ? memory::safe_read<std::uint64_t>( node + state_offset + mask_offset ) : std::nullopt;

			// diagnostico (1x/s por entidade): o fix nao logava nada em jogo e a skin
			// seguia sumindo -> ver o que a mascara realmente vale
			{
				auto& last = what[ 0 ] == 'w' ? this->m_last_mesh_diag_world : this->m_last_mesh_diag_hud;
				const auto now = std::chrono::steady_clock::now( );
				if ( now - last >= std::chrono::seconds( 1 ) )
				{
					last = now;
					// HUD (C_CS2HudModelWeapon) tambem e C_BaseModelEntity: owner de composite
					// proprio em +0x610, mesmos contadores. O HUD copia o material da arma
					// (client sub_1810CDCD0) quando a arma tem vivo>0 e nenhum build.
					int live{ -1 }, building{ -1 };
					( void ) composite_counts( entity, live, building );
					logging::console::print( xs( "[changer] knife mesh diag {} def={} pk={} legacy={} model_ok={} node={:#x} mask={:#x} desired={:#x} live={} building={}\n" ),
						what, this->m_applied_definition, this->m_applied_skin.paint_kit_id, pk && pk->legacy_model, model_ok, node,
						mask ? *mask : 0ull, desired, live, building );
				}
			}

			if ( !model_ok || !node || !mask || *mask == desired )
			{
				return;
			}

			// bit 63 = mascara "padrao do modelo" que o SetModel deixa. Ela pode ficar
			// assim pra sempre (o fix anterior esperava e nunca corrigia): com o
			// modelo da faca pronto, corrige tambem.
			if ( ( *mask & 0x8000000000000000ull ) && !this->m_model_ready )
			{
				return;
			}

			memory::call<void>( set_mask, node, desired );
			// A pintura da troca saiu no MESMO frame do SetModel, com a mascara ainda
			// errada (log: 0xffffffffffffffff -> 0x2 ~50 ms depois) -> o composite do kit
			// legacy ficava montado pra parte errada e a faca seguia sem skin. Mascara
			// corrigida = pinta de novo (selection_ok cai via m_paint_pending).
			this->m_paint_pending = true;

			const auto now = std::chrono::steady_clock::now( );
			if ( now - this->m_last_mesh_log >= std::chrono::seconds( 1 ) )
			{
				this->m_last_mesh_log = now;
				logging::console::print( xs( "[changer] knife mesh group {} def={} pk={} mask={:#x} -> {:#x} remote={}\n" ),
					what, this->m_applied_definition, this->m_applied_skin.paint_kit_id, *mask, desired, m_remote );
			}
		};

		fix( weapon, "world" );

		// HUD so da faca ativa, e so o(s) HUD(s) LIGADO(s) a ela (+0x520, mesmo
		// offset do weapon_models/skin_effects): no swap ha dois HUDs e o
		// "primeiro filho" pode ser o da arma que esta saindo.
		if ( m_remote || active_handle != this->m_tracked_handle )
		{
			return;
		}

		constexpr std::ptrdiff_t k_world_weapon_handle{ 0x520 };
		const auto arms_handle = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 );
		const auto arms = arms_handle ? systems::g_entities.lookup( arms_handle ) : 0;
		const auto arms_node = arms ? memory::safe_read<std::uintptr_t>( arms + node_offset ).value_or( 0 ) : 0;
		if ( !arms_node )
		{
			return;
		}

		auto child = memory::safe_read<std::uintptr_t>( arms_node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) ).value_or( 0 );
		for ( auto guard = 0; child > 0x10000 && guard < 64; ++guard )
		{
			const auto owner = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
			if ( owner > 0x10000 )
			{
				const auto name = systems::g_entities.get_schema_name( owner );
				if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash
					&& memory::safe_read<std::uint32_t>( owner + k_world_weapon_handle ).value_or( 0 ) == this->m_tracked_handle )
				{
					fix( owner, "hud" );
				}
			}

			child = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) ).value_or( 0 );
		}
	}

	void knives::update_view_model( std::uintptr_t pawn, const econ_item_system::paint_kit* pk )
	{
        if (m_remote) return;
		const auto view_model = this->find_hud_model_weapon( pawn );
		if ( !view_model )
		{
			return;
		}

		const auto view_model_scene_node = memory::read<std::uintptr_t>( view_model + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !view_model_scene_node )
		{
			return;
		}

		const auto is_legacy = pk && pk->legacy_model;
		memory::call<void>( PATTERN( patterns::weapon_set_mesh_group_mask ), view_model_scene_node, is_legacy ? std::uint64_t{ 2 } : std::uint64_t{ 1 } );
	}

	std::uintptr_t knives::find_hud_model_weapon( std::uintptr_t pawn )
	{
		const auto arms_handle = memory::read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) );
		if ( !arms_handle )
		{
			return 0;
		}

		const auto arms = systems::g_entities.lookup( arms_handle );
		if ( !arms )
		{
			return 0;
		}

		const auto arms_scene_node = memory::read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !arms_scene_node )
		{
			return 0;
		}

		auto child = memory::read<std::uintptr_t>( arms_scene_node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) );
		while ( child && child > 0x10000 )
		{
			const auto owner = memory::read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) );
			if ( owner && owner > 0x10000 )
			{
				const auto name = systems::g_entities.get_schema_name( owner );
				if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash )
				{
					return owner;
				}
			}

			child = memory::read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) );
		}

		return 0;
	}

	void knives::clear_hud_icon( std::uintptr_t iv )
	{
		const auto invalidate = PATTERN( patterns::econ_item_view_invalidate_description );
		if ( iv && invalidate )
		{
			memory::call<void>( invalidate, iv );
		}
	}

	void knives::schedule_hud_clear( std::uintptr_t iv )
	{
        if (m_remote) return;
		this->clear_hud_icon( iv );
		this->m_pending_hud_iv = 0;
	}

	void knives::process_hud_clear( )
	{
		this->m_pending_hud_iv = 0;
	}

} // namespace features::changer
