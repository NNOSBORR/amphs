#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>

#include "../exposure.hpp"

namespace features::world::exposure {

	namespace {

		struct fields
		{
			int min_log{};
			int max_log{};
			int min{};
			int max{};
			int control{};

			[[nodiscard]] bool valid( ) const { return min_log && max_log && min && max && control; }
		};

		struct original
		{
			std::uintptr_t volume{};
			float min_log{};
			float max_log{};
			float min{};
			float max{};
			bool control{};
		};

		// Um mapa tem poucos volumes; a camera aponta pra 1..3.
		constexpr std::size_t k_max_volumes{ 8 };
		std::array<original, k_max_volumes> g_originals{};
		std::size_t g_count{};
		bool g_logged_missing{};

		[[nodiscard]] const fields& offsets( )
		{
			static const fields f{
				SCHEMA( "C_PostProcessingVolume", "m_flMinLogExposure"_hash ),
				SCHEMA( "C_PostProcessingVolume", "m_flMaxLogExposure"_hash ),
				SCHEMA( "C_PostProcessingVolume", "m_flMinExposure"_hash ),
				SCHEMA( "C_PostProcessingVolume", "m_flMaxExposure"_hash ),
				SCHEMA( "C_PostProcessingVolume", "m_bExposureControl"_hash ),
			};
			return f;
		}

		[[nodiscard]] bool sane( float v ) { return std::isfinite( v ) && v > 0.001f && v < 64.0f; }

		// Primeira vez que o volume e travado: guarda os valores do mapa.
		[[nodiscard]] const original* remember( std::uintptr_t volume, const fields& f )
		{
			for ( std::size_t i = 0; i < g_count; ++i )
			{
				if ( g_originals[ i ].volume == volume ) return &g_originals[ i ];
			}
			if ( g_count >= g_originals.size( ) ) return nullptr;

			const auto min_log = memory::safe_read<float>( volume + f.min_log );
			const auto max_log = memory::safe_read<float>( volume + f.max_log );
			const auto min = memory::safe_read<float>( volume + f.min );
			const auto max = memory::safe_read<float>( volume + f.max );
			const auto control = memory::safe_read<bool>( volume + f.control );
			if ( !min_log || !max_log || !min || !max || !control ) return nullptr;

			auto& slot = g_originals[ g_count++ ];
			slot = { volume, *min_log, *max_log, *min, *max, *control };
			return &slot;
		}

		void write( std::uintptr_t volume, const fields& f, float min_log, float max_log, float min, float max, bool control )
		{
			(void) memory::safe_write<float>( volume + f.min_log, min_log );
			(void) memory::safe_write<float>( volume + f.max_log, max_log );
			(void) memory::safe_write<float>( volume + f.min, min );
			(void) memory::safe_write<float>( volume + f.max, max );
			(void) memory::safe_write<bool>( volume + f.control, control );
		}

		void restore_all( )
		{
			const auto& f = offsets( );
			if ( f.valid( ) )
			{
				for ( std::size_t i = 0; i < g_count; ++i )
				{
					const auto& o = g_originals[ i ];
					write( o.volume, f, o.min_log, o.max_log, o.min, o.max, o.control );
				}
			}
			g_count = 0;
		}

		void lock( std::uintptr_t volume, const fields& f, float factor )
		{
			const auto* o = remember( volume, f );
			if ( !o ) return;

			// Exposicao de cena clara do mapa (o piso que a auto-exposicao usa
			// num dia aberto); sem controle de exposicao no mapa, 1 = neutro.
			const auto base = o->control && sane( o->min ) ? o->min : 1.0f;
			const auto value = std::clamp( base * factor, 0.01f, 16.0f );
			const auto log_value = std::log2( value );
			write( volume, f, log_value, log_value, value, value, true );
		}

	} // namespace

	void on_frame_stage( )
	{
		const auto& scene = settings::g_world.m_scene;
		// Nightmode sem exposure do usuario: trava em 2^-0.5 (compensation -0.5
		// do neverwin) — senao a auto-exposicao clareia o mundo escurecido de volta.
		const auto night = scene.nightmode.value && !scene.exposure.value;
		if ( !scene.exposure.value && !night )
		{
			if ( g_count ) restore_all( );
			return;
		}

		const auto& f = offsets( );
		const auto services_offset = SCHEMA( "C_BasePlayerPawn", "m_pCameraServices"_hash );
		const auto active_offset = SCHEMA( "CPlayer_CameraServices", "m_hActivePostProcessingVolume"_hash );
		const auto list_offset = SCHEMA( "CPlayer_CameraServices", "m_PostProcessingVolumes"_hash );
		if ( !f.valid( ) || !services_offset || !active_offset || !list_offset ) return;

		const auto pawn = systems::g_local.get( ).view_pawn( );
		if ( !pawn ) return;
		const auto services = memory::safe_read<std::uintptr_t>( pawn + services_offset ).value_or( 0 );
		if ( !services ) return;

		const auto factor = night ? 0.7071f
			: std::isfinite( scene.exposure_value.value )
			? std::clamp( scene.exposure_value.value, 0.02f, 4.0f )
			: 1.0f;

		// O ativo + todos os da lista: o engine mistura volumes sobrepostos.
		bool any = false;
		if ( const auto handle = memory::safe_read<std::uint32_t>( services + active_offset ); handle && *handle && *handle != 0xffffffffu )
		{
			if ( const auto volume = systems::g_entities.lookup( *handle ) )
			{
				lock( volume, f, factor );
				any = true;
			}
		}

		const auto size = memory::safe_read<int>( services + list_offset ).value_or( 0 );
		const auto data = memory::safe_read<std::uintptr_t>( services + list_offset + 0x8 ).value_or( 0 );
		if ( size > 0 && size <= 16 && data )
		{
			for ( int i = 0; i < size; ++i )
			{
				const auto handle = memory::safe_read<std::uint32_t>( data + static_cast<std::size_t>( i ) * sizeof( std::uint32_t ) );
				if ( !handle || !*handle || *handle == 0xffffffffu ) continue;
				if ( const auto volume = systems::g_entities.lookup( *handle ) )
				{
					lock( volume, f, factor );
					any = true;
				}
			}
		}

		if ( !any && !g_logged_missing )
		{
			g_logged_missing = true;
			logging::console::print( xs( "[exposure] map has no post processing volume, nothing to lock" ) );
		}
	}

	void on_level_shutdown( )
	{
		// Volumes morrem com o mapa: descarta, nunca restaura.
		g_count = 0;
		g_logged_missing = false;
	}

} // namespace features::world::exposure
