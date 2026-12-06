#include <pch/pch.hpp>

#include "../custom_pet.hpp"

#include <core/settings.hpp>
#include <core/resources/particles/petfx_thumbs.hpp>
#include <core/resources/particles/petfx_rig.hpp>
#ifndef AMPHS_PREVIEW
#include <core/features/changer/player_model.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <span>

#include <shellapi.h>
#include <wrl/client.h>

// Card do menu (miniatura renderizada de cada pet, tools/petfx) + modelos
// proprios em <csgo>\custom_pets. O pet de verdade e 3D (impl/pet_rig.cpp).

namespace features::misc::custom_pet {

	namespace {

		namespace thumbs = resources::particles::petfx_thumbs;
		static_assert( std::size( thumbs::k_thumbs ) == std::size( k_builtin_names ) + ( PETFX_HAS_MONSTERS ? std::size( k_monster_names ) : 0 ),
			"miniaturas fora de ordem com k_builtin_names + k_monster_names (rodar tools/petfx/generate.py --build)" );

		std::mutex g_status_mtx{};
		std::string g_status{};
		std::vector<std::string> g_models{};
		bool g_models_scanned{};

		// so a thread do present mexe (menu)
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> g_thumb_srv[ std::size( thumbs::k_thumbs ) ]{};
		bool g_thumb_failed[ std::size( thumbs::k_thumbs ) ]{};

		void set_status( std::string s )
		{
			std::lock_guard lock( g_status_mtx );
			g_status = std::move( s );
		}

		std::string models_root( )
		{
#ifndef AMPHS_PREVIEW
			return features::changer::player_model::csgo_root( );
#else
			return {};
#endif
		}

		float seconds( )
		{
			static const auto epoch = std::chrono::steady_clock::now( );
			return std::chrono::duration<float>( std::chrono::steady_clock::now( ) - epoch ).count( );
		}

		ID3D11ShaderResourceView* thumb( int idx )
		{
			if ( idx < 0 || idx >= static_cast< int >( std::size( thumbs::k_thumbs ) ) || g_thumb_failed[ idx ] ) return nullptr;
			if ( !g_thumb_srv[ idx ] )
			{
				const auto& t = thumbs::k_thumbs[ idx ];
				g_thumb_srv[ idx ] = xdraw::load_texture( std::span{ reinterpret_cast< const std::byte* >( t.data ), t.size } );
				g_thumb_failed[ idx ] = !g_thumb_srv[ idx ];
			}
			return g_thumb_srv[ idx ].Get( );
		}

	} // namespace

	const std::vector<std::string>& custom_models( )
	{
		if ( !g_models_scanned ) refresh_custom_models( );
		return g_models;
	}

	// <csgo>/custom_pets/**/*.vmdl_c -> "custom_pets/.../x.vmdl" (caminho do engine)
	void refresh_custom_models( )
	{
		g_models_scanned = true;
		g_models.clear( );
		const auto root = models_root( );
		if ( root.empty( ) ) return;
		std::error_code ec{};
		const std::filesystem::path base = std::filesystem::path{ root } / "custom_pets";
		std::filesystem::create_directories( base, ec );
		for ( auto it = std::filesystem::recursive_directory_iterator( base, ec ); !ec && it != std::filesystem::recursive_directory_iterator( ); it.increment( ec ) )
		{
			if ( !it->is_regular_file( ec ) ) continue;
			const auto name = it->path( ).filename( ).string( );
			if ( name.size( ) < 8 || name.compare( name.size( ) - 7, 7, ".vmdl_c" ) != 0 ) continue;
			auto rel = std::filesystem::relative( it->path( ), root, ec ).generic_string( );
			if ( ec || rel.empty( ) ) continue;
			rel.resize( rel.size( ) - 2 );
			g_models.push_back( std::move( rel ) );
			if ( g_models.size( ) >= 512 ) break;
		}
		std::sort( g_models.begin( ), g_models.end( ) );
		set_status( std::to_string( g_models.size( ) ) + " model(s) in custom_pets" );
	}

	void open_custom_folder( )
	{
		const auto root = models_root( );
		if ( root.empty( ) ) return;
		std::error_code ec{};
		const auto dir = std::filesystem::path{ root } / "custom_pets";
		std::filesystem::create_directories( dir, ec );
		ShellExecuteW( nullptr, L"open", dir.wstring( ).c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
		g_models_scanned = false;
	}

	std::string status( )
	{
		std::lock_guard lock( g_status_mtx );
		return g_status;
	}

#ifdef AMPHS_PREVIEW
	// o pet 3D (impl/pet_rig.cpp) so existe na DLL
	void on_frame_stage_notify( ) {}
	void on_level_shutdown( ) {}
	void place_here( ) {}
	void on_render( xdraw::draw_list& ) {}
#endif

	void draw_preview( xdraw::draw_list& dl, float x, float y, float w, float h )
	{
		const auto& cfg = settings::g_misc.m_custom_pet;
#ifdef AMPHS_PREVIEW
		// teste: AMPHS_PREVIEW_PET=<indice> (fofos primeiro, depois monstros)
		static const bool s_env_pet = [ ]( ) {
			char b[ 8 ]{};
			if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_PET", b, sizeof( b ) ) == 0 ) return false;
			auto& c = settings::g_misc.m_custom_pet;
			const int i = std::atoi( b );
			if ( i < k_builtin_count ) { c.source.value = 0; c.builtin.value = std::max( i, 0 ); }
			else { c.source.value = 1; c.monster.value = std::min( i - k_builtin_count, k_monster_count - 1 ); }
			return true;
		}( );
		( void )s_env_pet;
#endif
		int src = std::clamp( cfg.source.value, 0, 2 );
		if ( !PETFX_HAS_MONSTERS && src == 1 ) src = 0;
		const int idx = src == 0 ? std::clamp( cfg.builtin.value, 0, k_builtin_count - 1 )
			: src == 1 ? k_builtin_count + std::clamp( cfg.monster.value, 0, k_monster_count - 1 ) : -1;

		dl.push_clip( x, y, w, h );
		if ( const auto srv = thumb( idx ) )
		{
			// miniatura com respiracao/quique e sombra (o 3D de verdade anima no jogo)
			const float t = seconds( ) * std::clamp( cfg.anim_speed.value, 0.1f, 4.0f );
			const float side = std::min( h * 0.95f, w * 0.8f );
			const float hop = std::fabs( std::sin( t * 2.2f ) ) * side * 0.05f;
			const float squash = 1.0f + std::sin( t * 4.4f ) * 0.015f;
			const float cx = x + w * 0.5f;
			const float base = y + h - 8.0f;
			const float sw = side * squash, sh = side / squash;
			dl.circle_filled( cx, base - 2.0f, side * 0.24f * ( 1.0f - hop / side ), xdraw::color{ 0, 0, 0, 60 } );
			dl.image( cx - sw * 0.5f, base - sh - hop + side * 0.04f, sw, sh, srv );
		}
		else
		{
			const char* msg = src == 2 ? "your model (3d in game)" : "no preview";
			const auto [ tw, th ] = xdraw::measure_text( msg );
			dl.text( std::floor( x + ( w - tw ) * 0.5f ), std::floor( y + ( h - th ) * 0.5f ), msg, { 160, 160, 170, 255 } );
		}
		dl.pop_clip( );
	}

} // namespace features::misc::custom_pet
