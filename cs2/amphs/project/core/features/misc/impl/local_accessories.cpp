#include <pch/pch.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/misc/local_accessories.hpp>
#include <core/features/changer/synchronization.hpp>
#include <core/features/changer/sync_protocol.hpp>
#include <utilities/memory/memory.hpp>
#include <chrono>

namespace features::misc {

	namespace local_accessory_detail {

		float bounded( float value, float fallback, float low, float high )
		{
			return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
		}

		struct fit_values { float scale, height, forward, side, pitch, yaw, roll; };

		client_props::transform placement( const fit_values& cfg );

		client_props::transform placement( const settings::esp::local_accessories::fit& cfg )
		{
			return placement( fit_values{ cfg.scale.value, cfg.height.value, cfg.forward.value, cfg.side.value, cfg.pitch.value, cfg.yaw.value, cfg.roll.value } );
		}

		client_props::transform placement( const changer::synchronization::accessory_fit& f )
		{
			return placement( fit_values{ f.scale, f.height, f.forward, f.side, f.pitch, f.yaw, f.roll } );
		}

		client_props::transform placement( const fit_values& cfg )
		{
			client_props::transform xf{};
			xf.scale = bounded( cfg.scale, 1.0f, 0.25f, 3.0f );
			// Installed SAS/Phoenix MDAT: clip_limit is head_0 + (7,6,0),
			// with identity rotation. Head axes are up/forward/side. Cancel
			// that offset, then position in the animated head's own frame.
			xf.pos[0] = bounded( cfg.height, 0.0f, -15.0f, 15.0f ) - 7.0f;
			xf.pos[1] = bounded( cfg.forward, 0.0f, -15.0f, 15.0f ) - 6.0f;
			xf.pos[2] = bounded( cfg.side, 0.0f, -15.0f, 15.0f );

			const auto half = std::numbers::pi_v<float> / 360.0f;
			const auto pitch = bounded( cfg.pitch, 0.0f, -180.0f, 180.0f ) * half;
			const auto yaw = bounded( cfg.yaw, 0.0f, -180.0f, 180.0f ) * half;
			const auto roll = bounded( cfg.roll, 0.0f, -180.0f, 180.0f ) * half;
			const auto cp = std::cos( pitch ), sp = std::sin( pitch );
			const auto cy = std::cos( yaw ), sy = std::sin( yaw );
			const auto cr = std::cos( roll ), sr = std::sin( roll );
			const float x = sr * cp * cy - cr * sp * sy;
			const float y = cr * sp * cy + sr * cp * sy;
			const float z = cr * cp * sy - sr * sp * cy;
			const float w = cr * cp * cy + sr * sp * sy;
			// Inverse of the native head bind rotation, (0.5,0.5,0.5,-0.5).
			// Thus these Z-up, X-forward props start upright on a neutral head.
			xf.quat[0] = 0.5f * ( x + w + z - y );
			xf.quat[1] = 0.5f * ( y - z + w + x );
			xf.quat[2] = 0.5f * ( z + y - x + w );
			xf.quat[3] = 0.5f * ( w - x - y - z );
			return xf;
		}

	} // namespace local_accessory_detail

	void local_accessories::clear( rig& r )
	{
		client_props::remove( r.hat.handle );
		client_props::remove( r.eyewear.handle );
		r = {};
	}

	void local_accessories::clear_remote( )
	{
		for ( auto& [ id, r ] : m_remote )
			clear( r );
		m_remote.clear( );
	}

	void local_accessories::sync( slot& state, std::uintptr_t parent, int index, const char* model, const client_props::transform& xf )
	{
		auto prop = client_props::resolve( state.handle );
		if ( state.index != index || !model )
		{
			client_props::remove( state.handle );
			state = {};
			prop = 0;
		}
		if ( !model ) return;
		const auto now = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		if ( !prop )
		{
			if ( now < state.retry_ms ) return;
			state.index = index;
			state.retry_ms = now + 1000;
			state.handle = client_props::spawn( parent, model, "clip_limit" );
			prop = client_props::resolve( state.handle );
		}
		if ( prop && !client_props::place( prop, parent, "clip_limit", xf ) )
		{
			// Missing attachment or retired skeleton: never leave a floating prop.
			client_props::remove( state.handle );
			state.retry_ms = now + 1000;
		}
	}

	bool local_accessories::update( rig& r, std::uintptr_t pawn, int hat, int eyewear, const client_props::transform& hat_xf, const client_props::transform& eyewear_xf )
	{
		const auto parent = client_props::full_handle( pawn );
		const auto model = client_props::model_name( pawn );
		if ( parent == client_props::invalid_handle || client_props::resolve( parent ) != pawn || model.empty( ) )
		{
			clear( r );
			return false;
		}
		if ( parent != r.parent || model != r.model )
		{
			clear( r );
			r.parent = parent;
			r.model = model;
		}
		hat = std::clamp( hat, 0, static_cast<int>( std::size( accessory_models::hats ) ) - 1 );
		eyewear = std::clamp( eyewear, 0, static_cast<int>( std::size( accessory_models::eyewear ) ) - 1 );
		sync( r.hat, pawn, hat, accessory_models::hats[hat], hat_xf );
		sync( r.eyewear, pawn, eyewear, accessory_models::eyewear[eyewear], eyewear_xf );
		return true;
	}

	// Synced peers' hats/eyewear, as they published them. Only other amphs
	// users with synchronization on see these; the server never does.
	void local_accessories::update_remote( )
	{
		const auto local = systems::g_local.get( );
		if ( !settings::g_misc.synchronization.value || !local.controller || !systems::g_view.has_camera( ) || systems::g_local.is_in_cinematic( ) )
		{
			clear_remote( );
			return;
		}
		std::unordered_set<std::uint64_t> live;
		for ( const auto& controller : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !controller.ptr || controller.ptr == local.controller ) continue;
			const auto sid = memory::safe_read<std::uint64_t>( controller.ptr + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) ).value_or( 0 );
			changer::synchronization::accessories acc{};
			if ( !sid || !changer::synchronization::peer_accessories( sid, acc ) ) continue;
			const auto handle = memory::safe_read<std::uint32_t>( controller.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
			const auto pawn = systems::g_entities.lookup( handle );
			if ( !pawn ) continue;
			const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( ( team != 2 && team != 3 ) || memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 ) continue;
			// Out of PVS the pawn stops animating; a prop there would hang in the air.
			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node || memory::safe_read<bool>( node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( true ) ) continue;
			if ( update( m_remote[ sid ], pawn, acc.hat, acc.eyewear,
				local_accessory_detail::placement( acc.hat_fit ), local_accessory_detail::placement( acc.eyewear_fit ) ) )
				live.insert( sid );
		}
		for ( auto it = m_remote.begin( ); it != m_remote.end( ); )
		{
			if ( live.contains( it->first ) ) { ++it; continue; }
			clear( it->second );
			it = m_remote.erase( it );
		}
	}

	void local_accessories::on_frame_stage_notify( )
	{
		update_remote( );
		const auto& cfg = settings::g_esp.m_local_accessories;
		const auto local = systems::g_local.get( );
		if ( !cfg.enabled.value || !local.is_alive || !local.pawn || local.team < 2
			|| !settings::g_misc.m_camera.external_view( ) || !systems::g_view.has_camera( )
			|| systems::g_local.is_in_cinematic( ) )
		{
			clear( m_local );
			return;
		}
		update( m_local, local.pawn, cfg.hat.value, cfg.eyewear.value,
			local_accessory_detail::placement( cfg.hat_fit ), local_accessory_detail::placement( cfg.eyewear_fit ) );
	}

	void local_accessories::on_level_shutdown( )
	{
		clear( m_local );
		clear_remote( );
	}

} // namespace features::misc
