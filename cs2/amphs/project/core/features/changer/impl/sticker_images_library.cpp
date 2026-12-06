#include <pch/pch.hpp>
#include <core/features/changer/sticker_images.hpp>

#include <external/xdraw/xdraw.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#include <commdlg.h>
#include <shellapi.h>

#pragma comment( lib, "comdlg32.lib" )

// Biblioteca das imagens de adesivo do usuario: %APPDATA%\amphs.club\stickers.
// Sem engine (entra tambem no AmphsPreview). Cada arquivo vira um kit local com
// id estavel pelo nome. As entradas sao IMUTAVEIS depois de criadas — arquivo
// que muda ganha uma entrada nova — entao o ponteiro de kit devolvido por
// find_kit pode ser lido de qualquer thread sem trava.

namespace features::changer::sticker_images {
	namespace {
		constexpr std::uintmax_t k_max_file{ 32ull << 20 };
		constexpr std::size_t k_max_images{ 256 };
		constexpr auto k_scan_interval = std::chrono::milliseconds( 1000 );

		struct entry
		{
			econ_item_system::sticker_kit kit{};
			std::wstring path{};
			std::uint64_t stamp{};
			// miniatura: so a thread de render toca
			econ_item_system::skin_image thumb{};
			bool thumb_tried{};
		};

		std::mutex g_mutex{};
		std::deque<std::unique_ptr<entry>> g_entries{}; // nunca encolhe
		std::unordered_map<int, entry*> g_by_id{};       // so os presentes na pasta
		std::unordered_map<std::string, int> g_ids{};    // nome minusculo -> id (fica pra sempre)
		std::string g_status{};
		std::chrono::steady_clock::time_point g_status_until{}; // some sozinho do menu
		std::chrono::steady_clock::time_point g_next_scan{};
		std::atomic_bool g_dirty{ true };
		std::atomic_bool g_import_busy{ false };
		std::atomic_bool g_scanned{ false };

		[[nodiscard]] std::filesystem::path folder( )
		{
			wchar_t buf[ MAX_PATH ]{};
			const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
			if ( !n || n >= MAX_PATH ) return {};
			return std::filesystem::path{ buf } / L"amphs.club" / L"stickers";
		}

		[[nodiscard]] std::string utf8( const std::wstring& text )
		{
			if ( text.empty( ) ) return {};
			const auto n = WideCharToMultiByte( CP_UTF8, 0, text.data( ), static_cast< int >( text.size( ) ), nullptr, 0, nullptr, nullptr );
			std::string out( static_cast< std::size_t >( std::max( n, 0 ) ), '\0' );
			if ( n > 0 ) WideCharToMultiByte( CP_UTF8, 0, text.data( ), static_cast< int >( text.size( ) ), out.data( ), n, nullptr, nullptr );
			return out;
		}

		[[nodiscard]] std::string lowered( std::string text )
		{
			for ( auto& c : text ) c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			return text;
		}

		[[nodiscard]] bool supported( const std::filesystem::path& path )
		{
			const auto ext = lowered( utf8( path.extension( ).wstring( ) ) );
			return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".webp";
		}

		// id do nome (g_mutex tomado). Colisao de hash anda pro proximo livre.
		[[nodiscard]] int id_for( const std::string& key )
		{
			if ( const auto it = g_ids.find( key ); it != g_ids.end( ) ) return it->second;
			std::uint32_t h = 0x811c9dc5u;
			for ( const auto c : key ) h = ( h ^ static_cast< std::uint8_t >( c ) ) * 0x01000193u;
			const auto span = static_cast< std::uint32_t >( k_last_id - k_first_id + 1 );
			auto id = k_first_id + static_cast< int >( h % span );
			const auto taken = [ & ]( int candidate )
			{
				return std::any_of( g_ids.begin( ), g_ids.end( ), [ candidate ]( const auto& pair ) { return pair.second == candidate; } );
			};
			for ( std::uint32_t tries = 0; tries < span && taken( id ); ++tries ) id = id == k_last_id ? k_first_id : id + 1;
			g_ids.emplace( key, id );
			return id;
		}

		void scan( )
		{
			const auto dir = folder( );
			std::error_code ec{};
			struct found { std::wstring path; std::string name; std::string key; std::uint64_t stamp; };
			std::vector<found> files{};
			if ( !dir.empty( ) && std::filesystem::is_directory( dir, ec ) )
			{
				for ( std::filesystem::directory_iterator it{ dir, ec }, end{}; !ec && it != end; it.increment( ec ) )
				{
					if ( !it->is_regular_file( ec ) || !supported( it->path( ) ) ) continue;
					const auto size = it->file_size( ec );
					if ( ec || !size || size > k_max_file ) { ec.clear( ); continue; }
					const auto time = it->last_write_time( ec );
					if ( ec ) { ec.clear( ); continue; }
					auto name = utf8( it->path( ).stem( ).wstring( ) );
					auto key = lowered( utf8( it->path( ).filename( ).wstring( ) ) );
					if ( name.empty( ) || key.empty( ) ) continue;
					const auto stamp = static_cast< std::uint64_t >( time.time_since_epoch( ).count( ) ) ^ ( static_cast< std::uint64_t >( size ) << 40 );
					files.push_back( { it->path( ).wstring( ), std::move( name ), std::move( key ), stamp } );
					if ( files.size( ) >= k_max_images ) break;
				}
			}
			std::sort( files.begin( ), files.end( ), [ ]( const found& a, const found& b ) { return a.key < b.key; } );

			g_scanned.store( true );
			std::lock_guard lock{ g_mutex };
			std::unordered_map<int, entry*> now{};
			for ( auto& file : files )
			{
				const auto id = id_for( file.key );
				if ( now.contains( id ) ) continue;
				if ( const auto it = g_by_id.find( id ); it != g_by_id.end( ) && it->second->stamp == file.stamp && it->second->path == file.path )
				{
					now.emplace( id, it->second );
					continue;
				}
				auto fresh = std::make_unique<entry>( );
				fresh->path = std::move( file.path );
				fresh->stamp = file.stamp;
				fresh->kit.id = id;
				fresh->kit.name = "amphs_image";
				fresh->kit.localized_name = file.name;
				fresh->kit.search_text = lowered( file.name );
				fresh->kit.image_inventory = std::string{ k_image_prefix } + std::to_string( id ) + ":" + std::to_string( file.stamp );
				fresh->kit.rarity = 1;
				now.emplace( id, fresh.get( ) );
				g_entries.push_back( std::move( fresh ) );
			}
			g_by_id = std::move( now );
		}

		// Config carregado no inicio do jogo pergunta pelos kits antes de qualquer
		// refresh: a 1a consulta le a pasta.
		void ensure_scanned( )
		{
			if ( !g_scanned.exchange( true ) ) scan( );
		}

		[[nodiscard]] entry* find_entry( int id )
		{
			ensure_scanned( );
			std::lock_guard lock{ g_mutex };
			const auto it = g_by_id.find( id );
			return it == g_by_id.end( ) ? nullptr : it->second;
		}

		void set_status( std::string text )
		{
			std::lock_guard lock{ g_mutex };
			g_status = std::move( text );
			g_status_until = std::chrono::steady_clock::now( ) + std::chrono::seconds( 6 );
		}

		// Copia os arquivos escolhidos pra pasta. Roda na thread do seletor.
		void import_files( const std::vector<std::filesystem::path>& sources )
		{
			const auto dir = folder( );
			std::error_code ec{};
			if ( dir.empty( ) || ( std::filesystem::create_directories( dir, ec ), ec ) )
			{
				set_status( "Could not create the stickers folder." );
				return;
			}
			auto copied{ 0 };
			std::string problem{};
			for ( const auto& source : sources )
			{
				const auto name = utf8( source.filename( ).wstring( ) );
				if ( !supported( source ) ) { problem = "Unsupported file: " + name; continue; }
				const auto size = std::filesystem::file_size( source, ec );
				if ( ec || !size || size > k_max_file ) { ec.clear( ); problem = "File too big (max 32 MB): " + name; continue; }
				const auto target = dir / source.filename( );
				if ( std::filesystem::equivalent( source, target, ec ) ) { ++copied; continue; }
				ec.clear( );
				std::filesystem::copy_file( source, target, std::filesystem::copy_options::overwrite_existing, ec );
				if ( ec ) { ec.clear( ); problem = "Could not copy " + name; continue; }
				++copied;
			}
			if ( !problem.empty( ) ) set_status( std::move( problem ) );
			else if ( copied ) set_status( "Imported " + std::to_string( copied ) + ( copied == 1 ? " image" : " images" ) );
		}
	} // namespace

	void refresh( bool force )
	{
		const auto now = std::chrono::steady_clock::now( );
		{
			std::lock_guard lock{ g_mutex };
			if ( !force && !g_dirty.load( std::memory_order_relaxed ) && now < g_next_scan ) return;
			g_next_scan = now + k_scan_interval;
		}
		g_dirty.store( false, std::memory_order_relaxed );
		scan( );
	}

	std::vector<image_info> list( )
	{
		std::vector<image_info> out{};
		{
			std::lock_guard lock{ g_mutex };
			out.reserve( g_by_id.size( ) );
			for ( const auto& [id, item] : g_by_id ) out.push_back( { id, item->kit.localized_name } );
		}
		std::sort( out.begin( ), out.end( ), [ ]( const image_info& a, const image_info& b ) { return a.name < b.name; } );
		return out;
	}

	const econ_item_system::sticker_kit* find_kit( int id )
	{
		if ( !is_custom( id ) ) return nullptr;
		const auto* item = find_entry( id );
		return item ? &item->kit : nullptr;
	}

	const econ_item_system::skin_image* thumbnail( int id )
	{
		auto* item = find_entry( id );
		if ( !item ) return nullptr;
		if ( item->thumb.srv ) return &item->thumb;
		if ( item->thumb_tried ) return nullptr;

		// uma por vez: decodificar varias imagens no mesmo frame trava a grade
		static std::chrono::steady_clock::time_point next{};
		const auto now = std::chrono::steady_clock::now( );
		if ( now < next ) return nullptr;
		next = now + std::chrono::milliseconds( 30 );

		item->thumb_tried = true;
		std::ifstream stream( std::filesystem::path{ item->path }, std::ios::binary | std::ios::ate );
		if ( !stream ) return nullptr;
		const auto size = static_cast< std::size_t >( stream.tellg( ) );
		if ( !size || size > k_max_file ) return nullptr;
		std::vector<std::byte> data( size );
		stream.seekg( 0 );
		stream.read( reinterpret_cast< char* >( data.data( ) ), static_cast< std::streamsize >( size ) );
		if ( !stream ) return nullptr;

		auto width{ 0 }, height{ 0 };
		auto srv = xdraw::load_texture( std::span<const std::byte>{ data.data( ), data.size( ) }, &width, &height );
		if ( !srv || width <= 0 || height <= 0 ) return nullptr;
		item->thumb.srv = std::move( srv );
		item->thumb.width = width;
		item->thumb.height = height;
		return &item->thumb;
	}

	const econ_item_system::skin_image* thumbnail( std::string_view image_key )
	{
		if ( !image_key.starts_with( k_image_prefix ) ) return nullptr;
		image_key.remove_prefix( k_image_prefix.size( ) );
		auto id{ 0 };
		for ( const auto c : image_key )
		{
			if ( c < '0' || c > '9' ) break;
			id = id * 10 + ( c - '0' );
			if ( id > k_last_id ) return nullptr;
		}
		return thumbnail( id );
	}

	void import_dialog( )
	{
		if ( g_import_busy.exchange( true ) ) return;
		const auto owner = GetForegroundWindow( );
		std::thread( [ owner ]( )
			{
				std::vector<wchar_t> buffer( 32768 );
				OPENFILENAMEW dialog{};
				dialog.lStructSize = sizeof( dialog );
				dialog.hwndOwner = owner;
				dialog.lpstrFilter = L"Images (png, jpg, bmp, webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0All files\0*.*\0";
				dialog.lpstrFile = buffer.data( );
				dialog.nMaxFile = static_cast< DWORD >( buffer.size( ) );
				dialog.lpstrTitle = L"Import sticker images";
				dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
				if ( GetOpenFileNameW( &dialog ) )
				{
					// 1 arquivo: caminho inteiro. Varios: pasta\0nome\0nome\0\0.
					std::vector<std::filesystem::path> sources{};
					const std::wstring first{ buffer.data( ) };
					const auto* cursor = buffer.data( ) + first.size( ) + 1;
					if ( !*cursor ) sources.emplace_back( first );
					else
					{
						while ( *cursor && sources.size( ) < 64 )
						{
							const std::wstring name{ cursor };
							sources.push_back( std::filesystem::path{ first } / name );
							cursor += name.size( ) + 1;
						}
					}
					import_files( sources );
				}
				g_dirty.store( true, std::memory_order_relaxed );
				g_import_busy.store( false );
			} ).detach( );
	}

	bool import_busy( )
	{
		return g_import_busy.load( );
	}

	void open_folder( )
	{
		const auto dir = folder( );
		if ( dir.empty( ) ) return;
		std::error_code ec{};
		std::filesystem::create_directories( dir, ec );
		ShellExecuteW( nullptr, L"open", dir.wstring( ).c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
		g_dirty.store( true, std::memory_order_relaxed );
	}

	bool remove( int id )
	{
		std::wstring path{};
		{
			std::lock_guard lock{ g_mutex };
			const auto it = g_by_id.find( id );
			if ( it == g_by_id.end( ) ) return false;
			path = it->second->path;
			g_by_id.erase( it );
		}
		std::error_code ec{};
		const auto removed = std::filesystem::remove( std::filesystem::path{ path }, ec ) && !ec;
		g_dirty.store( true, std::memory_order_relaxed );
		set_status( removed ? "Image removed" : "Could not delete the file." );
		return removed;
	}

	std::string library_status( )
	{
		std::lock_guard lock{ g_mutex };
		return std::chrono::steady_clock::now( ) < g_status_until ? g_status : std::string{};
	}

	bool locate( int id, std::wstring& path, std::uint64_t& stamp )
	{
		ensure_scanned( );
		std::lock_guard lock{ g_mutex };
		const auto it = g_by_id.find( id );
		if ( it == g_by_id.end( ) ) return false;
		path = it->second->path;
		stamp = it->second->stamp;
		return true;
	}

} // namespace features::changer::sticker_images
