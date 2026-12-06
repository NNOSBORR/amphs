#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/threadpool/threadpool.hpp>
#include <utilities/game_path.hpp>
#include "../changer.hpp"
#include "../sticker_images.hpp"

namespace features::changer {

	namespace {

		// Arvore de paint kits dentro do CEconItemSchema. O update 1.41.9.0
		// (2026-10-08) encolheu o schema em 0x50 bytes entre 0x224 e 0x2A0:
		// era 0x2F0, virou 0x2A0. Itens (0x128/0x130) e atributos (0x150/0x158)
		// ficam ANTES do corte e nao mudaram. Ler o offset antigo pegava lixo
		// plausivel e o read_string crashava a init no stage econ.
		constexpr std::uintptr_t k_paint_kit_tree{ 0x2A0 };

	} // namespace

	bool econ_item_system::initialize( )
	{
		std::uintptr_t schema{};
		auto schema_ready{ false };
		// 3 min: em boot frio de PC lento o CS2 fica no splash 1min+ e o schema
		// so' popula depois — 30s estourava e o INIT_FAIL matava o cheat inteiro
		// (log 2026-08-22 16:42: timeout com o jogo ainda "nao respondendo").
		constexpr auto max_attempts{ 1800 };
		constexpr auto retry_delay{ std::chrono::milliseconds( 100 ) };

		// Early injection can precede the schema's item-definition and paint-kit
		// tables. Wait until both are populated, then parse exactly once.
		for ( auto attempt = 0; attempt < max_attempts; ++attempt )
		{
			const auto system = memory::call<std::uintptr_t>( addresses::globals::item_system );
			schema = system
				? memory::safe_read<std::uintptr_t>( system + 0x8 ).value_or( 0 )
				: 0;

			if ( schema )
			{
				const auto item_count = memory::safe_read<int>( schema + 0x128 ).value_or( 0 );
				const auto item_array = memory::safe_read<std::uintptr_t>( schema + 0x130 ).value_or( 0 );
				const auto paint_count = memory::safe_read<int>( schema + k_paint_kit_tree ).value_or( 0 );
				const auto paint_nodes = memory::safe_read<std::uintptr_t>( schema + k_paint_kit_tree + 0x8 ).value_or( 0 );

				if ( item_count > 0 && item_count <= 10000 && item_array
					&& paint_count > 0 && paint_count <= 10000 && paint_nodes )
				{
					schema_ready = true;
					break;
				}
			}

			if ( attempt % 100 == 0 )
			{
				logging::console::print( xs( "[econ] waiting for item schema ({}s)" ), attempt / 10 );
			}

			std::this_thread::sleep_for( retry_delay );
		}

		if ( !schema_ready )
		{
			logging::console::print( xs( "[econ] timed out waiting for item schema" ) );
			return false;
		}

		// ⚠️ Contagem plausivel e REQUISITO, nao diagnostico.
		//
		// O schema publica os CONTADORES (0x128/0x2A0) antes de terminar de
		// preencher os ponteiros de nome de cada def. O laco acima so espera os
		// contadores, entao um parse que pegue essa janela devolve defs com nome
		// vazio — e classify( ) casa por NOME. Resultado: facas, luvas e agentes
		// saem zerados, o initialize( ) devolve true e o cheat injeta "com
		// sucesso". O usuario so descobre ao abrir o menu e ver as abas vazias.
		//
		// Por isso aqui a gente re-parseia ate os indices virem plausiveis, em vez
		// de aceitar o que veio. Sintoma que isso resolve: "tem horas que injeta
		// mas nao carrega agente/luva/faca".
		constexpr auto k_min_guns{ 10 };
		constexpr auto k_min_knives{ 5 };
		constexpr auto k_min_gloves{ 3 };
		constexpr auto k_min_agents{ 5 };
		constexpr auto k_min_paint_kits{ 100 };

		constexpr auto k_index_attempts{ 40 };
		constexpr auto k_index_delay{ std::chrono::milliseconds( 250 ) };

		auto indices_ok{ false };

		for ( auto attempt = 0; attempt < k_index_attempts; ++attempt )
		{
			// Estado zerado a cada tentativa: parse_* fazem push_back, entao sem
			// limpar a segunda passada duplicaria tudo.
			this->m_item_defs.clear( );
			this->m_paint_kits.clear( );
			this->m_def_index_map.clear( );
			this->m_paint_kit_map.clear( );
			this->m_knives.clear( );
			this->m_gloves.clear( );
			this->m_agents.clear( );
			this->m_guns.clear( );
			this->m_agent_names.clear( );

			if ( !this->parse_item_defs( schema ) )
			{
				logging::console::print( xs( "[econ] failed to parse item definitions" ) );
				return false;
			}

			if ( !this->parse_paint_kits( schema ) )
			{
				logging::console::print( xs( "[econ] failed to parse paint kits" ) );
				return false;
			}

			this->build_indices( );

			indices_ok = this->m_guns.size( ) >= k_min_guns
				&& this->m_knives.size( ) >= k_min_knives
				&& this->m_gloves.size( ) >= k_min_gloves
				&& this->m_agents.size( ) >= k_min_agents
				&& this->m_paint_kits.size( ) >= k_min_paint_kits;

			if ( indices_ok )
			{
				if ( attempt > 0 )
				{
					logging::console::print( xs( "[econ] indices ok na tentativa {}\n" ), attempt + 1 );
				}

				break;
			}

			logging::console::print(
				xs( "[econ] indices incompletos (tentativa {}/{}); schema ainda preenchendo\n" ),
				attempt + 1, k_index_attempts );

			std::this_thread::sleep_for( k_index_delay );
		}

		if ( !indices_ok )
		{
			// Falhar aqui e melhor que abrir o menu vazio: o INIT_FAIL diz o que
			// aconteceu, o menu vazio nao diz nada.
			logging::console::print( xs( "[econ] indices seguem incompletos apos {} tentativas\n" ), k_index_attempts );
			return false;
		}

		this->resolve_localized_names( );

		if ( !this->build_vpk_index( ) )
		{
			logging::console::print( xs( "[econ] failed to build VPK index" ) );
			return false;
		}

		this->build_skin_index( );
		this->build_cosmetic_index( );

		return true;
	}

	const econ_item_system::item_def* econ_item_system::find_def( std::int16_t def_index ) const
	{
		const auto it = this->m_def_index_map.find( def_index );
		if ( it == this->m_def_index_map.end( ) )
		{
			return nullptr;
		}

		return &this->m_item_defs[ it->second ];
	}

	const econ_item_system::sticker_kit* econ_item_system::find_sticker_kit( int id ) const
	{
		// imagem do usuario: kit local da biblioteca (nullptr se o arquivo sumiu)
		if ( sticker_images::is_custom( id ) )
		{
			return sticker_images::find_kit( id );
		}

		const auto it = this->m_sticker_kit_map.find( id );
		if ( it == this->m_sticker_kit_map.end( ) )
		{
			return nullptr;
		}

		return &this->m_sticker_kits[ it->second ];
	}

	const econ_item_system::keychain_def* econ_item_system::find_keychain( int id ) const
	{
		const auto it = this->m_keychain_map.find( id );
		if ( it == this->m_keychain_map.end( ) )
		{
			return nullptr;
		}

		return &this->m_keychains[ it->second ];
	}

	const econ_item_system::collection* econ_item_system::find_collection( std::int16_t def_index, int paint_kit_id ) const
	{
		const auto key = ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( def_index ) ) << 32 ) | static_cast< std::uint32_t >( paint_kit_id );
		const auto it = this->m_collection_map.find( key );
		return it == this->m_collection_map.end( ) ? nullptr : &this->m_collections[ it->second ];
	}

	const econ_item_system::paint_kit* econ_item_system::find_paint_kit( int id ) const
	{
		const auto it = this->m_paint_kit_map.find( id );
		if ( it == this->m_paint_kit_map.end( ) )
		{
			return nullptr;
		}

		return &this->m_paint_kits[ it->second ];
	}

	const econ_item_system::skin_image* econ_item_system::get_skin_image( const std::string& image_inventory )
	{
		if ( image_inventory.empty( ) )
		{
			return nullptr;
		}

		// miniatura de imagem do usuario: arquivo solto, cache proprio
		if ( image_inventory.starts_with( sticker_images::k_image_prefix ) )
		{
			return sticker_images::thumbnail( std::string_view{ image_inventory } );
		}

		std::lock_guard lock( this->m_image_mutex );

		auto it = this->m_image_cache.find( image_inventory );
		if ( it == this->m_image_cache.end( ) )
		{
			auto entry = std::make_shared<image_entry>( );
			it = this->m_image_cache.emplace( image_inventory, std::move( entry ) ).first;
			this->request_decode( image_inventory );
			return nullptr;
		}

		const auto state = it->second->state.load( std::memory_order_acquire );
		if ( state == image_state::ready )
		{
			return &it->second->image;
		}

		if ( state == image_state::decoded )
		{
			// Orcamento de decode por janela de frame. Payload JPEG/PNG (sticker,
			// chaveiro) e decodificado no WIC aqui na thread de render; sem teto,
			// rolar a grade de 11 mil stickers decodificava dezenas de PNG no mesmo
			// frame e dava engasgo visivel. Formato de bloco (BC7 etc) ja veio
			// pronto do worker e nao paga esse pedagio.
			if ( it->second->encoded )
			{
				constexpr auto k_budget_per_window{ 3 };
				constexpr auto k_window = std::chrono::milliseconds{ 16 };

				static auto window_start = std::chrono::steady_clock::now( );
				static auto spent{ 0 };

				const auto now = std::chrono::steady_clock::now( );
				if ( now - window_start >= k_window )
				{
					window_start = now;
					spent = 0;
				}

				if ( spent >= k_budget_per_window )
				{
					return nullptr;
				}

				++spent;
			}

			if ( this->finalize_texture( *it->second ) )
			{
				return &it->second->image;
			}
		}

		return nullptr;
	}

	const econ_item_system::skin_image* econ_item_system::get_skin_image( std::int16_t def_index, int paint_kit_id )
	{
		const auto def = this->find_def( def_index );
		if ( !def )
		{
			return nullptr;
		}

		const auto pk = ( paint_kit_id != 0 ) ? this->find_paint_kit( paint_kit_id ) : nullptr;
		const auto path = this->build_skin_image_path( def, pk );

		return this->get_skin_image( path );
	}

	int econ_item_system::combined_rarity( std::int16_t def_index, int paint_kit_id ) const
	{
		auto weapon_rarity{ 0 };
		auto paint_rarity{ 0 };
		auto category{ item_category::other };

		if ( const auto def = this->find_def( def_index ) )
		{
			weapon_rarity = def->rarity;
			category = def->category;
		}

		if ( const auto pk = this->find_paint_kit( paint_kit_id ) )
		{
			paint_rarity = pk->rarity;
		}

		if ( category == item_category::knife )
		{
			return 5;
		}

		return std::clamp( weapon_rarity + paint_rarity - 2, 0, 7 );
	}

	void econ_item_system::flush_skin_images( )
	{
		{
			std::lock_guard lock( this->m_image_mutex );
			this->m_image_cache.clear( );
		}

		{
			std::lock_guard lock( this->m_vpk_mutex );
			this->m_archive_handles.clear( );
		}
	}

	bool econ_item_system::parse_item_defs( std::uintptr_t schema )
	{
		const auto count = memory::read<int>( schema + 0x128 );
		const auto array = memory::read<std::uintptr_t>( schema + 0x130 );

		if ( !array || count <= 0 || count > 10000 )
		{
			return false;
		}

		this->m_item_defs.reserve( count );

		for ( auto i = 0; i < count; i++ )
		{
			const auto entry_base = array + static_cast< std::uintptr_t >( 32 * i );
			const auto def_index = memory::read<int>( entry_base + 16 );

			if ( def_index < -1 )
			{
				continue;
			}

			const auto def_ptr = memory::read<std::uintptr_t>( entry_base + 24 );
			if ( !def_ptr )
			{
				continue;
			}

			item_def item{};
			item.def_index = memory::read<std::int16_t>( def_ptr + 0x10 );
			item.loadout_slot = memory::read<int>( def_ptr + 0x338 );
			item.used_by_classes = memory::read<std::uint32_t>( def_ptr + 0x368 );
			item.rarity = memory::read<std::uint8_t>( def_ptr + 0x42 );

			if ( const auto name_ptr = memory::read<std::uintptr_t>( def_ptr + 0x260 ); name_ptr )
			{
				item.name = memory::read_string( name_ptr );
				item.item_class = item.name;
			}

			if ( const auto model_ptr = memory::read<std::uintptr_t>( def_ptr + 0x148 ); model_ptr )
			{
				item.model_player = memory::read_string( model_ptr );
			}

			if ( const auto img_ptr = memory::read<std::uintptr_t>( def_ptr + 0xA8 ); img_ptr )
			{
				item.image_inventory = memory::read_string( img_ptr );
			}

			if ( const auto token_ptr = memory::read<std::uintptr_t>( def_ptr + 0x70 ); token_ptr )
			{
				const auto token = memory::read_string( token_ptr );
				const auto localized = memory::call_vfunc<const char*>( addresses::globals::localize, 17, token.c_str( ) );

				if ( localized && *localized && std::strcmp( localized, token.c_str( ) ) != 0 )
				{
					item.localized_name = localized;
				}
				else
				{
					item.localized_name = item.name;
				}
			}
			else
			{
				item.localized_name = item.name;
			}

			item.category = this->classify( item.item_class.c_str( ), item.loadout_slot );
			this->m_item_defs.push_back( std::move( item ) );
		}

		return !this->m_item_defs.empty( );
	}

	bool econ_item_system::parse_paint_kits( std::uintptr_t schema )
	{
		const auto tree_base = schema + k_paint_kit_tree;

		const auto count = memory::read<int>( tree_base + 0x00 );
		const auto nodes = memory::read<std::uintptr_t>( tree_base + 0x08 );

		if ( !nodes || count <= 0 || count > 10000 )
		{
			return false;
		}

		this->m_paint_kits.reserve( count );

		for ( auto i = 0; i < count; i++ )
		{
			const auto node_base = nodes + static_cast< std::uintptr_t >( 32 * i );
			const auto pk_ptr = memory::read<std::uintptr_t>( node_base + 24 );

			if ( !pk_ptr )
			{
				continue;
			}

			paint_kit pk{};
			pk.id = memory::read<int>( pk_ptr + 0x00 );
			pk.wear_min = memory::read<float>( pk_ptr + 0x6C );
			pk.wear_max = memory::read<float>( pk_ptr + 0x70 );
			pk.legacy_model = memory::read<bool>( pk_ptr + 0xAE );
			pk.rarity = static_cast< std::uint8_t >( memory::read<int>( pk_ptr + 0x44 ) & 0xFF );

			if ( const auto name_ptr = memory::read<std::uintptr_t>( pk_ptr + 0x08 ); name_ptr )
			{
				pk.name = memory::read_string( name_ptr );
			}

			if ( const auto desc_ptr = memory::read<std::uintptr_t>( pk_ptr + 0x10 ); desc_ptr )
			{
				pk.desc_token = memory::read_string( desc_ptr );
			}

			if ( const auto name_token_ptr = memory::read<std::uintptr_t>( pk_ptr + 0x18 ); name_token_ptr )
			{
				pk.name_token = memory::read_string( name_token_ptr );
			}

			this->m_paint_kits.push_back( std::move( pk ) );
		}

		return !this->m_paint_kits.empty( );
	}

	void econ_item_system::build_indices( )
	{
		for ( auto i = 0ull; i < this->m_item_defs.size( ); i++ )
		{
			const auto& def = this->m_item_defs[ i ];
			this->m_def_index_map[ def.def_index ] = i;

			// NAO filtrar por image_inventory/model_player aqui. Tentativa em 05/08 de
			// podar "agentes antigos" com esses campos esvaziou luvas E agentes por
			// completo no jogo: o schema desta build nao preenche image_inventory pra
			// essas duas categorias (guns preenchem, por isso o icone de arma aparece).
			// A poda de agentes mortos precisa de outro sinal — levantar os dados
			// primeiro, nunca gatear a lista inteira num campo nao verificado.
			switch ( def.category )
			{
			case item_category::knife:
				// As 3 facas vanilla localizam todas pro mesmo nome generico ("Faca") e
				// nao sao modelos equipaveis pelo changer — escondidas da LISTA, mas
				// continuam categoria knife pro knives.cpp reconhecer a arma atual.
				if ( def.name != xs( "weapon_knife" ) && def.name != xs( "weapon_knife_t" ) && def.name != xs( "weapon_knifegg" ) )
				{
					this->m_knives.push_back( &def );
				}
				break;
			case item_category::glove:
			{
				// As luvas PADRAO ("Luvas Padrão") nao sao equipaveis pelo changer.
				// Escondidas so da LISTA — a categoria continua glove, pelo mesmo
				// motivo das facas vanilla: o backend precisa reconhecer o item que
				// o jogador tem equipado (esconder via classify quebrou o knife
				// changer inteiro em 05/08).
				// 12/08 — filtro anterior (substring "default" no name OU item_class)
				// era agressivo demais e derrubou todas as luvas quando a CS2 mudou
				// algum item_class incluindo "default". Restrito para MATCH EXATO nas
				// tres defaults conhecidas (t_gloves/ct_gloves/default_gloves), pra
				// nao poder mais esvaziar a lista silenciosamente.
				auto to_lower = [ ]( std::string s )
					{
						for ( auto& c : s )
						{
							c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
						}

						return s;
					};

				const auto lname = to_lower( def.name );

				const auto is_default = lname == xs( "t_gloves" )
					|| lname == xs( "ct_gloves" )
					|| lname == xs( "default_gloves" );

				if ( !is_default )
				{
					this->m_gloves.push_back( &def );
				}

				break;
			}
			case item_category::agent:
			{
				// Os modelos padrao herdados do CS:GO existem como DEZENAS de defs
				// distintas que localizam todas pro MESMO nome ("Agente T Padrao"),
				// entulhando a lista com tiles indistinguiveis. Agentes de verdade tem
				// nome unico, entao guardar so a primeira ocorrencia de cada nome
				// colapsa os padroes em um e nao toca no resto.
				// Dedupe por NOME (nao por campo do schema): independe de idioma e,
				// diferente do filtro de 05/08, nunca pode esvaziar a lista.
				const auto& key = def.localized_name.empty( ) ? def.name : def.localized_name;

				if ( this->m_agent_names.insert( key ).second )
				{
					this->m_agents.push_back( &def );
				}

				break;
			}
			case item_category::gun:
				this->m_guns.push_back( &def );
				break;
			default:
				break;
			}
		}

		for ( auto i = 0ull; i < this->m_paint_kits.size( ); i++ )
		{
			this->m_paint_kit_map[ this->m_paint_kits[ i ].id ] = i;
		}

		// Diagnostico rapido pos-CS2 update: se algum contador zerar a UI da
		// aba correspondente fica vazia. Ver crash "luvas param de aparecer"
		// 12/08 — filtro de default gloves estava esvaziando m_gloves.
		logging::console::print( xs( "[econ] indices built: guns={} knives={} gloves={} agents={} paintkits={}\n" ),
			this->m_guns.size( ), this->m_knives.size( ), this->m_gloves.size( ),
			this->m_agents.size( ), this->m_paint_kits.size( ) );
	}

	void econ_item_system::resolve_localized_names( )
	{
		auto resolved{ 0 };
		auto fallback{ 0 };

		for ( auto& pk : this->m_paint_kits )
		{
			if ( !pk.name_token.empty( ) )
			{
				const auto localized = memory::call_vfunc<const char*>( addresses::globals::localize, 17, pk.name_token.c_str( ) );
				if ( localized && *localized && std::strcmp( localized, pk.name_token.c_str( ) ) != 0 )
				{
					pk.localized_name = localized;
					resolved++;
					continue;
				}
			}

			pk.localized_name = pk.name;
			fallback++;
		}
	}

	bool econ_item_system::build_vpk_index( )
	{
		if ( this->m_vpk_indexed )
		{
			return !this->m_vpk_index.empty( );
		}

		this->m_vpk_indexed = true;

		const auto csgo_directory = game_path::csgo_directory( );
		if ( !csgo_directory )
		{
			return false;
		}

		std::ifstream file( *csgo_directory / L"pak01_dir.vpk", std::ios::binary );

		if ( !file.is_open( ) )
		{
			return false;
		}

		this->m_vpk_directory = *csgo_directory;

#pragma pack( push, 1 )
		struct vpk_header
		{
			std::uint32_t signature;
			std::uint32_t version;
			std::uint32_t tree_size;
			std::uint32_t file_data_section_size;
			std::uint32_t archive_md5_section_size;
			std::uint32_t other_md5_section_size;
			std::uint32_t signature_section_size;
		};

		struct vpk_entry
		{
			std::uint32_t crc;
			std::uint16_t preload_bytes;
			std::uint16_t archive_index;
			std::uint32_t entry_offset;
			std::uint32_t entry_length;
			std::uint16_t terminator;
		};
#pragma pack( pop )

		vpk_header header{};
		file.read( reinterpret_cast< char* >( &header ), sizeof( header ) );

		if ( header.signature != 0x55AA1234 || header.version != 2 )
		{
			return false;
		}

		const auto tree_end = static_cast< std::streamoff >( sizeof( vpk_header ) ) + static_cast< std::streamoff >( header.tree_size );

		while ( file.tellg( ) < tree_end )
		{
			std::string extension;
			std::getline( file, extension, '\0' );

			if ( extension.empty( ) )
			{
				break;
			}

			const auto is_vtex = extension == xs( "vtex_c" );
			const auto is_txt = extension == xs( "txt" );
			const auto is_vmat = extension == xs( "vmat_c" );

			while ( true )
			{
				std::string dir_path;
				std::getline( file, dir_path, '\0' );

				if ( dir_path.empty( ) )
				{
					break;
				}

				const auto is_econ = is_vtex && dir_path.find( xs( "panorama/images/econ" ) ) != std::string::npos;
				// Patterns de paint kit (recolor do custom colors): chave = caminho
				// completo sem extensao, igual ao resource name ".vtex" do kit.
				const auto is_pattern = is_vtex && ( dir_path.rfind( xs( "materials/models/weapons/customization/paints" ), 0 ) == 0
					|| dir_path.rfind( xs( "items/assets/paintkits" ), 0 ) == 0
					// atlas dos digitos da C4 (bomb code): chave = resource name sem ".vtex"
					|| dir_path == xs( "weapons/models/c4/materials" ) );

				// Adesivos portadores da imagem do usuario (sticker_images): textura e
				// .vmat dos capsules de 2014. A chave do .vmat ganha ".vmat" pra nao
				// colidir com a de uma textura.
				const auto is_carrier = ( is_vtex || is_vmat ) && ( dir_path == xs( "stickers/dreamhack" )
					|| dir_path == xs( "stickers/standard" ) || dir_path == xs( "stickers/stickers2" ) );

				// items_game.txt: fonte dos sticker kits e chaveiros. Indexado com a
				// chave "scripts/items/items_game" (sem extensao, igual as vtex).
				const auto is_items_game = is_txt && dir_path == xs( "scripts/items" );

				while ( true )
				{
					std::string filename;
					std::getline( file, filename, '\0' );

					if ( filename.empty( ) )
					{
						break;
					}

					vpk_entry entry{};
					file.read( reinterpret_cast< char* >( &entry ), sizeof( entry ) );

					if ( entry.preload_bytes > 0 )
					{
						file.seekg( entry.preload_bytes, std::ios::cur );
					}

					if ( !is_econ && !is_pattern && !is_carrier && !( is_items_game && filename == xs( "items_game" ) ) )
					{
						continue;
					}

					constexpr auto prefix_len = std::string_view( "panorama/images/" ).size( );
					auto key = is_econ
						? ( dir_path.substr( prefix_len ) + "/" + filename )
						: ( dir_path + "/" + filename );
					if ( is_carrier && is_vmat )
					{
						key += xs( ".vmat" );
					}

					this->m_vpk_index[ std::move( key ) ] = vpk_file_entry
					{
						entry.archive_index,
						entry.entry_offset,
						entry.entry_length
					};
				}
			}
		}

		return !this->m_vpk_index.empty( );
	}

	namespace {

		// ─── tokenizer de KeyValues ──────────────────────────────────────────
		// items_game.txt tem ~8 MB. Um tokenizer sobre string_view, sem alocar por
		// token, e a diferenca entre a lista de stickers sair na hora e o primeiro
		// frame do menu travar.
		class kv_tokenizer
		{
		public:
			explicit kv_tokenizer( std::string_view text ) : m_text{ text } {}

			// Proximo token: "{", "}" ou o conteudo de uma string entre aspas.
			// Comentarios // sao pulados.
			[[nodiscard]] bool next( std::string_view& out )
			{
				while ( this->m_pos < this->m_text.size( ) )
				{
					const auto c = this->m_text[ this->m_pos ];

					if ( c == ' ' || c == '\t' || c == '\r' || c == '\n' )
					{
						++this->m_pos;
						continue;
					}

					if ( c == '/' && this->m_pos + 1 < this->m_text.size( ) && this->m_text[ this->m_pos + 1 ] == '/' )
					{
						while ( this->m_pos < this->m_text.size( ) && this->m_text[ this->m_pos ] != '\n' )
						{
							++this->m_pos;
						}

						continue;
					}

					break;
				}

				if ( this->m_pos >= this->m_text.size( ) )
				{
					return false;
				}

				const auto c = this->m_text[ this->m_pos ];

				if ( c == '{' || c == '}' )
				{
					out = this->m_text.substr( this->m_pos, 1 );
					++this->m_pos;
					return true;
				}

				if ( c != '"' )
				{
					// token solto sem aspas: consome ate o proximo espaco
					const auto start = this->m_pos;
					while ( this->m_pos < this->m_text.size( )
						&& !std::isspace( static_cast< unsigned char >( this->m_text[ this->m_pos ] ) ) )
					{
						++this->m_pos;
					}

					out = this->m_text.substr( start, this->m_pos - start );
					return true;
				}

				++this->m_pos;
				const auto start = this->m_pos;

				while ( this->m_pos < this->m_text.size( ) && this->m_text[ this->m_pos ] != '"' )
				{
					++this->m_pos;
				}

				out = this->m_text.substr( start, this->m_pos - start );

				if ( this->m_pos < this->m_text.size( ) )
				{
					++this->m_pos;
				}

				return true;
			}

		private:
			std::string_view m_text{};
			std::size_t m_pos{};
		};

		[[nodiscard]] std::string lowercase_copy( std::string value )
		{
			for ( auto& c : value )
			{
				c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			}

			return value;
		}

		// "dh_gologo1_holo" -> "Dh Gologo1 Holo". Fallback pra quando o token de
		// localizacao nao resolve (sticker de operacao antiga, idioma sem string).
		[[nodiscard]] std::string humanize_name( std::string_view name )
		{
			std::string out{};
			out.reserve( name.size( ) );

			auto upper_next{ true };

			for ( const auto c : name )
			{
				if ( c == '_' || c == '-' )
				{
					out.push_back( ' ' );
					upper_next = true;
					continue;
				}

				out.push_back( upper_next ? static_cast< char >( std::toupper( static_cast< unsigned char >( c ) ) ) : c );
				upper_next = false;
			}

			return out;
		}

		[[nodiscard]] std::string localize_hash_token( const std::string& token )
		{
			if ( token.size( ) < 2 || token.front( ) != '#' )
			{
				return {};
			}

			const auto* localized = memory::call_vfunc<const char*>(
				addresses::globals::localize, 17, token.c_str( ) + 1 );

			if ( !localized || !*localized || std::strcmp( localized, token.c_str( ) + 1 ) == 0 )
			{
				return {};
			}

			return localized;
		}

		// Mesma ordem do bloco "rarities" do items_game.
		[[nodiscard]] std::uint8_t rarity_from_name( std::string_view name )
		{
			if ( name == "common" ) { return 1; }
			if ( name == "uncommon" ) { return 2; }
			if ( name == "rare" ) { return 3; }
			if ( name == "mythical" ) { return 4; }
			if ( name == "legendary" ) { return 5; }
			if ( name == "ancient" ) { return 6; }
			if ( name == "immortal" ) { return 7; }
			return 0;
		}

	} // namespace

	// ─── sticker kits e chaveiros ────────────────────────────────────────────
	// Le scripts/items/items_game.txt do VPK e varre TODAS as ocorrencias dos
	// blocos "sticker_kits" e "keychain_definitions". O arquivo e a base MAIS
	// cada operacao concatenada: parar na primeira ocorrencia (como faz o
	// ChadWare2) perde todo sticker lancado depois da primeira operacao.
	//
	// Vem do arquivo e nao do CEconItemSchema de proposito: essas duas listas nao
	// tem offset estavel na client.dll, e o items_game.txt e texto versionado
	// pela Valve — nao quebra a cada rebuild.
	// "item_sets" { "<set>" { "name" "#..." "is_collection" "1" "items" {
	//   "[cu_ak47_rubber]weapon_ak47" "1" ... } } } — o bloco aparece varias vezes
	// (base + operacoes); a mesma colecao em dois blocos soma os itens.
	void econ_item_system::build_collection_index( std::string_view text )
	{
		std::unordered_map<std::string_view, int> kit_by_name{};
		for ( const auto& pk : this->m_paint_kits )
		{
			kit_by_name.emplace( pk.name, pk.id );
		}

		std::unordered_map<std::string_view, std::int16_t> def_by_name{};
		for ( const auto& def : this->m_item_defs )
		{
			def_by_name.emplace( def.item_class, def.def_index );
		}

		std::unordered_map<std::string, std::size_t> by_id{};
		kv_tokenizer tokenizer{ text };
		std::string_view token{};

		while ( tokenizer.next( token ) )
		{
			if ( token != "item_sets" || !tokenizer.next( token ) || token != "{" )
			{
				continue;
			}

			while ( tokenizer.next( token ) && token != "}" )
			{
				const std::string set_id{ token };
				if ( !tokenizer.next( token ) || token != "{" )
				{
					continue;
				}

				collection set{ set_id };
				auto is_collection{ false };
				auto in_items{ false };
				auto depth{ 1 };

				while ( depth > 0 && tokenizer.next( token ) )
				{
					if ( token == "}" )
					{
						--depth;
						in_items = false;
						continue;
					}

					if ( token == "{" )
					{
						++depth;
						continue;
					}

					const auto key = token;
					if ( !tokenizer.next( token ) )
					{
						break;
					}

					if ( token == "{" )
					{
						++depth;
						in_items = depth == 2 && key == "items";
						continue;
					}

					if ( depth == 1 && key == "is_collection" )
					{
						is_collection = token == "1";
					}
					else if ( depth == 1 && key == "name" )
					{
						set.name = token;
					}
					else if ( in_items && depth == 2 && key.size( ) > 2 && key.front( ) == '[' )
					{
						const auto close = key.find( ']' );
						if ( close == std::string_view::npos )
						{
							continue;
						}

						const auto kit = kit_by_name.find( key.substr( 1, close - 1 ) );
						const auto def = def_by_name.find( key.substr( close + 1 ) );
						if ( kit != kit_by_name.end( ) && def != def_by_name.end( ) )
						{
							set.items.push_back( { def->second, kit->second } );
						}
					}
				}

				if ( !is_collection || set.items.empty( ) )
				{
					continue;
				}

				const auto [ it, inserted ] = by_id.emplace( set.id, this->m_collections.size( ) );
				if ( inserted )
				{
					this->m_collections.push_back( std::move( set ) );
				}
				else
				{
					auto& existing = this->m_collections[ it->second ].items;
					existing.insert( existing.end( ), set.items.begin( ), set.items.end( ) );
				}
			}
		}

		for ( std::size_t index = 0; index < this->m_collections.size( ); ++index )
		{
			for ( const auto& item : this->m_collections[ index ].items )
			{
				const auto key = ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( item.def_index ) ) << 32 ) | static_cast< std::uint32_t >( item.paint_kit_id );
				this->m_collection_map.emplace( key, index );
			}
		}

		logging::console::print( xs( "[econ] collections: {} ({} skins)\n" ), this->m_collections.size( ), this->m_collection_map.size( ) );
	}

	void econ_item_system::build_cosmetic_index( )
	{
		std::vector<std::byte> raw;
		{
			std::lock_guard lock( this->m_vpk_mutex );
			raw = this->read_vpk( xs( "scripts/items/items_game" ) );
		}

		if ( raw.empty( ) )
		{
			logging::console::print( xs( "[econ] items_game.txt fora do VPK — stickers/chaveiros indisponiveis\n" ) );
			return;
		}

		const std::string_view text{ reinterpret_cast< const char* >( raw.data( ) ), raw.size( ) };

        m_equipment = equipment::parse_catalog(text);
        for (auto& item : m_equipment) {
            const auto localized = localize_hash_token(item.token);
            if (!localized.empty()) item.name = localized;
            if (item.name.empty()) item.name = std::to_string(item.def);
            item.search = lowercase_copy(item.name + "\n" + item.token + "\n" + item.key());
        }
        std::sort(m_equipment.begin(), m_equipment.end(), [](const auto& a, const auto& b) {
            return a.type != b.type ? a.type < b.type : a.name < b.name;
        });
        logging::console::print("[econ] equipment catalog: {} entries", m_equipment.size());
		this->build_collection_index( text );

		kv_tokenizer tokenizer{ text };
		std::string_view token{};

		// map por id: ocorrencias posteriores sobrescrevem as antigas, que e o
		// comportamento do proprio parser da Valve.
		std::unordered_map<int, sticker_kit> stickers{};
		std::unordered_map<int, keychain_def> chains{};
		std::unordered_map<int, std::uint8_t> paint_styles{};

		while ( tokenizer.next( token ) )
		{
			const auto is_sticker_block = ( token == "sticker_kits" );
			const auto is_keychain_block = ( token == "keychain_definitions" );
			// "paint_kits" tambem aparece varias vezes (base + operacoes). So o
			// "style" interessa: decide se o custom colors do kit tem consumidor
			// no shader (paintkit_colors).
			const auto is_paint_block = ( token == "paint_kits" );

			if ( !is_sticker_block && !is_keychain_block && !is_paint_block )
			{
				continue;
			}

			if ( !tokenizer.next( token ) || token != "{" )
			{
				continue;
			}

			// dentro do bloco: "<id>" { chave valor ... }
			while ( tokenizer.next( token ) && token != "}" )
			{
				const std::string id_text{ token };
				const auto id = std::atoi( id_text.c_str( ) );

				if ( !tokenizer.next( token ) || token != "{" )
				{
					continue;
				}

				std::string name{};
				std::string item_name{};
				std::string material{};
				std::string loc_name{};
				std::string image_inventory{};
				std::uint8_t rarity{};
				int style{ -1 };

				auto depth{ 1 };

				while ( depth > 0 && tokenizer.next( token ) )
				{
					if ( token == "{" )
					{
						++depth;
						continue;
					}

					if ( token == "}" )
					{
						--depth;
						continue;
					}

					if ( depth != 1 )
					{
						continue;
					}

					const std::string key{ token };

					if ( !tokenizer.next( token ) )
					{
						break;
					}

					// valor que abre bloco: e sub-bloco, nao valor
					if ( token == "{" )
					{
						++depth;
						continue;
					}

					if ( key == "name" ) { name = token; }
					else if ( key == "item_name" ) { item_name = token; }
					else if ( key == "sticker_material" ) { material = token; }
					else if ( key == "loc_name" ) { loc_name = token; }
					else if ( key == "image_inventory" ) { image_inventory = token; }
					else if ( key == "item_rarity" ) { rarity = rarity_from_name( token ); }
					else if ( key == "style" ) { style = std::atoi( std::string{ token }.c_str( ) ); }
				}

				if ( is_paint_block )
				{
					if ( id > 0 && style >= 0 && style <= 255 )
					{
						paint_styles[ id ] = static_cast< std::uint8_t >( style );
					}

					continue;
				}

				if ( id <= 0 )
				{
					continue;
				}

				if ( is_sticker_block )
				{
					// sem material nao ha imagem nem sticker aplicavel (o kit 0
					// "default" cai aqui, e e exatamente o que queremos fora).
					if ( material.empty( ) )
					{
						continue;
					}

					sticker_kit kit{};
					kit.id = id;
					kit.name = std::move( name );
					kit.item_name = std::move( item_name );
					kit.material = std::move( material );
					kit.rarity = rarity;

					kit.localized_name = localize_hash_token( kit.item_name );
					if ( kit.localized_name.empty( ) )
					{
						kit.localized_name = humanize_name( kit.name );
					}

					// "Sticker | X" -> "X": o prefixo se repete em toda linha da
					// lista e so rouba largura.
					constexpr std::string_view sticker_prefix{ "Sticker | " };
					if ( kit.localized_name.rfind( sticker_prefix, 0 ) == 0 )
					{
						kit.localized_name.erase( 0, sticker_prefix.size( ) );
					}

					kit.image_inventory = std::string{ xs( "econ/stickers/" ) } + kit.material;
					kit.search_text = lowercase_copy( kit.localized_name + "\n" + kit.name + "\n" + std::to_string( kit.id ) );

					stickers[ id ] = std::move( kit );
					continue;
				}

				if ( image_inventory.empty( ) )
				{
					continue;
				}

				keychain_def chain{};
				chain.id = id;
				chain.name = std::move( name );
				chain.loc_name = std::move( loc_name );
				chain.image_inventory = std::move( image_inventory );
				chain.rarity = rarity;

				chain.localized_name = localize_hash_token( chain.loc_name );
				if ( chain.localized_name.empty( ) )
				{
					chain.localized_name = humanize_name( chain.name );
				}

				chain.search_text = lowercase_copy( chain.localized_name + "\n" + chain.name + "\n" + std::to_string( chain.id ) );

				chains[ id ] = std::move( chain );
			}
		}

		this->m_sticker_kits.reserve( stickers.size( ) );
		for ( auto& entry : stickers )
		{
			this->m_sticker_kits.push_back( std::move( entry.second ) );
		}

		this->m_keychains.reserve( chains.size( ) );
		for ( auto& entry : chains )
		{
			this->m_keychains.push_back( std::move( entry.second ) );
		}

		std::sort( this->m_sticker_kits.begin( ), this->m_sticker_kits.end( ),
			[]( const sticker_kit& a, const sticker_kit& b ) { return a.localized_name < b.localized_name; } );

		std::sort( this->m_keychains.begin( ), this->m_keychains.end( ),
			[]( const keychain_def& a, const keychain_def& b ) { return a.localized_name < b.localized_name; } );

		for ( std::size_t i{}; i < this->m_sticker_kits.size( ); ++i )
		{
			this->m_sticker_kit_map[ this->m_sticker_kits[ i ].id ] = i;
		}

		for ( std::size_t i{}; i < this->m_keychains.size( ); ++i )
		{
			this->m_keychain_map[ this->m_keychains[ i ].id ] = i;
		}

		auto styled{ 0 };
		for ( const auto& [id, style] : paint_styles )
		{
			if ( const auto it = this->m_paint_kit_map.find( id ); it != this->m_paint_kit_map.end( ) )
			{
				this->m_paint_kits[ it->second ].style = style;
				++styled;
			}
		}

		logging::console::print( xs( "[econ] cosmeticos: sticker kits={} chaveiros={} paint styles={}/{}\n" ),
			this->m_sticker_kits.size( ), this->m_keychains.size( ), styled, this->m_paint_kits.size( ) );
	}

	void econ_item_system::build_skin_index( )
	{
		std::unordered_map<std::string, int> pk_by_name;
		pk_by_name.reserve( this->m_paint_kits.size( ) );

		for ( const auto& pk : this->m_paint_kits )
		{
			pk_by_name.emplace( pk.name, pk.id );
		}

		std::unordered_map<std::string, std::int16_t> def_by_name;
		def_by_name.reserve( this->m_item_defs.size( ) );

		for ( const auto& d : this->m_item_defs )
		{
			if ( !d.name.empty( ) )
			{
				def_by_name.emplace( d.name, d.def_index );
			}
		}

		constexpr std::string_view prefix{ "econ/default_generated/" };
		constexpr std::string_view suffix{ "_light_png" };

		for ( const auto& [path, _] : this->m_vpk_index )
		{
			if ( !path.starts_with( prefix ) || !path.ends_with( suffix ) )
			{
				continue;
			}

			std::string_view stem( path );
			stem.remove_prefix( prefix.size( ) );
			stem.remove_suffix( suffix.size( ) );

			std::int16_t def_idx{ -1 };
			std::string_view pk_name;

			for ( auto i = stem.find( '_', 1 ); i != std::string_view::npos; i = stem.find( '_', i + 1 ) )
			{
				const auto candidate = std::string( stem.substr( 0, i ) );
				const auto it = def_by_name.find( candidate );

				if ( it == def_by_name.end( ) )
				{
					continue;
				}

				def_idx = it->second;
				pk_name = stem.substr( i + 1 );
			}

			if ( def_idx == -1 || pk_name.empty( ) )
			{
				continue;
			}

			const auto pk_it = pk_by_name.find( std::string( pk_name ) );
			if ( pk_it == pk_by_name.end( ) )
			{
				continue;
			}

			this->m_skins.push_back( { def_idx, pk_it->second } );
		}
	}

	void econ_item_system::request_decode( const std::string& image_inventory )
	{
		// Chamado com m_image_mutex ja tomado (get_skin_image). TODO o trabalho
		// pesado — I/O do VPK, decode do vtex e BC7->RGBA — roda no worker SEM o
		// m_image_mutex: antes o worker prendia esse mutex durante o decode
		// inteiro e a thread de render (que pega o mesmo mutex a cada
		// get_skin_image) ficava bloqueada — as skins apareciam uma a uma e o
		// menu engasgava. O I/O do VPK tambem rodava na thread de render, um
		// hit de disco por card novo no primeiro frame do grid.
		auto entry = this->m_image_cache[ image_inventory ];
		entry->state.store( image_state::loading, std::memory_order_release );

		threadpool::run( [ this, inv = image_inventory, entry ]( )
			{
				std::vector<std::byte> data;
				{
					std::lock_guard lock( this->m_vpk_mutex );
					data = this->read_vpk( inv + xs( "_png" ) );
				}

				if ( data.empty( ) || !this->decode_vtex( std::span<const std::byte>( data.data( ), data.size( ) ), *entry ) )
				{
					entry->state.store( image_state::failed, std::memory_order_release );
					return;
				}

				// BC7->RGBA aqui: no finalize_texture isso rodava na thread de
				// render e dava um hitch por imagem.
				if ( !entry->encoded && entry->format == DXGI_FORMAT_BC7_UNORM && !entry->mip_buffers.empty( ) )
				{
					std::vector<std::uint8_t> rgba( static_cast< std::size_t >( entry->width ) * entry->height * 4 );
					bc7::decode_image( entry->mip_buffers[ 0 ].data( ), rgba.data( ), static_cast< int >( entry->width ), static_cast< int >( entry->height ) );
					entry->mip_buffers[ 0 ] = std::move( rgba );
					entry->format = DXGI_FORMAT_R8G8B8A8_UNORM;
				}

				entry->state.store( image_state::decoded, std::memory_order_release );
			} );
	}

	bool econ_item_system::finalize_texture( image_entry& entry )
	{
		const auto device = xdraw::device( );
		if ( !device )
		{
			entry.state.store( image_state::failed, std::memory_order_release );
			return false;
		}

		if ( entry.mip_buffers.empty( ) )
		{
			entry.state.store( image_state::failed, std::memory_order_release );
			return false;
		}

		// Payload JPEG/PNG: decodifica e sobe pelo WIC. Roda AQUI (thread de
		// render) de proposito — o WIC precisa de COM inicializado, e os workers
		// do threadpool nao tem. O custo por imagem e limitado pelo orcamento no
		// get_skin_image, senao abrir a grade de stickers decodificaria dezenas de
		// PNG no mesmo frame.
		if ( entry.encoded )
		{
			const auto& payload = entry.mip_buffers[ 0 ];

			auto width{ 0 };
			auto height{ 0 };

			auto srv = xdraw::load_texture(
				std::span<const std::byte>{ reinterpret_cast< const std::byte* >( payload.data( ) ), payload.size( ) },
				&width, &height );

			if ( !srv )
			{
				entry.state.store( image_state::failed, std::memory_order_release );
				return false;
			}

			entry.image.srv = std::move( srv );
			entry.image.width = width > 0 ? width : static_cast< int >( entry.width );
			entry.image.height = height > 0 ? height : static_cast< int >( entry.height );

			entry.mip_buffers.clear( );
			entry.mip_buffers.shrink_to_fit( );

			entry.state.store( image_state::ready, std::memory_order_release );
			return true;
		}

		auto upload_format = entry.format;
		std::vector<std::uint8_t> rgba_pixels;

		if ( entry.format == DXGI_FORMAT_BC7_UNORM )
		{
			rgba_pixels.resize( static_cast< std::size_t >( entry.width ) * entry.height * 4 );
			bc7::decode_image( entry.mip_buffers[ 0 ].data( ), rgba_pixels.data( ), static_cast< int >( entry.width ), static_cast< int >( entry.height ) );
			upload_format = DXGI_FORMAT_R8G8B8A8_UNORM;
		}

		const auto upload_data = upload_format == DXGI_FORMAT_R8G8B8A8_UNORM && !rgba_pixels.empty( ) ? rgba_pixels.data( ) : entry.mip_buffers[ 0 ].data( );
		const auto upload_pitch = entry.width * 4;

		D3D11_TEXTURE2D_DESC td{};
		td.Width = entry.width;
		td.Height = entry.height;
		td.MipLevels = 0;
		td.ArraySize = 1;
		td.Format = upload_format;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		if ( FAILED( device->CreateTexture2D( &td, nullptr, &tex ) ) )
		{
			entry.state.store( image_state::failed, std::memory_order_release );
			return false;
		}

		Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
		device->GetImmediateContext( &ctx );

		ctx->UpdateSubresource( tex.Get( ), 0, nullptr, upload_data, upload_pitch, 0 );

		D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
		sv.Format = upload_format;
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = static_cast< UINT >( -1 );

		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		if ( FAILED( device->CreateShaderResourceView( tex.Get( ), &sv, &srv ) ) )
		{
			entry.state.store( image_state::failed, std::memory_order_release );
			return false;
		}

		ctx->GenerateMips( srv.Get( ) );

		entry.image.srv = std::move( srv );
		entry.image.width = static_cast< int >( entry.width );
		entry.image.height = static_cast< int >( entry.height );
		entry.mip_buffers.clear( );
		entry.mip_buffers.shrink_to_fit( );
		entry.state.store( image_state::ready, std::memory_order_release );

		return true;
	}

	econ_item_system::item_category econ_item_system::classify( const char* item_class, int loadout_slot )
	{
		// `item_class` here is the schema name read from the item def ("weapon_ak47",
		// "studded_bloodhound_gloves", "customplayer_ctm_sas"). Name matching comes
		// FIRST on purpose: loadout_slot lives at a hardcoded offset, and when that
		// offset goes stale after a CS2 rebuild the slot reads garbage, which used to
		// wipe gloves and agents out of the menu entirely while guns/knives (matched
		// by name) kept working. Names are stable across builds; the slot is only a
		// fallback now.
		if ( std::strncmp( item_class, xs( "customplayer_" ), 13 ) == 0 )
		{
			return item_category::agent;
		}

		if ( std::strstr( item_class, xs( "gloves" ) ) || std::strstr( item_class, xs( "handwraps" ) ) )
		{
			return item_category::glove;
		}

		if ( loadout_slot == 38 )
		{
			return item_category::agent;
		}

		if ( loadout_slot == 41 )
		{
			return item_category::glove;
		}

		// every knife is weapon_knife_* except the plain Bayonet — without this it
		// fell through to the weapon_ branch and showed up loose in the guns grid
		if ( std::strcmp( item_class, xs( "weapon_bayonet" ) ) == 0 )
		{
			return item_category::knife;
		}

		// ⚠️ As facas VANILLA (weapon_knife / weapon_knife_t) continuam categoria
		// `knife` de proposito: knives.cpp exige que a arma ATUAL do jogador seja
		// dessa categoria pra aplicar a skin, e sem faca comprada a arma atual e
		// justamente a vanilla. Reclassificar pra `other` matou o knife changer.
		// Elas so somem da LISTA da UI — ver is_ui_hidden_knife/build_indices.
		if ( std::strncmp( item_class, xs( "weapon_knife" ), 12 ) == 0 )
		{
			return item_category::knife;
		}

		if ( std::strncmp( item_class, xs( "weapon_" ), 7 ) == 0 )
		{
			if (
				std::strcmp( item_class, xs( "weapon_flashbang" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_hegrenade" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_smokegrenade" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_molotov" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_decoy" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_incgrenade" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_c4" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_healthshot" ) ) == 0 ||
				std::strcmp( item_class, xs( "weapon_knifegg" ) ) == 0
				)
			{
				return item_category::other;
			}

			return item_category::gun;
		}

		return item_category::other;
	}

	std::vector<std::byte> econ_item_system::read_game_file( const std::string& path )
	{
		std::lock_guard lock( this->m_vpk_mutex );
		return this->read_vpk( path );
	}

	std::string econ_item_system::find_game_file( std::string_view prefix )
	{
		std::lock_guard lock( this->m_vpk_mutex );
		for ( const auto& [path, _] : this->m_vpk_index )
		{
			if ( path.starts_with( prefix ) )
			{
				return path;
			}
		}
		return {};
	}

	std::vector<std::byte> econ_item_system::read_vpk( const std::string& path )
	{
		const auto it = this->m_vpk_index.find( path );
		if ( it == this->m_vpk_index.end( ) )
		{
			return {};
		}

		const auto& entry = it->second;
		auto& stream = this->m_archive_handles[ entry.archive_index ];

		if ( !stream.is_open( ) )
		{
			char archive_name[ 32 ];
			std::snprintf( archive_name, sizeof( archive_name ), xs( "pak01_%03d.vpk" ), entry.archive_index );

			stream.open( this->m_vpk_directory / archive_name, std::ios::binary );
			if ( !stream.is_open( ) )
			{
				return {};
			}
		}

		stream.seekg( entry.offset );

		std::vector<std::byte> data( entry.length );
		stream.read( reinterpret_cast< char* >( data.data( ) ), entry.length );

		return data;
	}

	bool econ_item_system::decode_vtex( std::span<const std::byte> data, image_entry& out )
	{
		const auto raw = reinterpret_cast< const std::uint8_t* >( data.data( ) );
		const auto size = data.size( );

		if ( size < 28 )
		{
			return false;
		}

		const auto file_size = *reinterpret_cast< const std::uint32_t* >( raw + 0x00 );
		const auto header_version = *reinterpret_cast< const std::uint16_t* >( raw + 0x04 );
		const auto block_count = *reinterpret_cast< const std::uint32_t* >( raw + 0x0C );

		if ( header_version != 12 || block_count == 0 || block_count > 64 )
		{
			return false;
		}

		constexpr auto block_header_size{ 16u };
		constexpr auto block_entry_size{ 12u };
		constexpr auto data_fourcc{ 'D' | ( 'A' << 8 ) | ( 'T' << 16 ) | ( 'A' << 24 ) };

		const std::uint8_t* data_block{ nullptr };
		auto data_block_offset{ 0ull };

		for ( auto i = 0u; i < block_count; i++ )
		{
			const auto entry_pos = block_header_size + i * block_entry_size;
			if ( static_cast< std::size_t >( entry_pos ) + block_entry_size > size )
			{
				break;
			}

			const auto type = *reinterpret_cast< const std::uint32_t* >( raw + entry_pos );
			const auto offset = *reinterpret_cast< const std::uint32_t* >( raw + entry_pos + 4 );

			if ( type != data_fourcc )
			{
				continue;
			}

			const auto data_start = entry_pos + 4 + offset;
			if ( static_cast< std::size_t >( data_start ) + 0x28 > size )
			{
				return false;
			}

			data_block = raw + data_start;
			data_block_offset = data_start;
			break;
		}

		if ( !data_block )
		{
			return false;
		}

		const auto width = static_cast< std::uint32_t >( *reinterpret_cast< const std::uint16_t* >( data_block + 0x14 ) );
		const auto height = static_cast< std::uint32_t >( *reinterpret_cast< const std::uint16_t* >( data_block + 0x16 ) );
		const auto format = *reinterpret_cast< const std::uint8_t* >( data_block + 0x1A );
		const auto mip_count = static_cast< std::uint32_t >( *reinterpret_cast< const std::uint8_t* >( data_block + 0x1B ) );
		const auto extra_data_offset = *reinterpret_cast< const std::uint32_t* >( data_block + 0x20 );
		const auto extra_data_count = *reinterpret_cast< const std::uint32_t* >( data_block + 0x24 );

		if ( width == 0 || height == 0 || mip_count == 0 )
		{
			return false;
		}

		// ── formato 15/16: o DATA guarda um JPEG/PNG inteiro ─────────────────
		// VTexFormat_t: 15 = JPEG_RGBA8888, 16 = PNG_RGBA8888. Nao ha bloco
		// comprimido pra descompactar — o payload E o arquivo de imagem. Quase
		// todo sticker e chaveiro do CS2 usa 16 (medido: 48 de 60 amostras), e era
		// por isso que eles apareciam em branco: o switch abaixo caia no default.
		if ( format == 15 || format == 16 )
		{
			constexpr std::array<std::uint8_t, 8> png_signature{ 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
			constexpr std::array<std::uint8_t, 3> jpeg_signature{ 0xFF, 0xD8, 0xFF };

			const auto* begin = raw + data_block_offset;
			const auto* end = raw + size;

			const auto* found = std::search( begin, end, png_signature.begin( ), png_signature.end( ) );
			if ( found == end )
			{
				found = std::search( begin, end, jpeg_signature.begin( ), jpeg_signature.end( ) );
			}

			if ( found == end )
			{
				return false;
			}

			// Ate o fim do arquivo: o container guarda um unico blob, e padding no
			// final nao incomoda o decoder (ele para no IEND / EOI).
			out.mip_buffers.clear( );
			out.mip_buffers.emplace_back( found, end );
			out.width = width;
			out.height = height;
			out.format = DXGI_FORMAT_R8G8B8A8_UNORM;
			out.encoded = true;

			return true;
		}

		auto dxgi_format{ DXGI_FORMAT_UNKNOWN };
		auto block_bytes{ 0u };
		auto bytes_per_pixel{ 0u };

		switch ( format )
		{
		case 1:
			dxgi_format = DXGI_FORMAT_BC1_UNORM;
			block_bytes = 8;
			break;
		case 2:
			dxgi_format = DXGI_FORMAT_BC3_UNORM;
			block_bytes = 16;
			break;
		case 4:
			dxgi_format = DXGI_FORMAT_R8G8B8A8_UNORM;
			bytes_per_pixel = 4;
			break;
		case 19:
			dxgi_format = DXGI_FORMAT_BC6H_UF16;
			block_bytes = 16;
			break;
		case 20:
			dxgi_format = DXGI_FORMAT_BC7_UNORM;
			block_bytes = 16;
			break;
		case 27:
			dxgi_format = DXGI_FORMAT_BC4_UNORM;
			block_bytes = 8;
			break;
		case 28:
			dxgi_format = DXGI_FORMAT_B8G8R8A8_UNORM;
			bytes_per_pixel = 4;
			break;
		default:
			return false;
		}

		auto calc_mip_size = [ & ]( std::uint32_t w, std::uint32_t h ) -> std::uint32_t
			{
				if ( block_bytes > 0 )
				{
					const auto bw = std::max( 4u, ( w + 3u ) & ~3u );
					const auto bh = std::max( 4u, ( h + 3u ) & ~3u );
					return ( bw / 4 ) * ( bh / 4 ) * block_bytes;
				}

				return w * h * bytes_per_pixel;
			};

		constexpr auto extra_compressed_mip_size{ 4u };
		auto is_compressed{ false };
		const std::uint32_t* compressed_sizes{ nullptr };
		auto compressed_sizes_count{ 0u };

		if ( extra_data_count > 0 )
		{
			const auto table_pos = static_cast< std::size_t >( 0x20 ) + extra_data_offset;

			for ( auto i = 0u; i < extra_data_count; i++ )
			{
				const auto entry_pos = table_pos + static_cast< std::size_t >( i ) * 12;
				if ( data_block_offset + entry_pos + 12 > size )
				{
					return false;
				}

				const auto etype = *reinterpret_cast< const std::uint32_t* >( data_block + entry_pos );
				const auto eoff = *reinterpret_cast< const std::uint32_t* >( data_block + entry_pos + 4 );
				const auto esize = *reinterpret_cast< const std::uint32_t* >( data_block + entry_pos + 8 );

				if ( etype != extra_compressed_mip_size )
				{
					continue;
				}

				const auto body_pos = entry_pos + 4 + eoff;
				if ( data_block_offset + body_pos + 12 > size || esize < 12 )
				{
					return false;
				}

				const auto int1 = *reinterpret_cast< const std::uint32_t* >( data_block + body_pos );
				const auto mips_offset = *reinterpret_cast< const std::uint32_t* >( data_block + body_pos + 4 );
				const auto mips_count_in_table = *reinterpret_cast< const std::uint32_t* >( data_block + body_pos + 8 );

				if ( int1 > 1 || mips_count_in_table != mip_count )
				{
					return false;
				}

				const auto array_pos = body_pos + 4 + mips_offset;
				if ( data_block_offset + array_pos + mips_count_in_table * 4u > size )
				{
					return false;
				}

				is_compressed = ( int1 == 1 );
				compressed_sizes = reinterpret_cast< const std::uint32_t* >( data_block + array_pos );
				compressed_sizes_count = mips_count_in_table;
				break;
			}
		}

		const auto pixel_start = static_cast< std::size_t >( file_size );
		if ( pixel_start >= size )
		{
			return false;
		}

		auto on_disk_size_for = [ & ]( std::uint32_t mip_level ) -> std::uint32_t
			{
				const auto mw = std::max( 1u, width >> mip_level );
				const auto mh = std::max( 1u, height >> mip_level );
				const auto uncompressed = calc_mip_size( mw, mh );

				if ( !is_compressed || compressed_sizes == nullptr || mip_level >= compressed_sizes_count )
				{
					return uncompressed;
				}

				const auto compressed = compressed_sizes[ mip_level ];
				return ( compressed >= uncompressed ) ? uncompressed : compressed;
			};

		std::vector<std::vector<std::uint8_t>> mip_buffers( 1 );
		auto cursor = pixel_start;

		for ( auto j = mip_count; j-- > 0u; )
		{
			const auto on_disk = on_disk_size_for( j );

			if ( cursor + on_disk > size )
			{
				return false;
			}

			if ( j == 0 )
			{
				const auto uncompressed = calc_mip_size( width, height );
				mip_buffers[ 0 ].resize( uncompressed );

				if ( !is_compressed || on_disk >= uncompressed )
				{
					if ( on_disk != uncompressed )
					{
						return false;
					}

					std::memcpy( mip_buffers[ 0 ].data( ), raw + cursor, uncompressed );
				}
				else
				{
					const auto decoded = LZ4_decompress_safe( reinterpret_cast< const char* >( raw + cursor ), reinterpret_cast< char* >( mip_buffers[ 0 ].data( ) ), static_cast< int >( on_disk ), static_cast< int >( uncompressed ) );
					if ( decoded != static_cast< int >( uncompressed ) )
					{
						return false;
					}
				}
			}

			cursor += on_disk;
		}

		out.mip_buffers = std::move( mip_buffers );
		out.width = width;
		out.height = height;
		out.format = dxgi_format;

		return true;
	}

	std::string econ_item_system::build_skin_image_path( const item_def* def, const paint_kit* pk ) const
	{
		if ( !pk || pk->id == 0 )
		{
			return def->image_inventory;
		}

		std::string_view base = def->image_inventory;
		if ( base.empty( ) )
		{
			base = def->name;
		}

		auto slash = base.find_last_of( '/' );
		std::string_view stem = ( slash == std::string_view::npos ) ? base : base.substr( slash + 1 );

		return std::string( xs( "econ/default_generated/" ) ) + std::string( stem ) + "_" + pk->name + xs( "_light" );
	}

} // namespace features::changer
