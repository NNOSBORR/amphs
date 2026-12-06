#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <vector>

#include <utilities/manual_resolver/manual_resolver.hpp>

namespace game_path
{
	[[nodiscard]] inline std::optional<std::filesystem::path> module_path( HMODULE module )
	{
		// nullptr → EXE image. PEB walk doesn't know about "nullptr means EXE";
		// resolve to the actual EXE HMODULE first.
		if ( !module ) module = manual_resolver::get_exe_module( );
		if ( !module ) return std::nullopt;

		std::vector<wchar_t> buffer( MAX_PATH );
		const auto length = manual_resolver::module_file_name( module, buffer.data( ), buffer.size( ) );
		if ( length == 0 ) return std::nullopt;
		return std::filesystem::path( buffer.data( ), buffer.data( ) + length );
	}

	// Derive the active CS2 content directory from the loaded game rather than
	// assuming which Steam library or drive the user installed it on.
	[[nodiscard]] inline std::optional<std::filesystem::path> csgo_directory( )
	{
		static const auto directory = [ ]( ) -> std::optional<std::filesystem::path>
		{
			const std::array modules{ manual_resolver::get_module( L"client.dll" ), static_cast<HMODULE>( nullptr ) };

			for ( const auto module : modules )
			{
				const auto loaded_path = module_path( module );
				if ( !loaded_path )
				{
					continue;
				}

				auto current = loaded_path->parent_path( );
				while ( !current.empty( ) )
				{
					const std::array candidates{ current, current / L"csgo" };
					for ( const auto& candidate : candidates )
					{
						std::error_code error{};
						if ( std::filesystem::is_regular_file( candidate / L"pak01_dir.vpk", error ) )
						{
							return candidate;
						}
					}

					const auto parent = current.parent_path( );
					if ( parent == current )
					{
						break;
					}

					current = parent;
				}
			}

			return std::nullopt;
		}( );

		return directory;
	}
}
