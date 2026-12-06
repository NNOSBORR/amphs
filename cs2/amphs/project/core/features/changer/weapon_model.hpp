#pragma once

// ─── Custom weapon model ─────────────────────────────────────────────────────
// Mesmo esquema do custom player model (player_model.hpp), pra arma e faca:
// um .vmdl_c solto em csgo/ aplicado via SetModel na arma VIVA e no modelo
// de HUD (primeira pessoa). Reusa de la a raiz do csgo, a validacao de .vmat,
// a quarentena e o precache — so o scan (pastas e filtros) e daqui.
//
// Ressalvas: client-side, exige sv_pure 0, e o modelo precisa estar rigado
// pro esqueleto daquela arma (senao T-pose / sem mao na primeira pessoa).
// ─────────────────────────────────────────────────────────────────────────────

#include <core/features/changer/player_model.hpp>
#include <span>

namespace features::changer::weapon_model {

	struct entry
	{
		std::string name{};    // rotulo UNICO na grade ("beast", "gaiya / god")
		std::string rel{};
		std::string preview{};
		std::string pack{};    // pasta de cima do pack ("bone", "god"); agrupa a grade de arma
		std::string file{};    // nome do arquivo, sem extensao ("ak47")
		// Lidos de dentro do .vmdl_c: todo pack de arma herda animacao de um
		// modelo stock e usa o esqueleto dele. E isso que diz pra qual arma o
		// modelo foi feito — o nome do arquivo e so palpite.
		std::string skeleton{};   // "knife_kukri" (animation/skeletons/weapons/<x>.vnmskel)
		std::string base_model{}; // "weapons/models/knife/knife_kukri/weapon_knife_kukri.vmdl"
		// Pack so do animgraph 1 (anim_graph_resource -> .vanmgrph): o VPK nao tem
		// mais nenhum .vanmgrph. Na mao fica gigante (sem esqueleto AG2 nao
		// encaixa nos ossos) e dropar crasha (a arma no chao monta o grafo
		// antigo e le nulo). M60E3 do moises486, 2026-10-11.
		bool legacy_ag1{};
	};

	inline std::vector<entry> g_models{};
	inline std::mutex g_models_mutex{};
	inline std::atomic<bool> g_scanned{};

	[[nodiscard]] inline std::string lower( std::string s )
	{
		for ( auto& c : s ) c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
		return s;
	}

	// Nomes curtos da arma a partir do modelo stock, pra marcar no browser os
	// modelos feitos pra ela. "weapons/models/ak47/weapon_rif_ak47.vmdl" ->
	// { "ak47", "weapon_rif_ak47", "ak47" }; faca -> "knife_karambit".
	[[nodiscard]] inline std::vector<std::string> stock_tokens( const std::string& model_player )
	{
		std::vector<std::string> out{};
		auto path = lower( model_player );
		std::replace( path.begin( ), path.end( ), '\\', '/' );

		const auto slash = path.find_last_of( '/' );
		auto base = slash == std::string::npos ? path : path.substr( slash + 1 );
		if ( const auto dot = base.find( '.' ); dot != std::string::npos ) base.resize( dot );
		if ( player_model::ends_with( base, "_ag2" ) ) base.resize( base.size( ) - 4 );
		if ( base.empty( ) ) return out;
		out.push_back( base );

		if ( slash != std::string::npos && slash > 0 )
		{
			const auto s2 = path.find_last_of( '/', slash - 1 );
			out.push_back( path.substr( s2 == std::string::npos ? 0 : s2 + 1, slash - ( s2 == std::string::npos ? 0 : s2 + 1 ) ) );
		}

		// weapon_rif_ak47 -> ak47 ; weapon_knife_karambit -> knife_karambit
		if ( base.starts_with( "weapon_" ) )
		{
			auto rest = base.substr( 7 );
			if ( !rest.starts_with( "knife" ) && !rest.starts_with( "bayonet" ) )
			{
				if ( const auto us = rest.find( '_' ); us != std::string::npos ) rest = rest.substr( us + 1 );
			}
			out.push_back( rest );
		}
		return out;
	}

	[[nodiscard]] inline std::string strip_ag2_vmdl( std::string path )
	{
		path = lower( std::move( path ) );
		if ( player_model::ends_with( path, "_ag2.vmdl" ) ) path.erase( path.size( ) - 9, 4 );
		return path;
	}

	// Chave de uma arma do econ pra comparar com os modelos do pack.
	struct weapon_key
	{
		std::vector<std::string> tokens{};
		std::string stock{};
	};

	[[nodiscard]] inline weapon_key key_for( const std::string& model_player )
	{
		return { stock_tokens( model_player ), strip_ag2_vmdl( model_player ) };
	}

	[[nodiscard]] inline bool token_matches( const std::string& seg, const std::vector<std::string>& tokens )
	{
		for ( const auto& t : tokens )
		{
			if ( seg == t ) return true;
			// "glock" casa com "glock18"
			if ( seg.size( ) >= 4 && t.size( ) > seg.size( ) && t.starts_with( seg )
				&& std::isdigit( static_cast< unsigned char >( t[ seg.size( ) ] ) ) ) return true;
		}
		return false;
	}

	// Modelo feito pra esta arma? Ordem de confianca: modelo stock herdado,
	// esqueleto, e so por ultimo os nomes de pasta (<pack>/<arma>/<skin>/).
	[[nodiscard]] inline bool fits( const entry& e, const weapon_key& key )
	{
		if ( key.tokens.empty( ) ) return false;
		// herda animacao de um modelo stock = e pra ESSA arma, ponto (os m200 do
		// flux usam esqueleto de AWP mas animam como SSG08)
		if ( !e.base_model.empty( ) ) return e.base_model == key.stock;
		if ( !e.skeleton.empty( ) )
		{
			// esqueleto usa nome curto: "galil" p/ galilar
			if ( token_matches( e.skeleton, key.tokens ) ) return true;
			for ( const auto& t : key.tokens )
			{
				if ( e.skeleton.size( ) >= 5 && t.starts_with( e.skeleton ) && !t.starts_with( "knife" ) ) return true;
			}
			return false;
		}

		const auto rel = lower( e.rel );
		std::size_t start{};
		while ( start < rel.size( ) )
		{
			auto end = rel.find( '/', start );
			if ( end == std::string::npos ) end = rel.size( );
			auto seg = rel.substr( start, end - start );
			if ( const auto dot = seg.find( '.' ); dot != std::string::npos ) seg.resize( dot );
			if ( player_model::ends_with( seg, "_ag2" ) ) seg.resize( seg.size( ) - 4 );
			if ( token_matches( seg, key.tokens ) ) return true;
			start = end + 1;
		}
		return false;
	}

	// Procura "<prefix><nome><suffix>" no binario e devolve o nome.
	[[nodiscard]] inline std::string find_between( const std::vector<char>& buf, std::string_view prefix, std::string_view suffix, std::string_view skip = {} )
	{
		const std::string_view hay{ buf.data( ), buf.size( ) };
		for ( auto pos = hay.find( prefix ); pos != std::string_view::npos; pos = hay.find( prefix, pos + 1 ) )
		{
			auto end = pos + prefix.size( );
			while ( end < hay.size( ) && player_model::is_path_byte( hay[ end ] ) && hay[ end ] != '.' ) ++end;
			if ( hay.substr( end, suffix.size( ) ) != suffix || end == pos + prefix.size( ) ) continue;
			auto found = lower( std::string{ hay.substr( pos, end + suffix.size( ) - pos ) } );
			if ( !skip.empty( ) && found == skip ) continue;
			return found;
		}
		return {};
	}

	// Le esqueleto + modelo stock herdado de dentro do .vmdl_c
	inline void read_identity( const std::string& abs, entry& e )
	{
		std::vector<char> buf{};
		if ( !player_model::read_compiled( abs, buf ) || buf.size( ) > 64ull * 1024 * 1024 ) return;

		constexpr std::string_view k_skel{ "animation/skeletons/weapons/" };
		if ( auto skel = find_between( buf, k_skel, ".vnmskel" ); !skel.empty( ) )
		{
			e.skeleton = skel.substr( k_skel.size( ), skel.size( ) - k_skel.size( ) - 8 );
		}
		e.base_model = strip_ag2_vmdl( find_between( buf, "weapons/models/", ".vmdl", lower( e.rel ) ) );
		// o RERL (lista de refs externas) nao e comprimido: busca crua basta.
		// So .vanmgrph SEM .vnmskel: os m200 do flux citam o grafo antigo mas
		// tem esqueleto AG2 e funcionam.
		const std::string_view hay{ buf.data( ), buf.size( ) };
		e.legacy_ag1 = hay.find( ".vanmgrph" ) != std::string_view::npos && hay.find( ".vnmskel" ) == std::string_view::npos;
	}

	// Identidade de UM modelo, sem precisar do scan (config salvo aplica antes
	// de alguem abrir o browser). Cacheado: le o arquivo uma vez por path.
	[[nodiscard]] inline entry identity( const std::string& rel )
	{
		static std::mutex s_mutex{};
		static std::unordered_map<std::string, entry> s_cache{};

		std::lock_guard lock{ s_mutex };
		if ( const auto it = s_cache.find( rel ); it != s_cache.end( ) ) return it->second;

		entry e{};
		e.rel = rel;
		if ( const auto root = player_model::csgo_root( ); !root.empty( ) ) read_identity( root + "/" + rel + "_c", e );
		return s_cache.emplace( rel, std::move( e ) ).first->second;
	}

	// Rotulo de cada modelo. O arquivo quase sempre tem o nome da ARMA ("ak47")
	// e quem diz a skin e a pasta: weapons/bone/ak47/beast/ak47 -> "beast"
	// (pack "bone"). Pasta que so repete o arquivo ("ak47/") nao conta. Nome
	// repetido entre packs vira "beast / bone"; ver make_labels_unique.
	inline void label_models( std::vector<entry>& models, std::span<const char* const> roots )
	{
		std::vector<player_model::label_info> info( models.size( ) );

		for ( std::size_t i = 0; i < models.size( ); ++i )
		{
			auto& m = models[ i ];
			auto& in = info[ i ];

			// raiz do scan ("phase2/weapons") nao e pack: so qualifica no fim
			std::string root{};
			for ( const auto* r : roots )
			{
				const std::string_view rv{ r };
				if ( m.rel.size( ) > rv.size( ) && m.rel.compare( 0, rv.size( ), rv ) == 0 && m.rel[ rv.size( ) ] == '/' && rv.size( ) > root.size( ) )
				{
					root = r;
				}
			}

			const auto tail_rel = root.empty( ) ? m.rel : m.rel.substr( root.size( ) + 1 );
			const auto tail = player_model::rel_dirs_deep_first( tail_rel );
			const auto root_dirs = player_model::rel_dirs_deep_first( root + "/" );

			const auto file_l = lower( m.file );
			const auto stem_l = player_model::ends_with( file_l, "_ag2" ) ? file_l.substr( 0, file_l.size( ) - 4 ) : file_l;

			// "ak47/ak47.vmdl": pasta so repete o nome da ARMA, nao diz nada.
			// "blthm/blthm_ag2.vmdl" (flux): o arquivo ja e o nome da skin, e a
			// pasta e o rotulo certo. Quem decide e a identidade do .vmdl_c.
			auto file_is_weapon = m.base_model.empty( ) && m.skeleton.empty( );
			if ( !file_is_weapon )
			{
				const auto tokens = m.base_model.empty( ) ? std::vector<std::string>{} : stock_tokens( m.base_model );
				file_is_weapon = token_matches( stem_l, tokens ) || stem_l == m.skeleton
					|| ( !m.skeleton.empty( ) && stem_l.starts_with( m.skeleton ) );
			}

			std::vector<std::string> named{};
			for ( const auto& d : tail )
			{
				const auto dl = lower( d );
				if ( !file_is_weapon || ( dl != file_l && dl != stem_l ) ) named.push_back( d );
			}

			// pack = pasta ACIMA da skin (weapons/bone/ak47/beast -> "bone"). Skin
			// solta na raiz (custom_weapons/beast/ak47) fica no grupo da raiz —
			// senao cada skin vira uma secao de 1 card.
			const auto skin_dir = named.empty( ) ? std::string{} : named.front( );
			m.pack = ( !tail.empty( ) && tail.back( ) != skin_dir ) ? tail.back( ) : root;
			if ( m.pack == "custom_weapons" ) m.pack = "custom";
			in.base = m.file;

			if ( named.empty( ) )
			{
				m.name = m.file;
				in.base_shown = true;
			}
			else
			{
				m.name = named.front( );
				in.ancestors.assign( named.begin( ) + 1, named.end( ) );
			}
			in.ancestors.insert( in.ancestors.end( ), root_dirs.begin( ), root_dirs.end( ) );
		}

		player_model::make_labels_unique( models, info );
	}

	inline void scan( )
	{
		std::lock_guard lock{ g_models_mutex };

		g_models.clear( );
		g_scanned = true;

		{
			std::lock_guard vlock{ player_model::g_validate_mutex };
			player_model::g_validate_cache.clear( );
		}

		const auto root = player_model::csgo_root( );
		if ( root.empty( ) )
		{
			return;
		}

		// custom_weapons/ e a pasta "nossa"; as outras sao onde packs de
		// replacement costumam cair quando extraidos direto no csgo/.
		// characters/ e agents/ ficam com o player model.
		static constexpr const char* k_subdirs[]{ "custom_weapons", "weapons", "phase2/weapons", "models/weapons", "models/weapon", "models/knives" };
		constexpr auto k_limit{ 4096 };

		std::vector<entry> found{};
		std::unordered_set<std::string> seen{};

		for ( const auto* sub : k_subdirs )
		{
			std::error_code ec{};
			const std::filesystem::path dir = std::filesystem::path{ root } / sub;

			if ( !std::filesystem::exists( dir, ec ) )
			{
				continue;
			}

			for ( std::filesystem::recursive_directory_iterator it{ dir, std::filesystem::directory_options::skip_permission_denied, ec };
				it != std::filesystem::recursive_directory_iterator{} && found.size( ) < k_limit; it.increment( ec ) )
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
				rel.resize( rel.size( ) - 2 ); // .vmdl_c -> .vmdl

				if ( !seen.insert( rel ).second || player_model::is_blacklisted( rel ) )
				{
					continue;
				}

				const auto filename = p.filename( ).string( );
				const auto base = filename.substr( 0, filename.find( ".vmdl_c" ) );

				// pecas soltas do pack (braco, pente, hitbox), nunca a arma inteira
				if ( player_model::ends_with( base, "_arm" ) || player_model::ends_with( base, "_arms" )
					|| player_model::ends_with( base, "_hb" ) || player_model::ends_with( base, "_hitbox" )
					|| player_model::ends_with( base, "_mag" ) || player_model::ends_with( base, "_physics" ) )
				{
					continue;
				}

				entry e{};
				e.name = base; // rotulo de verdade sai do label_models( ), com todos na mao
				e.file = base;
				e.preview = player_model::find_preview( p, base );
				e.rel = std::move( rel );
				read_identity( p.string( ), e );
				found.push_back( std::move( e ) );
			}
		}

		// Mesma regra do player model: existindo "<x>_ag2", o "<x>" base fica
		// sem animacao no animgraph 2 — esconde.
		std::unordered_set<std::string> ag2_rels{};
		for ( const auto& m : found )
		{
			if ( m.rel.size( ) > 9 && m.rel.compare( m.rel.size( ) - 9, 9, "_ag2.vmdl" ) == 0 )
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

		label_models( g_models, k_subdirs );

		// pack, depois rotulo: a grade de arma desenha um cabecalho por pack
		std::sort( g_models.begin( ), g_models.end( ), []( const entry& a, const entry& b )
			{
				const auto pa = lower( a.pack ), pb = lower( b.pack );
				return pa != pb ? pa < pb : lower( a.name ) < lower( b.name );
			} );
	}

	inline void scan_once( )
	{
		if ( !g_scanned )
		{
			scan( );
		}
	}

} // namespace features::changer::weapon_model
