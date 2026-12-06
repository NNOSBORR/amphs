#include <pch/pch.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/misc/economy.hpp>

// Desenho do painel de economia. Compilado na DLL (GLOB) e no AmphsPreview
// (lista explicita no CMakeLists): no preview nao existe coleta nem icones do
// VPK, entao ele desenha o exemplo abaixo com o nome da arma em texto.
// Estilo = widgets do HUD (amphs-hud-voice): vidro raio 8 + capsula + minusculas
// com a palavra que importa na cor de destaque; sem filete, semaforo nem CAIXA ALTA.

namespace features::misc::economy {

	buy_class classify( const std::vector<int>& power, int side, int full_threshold, int eco_threshold )
	{
		if ( power.empty( ) )
		{
			return buy_class::eco;
		}

		// T compra o rifle mais barato (ak 2700 x m4 2900/3100): limiar 500 menor
		const auto full = std::max( side == 2 ? full_threshold - 500 : full_threshold, 0 );
		const auto n = static_cast< int >( power.size( ) );
		const auto avg = std::accumulate( power.begin( ), power.end( ), 0 ) / n;
		const auto can_full = static_cast< int >( std::ranges::count_if( power, [ full ]( int p ) { return p >= full; } ) );

		if ( can_full == n || ( avg >= full && can_full * 4 >= n * 3 ) )
		{
			return buy_class::full;
		}
		if ( can_full * 2 >= n )
		{
			return buy_class::half;
		}
		if ( avg < eco_threshold )
		{
			return buy_class::eco;
		}
		return buy_class::force;
	}

	const char* class_name( buy_class c )
	{
		switch ( c )
		{
		case buy_class::eco: return "eco";
		case buy_class::force: return "force";
		case buy_class::half: return "half buy";
		case buy_class::full: return "full buy";
		case buy_class::pistol: return "pistol";
		}
		return "?";
	}

	namespace {

		// "$16,000"
		[[nodiscard]] std::string money_text( int v )
		{
			const auto neg = v < 0;
			auto digits = std::to_string( neg ? -v : v );
			for ( auto i = static_cast< int >( digits.size( ) ) - 3; i > 0; i -= 3 )
			{
				digits.insert( static_cast< std::size_t >( i ), "," );
			}
			return ( neg ? "-$" : "$" ) + digits;
		}

		// Corte por largura sem partir caractere UTF-8 no meio (o xui::truncate
		// corta em byte e devolve string_view: ver xui-truncate-string-view).
		// O resultado e uma string propria, guardada num cache por nome.
		[[nodiscard]] const std::string& fit_name( const std::string& name, float max_w )
		{
			static std::unordered_map<std::string, std::string> s_cache{};
			if ( s_cache.size( ) > 96 )
			{
				s_cache.clear( );
			}

			if ( const auto it = s_cache.find( name ); it != s_cache.end( ) )
			{
				return it->second;
			}

			std::string fitted = name;
			if ( xdraw::measure_text( name ).first > max_w )
			{
				const auto ell_w = xdraw::measure_text( "..." ).first;
				auto n = name.size( );
				while ( n > 0 )
				{
					--n;
					while ( n > 0 && ( static_cast< unsigned char >( name[ n ] ) & 0xC0 ) == 0x80 )
					{
						--n;
					}
					if ( xdraw::measure_text( std::string_view{ name }.substr( 0, n ) ).first + ell_w <= max_w )
					{
						break;
					}
				}
				fitted = name.substr( 0, n ) + "...";
			}

			return s_cache.emplace( name, std::move( fitted ) ).first->second;
		}

		// Exemplo pra posicionar com o menu aberto fora de partida e pro preview.
		[[nodiscard]] snapshot make_sample( )
		{
			snapshot s{};
			s.valid = true;
			s.sample = true;
			s.stage = phase::live;
			s.round = 7;

			const auto& cfg = settings::g_misc.m_economy;
			const auto build = [ & ]( team& t, int side, int losses, std::initializer_list<std::tuple<const char*, int, const char*, int, bool, int>> rows )
				{
					t.side = side;
					t.loss_counter = losses;
					t.loss_bonus = 1400 + 500 * std::clamp( losses, 0, 4 );
					std::vector<int> now_p{}, win_p{}, lose_p{};
					for ( const auto& [name, money, weapon, type, alive, equip] : rows )
					{
						player p{};
						p.name = name;
						p.money = money;
						p.weapon = alive ? weapon : "";
						p.weapon_type = alive ? type : -1;
						p.alive = alive;
						p.equipment = alive ? equip : 0;
						p.next_win = std::min( money + 3250, 16000 );
						p.next_lose = std::min( money + t.loss_bonus, 16000 );
						t.total += money;
						now_p.push_back( money + p.equipment );
						win_p.push_back( p.next_win + p.equipment );
						lose_p.push_back( p.next_lose + p.equipment );
						t.players.push_back( std::move( p ) );
					}
					const auto n = static_cast< int >( t.players.size( ) );
					t.average = t.total / n;
					t.power_now = std::accumulate( now_p.begin( ), now_p.end( ), 0 ) / n;
					t.power_win = std::accumulate( win_p.begin( ), win_p.end( ), 0 ) / n;
					t.power_lose = std::accumulate( lose_p.begin( ), lose_p.end( ), 0 ) / n;
					t.now = classify( now_p, side, cfg.full_buy.value, cfg.eco_below.value );
					t.win = classify( win_p, side, cfg.full_buy.value, cfg.eco_below.value );
					t.lose = classify( lose_p, side, cfg.full_buy.value, cfg.eco_below.value );
					std::ranges::sort( t.players, [ ]( const player& a, const player& b ) { return a.money > b.money; } );
				};

			build( s.enemy, 2, 2, {
				{ "csgoroll", 2150, "galilar", 3, true, 2450 },
				{ "recoil master", 1400, "ak47", 3, true, 3700 },
				{ "yeezee", 950, "mac10", 2, false, 0 },
				{ "kuro_no_tsubasa", 700, "glock", 1, false, 0 },
				{ "dust2enjoyer", 300, "deagle", 1, true, 1350 },
			} );

			build( s.ally, 3, 0, {
				{ "you", 5250, "m4a1_silencer", 3, true, 4050 },
				{ "notabot", 4800, "famas", 3, true, 3250 },
				{ "lurker", 3900, "ssg08", 5, false, 0 },
				{ "entry", 2600, "mp9", 2, true, 2300 },
				{ "igl", 1950, "usp_silencer", 1, true, 200 },
			} );
			for ( auto& p : s.ally.players )
			{
				p.local = p.name == "you";
			}

			return s;
		}

		struct span
		{
			std::string_view text{};
			xdraw::color col{};
		};

		float draw_spans( xdraw::draw_list& dl, float x, float y, std::initializer_list<span> spans )
		{
			auto cx = x;
			for ( const auto& sp : spans )
			{
				dl.text( cx, y, sp.text, sp.col );
				cx += xdraw::measure_text( sp.text ).first;
			}
			return cx - x;
		}

		// fade do painel inteiro (some/volta quando "only buy time" corta)
		float g_alpha{};
		snapshot g_last{};

	} // namespace

	void on_render( xdraw::draw_list& draw_list )
	{
		auto& cfg = settings::g_misc.m_economy;
		const auto menu_open = rendering::g_menu.is_open( );

#ifdef AMPHS_PREVIEW
		// so com o checkbox ou com AMPHS_PREVIEW_ECONOMY=1 (2 = com aliados), pra
		// screenshot do layout sem clicar no preview
		static const auto s_forced = [ ]( ) { char b[ 8 ]{}; return GetEnvironmentVariableA( "AMPHS_PREVIEW_ECONOMY", b, sizeof( b ) ) > 0 ? b[ 0 ] - '0' : 0; }( );
		const auto force_allies = s_forced == 2;
		auto show = cfg.enabled.value || s_forced > 0;
		if ( show )
		{
			g_last = make_sample( );
		}
#else
		constexpr auto force_allies{ false };
		auto show = cfg.enabled.value;
		if ( show )
		{
			auto data = gather( );
			if ( !data.valid )
			{
				// fora de partida / warmup: so o exemplo, e so com o menu aberto
				show = menu_open;
				if ( show )
				{
					data = make_sample( );
				}
			}
			else if ( cfg.only_buy_time.value && !data.buy_time && !menu_open )
			{
				show = false;
			}

			if ( show )
			{
				g_last = std::move( data );
			}
		}
#endif

		const auto dt = std::clamp( xdraw::delta_time( ), 0.0f, 0.1f );
		g_alpha = std::clamp( g_alpha + ( show ? dt : -dt ) / 0.2f, 0.0f, 1.0f );
		if ( g_alpha <= 0.0f || !g_last.valid )
		{
			return;
		}

		const auto& data = g_last;
		const auto& s = xui::ctx( ).style;
		const auto alpha = g_alpha;
		const auto fade = [ alpha ]( xdraw::color c, float extra = 1.0f ) { c.a = static_cast< std::uint8_t >( static_cast< float >( c.a ) * alpha * extra ); return c; };

		const auto accent = fade( cfg.custom_color.value ? cfg.color.value : s.accent );
		const auto text = fade( s.text );
		const auto dim = fade( s.text_dim );

		constexpr auto pad{ 9.0f };
		constexpr auto r{ 8.0f };
		constexpr auto header_h{ 24.0f };
		constexpr auto line_h{ 17.0f };
		constexpr auto row_h{ 16.0f };
		constexpr auto section_gap{ 8.0f };
		constexpr auto list_gap{ 4.0f };
		constexpr auto cap_w{ 12.0f };
		constexpr auto cap_h{ 7.0f };
		constexpr auto cap_gap{ 5.0f };
		constexpr auto name_w{ 104.0f };
		constexpr auto icon_h{ 11.0f };
		constexpr auto icon_col_w{ 38.0f };
		constexpr auto col_gap{ 10.0f };
		constexpr auto text_nudge{ 0.5f };

		const auto money_w = xdraw::measure_text( "$16,000" ).first;
		const auto text_h = xdraw::measure_text( "A" ).second;
		const auto show_list = !cfg.hide_players.value;

		std::vector<const team*> sections{ &data.enemy };
		if ( ( cfg.show_allies.value || force_allies ) && !data.ally.players.empty( ) )
		{
			sections.push_back( &data.ally );
		}

		const auto scenario_split = [ & ]( const team& t ) { return data.stage == phase::live && !data.next_reset && t.win != t.lose; };

		// altura: cabecalho + total + previsao (1 ou 2 linhas) + loss bonus + lista
		const auto section_h = [ & ]( const team& t )
			{
				auto h = header_h + line_h * ( scenario_split( t ) ? 4.0f : 3.0f );
				if ( show_list && !t.players.empty( ) )
				{
					h += list_gap + row_h * static_cast< float >( t.players.size( ) );
				}
				return h;
			};

		const auto w = std::floor( pad + name_w + col_gap + money_w + col_gap + icon_col_w + pad );
		auto h{ 0.0f };
		for ( const auto* t : sections )
		{
			h += section_h( *t );
		}
		h += section_gap * static_cast< float >( sections.size( ) - 1 ) + pad * 0.5f;
		h = std::floor( h );

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_economy" ), w, h,
			static_cast< float >( screen_w ) - w - 10.0f, static_cast< float >( screen_h ) * 0.62f,
			cfg.pos_x.value, cfg.pos_y.value, x, y );
		// com aliados o painel fica alto: nunca deixar a base sair da tela
		x = std::floor( x );
		y = std::floor( std::clamp( y, 0.0f, std::max( 0.0f, static_cast< float >( screen_h ) - h - 4.0f ) ) );

		auto glass = s.window_bg;
		glass.a = static_cast< std::uint8_t >( static_cast< float >( glass.a ) * 0.7f * alpha );

		draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ r }, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * alpha ) } );
		draw_list.rect_filled( x, y, w, h, glass, xdraw::corner_radius{ r } );
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_economy_bg" ), x, y, w, h, alpha );
		draw_list.rect( x, y, w, h, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 22.0f * alpha ) }, xdraw::corner_radius{ r } );

		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, accent, xdraw::corner_radius{ r + 2.0f } );
		}

		const auto right = x + w - pad;
		const auto text_y = [ & ]( float top, float lh ) { return std::floor( top + ( lh - text_h ) * 0.5f + text_nudge ); };
		const auto right_text = [ & ]( float top, float lh, std::string_view str, xdraw::color col )
			{
				draw_list.text( right - xdraw::measure_text( str ).first, text_y( top, lh ), str, col );
			};

		auto cy = y;
		for ( std::size_t si = 0; si < sections.size( ); ++si )
		{
			const auto& t = *sections[ si ];
			const auto is_enemy = &t == &data.enemy;

			if ( si > 0 )
			{
				cy += section_gap;
			}

			// ── cabecalho: capsula + "enemy economy" ─────────────────────────
			{
				rendering::draw_capsule_icon( draw_list, std::floor( x + pad ), std::floor( cy + ( header_h - cap_h ) * 0.5f ), cap_w, cap_h, accent );
				draw_spans( draw_list, x + pad + cap_w + cap_gap, text_y( cy, header_h ), {
					{ is_enemy ? "enemy" : "ally", accent },
					{ " economy", dim },
				} );
				right_text( cy, header_h, t.side == 2 ? "t" : "ct", dim );
				cy += header_h;
			}

			// ── total + media ────────────────────────────────────────────────
			{
				const auto total = money_text( t.total );
				const auto avg = money_text( t.average );
				draw_spans( draw_list, x + pad, text_y( cy, line_h ), {
					{ total, text }, { " total  ", dim }, { avg, text }, { " avg", dim },
				} );
				cy += line_h;
			}

			// ── previsao ─────────────────────────────────────────────────────
			{
				const auto headline = [ & ]( std::string_view label, buy_class c, int power )
					{
						draw_spans( draw_list, x + pad, text_y( cy, line_h ), {
							{ label, dim }, { " · ", dim }, { class_name( c ), accent },
						} );
						const auto p = money_text( power );
						right_text( cy, line_h, p, dim );
						cy += line_h;
					};

				if ( data.stage == phase::buy )
				{
					headline( "now", t.now, t.power_now );
				}
				else if ( scenario_split( t ) )
				{
					headline( "if won", t.win, t.power_win );
					headline( "if lost", t.lose, t.power_lose );
				}
				else
				{
					// "over" ou os dois cenarios dao no mesmo: uma linha so
					headline( "next", t.lose, t.power_lose );
				}
			}

			// ── loss bonus + rodada ──────────────────────────────────────────
			{
				const auto bonus = money_text( t.loss_bonus );
				draw_spans( draw_list, x + pad, text_y( cy, line_h ), {
					{ "loss bonus ", dim }, { bonus, text },
				} );
				char round_buf[ 16 ]{};
				std::snprintf( round_buf, sizeof( round_buf ), "r%d", std::max( data.round, 1 ) );
				right_text( cy, line_h, round_buf, dim );
				cy += line_h;
			}

			// ── lista por jogador ────────────────────────────────────────────
			if ( show_list && !t.players.empty( ) )
			{
				cy += list_gap;

				const auto money_r = x + pad + name_w + col_gap + money_w;
				const auto icon_x = right - icon_col_w;

				for ( const auto& p : t.players )
				{
					const auto row_alpha = p.alive ? 1.0f : 0.42f;
					const auto ty = text_y( cy, row_h );

					const auto& name = fit_name( p.name, name_w );
					draw_list.text( x + pad, ty, name, p.local ? fade( accent, row_alpha ) : fade( s.text, row_alpha ) );

					const auto money = money_text( p.money );
					draw_list.text( money_r - xdraw::measure_text( money ).first, ty, money, fade( s.text, row_alpha ) );

					if ( !p.weapon.empty( ) )
					{
						// primaria acesa, pistola apagada: quem sai com rifle "salva"
						const auto primary = p.weapon_type >= 2 && p.weapon_type <= 6;
						const auto icon_col = fade( primary ? s.text : s.text_dim, row_alpha );
						auto drawn{ false };
#ifndef AMPHS_PREVIEW
						if ( const auto ico = systems::g_icons.get( p.weapon, 0.5f ); ico && ico->texture && ico->height > 0 )
						{
							auto iw = std::floor( static_cast< float >( ico->width ) * ( icon_h / static_cast< float >( ico->height ) ) );
							auto ih = icon_h;
							if ( iw > icon_col_w )
							{
								ih = std::floor( ih * icon_col_w / iw );
								iw = icon_col_w;
							}
							draw_list.image( right - iw, std::floor( cy + ( row_h - ih ) * 0.5f ), iw, ih, ico->texture.Get( ), icon_col );
							drawn = true;
						}
#endif
						if ( !drawn )
						{
							const auto& label = fit_name( p.weapon, icon_col_w + col_gap );
							draw_list.text( right - xdraw::measure_text( label ).first, ty, label, icon_col );
						}
					}
					else if ( !p.alive )
					{
						const auto dead_w = xdraw::measure_text( "dead" ).first;
						draw_list.text( std::max( icon_x, right - dead_w ), ty, "dead", fade( s.text_dim, 0.6f ) );
					}

					cy += row_h;
				}
			}
		}

		rendering::hud_occupy( xui::fnv1a( "hud_economy" ), x, y, w, h );
	}

} // namespace features::misc::economy
