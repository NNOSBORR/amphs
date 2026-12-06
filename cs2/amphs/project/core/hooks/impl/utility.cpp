#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <core/settings.hpp>
#include <core/resources/particles/effects.hpp>
#include <core/resources/particles/weather.hpp>
#include <core/resources/particles/killfx.hpp>
#include <core/resources/particles/embedded.hpp>
#include <protection/game_addresses.hpp>
#include "../hooks.hpp"

namespace hooks {

	bool utility::initialize( )
	{
		if ( !hooking::manager::create( {
			{ &m_service_read, &service_read, xs( "service_read" ), PATTERN (patterns::service_read) },
			{ &m_log_internal, &log_internal, xs( "log_internal" ), PATTERN (patterns::log_internal) }
			} ) )
		{
			return false;
		}

		return true;
	}

	void utility::shutdown( )
	{
		m_service_read.reset( );
		m_log_internal.reset( );
	}

	std::uintptr_t __fastcall utility::service_read( std::uintptr_t a1 )
	{

		if (a1 < 224) return m_service_read.call<std::uintptr_t>(a1);
		const auto flags_len = memory::safe_read<std::uint32_t>( a1 - 212 ).value_or(0);
		const auto len = flags_len & 0x3fffffff;

		std::string filename;
		if ( len > 0 && len < 512 )
		{
			char buffer[ 512 ]{};

            const auto pointer = (flags_len & 0x40000000) ? a1 - 208 :
                memory::safe_read<std::uintptr_t>(a1 - 208).value_or(0);
            if (!pointer || !memory::safe_string(reinterpret_cast<const char*>(pointer), buffer, sizeof(buffer)))
                return m_service_read.call<std::uintptr_t>(a1);

			filename = buffer;
		}

		std::replace(filename.begin(), filename.end(), '\\', '/');
		const auto particle = resources::particles::embedded_resource(filename);
		if (!particle.empty())
		{
			const auto async_filesystem = memory::safe_read<std::uintptr_t>( a1 + 24 ).value_or(0);

			if ( !particle.empty( ) && async_filesystem )
			{
				const auto buffer = memory::call_vfunc<std::uintptr_t>( async_filesystem, 22, particle.size( ), filename.c_str( ) );
				if ( buffer )
				{
					std::memcpy( reinterpret_cast< void* >( buffer ), particle.data( ), particle.size( ) );

					memory::write<std::uintptr_t>( a1 + 56, buffer );
					memory::write<std::uintptr_t>( a1 + 64, particle.size( ) );
					memory::write<std::uintptr_t>( a1 + 72, particle.size( ) );
					memory::call<void>( PATTERN (patterns::filesystem_close), a1 - 224, 0 );

					return 0;
				}
			}
		}

		return m_service_read.call<std::uintptr_t>( a1 );
	}

	std::intptr_t __fastcall utility::log_internal( std::uintptr_t a1, std::uint32_t channel, std::int32_t severity, std::uintptr_t metadata, const char* message, std::intptr_t* args )
	{
		if ( settings::g_misc.disable_game_logs && !logging::console::emitting )
		{
			return 0;
		}

		return m_log_internal.call<std::intptr_t>( a1, channel, severity, metadata, message, args );
	}

} // namespace hooks
