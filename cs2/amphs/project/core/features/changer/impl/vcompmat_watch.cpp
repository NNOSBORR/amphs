#include <pch/pch.hpp>
#include <core/features/changer/vcompmat_watch.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/logging/logging.hpp>
#include <cstring>

namespace features::changer::vcompmat_watch {

	namespace {
		constexpr std::uint32_t k_ring{ 32 };

		struct slot
		{
			volatile long seq;
			char path[ sizeof( event::path ) ];
			char stem[ sizeof( event::stem ) ];
		};

		slot g_ring[ k_ring ]{};
		volatile long g_reserved{};
		volatile long g_published{};
		bool g_available{};
		// Copiado no install: o listener roda sob SEH e nao pode montar o xorstr.
		char g_needle[ 32 ]{};
		std::size_t g_needle_length{};

		using listener_fn = void ( * )( void* );
		listener_fn g_unregister{};

		struct listener
		{
			const void* const* vtable;
		};

		// Log chega de qualquer thread que logar (o job do composite inclusive).
		// Nada de logging::console aqui: ele imprime pelo tier0 e reentraria.
		void on_log( listener*, const void*, const char* message )
		{
			__try
			{
				if ( !message || !g_needle_length )
				{
					return;
				}
				const char* hit = std::strstr( message, g_needle );
				if ( !hit )
				{
					return;
				}

				const char* path = hit + g_needle_length;
				std::size_t length = 0;
				while ( path[ length ] && path[ length ] != '\n' && path[ length ] != '\r'
					&& !( path[ length ] == ' ' && path[ length + 1 ] == '(' ) && length < sizeof( slot::path ) - 1 )
				{
					++length;
				}

				const auto seq = _InterlockedIncrement( &g_reserved );
				auto& entry = g_ring[ static_cast< std::uint32_t >( seq ) % k_ring ];
				_InterlockedExchange( &entry.seq, 0 );
				std::memcpy( entry.path, path, length );
				entry.path[ length ] = '\0';

				// stem = arquivo sem pasta e sem extensao, minusculo
				std::size_t base = 0;
				for ( std::size_t i = 0; i < length; ++i )
				{
					if ( path[ i ] == '/' || path[ i ] == '\\' )
					{
						base = i + 1;
					}
				}
				std::size_t end = length;
				for ( std::size_t i = length; i > base; --i )
				{
					if ( path[ i - 1 ] == '.' )
					{
						end = i - 1;
						break;
					}
				}
				std::size_t out = 0;
				for ( std::size_t i = base; i < end && out < sizeof( slot::stem ) - 1; ++i )
				{
					const char c = path[ i ];
					entry.stem[ out++ ] = ( c >= 'A' && c <= 'Z' ) ? static_cast< char >( c + 32 ) : c;
				}
				entry.stem[ out ] = '\0';
				_InterlockedExchange( &entry.seq, seq );

				auto current = g_published;
				while ( current < seq && _InterlockedCompareExchange( &g_published, seq, current ) != current )
				{
					current = g_published;
				}
			}
			__except ( EXCEPTION_EXECUTE_HANDLER )
			{
			}
		}

		// Demais slots do ILoggingListener (Flush, canal registrado/verbosidade/
		// cor): x64 passa args em registrador, entao um stub serve pra todos.
		void ignore( listener*, std::uintptr_t, std::uintptr_t, std::uintptr_t )
		{
		}

		const void* g_vtable[ 8 ]{
			reinterpret_cast< const void* >( &on_log ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
			reinterpret_cast< const void* >( &ignore ),
		};
		listener g_listener{ g_vtable };
	}

	void install( )
	{
		if ( g_available )
		{
			return;
		}

		const char* needle = xs( "vCompMat failed to load: " );
		g_needle_length = std::strlen( needle );
		if ( g_needle_length >= sizeof( g_needle ) )
		{
			g_needle_length = 0;
			return;
		}
		std::memcpy( g_needle, needle, g_needle_length + 1 );

		const auto tier0 = manual_resolver::get_module( "tier0.dll" );
		const auto register_listener = tier0 ? reinterpret_cast< listener_fn >( manual_resolver::get_proc( tier0, "LoggingSystem_RegisterLoggingListener" ) ) : nullptr;
		g_unregister = tier0 ? reinterpret_cast< listener_fn >( manual_resolver::get_proc( tier0, "LoggingSystem_UnregisterLoggingListener" ) ) : nullptr;
		if ( !register_listener || !g_unregister )
		{
			logging::console::print( xs( "[changer] vcompmat watch unavailable (tier0 register={} unregister={})\n" ),
				reinterpret_cast< void* >( register_listener ), reinterpret_cast< void* >( g_unregister ) );
			return;
		}

		register_listener( &g_listener );
		g_available = true;
		logging::console::print( xs( "[changer] vcompmat watch on (missing_paintkit fallback -> retry)\n" ) );
	}

	void shutdown( )
	{
		if ( !g_available )
		{
			return;
		}
		g_available = false;
		g_unregister( &g_listener );
	}

	bool available( )
	{
		return g_available;
	}

	std::uint32_t sequence( )
	{
		return static_cast< std::uint32_t >( g_published );
	}

	std::size_t read_since( std::uint32_t after, event* out, std::size_t max )
	{
		const auto published = static_cast< std::uint32_t >( g_published );
		if ( !out || !max || published <= after )
		{
			return 0;
		}

		auto from = after + 1;
		if ( published - after > k_ring )
		{
			from = published - k_ring + 1;
		}

		std::size_t count = 0;
		for ( auto seq = from; seq <= published && count < max; ++seq )
		{
			const auto& entry = g_ring[ seq % k_ring ];
			if ( static_cast< std::uint32_t >( entry.seq ) != seq )
			{
				continue;
			}
			auto& copy = out[ count ];
			copy.seq = seq;
			std::memcpy( copy.path, entry.path, sizeof( copy.path ) );
			std::memcpy( copy.stem, entry.stem, sizeof( copy.stem ) );
			copy.path[ sizeof( copy.path ) - 1 ] = '\0';
			copy.stem[ sizeof( copy.stem ) - 1 ] = '\0';
			// reescrito durante a copia (ring deu a volta): descarta
			if ( static_cast< std::uint32_t >( entry.seq ) != seq )
			{
				continue;
			}
			++count;
		}
		return count;
	}

	bool matches_kit( const event& e, const char* kit_name )
	{
		if ( !kit_name || !*kit_name || !e.stem[ 0 ] )
		{
			return false;
		}
		char lowered[ sizeof( event::stem ) ]{};
		std::size_t length = 0;
		for ( ; kit_name[ length ] && length < sizeof( lowered ) - 1; ++length )
		{
			const char c = kit_name[ length ];
			lowered[ length ] = ( c >= 'A' && c <= 'Z' ) ? static_cast< char >( c + 32 ) : c;
		}
		if ( std::strcmp( e.stem, lowered ) == 0 )
		{
			return true;
		}
		// vcompmat com prefixo/sufixo extra no nome (ex.: variacao de set)
		return length >= 6 && std::strstr( e.stem, lowered ) != nullptr;
	}
}
