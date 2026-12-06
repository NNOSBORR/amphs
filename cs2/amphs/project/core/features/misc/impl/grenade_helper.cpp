#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/movement/recorder_map.hpp>
#include <protection/game_addresses.hpp>

#include <charconv>
#include <filesystem>
#include <fstream>
#include <core/rendering/hud_fonts.hpp>

// Grenade helper — ver grenade_helper.hpp. Nada aqui pode lancar excecao C++
// (DLL manual-mapped): filesystem so com error_code, parse com from_chars.

namespace features::misc {

	namespace {

		using nade = grenade_helper::nade;
		using lineup = grenade_helper::lineup;

		// ---------------------------------------------------------------- pacote embutido

		struct packed_lineup
		{
			const char* map;
			int type;
			int flags;
			float sx, sy, sz;
			float pitch, yaw;
			float lx, ly, lz;
			const char* name;
			const char* desc;
		};

		constexpr int k_flag_jump{ 1 };
		constexpr int k_flag_land{ 2 };
		constexpr int k_flag_crouch{ 4 };
		constexpr int k_flag_manual{ 8 };
		constexpr int k_strength_shift{ 4 };

		constexpr packed_lineup k_pack[ ]
		{
#include "grenade_pack.inc"
		};

		// ---------------------------------------------------------------- KV3 (texto)

		struct kv_value
		{
			enum class kind : std::uint8_t { null, string, number, boolean, object, array };

			kind type{};
			std::string str{};
			double num{};
			bool b{};
			std::vector<std::pair<std::string, kv_value>> obj{};
			std::vector<kv_value> arr{};

			[[nodiscard]] const kv_value* find( std::string_view key ) const
			{
				for ( const auto& [k, v] : this->obj )
				{
					if ( k == key )
					{
						return &v;
					}
				}
				return nullptr;
			}

			[[nodiscard]] std::string text( std::string_view key ) const
			{
				const auto v = this->find( key );
				return v && v->type == kind::string ? v->str : std::string{};
			}

			[[nodiscard]] double number( std::string_view key, double fallback = 0.0 ) const
			{
				const auto v = this->find( key );
				return v && v->type == kind::number ? v->num : fallback;
			}

			[[nodiscard]] bool flag( std::string_view key, bool fallback = false ) const
			{
				const auto v = this->find( key );
				return v && v->type == kind::boolean ? v->b : fallback;
			}

			[[nodiscard]] bool vec3( std::string_view key, math::vector3& out ) const
			{
				const auto v = this->find( key );
				if ( !v || v->type != kind::array || v->arr.size( ) < 3 )
				{
					return false;
				}
				for ( auto i = 0; i < 3; ++i )
				{
					if ( v->arr[ i ].type != kind::number )
					{
						return false;
					}
				}
				out = { static_cast< float >( v->arr[ 0 ].num ), static_cast< float >( v->arr[ 1 ].num ), static_cast< float >( v->arr[ 2 ].num ) };
				return std::isfinite( out.x ) && std::isfinite( out.y ) && std::isfinite( out.z );
			}

			// Title = { Text = "..." }
			[[nodiscard]] std::string nested_text( std::string_view key ) const
			{
				const auto v = this->find( key );
				return v && v->type == kind::object ? v->text( "Text" ) : std::string{};
			}
		};

		class kv_parser
		{
		public:
			explicit kv_parser( std::string_view src ) : m_src{ src } {}

			bool parse( kv_value& out )
			{
				this->skip( );
				if ( !this->value( out, 0 ) )
				{
					return false;
				}
				return this->m_ok;
			}

		private:
			static constexpr int k_max_depth{ 32 };
			static constexpr std::size_t k_max_nodes{ 400000 };

			std::string_view m_src;
			std::size_t m_pos{};
			std::size_t m_nodes{};
			bool m_ok{ true };

			[[nodiscard]] bool eof( ) const { return this->m_pos >= this->m_src.size( ); }
			[[nodiscard]] char peek( ) const { return this->eof( ) ? '\0' : this->m_src[ this->m_pos ]; }

			void skip( )
			{
				while ( !this->eof( ) )
				{
					const auto c = this->peek( );
					if ( c == ' ' || c == '\t' || c == '\r' || c == '\n' )
					{
						++this->m_pos;
						continue;
					}
					const auto rest = this->m_src.substr( this->m_pos );
					if ( rest.starts_with( "<!--" ) )
					{
						const auto end = rest.find( "-->" );
						this->m_pos = end == std::string_view::npos ? this->m_src.size( ) : this->m_pos + end + 3;
						continue;
					}
					if ( rest.starts_with( "//" ) )
					{
						const auto end = rest.find( '\n' );
						this->m_pos = end == std::string_view::npos ? this->m_src.size( ) : this->m_pos + end + 1;
						continue;
					}
					if ( rest.starts_with( "/*" ) )
					{
						const auto end = rest.find( "*/" );
						this->m_pos = end == std::string_view::npos ? this->m_src.size( ) : this->m_pos + end + 2;
						continue;
					}
					break;
				}
			}

			[[nodiscard]] static bool is_delim( char c )
			{
				return c == '{' || c == '}' || c == '[' || c == ']' || c == '=' || c == ',' || c == '"'
					|| c == ' ' || c == '\t' || c == '\r' || c == '\n';
			}

			bool string( std::string& out )
			{
				// """multilinha"""
				if ( this->m_src.substr( this->m_pos ).starts_with( "\"\"\"" ) )
				{
					const auto start = this->m_pos + 3;
					const auto end = this->m_src.find( "\"\"\"", start );
					if ( end == std::string_view::npos )
					{
						return this->m_ok = false;
					}
					out.assign( this->m_src.substr( start, end - start ) );
					this->m_pos = end + 3;
					return true;
				}

				++this->m_pos;
				out.clear( );
				while ( !this->eof( ) )
				{
					const auto c = this->m_src[ this->m_pos++ ];
					if ( c == '"' )
					{
						return true;
					}
					if ( c == '\\' && !this->eof( ) )
					{
						const auto e = this->m_src[ this->m_pos++ ];
						out.push_back( e == 'n' ? '\n' : e == 't' ? '\t' : e );
						continue;
					}
					out.push_back( c );
				}
				return this->m_ok = false;
			}

			bool bare( std::string& out )
			{
				const auto start = this->m_pos;
				while ( !this->eof( ) && !is_delim( this->peek( ) ) )
				{
					++this->m_pos;
				}
				out.assign( this->m_src.substr( start, this->m_pos - start ) );
				return !out.empty( ) || ( this->m_ok = false );
			}

			bool value( kv_value& out, int depth )
			{
				if ( depth > k_max_depth || ++this->m_nodes > k_max_nodes || this->eof( ) )
				{
					return this->m_ok = false;
				}

				const auto c = this->peek( );
				if ( c == '{' )
				{
					++this->m_pos;
					out.type = kv_value::kind::object;
					for ( ;; )
					{
						this->skip( );
						if ( this->eof( ) )
						{
							return this->m_ok = false;
						}
						if ( this->peek( ) == '}' )
						{
							++this->m_pos;
							return true;
						}
						if ( this->peek( ) == ',' )
						{
							++this->m_pos;
							continue;
						}

						std::string key{};
						if ( !( this->peek( ) == '"' ? this->string( key ) : this->bare( key ) ) )
						{
							return false;
						}
						this->skip( );
						if ( this->peek( ) != '=' )
						{
							return this->m_ok = false;
						}
						++this->m_pos;
						this->skip( );

						kv_value child{};
						if ( !this->value( child, depth + 1 ) )
						{
							return false;
						}
						out.obj.emplace_back( std::move( key ), std::move( child ) );
					}
				}

				if ( c == '[' )
				{
					++this->m_pos;
					out.type = kv_value::kind::array;
					for ( ;; )
					{
						this->skip( );
						if ( this->eof( ) )
						{
							return this->m_ok = false;
						}
						if ( this->peek( ) == ']' )
						{
							++this->m_pos;
							return true;
						}
						if ( this->peek( ) == ',' )
						{
							++this->m_pos;
							continue;
						}
						kv_value child{};
						if ( !this->value( child, depth + 1 ) )
						{
							return false;
						}
						out.arr.push_back( std::move( child ) );
					}
				}

				if ( c == '"' )
				{
					out.type = kv_value::kind::string;
					return this->string( out.str );
				}

				std::string token{};
				if ( !this->bare( token ) )
				{
					return false;
				}

				// valor tipado do KV3 (resource:"x", soundevent:"y"): fica a string
				if ( token.back( ) == ':' && this->peek( ) == '"' )
				{
					out.type = kv_value::kind::string;
					return this->string( out.str );
				}

				if ( token == "true" || token == "false" )
				{
					out.type = kv_value::kind::boolean;
					out.b = token == "true";
					return true;
				}
				if ( token == "null" )
				{
					out.type = kv_value::kind::null;
					return true;
				}

				double number{};
				const auto [ptr, ec] = std::from_chars( token.data( ), token.data( ) + token.size( ), number );
				if ( ec == std::errc{ } && ptr == token.data( ) + token.size( ) )
				{
					out.type = kv_value::kind::number;
					out.num = number;
					return true;
				}

				out.type = kv_value::kind::string;
				out.str = std::move( token );
				return true;
			}
		};

		// ---------------------------------------------------------------- helpers

		[[nodiscard]] std::string lower( std::string_view s )
		{
			std::string out{ s };
			for ( auto& c : out )
			{
				if ( c >= 'A' && c <= 'Z' )
				{
					c = static_cast< char >( c - 'A' + 'a' );
				}
			}
			return out;
		}

		[[nodiscard]] bool has_word( std::string_view text, std::string_view word )
		{
			for ( auto pos = text.find( word ); pos != std::string_view::npos; pos = text.find( word, pos + 1 ) )
			{
				const auto before = pos == 0 ? ' ' : text[ pos - 1 ];
				const auto after = pos + word.size( ) >= text.size( ) ? ' ' : text[ pos + word.size( ) ];
				const auto alpha = []( char c ) { return ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ); };
				if ( !alpha( before ) && !alpha( after ) )
				{
					return true;
				}
			}
			return false;
		}

		// Mesmas regras do gen_pack.py: a tecnica vem em texto livre na descricao.
		void apply_technique( lineup& l )
		{
			const auto d = lower( l.desc );
			l.crouch = d.find( "crouch" ) != std::string::npos && d.find( "stand up" ) == std::string::npos;
			l.power = grenade_helper::strength::left;
			if ( d.find( "middle click" ) != std::string::npos || d.find( "middle-click" ) != std::string::npos
				|| d.find( "middle powered" ) != std::string::npos || d.find( "middle throw" ) != std::string::npos
				|| d.find( "middle jump throw" ) != std::string::npos )
			{
				l.power = grenade_helper::strength::middle;
			}
			else if ( d.find( "right click" ) != std::string::npos || d.find( "right-click" ) != std::string::npos )
			{
				l.power = grenade_helper::strength::right;
			}
			l.manual = has_word( d, "run" ) || has_word( d, "running" ) || has_word( d, "walk" ) || has_word( d, "walking" ) || has_word( d, "step" )
				|| has_word( d, "steps" ) || has_word( d, "hold d" ) || has_word( d, "press d" ) || has_word( d, "strafe" ) || d.find( "w +" ) != std::string::npos || d.find( "w-jump" ) != std::string::npos || d.find( "w+" ) != std::string::npos;
		}

		[[nodiscard]] std::optional<nade> nade_from_annotation( std::string_view type )
		{
			if ( type == "smoke" ) return nade::smoke;
			if ( type == "flash" ) return nade::flash;
			if ( type == "he" ) return nade::he;
			if ( type == "molotov" || type == "incendiary" ) return nade::molotov;
			if ( type == "decoy" ) return nade::decoy;
			return std::nullopt;
		}

		[[nodiscard]] const char* nade_to_annotation( nade type )
		{
			switch ( type )
			{
			case nade::smoke: return "smoke";
			case nade::flash: return "flash";
			case nade::he: return "he";
			case nade::molotov: return "molotov";
			default: return "decoy";
			}
		}

		// Nome usado por systems::g_icons (extrai o SVG real do jogo, do pak01 - ver
		// icons.cpp). Mesmos nomes que o item ESP e o indicador off-screen ja usam.
		[[nodiscard]] const char* icon_name_of( nade type )
		{
			switch ( type )
			{
			case nade::smoke: return "smokegrenade";
			case nade::flash: return "flashbang";
			case nade::he: return "hegrenade";
			case nade::molotov: return "molotov";
			default: return "decoy";
			}
		}

		[[nodiscard]] std::optional<nade> nade_from_weapon( std::uintptr_t weapon_vdata )
		{
			const auto name_ptr = memory::read<std::uintptr_t>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) );
			if ( !name_ptr )
			{
				return std::nullopt;
			}

			const auto name = memory::read_string( name_ptr, 64 );
			switch ( fnv1a::runtime_hash( name.c_str( ) ) )
			{
			case "weapon_smokegrenade"_hash: return nade::smoke;
			case "weapon_flashbang"_hash: return nade::flash;
			case "weapon_hegrenade"_hash: return nade::he;
			case "weapon_molotov"_hash:
			case "weapon_incgrenade"_hash: return nade::molotov;
			case "weapon_decoy"_hash: return nade::decoy;
			default: return std::nullopt;
			}
		}

		[[nodiscard]] float normalize_yaw( float yaw )
		{
			return std::isfinite( yaw ) ? std::remainder( yaw, 360.0f ) : 0.0f;
		}

		[[nodiscard]] float strength_value( grenade_helper::strength s )
		{
			return s == grenade_helper::strength::left ? 1.0f : s == grenade_helper::strength::middle ? 0.5f : 0.0f;
		}

		[[nodiscard]] math::vector3 angle_forward( float pitch, float yaw )
		{
			const auto p = math::helpers::deg_to_rad( pitch );
			const auto y = math::helpers::deg_to_rad( yaw );
			return { std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), -std::sin( p ) };
		}

		[[nodiscard]] std::string technique_label( const lineup& l )
		{
			const auto run_word = l.run_ticks <= 0 ? std::string{}
				: l.strafe < 0 ? "run-left" : l.strafe > 0 ? "run-right" : "run";
			std::string out = !run_word.empty( ) ? run_word + ( l.jump ? " jump throw" : " throw" ) : ( l.jump ? "jump throw" : "throw" );
			if ( l.power == grenade_helper::strength::middle ) out += " | middle";
			if ( l.power == grenade_helper::strength::right ) out += " | right click";
			if ( l.crouch ) out += " | crouch";
			if ( l.manual ) out += " | manual";
			return out;
		}

		// ---------------------------------------------------------------- arquivos

		[[nodiscard]] std::wstring widen( std::string_view s )
		{
			if ( s.empty( ) )
			{
				return {};
			}
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			std::wstring out( static_cast< std::size_t >( std::max( n, 0 ) ), L'\0' );
			if ( n > 0 )
			{
				MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), out.data( ), n );
			}
			return out;
		}

		[[nodiscard]] std::wstring user_dir( )
		{
			wchar_t buf[ MAX_PATH ]{};
			const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
			std::wstring base = ( n > 0 && n < MAX_PATH ) ? std::wstring{ buf } : std::wstring{ L"." };
			base += L"\\amphs.club";
			CreateDirectoryW( base.c_str( ), nullptr );
			base += L"\\grenades";
			CreateDirectoryW( base.c_str( ), nullptr );
			return base;
		}

		// ...\game\csgo\bin\win64\client.dll -> ...\game\csgo\annotations
		[[nodiscard]] std::wstring game_annotations_dir( )
		{
			const auto client = manual_resolver::get_module( L"client.dll" );
			if ( !client )
			{
				return {};
			}
			wchar_t buf[ MAX_PATH ]{};
			const auto n = static_cast<DWORD>( manual_resolver::module_file_name( client, buf, MAX_PATH ) );
			if ( n == 0 || n >= MAX_PATH )
			{
				return {};
			}
			std::wstring path{ buf, n };
			for ( auto i = 0; i < 4; ++i )
			{
				const auto cut = path.find_last_of( L"\\/" );
				if ( cut == std::wstring::npos )
				{
					return {};
				}
				path.resize( cut );
			}
			return path + L"\\annotations";
		}

		bool read_file( const std::wstring& path, std::string& out )
		{
			constexpr std::uintmax_t k_max_bytes{ 8u << 20 };
			std::error_code ec{};
			const auto size = std::filesystem::file_size( path, ec );
			if ( ec || size == 0 || size > k_max_bytes )
			{
				return false;
			}
			std::ifstream f( path, std::ios::binary );
			if ( !f )
			{
				return false;
			}
			out.resize( static_cast< std::size_t >( size ) );
			f.read( out.data( ), static_cast< std::streamsize >( size ) );
			return f.gcount( ) == static_cast< std::streamsize >( size );
		}

		// .txt sob `dir` (recursivo, limitado), sem iterator que lanca.
		[[nodiscard]] std::vector<std::wstring> list_txt( const std::wstring& dir, int max_files = 256 )
		{
			std::vector<std::wstring> out{};
			if ( dir.empty( ) )
			{
				return out;
			}
			std::error_code ec{};
			if ( !std::filesystem::is_directory( dir, ec ) || ec )
			{
				return out;
			}
			std::filesystem::recursive_directory_iterator it{ dir, std::filesystem::directory_options::skip_permission_denied, ec };
			const std::filesystem::recursive_directory_iterator end{};
			for ( ; !ec && it != end && static_cast< int >( out.size( ) ) < max_files; it.increment( ec ) )
			{
				std::error_code fec{};
				if ( it.depth( ) > 4 || !it->is_regular_file( fec ) || fec )
				{
					continue;
				}
				const auto& p = it->path( );
				auto ext = p.extension( ).wstring( );
				for ( auto& c : ext ) c = static_cast< wchar_t >( towlower( c ) );
				if ( ext == L".txt" )
				{
					out.push_back( p.wstring( ) );
				}
			}
			return out;
		}

		// Extrai os lineups de um documento de anotacao. main + aim_target (+ destination).
		void collect_lineups( const kv_value& root, std::string_view map, grenade_helper::source origin, std::vector<lineup>& out )
		{
			if ( root.type != kv_value::kind::object || lower( root.text( "MapName" ) ) != map )
			{
				return;
			}

			struct node_ref
			{
				const kv_value* v;
				std::string id;
				std::string master;
				std::string sub;
			};
			std::vector<node_ref> nodes{};
			for ( const auto& [key, v] : root.obj )
			{
				if ( v.type != kv_value::kind::object || !key.starts_with( "MapAnnotationNode" ) || v.text( "Type" ) != "grenade" )
				{
					continue;
				}
				nodes.push_back( { &v, v.text( "Id" ), v.text( "MasterNodeId" ), v.text( "SubType" ) } );
			}

			for ( const auto& aim : nodes )
			{
				if ( aim.sub != "aim_target" || aim.master.empty( ) )
				{
					continue;
				}

				const node_ref* main{};
				const node_ref* dest{};
				for ( const auto& n : nodes )
				{
					if ( n.sub == "main" && n.id == aim.master ) main = &n;
					if ( n.sub == "destination" && n.master == aim.master ) dest = &n;
				}
				if ( !main || !main->v->flag( "Enabled", true ) )
				{
					continue;
				}

				const auto type = nade_from_annotation( lower( main->v->text( "GrenadeType" ) ) );
				const auto angles = aim.v->find( "Angles" );
				lineup l{};
				if ( !type || !main->v->vec3( "Position", l.stand ) || !angles || angles->type != kv_value::kind::array || angles->arr.size( ) < 2
					|| angles->arr[ 0 ].type != kv_value::kind::number || angles->arr[ 1 ].type != kv_value::kind::number
					|| !std::isfinite( static_cast<float>( angles->arr[ 0 ].num ) ) || !std::isfinite( static_cast<float>( angles->arr[ 1 ].num ) ) )
				{
					continue;
				}

				l.type = *type;
				l.origin = origin;
				l.id = main->id;
				l.pitch = std::clamp( static_cast< float >( angles->arr[ 0 ].num ), -89.0f, 89.0f );
				l.yaw = normalize_yaw( static_cast< float >( angles->arr[ 1 ].num ) );
				l.name = main->v->nested_text( "Title" );
				if ( l.name.empty( ) ) l.name = aim.v->nested_text( "Title" );
				if ( l.name.empty( ) ) l.name = "lineup";
				const auto d0 = main->v->nested_text( "Desc" );
				const auto d1 = aim.v->nested_text( "Desc" );
				l.desc = d0.empty( ) ? d1 : d1.empty( ) ? d0 : d0 + "\n" + d1;
				l.jump = main->v->flag( "JumpThrow" );
				apply_technique( l );
				l.has_land = dest && dest->v->vec3( "Position", l.land );

				// Typed saved fields override prose independently (including legacy files).
				if ( main->v->find( "AmphsStrength" ) )
					l.power = static_cast< grenade_helper::strength >( std::clamp( static_cast< int >( main->v->number( "AmphsStrength" ) ), 0, 2 ) );
				if ( main->v->find( "AmphsCrouch" ) ) l.crouch = main->v->flag( "AmphsCrouch" );
				l.run_ticks = std::clamp( static_cast< int >( main->v->number( "AmphsRunTicks" ) ), 0, 128 );
				l.strafe = std::clamp( static_cast< int >( main->v->number( "AmphsStrafe" ) ), -1, 1 );
				l.jump_delay_ticks = std::clamp( static_cast< int >( main->v->number( "AmphsJumpDelayTicks" ) ), 0, 32 );
				if ( main->v->find( "AmphsPowerFraction" ) )
					l.power_fraction = std::clamp( static_cast< float >( main->v->number( "AmphsPowerFraction" ) ), 0.0f, 1.0f );
				if ( main->v->find( "AmphsManual" ) ) l.manual = main->v->flag( "AmphsManual" );


				out.push_back( std::move( l ) );
			}
		}

		void load_file( const std::wstring& path, std::string_view map, grenade_helper::source origin, std::vector<lineup>& out )
		{
			std::string text{};
			if ( !read_file( path, text ) || text.find( "MapAnnotationNode" ) == std::string::npos )
			{
				return;
			}
			kv_value root{};
			kv_parser parser{ text };
			if ( parser.parse( root ) )
			{
				collect_lineups( root, map, origin, out );
			}
		}

		[[nodiscard]] std::string kv_escape( std::string_view s )
		{
			std::string out{};
			for ( const auto c : s )
			{
				if ( c == '"' || c == '\\' ) { out.push_back( '\\' ); out.push_back( c ); }
				else if ( c == '\n' ) out += "\\n";
				else if ( static_cast< unsigned char >( c ) >= 0x20 ) out.push_back( c );
			}
			return out;
		}

		[[nodiscard]] std::string fmt_float( float v )
		{
			char buf[ 32 ]{};
			std::snprintf( buf, sizeof( buf ), "%.6f", v );
			return buf;
		}

		[[nodiscard]] std::string make_id( )
		{
			static std::atomic<std::uint32_t> counter{};
			char buf[ 48 ]{};
			const auto t = static_cast< unsigned long long >( std::chrono::system_clock::now( ).time_since_epoch( ).count( ) );
			std::snprintf( buf, sizeof( buf ), "amphs-%llx-%x", t, counter.fetch_add( 1 ) );
			return buf;
		}

		[[nodiscard]] std::string map_identity( std::string name )
		{
			const auto leaf = name.find_last_of( "/\\" );
			if ( leaf != std::string::npos ) name = name.substr( leaf + 1 );
			const auto dot = name.find( '.' );
			if ( dot != std::string::npos ) name.resize( dot );
			return lower( name );
		}

		constexpr float k_units_per_meter{ 1.0f / 0.01905f };
		constexpr float k_spot_merge{ 14.0f };
		constexpr float k_near_spot{ 96.0f };
		constexpr float k_marker_distance{ 400.0f };
		constexpr float k_stand_eye{ 64.0f };
		constexpr float k_crouch_eye{ 46.0f };
		// icone flutuante dos markers do grenade helper: altura acima do chao/alvo
		// de mira e amplitude do balanco ("flutuando sozinho"), em unidades do jogo.
		constexpr float k_spot_icon_height{ 18.0f };
		constexpr float k_spot_icon_bob{ 3.0f };
		// Indicadores pro arremesso na mao (sugestao do forum): dentro de k_stand_ok
		// do ponto = posicao certa (verde), ate k_stand_near = quase (amarelo). Mira
		// igual, em graus. k_stand_ring = raio do circulo desenhado no chao.
		constexpr float k_stand_ok{ 3.0f };
		constexpr float k_stand_near{ 12.0f };
		constexpr float k_stand_ring{ 7.0f };
		constexpr float k_aim_ok{ 0.6f };
		constexpr float k_aim_near{ 3.0f };
		// Erro de POSICAO nao amplifica (1u fora = cai ~1u fora); so o angulo
		// amplifica. 0.75u fazia o movimento ficar dancando em volta do ponto e
		// atrasava o comeco do arremesso.
		constexpr float k_arrive_dist{ 1.5f };
		constexpr float k_arrive_speed{ 3.0f };

	} // namespace

	// ======================================================================== carga

	void grenade_helper::on_level_change( )
	{
		std::scoped_lock lock( this->m_mutex );
		this->m_map.clear( );
		this->m_lineups.clear( );
		this->m_recent.clear( );
		this->m_spots.clear( );
		this->m_target = -1;
		this->m_phase = phase::idle;
		this->m_owns_input.store( false );
		// thread do jogo (level init), mesma que o create_move: seguro zerar aqui
		this->m_history_count = 0;
		this->m_track = {};
		this->m_known_projectiles.clear( );
		this->m_last_weapon = 0;
		this->m_last_throw_time = 0.0f;
	}

	void grenade_helper::ensure_map( )
	{
		auto map = map_identity( rendering::g_widgets.s_map_name );
		if ( map.empty( ) )
		{
			// injetado no meio da partida: level_initialization nao rodou
			const auto now = std::chrono::steady_clock::now( );
			if ( now - this->m_map_probe < std::chrono::seconds( 1 ) )
			{
				return;
			}
			this->m_map_probe = now;
			char buf[ 129 ]{};
			if ( !features::movement::recorder::native::read_current_map( addresses::globals::source2engine_to_client, buf, sizeof( buf ) ) )
			{
				return;
			}
			map = map_identity( buf );
		}

		bool same{};
		{
			std::scoped_lock lock( this->m_mutex );
			same = map == this->m_map;
		}
		if ( !same || this->m_reload_request.exchange( false ) )
		{
			this->load_map( map );
		}
	}

	void grenade_helper::load_map( const std::string& map )
	{
		const auto& cfg = settings::g_misc.m_grenade_helper;
		std::vector<lineup> loaded{};
		int builtin{}, game{}, custom{};

		if ( !cfg.hide_builtin.value )
		{
			for ( const auto& p : k_pack )
			{
				if ( map != p.map )
				{
					continue;
				}
				lineup l{};
				l.name = p.name;
				l.desc = p.desc;
				l.stand = { p.sx, p.sy, p.sz };
				l.pitch = p.pitch;
				l.yaw = p.yaw;
				l.land = { p.lx, p.ly, p.lz };
				l.type = static_cast< nade >( std::clamp( p.type, 0, 4 ) );
				l.origin = source::builtin;
				l.jump = ( p.flags & k_flag_jump ) != 0;
				l.has_land = ( p.flags & k_flag_land ) != 0;
				l.crouch = ( p.flags & k_flag_crouch ) != 0;
				l.manual = ( p.flags & k_flag_manual ) != 0;
				l.power = static_cast< strength >( std::clamp( ( p.flags >> k_strength_shift ) & 3, 0, 2 ) );
				loaded.push_back( std::move( l ) );
				++builtin;
			}
		}

		const auto user = user_dir( );
		const auto custom_file = user + L"\\amphs_" + widen( map ) + L".txt";

		if ( !cfg.hide_game_guides.value )
		{
			const auto before = loaded.size( );
			for ( const auto& file : list_txt( game_annotations_dir( ) ) )
			{
				load_file( file, map, source::game, loaded );
			}
			// importados: qualquer guia solto na pasta do amphs (menos os nossos)
			for ( const auto& file : list_txt( user, 128 ) )
			{
				const auto leaf = file.substr( file.find_last_of( L"\\/" ) + 1 );
				if ( !leaf.starts_with( L"amphs_" ) )
				{
					load_file( file, map, source::game, loaded );
				}
			}
			game = static_cast< int >( loaded.size( ) - before );
		}

		{
			const auto before = loaded.size( );
			load_file( custom_file, map, source::custom, loaded );
			custom = static_cast< int >( loaded.size( ) - before );
		}

		{
			std::scoped_lock lock( this->m_mutex );
			this->m_map = map;
			this->m_lineups = std::move( loaded );
			this->m_target = -1;
			this->m_phase = phase::idle;
			this->rebuild_spots_locked( );
		}

		{
			std::scoped_lock lock( this->m_ui_mutex );
			this->m_summary.map = map;
			this->m_summary.builtin = builtin;
			this->m_summary.game = game;
			this->m_summary.custom = custom;
		}

		diag::writef( diag::level::info, "[grenade helper] %s: %d built-in, %d game/imported, %d custom", map.c_str( ), builtin, game, custom );
	}

	void grenade_helper::rebuild_spots_locked( )
	{
		this->m_spots.clear( );
		for ( auto i = 0; i < static_cast< int >( this->m_lineups.size( ) ); ++i )
		{
			const auto& pos = this->m_lineups[ i ].stand;
			auto merged{ false };
			for ( auto& s : this->m_spots )
			{
				if ( ( s.pos - pos ).length( ) < k_spot_merge )
				{
					s.lineups.push_back( i );
					merged = true;
					break;
				}
			}
			if ( !merged )
			{
				this->m_spots.push_back( { pos, { i } } );
			}
		}
	}

	bool grenade_helper::save_custom_locked( ) const
	{
		std::string out{};
		out += "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";
		out += "\tMapName = \"" + kv_escape( this->m_map ) + "\"\n\tScreenText = \n\t{\n\t}\n";

		auto index{ 0 };
		const auto vec = []( const math::vector3& v ) { return "[ " + fmt_float( v.x ) + ", " + fmt_float( v.y ) + ", " + fmt_float( v.z ) + " ]"; };
		for ( const auto& l : this->m_lineups )
		{
			if ( l.origin != source::custom )
			{
				continue;
			}

			const auto eye = l.stand + math::vector3{ 0.0f, 0.0f, l.crouch ? k_crouch_eye : k_stand_eye };
			const auto aim = eye + angle_forward( l.pitch, l.yaw ) * 120.0f;

			out += "\tMapAnnotationNode" + std::to_string( index++ ) + " = \n\t{\n";
			out += "\t\tEnabled = true\n\t\tType = \"grenade\"\n\t\tId = \"" + kv_escape( l.id ) + "\"\n\t\tSubType = \"main\"\n";
			out += "\t\tPosition = " + vec( l.stand ) + "\n";
			out += "\t\tAngles = [ 0.0, " + fmt_float( l.yaw ) + ", 0.0 ]\n";
			out += "\t\tVisiblePfx = true\n\t\tTextPositionOffset = [ 0.0, 0.0, 60.0 ]\n\t\tTextFacePlayer = true\n\t\tTextHorizontalAlign = \"center\"\n\t\tRevealOnSuccess = false\n";
			out += "\t\tTitle = \n\t\t{\n\t\t\tText = \"" + kv_escape( l.name ) + "\"\n\t\t\tFontSize = 125\n\t\t\tFadeInDist = 600.0\n\t\t\tFadeOutDist = 40.0\n\t\t\tShowBackground = true\n\t\t}\n";
			out += "\t\tDesc = \n\t\t{\n\t\t\tText = \"" + kv_escape( l.desc ) + "\"\n\t\t\tFontSize = 75\n\t\t\tFadeInDist = 300.0\n\t\t\tFadeOutDist = 40.0\n\t\t\tShowBackground = true\n\t\t}\n";
			out += std::string{ "\t\tJumpThrow = " } + ( l.jump ? "true" : "false" ) + "\n";
			out += std::string{ "\t\tGrenadeType = \"" } + nade_to_annotation( l.type ) + "\"\n";
			out += "\t\tAmphsStrength = " + std::to_string( static_cast< int >( l.power ) ) + "\n";
			out += std::string{ "\t\tAmphsCrouch = " } + ( l.crouch ? "true" : "false" ) + "\n";
			out += std::string{ "\t\tAmphsManual = " } + ( l.manual ? "true" : "false" ) + "\n";
			out += "\t\tAmphsRunTicks = " + std::to_string( l.run_ticks ) + "\n";
			out += "\t\tAmphsStrafe = " + std::to_string( l.strafe ) + "\n";
			out += "\t\tAmphsJumpDelayTicks = " + std::to_string( l.jump_delay_ticks ) + "\n";
			if ( l.power_fraction >= 0.0f )
			{
				out += "\t\tAmphsPowerFraction = " + fmt_float( l.power_fraction ) + "\n";
			}
			out += "\t}\n";

			if ( l.has_land )
			{
				out += "\tMapAnnotationNode" + std::to_string( index++ ) + " = \n\t{\n";
				out += "\t\tEnabled = true\n\t\tType = \"grenade\"\n\t\tId = \"" + kv_escape( l.id ) + "-land\"\n\t\tSubType = \"destination\"\n";
				out += "\t\tPosition = " + vec( l.land ) + "\n\t\tAngles = [ 0.0, 0.0, 0.0 ]\n";
				out += "\t\tVisiblePfx = true\n\t\tTextPositionOffset = [ 0.0, 0.0, 0.0 ]\n\t\tTextFacePlayer = false\n\t\tTextHorizontalAlign = \"center\"\n\t\tRevealOnSuccess = false\n";
				out += "\t\tTitle = \n\t\t{\n\t\t\tText = \"\"\n\t\t\tFontSize = 75\n\t\t\tFadeInDist = 50.0\n\t\t\tFadeOutDist = -1.0\n\t\t\tShowBackground = true\n\t\t}\n";
				out += "\t\tDesc = \n\t\t{\n\t\t\tText = \"\"\n\t\t\tFontSize = 75\n\t\t\tFadeInDist = 50.0\n\t\t\tFadeOutDist = -1.0\n\t\t\tShowBackground = true\n\t\t}\n";
				out += "\t\tMasterNodeId = \"" + kv_escape( l.id ) + "\"\n\t\tDistanceThreshold = 80.0\n\t}\n";
			}

			out += "\tMapAnnotationNode" + std::to_string( index++ ) + " = \n\t{\n";
			out += "\t\tEnabled = true\n\t\tType = \"grenade\"\n\t\tId = \"" + kv_escape( l.id ) + "-aim\"\n\t\tSubType = \"aim_target\"\n";
			out += "\t\tPosition = " + vec( aim ) + "\n";
			out += "\t\tAngles = [ " + fmt_float( l.pitch ) + ", " + fmt_float( l.yaw ) + ", 0.0 ]\n";
			out += "\t\tVisiblePfx = true\n\t\tTextPositionOffset = [ 0.0, 0.0, 30.0 ]\n\t\tTextFacePlayer = false\n\t\tTextHorizontalAlign = \"center\"\n\t\tRevealOnSuccess = false\n";
			out += "\t\tTitle = \n\t\t{\n\t\t\tText = \"" + kv_escape( l.name ) + "\"\n\t\t\tFontSize = 125\n\t\t\tFadeInDist = 50.0\n\t\t\tFadeOutDist = -1.0\n\t\t\tShowBackground = true\n\t\t}\n";
			out += "\t\tDesc = \n\t\t{\n\t\t\tText = \"\"\n\t\t\tFontSize = 75\n\t\t\tFadeInDist = 50.0\n\t\t\tFadeOutDist = -1.0\n\t\t\tShowBackground = true\n\t\t}\n";
			out += "\t\tMasterNodeId = \"" + kv_escape( l.id ) + "\"\n\t}\n";
		}
		out += "}\n";

		const auto path = user_dir( ) + L"\\amphs_" + widen( this->m_map ) + L".txt";
		const auto pending = path + L".pending";
		std::ofstream f( pending, std::ios::binary | std::ios::trunc );
		if ( !f )
		{
			return false;
		}
		f.write( out.data( ), static_cast< std::streamsize >( out.size( ) ) );
		f.flush( );
		const auto written = static_cast< bool >( f );
		f.close( );
		if ( !written || f.fail( ) ) return false;
		return MoveFileExW( pending.c_str( ), path.c_str( ), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ) != FALSE;
	}

	void grenade_helper::set_status( std::string text )
	{
		std::scoped_lock lock( this->m_ui_mutex );
		this->m_summary.status = std::move( text );
		this->m_summary.status_time = std::chrono::steady_clock::now( );
	}

	void grenade_helper::process_requests( )
	{
		std::vector<request> requests{};
		{
			std::scoped_lock lock( this->m_ui_mutex );
			requests.swap( this->m_requests );
		}
		if ( requests.empty( ) )
		{
			return;
		}

		std::scoped_lock lock( this->m_mutex );
		if ( this->m_map.empty( ) )
		{
			this->set_status( "join a map first" );
			return;
		}

		const auto find_custom = [ & ]( const std::string& id )
			{
				return std::ranges::find_if( this->m_lineups, [ & ]( const lineup& l ) { return l.origin == source::custom && l.id == id; } );
			};

		const auto previous_lineups = this->m_lineups;
		const auto previous_recent = this->m_recent;
		auto dirty{ false };
		for ( auto& r : requests )
		{
			switch ( r.kind )
			{
			case request_kind::save_recent:
			{
				const auto it = std::ranges::find_if( this->m_recent, [ & ]( const lineup& l ) { return l.id == r.id; } );
				if ( it == this->m_recent.end( ) )
				{
					break;
				}
				auto l = *it;
				if ( !r.name.empty( ) ) l.name = r.name.substr( 0, 48 );
				l.origin = source::custom;
				this->m_recent.erase( it );
				this->set_status( "saved: " + l.name );
				this->m_lineups.push_back( std::move( l ) );
				dirty = true;
				break;
			}
			case request_kind::discard_recent:
				std::erase_if( this->m_recent, [ & ]( const lineup& l ) { return l.id == r.id; } );
				break;
			case request_kind::delete_custom:
				if ( const auto it = find_custom( r.id ); it != this->m_lineups.end( ) )
				{
					this->set_status( "deleted: " + it->name );
					this->m_lineups.erase( it );
					dirty = true;
				}
				break;
			case request_kind::rename_custom:
				if ( const auto it = find_custom( r.id ); it != this->m_lineups.end( ) && !r.name.empty( ) )
				{
					it->name = r.name.substr( 0, 48 );
					dirty = true;
				}
				break;
			case request_kind::import:
			{
				if ( r.name.empty( ) || r.name != this->m_map )
				{
					this->set_status( "lineup belongs to another map - refresh the library" );
					break;
				}
				auto l = std::move( r.data );
				l.origin = source::custom;
				if ( l.id.empty( ) ) l.id = make_id( );
				if ( const auto it = find_custom( l.id ); it != this->m_lineups.end( ) )
				{
					*it = l;
				}
				else
				{
					this->m_lineups.push_back( l );
				}
				this->set_status( "added: " + l.name );
				dirty = true;
				break;
			}
			}
		}

		if ( dirty )
		{
			this->m_target = -1;
			this->m_phase = phase::idle;
			this->rebuild_spots_locked( );
			if ( !this->save_custom_locked( ) )
			{
				this->m_lineups = previous_lineups;
				this->m_recent = previous_recent;
				this->rebuild_spots_locked( );
				this->set_status( "save failed - previous library and recent throws kept" );
			}
		}

		std::scoped_lock ui( this->m_ui_mutex );
		this->m_summary.custom = static_cast< int >( std::ranges::count_if( this->m_lineups, []( const lineup& l ) { return l.origin == source::custom; } ) );
	}

	// ======================================================================== gravador

	void grenade_helper::record_tick( systems::input::usercmd* cmd, const systems::local::snapshot& local, std::uintptr_t weapon, int held )
	{
		( void ) local;
		const auto& pre = systems::g_prediction.pre( );

		tick_snap snap{};
		snap.origin = pre.networked_origin;
		snap.speed = std::sqrt( pre.networked_velocity.x * pre.networked_velocity.x + pre.networked_velocity.y * pre.networked_velocity.y );
		snap.buttons = cmd->buttons.value;
		snap.held = held;
		snap.on_ground = ( pre.flags & cstypes::entity_flags::on_ground ) != 0;
		snap.throw_strength = weapon ? memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ) : 0.0f;
		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( base && base->viewangles( ) )
		{
			snap.forward = base->forwardmove( );
			snap.left = base->leftmove( );
			snap.pitch = base->viewangles( )->x( );
			snap.yaw = base->viewangles( )->y( );
		}
		else
		{
			const auto view = systems::g_input.get_view_angles( );
			snap.pitch = view.x;
			snap.yaw = view.y;
		}

		// m_fThrowTime 0 -> >0 = o release foi processado no cmd anterior
		const auto throw_time = weapon ? memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) ) : 0.0f;
		const auto fresh = weapon && weapon == this->m_last_weapon && this->m_last_throw_time <= 0.0f && throw_time > 0.0f;
		this->m_last_throw_time = throw_time;
		this->m_last_weapon = weapon;

		const auto at = [ & ]( int back ) -> const tick_snap&
			{
				return this->m_history[ static_cast< std::size_t >( ( this->m_history_head - 1 - back + k_history * 2 ) % k_history ) ];
			};

		if ( fresh && !this->m_owns_input.load( ) && this->m_history_count > 2 )
		{
			constexpr auto atk = cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack;
			constexpr auto moves = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
			const auto n = this->m_history_count;

			// tick do release = a mais recente em que o ataque deixou de estar apertado
			auto rel{ -1 };
			for ( auto b = 0; b + 1 < n && b < 32; ++b )
			{
				if ( !( at( b ).buttons & atk ) && ( at( b + 1 ).buttons & atk ) )
				{
					rel = b;
					break;
				}
			}

			if ( rel >= 0 && at( rel + 1 ).held >= 0 && at( rel + 1 ).held <= static_cast< int >( nade::molotov ) )
			{
				const auto& r = at( rel );
				const auto& prev = at( rel + 1 );

				lineup l{};
				l.type = static_cast< nade >( prev.held );
				l.origin = source::custom;
				l.id = make_id( );
				const auto left = ( prev.buttons & cstypes::command_buttons::in_attack ) != 0;
				const auto right = ( prev.buttons & cstypes::command_buttons::in_second_attack ) != 0;
				l.power = left && right ? strength::middle : right ? strength::right : strength::left;
				// carga exata no instante anterior ao release (prev ainda esta com o
				// botao apertado) - reproduz o toque rapido certo em vez de forcar
				// carga maxima so porque o botao usado foi o "left click".
				l.power_fraction = std::clamp( prev.throw_strength, 0.0f, 1.0f );
				l.pitch = std::clamp( r.pitch, -89.0f, 89.0f );
				l.yaw = normalize_yaw( r.yaw );
				l.crouch = ( r.buttons & cstypes::command_buttons::in_duck ) != 0;
				l.stand = r.origin;

				// Tick de referencia pra procurar a corrida: se o release ja foi no ar
				// (jumpthrow), a corrida - se houver - aconteceu ANTES de sair do chao,
				// nao antes do release. As duas deteccoes (pulo e corrida) tem que
				// concordar nesse ponto, senao uma corrida com pulo nunca e detectada
				// (r.on_ground vira false e a deteccao de corrida, que exigia
				// r.on_ground, nunca rodava - bug: corrida+pulo nao reproduzia nada).
				auto ground_tick = rel;

				const auto jump_edge = ( r.buttons & cstypes::command_buttons::in_jump ) && !( prev.buttons & cstypes::command_buttons::in_jump );
				if ( jump_edge && r.on_ground )
				{
					l.jump = true;
				}
				else if ( !r.on_ground )
				{
					// ja no ar: acha onde saiu do chao. 1 tick de diferenca = jumpthrow normal
					auto ground{ -1 };
					for ( auto b = rel + 1; b < n && b < rel + 64; ++b )
					{
						if ( at( b ).on_ground )
						{
							ground = b;
							break;
						}
					}
					l.jump = ground >= 0 && ( at( ground ).buttons & cstypes::command_buttons::in_jump );
					l.jump_delay_ticks = l.jump ? std::min( ground - rel, 32 ) : 0;
					l.manual = !l.jump || ground - rel > 32;
					if ( ground >= 0 )
					{
						l.stand = at( ground ).origin;
						ground_tick = ground;
					}
				}

				const auto& g = at( ground_tick );
				if ( g.on_ground && g.speed >= 5.0f )
				{
					// Replay starts stationary and uses the release yaw throughout.
					// Validate the entire run, including the stationary launch command.
					auto b{ ground_tick };
					while ( b + 1 < n && at( b ).speed > 1.0f )
					{
						++b;
					}
					auto ok = at( b ).speed <= 1.0f;

					constexpr auto k_forward_left = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_moveleft;
					constexpr auto k_forward_right = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_moveright;
					auto strafe{ 0 };
					auto strafe_known{ false };

					for ( auto k = ground_tick; ok && k <= b; ++k )
					{
						const auto& sample = at( k );
						if ( sample.held != prev.held || !sample.on_ground
							|| std::abs( normalize_yaw( sample.yaw - l.yaw ) ) > 0.25f
							|| ( sample.buttons & cstypes::command_buttons::in_sprint )
							|| ( ( sample.buttons & cstypes::command_buttons::in_duck ) != 0 ) != l.crouch )
						{ ok = false; break; }
						const auto pressed = sample.buttons & moves;
						const auto this_strafe = pressed == k_forward_left ? -1 : pressed == k_forward_right ? 1
							: pressed == cstypes::command_buttons::in_forward ? 0 : -2;

						if ( sample.forward < 0.99f || std::abs( sample.left - ( this_strafe < 0 ? 1.0f : this_strafe > 0 ? -1.0f : 0.0f ) ) > 0.01f )
						{ ok = false; break; }
						if ( this_strafe == -2 )
						{
							ok = false; // largou o W, andou pra tras, ou strafou pros dois lados - nao reproduzivel
						}
						else if ( !strafe_known )
						{
							strafe = this_strafe;
							strafe_known = true;
						}
						else if ( this_strafe != strafe )
						{
							ok = false; // trocou de direcao no meio da corrida
						}
					}

					auto run = b - ground_tick;

					if ( ok && run >= 1 && run <= 128 )
					{
						l.run_ticks = run;
						l.strafe = strafe;
						l.stand = at( b ).origin;
					}
					else
					{
						l.manual = true;
					}
				}

				// The compact technique cannot reproduce a one-command step from
				// rest or a direction change in the air; retain it as a manual lineup.
				if ( l.run_ticks == 0 && ( r.buttons & moves ) ) l.manual = true;
				for ( auto k = rel; k < ground_tick; ++k )
				{
					if ( std::abs( normalize_yaw( at( k ).yaw - l.yaw ) ) > 0.25f
						|| at( k ).buttons & cstypes::command_buttons::in_sprint
						|| ( at( k ).buttons & moves ) != ( g.buttons & moves ) ) l.manual = true;
				}

				l.name = std::string{ k_type_names[ static_cast< int >( l.type ) ] } + " #" + std::to_string( ++this->m_record_counter );

				{
					std::scoped_lock lock( this->m_mutex );
					if ( this->m_track.active ) this->finish_recent_locked( this->m_track.lineup_id );
					this->m_recent.insert( this->m_recent.begin( ), l );
					if ( this->m_recent.size( ) > 12 ) this->m_recent.pop_back( );
				}

				// granadas que ja existiam nao sao a nossa
				this->m_known_projectiles.clear( );
				for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
				{
					if ( e.ptr ) this->m_known_projectiles.insert( e.ptr );
				}
				this->m_track = { l.id, 0, {}, 0, 0, true };
				// Persist position/technique now. A map change or another throw must
				// not discard them while waiting for the optional landing point.
				if ( settings::g_misc.m_grenade_helper.auto_save.value )
				{
					std::scoped_lock lock( this->m_mutex );
					this->finish_recent_locked( l.id );
				}
				if ( !settings::g_misc.m_grenade_helper.auto_save.value )
					this->set_status( "recorded: " + l.name + " (" + technique_label( l ) + ")" );
			}
		}

		this->m_history[ static_cast< std::size_t >( this->m_history_head ) ] = snap;
		this->m_history_head = ( this->m_history_head + 1 ) % k_history;
		this->m_history_count = std::min( this->m_history_count + 1, k_history );
	}

	void grenade_helper::finish_recent_locked( const std::string& id )
	{
		const auto it = std::ranges::find_if( this->m_recent, [ & ]( const lineup& l ) { return l.id == id; } );
		if ( it == this->m_recent.end( ) )
		{
			// A throw can be saved before landing; update that same durable record.
			const auto saved = std::ranges::find_if( this->m_lineups, [ & ]( const lineup& l ) { return l.origin == source::custom && l.id == id; } );
			if ( saved != this->m_lineups.end( ) && this->m_track.entity )
			{
				saved->land = this->m_track.last;
				saved->has_land = true;
				if ( !this->save_custom_locked( ) ) this->set_status( "landing save failed - throw position is already saved" );
			}
			return;
		}
		if ( this->m_track.entity )
		{
			it->land = this->m_track.last;
			it->has_land = true;
		}
		if ( settings::g_misc.m_grenade_helper.auto_save.value && !this->m_map.empty( ) )
		{
			auto l = *it;
			this->m_lineups.push_back( std::move( l ) );
			if ( !this->save_custom_locked( ) )
			{
				this->m_lineups.pop_back( );
				this->set_status( "save failed - throw kept in recent throws" );
				return;
			}
			this->m_recent.erase( it );
			this->rebuild_spots_locked( );
			this->set_status( "auto saved: " + this->m_lineups.back( ).name );
			std::scoped_lock ui( this->m_ui_mutex );
			++this->m_summary.custom;
		}
	}

	void grenade_helper::track_landing( const systems::local::snapshot& local )
	{
		if ( !this->m_track.active )
		{
			return;
		}

		const auto finalize = [ & ]( )
			{
				std::scoped_lock lock( this->m_mutex );
				this->finish_recent_locked( this->m_track.lineup_id );
				this->m_track.active = false;
			};

		if ( ++this->m_track.ticks > 64 * 8 || !local.controller )
		{
			finalize( );
			return;
		}

		const auto local_handle = memory::read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
		const auto origin_of = []( std::uintptr_t entity )
			{
				const auto node = memory::read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
				return node ? memory::read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ) : math::vector3{};
			};

		auto alive{ false };
		for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
		{
			if ( !e.ptr )
			{
				continue;
			}
			if ( this->m_track.entity )
			{
				alive |= e.ptr == this->m_track.entity;
				continue;
			}
			if ( this->m_known_projectiles.contains( e.ptr ) )
			{
				continue;
			}
			this->m_known_projectiles.insert( e.ptr );
			if ( memory::read<std::uint32_t>( e.ptr + SCHEMA( "C_BaseGrenade", "m_hThrower"_hash ) ) == local_handle )
			{
				this->m_track.entity = e.ptr;
				this->m_track.last = origin_of( e.ptr );
				alive = true;
			}
		}

		if ( !this->m_track.entity )
		{
			// a granada ainda nao saiu da mao; 2 s sem aparecer = desiste da queda
			if ( this->m_track.ticks > 128 )
			{
				finalize( );
			}
			return;
		}

		if ( !alive )
		{
			// explodiu/sumiu (molotov vira inferno, flash/HE explodem): ultima posicao
			finalize( );
			return;
		}

		const auto pos = origin_of( this->m_track.entity );
		this->m_track.still_ticks = ( pos - this->m_track.last ).length( ) < 0.3f ? this->m_track.still_ticks + 1 : 0;
		this->m_track.last = pos;
		if ( this->m_track.still_ticks >= 16 )
		{
			finalize( );
		}
	}

	// ======================================================================== selecao

	bool grenade_helper::type_visible( nade type, nade held, bool holding ) const
	{
		const auto& cfg = settings::g_misc.m_grenade_helper;
		if ( holding )
		{
			return type == held;
		}
		if ( !cfg.show_unarmed.value || type == nade::decoy )
		{
			return false;
		}
		// blank profile zera o multicombo: nenhum marcado = todos
		if ( std::ranges::none_of( cfg.types.values, []( bool v ) { return v; } ) )
		{
			return true;
		}
		return cfg.types[ static_cast< std::size_t >( type ) ];
	}

	int grenade_helper::pick_target( const math::vector3& origin, const math::vector3& view, nade held, bool for_auto ) const
	{
		const auto& cfg = settings::g_misc.m_grenade_helper;
		const auto radius = std::clamp( cfg.activation_radius.value, 16.0f, 1000.0f );

		auto best{ -1 };
		auto best_score{ std::numeric_limits<float>::max( ) };
		for ( auto i = 0; i < static_cast< int >( this->m_lineups.size( ) ); ++i )
		{
			const auto& l = this->m_lineups[ i ];
			if ( l.type != held || ( l.manual && !cfg.show_manual.value ) )
			{
				continue;
			}
			if ( for_auto && l.origin != source::custom && !cfg.auto_presets.value )
			{
				continue;
			}
			const auto d = l.stand - origin;
			const auto dist = std::sqrt( d.x * d.x + d.y * d.y );
			if ( dist > radius || std::abs( d.z ) > 72.0f )
			{
				continue;
			}
			const auto dp = l.pitch - view.x;
			const auto dy = normalize_yaw( l.yaw - view.y );
			const auto score = std::sqrt( dp * dp + dy * dy ) + dist * 0.08f;
			if ( score < best_score )
			{
				best_score = score;
				best = i;
			}
		}
		return best;
	}

	// ======================================================================== input

	void grenade_helper::apply_angles( systems::input::usercmd* cmd, float pitch, float yaw )
	{
		if ( const auto base = cmd->csgo_user_cmd.mutable_base( ) )
		{
			if ( const auto angles = base->mutable_viewangles( ) )
			{
				angles->set_x( pitch );
				angles->set_y( yaw );
				angles->set_z( 0.0f );
			}
		}

		// O CS2 arremessa com o angulo do historico de input (por subtick) do cmd,
		// nao so com o viewangles: cada frame renderizado no tick gravou ali o
		// angulo que tinha, com o mouse do jogador junto. Sem carimbar todas as
		// entradas o lineup erra (era o "nenhuma acerta"). So mexe em entrada
		// que ja tem view_angles (mutable_*
		// em ponteiro nulo liga has-bits e pode quebrar o CRC).
		const auto history = cmd->csgo_user_cmd.input_history_size( );
		for ( auto i = 0; i < history; ++i )
		{
			const auto entry = cmd->csgo_user_cmd.mutable_input_history( i );
			if ( !entry || !entry->view_angles( ) )
			{
				continue;
			}
			if ( const auto angles = entry->mutable_view_angles( ) )
			{
				angles->set_x( pitch );
				angles->set_y( yaw );
			}
		}

		systems::g_input.set_view_angles( { pitch, yaw, 0.0f } );
	}

	void grenade_helper::hold_still( systems::input::usercmd* cmd )
	{
		constexpr auto move_mask = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
		cmd->buttons.value &= ~static_cast< std::uintptr_t >( move_mask );
		if ( const auto base = cmd->csgo_user_cmd.mutable_base( ) )
		{
			base->set_forwardmove( 0.0f );
			base->set_leftmove( 0.0f );
		}
	}

	void grenade_helper::drive_movement( systems::input::usercmd* cmd, const lineup& target, const math::vector3& origin, const math::vector3& velocity, float yaw )
	{
		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		// "arrive": velocidade desejada cai com a raiz da distancia (frenagem ~ atrito),
		// e nunca passa do que leva ao alvo em ~2 ticks, pra nao ultrapassar.
		const math::vector3 d{ target.stand.x - origin.x, target.stand.y - origin.y, 0.0f };
		const auto dist = std::sqrt( d.x * d.x + d.y * d.y );
		constexpr auto k_decel{ 300.0f };
		auto desired_speed = std::min( 240.0f, std::sqrt( 2.0f * k_decel * std::max( dist - 0.2f, 0.0f ) ) );
		desired_speed = std::min( desired_speed, dist / cstypes::tick_interval * 0.5f );

		math::vector3 desired{};
		if ( dist > 0.01f )
		{
			desired = d * ( desired_speed / dist );
		}

		const math::vector3 dv{ desired.x - velocity.x, desired.y - velocity.y, 0.0f };
		const auto dv_len = std::sqrt( dv.x * dv.x + dv.y * dv.y );

		this->hold_still( cmd );
		if ( dv_len < 3.0f )
		{
			return;
		}

		// aceleracao do CS ~ 21 u/s por tick com input cheio: dosa o analogico
		const auto mag = std::clamp( dv_len / 22.0f, 0.15f, 1.0f );
		const auto wx = dv.x / dv_len * mag;
		const auto wy = dv.y / dv_len * mag;
		const auto yr = math::helpers::deg_to_rad( yaw );
		const auto forward = wx * std::cos( yr ) + wy * std::sin( yr );
		const auto left = -wx * std::sin( yr ) + wy * std::cos( yr );

		base->set_forwardmove( forward );
		base->set_leftmove( left );

		auto buttons = cmd->buttons.value;
		if ( forward > 0.001f ) buttons |= cstypes::command_buttons::in_forward;
		else if ( forward < -0.001f ) buttons |= cstypes::command_buttons::in_back;
		if ( left > 0.001f ) buttons |= cstypes::command_buttons::in_moveleft;
		else if ( left < -0.001f ) buttons |= cstypes::command_buttons::in_moveright;
		cmd->buttons.value = buttons;
	}

	void grenade_helper::abort_execution( )
	{
		std::scoped_lock lock( this->m_mutex );
		this->m_phase = phase::idle;
		this->m_target = -1;
		this->m_owns_input.store( false );
	}

	void grenade_helper::on_create_move( systems::input::usercmd* cmd )
	{
		const auto& cfg = settings::g_misc.m_grenade_helper;
		const auto local = systems::g_local.get( );

		if ( !cfg.enabled.value )
		{
			this->m_history_count = 0;
			this->m_last_weapon = 0;
			this->m_input_initialized = false;
			if ( this->m_phase != phase::idle )
			{
				this->abort_execution( );
			}
			return;
		}

		if ( this->m_phase == phase::idle || this->m_phase == phase::approach )
		{
			this->ensure_map( );
			this->process_requests( );
		}

		const auto& ctx = combat::g_shared.ctx( );
		std::optional<nade> held{};
		if ( ctx.weapon_type == cstypes::weapon_type::grenade && ctx.weapon_vdata )
		{
			held = nade_from_weapon( ctx.weapon_vdata );
		}
		this->m_held.store( held ? static_cast< int >( *held ) : -1 );

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !local.pawn || !local.is_alive || !base || systems::g_local.is_in_cinematic( ) )
		{
			this->m_history_count = 0;
			this->abort_execution( );
			return;
		}

		if ( cfg.auto_record.value )
		{
			this->record_tick( cmd, local, held ? ctx.weapon : 0, held ? static_cast< int >( *held ) : -1 );
		}
		else
		{
			this->m_history_count = 0;
			this->m_last_weapon = 0;
		}
		this->track_landing( local );

		const auto key = cfg.auto_throw.value;
		if ( !key )
		{
			this->m_key_latched = false;
		}

		std::scoped_lock lock( this->m_mutex );

		const auto committed = this->m_phase == phase::pull || this->m_phase == phase::run || this->m_phase == phase::jump || this->m_phase == phase::release || this->m_phase == phase::follow;
		const auto finish = [ & ]( std::string status )
			{
				this->m_phase = phase::idle;
				this->m_target = -1;
				this->m_key_latched = true;
				this->m_owns_input.store( false );
				this->set_status( std::move( status ) );
			};

		if ( !committed )
		{
			if ( !key || this->m_key_latched || !held || *held == nade::decoy )
			{
				this->m_phase = phase::idle;
				this->m_target = -1;
				this->m_owns_input.store( false );
				return;
			}

			if ( this->m_phase == phase::idle )
			{
				const auto view = systems::g_input.get_view_angles( );
				const auto& here = systems::g_prediction.pre( ).networked_origin;
				this->m_target = this->pick_target( here, view, *held, true );
				if ( this->m_target < 0 )
				{
					// so tem preset perto e o usuario nao liberou preset pro auto
					finish( this->pick_target( here, view, *held ) >= 0 ? "preset grenades are off for auto" : "no lineup in range" );
					return;
				}
				this->m_input_initialized = false;
				this->m_phase = phase::approach;
				this->m_aim_start_pitch = view.x;
				this->m_aim_start_yaw = view.y;
				this->m_aim_progress = 0.0f;
				this->m_stable_ticks = 0;
				this->m_phase_ticks = 0;
				this->m_total_ticks = 0;
			}
		}

		if ( this->m_target < 0 || this->m_target >= static_cast< int >( this->m_lineups.size( ) ) )
		{
			this->m_phase = phase::idle;
			this->m_owns_input.store( false );
			return;
		}

		const auto target = this->m_lineups[ this->m_target ];
		if ( !held || *held != target.type )
		{
			finish( committed ? "grenade switched - stopped" : "wrong grenade" );
			return;
		}

		this->m_owns_input.store( true );
		constexpr auto technique_buttons = cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack
			| cstypes::command_buttons::in_jump | cstypes::command_buttons::in_duck | cstypes::command_buttons::in_sprint
			| cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
		if ( !this->m_input_initialized )
		{
			this->m_previous_buttons = cmd->buttons.value;
			this->m_input_initialized = true;
		}
		struct button_guard
		{
			systems::input::usercmd* cmd;
			std::uint64_t& previous;
			std::uint64_t mask;
			~button_guard( )
			{
				cmd->buttons.value_changed = ( cmd->buttons.value_changed & ~mask ) | ( ( previous ^ cmd->buttons.value ) & mask );
				cmd->buttons.value_scroll &= ~mask;
				previous = cmd->buttons.value;
			}
		} sync_buttons{ cmd, this->m_previous_buttons, technique_buttons };
		cmd->buttons.value &= ~static_cast< std::uint64_t >( technique_buttons );
		++this->m_total_ticks;
		++this->m_phase_ticks;

		// Dono do movimento desta tick: tira os passos de subtick de quem rodou antes
		// (strafers/bhop) pra nao somar analogico por cima do nosso.
		systems::g_input.desubtick( cmd );

		const auto& pre = systems::g_prediction.pre( );
		const auto origin = pre.networked_origin;
		const math::vector3 velocity{ pre.networked_velocity.x, pre.networked_velocity.y, 0.0f };
		const auto speed = std::sqrt( velocity.x * velocity.x + velocity.y * velocity.y );
		const auto on_ground = ( pre.flags & cstypes::entity_flags::on_ground ) != 0;
		const auto dist = std::sqrt( ( target.stand.x - origin.x ) * ( target.stand.x - origin.x ) + ( target.stand.y - origin.y ) * ( target.stand.y - origin.y ) );

		// Agachado ou em pe conforme o lineup (inclusive tirando o ctrl do jogador),
		// e so solta depois da animacao de agachar/levantar terminar: a altura do
		// olho muda o ponto de saida da granada.
		if ( target.crouch )
		{
			cmd->buttons.value |= cstypes::command_buttons::in_duck;
		}
		else
		{
			cmd->buttons.value &= ~static_cast< std::uintptr_t >( cstypes::command_buttons::in_duck );
		}
		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		const auto duck_amount = movement_services ? memory::read<float>( movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckAmount"_hash ) ) : 0.0f;
		const auto stance_ready = target.crouch ? duck_amount >= 0.99f : duck_amount <= 0.01f;

		const auto attack_bits = target.power == strength::left ? cstypes::command_buttons::in_attack
			: target.power == strength::right ? cstypes::command_buttons::in_second_attack
			: ( cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack );
		// carga exata gravada (toque rapido inclusive) quando disponivel; senao cai
		// no valor cheio/meio/zero do botao (pacotes sem gravacao fina de carga).
		const auto target_power = target.power_fraction >= 0.0f ? target.power_fraction : strength_value( target.power );
		const auto weapon = ctx.weapon;

		// Corrida gravada: forward sempre, + a tecla de strafe (-1 esquerda,
		// 1 direita) se o lineup foi gravado assim. leftmove positivo = moveleft
		// (mesma convencao de drive_movement).
		const auto apply_run_movement = [ & ]( )
			{
				if ( target.run_ticks <= 0 )
				{
					return;
				}

				base->set_forwardmove( 1.0f );
				base->set_leftmove( target.strafe < 0 ? 1.0f : target.strafe > 0 ? -1.0f : 0.0f );
				cmd->buttons.value |= cstypes::command_buttons::in_forward;
				if ( target.strafe < 0 ) cmd->buttons.value |= cstypes::command_buttons::in_moveleft;
				else if ( target.strafe > 0 ) cmd->buttons.value |= cstypes::command_buttons::in_moveright;
			};

		switch ( this->m_phase )
		{
		case phase::approach:
		{
			const auto aim_time = std::clamp( cfg.aim_time.value, 0.0f, 2.0f );
			this->m_aim_progress = aim_time <= 0.001f ? 1.0f : std::min( 1.0f, this->m_aim_progress + cstypes::tick_interval / aim_time );
			const auto t = this->m_aim_progress;
			const auto eased = t * t * ( 3.0f - 2.0f * t );
			const auto pitch = this->m_aim_start_pitch + ( target.pitch - this->m_aim_start_pitch ) * eased;
			const auto yaw = normalize_yaw( this->m_aim_start_yaw + normalize_yaw( target.yaw - this->m_aim_start_yaw ) * eased );
			this->apply_angles( cmd, pitch, yaw );

			// o jogador pode ter puxado o pino na mao: nao deixa soltar no caminho
			if ( memory::read<bool>( weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) ) )
			{
				cmd->buttons.value |= attack_bits;
			}

			if ( cfg.auto_move.value )
			{
				this->drive_movement( cmd, target, origin, velocity, yaw );
			}

			const auto at_spot = dist <= k_arrive_dist && std::abs( target.stand.z - origin.z ) <= 6.0f && speed <= k_arrive_speed && on_ground;
			this->m_stable_ticks = at_spot && t >= 1.0f ? this->m_stable_ticks + 1 : 0;

			if ( this->m_stable_ticks >= 2 )
			{
				if ( target.manual )
				{
					finish( "aimed - finish manually: " + technique_label( target ) );
					return;
				}
				this->m_phase = phase::pull;
				this->m_phase_ticks = 0;
				this->m_last_power = -1.0f;
				this->set_status( "throwing: " + target.name );
			}
			else if ( this->m_total_ticks > 64 * 6 )
			{
				finish( "could not reach the spot" );
			}
			else if ( dist > std::clamp( cfg.activation_radius.value, 16.0f, 1000.0f ) * 1.5f )
			{
				finish( "moved away from the spot" );
			}
			else
			{
				this->set_status( cfg.auto_move.value || dist <= k_arrive_dist ? "lining up: " + target.name : "walk to the spot: " + target.name );
			}
			break;
		}

		case phase::pull:
		{
			this->apply_angles( cmd, target.pitch, target.yaw );
			this->hold_still( cmd );

			cmd->buttons.value |= attack_bits;
			if ( this->m_phase_ticks == 1 )
			{
				cmd->buttons.value_changed |= attack_bits;
			}

			const auto pin = memory::read<bool>( weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) );
			const auto power = memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) );
			// A forca vai ate o valor do botao (1 / 0.5 / 0) pelos DOIS lados: o
			// middle pode vir descendo de 1.0 e o right click desce ate 0. Pronto
			// quando: perto do alvo, OU cruzou o alvo desde o tick anterior (o passo
			// por tick pode pular uma janela estreita), OU ja parou no valor final do
			// botao (alvo gravado fora do caminho - nao adianta esperar mais).
			const auto terminal = strength_value( target.power );
			const auto crossed = this->m_last_power >= 0.0f && ( this->m_last_power - target_power ) * ( power - target_power ) <= 0.0f;
			const auto settled = std::abs( power - target_power ) < 0.02f || crossed || std::abs( power - terminal ) < 0.002f;
			this->m_last_power = power;
			const auto still = dist <= k_arrive_dist && std::abs( target.stand.z - origin.z ) <= 6.0f && speed <= k_arrive_speed && on_ground;
			if ( !still && cfg.auto_move.value ) this->drive_movement( cmd, target, origin, velocity, target.yaw );

			if ( pin && settled && still && stance_ready && this->m_phase_ticks >= 4 )
			{
				this->m_phase = target.run_ticks > 0 ? phase::run : target.jump && target.jump_delay_ticks > 0 ? phase::jump : phase::release;
				this->m_phase_ticks = 0;
			}
			else if ( this->m_phase_ticks > 64 * 2 )
			{
				if ( !pin )
				{
					// pino nunca saiu (arma nao pronta): soltar nao arremessa nada
					cmd->buttons.value &= ~static_cast< std::uintptr_t >( attack_bits );
					finish( "grenade not ready" );
					return;
				}
				this->set_status( "holding grenade - restore position and stance to continue" );
			}
			break;
		}

		case phase::run:
		{
			this->apply_angles( cmd, target.pitch, target.yaw );
			this->hold_still( cmd );
			apply_run_movement( );
			cmd->buttons.value |= attack_bits;
			if ( this->m_phase_ticks >= target.run_ticks )
			{
				this->m_phase = target.jump && target.jump_delay_ticks > 0 ? phase::jump : phase::release;
				this->m_phase_ticks = 0;
			}
			break;
		}

		case phase::jump:
		{
			this->apply_angles( cmd, target.pitch, target.yaw );
			this->hold_still( cmd );
			apply_run_movement( );
			cmd->buttons.value |= attack_bits;
			if ( this->m_phase_ticks == 1 )
			{
				cmd->buttons.value |= cstypes::command_buttons::in_jump;
				if ( const auto step = systems::g_input.acquire_subtick_step( base->mutable_subtick_moves( ) ) )
				{
					step->set_button( cstypes::command_buttons::in_jump );
					step->set_pressed( true );
					step->set_when( 1.0f / 64.0f );
					step->set_analog_forward_delta( 0.0f );
					step->set_analog_left_delta( 0.0f );
				}
			}
			if ( this->m_phase_ticks >= target.jump_delay_ticks )
			{
				this->m_phase = phase::release;
				this->m_phase_ticks = 0;
			}
			break;
		}

		case phase::release:
		{
			this->apply_angles( cmd, target.pitch, target.yaw );
			this->hold_still( cmd );
			apply_run_movement( );

			// jumpthrow = pulo e soltura no MESMO subtick (o "+jump;-attack" do bind)
			constexpr auto k_when{ 1.0f / 64.0f };
			auto* steps = base->mutable_subtick_moves( );
			if ( target.jump && target.jump_delay_ticks == 0 )
			{
				cmd->buttons.value |= cstypes::command_buttons::in_jump;
				cmd->buttons.value_changed |= cstypes::command_buttons::in_jump;
				if ( const auto step = systems::g_input.acquire_subtick_step( steps ) )
				{
					step->set_button( cstypes::command_buttons::in_jump );
					step->set_pressed( true );
					step->set_when( k_when );
					step->set_analog_forward_delta( 0.0f );
					step->set_analog_left_delta( 0.0f );
				}
			}

			cmd->buttons.value &= ~static_cast< std::uintptr_t >( attack_bits );
			cmd->buttons.value_changed |= attack_bits;
			for ( const auto bit : { cstypes::command_buttons::in_attack, cstypes::command_buttons::in_second_attack } )
			{
				if ( !( attack_bits & bit ) )
				{
					continue;
				}
				if ( const auto step = systems::g_input.acquire_subtick_step( steps ) )
				{
					step->set_button( bit );
					step->set_pressed( false );
					step->set_when( k_when );
					step->set_analog_forward_delta( 0.0f );
					step->set_analog_left_delta( 0.0f );
				}
			}

			this->m_phase = phase::follow;
			this->m_phase_ticks = 0;
			break;
		}

		case phase::follow:
		{
			// segura a mira ate a granada sair da mao (m_fThrowTime volta a 0 / troca de arma)
			this->apply_angles( cmd, target.pitch, target.yaw );
			this->hold_still( cmd );
			apply_run_movement( );
			if ( this->m_phase_ticks == 1 && target.jump )
			{
				cmd->buttons.value &= ~static_cast< std::uintptr_t >( cstypes::command_buttons::in_jump );
				cmd->buttons.value_changed |= cstypes::command_buttons::in_jump;
			}
			else
			{
				cmd->buttons.value &= ~static_cast< std::uintptr_t >( cstypes::command_buttons::in_jump );
			}
			cmd->buttons.value &= ~static_cast< std::uintptr_t >( attack_bits );

			const auto pin = memory::read<bool>( weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) );
			const auto throw_time = memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) );
			if ( ( this->m_phase_ticks >= 4 && !pin && throw_time <= 0.0f ) || this->m_phase_ticks > 48 )
			{
				finish( "thrown: " + target.name );
			}
			break;
		}

		default:
			break;
		}
	}

	// ======================================================================== render

	void grenade_helper::on_render( xdraw::draw_list& draw_list )
	{
		const auto& cfg = settings::g_misc.m_grenade_helper;

		// DIAG 2026-10-11 ("presets nao aparecem"): em qual portao o render para.
		{
			static auto s_last = std::chrono::steady_clock::time_point{ };
			const auto now = std::chrono::steady_clock::now( );
			if ( cfg.enabled.value && now - s_last > std::chrono::seconds( 2 ) )
			{
				s_last = now;
				const auto local = systems::g_local.get( );
				const auto org = systems::g_frame_data.origin( );
				std::size_t n_lineups{}, n_spots{};
				auto nearest{ std::numeric_limits<float>::max( ) };
				std::string map{};
				{
					std::scoped_lock lock( this->m_mutex );
					n_lineups = this->m_lineups.size( );
					n_spots = this->m_spots.size( );
					map = this->m_map;
					for ( const auto& s : this->m_spots )
					{
						nearest = std::min( nearest, ( s.pos - org ).length( ) );
					}
				}
				const auto& ctx = combat::g_shared.ctx( );
				diag::writef( diag::level::info,
					"[grenade helper diag] cam=%d cine=%d pawn=%d alive=%d map=%s lineups=%zu spots=%zu held=%d wtype=%u vdata=%d unarmed=%d manual=%d types=%d%d%d%d maxd=%.1f org=(%.0f %.0f %.0f) nearest=%.0f hide_builtin=%d",
					systems::g_view.has_camera( ), systems::g_local.is_in_cinematic( ), local.pawn != 0, local.is_alive, map.c_str( ), n_lineups, n_spots,
					this->m_held.load( ), ctx.weapon_type, ctx.weapon_vdata != 0, cfg.show_unarmed.value, cfg.show_manual.value,
					cfg.types[ 0 ], cfg.types[ 1 ], cfg.types[ 2 ], cfg.types[ 3 ], cfg.max_distance.value, org.x, org.y, org.z, nearest, cfg.hide_builtin.value );
			}
		}

		if ( !cfg.enabled.value || !systems::g_view.has_camera( ) || systems::g_local.is_in_cinematic( ) )
		{
			return;
		}
		const auto local = systems::g_local.get( );
		if ( !local.pawn || !local.is_alive )
		{
			return;
		}

		std::scoped_lock lock( this->m_mutex );
		if ( this->m_lineups.empty( ) )
		{
			return;
		}

		const auto held_raw = this->m_held.load( );
		const auto holding = held_raw >= 0 && held_raw < static_cast< int >( nade::count );
		const auto held = holding ? static_cast< nade >( held_raw ) : nade::count;
		if ( !holding && !cfg.show_unarmed.value )
		{
			return;
		}

		const auto origin = systems::g_frame_data.origin( );
		const auto view = systems::g_input.get_view_angles( );
		const auto max_units = std::clamp( cfg.max_distance.value, 2.0f, 200.0f ) * k_units_per_meter;
		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto cx = static_cast< float >( screen_w ) * 0.5f;
		const auto cy = static_cast< float >( screen_h ) * 0.5f;

		const auto color_of = [ & ]( nade type ) -> xdraw::color
			{
				switch ( type )
				{
				case nade::smoke: return cfg.smoke_color.value;
				case nade::flash: return cfg.flash_color.value;
				case nade::he: return cfg.he_color.value;
				case nade::molotov: return cfg.molotov_color.value;
				default: return { 200, 200, 200, 255 };
				}
			};
		const auto with_alpha = []( xdraw::color c, float a ) { c.a = static_cast< std::uint8_t >( std::clamp( static_cast< float >( c.a ) * a, 0.0f, 255.0f ) ); return c; };
		const auto visible = [ & ]( const lineup& l ) { return this->type_visible( l.type, held, holding ) && ( !l.manual || cfg.show_manual.value ); };

		// lineup que o auto throw pegaria agora (ou o que esta executando)
		auto highlight = this->m_target;
		if ( highlight < 0 && holding )
		{
			highlight = this->pick_target( origin, view, held );
		}

		xdraw::push_font( rendering::g_hud_fonts.medium[ rendering::fonts::size::petite ] );

		const auto text_centered = [ & ]( float x, float y, std::string_view text, xdraw::color col )
			{
				const auto [w, h] = xdraw::measure_text( text );
				draw_list.text( std::floorf( x - w * 0.5f ), std::floorf( y ), text, col, xdraw::text_style::outlined );
				return h;
			};

		// Relogio pro balanco do icone flutuante ("andar sozinho"): cada marker usa
		// a propria posicao como fase, entao nao balancam todos em sincronia.
		const auto now_s = std::chrono::duration<float>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		const auto bob = [ & ]( const math::vector3& p, float amplitude )
			{
				const auto phase = p.x * 0.013f + p.y * 0.017f + p.z * 0.029f;
				return std::sin( now_s * 2.2f + phase ) * amplitude;
			};

		// Mesma linguagem dos widgets do HUD (keybinds, hit log): vidro do tema,
		// capsula, texto em minusculas com a palavra que importa em destaque e o
		// resto apagado. Cor so onde carrega informacao: o tipo da granada no icone
		// e o verde de "pronto" (o mesmo do "ready" do movement record).
		const auto& st = xui::ctx( ).style;
		const xdraw::color k_ready{ 132, 235, 183, 255 };
		const auto fade_col = [ & ]( xdraw::color c, float a ) { return with_alpha( c, a ); };

		const auto glass = [ & ]( float x, float y, float w, float h, float alpha )
			{
				draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ 8.0f }, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * alpha ) } );
				auto tint = st.window_bg;
				tint.a = static_cast< std::uint8_t >( static_cast< float >( tint.a ) * 0.7f * alpha );
				draw_list.rect_filled( x, y, w, h, tint, xdraw::corner_radius{ 8.0f } );
			};

		const auto stand_error = [ & ]( const lineup& l )
			{
				const auto d = l.stand - origin;
				// andar errado (escada/caixote em cima do spot) nunca conta como "no lugar"
				return std::abs( d.z ) > 24.0f ? std::numeric_limits<float>::max( ) : std::sqrt( d.x * d.x + d.y * d.y );
			};
		const auto aim_error = [ & ]( const lineup& l )
			{
				const auto dp = l.pitch - view.x;
				const auto dy = normalize_yaw( l.yaw - view.y );
				return std::sqrt( dp * dp + dy * dy );
			};

		// icone real do jogo (systems::g_icons, mesmo do item ESP), altura fixa,
		// tingido com a cor do tipo (as cores do menu continuam valendo).
		const auto icon_width = [ & ]( nade type, float h )
			{
				if ( type != nade::count )
				{
					if ( const auto ico = systems::g_icons.get( icon_name_of( type ), 0.5f ); ico && ico->texture && ico->height > 0 )
					{
						return h * static_cast< float >( ico->width ) / static_cast< float >( ico->height );
					}
				}
				return h * 0.6f;
			};
		const auto draw_icon = [ & ]( float x, float y, float h, nade type, xdraw::color tint )
			{
				if ( type != nade::count )
				{
					if ( const auto ico = systems::g_icons.get( icon_name_of( type ), 0.5f ); ico && ico->texture )
					{
						draw_list.image( std::floorf( x ), std::floorf( y ), icon_width( type, h ), h, ico->texture.Get( ), tint );
						return;
					}
				}
				draw_list.circle_filled( x + h * 0.3f, y + h * 0.5f, h * 0.3f, tint, 12 );
			};

		// Mouse desenhado com o(s) botao(oes) do lineup acesos: le na hora qual clique
		// segurar, sem texto. 8x12 px.
		const auto draw_mouse = [ & ]( float x, float y, strength power, xdraw::color col )
			{
				constexpr auto w = 8.0f, h = 12.0f, split = 5.0f;
				if ( power != strength::right )
				{
					draw_list.rect_filled( x, y, w * 0.5f, split, col, xdraw::corner_radius{ 4.0f, 0.0f, 0.0f, 0.0f } );
				}
				if ( power != strength::left )
				{
					draw_list.rect_filled( x + w * 0.5f, y, w * 0.5f, split, col, xdraw::corner_radius{ 0.0f, 4.0f, 0.0f, 0.0f } );
				}
				draw_list.rect( x, y, w, h, col, xdraw::corner_radius{ 4.0f }, 1.1f );
				draw_list.line( x + w * 0.5f, y, x + w * 0.5f, y + split, col, 1.0f );
				draw_list.line( x, y + split, x + w, y + split, col, 1.0f );
			};

		// Etiqueta do spot: vidro com o icone e o(s) nome(s). Spot misto poe o
		// icone de cada granada na frente da linha dela. bottom = centro de baixo.
		struct tag_line { std::string_view text{}; nade type{ nade::count }; bool dim{}; };
		const auto draw_tag = [ & ]( const math::vector2& bottom, nade icon_type, std::span<const tag_line> lines, float alpha )
			{
				constexpr auto pad_x = 8.0f, pad_y = 5.0f, icon_h = 12.0f, gap = 6.0f, line_icon_h = 10.0f;
				const auto line_h = xdraw::measure_text( "Ag" ).second;
				const auto per_line = icon_type == nade::count;
				auto text_w{ 0.0f };
				for ( const auto& l : lines )
				{
					text_w = std::max( text_w, xdraw::measure_text( l.text ).first + ( per_line ? icon_width( l.type, line_icon_h ) + 5.0f : 0.0f ) );
				}

				const auto iw = per_line ? 0.0f : icon_width( icon_type, icon_h ) + gap;
				const auto content_h = std::max( per_line ? 0.0f : icon_h, line_h * static_cast< float >( lines.size( ) ) );
				const auto w = std::floorf( pad_x + iw + text_w + pad_x );
				const auto h = std::floorf( content_h + pad_y * 2.0f );
				const auto x = std::floorf( bottom.x - w * 0.5f );
				const auto y = std::floorf( bottom.y - h );

				glass( x, y, w, h, alpha );
				if ( !per_line )
				{
					draw_icon( x + pad_x, y + ( h - icon_h ) * 0.5f, icon_h, icon_type, fade_col( color_of( icon_type ), alpha ) );
				}

				auto ty = y + pad_y + ( content_h - line_h * static_cast< float >( lines.size( ) ) ) * 0.5f;
				for ( const auto& l : lines )
				{
					auto tx = x + pad_x + iw;
					if ( per_line && l.type != nade::count )
					{
						draw_icon( tx, ty + ( line_h - line_icon_h ) * 0.5f, line_icon_h, l.type, fade_col( color_of( l.type ), alpha ) );
						tx += icon_width( l.type, line_icon_h ) + 5.0f;
					}
					draw_list.text( std::floorf( tx ), std::floorf( ty ), l.text, fade_col( l.dim ? st.text_dim : st.text, alpha ) );
					ty += line_h;
				}
			};

		// Spot no chao: a etiqueta flutua um pouco acima do lugar exato (balancando),
		// ligada por um fio fino a um pino preciso no pixel do spot.
		const auto draw_spot_pin = [ & ]( const math::vector3& world_pos, nade type, std::span<const tag_line> lines, float alpha ) -> bool
			{
				const auto anchor = systems::g_view.project( world_pos + math::vector3{ 0.0f, 0.0f, 1.0f } );
				const auto tag_pos = systems::g_view.project( world_pos + math::vector3{ 0.0f, 0.0f, k_spot_icon_height + bob( world_pos, k_spot_icon_bob ) } );
				if ( !systems::g_view.projection_valid( anchor ) || !systems::g_view.projection_valid( tag_pos ) )
				{
					return false;
				}

				draw_list.line( anchor.x, anchor.y, tag_pos.x, tag_pos.y, fade_col( st.accent, 0.35f * alpha ), 1.0f );
				draw_list.circle_filled( anchor.x, anchor.y, 2.2f, fade_col( type == nade::count ? st.accent : color_of( type ), alpha ), 10 );
				draw_tag( tag_pos, type, lines, alpha );
				return true;
			};

		// Circulo no chao em volta do ponto de pe (o "onde ficar"). Projeta o anel
		// inteiro; se algum ponto cair atras da camera nao desenha nesse frame.
		const auto ground_ring = [ & ]( const math::vector3& center, float radius, xdraw::color line_col, float thickness, xdraw::color fill_col )
			{
				constexpr auto k_segments = 40;
				std::array<float, k_segments * 2> pts{};
				for ( auto i = 0; i < k_segments; ++i )
				{
					const auto a = static_cast< float >( i ) / static_cast< float >( k_segments ) * 6.2831853f;
					const auto p = systems::g_view.project( center + math::vector3{ std::cos( a ) * radius, std::sin( a ) * radius, 1.0f } );
					if ( !systems::g_view.projection_valid( p ) )
					{
						return;
					}
					pts[ i * 2 ] = p.x;
					pts[ i * 2 + 1 ] = p.y;
				}
				if ( fill_col.a > 0 ) draw_list.convex_filled( pts, fill_col );
				draw_list.polyline( pts, line_col, true, thickness );
			};

		const auto format_stand = [ ]( float units ) -> std::string
			{
				char buf[ 32 ]{};
				const auto cm = units * 1.905f;
				if ( cm >= 100.0f ) std::snprintf( buf, sizeof( buf ), "%.1f m", cm * 0.01f );
				else std::snprintf( buf, sizeof( buf ), "%d cm", static_cast< int >( cm + 0.5f ) );
				return buf;
			};

		const lineup* card_lineup{};

		for ( const auto& s : this->m_spots )
		{
			auto count{ 0 };
			auto first{ -1 };
			auto mixed{ false };
			for ( const auto i : s.lineups )
			{
				if ( !visible( this->m_lineups[ i ] ) )
				{
					continue;
				}
				if ( first >= 0 && this->m_lineups[ i ].type != this->m_lineups[ first ].type )
				{
					mixed = true;
				}
				if ( first < 0 )
				{
					first = i;
				}
				++count;
			}
			if ( count == 0 )
			{
				continue;
			}

			const auto d = s.pos - origin;
			const auto dist = d.length( );
			if ( dist > max_units )
			{
				continue;
			}

			const auto fade = std::clamp( 1.0f - ( dist - 300.0f ) / std::max( max_units - 300.0f, 1.0f ) * 0.75f, 0.3f, 1.0f );
			const auto spot_type = mixed ? nade::count : this->m_lineups[ first ].type;
			const auto close_by = std::sqrt( d.x * d.x + d.y * d.y ) < k_near_spot && std::abs( d.z ) < 80.0f;

			if ( !close_by )
			{
				// longe: so a etiqueta do spot, ate 3 nomes
				std::array<tag_line, 3> lines{};
				std::string more{};
				auto n{ 0 };
				for ( const auto i : s.lineups )
				{
					const auto& l = this->m_lineups[ i ];
					if ( !visible( l ) )
					{
						continue;
					}
					if ( n == 2 && count > 3 )
					{
						more = "+" + std::to_string( count - 2 ) + " more";
						lines[ n++ ] = { more, nade::count, true };
						break;
					}
					lines[ n++ ] = { l.name, mixed ? l.type : nade::count };
					if ( n == 3 ) break;
				}
				draw_spot_pin( s.pos, spot_type, std::span{ lines.data( ), static_cast< std::size_t >( n ) }, fade );
				continue;
			}

			// perto: circulo de onde ficar + alvo de mira de cada lineup do spot.
			auto selected_here{ false };
			for ( const auto i : s.lineups )
			{
				selected_here |= i == highlight && visible( this->m_lineups[ i ] );
			}

			for ( const auto i : s.lineups )
			{
				const auto& l = this->m_lineups[ i ];
				if ( !visible( l ) )
				{
					continue;
				}
				const auto selected = i == highlight;

				if ( selected )
				{
					// posicao: anel branco que fica verde e preenchido quando voce esta
					// dentro; fora dele um segundo anel vai fechando, puxando o olho.
					const auto on_spot = stand_error( l ) <= k_stand_ok;
					if ( on_spot )
					{
						ground_ring( l.stand, k_stand_ring, k_ready, 1.8f, with_alpha( k_ready, 0.22f ) );
					}
					else
					{
						ground_ring( l.stand, k_stand_ring, fade_col( st.accent, 0.8f ), 1.5f, {} );
						const auto t = now_s * 0.9f - std::floorf( now_s * 0.9f );
						ground_ring( l.stand, k_stand_ring + ( 1.0f - t ) * 16.0f, fade_col( st.accent, t * 0.4f ), 1.0f, {} );
					}
					if ( const auto c = systems::g_view.project( l.stand + math::vector3{ 0.0f, 0.0f, 1.0f } ); systems::g_view.projection_valid( c ) )
					{
						draw_list.circle_filled( c.x, c.y, 1.8f, on_spot ? k_ready : st.accent, 10 );
					}
					if ( holding && l.type == held )
					{
						card_lineup = &l;
					}
				}
				else if ( !selected_here )
				{
					// nada selecionado aqui (sem granada na mao): anel de referencia
					ground_ring( l.stand, k_stand_ring, fade_col( st.accent, 0.45f ), 1.2f, {} );
				}
				else if ( const auto c = systems::g_view.project( l.stand + math::vector3{ 0.0f, 0.0f, 1.0f } ); systems::g_view.projection_valid( c ) )
				{
					// os outros lineups do mesmo spot: so um ponto onde ficar
					draw_list.circle_filled( c.x, c.y, 1.8f, fade_col( st.accent, 0.45f ), 10 );
				}

				const auto eye = l.stand + math::vector3{ 0.0f, 0.0f, l.crouch ? k_crouch_eye : k_stand_eye };
				const auto aim_point = eye + angle_forward( l.pitch, l.yaw ) * k_marker_distance;
				// sem balanco aqui: e um alvo de pontaria, tem que ficar parado pro
				// jogador conseguir alinhar a mira com precisao.
				const auto marker = systems::g_view.project( aim_point );
				if ( !systems::g_view.projection_valid( marker ) )
				{
					continue;
				}

				if ( !selected )
				{
					// secundario: ponto de mira pequeno + nome num vidro apagado ao lado
					draw_list.circle( marker.x, marker.y, 3.0f, fade_col( st.accent, 0.5f ), 1.1f, 14 );
					const auto [tw, th] = xdraw::measure_text( l.name );
					const auto px = std::floorf( marker.x + 9.0f );
					const auto py = std::floorf( marker.y - ( th + 8.0f ) * 0.5f );
					glass( px, py, tw + 16.0f, th + 8.0f, 0.6f );
					draw_list.text( px + 8.0f, py + 4.0f, l.name, fade_col( st.text, 0.6f ) );
					continue;
				}

				// Selecionado: alvo preciso no pixel exato + vidro AO LADO (o centro do
				// painel nunca e o ponto de mira - so o alvo e).
				const auto aim_err = aim_error( l );
				const auto aligned = aim_err <= k_aim_ok;
				const auto closeness = 1.0f - std::clamp( ( aim_err - k_aim_ok ) / k_aim_near, 0.0f, 1.0f );

				// fio da mira ate o alvo: discreto, e some conforme chega
				const auto guide = std::clamp( ( aim_err - k_aim_ok ) / 4.0f, 0.0f, 1.0f );
				if ( guide > 0.05f )
				{
					draw_list.line( cx, cy, marker.x, marker.y, fade_col( st.accent, guide * 0.3f ), 1.0f );
				}
				if ( aligned )
				{
					draw_list.circle( marker.x, marker.y, 6.0f, k_ready, 1.4f, 20 );
					draw_list.circle_filled( marker.x, marker.y, 3.2f, k_ready, 14 );
				}
				else
				{
					draw_list.circle( marker.x, marker.y, 5.0f, fade_col( st.accent, 0.55f + 0.45f * closeness ), 1.4f, 18 );
					draw_list.circle_filled( marker.x, marker.y, 1.4f, st.accent, 8 );
				}

				const auto technique = technique_label( l );
				const auto [nw, nh] = xdraw::measure_text( l.name );
				const auto [tw, th] = xdraw::measure_text( technique );
				constexpr auto pad_x = 9.0f, pad_y = 6.0f, mouse_w = 8.0f, gap = 7.0f;
				const auto pw = std::floorf( pad_x + mouse_w + gap + std::max( nw, tw ) + pad_x );
				const auto ph = std::floorf( pad_y * 2.0f + nh + th );
				const auto px = std::floorf( marker.x + 13.0f );
				const auto py = std::floorf( marker.y - ph * 0.5f );
				glass( px, py, pw, ph, 1.0f );
				draw_mouse( px + pad_x, py + ( ph - 12.0f ) * 0.5f, l.power, st.accent );
				draw_list.text( px + pad_x + mouse_w + gap, py + pad_y, l.name, st.text );
				draw_list.text( px + pad_x + mouse_w + gap, py + pad_y + nh, technique, st.text_dim );

				if ( l.has_land && cfg.show_landing.value )
				{
					const std::array<tag_line, 1> land_line{ tag_line{ "landing", nade::count } };
					draw_spot_pin( l.land, l.type, land_line, 0.9f );
				}
			}
		}

		// Uma linha embaixo da mira, no tom do hit log: capsula + frase curta com o
		// que falta em destaque ("walk 14 cm to the circle", "aim 1.2° off") e,
		// quando os dois batem, "throw now" com a tecnica.
		if ( card_lineup && !this->m_owns_input.load( ) )
		{
			const auto& l = *card_lineup;
			const auto stand_err = stand_error( l );
			const auto aim_err = aim_error( l );
			const auto ready = stand_err <= k_stand_ok && aim_err <= k_aim_ok;

			struct span { std::string text{}; bool hot{}; };
			std::array<span, 3> spans{};
			if ( stand_err == std::numeric_limits<float>::max( ) )
			{
				spans = { span{ "the spot is on ", false }, span{ "another floor", true }, span{} };
			}
			else if ( stand_err > k_stand_ok )
			{
				spans = { span{ "walk ", false }, span{ format_stand( stand_err ), true }, span{ " to the circle", false } };
			}
			else if ( !ready )
			{
				char buf[ 32 ]{};
				std::snprintf( buf, sizeof( buf ), "%.1f\xC2\xB0", aim_err );
				spans = { span{ "aim ", false }, span{ buf, true }, span{ " off the marker", false } };
			}
			else
			{
				spans = { span{ "throw now", true }, span{ ", " + technique_label( l ), false }, span{} };
			}

			constexpr auto h = 24.0f, pad_x = 8.0f, cap_w = 12.0f, cap_h = 7.0f, cap_gap = 5.0f;
			auto text_w{ 0.0f };
			auto text_h{ 0.0f };
			for ( const auto& sp : spans )
			{
				const auto [w, th] = xdraw::measure_text( sp.text );
				text_w += w;
				text_h = std::max( text_h, th );
			}
			const auto w = std::floorf( pad_x + cap_w + cap_gap + text_w + pad_x );
			const auto x = std::floorf( cx - w * 0.5f );
			const auto y = std::floorf( cy + 64.0f );

			glass( x, y, w, h, 1.0f );
			rendering::amphs_box_bg( draw_list, xui::fnv1a( "grenade_helper_card" ), x, y, w, h, 0.8f );
			rendering::draw_capsule_icon( draw_list, std::floorf( x + pad_x ), std::floorf( y + ( h - cap_h ) * 0.5f ), cap_w, cap_h, ready ? k_ready : st.accent );

			auto tx = x + pad_x + cap_w + cap_gap;
			const auto ty = std::floorf( y + ( h - text_h ) * 0.5f + 0.5f );
			for ( const auto& sp : spans )
			{
				if ( sp.text.empty( ) ) continue;
				draw_list.text( tx, ty, sp.text, sp.hot ? ( ready ? k_ready : st.accent ) : st.text_dim );
				tx += xdraw::measure_text( sp.text ).first;
			}
		}

		// Status curto perto da base da tela - a etiqueta do marker (perto da mira,
		// no centro) ja mostra nome/tecnica, entao aqui so o estagio atual, sem
		// repetir nada e longe o bastante pra nunca sobrepor o texto do marker.
		if ( this->m_owns_input.load( ) && this->m_target >= 0 && this->m_target < static_cast< int >( this->m_lineups.size( ) ) )
		{
			const auto& l = this->m_lineups[ this->m_target ];
			const char* action = this->m_phase == phase::approach ? "lining up"
				: this->m_phase == phase::pull ? "pulling the pin"
				: this->m_phase == phase::run ? "running"
				: "throwing";
			text_centered( cx, static_cast< float >( screen_h ) - 86.0f, std::string{ "auto throw: " } + action, color_of( l.type ) );
		}

		xdraw::pop_font( );
	}

} // namespace features::misc
