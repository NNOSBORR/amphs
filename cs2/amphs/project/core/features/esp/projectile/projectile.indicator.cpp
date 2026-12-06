#include <pch/pch.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "../indicator_layout.hpp"
#include "../oof_shapes.hpp"
#include <core/rendering/hud_fonts.hpp>

namespace features::esp::projectile {
	namespace detail {
		// Original minimal flame: one silhouette and a single ember cutout.
		static constexpr const char* k_fire_svg{ R"(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"><path fill="#fff" fill-rule="evenodd" d="M17 3C18 10 25 13 25 20C25 25 21 29 16 29C11 29 7 25 7 20C7 16 9 13 12 10C12 14 13 15 14 16C14 11 18 8 17 3ZM16 18C16 21 13 22 13 24C13 26 14 27 16 27C18 27 20 25 19 23C19 21 17 20 16 18Z"/></svg>)" };

		struct fire_icon
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture{};
			int width{};
			int height{};
		};

		[[nodiscard]] static const fire_icon* get_fire_icon( )
		{
			static fire_icon ico{};
			static auto loaded{ false };

			if ( !loaded )
			{
				ico.texture = xdraw::load_svg( k_fire_svg, 0.75f, &ico.width, &ico.height );
				loaded = true;
			}

			return ico.texture ? &ico : nullptr;
		}

		namespace shapes = features::esp::oof_shapes;

		// Icone da granada centrado em (cx, cy). scale 1 = tamanho do badge.
		static void draw_icon( xdraw::draw_list& list, float cx, float cy, bool is_fire, const char* icon, xdraw::color tint, xdraw::color cutout, float scale )
		{
			if ( is_fire )
			{
				const auto ico = get_fire_icon( );
				if ( ico && ico->texture )
				{
					const auto iw = static_cast< float >( ico->width ) * scale;
					const auto ih = static_cast< float >( ico->height ) * scale;
					list.image( std::floorf( cx - iw * 0.5f ), std::floorf( cy - ih * 0.5f ), iw, ih, ico->texture.Get( ), tint );
				}
				return;
			}
			if ( std::string_view( icon ) == "smokegrenade" )
			{
				// Shared minimal canister silhouette, also available without game assets.
				const float s = scale;
				list.rect_filled( cx - 4.5f * s, cy - 6.0f * s, 9.0f * s, 14.0f * s, tint, xdraw::corner_radius{ 2.0f * s } );
				list.rect_filled( cx - 3.0f * s, cy - 9.0f * s, 6.0f * s, 2.0f * s, tint, xdraw::corner_radius{ 0.5f * s } );
				list.rect_filled( cx - 3.0f * s, cy - 1.0f * s, 6.0f * s, 2.0f * s, cutout );
				return;
			}
#ifndef AMPHS_PREVIEW
			// escalas fixas: o cache de icones e por (nome, escala)
			const auto ico = systems::g_icons.get( icon, scale < 0.9f ? 0.42f : 0.55f );
			if ( ico && ico->texture )
			{
				const auto iw = static_cast< float >( ico->width );
				const auto ih = static_cast< float >( ico->height );
				list.image( std::floorf( cx - iw * 0.5f ), std::floorf( cy - ih * 0.5f ), iw, ih, ico->texture.Get( ), tint );
			}
#endif
		}

		// Arco de progresso comecando no topo, sentido horario.
		static void ring_arc( xdraw::draw_list& list, float cx, float cy, float r, float frac, xdraw::color col, float thickness )
		{
			frac = std::clamp( frac, 0.0f, 1.0f );
			if ( frac <= 0.005f ) return;
			const int segs = std::max( 4, static_cast< int >( 48.0f * frac ) );
			std::vector<float> pts;
			pts.reserve( static_cast< std::size_t >( segs + 1 ) * 2 );
			for ( int i = 0; i <= segs; ++i )
			{
				const float a = -std::numbers::pi_v<float> * 0.5f + std::numbers::pi_v<float> * 2.0f * frac * i / segs;
				pts.push_back( cx + std::cos( a ) * r );
				pts.push_back( cy + std::sin( a ) * r );
			}
			list.polyline( pts, col, frac >= 0.999f, thickness );
		}

		struct chip
		{
			std::string text;
			xdraw::color fg;
			bool accent{};
		};

		static std::pair<float, float> measure_chips( std::span<const chip> chips )
		{
			float w = 0.0f, h = 0.0f;
			for ( const auto& c : chips )
			{
				const auto [tw, th] = xdraw::measure_text( c.text );
				w += tw + 10.0f;
				h = std::max( h, th + 4.0f );
			}
			if ( !chips.empty( ) ) w += 4.0f * static_cast< float >( chips.size( ) - 1 );
			return { w, h };
		}

		// Linha de pilulas centrada em cx a partir de y (topo). Fonte ja empilhada.
		static void draw_chips( xdraw::draw_list& list, float cx, float y, std::span<const chip> chips, xdraw::color bg, float alpha )
		{
			const auto [total, ch] = measure_chips( chips );
			float x = std::floor( cx - total * 0.5f );
			y = std::floor( y );
			for ( const auto& c : chips )
			{
				const auto [tw, th] = xdraw::measure_text( c.text );
				const float cw = tw + 10.0f;
				list.rect_filled( x, y, cw, ch, shapes::fade( bg, alpha ), xdraw::corner_radius{ ch * 0.5f } );
				if ( c.accent )
					list.rect( x, y, cw, ch, shapes::fade( c.fg, alpha * 0.45f ), xdraw::corner_radius{ ch * 0.5f }, 1.0f );
				list.text( x + 5.0f, std::floor( y + ( ch - th ) * 0.5f ), c.text, shapes::fade( c.fg, alpha ) );
				x += cw + 4.0f;
			}
		}
	}

	// cfg.style 1 modern, 2 minimal, 3 pill (0 = classic aposentado em 10-16, desenha modern).
	static void draw_styled( xdraw::draw_list& list, float cx, float cy, float dir, bool has_arrow, float frac, float alpha, bool is_fire,
		const settings::esp::projectile::overlay::indicator::group& cfg, const char* icon, float seconds, int self_damage, int enemy_damage,
		bool show_timer, bool estimated, bool self_lethal, bool enemy_lethal, float meters )
	{
		namespace shapes = detail::shapes;
		const int style = std::clamp( cfg.style.value, 1, 3 );
		const float now = shapes::seconds_now( );
		const float danger = self_damage > 0 ? std::clamp( cfg.danger_pulse.value, 0.0f, 1.0f ) : 0.0f;
		const float wave = 0.5f + 0.5f * std::sin( now * ( self_lethal ? 10.0f : 6.0f ) );
		const auto ring = shapes::fade( shapes::mix( cfg.arc_color.value, cfg.self_color.value, danger * ( 0.35f + 0.65f * wave ) ), alpha );
		const auto icon_tint = shapes::fade( cfg.icon_color.value, alpha );
		const auto bg = cfg.background_color.value;
		const float ring_t = std::clamp( cfg.ring_thickness.value, 1.0f, 5.0f );
		auto& glow = xdraw::get_glow( );
		const auto glow_col = shapes::fade( ring, cfg.glow_strength.value );
		const float frac_shown = show_timer ? std::clamp( frac, 0.0f, 1.0f ) : 1.0f;

		// chips: timer, dano, distancia
		std::array<detail::chip, 4> chips_buf{};
		std::size_t n = 0;
		const auto dim = xdraw::color{ cfg.icon_color.value.r, cfg.icon_color.value.g, cfg.icon_color.value.b, static_cast<std::uint8_t>( cfg.icon_color.value.a * 0.6f ) };
		if ( show_timer && seconds >= 0.0f ) chips_buf[ n++ ] = { std::format( "{}{:.1f}s", estimated ? "~" : "", seconds ), cfg.icon_color.value };
		if ( !is_fire )
		{
			if ( enemy_damage > 0 ) chips_buf[ n++ ] = { enemy_lethal ? std::string( "KILL" ) : std::format( "-{}", enemy_damage ), cfg.damage_color.value, true };
			if ( self_damage > 0 )
				chips_buf[ n++ ] = { self_lethal ? std::string( "YOU DIE" ) : std::format( "YOU -{}", self_damage ),
					shapes::mix( cfg.self_color.value, { 255, 255, 255, cfg.self_color.value.a }, danger * wave * 0.35f ), true };
			if ( enemy_damage == 0 && self_damage <= 0 ) chips_buf[ n++ ] = { "no dmg", dim };
		}
		if ( cfg.show_distance.value && meters >= 0.0f && n < chips_buf.size( ) ) chips_buf[ n++ ] = { std::format( "{:.0f}m", meters ), dim };
		const auto chips = std::span<const detail::chip>( chips_buf.data( ), n );

		const int pointer_style = shapes::clamp_pointer( cfg.pointer.value, false ); // sem "arc"
		const float plen = std::clamp( cfg.arrow_height.value, 6.0f, 26.0f ) * 0.85f;
		const float pw = std::clamp( cfg.arrow_width.value, 8.0f, 40.0f ) * 0.75f;
		const auto pointer_at = [ & ]( float ex, float ey )
		{
			const shapes::pointer p{ ex + std::cos( dir ) * plen, ey + std::sin( dir ) * plen, dir, pw, plen, 2.0f, ring, shapes::fade( { 0, 0, 0, 140 }, alpha ), 1.0f };
			shapes::draw_pointer( list, pointer_style, p );
			if ( cfg.glow.value )
			{
				auto g = p;
				g.fill = glow_col;
				shapes::draw_pointer( glow, pointer_style, g, true );
			}
		};

		xdraw::push_font( rendering::g_hud_fonts.medium[ rendering::fonts::size::petite ] );
		if ( style == 3 )
		{
			// pill: [icone | 1.4s | -57]  + barra de progresso embaixo
			float text_w = 0.0f, text_h = 0.0f;
			for ( const auto& c : chips )
			{
				const auto [tw, th] = xdraw::measure_text( c.text );
				text_w += tw;
				text_h = std::max( text_h, th );
			}
			constexpr float pad = 8.0f, gap = 6.0f;
			const float H = std::max( 22.0f, text_h + 10.0f );
			const float icon_w = H - 6.0f;
			const float W = pad + icon_w + ( chips.empty( ) ? 0.0f : gap + text_w + gap * static_cast<float>( chips.size( ) - 1 ) ) + pad;
			const float x0 = std::floor( cx - W * 0.5f ), y0 = std::floor( cy - H * 0.5f );
			const auto radius = xdraw::corner_radius{ H * 0.5f };
			if ( cfg.glow.value ) glow.rect_filled( x0 - 2.0f, y0 - 2.0f, W + 4.0f, H + 4.0f, shapes::fade( glow_col, 0.6f ), xdraw::corner_radius{ H * 0.5f + 2.0f } );
			list.rect_filled( x0, y0, W, H, shapes::fade( bg, alpha ), radius );
			list.rect( x0, y0, W, H, shapes::fade( ring, 0.35f ), radius, 1.0f );
			// progresso: linha fina dentro da pilula, rente ao fundo
			const float bx0 = x0 + H * 0.5f, bw = W - H, by = y0 + H - 3.0f;
			list.line( bx0, by, bx0 + bw, by, shapes::fade( ring, 0.18f ), 2.0f );
			if ( frac_shown > 0.005f ) list.line( bx0, by, bx0 + bw * frac_shown, by, ring, 2.0f );
			detail::draw_icon( list, x0 + pad + icon_w * 0.5f, cy - 1.0f, is_fire, icon, icon_tint, shapes::fade( bg, alpha ), 0.8f );
			float x = x0 + pad + icon_w + gap;
			for ( const auto& c : chips )
			{
				const auto [tw, th] = xdraw::measure_text( c.text );
				list.text( std::floor( x ), std::floor( cy - th * 0.5f - 1.0f ), c.text, shapes::fade( c.fg, alpha ), xdraw::text_style::shadowed );
				x += tw + gap;
			}
			// seta sai da borda da pilula (elipse que circunscreve)
			if ( has_arrow ) pointer_at( cx + std::cos( dir ) * ( W * 0.5f + 3.0f ), cy + std::sin( dir ) * ( H * 0.5f + 3.0f ) );
			xdraw::pop_font( );
			return;
		}

		// badge redondo (modern / minimal)
		const float r = has_arrow ? std::clamp( cfg.offscreen_size.value, 12.0f, 32.0f ) : 16.0f;
		const float ring_r = r + ring_t * 0.5f + 1.5f;
		if ( cfg.glow.value ) glow.circle_filled( cx, cy, ring_r + 2.0f, shapes::fade( glow_col, 0.6f ) );
		if ( style == 1 )
		{
			list.circle_filled( cx, cy, r, shapes::fade( bg, alpha ) );
			list.circle( cx, cy, ring_r, shapes::fade( ring, 0.22f ), ring_t );
			detail::ring_arc( list, cx, cy, ring_r, frac_shown, ring, ring_t );
			// cabeca do arco (so com timer correndo)
			if ( show_timer && frac_shown > 0.01f && frac_shown < 0.995f )
			{
				const float a = -std::numbers::pi_v<float> * 0.5f + std::numbers::pi_v<float> * 2.0f * frac_shown;
				list.circle_filled( cx + std::cos( a ) * ring_r, cy + std::sin( a ) * ring_r, ring_t * 0.95f, ring );
			}
		}
		else
		{
			list.circle_filled( cx, cy, r * 0.9f, shapes::fade( bg, alpha * 0.45f ) );
			detail::ring_arc( list, cx, cy, ring_r, frac_shown, ring, std::max( 1.0f, ring_t * 0.6f ) );
		}
		detail::draw_icon( list, cx, cy, is_fire, icon, icon_tint, shapes::fade( bg, style == 1 ? alpha : alpha * 0.45f ), 1.0f );
		if ( has_arrow ) pointer_at( cx + std::cos( dir ) * ( ring_r + ring_t * 0.5f + 3.0f ), cy + std::sin( dir ) * ( ring_r + ring_t * 0.5f + 3.0f ) );

		if ( !chips.empty( ) )
		{
			const auto [cw, ch] = detail::measure_chips( chips );
			// seta pra baixo ocupa o espaco de baixo: chips sobem
			const bool above = has_arrow && std::sin( dir ) > 0.55f;
			const float y = above ? cy - ring_r - ring_t - 5.0f - ch : cy + ring_r + ring_t + 5.0f;
			detail::draw_chips( list, cx, y, chips, bg, alpha );
		}
		xdraw::pop_font( );
	}

	void overlay::draw_offscreen_preview(const settings::esp::projectile::overlay::indicator::group& cfg,float angle,bool effect)
	{
		// Same screen-space placement, renderer and layer as real markers; no entity or camera needed.
		const auto [w,h]=xdraw::viewport_size();
		if(w<=0 || h<=0) return;
		const auto center=indicator_layout::offscreen(w,h,angle,cfg.offscreen_radius_x.value,
			cfg.offscreen_radius_y.value,cfg.offscreen_size.value,cfg.arrow_height.value);
		auto& list=xdraw::get(xdraw::layer::middle);
		// draw_world runs inside begin_window: its middle-layer clip is still active.
		// The preview is in viewport coordinates, so override (not intersect) that
		// clip for this draw only. Glow has its own draw list and must match it.
		auto& glow=xdraw::get_glow(xdraw::layer::middle);
		list.push_clip_absolute(0,0,static_cast<float>(w),static_cast<float>(h));
		glow.push_clip_absolute(0,0,static_cast<float>(w),static_cast<float>(h));
		// chips de dano/distancia com valores de exemplo
		const int self=cfg.damage_self.value && !effect?23:-1;
		const int enemy=cfg.damage_enemy.value && !effect?57:-1;
		add_indicator(list,center.x,center.y,angle,true,0.62f,1,false,cfg,"smokegrenade",effect?11.2f:1.2f,self,enemy,effect,true,0,18.0f);
		// legenda no lado oposto da seta, longe dos chips
		if(std::sin(angle)<=0.55f) {
			xdraw::push_font(rendering::g_hud_fonts.medium[rendering::fonts::size::petite]);
			const auto [tw,th]=xdraw::measure_text("Preview");
			const bool chips=(cfg.timer.value || (effect && cfg.effect_timer.value)) || self>0 || enemy>=0 || cfg.show_distance.value;
			const float below=chips?44.0f:12.0f;
			list.text(std::floor(center.x-tw*.5f),std::floor(center.y+std::clamp(cfg.offscreen_size.value,12.0f,32.0f)+below),
				"Preview",{190,199,219,255},xdraw::text_style::shadowed);
			xdraw::pop_font();
		}
		glow.pop_clip();
		list.pop_clip();
	}

	void overlay::add_indicator( xdraw::draw_list& draw_list, float cx, float cy, float dir_angle, bool has_arrow, float timer_frac, float alpha, bool is_fire, const settings::esp::projectile::overlay::indicator::group& cfg, const char* icon, float seconds, int self_damage, int enemy_damage, bool effect, bool estimated, int flags, float meters )
	{
		if ( alpha <= 0.0f || !std::isfinite( cx ) || !std::isfinite( cy ) )
		{
			return;
		}

		// Um "Timer" so vale pro voo e pro efeito (fogo/fumaca); effect_timer
		// continua valendo pra configs antigas que so ligavam o do efeito.
		const bool show_timer=cfg.timer.value || (effect && cfg.effect_timer.value);
		draw_styled(draw_list,cx,cy,dir_angle,has_arrow,timer_frac,alpha,is_fire,cfg,icon,seconds,self_damage,enemy_damage,
			show_timer,estimated,(flags&k_self_lethal)!=0,(flags&k_enemy_lethal)!=0,meters);
	}

}
