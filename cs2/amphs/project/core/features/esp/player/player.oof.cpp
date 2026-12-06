#include <pch/pch.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "../oof_shapes.hpp"
#include <core/rendering/hud_fonts.hpp>

// Desenho do OOF de player (sem entidade): o jogo (add_oof_arrow) e o preview
// do menu chamam daqui. Tambem entra no AmphsPreview.
namespace features::esp::player {
	namespace {

		// Corta em byte de inicio de codepoint (nick UTF-8 nao pode quebrar no meio).
		std::string_view clip_name( std::string_view name, std::size_t max_bytes )
		{
			if ( name.size( ) <= max_bytes ) return name;
			auto cut = max_bytes;
			while ( cut > 0 && ( static_cast<unsigned char>( name[ cut ] ) & 0xC0 ) == 0x80 ) --cut;
			return name.substr( 0, cut );
		}
	}

	// Um OOF inteiro (seta + glow + info). Mesmo codigo pro jogo e pro preview do menu.
	void draw_oof( xdraw::draw_list& list, xdraw::draw_list& glow, const settings::esp::player::overlay::oof_arrow& cfg, const oof_sample& s )
	{
		namespace shapes = features::esp::oof_shapes;
		const auto [vw, vh] = xdraw::viewport_size( );
		const float w = static_cast<float>( vw ), h = static_cast<float>( vh );
		if ( w <= 0.0f || h <= 0.0f || s.alpha <= 0.005f || !std::isfinite( s.angle ) ) return;
		const float cx = w * 0.5f, cy = h * 0.5f;
		const float dist = std::max( 0.0f, s.distance );

		float scale = 1.0f;
		if ( cfg.distance_scale.value > 0.0f )
		{
			// 0 m = 1.3x, 40 m+ = 0.75x
			const float t = std::clamp( dist / 40.0f, 0.0f, 1.0f );
			scale = 1.0f + ( 0.3f - 0.55f * t ) * std::clamp( cfg.distance_scale.value, 0.0f, 1.0f );
		}
		float alpha = s.alpha;
		if ( cfg.distance_fade.value > 0.0f )
		{
			const float t = std::clamp( dist / std::max( 1.0f, cfg.fade_distance.value ), 0.0f, 1.0f );
			alpha *= 1.0f - 0.8f * t * std::clamp( cfg.distance_fade.value, 0.0f, 1.0f );
		}
		if ( cfg.pulse.value && s.visible )
			alpha *= 0.65f + 0.35f * ( 0.5f + 0.5f * std::sin( shapes::seconds_now( ) * 7.0f ) );

		auto base = s.visible ? cfg.visible_color.value : cfg.occluded_color.value;
		if ( cfg.color_mode.value == 1 ) base = shapes::health_color( s.health, base );
		const auto fill = shapes::fade( base, alpha );
		const auto outline = shapes::fade( cfg.outline_color.value, alpha );
		const float ow = std::clamp( cfg.outline.value, 0.0f, 4.0f );
		const float width = std::max( 4.0f, cfg.width.value * scale );
		const float len = std::max( 4.0f, cfg.height.value * scale );
		const float thick = std::clamp( cfg.thickness.value * scale, 1.0f, 10.0f );
		const float rx = std::max( 20.0f, std::min( cfg.radius_x.value, w * 0.5f - len - 8.0f ) );
		const float ry = std::max( 20.0f, std::min( cfg.radius_y.value, h * 0.5f - len - 8.0f ) );
		const float fx = std::cos( s.angle ), fy = std::sin( s.angle );
		const int style = shapes::clamp_pointer( cfg.style.value );
		const auto glow_col = shapes::fade( base, alpha * cfg.glow_strength.value );

		const float tip_x = cx + fx * rx, tip_y = cy + fy * ry;
		// quanto a forma ocupa da ponta pra dentro (a info comeca depois)
		float inner = len;
		if ( style == shapes::arc )
		{
			shapes::draw_arc( list, cx, cy, rx, ry, s.angle, width * 2.4f, thick, len * 0.45f, fill, outline, ow );
			if ( cfg.glow.value ) shapes::draw_arc( glow, cx, cy, rx, ry, s.angle, width * 2.4f, thick, len * 0.45f, glow_col, {}, 0.0f, true );
			inner = thick * 0.5f;
		}
		else
		{
			const shapes::pointer p{ tip_x, tip_y, s.angle, width, len, thick, fill, outline, ow };
			shapes::draw_pointer( list, style, p );
			if ( cfg.glow.value )
			{
				auto g = p;
				g.fill = glow_col;
				shapes::draw_pointer( glow, style, g, true );
			}
			if ( style == shapes::double_chevron ) inner = len * 1.55f + thick;
			else if ( style == shapes::chevron ) inner = len + thick * 0.5f;
			else if ( style == shapes::bubble )
			{
				const auto [bx, by, br] = shapes::bubble_center( p );
				inner = len * 0.45f + br * 2.0f;
				// vida como anel dentro da bolha
				if ( cfg.info_health.value )
				{
					constexpr int k_segs = 20;
					const float frac = std::clamp( s.health / 100.0f, 0.0f, 1.0f );
					const float rr = br * 0.58f;
					std::array<float, ( k_segs + 1 ) * 2> pts{};
					for ( int i = 0; i <= k_segs; ++i )
					{
						const float a = -std::numbers::pi_v<float> * 0.5f + std::numbers::pi_v<float> * 2.0f * frac * i / k_segs;
						pts[ i * 2 ] = bx + std::cos( a ) * rr;
						pts[ i * 2 + 1 ] = by + std::sin( a ) * rr;
					}
					list.circle( bx, by, rr, shapes::fade( { 0, 0, 0, 120 }, alpha ), 1.5f );
					if ( frac > 0.01f ) list.polyline( pts, shapes::fade( shapes::health_color( s.health, { 255, 255, 255, 255 } ), alpha ), false, 1.5f );
				}
			}
		}

		// info (nome / distancia / vida) do lado de dentro da seta
		const bool show_health_text = cfg.info_health.value && style != shapes::bubble;
		if ( !cfg.info_name.value && !cfg.info_distance.value && !show_health_text ) return;
		xdraw::push_font( rendering::g_hud_fonts.medium[ rendering::fonts::size::petite ] );
		const auto name = cfg.info_name.value ? clip_name( s.name, 18 ) : std::string_view{};
		const auto dist_text = cfg.info_distance.value ? std::format( "{:.0f}m", dist ) : std::string{};
		const auto hp_text = show_health_text ? std::format( "{}hp", std::max( 0, s.health ) ) : std::string{};
		constexpr float k_gap = 5.0f;
		const auto [nw, nh] = name.empty( ) ? std::pair{ 0.0f, 0.0f } : xdraw::measure_text( name );
		const auto [dw, dh] = dist_text.empty( ) ? std::pair{ 0.0f, 0.0f } : xdraw::measure_text( dist_text );
		const auto [hw, hh] = hp_text.empty( ) ? std::pair{ 0.0f, 0.0f } : xdraw::measure_text( hp_text );
		const float line2_w = dw + hw + ( dw > 0.0f && hw > 0.0f ? k_gap : 0.0f );
		const float line2_h = std::max( dh, hh );
		const float bw = std::max( nw, line2_w );
		const float bh = nh + line2_h + ( nh > 0.0f && line2_h > 0.0f ? 1.0f : 0.0f );
		const float d = inner + 6.0f + 0.5f * ( std::fabs( fx ) * bw + std::fabs( fy ) * bh );
		const float ax = tip_x - fx * d, ay = tip_y - fy * d;
		const auto info_col = shapes::fade( cfg.info_color.value, alpha );
		float y = std::floor( ay - bh * 0.5f );
		if ( !name.empty( ) )
		{
			list.text( std::floor( ax - nw * 0.5f ), y, name, info_col, xdraw::text_style::shadowed );
			y += nh + 1.0f;
		}
		float x = std::floor( ax - line2_w * 0.5f );
		if ( !dist_text.empty( ) )
		{
			list.text( x, y, dist_text, shapes::fade( info_col, 0.75f ), xdraw::text_style::shadowed );
			x += dw + k_gap;
		}
		if ( !hp_text.empty( ) )
			list.text( x, y, hp_text, shapes::fade( shapes::health_color( s.health, cfg.info_color.value ), alpha ), xdraw::text_style::shadowed );
		xdraw::pop_font( );
	}

	void overlay::draw_oof_preview( const settings::esp::player::overlay::oof_arrow& cfg )
	{
		const auto [w, h] = xdraw::viewport_size( );
		if ( w <= 0 || h <= 0 ) return;
		// Mesmo esquema do preview de granada: viewport inteira, sobrescreve o clip da janela.
		auto& list = xdraw::get( xdraw::layer::middle );
		auto& glow = xdraw::get_glow( xdraw::layer::middle );
		list.push_clip_absolute( 0, 0, static_cast<float>( w ), static_cast<float>( h ) );
		glow.push_clip_absolute( 0, 0, static_cast<float>( w ), static_cast<float>( h ) );
		const float t = oof_shapes::seconds_now( );
		const oof_sample samples[ ]{
			{ -2.35f + 0.35f * std::sin( t * 0.9f ), 1.0f, 6.0f, 92, true, "visible" },
			{ 0.45f + 0.25f * std::sin( t * 0.6f + 1.0f ), 1.0f, 22.0f, 47, false, "occluded" },
			{ 2.05f, 1.0f, 55.0f, 14, false, "far away" },
		};
		for ( const auto& s : samples ) draw_oof( list, glow, cfg, s );
		glow.pop_clip( );
		list.pop_clip( );
	}
}
