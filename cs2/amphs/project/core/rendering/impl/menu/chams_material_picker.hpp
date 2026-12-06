#pragma once

// Seletor de material dos popups de chams (player, viewmodel, item, world).
//
// Tres blocos dentro do popup:
//   "material"          -> so os materiais estaticos embutidos (a lista fixa);
//   "animated / custom" -> "off" + pack animado + presets do usuario
//                          (visuals > materials);
//   "shader"            -> os ceus/materiais fx do shader sky direto (10-11): abre um
//                          popup proprio com a grade de cards; a engrenagem do card
//                          abre os ajustes daquele shader (settings::g_shader_tunes).
// O valor e um so (cham_ids): escolher um preset/shader sobrepoe o estatico; "off"
// volta pro ultimo estatico usado naquela linha. Assim os presets nao poluem
// a lista fixa.
//
// O popup de shaders NAO e aninhado (o xui nao empilha popups): a linha "shader"
// fecha o popup do chams e abre "##chams_shader_picker", desenhado uma vez por frame
// por draw_shader_popup( ) (menu.core.cpp, dentro da janela do menu).

#include <core/settings.hpp>
#include <core/systems/material_presets.hpp>
#include <core/features/world/shader_materials_table.hpp>
#include <core/features/world/sky_shader.hpp>

namespace rendering::chams_picker {

	// Os combos do xui guardam o PONTEIRO do indice enquanto o overlay esta
	// aberto: indices vivem em mapas estaticos por id do combo.
	inline std::unordered_map<std::uintptr_t, int> g_static_index{};
	inline std::unordered_map<std::uintptr_t, int> g_preset_index{};
	inline std::unordered_map<std::uintptr_t, settings::esp::cham_ids> g_last_static{};

	namespace shader_ui {
		namespace sm = features::world::shader_materials;

		inline constexpr const char* k_popup{ "##chams_shader_picker" };
		inline constexpr float k_popup_w{ 300.0f };

		// valor do chams que o popup edita (storage estatico das settings: estavel)
		inline settings::esp::cham_ids* g_target{};
		inline settings::esp::cham_ids g_target_fallback{};   // "none" volta pra esse
		inline xui::rect g_anchor{};
		inline int g_settings_slot{ -1 };                      // >= 0: mostrando os ajustes desse shader
		// Abre no frame SEGUINTE ao clique, com o botao ja solto: aberto no mesmo frame o
		// popup novo fechava na hora no jogo (validado 10-11: so a versao adiada abria).
		inline bool g_open_pending{};
		inline int g_category{};                               // 0 skies, 1 fx
		inline float g_scroll{};
		inline std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> g_thumbs{};

		inline ID3D11ShaderResourceView* thumb( int slot )
		{
			if ( g_thumbs.empty( ) )
			{
				g_thumbs.resize( sm::k_slot_count );
				for ( int i = 0; i < sm::k_slot_count; ++i )
				{
					const auto& t = sm::k_slots[ i ].thumb;
					g_thumbs[ i ] = xdraw::load_texture( std::span<const std::byte>{ reinterpret_cast< const std::byte* >( t.data( ) ), t.size( ) } );
				}
			}
			return slot >= 0 && slot < static_cast< int >( g_thumbs.size( ) ) ? g_thumbs[ slot ].Get( ) : nullptr;
		}

		// textura ao vivo (animada, sky_shader::live_texture) com a miniatura de reserva.
		// Ao vivo so onde importa (selecionado / hover / ajustes): cada uma custa um render.
		inline ID3D11ShaderResourceView* card_texture( int slot, bool live )
		{
			if ( live )
			{
				if ( const auto srv = features::world::sky_shader::live_texture( slot ) )
					return srv;
			}
			return thumb( slot );
		}

		// engrenagem desenhada (a fonte do menu nao tem o glifo)
		inline void draw_gear( xdraw::draw_list& dl, float cx, float cy, float r, xdraw::color col, xdraw::color hole )
		{
			for ( int i = 0; i < 8; ++i )
			{
				const auto a = static_cast< float >( i ) * std::numbers::pi_v<float> / 4.0f;
				dl.line( cx + std::cos( a ) * r * 0.55f, cy + std::sin( a ) * r * 0.55f, cx + std::cos( a ) * r * 1.15f, cy + std::sin( a ) * r * 1.15f, col, 2.0f );
			}
			dl.circle_filled( cx, cy, r * 0.8f, col );
			dl.circle_filled( cx, cy, r * 0.35f, hole );
		}

		// popup das settings de um shader: os widgets editam uma copia e gravam se mudou
		inline void draw_settings( int slot )
		{
			static int synced{ -1 };
			static settings::shader_tune edit{};
			static xdraw::color light{}, dark{};
			const auto stored = settings::g_shader_tunes.tunes.get( slot );
			if ( synced != slot || ( stored != edit && !xui::ctx( ).input.mouse_down ) )
			{
				synced = slot;
				edit = stored;
				light = xdraw::color{ edit.light };
				dark = xdraw::color{ edit.dark };
			}

			if ( xui::button( "< shaders##shpk_back", 96.0f, 22.0f ) )
			{
				g_settings_slot = -1;
				return;
			}
			xui::layout::same_line( );
			if ( xui::button( "reset##shpk_reset", 70.0f, 22.0f ) )
			{
				edit = {};
				light = xdraw::color{ edit.light };
				dark = xdraw::color{ edit.dark };
			}
			xui::layout::new_line( );
			{
				// preview ao vivo do shader (speed/intensidade/cores aplicam aqui na hora)
				const auto w = xui::layout::avail( ).first;
				const auto square = sm::k_slots[ slot ].square;
				const auto r = xui::layout::item( w, std::floor( square ? w * 0.5f : w * 0.5f ) );
				auto& dl = xui::draw::current( );
				if ( const auto srv = card_texture( slot, true ) )
				{
					// material: recorte quadrado no meio (2:1 caberia esticado)
					if ( square )
						dl.image_uv( r.x, r.y, r.w, r.h, srv, 0.0f, 0.25f, 1.0f, 0.75f );
					else
						dl.image( r.x, r.y, r.w, r.h, srv, xdraw::corner_radius{ 4.0f } );
				}
				dl.rect( r.x, r.y, r.w, r.h, tokens::col_text_dim.alpha( 60 ), xdraw::corner_radius{ 4.0f } );
			}

			{
				// fill = cobre o modelo inteiro (troca de PS no draw): fixo (preso na arma) ou
				// visto pela camera; model texture = segue a UV da malha
				static constexpr const char* k_modes[ ]{ "fill - fixed", "fill - sky view", "model texture (uv)" };
				static int mode{};
				const auto mode_id = xui::make_id( "mapping##shpk" );
				if ( !xui::overlays::find( mode_id ) )
					mode = !edit.fill ? 2 : edit.fill_mode == 1 ? 0 : 1;
				if ( xui::combo( "mapping##shpk", mode, k_modes, 3 ) && mode >= 0 && mode <= 2 )
				{
					edit.fill = mode != 2;
					edit.fill_mode = mode == 0 ? 1 : 0;
				}
			}
			xui::slider_float( "speed##shpk", edit.speed, 0.0f, 4.0f, "%.2f" );
			xui::slider_float( "scale##shpk", edit.scale, 0.25f, 8.0f, "%.2f" );
			xui::slider_float( "intensity##shpk", edit.intensity, 0.0f, 3.0f, "%.2f" );
			xui::slider_float( "rotation##shpk", edit.rotation, -180.0f, 180.0f, "%.0f deg" );
			xui::slider_float( "flow##shpk", edit.flow, 0.0f, 2.0f, "%.2f" );
			xui::slider_float( "flow angle##shpk", edit.flow_angle, -180.0f, 180.0f, "%.0f" );
			if ( edit.fill )
			{
				xui::slider_float( "position x##shpk", edit.offset_x, -1.0f, 1.0f, "%.2f" );
				xui::slider_float( "position y##shpk", edit.offset_y, -1.0f, 1.0f, "%.2f" );
				xui::slider_float( "edge##shpk", edit.edge, 0.0f, 2.0f, "%.2f" );
				xui::slider_float( "detail##shpk", edit.detail, 0.0f, 1.0f, "%.2f" );
				static xdraw::color edge_col{};
				static int edge_synced{ -1 };
				if ( edge_synced != slot || ( ( edge_col.val | 0xFF000000u ) != ( edit.edge_color | 0xFF000000u ) && !xui::ctx( ).input.mouse_down ) )
				{
					edge_synced = slot;
					edge_col = xdraw::color{ edit.edge_color };
				}
				xui::color_picker( "edge color##shpk", edge_col, 0.0f, false );
				edit.edge_color = edge_col.val | 0xFF000000u;
			}
			xui::color_picker( "light color##shpk", light, 0.0f, false );
			xui::color_picker( "dark color##shpk", dark, 0.0f, false );
			edit.light = light.val | 0xFF000000u;
			edit.dark = dark.val | 0xFF000000u;
			xui::text( "applies everywhere this shader is used", tokens::col_text_dim );

			if ( edit != stored )
				settings::g_shader_tunes.tunes.set( slot, edit );
		}

		inline void draw_grid( )
		{
			auto& c = xui::ctx( );
			auto& input = c.input;
			const auto current = g_target && settings::esp::is_shader_cham( *g_target ) ? settings::esp::shader_cham_slot( *g_target ) : -1;

			// none / skies / fx
			{
				const auto bw = xui::layout::item_width( 3 );
				if ( xui::button( "none##shpk_none", bw, 22.0f ) && g_target && current >= 0 )
					*g_target = g_target_fallback;
				xui::layout::same_line( );
				if ( xui::button( g_category == 0 ? "> skies##shpk_c0" : "skies##shpk_c0", bw, 22.0f ) && g_category != 0 )
				{
					g_category = 0;
					g_scroll = 0.0f;
				}
				xui::layout::same_line( );
				if ( xui::button( g_category == 1 ? "> fx##shpk_c1" : "fx##shpk_c1", bw, 22.0f ) && g_category != 1 )
				{
					g_category = 1;
					g_scroll = 0.0f;
				}
				xui::layout::new_line( );
			}

			int shown[ sm::k_slot_count ]{};
			int shown_count{};
			for ( int i = 0; i < sm::k_slot_count; ++i )
			{
				if ( ( sm::k_slots[ i ].square ? 1 : 0 ) == g_category )
					shown[ shown_count++ ] = i;
			}

			// 2 colunas de cards (igual a referencia), viewport e rolagem proprios
			constexpr int k_cols = 2;
			constexpr auto k_gap = 8.0f;
			constexpr auto k_view_h = 300.0f;
			const auto width = xui::layout::avail( ).first;
			const auto view = xui::layout::item( width, k_view_h );
			const auto cell_w = std::floor( ( width - 8.0f - k_gap * ( k_cols - 1 ) ) / k_cols );
			const auto cell_h = std::floor( cell_w * 0.58f );
			const auto row_h = cell_h + 16.0f + k_gap;
			const auto rows = ( shown_count + k_cols - 1 ) / k_cols;
			const auto content_h = rows * row_h;
			const auto max_scroll = std::max( 0.0f, content_h - k_view_h );

			// um overlay por cima (combo/cor aberto dentro do popup) engole o mouse
			const auto view_hovered = !c.overlay_blocking( ) && input.in_rect( view );
			if ( view_hovered && input.scroll_delta != 0.0f )
			{
				g_scroll -= input.scroll_delta * row_h * 0.6f;
				input.scroll_delta = 0.0f;
			}
			g_scroll = std::clamp( g_scroll, 0.0f, max_scroll );

			auto& dl = xui::draw::current( );
			dl.push_clip( view.x, view.y, view.w, view.h );
			for ( int k = 0; k < shown_count; ++k )
			{
				const auto i = shown[ k ];
				const auto card = xui::rect{ view.x + ( k % k_cols ) * ( cell_w + k_gap ), view.y + ( k / k_cols ) * row_h - g_scroll, cell_w, cell_h };
				if ( card.bottom( ) + 16.0f < view.y || card.y > view.bottom( ) )
					continue;
				const auto gear = xui::rect{ card.right( ) - 18.0f, card.y + 2.0f, 16.0f, 16.0f };
				const auto gear_hovered = view_hovered && input.in_rect( gear );
				const auto hovered = view_hovered && input.in_rect( card ) && !gear_hovered;
				const auto selected = i == current;

				if ( const auto srv = card_texture( i, selected || hovered || gear_hovered ) )
					dl.image( card.x, card.y, card.w, card.h, srv, xdraw::corner_radius{ 4.0f } );
				const auto border = selected ? c.style.accent : hovered ? tokens::col_text : tokens::col_text_dim.alpha( 60 );
				dl.rect( card.x, card.y, card.w, card.h, border, xdraw::corner_radius{ 4.0f }, selected ? 2.0f : 1.0f );

				dl.circle_filled( gear.x + 8.0f, gear.y + 8.0f, 8.0f, xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( gear_hovered ? 170 : 110 ) } );
				draw_gear( dl, gear.x + 8.0f, gear.y + 8.0f, 4.5f, gear_hovered ? c.style.accent : tokens::col_text, xdraw::color{ 20, 20, 24, 255 } );

				const auto name = xui::truncate( sm::k_slots[ i ].label, cell_w );
				const auto [tw, th] = xdraw::measure_text( name );
				dl.text( std::floor( card.x + ( cell_w - tw ) * 0.5f ), std::floor( card.bottom( ) + 2.0f ), name,
					selected ? c.style.accent : hovered ? tokens::col_text : tokens::col_text_dim );

				if ( input.mouse_clicked )
				{
					if ( gear_hovered )
					{
						g_settings_slot = i;
					}
					else if ( hovered && g_target && !selected )
					{
						*g_target = settings::esp::make_shader_cham( i );
					}
				}
			}
			dl.pop_clip( );

			if ( max_scroll > 0.0f )
			{
				const auto track = xui::rect{ view.right( ) - 3.0f, view.y, 3.0f, view.h };
				const auto bar_h = std::max( 24.0f, view.h * ( k_view_h / content_h ) );
				const auto bar_y = track.y + ( track.h - bar_h ) * ( g_scroll / max_scroll );
				dl.rect_filled( track.x, track.y, track.w, track.h, tokens::col_text_dim.alpha( 30 ), xdraw::corner_radius{ 1.5f } );
				dl.rect_filled( track.x, bar_y, track.w, bar_h, tokens::col_text.alpha( 140 ), xdraw::corner_radius{ 1.5f } );
			}
		}
	} // namespace shader_ui

	// Linha "shader" dentro de um popup de chams: [miniatura] nome. Clique fecha o popup
	// atual e abre o de shaders (ver draw_shader_popup).
	inline void draw_shader_row( settings::esp::cham_ids& value, settings::esp::cham_ids fallback )
	{
		namespace su = shader_ui;
		auto& c = xui::ctx( );
		auto& dl = xui::draw::current( );
		const auto slot = settings::esp::is_shader_cham( value ) ? settings::esp::shader_cham_slot( value ) : -1;
		const auto valid = slot >= 0 && slot < su::sm::k_slot_count;

		constexpr auto k_row_h = 30.0f;
		const auto r = xui::layout::item( xui::layout::avail( ).first, k_row_h );
		// a lista do combo "Material" abre por cima desta linha: sem a guarda o clique
		// no item da lista tambem acertava aqui e abria o popup de shaders
		const auto hovered = !c.overlay_blocking( ) && c.input.in_rect( r );
		dl.rect_filled( r.x, r.y + 1.0f, r.w, r.h - 2.0f, hovered ? xui::lighten( tokens::col_card, 1.8f ) : tokens::col_elevated, xdraw::corner_radius{ 4.0f } );
		const auto th = k_row_h - 6.0f;
		if ( const auto srv = valid ? su::card_texture( slot, true ) : nullptr )
			dl.image( r.x + 3.0f, r.y + 3.0f, th, th, srv, xdraw::corner_radius{ 3.0f } );
		else
			dl.rect( r.x + 3.0f, r.y + 3.0f, th, th, tokens::col_text_dim.alpha( 90 ), xdraw::corner_radius{ 3.0f } );
		const std::string text = std::format( "shader: {}", valid ? su::sm::k_slots[ slot ].label : "none" );
		const auto shown = xui::truncate( text, r.w - th - 30.0f );
		const auto [tw, tht] = xdraw::measure_text( shown );
		dl.text( std::floor( r.x + th + 10.0f ), std::floor( r.y + ( k_row_h - tht ) * 0.5f ), shown, valid ? tokens::col_text : tokens::col_text_dim );
		su::draw_gear( dl, r.right( ) - 12.0f, r.y + k_row_h * 0.5f, 4.5f, hovered ? c.style.accent : tokens::col_text_dim, tokens::col_elevated );

#ifdef AMPHS_PREVIEW
		// teste: AMPHS_PREVIEW_SHADER=grid abre a grade sozinho; =<slot> abre os ajustes do slot
		// (junto com AMPHS_PREVIEW_POPUP=<popup do chams>; screenshot sem clique de mouse)
		static char s_force[ 16 ]{};
		static bool s_force_read{}, s_force_done{};
		if ( !s_force_read )
		{
			s_force_read = true;
			GetEnvironmentVariableA( "AMPHS_PREVIEW_SHADER", s_force, sizeof( s_force ) );
		}
		const auto forced = !s_force_done && s_force[ 0 ];
		if ( forced )
			s_force_done = true;
#else
		constexpr auto forced = false;
#endif
		if ( ( hovered && c.input.mouse_clicked ) || forced )
		{
			su::g_target = &value;
			su::g_target_fallback = fallback;
			su::g_anchor = r;
			su::g_settings_slot = -1;
			su::g_category = valid && su::sm::k_slots[ slot ].square ? 1 : 0;
			su::g_scroll = 0.0f;
			if ( const auto win = xui::layout::current_window( ); win && win->is_popup && win->group_id != xui::null_id )
				xui::overlays::close( win->group_id );
			su::g_open_pending = true;
#ifdef AMPHS_PREVIEW
			if ( forced && s_force[ 0 ] >= '0' && s_force[ 0 ] <= '9' )
				su::g_settings_slot = std::atoi( s_force );
#endif
		}
	}

	// Uma vez por frame, dentro da janela do menu (menu.core.cpp).
	inline void draw_shader_popup( )
	{
		namespace su = shader_ui;
		if ( !su::g_target )
			return;
		if ( su::g_open_pending )
		{
			const auto& input = xui::ctx( ).input;
			if ( input.mouse_clicked || input.mouse_down )
				return;
			su::g_open_pending = false;
			xui::open_popup( su::k_popup, su::g_anchor, su::k_popup_w );
		}
		const auto settings_mode = su::g_settings_slot >= 0 && su::g_settings_slot < su::sm::k_slot_count;
		const std::string title = settings_mode ? std::format( "{} settings", su::sm::k_slots[ su::g_settings_slot ].label ) : std::string( "shaders" );
		if ( !xui::begin_popup_anchored( su::k_popup, su::k_popup_w, su::g_anchor, title ) )
		{
			su::g_settings_slot = -1;
			return;
		}
		if ( settings_mode )
			su::draw_settings( su::g_settings_slot );
		else
			su::draw_grid( );
		xui::end_popup( );
	}

	inline void draw( std::string_view label, settings::esp::cham_ids& value,
		const std::vector<const char*>& names, const std::vector<settings::esp::cham_ids>& ids )
	{
		namespace mp = systems::material_presets;
		using cham_ids = settings::esp::cham_ids;

		const auto count = static_cast< int >( names.size( ) );
		if ( count <= 0 )
			return;

		const auto static_id = xui::make_id( label );
		const auto custom = settings::esp::is_custom_cham( value );
		const auto shader = settings::esp::is_shader_cham( value );

		// lembra o estatico da linha pra "off" voltar nele
		auto& last = g_last_static.try_emplace( static_id, ids[ 0 ] ).first->second;
		if ( !custom && !shader )
		{
			for ( const auto id : ids )
			{
				if ( id == value )
					last = value;
			}
		}

		// ── estaticos ────────────────────────────────────────────────────
		auto& si = g_static_index[ static_id ];
		if ( !xui::overlays::find( static_id ) )
		{
			si = -1;
			const auto shown = custom || shader ? last : value;
			for ( int i = 0; i < count; ++i )
			{
				if ( ids[ i ] == shown )
					si = i;
			}
		}
		// o combo grava o indice no clique e fica alguns frames fechando com
		// "changed" true: aplicar pelo retorno (idempotente), nao por antes/depois
		if ( xui::combo( label, si, names.data( ), count ) && si >= 0 && si < count )
		{
			value = ids[ si ];
			last = value;
		}

		// ── animados / custom ────────────────────────────────────────────
		const auto entries = mp::combo_entries( );
		std::vector<std::string> labels{};
		std::vector<cham_ids> preset_ids{};
		labels.emplace_back( "off" );
		preset_ids.push_back( cham_ids::flat ); // indice 0 nunca e usado como id
		for ( const auto animated : { true, false } )
		{
			for ( const auto& e : entries )
			{
				if ( e.animated != animated )
					continue;
				// o combo ja se chama "animated": sem o prefixo repetido em cada item
				std::string_view l = e.label;
				if ( l.starts_with( "animated: " ) ) l.remove_prefix( 10 );
				labels.emplace_back( l );
				preset_ids.push_back( e.id );
			}
		}
		std::vector<const char*> ptrs{};
		for ( const auto& l : labels )
			ptrs.push_back( l.c_str( ) );
		const auto pcount = static_cast< int >( ptrs.size( ) );

		const auto preset_label = std::format( "animated##{}", label );
		const auto preset_id = xui::make_id( preset_label );
		auto& pi = g_preset_index[ preset_id ];
		if ( !xui::overlays::find( preset_id ) )
		{
			// preset que sumiu do disco: -1 (vazio), o render ja cai no flat
			pi = custom ? -1 : 0;
			if ( custom )
			{
				const auto visible = settings::esp::to_visible_cham( value );
				for ( int i = 1; i < pcount; ++i )
				{
					if ( preset_ids[ i ] == visible )
						pi = i;
				}
			}
		}
		if ( xui::combo( preset_label, pi, ptrs.data( ), pcount ) )
		{
			if ( pi == 0 )
			{
				// "off" so desfaz preset: shader escolhido na linha de baixo fica
				if ( custom )
					value = last;
			}
			else if ( pi > 0 && pi < pcount )
				value = preset_ids[ pi ];
		}

		if ( pcount == 1 )
			xui::text( "make presets in visuals > materials", tokens::col_text_dim );

		// ── shaders (ceus / materiais fx animados ao vivo) ─────────────────
		draw_shader_row( value, last );
	}

} // namespace rendering::chams_picker
