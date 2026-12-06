#pragma once

// World theme (world visuals > scene > "world theme", 2026-10-14): popup do
// checkbox. Duas abas:
//   themes - PREVIEW grande do tema (o do mouse, senao o escolhido) + grade de
//            cards (chao | parede) + shuffle / random each map;
//   custom - chao e parede escolhidos separadamente entre todas as superficies
//            dos temas (grade quadrada; "floor"/"walls" diz qual esta editando).
// Miniaturas em world_theme_thumbs.hpp (geradas do pak01 por
// tools/world_themes/gen_themes.py). Clicar aplica na hora (liga o checkbox).

#include <core/settings.hpp>
#include <core/features/world/world_theme.hpp>
#include "world_theme_thumbs.hpp"

namespace rendering::world_theme_picker {

	namespace wt = features::world::world_theme;

	inline constexpr int k_count = static_cast< int >( wt::k_themes.size( ) );
	inline constexpr int k_surface_count = static_cast< int >( wt::k_surfaces.size( ) );
	static_assert( std::size( world_theme_thumbs::k_thumbs ) == wt::k_themes.size( ), "rode tools/world_themes/gen_themes.py" );
	static_assert( std::size( world_theme_thumbs::k_surface_thumbs ) == wt::k_surfaces.size( ), "rode tools/world_themes/gen_themes.py" );

	using srv_list = std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>>;
	inline srv_list g_theme_srv{};
	inline srv_list g_surface_srv{};
	inline bool g_loaded{};
	inline float g_theme_scroll{};
	inline float g_surface_scroll{};
	inline int g_hovered_theme{ -1 };
	inline int g_hovered_surface{ -1 };
	inline int g_slot{};                 // custom: 0 editando o chao, 1 as paredes

	inline void load_thumbs( )
	{
		if ( g_loaded )
			return;
		g_loaded = true;
		const auto load = [ ]( srv_list& out, std::span<const std::span<const std::uint8_t>> blobs )
			{
				out.resize( blobs.size( ) );
				for ( std::size_t i = 0; i < blobs.size( ); ++i )
					out[ i ] = xdraw::load_texture( std::span<const std::byte>{ reinterpret_cast< const std::byte* >( blobs[ i ].data( ) ), blobs[ i ].size( ) } );
			};
		load( g_theme_srv, world_theme_thumbs::k_thumbs );
		load( g_surface_srv, world_theme_thumbs::k_surface_thumbs );
	}

	inline ID3D11ShaderResourceView* theme_thumb( int index )
	{
		load_thumbs( );
		return index >= 0 && index < k_count ? g_theme_srv[ index ].Get( ) : nullptr;
	}

	inline ID3D11ShaderResourceView* surface_thumb( int index )
	{
		load_thumbs( );
		return index >= 0 && index < k_surface_count ? g_surface_srv[ index ].Get( ) : nullptr;
	}

	[[nodiscard]] inline int random_index( int count, int avoid )
	{
		auto seed = static_cast< std::uint64_t >( std::chrono::steady_clock::now( ).time_since_epoch( ).count( ) );
		seed ^= seed >> 29;
		seed *= 0xBF58476D1CE4E5B9ull;
		seed ^= seed >> 32;
		auto next = static_cast< int >( seed % static_cast< std::uint64_t >( count ) );
		return next == avoid ? ( next + 1 ) % count : next;
	}

	inline float chip( xdraw::draw_list& dl, float x, float y, std::string_view text, xdraw::color col )
	{
		const auto [tw, th] = xdraw::measure_text( text );
		dl.rect_filled( x, y, tw + 10.0f, th + 4.0f, xdraw::color{ 0, 0, 0, 160 }, xdraw::corner_radius{ 3.0f } );
		dl.text( x + 5.0f, y + 2.0f, text, col );
		return tw + 10.0f;
	}

	// Preview grande. Tema: a miniatura pronta (chao | parede, com tint). Custom:
	// as duas superficies lado a lado (recorte do quadrado).
	inline void draw_preview( ID3D11ShaderResourceView* whole, ID3D11ShaderResourceView* floor, ID3D11ShaderResourceView* wall,
		std::string_view name, bool hovering, std::string_view floor_label, std::string_view wall_label )
	{
		auto& c = xui::ctx( );
		auto& dl = xui::draw::current( );
		const auto w = xui::layout::avail( ).first;
		const auto r = xui::layout::item( w, std::floor( w * 0.34f ) );
		const auto half = std::floor( r.w * 0.5f );
		if ( whole )
			dl.image( r.x, r.y, r.w, r.h, whole, xdraw::corner_radius{ 5.0f } );
		else if ( floor || wall )
		{
			const auto v0 = 0.5f - 0.5f * r.h / half * 0.5f;
			const auto v1 = 1.0f - v0;
			dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_elevated, xdraw::corner_radius{ 5.0f } );
			if ( floor ) dl.image_uv( r.x, r.y, half, r.h, floor, 0.0f, v0, 1.0f, v1 );
			if ( wall ) dl.image_uv( r.x + half, r.y, r.w - half, r.h, wall, 0.0f, v0, 1.0f, v1 );
			dl.line( r.x + half, r.y, r.x + half, r.bottom( ), xdraw::color{ 18, 18, 22, 255 }, 2.0f );
		}
		else
			dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_elevated, xdraw::corner_radius{ 5.0f } );
		dl.rect( r.x, r.y, r.w, r.h, hovering ? tokens::col_text.alpha( 120 ) : c.style.accent, xdraw::corner_radius{ 5.0f } );

		const auto [lw, lh] = xdraw::measure_text( "walls" );
		(void) lw;
		const xdraw::color label_col{ 255, 255, 255, 220 };
		chip( dl, r.x + 6.0f, r.y + 6.0f, floor_label, label_col );
		chip( dl, r.x + half + 6.0f, r.y + 6.0f, wall_label, label_col );
		if ( !name.empty( ) )
			chip( dl, r.x + 6.0f, r.bottom( ) - lh - 10.0f, name, hovering ? tokens::col_text : c.style.accent );
	}

	// Grade com rolagem propria (mesmo padrao do shader_sky_picker). Devolve o
	// indice clicado (-1 = nenhum); `hovered` recebe o do mouse.
	template < typename Thumb, typename Name >
	[[nodiscard]] inline int draw_grid( int count, int cols, float aspect, float view_max, float& scroll, int selected, int& hovered,
		Thumb&& thumb, Name&& name )
	{
		auto& c = xui::ctx( );
		auto& input = c.input;
		auto& dl = xui::draw::current( );

		constexpr auto k_gap = 6.0f;
		constexpr auto k_label_h = 15.0f;
		const auto width = xui::layout::avail( ).first;
		const auto cell_w = std::floor( ( width - 8.0f - k_gap * ( cols - 1 ) ) / cols );
		const auto cell_h = std::floor( cell_w * aspect );
		const auto row_h = cell_h + k_label_h + k_gap;
		const auto rows = ( count + cols - 1 ) / cols;
		const auto content_h = rows * row_h;
		const auto view_h = std::min( view_max, content_h );
		const auto view = xui::layout::item( width, view_h );
		const auto max_scroll = std::max( 0.0f, content_h - view_h );

		const auto view_hovered = !c.overlay_blocking( ) && input.in_rect( view );
		if ( view_hovered && input.scroll_delta != 0.0f && max_scroll > 0.0f )
		{
			scroll -= input.scroll_delta * row_h * 0.6f;
			input.scroll_delta = 0.0f;
		}
		scroll = std::clamp( scroll, 0.0f, max_scroll );

		int clicked = -1;
		hovered = -1;
		dl.push_clip( view.x, view.y, view.w, view.h );
		for ( int k = 0; k < count; ++k )
		{
			const auto card = xui::rect{ view.x + ( k % cols ) * ( cell_w + k_gap ), view.y + ( k / cols ) * row_h - scroll, cell_w, cell_h };
			if ( card.bottom( ) + k_label_h < view.y || card.y > view.bottom( ) )
				continue;
			const auto hit = xui::rect{ card.x, card.y, card.w, card.h + k_label_h };
			const auto is_hovered = view_hovered && input.in_rect( hit );
			const auto is_sel = k == selected;
			if ( is_hovered )
				hovered = k;

			if ( const auto srv = thumb( k ) )
				dl.image( card.x, card.y, card.w, card.h, srv, xdraw::corner_radius{ 4.0f } );
			else
				dl.rect_filled( card.x, card.y, card.w, card.h, tokens::col_elevated, xdraw::corner_radius{ 4.0f } );
			if ( is_hovered && !is_sel )
				dl.rect_filled( card.x, card.y, card.w, card.h, xdraw::color{ 255, 255, 255, 18 }, xdraw::corner_radius{ 4.0f } );
			const auto border = is_sel ? c.style.accent : is_hovered ? tokens::col_text : tokens::col_text_dim.alpha( 60 );
			dl.rect( card.x, card.y, card.w, card.h, border, xdraw::corner_radius{ 4.0f }, is_sel ? 2.0f : 1.0f );

			// nomes vem de tabela constexpr: o string_view do truncate segue valido
			const auto label = xui::truncate( name( k ), cell_w );
			dl.text( std::floor( card.x + 1.0f ), std::floor( card.bottom( ) + 1.0f ), label,
				is_sel ? c.style.accent : is_hovered ? tokens::col_text : tokens::col_text_dim );

			if ( is_hovered && input.mouse_clicked )
				clicked = k;
		}
		dl.pop_clip( );

		if ( max_scroll > 0.0f )
		{
			const auto track = xui::rect{ view.right( ) - 3.0f, view.y, 3.0f, view.h };
			const auto bar_h = std::max( 24.0f, view.h * ( view_h / content_h ) );
			const auto bar_y = track.y + ( track.h - bar_h ) * ( scroll / max_scroll );
			dl.rect_filled( track.x, track.y, track.w, track.h, tokens::col_text_dim.alpha( 30 ), xdraw::corner_radius{ 1.5f } );
			dl.rect_filled( track.x, bar_y, track.w, bar_h, tokens::col_text.alpha( 140 ), xdraw::corner_radius{ 1.5f } );
		}
		return clicked;
	}

	inline void draw_themes( settings::world::scene& scene )
	{
		const auto selected = scene.world_theme.value ? scene.world_theme_index.value : -1;
		// preview do frame anterior: o hover so e conhecido depois da grade
		const auto shown = g_hovered_theme >= 0 ? g_hovered_theme : scene.world_theme_index.value;
		draw_preview( theme_thumb( shown ), nullptr, nullptr, wt::k_themes[ static_cast< std::size_t >( shown ) ].name,
			g_hovered_theme >= 0, "floor", "walls" );

		const auto clicked = draw_grid( k_count, 3, 0.5f, 204.0f, g_theme_scroll, selected, g_hovered_theme,
			[ ]( int k ) { return theme_thumb( k ); }, [ ]( int k ) { return std::string_view{ wt::k_themes[ k ].name }; } );
		if ( clicked >= 0 )
		{
			scene.world_theme_index.value = clicked;
			scene.world_theme.value = true;
		}

		if ( xui::button( "shuffle##wtheme", 200.0f, 22.0f ) )
		{
			scene.world_theme_index.value = random_index( k_count, scene.world_theme_index.value );
			scene.world_theme.value = true;
			// leva a grade ate o sorteado
			g_theme_scroll = std::max( 0.0f, static_cast< float >( scene.world_theme_index.value / 3 - 1 ) * 60.0f );
		}
		xui::checkbox( "random each map##wtheme", scene.world_theme_random );
	}

	inline void draw_custom( settings::world::scene& scene )
	{
		auto& floor = scene.world_theme_floor.value;
		auto& wall = scene.world_theme_wall.value;
		floor = std::clamp( floor, 0, k_surface_count - 1 );
		wall = std::clamp( wall, 0, k_surface_count - 1 );

		// o slot editado mostra o do mouse; o outro, o escolhido
		const auto shown_floor = g_slot == 0 && g_hovered_surface >= 0 ? g_hovered_surface : floor;
		const auto shown_wall = g_slot == 1 && g_hovered_surface >= 0 ? g_hovered_surface : wall;
		draw_preview( nullptr, surface_thumb( shown_floor ), surface_thumb( shown_wall ), {}, g_hovered_surface >= 0,
			wt::k_surfaces[ static_cast< std::size_t >( shown_floor ) ].name, wt::k_surfaces[ static_cast< std::size_t >( shown_wall ) ].name );

		constexpr const char* k_slots[ ]{ "edit floor", "edit walls" };
		xui::segmented( "##wtheme_slot", g_slot, k_slots, 2, 22.0f );

		auto& target = g_slot == 0 ? floor : wall;
		const auto clicked = draw_grid( k_surface_count, 4, 1.0f, 196.0f, g_surface_scroll, target, g_hovered_surface,
			[ ]( int k ) { return surface_thumb( k ); }, [ ]( int k ) { return std::string_view{ wt::k_surfaces[ k ].name }; } );
		if ( clicked >= 0 )
		{
			target = clicked;
			scene.world_theme.value = true;
		}

		if ( xui::button( "swap floor / walls##wtheme", 200.0f, 22.0f ) )
			std::swap( floor, wall );
		if ( xui::button( "randomize##wtheme", 200.0f, 22.0f ) )
		{
			floor = random_index( k_surface_count, floor );
			wall = random_index( k_surface_count, wall == floor ? -1 : wall );
			scene.world_theme.value = true;
		}
	}

	// Corpo do popup do checkbox (menu.world.cpp).
	inline void draw( settings::world::scene& scene )
	{
		scene.world_theme_index.value = std::clamp( scene.world_theme_index.value, 0, k_count - 1 );
		auto& mode = scene.world_theme_mode.value;
		mode = std::clamp( mode, 0, 1 );
		const auto before = mode;
		constexpr const char* k_modes[ ]{ "themes", "custom" };
		xui::segmented( "##wtheme_mode", mode, k_modes, 2, 22.0f );
		if ( before == 0 && mode == 1 )
		{
			// custom comeca do tema atual: ajustar uma superficie sem perder a outra
			const auto& t = wt::k_themes[ static_cast< std::size_t >( scene.world_theme_index.value ) ];
			scene.world_theme_floor.value = t.floor;
			scene.world_theme_wall.value = t.wall;
		}
		if ( before != mode )
			g_hovered_theme = g_hovered_surface = -1;

		if ( mode == 0 )
			draw_themes( scene );
		else
			draw_custom( scene );

		constexpr const char* k_apply[ ]{ "floors", "floors + walls", "everything" };
		scene.world_theme_apply.value = std::clamp( scene.world_theme_apply.value, 0, 2 );
		xui::combo( "apply to##wtheme", scene.world_theme_apply.value, k_apply, 3 );
		xui::slider_float( "texture scale##wtheme", scene.world_theme_scale.value, 0.25f, 4.0f, "%.2fx" );
		xui::slider_float( "brightness##wtheme", scene.world_theme_brightness.value, 0.2f, 2.0f, "%.2fx" );
		xui::color_picker( "tint##wtheme", scene.world_theme_tint, 0.0f, false );
		if ( xui::button( "reset##wtheme", 200.0f, 22.0f ) )
		{
			scene.world_theme_scale.value = 1.0f;
			scene.world_theme_brightness.value = 1.0f;
			scene.world_theme_tint.value = xdraw::color{ 255, 255, 255, 255 };
		}

		if ( scene.world_theme.value )
		{
			const auto st = wt::status( );
			const auto line = st.loading ? std::string( "loading textures..." )
				: std::format( "{} / {} surfaces", st.ready, st.surfaces );
			xui::text( line, xdraw::color{ 150, 160, 185, 255 } );
		}
	}

} // namespace rendering::world_theme_picker
