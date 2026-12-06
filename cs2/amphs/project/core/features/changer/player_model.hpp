#pragma once

// ─── Custom player model ─────────────────────────────────────────────────────
// Porte do player_model.h do amphs. Aplica um .vmdl_c solto (packs de agent
// replacement) no pawn local, com precedencia sobre o agent nativo.
//
// Diferenca importante pro amphs: aqui NAO ha sigscan proprio. A base ja resolve
// `patterns::set_player_model` e o agents.cpp ja sabe salvar/restaurar o modelo
// original, corrigir a collision box e reciclar os donos das armas — o custom
// model so troca a STRING do modelo nesse caminho que ja funciona.
//
// O que foi portado do amphs sao as 3 camadas anti-crash, que sao puro
// filesystem e valem tanto quanto valiam la:
//   1. Validate()  — le o .vmdl_c e confere se os .vmat referenciados existem.
//                    Todos faltando = FATAL ERROR "render with error material"
//                    garantido, entao nem aplica.
//   2. Quarentena  — marca "applying" em disco ANTES de aplicar; se o CS2 morreu
//                    antes de confirmar, o modelo entra numa blacklist permanente.
//   3. Scan()      — pula _arm/_arms/_hb/_hitbox e PREFERE a variante _ag2
//                    (no animgraph 2 o modelo base fica em T-pose ou invisivel).
//
// Ressalvas herdadas: client-side, exige sv_pure 0 (DM/casual/community/local),
// e o modelo precisa estar rigado pro esqueleto do CS2.
// ─────────────────────────────────────────────────────────────────────────────

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utilities/manual_resolver/manual_resolver.hpp>

namespace features::changer::player_model {

	struct entry
	{
		std::string name{};  // rotulo curto: "<arquivo>  (<pasta_pai>)"
		std::string rel{};   // path relativo do engine, sem "csgo/" e sem "_c"
		std::string preview{}; // imagem adjacente, se o pack trouxer uma
	};

	inline std::vector<entry> g_models{};
	inline std::mutex g_models_mutex{};
	inline std::string g_csgo_root{};
	inline std::unordered_set<std::string> g_blacklist{};
	inline std::mutex g_blacklist_mutex{};
	inline bool g_blacklist_loaded{};
	inline std::atomic<bool> g_scanned{};

	// preload (init) terminou de aquecer o cache de arquivos do Windows — o
	// precache do engine (on_precache_tick) espera por isto antes de rodar
	inline std::atomic<bool> g_warm_done{};

	// validate() le o .vmdl_c inteiro do disco; na thread do jogo isso e hitch.
	// O preload popula este cache no init, o apply so consulta.
	struct validate_result
	{
		bool ok{};
		int missing{};
		int total{};
	};
	inline std::unordered_map<std::string, validate_result> g_validate_cache{};
	inline std::mutex g_validate_mutex{};

	// ── raiz do csgo ─────────────────────────────────────────────────────────
	// .../game/bin/win64/cs2.exe → .../game/csgo
	[[nodiscard]] inline std::string csgo_root( )
	{
		// preload thread + game thread podem resolver ao mesmo tempo
		static std::mutex s_mutex{};
		std::lock_guard lock{ s_mutex };

		if ( !g_csgo_root.empty( ) )
		{
			return g_csgo_root;
		}

		char buf[ MAX_PATH ]{};
		if ( !manual_resolver::module_file_name_ascii( manual_resolver::get_exe_module( ), buf, MAX_PATH ) )
		{
			return {};
		}

		std::error_code ec{};
		const std::filesystem::path exe{ buf };
		const auto csgo = exe.parent_path( ).parent_path( ).parent_path( ) / "csgo";

		if ( std::filesystem::exists( csgo, ec ) )
		{
			g_csgo_root = csgo.string( );
		}

		return g_csgo_root;
	}

	[[nodiscard]] inline std::string temp_file( const char* name )
	{
		char buf[ MAX_PATH ]{};
		GetTempPathA( MAX_PATH, buf );
		return std::string{ buf } + name;
	}

	// ── quarentena ───────────────────────────────────────────────────────────
	// _unlocked: caller segura g_blacklist_mutex (preload thread + game thread)
	inline void ensure_blacklist_loaded_unlocked( )
	{
		if ( g_blacklist_loaded )
		{
			return;
		}

		g_blacklist_loaded = true;

		// "applying" sobrevivente = o CS2 caiu antes de confirmarmos aquele modelo
		const auto applying = temp_file( "amphs_pmodel_applying.txt" );

		if ( std::ifstream in{ applying }; in.is_open( ) )
		{
			std::string path{};
			std::getline( in, path );
			in.close( );

			if ( !path.empty( ) )
			{
				g_blacklist.insert( path );

				if ( std::ofstream out{ temp_file( "amphs_pmodel_blacklist.txt" ), std::ios::app }; out.is_open( ) )
				{
					out << path << '\n';
				}
			}

			std::error_code ec{};
			std::filesystem::remove( applying, ec );
		}

		if ( std::ifstream in{ temp_file( "amphs_pmodel_blacklist.txt" ) }; in.is_open( ) )
		{
			std::string line{};
			while ( std::getline( in, line ) )
			{
				if ( !line.empty( ) )
				{
					g_blacklist.insert( line );
				}
			}
		}
	}

	[[nodiscard]] inline bool is_blacklisted( const std::string& rel )
	{
		std::lock_guard lock{ g_blacklist_mutex };
		ensure_blacklist_loaded_unlocked( );
		return g_blacklist.contains( rel );
	}

	inline void add_to_blacklist( const std::string& rel )
	{
		std::lock_guard lock{ g_blacklist_mutex };
		ensure_blacklist_loaded_unlocked( );

		if ( !g_blacklist.insert( rel ).second )
		{
			return;
		}

		if ( std::ofstream out{ temp_file( "amphs_pmodel_blacklist.txt" ), std::ios::app }; out.is_open( ) )
		{
			out << rel << '\n';
		}
	}

	inline void clear_blacklist( )
	{
		std::lock_guard lock{ g_blacklist_mutex };
		g_blacklist.clear( );
		g_blacklist_loaded = false;

		std::error_code ec{};
		std::filesystem::remove( temp_file( "amphs_pmodel_blacklist.txt" ), ec );
	}

	inline void mark_applying( const std::string& rel )
	{
		if ( std::ofstream out{ temp_file( "amphs_pmodel_applying.txt" ), std::ios::trunc }; out.is_open( ) )
		{
			out << rel << '\n';
		}
	}

	inline void confirm_apply_ok( )
	{
		std::error_code ec{};
		std::filesystem::remove( temp_file( "amphs_pmodel_applying.txt" ), ec );
	}

	// ── validacao pre-apply ──────────────────────────────────────────────────
	// Os paths de material ficam em claro no .vmdl_c (Resource v3, chunks RERL/REDI).
	// Devolve false se nao deu pra ler o arquivo — nesse caso o caller assume OK.
	[[nodiscard]] inline bool is_path_byte( char c )
	{
		return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' )
			|| ( c >= '0' && c <= '9' ) || c == '_' || c == '/' || c == '\\' || c == '-';
	}

	// Le o arquivo compilado inteiro. Alem do parse, este read e o que poe o
	// arquivo no cache de paginas do Windows — base do warm do preload.
	[[nodiscard]] inline bool read_compiled( const std::string& abs, std::vector<char>& out )
	{
		std::ifstream file{ abs, std::ios::binary };
		if ( !file.is_open( ) )
		{
			return false;
		}

		out.assign( std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} );
		return !out.empty( ) && out.size( ) <= 512ull * 1024 * 1024;
	}

	// Varre um resource compilado atras de refs "<path>.<ext>" (ext de 4 chars:
	// "vmat"/"vtex"). "<path>.<ext>_c" e outro token e nao conta; "/shared/" e
	// servido pelo VPK e fica de fora.
	inline void extract_refs( const std::vector<char>& buf, const char* ext, std::unordered_set<std::string>& out )
	{
		const auto n = buf.size( );

		for ( std::size_t i = 0; i + 5 <= n; ++i )
		{
			if ( buf[ i ] != '.' )
			{
				continue;
			}

			if ( !( buf[ i + 1 ] == ext[ 0 ] && buf[ i + 2 ] == ext[ 1 ] && buf[ i + 3 ] == ext[ 2 ] && buf[ i + 4 ] == ext[ 3 ] ) )
			{
				continue;
			}

			// ".vmat_c"/".vtex_c" e outra coisa
			if ( i + 6 < n && buf[ i + 5 ] == '_' && buf[ i + 6 ] == 'c' )
			{
				continue;
			}

			auto start = i;
			while ( start > 0 && is_path_byte( buf[ start - 1 ] ) )
			{
				--start;
			}

			const auto end = i + 5;
			if ( end - start < 8 )
			{
				continue; // ref curta demais = falso positivo
			}

			std::string r( buf.data( ) + start, end - start );
			std::replace( r.begin( ), r.end( ), '\\', '/' );

			for ( auto& c : r )
			{
				c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			}

			if ( r.find( "/shared/" ) != std::string::npos )
			{
				continue; // servido pelo VPK, sempre existe
			}

			out.insert( std::move( r ) );
		}
	}

	[[nodiscard]] inline bool validate_uncached( const std::string& rel, int& out_missing, int& out_total )
	{
		out_missing = 0;
		out_total = 0;

		const auto root = csgo_root( );
		if ( root.empty( ) || rel.empty( ) )
		{
			return false;
		}

		std::vector<char> buf{};
		if ( !read_compiled( root + "/" + rel + "_c", buf ) || buf.size( ) > 64ull * 1024 * 1024 )
		{
			return false;
		}

		std::unordered_set<std::string> refs{};
		extract_refs( buf, "vmat", refs );

		std::error_code ec{};
		for ( const auto& r : refs )
		{
			++out_total;

			if ( !std::filesystem::exists( root + "/" + r + "_c", ec ) )
			{
				++out_missing;
			}
		}

		return true;
	}

	[[nodiscard]] inline bool validate( const std::string& rel, int& out_missing, int& out_total )
	{
		{
			std::lock_guard lock{ g_validate_mutex };
			if ( const auto it = g_validate_cache.find( rel ); it != g_validate_cache.end( ) )
			{
				out_missing = it->second.missing;
				out_total = it->second.total;
				return it->second.ok;
			}
		}

		const auto ok = validate_uncached( rel, out_missing, out_total );

		std::lock_guard lock{ g_validate_mutex };
		g_validate_cache[ rel ] = { ok, out_missing, out_total };
		return ok;
	}

	// ── scan ─────────────────────────────────────────────────────────────────
	[[nodiscard]] inline bool ends_with( const std::string& s, std::string_view suffix )
	{
		return s.size( ) >= suffix.size( ) && s.compare( s.size( ) - suffix.size( ), suffix.size( ), suffix ) == 0;
	}

	// ── rotulo unico ─────────────────────────────────────────────────────────
	// Packs repetem o nome do arquivo em toda pasta de skin ("ak47.vmdl_c" x 20).
	// Rotulo igual = card igual na grade = parece que so tem um. Cada grupo que
	// colide ganha um qualificador por rodada ("beast / bone"): o nome do arquivo
	// (se os arquivos diferem), depois as pastas de cima, de perto pra longe;
	// sobrou empate, #N. Separador ASCII: a fonte do menu nao tem o "·".
	struct label_info
	{
		std::string base{};                  // nome do arquivo, sem extensao
		bool base_shown{};                   // o rotulo ja mostra o arquivo
		std::vector<std::string> ancestors{}; // pastas ainda nao mostradas, perto -> longe
	};

	[[nodiscard]] inline std::string lower_copy( std::string s )
	{
		for ( auto& c : s ) c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
		return s;
	}

	// pastas do rel, da mais funda pra mais rasa ("a/b/c/x.vmdl" -> c, b, a)
	[[nodiscard]] inline std::vector<std::string> rel_dirs_deep_first( const std::string& rel )
	{
		std::vector<std::string> out{};
		std::size_t start{};
		while ( true )
		{
			const auto slash = rel.find( '/', start );
			if ( slash == std::string::npos ) break;
			if ( slash > start ) out.push_back( rel.substr( start, slash - start ) );
			start = slash + 1;
		}
		std::reverse( out.begin( ), out.end( ) );
		return out;
	}

	template <class T>
	inline void make_labels_unique( std::vector<T>& models, std::vector<label_info>& info )
	{
		for ( auto round = 0; round < 16; ++round )
		{
			std::unordered_map<std::string, std::vector<std::size_t>> groups{};
			for ( std::size_t i = 0; i < models.size( ); ++i ) groups[ lower_copy( models[ i ].name ) ].push_back( i );

			auto changed = false;
			for ( auto& [label, idx] : groups )
			{
				if ( idx.size( ) < 2 ) continue;

				const auto bases_differ = std::any_of( idx.begin( ), idx.end( ),
					[ & ]( std::size_t i ) { return lower_copy( info[ i ].base ) != lower_copy( info[ idx.front( ) ].base ); } );

				for ( const auto i : idx )
				{
					auto& in = info[ i ];
					if ( bases_differ && !in.base_shown )
					{
						models[ i ].name += " / " + in.base;
						in.base_shown = true;
						changed = true;
					}
					else if ( !bases_differ && !in.ancestors.empty( ) )
					{
						models[ i ].name += " / " + in.ancestors.front( );
						in.ancestors.erase( in.ancestors.begin( ) );
						changed = true;
					}
				}
			}

			if ( !changed ) break;
		}

		// empate que nenhuma pasta resolve (so diferenca de maiuscula, etc.)
		std::unordered_map<std::string, int> seen{};
		for ( auto& m : models )
		{
			const auto n = ++seen[ lower_copy( m.name ) ];
			if ( n > 1 ) m.name += "  #" + std::to_string( n );
		}
	}

	// Packs costumam trazer um jpg/png de preview. Onde ele fica varia: as vezes ao
	// lado do .vmdl com o mesmo nome, as vezes solto na pasta do personagem (que
	// costuma ser um nivel acima). Procura nos dois, nessa ordem.
	[[nodiscard]] inline std::string first_image_in( const std::filesystem::path& dir )
	{
		std::error_code ec{};

		for ( std::filesystem::directory_iterator it{ dir, std::filesystem::directory_options::skip_permission_denied, ec };
			it != std::filesystem::directory_iterator{}; it.increment( ec ) )
		{
			if ( ec )
			{
				break;
			}

			auto ext = it->path( ).extension( ).string( );
			for ( auto& c : ext )
			{
				c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			}

			if ( ext == ".png" || ext == ".jpg" || ext == ".jpeg" )
			{
				return it->path( ).string( );
			}
		}

		return {};
	}

	[[nodiscard]] inline std::string find_preview( const std::filesystem::path& vmdl, const std::string& base )
	{
		std::error_code ec{};
		const auto dir = vmdl.parent_path( );

		static constexpr const char* k_exts[]{ ".png", ".jpg", ".jpeg" };

		for ( const auto* ext : k_exts )
		{
			if ( auto candidate = dir / ( base + ext ); std::filesystem::exists( candidate, ec ) )
			{
				return candidate.string( );
			}
		}

		if ( auto here = first_image_in( dir ); !here.empty( ) )
		{
			return here;
		}

		return first_image_in( dir.parent_path( ) );
	}

	inline void scan( )
	{
		std::lock_guard lock{ g_models_mutex };

		g_models.clear( );
		g_scanned = true;

		// rescan manual (refresh do menu) tambem invalida o cache de validate —
		// o user pode ter adicionado os .vmat que faltavam
		{
			std::lock_guard vlock{ g_validate_mutex };
			g_validate_cache.clear( );
		}

		const auto root = csgo_root( );
		if ( root.empty( ) )
		{
			return;
		}

		std::unordered_set<std::string> blacklist_snapshot{};
		{
			std::lock_guard block{ g_blacklist_mutex };
			ensure_blacklist_loaded_unlocked( );
			blacklist_snapshot = g_blacklist;
		}

		// Player models vivem em characters/ e agents/. models/ NAO entra: la ficam
		// armas, facas, balas e props.
		static constexpr const char* k_subdirs[]{ "characters", "agents" };
		constexpr auto k_limit{ 4096 };

		std::vector<entry> found{};
		auto count{ 0 };

		for ( const auto* sub : k_subdirs )
		{
			std::error_code ec{};
			const std::filesystem::path dir = std::filesystem::path{ root } / sub;

			if ( !std::filesystem::exists( dir, ec ) )
			{
				continue;
			}

			for ( std::filesystem::recursive_directory_iterator it{ dir, std::filesystem::directory_options::skip_permission_denied, ec };
				it != std::filesystem::recursive_directory_iterator{} && count < k_limit; it.increment( ec ) )
			{
				if ( ec )
				{
					break;
				}

				const auto& p = it->path( );
				if ( p.extension( ) != ".vmdl_c" )
				{
					continue;
				}

				auto rel = p.string( ).substr( root.size( ) + 1 );
				std::replace( rel.begin( ), rel.end( ), '\\', '/' );

				if ( rel.size( ) > 2 && rel.compare( rel.size( ) - 2, 2, "_c" ) == 0 )
				{
					rel.resize( rel.size( ) - 2 ); // .vmdl_c -> .vmdl
				}

				const auto filename = p.filename( ).string( );
				const auto dot = filename.find( ".vmdl_c" );
				const auto base = ( dot != std::string::npos ) ? filename.substr( 0, dot ) : filename;

				// _arm/_arms sao braços de viewmodel, nunca um player model inteiro
				if ( ends_with( base, "_arm" ) || ends_with( base, "_arms" )
					|| ends_with( base, "_hb" ) || ends_with( base, "_hitbox" ) )
				{
					continue;
				}

				if ( blacklist_snapshot.contains( rel ) )
				{
					continue;
				}

				// display "<arquivo>  (<pasta_pai>)": ha milhares de homonimos entre packs
				std::string parent{};
				if ( const auto s1 = rel.find_last_of( '/' ); s1 != std::string::npos && s1 > 0 )
				{
					const auto s2 = rel.find_last_of( '/', s1 - 1 );
					const auto ps = ( s2 == std::string::npos ) ? 0 : s2 + 1;
					parent = rel.substr( ps, s1 - ps );
				}

				entry e{};
				e.name = ( !parent.empty( ) && parent != base && !ends_with( base, "_ag2" ) )
					? ( base + "  (" + parent + ")" ) : base;
				e.rel = std::move( rel );
				e.preview = find_preview( p, base );

				found.push_back( std::move( e ) );
				++count;
			}
		}

		// No animgraph 2 quem anima e a variante _ag2; o base correspondente fica
		// em T-pose ou invisivel. Existindo "<x>_ag2", esconde o "<x>" DA MESMA
		// PASTA. (Comparava pelo nome: o "miku_ag2" de um pack sumia com o
		// "miku" de qualquer outro pack.)
		std::unordered_set<std::string> ag2_rels{};
		for ( const auto& m : found )
		{
			if ( ends_with( m.rel, "_ag2.vmdl" ) )
			{
				ag2_rels.insert( m.rel.substr( 0, m.rel.size( ) - 9 ) + ".vmdl" );
			}
		}

		for ( auto& m : found )
		{
			if ( !ag2_rels.contains( m.rel ) )
			{
				g_models.push_back( std::move( m ) );
			}
		}

		// "miku" de dois packs -> "miku / pack_a" e "miku / pack_b"
		std::vector<label_info> info( g_models.size( ) );
		for ( std::size_t i = 0; i < g_models.size( ); ++i )
		{
			const auto& rel = g_models[ i ].rel;
			const auto slash = rel.find_last_of( '/' );
			auto base = rel.substr( slash == std::string::npos ? 0 : slash + 1 );
			base.resize( base.size( ) - 5 ); // .vmdl
			const auto shown = g_models[ i ].name;

			const auto character = ends_with( base, "_ag2" ) ? base.substr( 0, base.size( ) - 4 ) : base;
			info[ i ].base = base;
			info[ i ].base_shown = true;
			for ( auto& dir : rel_dirs_deep_first( rel ) )
			{
				// pasta que o rotulo ja mostra, ou que so repete o arquivo
				if ( dir == base || dir == character || shown.find( "(" + dir + ")" ) != std::string::npos ) continue;
				info[ i ].ancestors.push_back( std::move( dir ) );
			}
		}
		make_labels_unique( g_models, info );
	}

	inline void scan_once( )
	{
		if ( !g_scanned )
		{
			scan( );
		}
	}

	// ── preload (injecao) ────────────────────────────────────────────────────
	// O hitch de selecionar um custom model in-game tem 2 fontes: validate() lendo
	// o .vmdl_c inteiro na thread do jogo, e o precache do engine carregando
	// modelo+materiais+texturas do disco de forma sincrona no mesmo frame. Aqui,
	// numa thread propria durante a injecao: scan() (a aba do menu abre pronta),
	// validate() dos modelos configurados (popula o cache) e warm-read da arvore
	// vmdl→vmat→vtex — o precache do engine vira leitura de RAM.
	inline void warm_model( const std::string& rel )
	{
		const auto root = csgo_root( );
		if ( root.empty( ) || rel.empty( ) )
		{
			return;
		}

		std::vector<char> vmdl{};
		if ( !read_compiled( root + "/" + rel + "_c", vmdl ) )
		{
			return;
		}

		std::unordered_set<std::string> materials{};
		extract_refs( vmdl, "vmat", materials );

		for ( const auto& mat : materials )
		{
			std::vector<char> vmat{};
			if ( !read_compiled( root + "/" + mat + "_c", vmat ) )
			{
				continue;
			}

			// texturas sao o grosso dos bytes de um pack
			std::unordered_set<std::string> textures{};
			extract_refs( vmat, "vtex", textures );

			for ( const auto& tex : textures )
			{
				std::vector<char> vtex{};
				read_compiled( root + "/" + tex + "_c", vtex );
			}
		}
	}

	inline void preload( std::vector<std::string> paths )
	{
		scan( );

		for ( const auto& rel : paths )
		{
			if ( is_blacklisted( rel ) )
			{
				continue;
			}

			auto missing{ 0 };
			auto total{ 0 };

			// popula o cache; modelo quebrado (tudo faltando) nem aquece — o
			// apply/precache vai po-lo na blacklist com o resultado cacheado
			if ( validate( rel, missing, total ) && total > 0 && missing == total )
			{
				continue;
			}

			warm_model( rel );
		}

		g_warm_done.store( true, std::memory_order_release );
	}

	inline void preload_async( std::vector<std::string> paths )
	{
		std::thread{ [ paths = std::move( paths ) ]( ) mutable
		{
			preload( std::move( paths ) );
		} }.detach( );
	}

} // namespace features::changer::player_model
