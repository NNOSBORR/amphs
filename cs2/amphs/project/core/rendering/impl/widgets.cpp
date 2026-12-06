#include <pch/pch.hpp>
#include <utilities/session/session.hpp>
#include <utilities/math/math.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

#include "../rendering.hpp"
#include <utilities/security/security.hpp>
#include <core/rendering/hud_fonts.hpp>

namespace rendering {

	namespace detail {

		// widgets::draw roda ANTES do xui::begin, entao mouse_clicked (borda) ja foi
		// limpo no fim do frame anterior. mouse_down e nivel e sobrevive, entao a
		// borda de clique e derivada dele. O latch e por FRAME, nao por elemento:
		// varios arrastaveis consultam a mesma borda no mesmo frame.
		bool g_hud_press_edge{};
		bool g_hud_prev_down{};

		void hud_tick_input( )
		{
			const auto& input = xui::ctx( ).input;
			const auto down = input.mouse_down;
			// clique em cima do menu e do menu, nao do widget escondido atras dele
			g_hud_press_edge = down && !g_hud_prev_down && !g_menu.covers( input.mouse_x, input.mouse_y );
			g_hud_prev_down = down;
		}

		[[nodiscard]] bool hud_press_edge( ) { return g_hud_press_edge; }

		// ---------------------------------------------------- layout do HUD
		// Cada widget do HUD tem uma area (bounds) e ela colide com as outras:
		// quem tem prioridade menor e empurrado para baixo/cima ate sair da
		// frente, com o espacamento padrao. Quando um widget cresce (keybinds,
		// hit log, spectators) os de perto andam juntos; quando encolhe, voltam
		// para a posicao salva. O que o usuario esta arrastando manda em todos.
		struct hud_entry
		{
			xui::rect ext{};             // area real relativa a posicao do widget
			bool has_ext{};
			xui::rect resolved{};        // area final (sem suavizacao) deste frame
			float shown_x{}, shown_y{};  // posicao desenhada
			float smooth_dy{};
			float base_y{};              // topo da posicao salva, antes de empurrar
			int priority{};
			bool dragging{};
			std::chrono::steady_clock::time_point seen{};
		};

		std::unordered_map<std::uintptr_t, hud_entry> g_hud_entries{};

		constexpr auto k_hud_gap{ 6.0f };

		[[nodiscard]] int hud_priority( std::uintptr_t id )
		{
			// menor = mais forte (nao se mexe por causa dos outros)
			static const std::pair<std::uintptr_t, int> k_order[ ]{
				{ xui::fnv1a( "hud_watermark" ), 0 },
				{ xui::fnv1a( "hud_bomb_timer" ), 1 },
				{ xui::fnv1a( "hud_music" ), 2 },
				{ xui::fnv1a( "hud_keybinds" ), 3 },
				{ xui::fnv1a( "hud_spectators" ), 4 },
				{ xui::fnv1a( "hud_hitlog" ), 5 },
				{ xui::fnv1a( "hud_edgebug_status" ), 6 },
				{ xui::fnv1a( "hud_team_damage" ), 7 },
				{ xui::fnv1a( "hud_buy_log" ), 8 },
				{ xui::fnv1a( "hud_votes" ), 9 },
			};
			for ( const auto& [key, p] : k_order )
			{
				if ( key == id ) return p;
			}
			return 10;
		}

		[[nodiscard]] bool hud_overlaps( const xui::rect& a, const xui::rect& b, float gap )
		{
			return a.x < b.right( ) + gap && a.right( ) + gap > b.x && a.y < b.bottom( ) + gap && a.bottom( ) + gap > b.y;
		}

	} // namespace detail

	void hud_resolve( std::uintptr_t id, float w, float h, bool dragging, float& x, float& y )
	{
		using namespace detail;

		const auto [vw, vh] = xdraw::viewport_size( );
		const auto screen_h = static_cast< float >( vh );
		const auto now = std::chrono::steady_clock::now( );

		auto& e = g_hud_entries[ id ];
		e.priority = hud_priority( id );
		e.seen = now;
		e.dragging = dragging;
		if ( !e.has_ext )
		{
			e.ext = xui::rect{ 0.0f, 0.0f, w, h };
		}

		const auto base = xui::rect{ x + e.ext.x, y + e.ext.y, e.ext.w, e.ext.h };
		auto r = base;
		e.base_y = base.y;

		if ( dragging )
		{
			// arrastando: posicao exata do mouse, sem suavizacao
			e.smooth_dy = 0.0f;
		}
		else
		{
			// Fluxo vertical: quem esta ACIMA (topo salvo menor) fica parado e empurra
			// quem esta abaixo; empate decide pela prioridade fixa. O arrastado manda
			// em todos. So conta widget vivo (desenhado nos ultimos 250 ms).
			const auto blocks = [ & ]( std::uintptr_t other_id, const hud_entry& o )
				{
					if ( other_id == id || now - o.seen > std::chrono::milliseconds( 250 ) ) return false;
					if ( o.dragging ) return true;
					if ( std::abs( o.base_y - e.base_y ) > 0.5f ) return o.base_y < e.base_y;
					return o.priority < e.priority;
				};

			for ( int iter = 0; iter < 12; ++iter )
			{
				const hud_entry* hit{};
				for ( const auto& [oid, o] : g_hud_entries )
				{
					if ( blocks( oid, o ) && hud_overlaps( r, o.resolved, k_hud_gap ) )
					{
						hit = &o;
						break;
					}
				}
				if ( !hit )
				{
					break;
				}

				const auto& o = hit->resolved;
				// empurra para baixo (o obstaculo esta acima); so contra o arrastado
				// decide pelo lado em que o widget ja esta. Sem espaco na tela, inverte.
				const auto below = !hit->dragging || r.center_y( ) >= o.center_y( );
				auto ny = below ? o.bottom( ) + k_hud_gap : o.y - k_hud_gap - r.h;
				if ( ny < 0.0f || ny + r.h > screen_h )
				{
					ny = below ? o.y - k_hud_gap - r.h : o.bottom( ) + k_hud_gap;
				}
				r.y = std::clamp( ny, 0.0f, std::max( 0.0f, screen_h - r.h ) );
			}

			const auto target_dy = r.y - base.y;
			const auto dt = xdraw::delta_time( );
			e.smooth_dy += ( target_dy - e.smooth_dy ) * ( 1.0f - std::exp( -dt * 14.0f ) );
			if ( std::abs( target_dy - e.smooth_dy ) < 0.3f )
			{
				e.smooth_dy = target_dy;
			}
		}

		e.resolved = r;
		y += e.smooth_dy;
		e.shown_x = x;
		e.shown_y = y;
	}

	void hud_snap( std::uintptr_t id, float w, float h, float& x, float& y )
	{
		using namespace detail;

		const auto [vw, vh] = xdraw::viewport_size( );
		const auto sw = static_cast< float >( vw );
		const auto sh = static_cast< float >( vh );
		if ( sw <= 0.0f || sh <= 0.0f )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto it = g_hud_entries.find( id );
		const auto ext = ( it != g_hud_entries.end( ) && it->second.has_ext ) ? it->second.ext : xui::rect{ 0.0f, 0.0f, w, h };
		const auto r = xui::rect{ x + ext.x, y + ext.y, ext.w, ext.h };

		constexpr auto k_snap{ 6.0f };
		constexpr auto k_edge{ 10.0f };

		// alvos: bordas com margem, centro da tela e bordas/centro dos outros widgets
		std::vector<float> xs{ k_edge, sw * 0.5f, sw - k_edge };
		std::vector<float> ys{ k_edge, sh * 0.5f, sh - k_edge };
		for ( const auto& [oid, o] : g_hud_entries )
		{
			if ( oid == id || now - o.seen > std::chrono::milliseconds( 250 ) )
			{
				continue;
			}
			xs.insert( xs.end( ), { o.resolved.x, o.resolved.center_x( ), o.resolved.right( ) } );
			ys.insert( ys.end( ), { o.resolved.y, o.resolved.center_y( ), o.resolved.bottom( ) } );
		}

		// melhor encaixe por eixo: qualquer um dos 3 pontos do widget (borda
		// inicial, centro, borda final) contra qualquer alvo
		const auto best = [ ]( const std::vector<float>& targets, float a, float mid, float b, float& delta, float& guide )
			{
				auto found{ false };
				auto best_d = k_snap + 1.0f;
				for ( const auto t : targets )
				{
					for ( const auto p : { a, mid, b } )
					{
						const auto d = t - p;
						if ( std::abs( d ) <= k_snap && std::abs( d ) < best_d )
						{
							best_d = std::abs( d );
							delta = d;
							guide = t;
							found = true;
						}
					}
				}
				return found;
			};

		auto dx{ 0.0f }, dy{ 0.0f }, gx{ 0.0f }, gy{ 0.0f };
		const auto snap_x = best( xs, r.x, r.center_x( ), r.right( ), dx, gx );
		const auto snap_y = best( ys, r.y, r.center_y( ), r.bottom( ), dy, gy );
		if ( snap_x ) x += dx;
		if ( snap_y ) y += dy;

		// guias estilo "mira": linha fina atravessando a tela pelo centro do
		// widget; quando encaixa, a linha do encaixe acende na cor de destaque
		auto& top = xdraw::get( xdraw::layer::top );
		const auto& st = xui::ctx( ).style;
		const auto cx = std::floor( r.center_x( ) + ( snap_x ? dx : 0.0f ) ) + 0.5f;
		const auto cy = std::floor( r.center_y( ) + ( snap_y ? dy : 0.0f ) ) + 0.5f;
		const auto faint = xdraw::color{ 255, 255, 255, 38 };

		// Uma linha por eixo: encaixado = so a linha forte no ponto do encaixe
		// (pode ser a borda, nao o centro); solto = so a fraca pelo centro.
		// Desenhar as duas deixava duas verticais paralelas e parecia bug.
		if ( snap_x )
		{
			top.line( std::floor( gx ) + 0.5f, 0.0f, std::floor( gx ) + 0.5f, sh, st.accent.alpha( 190 ), 1.0f );
		}
		else
		{
			top.line( cx, 0.0f, cx, sh, faint, 1.0f );
		}
		if ( snap_y )
		{
			top.line( 0.0f, std::floor( gy ) + 0.5f, sw, std::floor( gy ) + 0.5f, st.accent.alpha( 190 ), 1.0f );
		}
		else
		{
			top.line( 0.0f, cy, sw, cy, faint, 1.0f );
		}
	}

	void hud_occupy( std::uintptr_t id, float x, float y, float w, float h )
	{
		auto it = detail::g_hud_entries.find( id );
		if ( it == detail::g_hud_entries.end( ) || w <= 0.0f || h <= 0.0f )
		{
			return;
		}

		// guardado relativo a posicao desenhada: vale para o proximo frame
		auto& e = it->second;
		e.ext = xui::rect{ x - e.shown_x, y - e.shown_y, w, h };
		e.has_ext = true;
	}

	bool hud_drag( std::uintptr_t id, float w, float h, float fallback_x, float fallback_y, float& nx, float& ny, float& out_x, float& out_y )
	{
		const auto [vw, vh] = xdraw::viewport_size( );
		const auto screen_w = static_cast< float >( vw );
		const auto screen_h = static_cast< float >( vh );

		out_x = ( nx < 0.0f ) ? fallback_x : nx * screen_w;
		out_y = ( ny < 0.0f ) ? fallback_y : ny * screen_h;

		static std::uintptr_t s_active{};

		if ( !g_menu.is_open( ) || screen_w <= 0.0f || screen_h <= 0.0f )
		{
			hud_resolve( id, w, h, false, out_x, out_y );
			return false;
		}

		static float s_grab_x{};
		static float s_grab_y{};

		const auto& input = xui::ctx( ).input;
		const auto down = input.mouse_down;
		const auto pressed = detail::hud_press_edge( );

		// hover testa onde o widget ESTA desenhado (posicao salva + empurrao)
		auto shown_y = out_y;
		if ( const auto it = detail::g_hud_entries.find( id ); it != detail::g_hud_entries.end( ) && s_active != id )
		{
			shown_y += it->second.smooth_dy;
		}

		const auto hovered = input.mouse_x >= out_x && input.mouse_x <= out_x + w
			&& input.mouse_y >= shown_y && input.mouse_y <= shown_y + h;

		if ( !s_active && pressed && hovered && !xui::ctx( ).overlay_blocking( ) )
		{
			s_active = id;
			s_grab_x = input.mouse_x - out_x;
			s_grab_y = input.mouse_y - shown_y;
		}

		if ( s_active == id )
		{
			if ( !down )
			{
				s_active = 0;
			}
			else
			{
				out_x = std::clamp( input.mouse_x - s_grab_x, 0.0f, std::max( 0.0f, screen_w - w ) );
				out_y = std::clamp( input.mouse_y - s_grab_y, 0.0f, std::max( 0.0f, screen_h - h ) );
				hud_snap( id, w, h, out_x, out_y );
				out_x = std::clamp( out_x, 0.0f, std::max( 0.0f, screen_w - w ) );
				out_y = std::clamp( out_y, 0.0f, std::max( 0.0f, screen_h - h ) );

				nx = out_x / screen_w;
				ny = out_y / screen_h;
			}
		}

		// colisao com os outros widgets (depois do arrasto: quem e arrastado
		// fica onde o mouse esta e empurra os demais)
		hud_resolve( id, w, h, s_active == id, out_x, out_y );

		return hovered || s_active == id;
	}

	void draw_capsule_icon( xdraw::draw_list& dl, float x, float y, float w, float h, xdraw::color col, float thickness )
	{
		if ( w <= 1.0f || h <= 1.0f || col.a == 0 )
		{
			return;
		}

		const float rr = h * 0.5f;

		// metade esquerda "sólida": silhueta de cápsula de verdade em vez de anel + risco
		auto fill = col;
		fill.a = static_cast< std::uint8_t >( static_cast< float >( col.a ) * 0.38f );
		dl.push_clip( x, y, w * 0.5f, h );
		dl.rect_filled( x, y, w, h, fill, xdraw::corner_radius{ rr } );
		dl.pop_clip( );

		dl.rect( x, y, w, h, col, xdraw::corner_radius{ rr }, thickness );
		dl.line( x + w * 0.5f, y + 1.2f, x + w * 0.5f, y + h - 1.2f, col, thickness );

		// brilho especular na ponta cheia; some em capsulas pequenas demais
		if ( h >= 6.0f && w >= 10.0f )
		{
			dl.line( x + rr * 0.6f, y + h * 0.30f, x + rr * 1.35f, y + h * 0.30f, col, 1.0f );
		}
	}

	namespace
	{
		// tag e valores em negrito, resto regular; mesmo tamanho pros dois
		// pra linha de base nao pular entre os trechos
		xdraw::font* log_font( log_tone tone )
		{
			const auto bold = tone == log_tone::tag_hit || tone == log_tone::tag_miss || tone == log_tone::hit_value || tone == log_tone::miss_value;
			return bold ? g_hud_fonts.bold[ fonts::size::petite ] : g_hud_fonts.medium[ fonts::size::petite ];
		}
	}

	float measure_log_line( const log_span* spans, std::size_t count )
	{
		auto w{ 0.0f };
		for ( std::size_t i = 0; i < count; ++i )
			w += xdraw::measure_text( spans[ i ].text, log_font( spans[ i ].tone ) ).first;
		return w;
	}

	void draw_log_line( xdraw::draw_list& dl, float x, float y, float h, const log_span* spans, std::size_t count, float alpha )
	{
		if ( alpha <= 0.01f )
			return;

		const auto& s = xui::ctx( ).style;
		static constexpr xdraw::color k_miss{ 255, 110, 110, 255 };
		const auto fade = [ alpha ]( xdraw::color c ) { return c.alpha( static_cast< std::uint8_t >( c.a * alpha ) ); };

		auto tx = std::floor( x );
		for ( std::size_t i = 0; i < count; ++i )
		{
			const auto& sp = spans[ i ];
			auto* const font = log_font( sp.tone );
			xdraw::color col{};
			switch ( sp.tone )
			{
			case log_tone::tag_hit:
			case log_tone::hit_value:  col = s.accent; break;
			case log_tone::tag_miss:
			case log_tone::miss_value: col = k_miss; break;
			case log_tone::main:       col = s.text; break;
			case log_tone::dim:        col = s.text_dim; break;
			}

			const auto [tw, th] = xdraw::measure_text( sp.text, font );
			const auto ty = std::floor( y + ( h - th ) * 0.5f );
			// sombra dura de 1px: le em ceu claro sem precisar de fundo
			dl.text( tx + 1.0f, ty + 1.0f, sp.text, xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 190.0f * alpha ) }, font );
			dl.text( tx, ty, sp.text, fade( col ), font );
			tx += tw;
		}
	}

	void widgets::draw( )
	{
		auto& dl = xdraw::get( );

		detail::hud_tick_input( );

		if ( settings::g_misc.m_watermark.enabled.value )
		{
			this->watermark( dl );
		}

		this->keybinds( dl );
        this->music(dl);
	}

	void widgets::watermark( xdraw::draw_list& draw_list )
	{
		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s  = xui::ctx( ).style;
		const auto& wm = settings::g_misc.m_watermark;
		const auto framerate = xdraw::framerate( );
		const auto local = systems::g_local.get( );

		constexpr auto h{ 24.0f };
		constexpr auto margin{ 10.0f };
		constexpr auto r{ 8.0f };
		constexpr auto inner_r{ 6.0f };
		constexpr auto inner_pad{ 2.0f };
		constexpr auto text_pad_x{ 8.0f };
		constexpr auto text_nudge{ 0.5f };
		constexpr auto section_spacing{ 2.0f };
		constexpr auto icon_size{ 11.0f };
		constexpr auto icon_gap{ 4.0f };

		// ── icones lucide-style, monocromaticos (tintados no draw) ──────────
		// carregados 1 vez; ComPtr guarda o SRV enquanto o processo vive
		static int ic_w = 0, ic_h = 0;
		static const auto ic_user = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="6" cy="4" r="1.8" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M2.5 10.5c0-1.9 1.6-3 3.5-3s3.5 1.1 3.5 3" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_config = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M9.2 1.5H2.5A1 1 0 0 0 1.5 2.5v7a1 1 0 0 0 1 1h7a1 1 0 0 0 1-1V3.3L9.2 1.5z" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M8.5 10.5V7h-5v3.5" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M3.5 1.5v2h4" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_map = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M1 3l3-1 4 1 3-1v7l-3 1-4-1-3 1V3z" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M4 2v8" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M8 3v8" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_ping = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M1 4.5C2.4 3.3 4.1 2.5 6 2.5s3.6 .8 5 2" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M2.7 6.7C3.7 5.8 4.8 5.3 6 5.3s2.3 .5 3.3 1.4" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M4.5 8.8c.4-.4 .9-.6 1.5-.6s1.1 .2 1.5 .6" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><circle cx="6" cy="10.5" r="0.6" fill="#FFFFFF"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_velocity = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2 4h5.5a1.5 1.5 0 1 0-1.5-1.5" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M2 8h7.5a1.5 1.5 0 1 1-1.5 1.5" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M2 6h4.5" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_fps = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M1 6h2l1.5-4 3 8 1.5-4h2" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_tick = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7 1L3 7h3l-1 4 4-6H6l1-4z" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );
		static const auto ic_time = xdraw::load_svg(
			R"(<svg width="12" height="12" viewBox="0 0 12 12" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="6" cy="6" r="4.5" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M6 3.5V6l1.7 1.1" stroke="#FFFFFF" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)", 1.0f, &ic_w, &ic_h );

		// ── time ────────────────────────────────────────────────────────────
		SYSTEMTIME st{};
		GetLocalTime( &st );
		char time_buf[ 8 ]{};
		std::snprintf( time_buf, sizeof( time_buf ), "%02d:%02d", st.wHour, st.wMinute );

		// ── fps ─────────────────────────────────────────────────────────────
		static auto smoothed_fps{ 0.0f };
		if ( smoothed_fps == 0.0f ) smoothed_fps = framerate;
		smoothed_fps += ( framerate - smoothed_fps ) * std::min( 2.0f * xdraw::delta_time( ), 1.0f );
		char fps_val[ 8 ]{};
		std::snprintf( fps_val, sizeof( fps_val ), "%.0f", smoothed_fps );

		// ── ping ────────────────────────────────────────────────────────────
		auto ping{ 0 };
		if ( local.is_alive && local.controller && systems::g_entities.exists( local.controller ) )
			ping = memory::read<std::uint32_t>( local.controller + SCHEMA( "CCSPlayerController", "m_iPing"_hash ) );
		char ping_val[ 8 ]{};
		std::snprintf( ping_val, sizeof( ping_val ), "%d", ping );

		// ── map name (stored reliably from level_initialization hook) ────────
		const bool has_map = wm.show_map.value && !s_map_name.empty( );

		// ── tick rate (measured from server_tick delta over ~2 s of real time) ─
		static auto last_server_tick{ 0 };
		static auto last_curtime{ 0.0f };
		static auto measured_tickrate{ 0 };

		if ( local.controller )
		{
			const auto net_for_tick = addresses::globals::network_client_service;
			const auto tick_state   = net_for_tick ? memory::call_vfunc<std::uintptr_t>( net_for_tick, 23 ) : 0;
			const auto server_tick  = tick_state   ? memory::read<int>( tick_state + 892 ) : 0;
			const auto gv           = memory::read<std::uintptr_t>( addresses::globals::global_vars );
			const auto curtime      = gv ? memory::read<float>( gv + 0x30 ) : 0.0f;

			if ( server_tick > 0 && last_server_tick > 0 && curtime - last_curtime >= 2.0f )
			{
				const auto tick_delta = server_tick - last_server_tick;
				const auto time_delta = curtime - last_curtime;
				if ( tick_delta > 0 && time_delta > 0.5f )
				{
					const auto rate = static_cast<int>( std::round( tick_delta / time_delta ) );
					if ( rate >= 16 && rate <= 256 ) measured_tickrate = rate;
				}
				last_server_tick = server_tick;
				last_curtime     = curtime;
			}
			else if ( last_server_tick == 0 && server_tick > 0 )
			{
				last_server_tick = server_tick;
				last_curtime     = curtime;
			}
		}
		else
		{
			last_server_tick = 0;
			last_curtime     = 0.0f;
			measured_tickrate = 0;
		}

		const bool has_tick = wm.show_tick.value && local.controller && measured_tickrate > 0;
		char tick_val[ 8 ]{};
		if ( has_tick ) std::snprintf( tick_val, sizeof( tick_val ), "%d", measured_tickrate );

		// ── velocity ──────────────────────────────────────────────────────
		const bool has_velocity = wm.show_velocity.value && local.is_alive && local.pawn;
		static auto smoothed_velocity{ 0.0f };
		char vel_val[ 8 ]{};
		if ( has_velocity )
		{
			const auto velocity = memory::read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
			const auto speed = velocity.length_2d( );
			smoothed_velocity += ( speed - smoothed_velocity ) * std::min( 8.0f * xdraw::delta_time( ), 1.0f );
			std::snprintf( vel_val, sizeof( vel_val ), "%.0f", smoothed_velocity );
		}
		else
		{
			smoothed_velocity = 0.0f;
		}


		// ── brand (text-only monogram — no cat mark from the old base) ───────
		const auto inner_h = h - inner_pad * 2.0f;

		// Username from server login (injector → shared session)
		const auto sess = session::get( );
		const char* user_label = "user";
		if ( sess.logged_in && !sess.username.empty( ) )
		{
			user_label = sess.username.c_str( );
		}

		// ── config name (feedback visivel de qual config esta ativa) ─────────
		const bool has_config = wm.show_config.value && !s_config_name.empty( );

		// ── measure text ─────────────────────────────────────────────────────
		constexpr auto k_brand = "amphs.club";
		const auto [name_tw, name_th] = xdraw::measure_text( k_brand );
		const auto [user_tw, user_th] = xdraw::measure_text( user_label );
		const auto [ping_vw, ping_vh] = xdraw::measure_text( ping_val );
		const auto [ping_uw, ping_uh] = xdraw::measure_text( " ms" );
		const auto [fps_vw,  fps_vh]  = xdraw::measure_text( fps_val );
		const auto [fps_uw,  fps_uh]  = xdraw::measure_text( " fps" );
		const auto [time_tw, time_th] = xdraw::measure_text( time_buf );

		float map_tw{}, map_th{};
		if ( has_map ) std::tie( map_tw, map_th ) = xdraw::measure_text( s_map_name.c_str( ) );

		float cfg_tw{}, cfg_th{};
		if ( has_config ) std::tie( cfg_tw, cfg_th ) = xdraw::measure_text( s_config_name.c_str( ) );

		float tick_vw{}, tick_vh{}, tick_uw{}, tick_uh{};
		if ( has_tick )
		{
			std::tie( tick_vw, tick_vh ) = xdraw::measure_text( tick_val );
			std::tie( tick_uw, tick_uh ) = xdraw::measure_text( " tick" );
		}

		float vel_vw{}, vel_vh{}, vel_uw{}, vel_uh{};
		if ( has_velocity )
		{
			std::tie( vel_vw, vel_vh ) = xdraw::measure_text( vel_val );
			std::tie( vel_uw, vel_uh ) = xdraw::measure_text( " u/s" );
		}


		// ── layout W2 "blocos separados" (2026-10-23) ───────────────────────
		// Tres caixas de vidro lado a lado com respiro entre elas:
		//   [marca amphs.club] [avatar + usuario] [config/mapa/ping/fps/... ]
		// Cada dado no bloco de stats = [icone accent + valor claro + unidade apagada].
		auto* const brand_font = g_fonts.brand_wm_bold ? g_fonts.brand_wm_bold : g_hud_fonts.bold[ fonts::size::petite ];
		auto* const brand_tail_font = g_fonts.brand_wm_regular ? g_fonts.brand_wm_regular : brand_font;
		constexpr auto k_brand_main = "amphs";
		constexpr auto k_brand_tail = "club";
		const auto [bm_w, bm_h] = xdraw::measure_text( k_brand_main, brand_font );
		const auto [bt_w, bt_h] = xdraw::measure_text( k_brand_tail, brand_tail_font );
		constexpr auto wm_pill{ 11.0f };
		// marca "Hex a" (quadro 22px = ~15px de desenho; a textura tem margem,
		// dai o recuo de 3px antes do texto)
		constexpr auto mark_sz{ 22.0f };
		constexpr auto pad_x{ 10.0f };
		constexpr auto seg_gap{ 12.0f };
		constexpr auto block_gap{ 5.0f };
		const auto brand_w = mark_sz + 1.0f + bm_w + ( wm_pill - 4.0f ) + bt_w;

		struct seg_t { ID3D11ShaderResourceView* icon; const char* value; float vw, vh; const char* unit; float uw, uh; };
		std::array<seg_t, 9> segs{};
		std::size_t seg_n{};

		auto* const avatar = wm.show_user.value ? g_menu.user_avatar( ) : nullptr;
		if ( has_config )         segs[ seg_n++ ] = { ic_config.Get( ), s_config_name.c_str( ), cfg_tw, cfg_th, "", 0.0f, 0.0f };
		if ( has_map )            segs[ seg_n++ ] = { ic_map.Get( ), s_map_name.c_str( ), map_tw, map_th, "", 0.0f, 0.0f };
		if ( wm.show_ping.value ) segs[ seg_n++ ] = { ic_ping.Get( ), ping_val, ping_vw, ping_vh, " ms", ping_uw, ping_uh };
		if ( has_velocity )       segs[ seg_n++ ] = { ic_velocity.Get( ), vel_val, vel_vw, vel_vh, " u/s", vel_uw, vel_uh };
		if ( wm.show_fps.value )  segs[ seg_n++ ] = { ic_fps.Get( ), fps_val, fps_vw, fps_vh, " fps", fps_uw, fps_uh };
		if ( has_tick )           segs[ seg_n++ ] = { ic_tick.Get( ), tick_val, tick_vw, tick_vh, " tick", tick_uw, tick_uh };
		if ( wm.show_time.value ) segs[ seg_n++ ] = { ic_time.Get( ), time_buf, time_tw, time_th, "", 0.0f, 0.0f };

		const auto seg_w = [ & ]( const seg_t& sg ) { return ( sg.icon ? icon_size + 5.0f : 0.0f ) + sg.vw + sg.uw; };

		const auto pill_h = h + 2.0f;
		const auto avatar_d = pill_h - 10.0f;

		// larguras-alvo de cada bloco (0 = bloco some)
		const auto brand_bw = pad_x + brand_w + pad_x;
		const auto user_bw = wm.show_user.value ? ( pad_x - 3.0f + ( avatar ? avatar_d : icon_size ) + 6.0f + user_tw + pad_x ) : 0.0f;
		auto stats_bw{ 0.0f };
		for ( std::size_t k = 0; k < seg_n; ++k ) stats_bw += ( k ? seg_gap : pad_x ) + seg_w( segs[ k ] );
		if ( seg_n ) stats_bw += pad_x;

		// cada bloco anima a propria largura (liga/desliga dado sem pulo)
		static float sm_user{ -1.0f }, sm_stats{ -1.0f };
		if ( sm_user < 0.0f ) { sm_user = user_bw; sm_stats = stats_bw; }
		const auto wk = std::min( 8.0f * xdraw::delta_time( ), 1.0f );
		sm_user += ( user_bw - sm_user ) * wk;
		sm_stats += ( stats_bw - sm_stats ) * wk;
		const auto user_w = std::floor( sm_user );
		const auto stats_w = std::floor( sm_stats );

		auto w = brand_bw;
		if ( user_w > 1.0f ) w += block_gap + user_w;
		if ( stats_w > 1.0f ) w += block_gap + stats_w;
		w = std::floor( w );

		auto& wm_pos = settings::g_misc.m_watermark;
		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = hud_drag( xui::fnv1a( "hud_watermark" ), w, pill_h,
			static_cast<float>( screen_w ) - w - margin, margin,
			wm_pos.pos_x.value, wm_pos.pos_y.value, x, y );
		x = std::floor( x );
		y = std::floor( y );

		auto glass = s.window_bg;
		glass.a = static_cast< std::uint8_t >( glass.a * 0.82f );
		const auto block = [ & ]( float bx, float bw, std::uintptr_t bg_id )
		{
			for ( int k = 1; k <= 3; ++k )
			{
				const auto g = static_cast< float >( k ) * 2.0f;
				draw_list.rect_filled( bx - g, y - g + 2.0f, bw + g * 2.0f, pill_h + g * 2.0f,
					xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 22 - k * 6 ) }, xdraw::corner_radius{ r + g } );
			}
			draw_list.rect_filled_blurred( bx, y, bw, pill_h, xdraw::corner_radius{ r } );
			draw_list.rect_filled( bx, y, bw, pill_h, glass, xdraw::corner_radius{ r } );
			amphs_box_bg( draw_list, bg_id, bx, y, bw, pill_h, 1.0f );
			draw_list.rect( bx, y, bw, pill_h, xdraw::color{ 255, 255, 255, 12 }, xdraw::corner_radius{ r } );
		};

		// com o menu aberto, mostra que da para arrastar
		if ( grabbable )
		{
			draw_list.rect( x - 2.0f, y - 2.0f, w + 4.0f, pill_h + 4.0f, s.accent, xdraw::corner_radius{ r + 2.0f } );
		}

		const auto cy = y + pill_h * 0.5f;
		auto bx = x;

		// ── bloco 1: marca "Hex a" + "amphs" negrito + pilula + "club" accent ──
		block( bx, brand_bw, xui::fnv1a( "hud_watermark_bg" ) );
		{
			auto cx = bx + pad_x;
			if ( g_fonts.brand_mark )
			{
				draw_list.image( std::floor( cx - 4.0f ), std::floor( cy - mark_sz * 0.5f ), mark_sz, mark_sz, g_fonts.brand_mark.Get( ) );
			}
			cx += mark_sz + 1.0f;
			const auto brand_top = std::floor( cy - bm_h * 0.5f );
			draw_list.text( std::floor( cx ), brand_top, k_brand_main, s.text, brand_font );
			cx += bm_w;
			if ( g_fonts.brand_pill_tint && g_fonts.brand_pill_base )
			{
				const auto px = std::floor( cx - 2.0f );
				const auto py = std::floor( brand_top + bm_h * 0.78f - wm_pill * ( 10.0f / 12.0f ) );
				draw_list.image( px, py, wm_pill, wm_pill, g_fonts.brand_pill_tint.Get( ), s.accent.alpha( 255 ) );
				draw_list.image( px, py, wm_pill, wm_pill, g_fonts.brand_pill_base.Get( ) );
			}
			cx += wm_pill - 4.0f;
			draw_list.text( std::floor( cx ), std::floor( cy - bt_h * 0.5f ), k_brand_tail, s.accent, brand_tail_font );
		}
		bx += brand_bw;

		// ── bloco 2: avatar redondo (ou icone) + usuario ─────────────────────
		if ( user_w > 1.0f )
		{
			bx += block_gap;
			block( bx, user_w, xui::fnv1a( "hud_watermark_bg_user" ) );
			draw_list.push_clip( bx, y, user_w, pill_h );
			auto cx = bx + pad_x - 3.0f;
			if ( avatar )
			{
				const auto ax = std::floor( cx );
				const auto ay = std::floor( cy - avatar_d * 0.5f );
				// disco atras: avatar com fundo transparente tambem fecha redondo
				draw_list.circle_filled( ax + avatar_d * 0.5f, ay + avatar_d * 0.5f, avatar_d * 0.5f, s.accent.alpha( 46 ) );
				draw_list.image( ax, ay, avatar_d, avatar_d, avatar, xdraw::corner_radius{ avatar_d * 0.5f } );
				cx += avatar_d + 6.0f;
			}
			else
			{
				draw_list.image( std::floor( cx ), std::floor( cy - icon_size * 0.5f ), icon_size, icon_size, ic_user.Get( ), s.accent );
				cx += icon_size + 6.0f;
			}
			draw_list.text( std::floor( cx ), std::floor( cy - user_th * 0.5f + text_nudge ), user_label, s.text.alpha( 235 ) );
			draw_list.pop_clip( );
			bx += user_w;
		}

		// ── bloco 3: stats ───────────────────────────────────────────────────
		if ( stats_w > 1.0f )
		{
			bx += block_gap;
			block( bx, stats_w, xui::fnv1a( "hud_watermark_bg_stats" ) );
			draw_list.push_clip( bx, y, stats_w, pill_h );
			auto cx = bx;
			for ( std::size_t k = 0; k < seg_n; ++k )
			{
				const auto& sg = segs[ k ];
				cx += k ? seg_gap : pad_x;
				if ( sg.icon )
				{
					draw_list.image( std::floor( cx ), std::floor( cy - icon_size * 0.5f ), icon_size, icon_size, sg.icon, s.accent );
					cx += icon_size + 5.0f;
				}
				draw_list.text( std::floor( cx ), std::floor( cy - sg.vh * 0.5f + text_nudge ), sg.value, s.text.alpha( 225 ) );
				cx += sg.vw;
				if ( sg.uw > 0.0f )
				{
					draw_list.text( std::floor( cx ), std::floor( cy - sg.uh * 0.5f + text_nudge ), sg.unit, s.text_dim );
					cx += sg.uw;
				}
			}
			draw_list.pop_clip( );
		}

		( void )inner_r; ( void )section_spacing; ( void )text_pad_x; ( void )name_tw; ( void )name_th; ( void )inner_h;
	}

	void widgets::keybinds( xdraw::draw_list& draw_list )
	{
		struct row_anim_t
		{
			animation::fade alpha;
			animation::spring offset_y;
			bool active_this_frame{ false };
			// guardados pra capsula que sai continuar com tecla/valor
			int key{ 0 };
			char value[ 32 ]{};
		};

		static std::map<std::string, row_anim_t> row_states;
		static animation::fade container_alpha;
		static animation::spring smoothed_base_y;

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto& s = xui::ctx( ).style;

		constexpr auto margin{ 10.0f };
		constexpr auto row_spacing{ 4.0f };
		constexpr auto row_h{ 24.0f };
		constexpr auto pill_pad_l{ 11.0f };
		constexpr auto pill_pad_r{ 3.0f };
		constexpr auto name_key_gap{ 14.0f };
		constexpr auto value_gap{ 8.0f };
		constexpr auto chip_h{ 18.0f };
		constexpr auto chip_pad_x{ 7.0f };
		constexpr auto chip_min_w{ 26.0f };
		constexpr auto text_nudge{ 0.5f };
		constexpr auto key_icon_size{ 13.0f };
		constexpr auto key_icon_h{ 7.0f };
		constexpr auto key_icon_gap{ 5.0f };

		struct bind_entry
		{
			const char* name;
			char value[ 32 ];
			bool has_value_pill;
			xui::bind_mode mode;
			int key;
		};

		bind_entry entries[ 32 ]{};
		auto count{ 0 };

		const auto& ctx = features::combat::g_shared.ctx( );
#ifdef AMPHS_PREVIEW
		// preview nao tem arma: binds de grupo (legit) aparecem como se
		// tivesse um rifle na mao (get_group cai no grupo 3)
		const auto has_weapon = true;
#else
		const auto has_weapon = ctx.valid && ctx.weapon_type >= cstypes::weapon_type::pistol && ctx.weapon_type <= cstypes::weapon_type::lmg;
#endif

		for ( const auto setting : xui::binds::all( ) )
		{
			if ( !setting || setting->bind.key == 0 || !setting->bind.active || count >= 32 )
			{
				continue;
			}

			auto is_legit_group{ false };
			for ( auto i = 0u; i < settings::combat::legitbot::k_group_count; ++i )
			{
				const auto& g = settings::g_combat.m_legitbot.groups[ i ];
				if ( setting == &g.aimbot || setting == &g.rcs || setting == &g.standalone_rcs || setting == &g.triggerbot || setting == &g.autowall || setting == &g.trigger_autowall || setting == &g.visualize_fov || setting == &g.trigger_head_only || setting == &g.give_me_your_seed || setting == &g.damage_override || setting == &g.trigger_damage_override )
				{
					is_legit_group = true;
					break;
				}
			}

			if ( is_legit_group )
			{
				if ( !has_weapon )
				{
					continue;
				}

				// A bind on the active weapon group shows directly; a bind on the
				// base "all" group drives every weapon (sync_bound_from_all), so it
				// shows too — unless the active group carries its own bind.
				using legit_wg = settings::combat::legitbot::weapon_group;
				static constexpr xui::setting legit_wg::* k_legit_display[ ]{
					&legit_wg::aimbot,
					&legit_wg::rcs,
					&legit_wg::standalone_rcs,
					&legit_wg::triggerbot,
					&legit_wg::autowall,
					&legit_wg::trigger_autowall,
					&legit_wg::visualize_fov,
					&legit_wg::trigger_head_only,
					&legit_wg::give_me_your_seed,
					&legit_wg::damage_override,
					&legit_wg::trigger_damage_override,
				};

				const auto* active_group = &settings::g_combat.m_legitbot.get_group( ctx.weapon_type );
				const auto& base_group = settings::g_combat.m_legitbot.groups[ 0 ];

				xui::setting legit_wg::* matched{};
				for ( const auto mp : k_legit_display )
				{
					if ( setting == &( active_group->*mp ) || ( setting == &( base_group.*mp ) && ( active_group->*mp ).bind.key == 0 ) )
					{
						matched = mp;
						break;
					}
				}

				if ( matched == &legit_wg::give_me_your_seed && !active_group->triggerbot.value )
				{
					matched = nullptr;
				}

				if ( !matched )
				{
					continue;
				}

				auto& e = entries[ count++ ];
				e.name = setting->name.c_str( );
				e.mode = setting->bind.mode;
				e.key = setting->bind.key;
				e.value[ 0 ] = '\0';
				e.has_value_pill = false;

				// damage override: o numero que vale agora
				if ( matched == &legit_wg::damage_override || matched == &legit_wg::trigger_damage_override )
				{
					const auto v = matched == &legit_wg::damage_override
						? active_group->damage_override_value.value
						: active_group->trigger_damage_override_value.value;
					std::snprintf( e.value, sizeof( e.value ), "%d", v );
					e.has_value_pill = true;
				}
				continue;
			}

			auto& e = entries[ count++ ];
			e.name = setting->name.c_str( );
			e.mode = setting->bind.mode;
			e.key = setting->bind.key;
			e.value[ 0 ] = '\0';
			e.has_value_pill = false;
		}

		// com o menu aberto ela aparece mesmo sem bind ativo, para dar o que arrastar;
		// com o menu fechado volta a so existir enquanto houver bind ligado
		const auto& kb_cfg = settings::g_misc.m_keybind_list;
		const auto show_list = kb_cfg.enabled.value && ( count > 0 || g_menu.is_open( ) );

		if ( show_list )
			container_alpha.fade_in( 0.2f );
		else
			container_alpha.fade_out( 0.2f );

		container_alpha.update( );
		if ( !container_alpha.visible( ) )
			return;

		const auto master_alpha = container_alpha.alpha( );
		const auto master_u8 = static_cast< std::uint8_t >( 255.0f * master_alpha );

		// ── layout K4 "capsulas soltas" (2026-10-23) ────────────────────────
		// Sem container: cada bind e uma capsula de vidro propria
		//   [nome  (valor)  (TECLA)]
		// com a tecla num chip accent. Menu aberto e nenhum bind ativo = uma
		// capsula "keybinds" apagada so pra ter o que arrastar.
		const auto rows_n = std::max( count, 1 );
		const auto total_h = static_cast< float >( rows_n ) * ( row_h + row_spacing ) - row_spacing;
		const auto target_base_y = ( static_cast< float >( screen_h ) * 0.5f ) - ( total_h * 0.5f );

		smoothed_base_y.set_target( target_base_y );
		smoothed_base_y.update( );

		const auto key_label = []( int vk ) -> const char* { return vk ? xui::vk_name( vk ) : "?"; };
		const auto row_width = [ & ]( const char* name, const char* value, int vk )
		{
			const auto [nw, nh] = xdraw::measure_text( name );
			const auto [kw, kh] = xdraw::measure_text( key_label( vk ) );
			auto rw = pill_pad_l + nw + name_key_gap + std::max( chip_min_w, kw + chip_pad_x * 2.0f ) + pill_pad_r;
			if ( value && value[ 0 ] )
			{
				const auto [vw, vh] = xdraw::measure_text( value );
				rw += vw + value_gap;
			}
			return std::floor( rw );
		};

		const auto [ph_tw, ph_th] = xdraw::measure_text( "keybinds" );
		const auto placeholder_w = std::floor( pill_pad_l + key_icon_size + key_icon_gap + ph_tw + pill_pad_l );

		auto target_w = count ? 0.0f : placeholder_w;
		for ( auto i = 0; i < count; ++i )
		{
			const auto& e = entries[ i ];
			target_w = std::max( target_w, row_width( e.name, e.has_value_pill ? e.value : nullptr, e.key ) );
		}

		static float list_w_s{ 0.0f };
		if ( list_w_s <= 0.0f ) list_w_s = target_w;
		list_w_s += ( target_w - list_w_s ) * std::min( 10.0f * xdraw::delta_time( ), 1.0f );
		const auto list_w = std::floor( list_w_s );

		auto& kb_pos = settings::g_misc.m_keybind_list;
		auto x{ 0.0f };
		auto base_ry{ 0.0f };
		const auto grabbable = hud_drag( xui::fnv1a( "hud_keybinds" ), list_w, total_h,
			margin, smoothed_base_y.value( ),
			kb_pos.pos_x.value, kb_pos.pos_y.value, x, base_ry );
		x = std::floor( x );
		base_ry = std::floor( base_ry );
		hud_occupy( xui::fnv1a( "hud_keybinds" ), x, base_ry, list_w, total_h );

		if ( grabbable )
		{
			draw_list.rect( x - 3.0f, base_ry - 3.0f, list_w + 6.0f, total_h + 6.0f, s.accent.alpha( master_u8 ), xdraw::corner_radius{ row_h * 0.5f + 3.0f } );
		}

		const auto a8 = [ ]( xdraw::color c, float a ) { return c.alpha( static_cast< std::uint8_t >( c.a * a ) ); };

		// uma capsula: vidro + sombra curta + filete; slide de 8px na entrada
		const auto draw_row = [ & ]( float ry, float alpha, const char* name, const char* value, int vk )
		{
			const auto rw = row_width( name, value, vk );
			const auto rx = std::floor( x - ( 1.0f - alpha ) * 8.0f );
			const auto pr = row_h * 0.5f;
			const auto cy = ry + row_h * 0.5f;

			for ( int k = 1; k <= 2; ++k )
			{
				const auto g = static_cast< float >( k ) * 2.0f;
				draw_list.rect_filled( rx - g, ry - g + 2.0f, rw + g * 2.0f, row_h + g * 2.0f,
					xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( ( 20.0f - k * 7.0f ) * alpha ) }, xdraw::corner_radius{ pr + g } );
			}
			auto glass = s.window_bg;
			glass.a = static_cast< std::uint8_t >( glass.a * 0.82f * alpha );
			draw_list.rect_filled_blurred( rx, ry, rw, row_h, xdraw::corner_radius{ pr }, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * alpha ) } );
			draw_list.rect_filled( rx, ry, rw, row_h, glass, xdraw::corner_radius{ pr } );
			draw_list.rect( rx, ry, rw, row_h, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 14.0f * alpha ) }, xdraw::corner_radius{ pr } );

			const auto [nw, nh] = xdraw::measure_text( name );
			draw_list.text( std::floor( rx + pill_pad_l ), std::floor( cy - nh * 0.5f + text_nudge ), name, a8( s.text, alpha ) );

			const auto* kt = key_label( vk );
			const auto [kw, kh] = xdraw::measure_text( kt );
			const auto cw = std::floor( std::max( chip_min_w, kw + chip_pad_x * 2.0f ) );
			const auto chx = rx + rw - pill_pad_r - cw;
			const auto chy = std::floor( cy - chip_h * 0.5f );
			draw_list.rect_filled( chx, chy, cw, chip_h, a8( s.accent.alpha( 36 ), alpha ), xdraw::corner_radius{ chip_h * 0.5f } );
			draw_list.rect( chx, chy, cw, chip_h, a8( s.accent.alpha( 80 ), alpha ), xdraw::corner_radius{ chip_h * 0.5f } );
			draw_list.text( std::floor( chx + ( cw - kw ) * 0.5f ), std::floor( cy - kh * 0.5f + text_nudge ), kt, a8( s.accent.alpha( 255 ), alpha ) );

			// valor (min damage, hitchance...) apagado, colado na tecla
			if ( value && value[ 0 ] )
			{
				const auto [vw, vh] = xdraw::measure_text( value );
				draw_list.text( std::floor( chx - value_gap - vw ), std::floor( cy - vh * 0.5f + text_nudge ), value, a8( s.text_dim, alpha ) );
			}
		};

		if ( count == 0 )
		{
			const auto pr = row_h * 0.5f;
			auto glass = s.window_bg;
			glass.a = static_cast< std::uint8_t >( glass.a * 0.6f * master_alpha );
			draw_list.rect_filled( x, base_ry, placeholder_w, row_h, glass, xdraw::corner_radius{ pr } );
			draw_list.rect( x, base_ry, placeholder_w, row_h, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 14.0f * master_alpha ) }, xdraw::corner_radius{ pr } );
			const auto ix = std::floor( x + pill_pad_l );
			draw_capsule_icon( draw_list, ix, std::floor( base_ry + ( row_h - key_icon_h ) * 0.5f ), key_icon_size, key_icon_h, a8( s.accent, master_alpha ) );
			draw_list.text( ix + key_icon_size + key_icon_gap, std::floor( base_ry + ( row_h - ph_th ) * 0.5f + text_nudge ), "keybinds", a8( s.text_dim, master_alpha ) );
		}

		for ( auto& [name, state] : row_states )
			state.active_this_frame = false;

		float current_offset_y = 0.0f;
		for ( auto i = 0; i < count; ++i )
		{
			const auto& e = entries[ i ];
			auto& anim = row_states[ e.name ];

			if ( !anim.active_this_frame && anim.alpha.alpha( ) <= 0.01f )
				anim.offset_y.snap( current_offset_y );

			anim.active_this_frame = true;
			anim.key = e.key;
			std::snprintf( anim.value, sizeof( anim.value ), "%s", e.has_value_pill ? e.value : "" );
			anim.alpha.fade_in( 0.2f );
			anim.offset_y.set_target( current_offset_y );
			anim.alpha.update( );
			anim.offset_y.update( );

			draw_row( base_ry + anim.offset_y.value( ), anim.alpha.alpha( ) * master_alpha, e.name, anim.value, e.key );
			current_offset_y += row_h + row_spacing;
		}

		for ( auto it = row_states.begin( ); it != row_states.end( ); )
		{
			if ( !it->second.active_this_frame )
			{
				it->second.alpha.fade_out( 0.15f );
				it->second.alpha.update( );
				it->second.offset_y.update( );

				if ( it->second.alpha.alpha( ) <= 0.001f )
				{
					it = row_states.erase( it );
					continue;
				}

				draw_row( base_ry + it->second.offset_y.value( ), it->second.alpha.alpha( ) * master_alpha,
					it->first.c_str( ), it->second.value, it->second.key );
			}
			++it;
		}
	}

} // namespace rendering
