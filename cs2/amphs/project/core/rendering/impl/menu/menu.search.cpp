#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

#include "../../rendering.hpp"

// Busca do menu (lupa no topo). O indice nao e uma lista escrita a mao: todo
// widget com rotulo passa pela sonda do xui (xui::search::set_probe) com o card
// em que mora. Ao abrir a busca, um "crawl" desenha as abas de funcoes uma vez,
// fora da tela e sem input, para indexar ate o que o usuario nunca abriu —
// inclusive o conteudo dos popups das capsulas. Navegar = trocar aba/subaba e
// mandar o xui contornar o widget com a linha rainbow e rolar o card ate ele.

namespace rendering {

	namespace {

		constexpr auto k_field_id = xui::fnv1a( "##amphs_menu_search_field" );
		constexpr auto k_max_results{ 8 };
		constexpr auto k_row_h{ 38.0f };
		// Island: fechada, a busca e so a lupa (area de 38px) dentro da ilha
		constexpr auto k_pill_h{ 34.0f };
		constexpr auto k_pill_closed_w{ 38.0f };
		constexpr auto k_pill_open_w{ 250.0f };

		constexpr const char* k_tab_labels[ ]{ "Aim settings", "Visuals", "Inventory", "Misc", "Configs", "List", "Movement", "Lua", "Grenades" };

		[[nodiscard]] std::string lower( std::string_view v )
		{
			std::string out( v );
			for ( auto& c : out )
			{
				c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
			}
			return out;
		}

		[[nodiscard]] bool is_word_char( char c )
		{
			return std::isalnum( static_cast< unsigned char >( c ) ) != 0;
		}

		// "##player_esp" -> "player esp": cards sem cabecalho visivel ainda
		// precisam de um nome legivel no caminho do resultado.
		[[nodiscard]] std::string card_display( std::string_view heading, std::string_view key )
		{
			if ( !heading.empty( ) )
			{
				return lower( heading );
			}

			const auto pos = key.find( "##" );
			auto raw = pos == std::string_view::npos ? key : key.substr( pos + 2 );
			std::string out{};
			for ( const auto c : raw )
			{
				out.push_back( c == '_' ? ' ' : static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) ) );
			}
			return out;
		}

		[[nodiscard]] const char* kind_name( int k )
		{
			switch ( static_cast< xui::search::kind >( k ) )
			{
			case xui::search::kind::toggle: return "toggle";
			case xui::search::kind::slider: return "slider";
			case xui::search::kind::keybind: return "key";
			case xui::search::kind::combo: return "list";
			case xui::search::kind::multicombo: return "multi";
			case xui::search::kind::color: return "color";
			case xui::search::kind::button: return "button";
			case xui::search::kind::text_input: return "text";
			}
			return "";
		}

		// Distancia de edicao com transposicao (OSA), cortada cedo: so importa
		// saber se e <= 1 (um erro de digitacao).
		[[nodiscard]] bool within_one_typo( std::string_view a, std::string_view b )
		{
			if ( a == b )
			{
				return true;
			}

			const auto la = a.size( ), lb = b.size( );
			if ( la > lb + 1 || lb > la + 1 )
			{
				return false;
			}

			std::size_t i{}, j{};
			auto edits{ 0 };
			while ( i < la && j < lb )
			{
				if ( a[ i ] == b[ j ] )
				{
					++i;
					++j;
					continue;
				}

				if ( ++edits > 1 )
				{
					return false;
				}

				if ( la == lb )
				{
					// troca de duas letras vizinhas conta como um erro so
					if ( i + 1 < la && a[ i ] == b[ j + 1 ] && a[ i + 1 ] == b[ j ] )
					{
						i += 2;
						j += 2;
					}
					else
					{
						++i;
						++j;
					}
				}
				else if ( la > lb )
				{
					++i;
				}
				else
				{
					++j;
				}
			}

			edits += static_cast< int >( ( la - i ) + ( lb - j ) );
			return edits <= 1;
		}

		// Apelidos que o usuario digita e o menu chama de outro jeito (inclui PT).
		[[nodiscard]] std::string_view alias_for( std::string_view tok )
		{
			static constexpr std::pair<std::string_view, std::string_view> k_aliases[ ]{
				{ "wh", "esp" }, { "wallhack", "esp" }, { "walls", "esp" }, { "aim", "aimbot" },
				{ "trigger", "triggerbot" }, { "bunny", "bhop" }, { "bunnyhop", "bhop" }, { "pulo", "jump" },
				{ "tp", "third" }, { "terceira", "third" }, { "cor", "color" }, { "cores", "color" },
				{ "caixa", "box" }, { "vida", "health" }, { "nome", "name" }, { "arma", "weapon" },
				{ "som", "sound" }, { "ceu", "sky" }, { "mira", "crosshair" }, { "tecla", "key" },
				{ "brilho", "glow" }, { "luz", "light" }, { "mao", "hand" }, { "maos", "hands" },
				{ "velocidade", "speed" }, { "distancia", "distance" }, { "recuo", "recoil" },
				{ "espectador", "spectator" }, { "bala", "bullet" }, { "tiro", "shot" },
				{ "dano", "damage" }, { "aliado", "team" }, { "aliados", "team" }, { "equipe", "team" },
			};

			for ( const auto& [from, to] : k_aliases )
			{
				if ( tok == from )
				{
					return to;
				}
			}
			return {};
		}

	} // namespace

	// ---------------------------------------------------------------- indice

	void menu::search_probe( const xui::search::probe_item& item )
	{
		auto& self = g_menu;
		// fora do crawl so indexa com a busca aberta: com ela fechada a sonda
		// custava hash + lookup por widget por frame sem servir pra nada
		if ( s_probe_tab < 0 || item.label.empty( ) || ( !xui::search::crawling( ) && !self.m_search_open ) )
		{
			return;
		}

		// legit repete os mesmos widgets em cada grupo de arma: indexa so
		// o "all", senao "fov" devolveria 7 resultados iguais
		auto subtab = s_probe_subtab;
		if ( s_probe_tab == static_cast< int >( tab::legitbot ) )
		{
			if ( subtab != 0 )
			{
				return;
			}
		}

		const auto key = xui::fnv1a( item.label )
			^ ( xui::fnv1a( item.card ) * 31u )
			^ ( xui::fnv1a( item.owner ) * 131u )
			^ ( static_cast< std::uintptr_t >( s_probe_tab ) * 1000003u )
			^ ( static_cast< std::uintptr_t >( subtab ) * 7919u )
			^ ( static_cast< std::uintptr_t >( s_probe_section + 1 ) * 104729u );

		if ( !self.m_search_keys.insert( key ).second )
		{
			return;
		}

		search_entry e{};
		e.label = std::string( item.label );
		e.card = std::string( item.card );
		e.owner = std::string( item.owner );
		e.tab = s_probe_tab;
		e.subtab = subtab;
		e.section = s_probe_section;
		e.kind = static_cast< int >( item.k );
		e.label_lower = lower( e.label );
		e.owner_lower = lower( e.owner );

		const auto& def = k_subtab_defs[ e.tab ];
		std::string path{ k_tab_labels[ e.tab ] };
		if ( def.count > 0 && subtab < def.count && def.names[ subtab ] && !def.weapon_icons )
		{
			path += "  >  ";
			path += def.names[ subtab ];
		}
		if ( s_probe_section >= 0 && s_probe_section_name )
		{
			path += "  >  ";
			path += s_probe_section_name;
		}
		const auto card_name = card_display( item.heading, item.card );
		if ( !card_name.empty( ) )
		{
			path += "  >  ";
			path += card_name;
		}
		if ( !e.owner.empty( ) )
		{
			path += "  >  ";
			path += e.owner;
		}
		e.path = std::move( path );
		e.path_lower = lower( e.path );

		for ( std::size_t i = 0; i < e.label_lower.size( ); ++i )
		{
			if ( is_word_char( e.label_lower[ i ] ) && ( i == 0 || !is_word_char( e.label_lower[ i - 1 ] ) ) )
			{
				e.initials.push_back( e.label_lower[ i ] );
			}
		}

		self.m_search_entries.emplace_back( std::move( e ) );
		self.m_search_dirty = true;
	}

	void menu::crawl_search_index( )
	{
		auto& c = xui::ctx( );

		// Input neutro durante o crawl: nenhum hover, clique, scroll ou tecla
		// pode chegar nos widgets desenhados fora da tela.
		const auto saved_input = c.input;
		c.input.mouse_x = c.input.mouse_y = c.input.prev_mouse_x = c.input.prev_mouse_y = -100000.0f;
		c.input.mouse_down = c.input.mouse_clicked = c.input.mouse_released = c.input.mouse_double_clicked = false;
		c.input.rmb_down = c.input.rmb_clicked = c.input.rmb_released = false;
		c.input.scroll_delta = 0.0f;
		c.input.char_count = c.input.key_press_count = c.input.key_release_count = 0;

		const auto saved_tab = this->m_tab;
		const auto saved_subtab = this->m_subtab;
		const auto saved_body_x = this->m_body_x;
		const auto saved_body_y = this->m_body_y;

		// Corpo empurrado para longe e clip de 1px: o que for desenhado some.
		this->m_body_x = -30000.0f;
		this->m_body_y = -30000.0f;
		auto& dl = xui::draw::current( );
		dl.push_clip( -30000.0f, -30000.0f, 1.0f, 1.0f );

		const auto col_w = ( this->m_body_w - tokens::gap ) * 0.5f;

		xui::search::set_crawl( true );

		struct page { tab t; int sub; };
		static constexpr page k_pages[ ]{
			{ tab::legitbot, 0 },
			{ tab::visuals, 0 }, { tab::visuals, 1 }, { tab::visuals, 2 }, { tab::visuals, 3 }, { tab::visuals, 4 }, { tab::visuals, 5 },
			{ tab::misc, 0 }, { tab::misc, 1 }, { tab::misc, 2 }, { tab::misc, 3 }, { tab::misc, 4 },
			{ tab::grenades, 0 },
			{ tab::movement, 0 }, { tab::movement, 1 },
		};
		constexpr auto k_page_count = static_cast< int >( std::size( k_pages ) );

		// UMA pagina por frame: desenhar as 12 de uma vez travava o jogo ao abrir
		// a busca (varias paginas leem disco — lista de sons custom, skyboxes).
		const auto page_index = std::clamp( this->m_search_crawl_page, 0, k_page_count - 1 );
		{
			const auto& pg = k_pages[ page_index ];
			this->m_tab = static_cast< int >( pg.t );
			this->m_subtab = pg.sub;
			s_probe_tab = this->m_tab;
			s_probe_subtab = this->m_subtab;

			const auto windows_before = c.windows.size( );

			switch ( pg.t )
			{
			case tab::legitbot: this->draw_legitbot( col_w ); break;
			case tab::visuals:
				if ( pg.sub <= 2 )
				{
					this->draw_player( col_w );
				}
				else if ( pg.sub == 5 )
				{
					this->draw_materials( col_w );
				}
				else
				{
					this->draw_world( col_w );
				}
				break;
			case tab::misc: this->draw_misc( col_w ); break;
			case tab::movement: this->draw_movement( col_w ); break;
			case tab::grenades: this->draw_grenades( col_w ); break;
			default: break;
			}

			// uma aba que saia cedo sem fechar um begin_child nao pode vazar
			// window_state para o resto do frame
			while ( c.windows.size( ) > windows_before )
			{
				xui::end_child( );
			}
		}

		xui::search::set_crawl( false );
		s_probe_tab = -1;

		dl.pop_clip( );
		this->m_tab = saved_tab;
		this->m_subtab = saved_subtab;
		this->m_body_x = saved_body_x;
		this->m_body_y = saved_body_y;
		c.input = saved_input;

		this->m_search_dirty = true;
		if ( ++this->m_search_crawl_page >= k_page_count )
		{
			this->m_search_crawled = true;
			this->m_search_crawl_at = std::chrono::steady_clock::now( );
		}
	}

	// ---------------------------------------------------------------- ranking

	int menu::score_entry( const search_entry& e, std::string_view tok )
	{
		const auto& n = e.label_lower;

		if ( n == tok ) return 120;
		if ( n.starts_with( tok ) ) return 95;

		for ( std::size_t pos = n.find( tok ); pos != std::string::npos; pos = n.find( tok, pos + 1 ) )
		{
			if ( pos == 0 || !is_word_char( n[ pos - 1 ] ) )
			{
				return 80;
			}
		}

		if ( n.find( tok ) != std::string::npos ) return 62;
		if ( tok.size( ) >= 2 && e.initials.starts_with( tok ) ) return 58;
		if ( !e.owner_lower.empty( ) && e.owner_lower.find( tok ) != std::string::npos ) return 42;
		if ( e.path_lower.find( tok ) != std::string::npos ) return 30;

		// erro de digitacao em alguma palavra do nome ("edgebgu" -> "edgebug")
		if ( tok.size( ) >= 4 )
		{
			std::size_t start{};
			while ( start < n.size( ) )
			{
				while ( start < n.size( ) && !is_word_char( n[ start ] ) ) ++start;
				auto end = start;
				while ( end < n.size( ) && is_word_char( n[ end ] ) ) ++end;
				if ( end > start )
				{
					const auto word = std::string_view{ n }.substr( start, end - start );
					if ( within_one_typo( word, tok ) || ( word.size( ) > tok.size( ) && within_one_typo( word.substr( 0, tok.size( ) ), tok ) ) )
					{
						return 36;
					}
				}
				start = end;
			}
		}

		// letras em ordem, com pulos ("sklwk" -> "slowwalk" nao; "slwlk" -> sim)
		if ( tok.size( ) >= 3 )
		{
			std::size_t i{};
			auto gaps{ 0 };
			auto last = std::string::npos;
			for ( std::size_t k = 0; k < n.size( ) && i < tok.size( ); ++k )
			{
				if ( n[ k ] == tok[ i ] )
				{
					if ( last != std::string::npos && k != last + 1 ) ++gaps;
					last = k;
					++i;
				}
			}
			if ( i == tok.size( ) && gaps <= static_cast< int >( tok.size( ) ) / 2 )
			{
				return std::max( 12, 26 - gaps * 4 );
			}
		}

		return -1;
	}

	void menu::update_search_results( )
	{
		if ( !this->m_search_dirty && this->m_search_query == this->m_search_last_query )
		{
			return;
		}

		const auto query_changed = this->m_search_query != this->m_search_last_query;
		this->m_search_dirty = false;
		this->m_search_last_query = this->m_search_query;

		// tokens por espaco; cada um tem que casar com alguma coisa
		std::vector<std::string> tokens_{};
		{
			const auto q = lower( this->m_search_query );
			std::size_t start{};
			while ( start < q.size( ) )
			{
				while ( start < q.size( ) && q[ start ] == ' ' ) ++start;
				auto end = start;
				while ( end < q.size( ) && q[ end ] != ' ' ) ++end;
				if ( end > start )
				{
					tokens_.emplace_back( q.substr( start, end - start ) );
				}
				start = end;
			}
		}

		// guarda o resultado selecionado para nao pular quando o indice cresce
		std::size_t prev_selected_entry = static_cast< std::size_t >( -1 );
		if ( !query_changed && this->m_search_selected >= 0 && this->m_search_selected < static_cast< int >( this->m_search_visible_indices.size( ) ) )
		{
			prev_selected_entry = this->m_search_visible_indices[ static_cast< std::size_t >( this->m_search_selected ) ];
		}

		this->m_search_visible_indices.clear( );
		if ( tokens_.empty( ) )
		{
			this->m_search_selected = -1;
			return;
		}

		std::vector<std::pair<int, std::size_t>> ranked{};

		for ( std::size_t i = 0; i < this->m_search_entries.size( ); ++i )
		{
			const auto& e = this->m_search_entries[ i ];
			auto total{ 0 };
			auto ok{ true };
			for ( const auto& tok : tokens_ )
			{
				auto sc = score_entry( e, tok );
				if ( const auto alias = alias_for( tok ); !alias.empty( ) )
				{
					sc = std::max( sc, score_entry( e, alias ) - 4 );
				}
				if ( sc < 0 )
				{
					ok = false;
					break;
				}
				total += sc;
			}

			if ( !ok )
			{
				continue;
			}

			// alvo direto vale mais que item dentro de popup; nome curto (mais
			// especifico) desempata
			if ( e.owner.empty( ) ) total += 8;
			total -= static_cast< int >( e.label.size( ) ) / 6;
			ranked.emplace_back( total, i );
		}

		std::stable_sort( ranked.begin( ), ranked.end( ), [ ]( const auto& a, const auto& b ) { return a.first > b.first; } );

		for ( const auto& [score, idx] : ranked )
		{
			this->m_search_visible_indices.push_back( idx );
			if ( this->m_search_visible_indices.size( ) >= static_cast< std::size_t >( k_max_results ) )
			{
				break;
			}
		}

		auto new_selected = this->m_search_visible_indices.empty( ) ? -1 : 0;
		if ( prev_selected_entry != static_cast< std::size_t >( -1 ) )
		{
			for ( std::size_t i = 0; i < this->m_search_visible_indices.size( ); ++i )
			{
				if ( this->m_search_visible_indices[ i ] == prev_selected_entry )
				{
					new_selected = static_cast< int >( i );
					break;
				}
			}
		}

		const auto moved = new_selected != this->m_search_selected || query_changed;
		this->m_search_selected = new_selected;

		// digitar ja leva ate a funcao: o melhor resultado navega ao vivo
		if ( moved && new_selected >= 0 )
		{
			this->navigate_search_result( static_cast< std::size_t >( new_selected ), false );
		}
	}

	// ---------------------------------------------------------------- navegacao

	void menu::navigate_search_result( std::size_t index, bool commit )
	{
		if ( index >= this->m_search_visible_indices.size( ) )
		{
			return;
		}

		const auto& e = this->m_search_entries[ this->m_search_visible_indices[ index ] ];

		if ( this->m_tab != e.tab || this->m_subtab != e.subtab )
		{
			// popup aberto de outra aba nao pode ficar pendurado por cima
			xui::overlays::close_all( );
		}

		this->m_tab = std::clamp( e.tab, 0, static_cast< int >( tab::count ) - 1 );
		this->m_subtab = std::clamp( e.subtab, 0, std::max( 0, k_subtab_defs[ this->m_tab ].count - 1 ) );
		s_nav_section = e.section;

		xui::search::set_focus( e.label, e.card, e.owner, commit ? 5.0f : 1.5f, true );

		if ( commit )
		{
			this->close_search( true );
		}
	}

	void menu::open_search( )
	{
		if ( this->m_search_open )
		{
			return;
		}

		this->m_search_open = true;
		this->m_search_query.clear( );
		this->m_search_last_query.clear( );
		this->m_search_visible_indices.clear( );
		this->m_search_selected = -1;
		this->m_search_hovered = -1;
		this->m_search_caret_timer = 0.0f;
		// re-crawl so de tempos em tempos (pega widgets que aparecem com certa
		// opcao ligada); o indice continua valido entre aberturas
		if ( !this->m_search_crawled || std::chrono::steady_clock::now( ) - this->m_search_crawl_at > std::chrono::seconds( 60 ) )
		{
			this->m_search_crawled = false;
			this->m_search_crawl_page = 0;
		}
		xui::overlays::close_all( );
		xui::ctx( ).active_text_input = k_field_id;
	}

	void menu::close_search( bool keep_focus )
	{
		this->m_search_open = false;
		this->m_search_query.clear( );
		this->m_search_last_query.clear( );
		this->m_search_visible_indices.clear( );
		this->m_search_selected = -1;
		this->m_search_hovered = -1;

		if ( xui::ctx( ).active_text_input == k_field_id )
		{
			xui::ctx( ).active_text_input = xui::null_id;
		}

		if ( !keep_focus )
		{
			xui::search::clear_focus( );
		}
	}

	bool menu::search_swallows_mouse( ) const
	{
		if ( !this->m_search_open )
		{
			return false;
		}

		const auto& in = xui::ctx( ).input;
		return this->m_search_pill.contains( in.mouse_x, in.mouse_y )
			|| ( this->m_search_dropdown.h > 0.0f && this->m_search_dropdown.contains( in.mouse_x, in.mouse_y ) );
	}

	// ---------------------------------------------------------------- UI

	void menu::draw_search_bar( float right_edge, float min_left, float top_y, float hard_left )
	{
		auto& c = xui::ctx( );
		const auto& input = c.input;
		auto& dl = xui::draw::current( );
		const auto dt = xdraw::delta_time( );

		if ( !this->m_open && this->m_search_open )
		{
			this->close_search( true );
		}

		// Ctrl+F abre de qualquer lugar do menu
		if ( !this->m_search_open && input.ctrl_held( ) && c.active_text_input == xui::null_id )
		{
			for ( const auto vk : input.key_presses( ) )
			{
				if ( vk == 'F' )
				{
					this->open_search( );
					break;
				}
			}
		}

		// outro campo de texto pegou o foco: a busca cede
		if ( this->m_search_open && c.active_text_input != k_field_id )
		{
			this->close_search( true );
		}

		this->m_search_anim += ( ( this->m_search_open ? 1.0f : 0.0f ) - this->m_search_anim ) * std::min( 16.0f * dt, 1.0f );
		const auto open_t = xui::ease::out_cubic( this->m_search_anim );

		// A lupa mora na ilha, entre as abas e o seletor de config. Aberto, o
		// campo cresce pra esquerda POR CIMA das abas (fundo opaco) ate a largura
		// cheia, parando em hard_left (depois do logo).
		const auto open_left = std::max( hard_left, std::min( min_left, right_edge - k_pill_open_w ) );
		const auto max_w = std::max( k_pill_closed_w, right_edge - open_left );
		const auto pill_w = std::min( max_w, k_pill_closed_w + ( k_pill_open_w - k_pill_closed_w ) * open_t );
		const auto pill = xui::rect{ std::floor( right_edge - pill_w ), top_y, std::floor( pill_w ), k_pill_h };
		this->m_search_pill = pill;
		// fundo opaco so no trecho que cobre as abas (a pilula e translucida)
		if ( pill.x < min_left - 0.5f )
		{
			dl.rect_filled( pill.x, pill.y, pill.w, pill.h, tokens::col_elevated.alpha( static_cast< std::uint8_t >( 255.0f * std::min( 1.0f, open_t * 1.6f ) ) ), xdraw::corner_radius{ k_pill_h * 0.5f } );
		}

		const auto interactive = !c.overlay_blocking( ) || this->m_search_open;
		const auto pill_hovered = interactive && input.in_rect( pill );
		const auto hover_anim = xui::anim::lerp( xui::fnv1a( "menu_search_pill_hover" ), pill_hovered ? 1.0f : 0.0f, 14.0f );

		if ( pill_hovered && input.mouse_clicked && !this->m_search_open )
		{
			this->open_search( );
		}

		// fechada: so a lupa (fundo de vidro aparece no hover, como as abas);
		// aberta: campo de vidro claro com a borda rainbow
		const auto pill_bg = std::max( hover_anim * ( 1.0f - open_t ), open_t * 0.6f );
		if ( pill_bg > 0.01f )
		{
			dl.rect_filled( pill.x, pill.y, pill.w, pill.h,
				tokens::col_text.alpha( static_cast< std::uint8_t >( 24.0f * pill_bg ) ), xdraw::corner_radius{ k_pill_h * 0.5f } );
		}
		if ( open_t > 0.02f )
		{
			xui::search::draw_rainbow_outline( dl, pill, k_pill_h * 0.5f, 0.85f * open_t, 1.2f );
		}

		const auto icon_col = xui::lerp( tokens::col_text_dim, tokens::col_text, std::max( hover_anim, open_t ) );
		const auto& icon = this->m_textures.search;
		constexpr auto icon_size{ 14.0f };
		const auto icon_x = std::floor( pill.x + ( k_pill_closed_w - icon_size ) * 0.5f );
		const auto icon_y = std::floor( pill.y + ( pill.h - icon_size ) * 0.5f );
		if ( icon.resource )
		{
			dl.image( icon_x, icon_y, icon_size, icon_size, icon.resource.Get( ), icon_col );
		}
		else
		{
			dl.circle( icon_x + 6.0f, icon_y + 6.0f, 4.5f, icon_col, 1.3f );
			dl.line( icon_x + 9.5f, icon_y + 9.5f, icon_x + 13.0f, icon_y + 13.0f, icon_col, 1.3f );
		}

		if ( !this->m_search_open )
		{
			this->m_search_dropdown = {};
			return;
		}

		c.active_text_input = k_field_id;

		// ------------------------------------------------ teclado
		auto close_now{ false };
		auto commit_now{ false };
		auto step{ 0 };

		for ( const auto ch : input.chars( ) )
		{
			if ( ch >= 32 && ch < 127 && this->m_search_query.size( ) < 48 )
			{
				this->m_search_query.push_back( static_cast< char >( ch ) );
				this->m_search_caret_timer = 0.0f;
			}
		}

		for ( const auto vk : input.key_presses( ) )
		{
			switch ( vk )
			{
			case VK_ESCAPE: close_now = true; break;
			case VK_RETURN: commit_now = true; break;
			case VK_DOWN: case VK_TAB: step = input.shift_held( ) && vk == VK_TAB ? -1 : 1; break;
			case VK_UP: step = -1; break;
			case VK_BACK:
				this->m_search_backspace_timer = 0.0f;
				if ( input.ctrl_held( ) )
				{
					// ctrl+backspace apaga a palavra inteira
					while ( !this->m_search_query.empty( ) && this->m_search_query.back( ) == ' ' ) this->m_search_query.pop_back( );
					while ( !this->m_search_query.empty( ) && this->m_search_query.back( ) != ' ' ) this->m_search_query.pop_back( );
				}
				else if ( !this->m_search_query.empty( ) )
				{
					this->m_search_query.pop_back( );
				}
				this->m_search_caret_timer = 0.0f;
				break;
			default: break;
			}
		}

		// auto-repeat do backspace segurado (o wndproc so entrega a 1a pressao)
		if ( input.key_down( VK_BACK ) )
		{
			this->m_search_backspace_timer += dt;
			if ( this->m_search_backspace_timer > 0.42f && !this->m_search_query.empty( ) )
			{
				this->m_search_query.pop_back( );
				this->m_search_backspace_timer = 0.42f - 0.035f;
			}
		}

		if ( close_now )
		{
			this->close_search( false );
			this->m_search_dropdown = {};
			return;
		}

		this->update_search_results( );

		const auto count = static_cast< int >( this->m_search_visible_indices.size( ) );
		if ( step != 0 && count > 0 )
		{
			this->m_search_selected = ( std::max( this->m_search_selected, 0 ) + step + count ) % count;
			this->navigate_search_result( static_cast< std::size_t >( this->m_search_selected ), false );
		}

		if ( commit_now )
		{
			if ( this->m_search_selected >= 0 )
			{
				this->navigate_search_result( static_cast< std::size_t >( this->m_search_selected ), true );
			}
			else
			{
				this->close_search( true );
			}
			this->m_search_dropdown = {};
			return;
		}

		// o alvo continua contornado enquanto a busca estiver aberta
		xui::search::hold_focus( 0.8f );

		// ------------------------------------------------ texto do campo
		{
			const auto text_x = pill.x + k_pill_closed_w - 2.0f;
			const auto text_w = pill.right( ) - 10.0f - text_x;
			const auto counter = count > 0
				? std::to_string( std::max( this->m_search_selected, 0 ) + 1 ) + "/" + std::to_string( count )
				: std::string{};
			const auto counter_w = counter.empty( ) ? 0.0f : xdraw::measure_text( counter ).first + 8.0f;
			const auto field_w = std::max( 10.0f, text_w - counter_w );

			dl.push_clip( text_x, pill.y, field_w, pill.h );

			const auto [qw, qh] = xdraw::measure_text( this->m_search_query.empty( ) ? std::string_view{ "Ag" } : std::string_view{ this->m_search_query } );
			const auto ty = std::floor( pill.y + ( pill.h - qh ) * 0.5f );
			const auto shift = std::max( 0.0f, qw + 4.0f - field_w );

			if ( this->m_search_query.empty( ) )
			{
				dl.text( text_x, ty, "search functions...", tokens::col_text_dim.alpha( static_cast< std::uint8_t >( 150 * open_t ) ) );
			}
			else
			{
				dl.text( text_x - shift, ty, this->m_search_query, tokens::col_text );
			}

			this->m_search_caret_timer += dt;
			if ( std::fmod( this->m_search_caret_timer, 1.0f ) < 0.55f && open_t > 0.6f )
			{
				const auto cx = std::floor( text_x - shift + ( this->m_search_query.empty( ) ? 0.0f : qw ) + 1.0f );
				dl.rect_filled( cx, pill.y + 6.0f, 1.0f, pill.h - 12.0f, tokens::col_text );
			}

			dl.pop_clip( );

			if ( !counter.empty( ) )
			{
				const auto [cw, ch] = xdraw::measure_text( counter );
				dl.text( std::floor( pill.right( ) - 10.0f - cw ), std::floor( pill.y + ( pill.h - ch ) * 0.5f ), counter, tokens::col_text_dim );
			}
		}

		// ------------------------------------------------ dropdown de resultados
		auto& top = xdraw::get( xdraw::layer::top );
		const auto has_query = !this->m_search_query.empty( );
		const auto rows = has_query ? std::max( count, 1 ) : 1;
		const auto dd_w = std::max( pill.w, 400.0f );
		const auto dd_h = has_query && count > 0 ? rows * k_row_h + 8.0f : 44.0f;
		// abaixo da ilha (a pilula fica 10px acima da borda de baixo dela)
		const auto dd = xui::rect{ std::floor( std::max( this->m_x + 8.0f, pill.right( ) - dd_w ) ), pill.bottom( ) + 16.0f, dd_w, dd_h };
		this->m_search_dropdown = dd;

		// clique fora do campo e da lista fecha, mas deixa o contorno no alvo
		if ( input.mouse_clicked && !pill.contains( input.mouse_x, input.mouse_y ) && !dd.contains( input.mouse_x, input.mouse_y ) )
		{
			this->close_search( true );
			this->m_search_dropdown = {};
			return;
		}

		const auto reveal = std::clamp( ( this->m_search_anim - 0.35f ) / 0.65f, 0.0f, 1.0f );
		const auto a = [ reveal ]( std::uint8_t base ) { return static_cast< std::uint8_t >( base * reveal ); };

		top.rect_filled( dd.x + 2.0f, dd.y + 4.0f, dd.w, dd.h, xdraw::color{ 0, 0, 0, a( 90 ) }, xdraw::corner_radius{ 9.0f } );
		top.rect_filled( dd.x, dd.y, dd.w, dd.h, tokens::col_elevated.alpha( a( 250 ) ), xdraw::corner_radius{ 9.0f } );
		amphs_box_bg( top, xui::fnv1a( "menu_search_dropdown_bg" ), dd.x + 4.0f, dd.y + 4.0f, dd.w - 8.0f, dd.h - 8.0f, 0.55f * reveal );
		top.rect( dd.x, dd.y, dd.w, dd.h, tokens::col_text_dim.alpha( a( 60 ) ), xdraw::corner_radius{ 9.0f }, 1.0f );

		if ( !has_query || count == 0 )
		{
			const auto* msg = !this->m_search_crawled ? "indexing..."
				: has_query ? "no function matches that" : "type to jump to any function  -  up/down  -  enter";
			const auto [mw, mh] = xdraw::measure_text( msg );
			top.text( std::floor( dd.x + 14.0f ), std::floor( dd.y + ( dd.h - mh ) * 0.5f ), msg, tokens::col_text_dim.alpha( a( 200 ) ) );
			this->m_search_hovered = -1;
			return;
		}

		const auto first_token = [ & ]( ) -> std::string
			{
				const auto q = lower( this->m_search_query );
				const auto s = q.find_first_not_of( ' ' );
				if ( s == std::string::npos ) return {};
				const auto e = q.find( ' ', s );
				return q.substr( s, e == std::string::npos ? std::string::npos : e - s );
			}( );

		this->m_search_hovered = -1;
		top.push_clip( dd.x, dd.y, dd.w, dd.h );

		for ( int i = 0; i < count; ++i )
		{
			const auto& e = this->m_search_entries[ this->m_search_visible_indices[ static_cast< std::size_t >( i ) ] ];
			const auto row = xui::rect{ dd.x + 4.0f, dd.y + 4.0f + i * k_row_h, dd.w - 8.0f, k_row_h };
			const auto hovered = input.in_rect( row );
			if ( hovered )
			{
				this->m_search_hovered = i;
			}

			const auto selected = i == this->m_search_selected;
			const auto sel_anim = xui::anim::lerp( xui::fnv1a( "menu_search_row_sel" ) + static_cast< std::uintptr_t >( i ), selected ? 1.0f : 0.0f, 18.0f );
			const auto hov_anim = xui::anim::lerp( xui::fnv1a( "menu_search_row_hov" ) + static_cast< std::uintptr_t >( i ), hovered ? 1.0f : 0.0f, 16.0f );

			if ( sel_anim > 0.01f || hov_anim > 0.01f )
			{
				const auto bg_a = static_cast< std::uint8_t >( ( 46.0f * sel_anim + 20.0f * hov_anim ) * reveal );
				top.rect_filled( row.x, row.y + 1.0f, row.w, row.h - 2.0f, tokens::col_accent.alpha( bg_a ), xdraw::corner_radius{ 6.0f } );
			}
			if ( sel_anim > 0.01f )
			{
				// marcador do selecionado: o mesmo rainbow do contorno, em miniatura
				xui::search::draw_rainbow_outline( top, xui::rect{ row.x + 1.0f, row.y + 2.0f, row.w - 2.0f, row.h - 4.0f }, 6.0f, 0.55f * sel_anim * reveal, 1.0f );
			}

			// nome com o trecho digitado destacado
			const auto name_y = std::floor( row.y + 5.0f );
			const auto name_x = std::floor( row.x + 10.0f );
			const auto pos = first_token.empty( ) ? std::string::npos : e.label_lower.find( first_token );
			if ( pos != std::string::npos )
			{
				const auto pre = std::string_view{ e.label }.substr( 0, pos );
				const auto mid = std::string_view{ e.label }.substr( pos, first_token.size( ) );
				const auto post = std::string_view{ e.label }.substr( pos + first_token.size( ) );
				auto x = name_x;
				top.text( x, name_y, pre, tokens::col_text.alpha( a( 235 ) ) );
				x += xdraw::measure_text( pre ).first;
				const auto hl = xui::hsv_to_rgb( std::fmod( static_cast< float >( i ) * 47.0f + 200.0f, 360.0f ), 0.45f, 1.0f, reveal );
				top.text( x, name_y, mid, hl );
				x += xdraw::measure_text( mid ).first;
				top.text( x, name_y, post, tokens::col_text.alpha( a( 235 ) ) );
			}
			else
			{
				top.text( name_x, name_y, e.label, tokens::col_text.alpha( a( 235 ) ) );
			}

			// caminho: aba > subaba > card > dono do popup
			const auto kind = kind_name( e.kind );
			const auto [kw, kh] = xdraw::measure_text( kind );
			const auto path_w = row.w - 30.0f - kw - 16.0f;
			top.push_clip( name_x, row.y, path_w, row.h );
			top.text( name_x, std::floor( row.y + 20.0f ), e.path, tokens::col_text_dim.alpha( a( 200 ) ) );
			top.pop_clip( );

			const auto tag = xui::rect{ std::floor( row.right( ) - kw - 22.0f ), std::floor( row.y + ( row.h - 18.0f ) * 0.5f ), kw + 14.0f, 18.0f };
			top.rect_filled( tag.x, tag.y, tag.w, tag.h, tokens::col_text.alpha( a( 14 ) ), xdraw::corner_radius{ 9.0f } );
			top.text( tag.x + 7.0f, std::floor( tag.y + ( tag.h - kh ) * 0.5f ), kind, tokens::col_text_dim.alpha( a( 220 ) ) );

			if ( hovered && input.mouse_clicked )
			{
				this->m_search_selected = i;
				this->navigate_search_result( static_cast< std::size_t >( i ), true );
				break;
			}
		}

		top.pop_clip( );

		if ( !this->m_search_open )
		{
			this->m_search_dropdown = {};
		}
	}

} // namespace rendering
