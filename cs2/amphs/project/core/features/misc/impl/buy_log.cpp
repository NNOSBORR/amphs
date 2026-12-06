#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::misc {

	namespace {

		constexpr auto k_life{ 3.0f };         // s sem compra nova ate a linha comecar a sair
		constexpr auto k_in{ 0.35f };          // entrada: desliza da esquerda + fade
		constexpr auto k_out{ 0.35f };         // saida: desliza pra esquerda + fade
		constexpr auto k_pop{ 0.32f };         // icone novo: escala com overshoot
		constexpr auto k_flash{ 0.9f };        // icone novo: tint verde "dinheiro" voltando pro branco
		constexpr auto k_slide{ 22.0f };
		constexpr std::size_t k_max_lines{ 10 };
		constexpr std::size_t k_max_items{ 14 };

		[[nodiscard]] cstypes::event_hash event_key( const char* name )
		{
			return cstypes::make_event_hash( name );
		}

		// IGameEvent::GetString = vfunc 10 (0 dtor, 1 GetName ... 7 GetInt,
		// 9 GetFloat, 10 GetString, 16 GetPlayerController). O pattern
		// game_event_get_string do projeto nao e isso (e um setter de alpha).
		[[nodiscard]] std::string event_string( std::uintptr_t event, const char* key )
		{
			const auto k = event_key( key );
			const auto str = memory::call_vfunc<const char*>( event, 10, &k, "" );
			char buffer[ 64 ]{};
			if ( !str || !memory::safe_string( str, buffer, sizeof( buffer ) ) )
			{
				return {};
			}
			return buffer;
		}

		[[nodiscard]] int controller_team( std::uintptr_t controller )
		{
			return controller ? memory::safe_read<int>( controller + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 ) : 0;
		}

		[[nodiscard]] std::string controller_name( std::uintptr_t controller )
		{
			char buffer[ 128 ]{};
			if ( controller && memory::safe_string( reinterpret_cast< const char* >( controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
			{
				return buffer;
			}
			return {};
		}

		// "weapon_ak47" -> "ak47", "item_assaultsuit" -> "assaultsuit": nome do
		// svg em icons/equipment (o mesmo que o systems::g_icons carrega).
		[[nodiscard]] std::string icon_name( std::string item )
		{
			for ( const std::string_view prefix : { "weapon_", "item_" } )
			{
				if ( item.starts_with( prefix ) )
				{
					item.erase( 0, prefix.size( ) );
					break;
				}
			}
			if ( item == "heavyassaultsuit" ) return "heavy_armor";
			if ( item == "cutters" ) return "defuser";
			if ( item == "knife_t" || item == "knife_ct" ) return "knife";
			return item;
		}

		[[nodiscard]] float secs( std::chrono::steady_clock::duration d )
		{
			return std::chrono::duration<float>( d ).count( );
		}

		[[nodiscard]] float ease_out_cubic( float t )
		{
			t = 1.0f - std::clamp( t, 0.0f, 1.0f );
			return 1.0f - t * t * t;
		}

		[[nodiscard]] float ease_in_cubic( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			return t * t * t;
		}

		[[nodiscard]] float ease_out_back( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f ) - 1.0f;
			constexpr auto c1{ 1.70158f };
			constexpr auto c3{ c1 + 1.0f };
			return 1.0f + c3 * t * t * t + c1 * t * t;
		}

		[[nodiscard]] xdraw::color lerp( xdraw::color a, xdraw::color b, float t )
		{
			const auto l = [ t ]( std::uint8_t x, std::uint8_t y ) { return static_cast< std::uint8_t >( x + ( y - x ) * t ); };
			return { l( a.r, b.r ), l( a.g, b.g ), l( a.b, b.b ), l( a.a, b.a ) };
		}

	} // namespace

	void buy_log::on_item_purchase( std::uintptr_t event )
	{
		if ( !event || !settings::g_misc.m_buy_log.enabled.value )
		{
			return;
		}

		const auto userid = event_key( "userid" );
		const auto fn = PATTERN( patterns::game_event_get_controller );
		const auto controller = fn ? memory::call<std::uintptr_t>( fn, event, &userid ) : 0;
		if ( !controller || !systems::g_entities.exists( controller ) )
		{
			return;
		}

		auto item = event_string( event, "weapon" );
		if ( item.empty( ) )
		{
			return;
		}
		item = icon_name( std::move( item ) );

		auto team = memory::call<int>( PATTERN( patterns::game_event_get_int ), event, xs( "team" ), 0 );
		if ( team != 2 && team != 3 )
		{
			team = controller_team( controller );
		}

		const auto local = systems::g_local.get( );
		if ( settings::g_misc.m_buy_log.enemies_only.value )
		{
			if ( controller == local.controller )
			{
				return;
			}
			if ( local.is_team_mode && team == controller_team( local.controller ) )
			{
				return;
			}
		}

		auto name = controller_name( controller );
		if ( name.empty( ) )
		{
			name = "someone";
		}

		logging::console::print( xs( "[buy log] {} bought {}\n" ), name, item );

		std::scoped_lock lock( this->m_mtx );
		const auto now = std::chrono::steady_clock::now( );

		auto it = std::ranges::find_if( this->m_lines, [ & ]( const line& l ) { return l.controller == controller; } );
		if ( it == this->m_lines.end( ) )
		{
			if ( this->m_lines.size( ) >= k_max_lines )
			{
				this->m_lines.erase( this->m_lines.begin( ) );
			}
			this->m_lines.push_back( { controller, {}, team, {}, now, now } );
			it = std::prev( this->m_lines.end( ) );
		}
		else if ( secs( now - it->last ) > k_life )
		{
			// comprou de novo enquanto a linha saia: entra de novo
			it->born = now;
		}

		it->name = std::move( name );
		it->team = team;
		it->last = now;
		if ( it->items.size( ) < k_max_items )
		{
			it->items.push_back( { std::move( item ), now } );
		}
	}

	void buy_log::on_round_start( )
	{
		this->reset( );
	}

	void buy_log::reset( )
	{
		std::scoped_lock lock( this->m_mtx );
		this->m_lines.clear( );
	}

	void buy_log::on_render( xdraw::draw_list& draw_list )
	{
		auto& cfg = settings::g_misc.m_buy_log;
		if ( !cfg.enabled.value )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto dt = std::clamp( this->m_last_frame.time_since_epoch( ).count( ) ? secs( now - this->m_last_frame ) : 0.0f, 0.0f, 0.1f );
		this->m_last_frame = now;

		constexpr auto icon_h{ 14.0f };
		constexpr auto icon_gap{ 4.0f };
		constexpr auto row_h{ 21.0f };
		constexpr auto pill_h{ 18.0f };
		constexpr auto pad_x{ 7.0f };
		constexpr auto bar_w{ 2.0f };
		constexpr auto word_gap{ 5.0f };

		const auto col_ct = xdraw::color{ 111, 156, 224, 255 };
		const auto col_t = xdraw::color{ 227, 168, 87, 255 };
		const auto col_text = xdraw::color{ 235, 235, 235, 255 };
		const auto col_money = xdraw::color{ 120, 230, 130, 255 };
		const auto col_bg = xdraw::color{ 10, 10, 12, 150 };
		const auto text_h = xdraw::measure_text( "A" ).second;
		const auto bought_w = xdraw::measure_text( "bought" ).first;

		struct icon_draw
		{
			ID3D11ShaderResourceView* tex{};
			float w{};
			std::string fallback{};
		};

		const auto measure = [ & ]( const line& l, std::vector<icon_draw>& out ) {
			auto w = xdraw::measure_text( l.name ).first + word_gap + bought_w + word_gap;
			for ( const auto& it : l.items )
			{
				icon_draw d{};
				if ( const auto ico = systems::g_icons.get( it.name, 0.5f ); ico && ico->texture && ico->height > 0 )
				{
					d.tex = ico->texture.Get( );
					d.w = std::floor( static_cast< float >( ico->width ) * ( icon_h / static_cast< float >( ico->height ) ) );
				}
				else
				{
					d.fallback = it.name;
					d.w = xdraw::measure_text( it.name ).first;
				}
				w += d.w + icon_gap;
				out.push_back( d );
			}
			return w - icon_gap + bar_w + pad_x * 2.0f;
		};

		// anima posicao/largura em cima das linhas persistentes; o render usa a copia
		std::vector<line> lines{};
		std::vector<std::vector<icon_draw>> icons{};
		std::vector<float> target_w{};
		{
			std::scoped_lock lock( this->m_mtx );
			std::erase_if( this->m_lines, [ & ]( const line& l ) { return secs( now - l.last ) > k_life + k_out; } );

			const auto k = 1.0f - std::exp( -dt * 14.0f );
			for ( std::size_t i = 0; i < this->m_lines.size( ); ++i )
			{
				auto& l = this->m_lines[ i ];
				icons.emplace_back( );
				const auto tw = measure( l, icons.back( ) );
				target_w.push_back( tw );

				const auto ty = row_h * static_cast< float >( i );
				l.y = l.y < 0.0f ? ty : l.y + ( ty - l.y ) * k;
				l.w = l.w <= 0.0f ? tw : l.w + ( tw - l.w ) * k;
			}
			lines = this->m_lines;
		}

		// exemplo so pra posicionar com o menu aberto
		const auto sample = lines.empty( );
		if ( sample )
		{
			if ( !rendering::g_menu.is_open( ) )
			{
				return;
			}
			line l{};
			l.name = "XxYyGg";
			l.team = 3;
			for ( const char* n : { "ak47", "m4a1_silencer", "assaultsuit" } )
			{
				l.items.push_back( { n, now } );
			}
			l.born = l.last = now;
			l.y = 0.0f;
			icons.emplace_back( );
			target_w.push_back( measure( l, icons.back( ) ) );
			l.w = target_w.back( );
			lines.push_back( std::move( l ) );
		}

		auto block_w{ 120.0f };
		for ( const auto w : target_w )
		{
			block_w = std::max( block_w, w );
		}
		const auto block_h = row_h * static_cast< float >( lines.size( ) ) - ( row_h - pill_h );
		const auto [screen_w, screen_h] = xdraw::viewport_size( );

		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_buy_log" ), block_w, block_h,
			10.0f, static_cast< float >( screen_h ) * 0.42f,
			cfg.pos_x.value, cfg.pos_y.value, x, y );

		if ( grabbable )
		{
			const auto& s = xui::ctx( ).style;
			draw_list.rect( x - 4.0f, y - 4.0f, block_w + 8.0f, block_h + 8.0f, s.accent, xdraw::corner_radius{ 5.0f } );
		}

		for ( std::size_t i = 0; i < lines.size( ); ++i )
		{
			const auto& l = lines[ i ];
			const auto t_in = sample ? 1.0f : ease_out_cubic( secs( now - l.born ) / k_in );
			const auto t_out = sample ? 0.0f : ease_in_cubic( ( secs( now - l.last ) - k_life ) / k_out );
			const auto alpha = t_in * ( 1.0f - t_out );
			if ( alpha <= 0.0f )
			{
				continue;
			}
			const auto a = [ & ]( xdraw::color c, float extra = 1.0f ) { c.a = static_cast< std::uint8_t >( c.a * alpha * extra ); return c; };
			const auto team_col = l.team == 3 ? col_ct : l.team == 2 ? col_t : col_text;

			// entra deslizando da esquerda, sai deslizando pra esquerda
			const auto rx = std::floor( x - k_slide * ( 1.0f - t_in ) - k_slide * t_out );
			const auto ry = std::floor( y + l.y );
			const auto pw = std::floor( l.w );

			// pilula de fundo + barrinha do time (cresce do meio na entrada)
			draw_list.rect_filled( rx, ry, pw, pill_h, a( col_bg ), xdraw::corner_radius{ 4.0f } );
			const auto bar_h = std::floor( pill_h * t_in );
			draw_list.rect_filled( rx, std::floor( ry + ( pill_h - bar_h ) * 0.5f ), bar_w, bar_h, a( team_col ), xdraw::corner_radius{ 1.0f } );

			// clip na pilula: icone novo "brota" enquanto a largura ainda anima
			draw_list.push_clip( rx, ry - 4.0f, pw, pill_h + 8.0f );

			const auto ty = std::floor( ry + ( pill_h - text_h ) * 0.5f );
			auto cx = rx + bar_w + pad_x;

			draw_list.text( cx, ty, l.name, a( team_col ), xdraw::text_style::shadowed );
			cx += xdraw::measure_text( l.name ).first + word_gap;
			draw_list.text( cx, ty, "bought", a( col_text, 0.7f ), xdraw::text_style::shadowed );
			cx += bought_w + word_gap;

			const auto iy = ry + ( pill_h - icon_h ) * 0.5f;
			for ( std::size_t j = 0; j < icons[ i ].size( ); ++j )
			{
				const auto& d = icons[ i ][ j ];
				const auto age = sample ? 10.0f : secs( now - l.items[ j ].added );
				const auto pop = ease_out_back( age / k_pop );
				const auto fade = std::clamp( age / ( k_pop * 0.6f ), 0.0f, 1.0f );
				const auto tint = lerp( col_money, col_text, std::clamp( age / k_flash, 0.0f, 1.0f ) );
				const auto rise = 4.0f * ( 1.0f - fade );

				if ( d.tex )
				{
					const auto w = d.w * pop;
					const auto h = icon_h * pop;
					if ( w > 0.5f && h > 0.5f )
					{
						const auto ox = cx + ( d.w - w ) * 0.5f;
						const auto oy = iy + ( icon_h - h ) * 0.5f - rise;
						draw_list.image( ox + 1.0f, oy + 1.0f, w, h, d.tex, a( xdraw::color{ 0, 0, 0, 200 }, fade ) );
						draw_list.image( ox, oy, w, h, d.tex, a( tint, fade ) );
					}
				}
				else
				{
					draw_list.text( cx, std::floor( ty - rise ), d.fallback, a( tint, fade ), xdraw::text_style::shadowed );
				}
				cx += d.w + icon_gap;
			}

			draw_list.pop_clip( );
		}

		rendering::hud_occupy( xui::fnv1a( "hud_buy_log" ), x, y, block_w, block_h );
	}

} // namespace features::misc
