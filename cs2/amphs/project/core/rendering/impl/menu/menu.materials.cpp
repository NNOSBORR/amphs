#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/systems/material_presets.hpp>
#include <core/features/features.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/comparison_view.hpp>

#include "../../rendering.hpp"
#include "island_ui.hpp"
#include "material_thumbs.hpp"
#include <core/features/world/shader_materials_table.hpp>

#include <shellapi.h>

// Visuals > materials: presets locais de material de chams.
//
// Fluxo pensado pra nao ter como perder edicao:
//  - TUDO salva sozinho: mexeu, o material e recriado e o arquivo gravado
//    (debounce de 150 ms / no maximo 1 a cada 450 ms enquanto arrasta);
//  - preset do pack embutido nunca e alterado: a primeira mudanca cria
//    "<nome> copy" com a edicao e o editor passa a mexer na copia;
//  - "undo changes" volta ao estado de quando o preset foi aberto.
//
// Esquerda: listas animated / custom / built-in, duplicar, apagar, criar.
// Direita: "look" (controles com nome amigavel: tipo, textura, cor, brilho,
// opacidade, glow, scroll...), "animation" e "advanced" (parametros crus).
//
// Preview: painel ao lado do menu com o modelo REAL do jogo (o mesmo pipeline
// do preview de ESP: painel do Panorama + chams no C_CSGO_PreviewPlayer), lado
// visivel e lado "through walls" separados pelo divisor arrastavel.

namespace rendering {

	namespace materials_tab {

		namespace mp = systems::material_presets;

		// Estado do editor: so a thread do menu mexe.
		std::string g_selected{};
		mp::preset g_edit{};
		mp::preset g_original{}; // estado ao abrir (undo changes)
		bool g_has_edit{};
		bool g_dirty{};          // mudanca ainda nao gravada (sai em < 0,5 s)
		std::string g_status{};
		bool g_status_ok{ true };
		std::string g_new_name{};
		std::string g_add_name{};
		std::string g_confirm_delete{}; // segundo clique confirma

		// Os combos/color pickers do xui guardam o PONTEIRO do valor enquanto o
		// overlay esta aberto: tudo que eles apontam mora aqui, em endereco fixo
		// (o vetor de parametros do preset pode realocar).
		int g_custom_index{ -1 };
		int g_anim_index{ -1 };
		int g_from_index{};
		int g_builtin_index{ -1 };
		int g_shader_index{};
		int g_raw_shader_index{};
		int g_remove_index{};
		int g_common_index{};
		// Como o preset estava em cada tipo (shader) antes de sair dele, enquanto o
		// mesmo preset esta aberto. convert_shader troca TUDO pelo modelo base do
		// tipo novo (so cor/textura/uv vao junto) e o editor salva sozinho: sem
		// isto, ir pra wireframe/solid/matte e voltar deixava o preset flat pra
		// sempre. Voltar pra um tipo ja visitado restaura o que era.
		std::unordered_map<std::string, mp::preset> g_shader_stash{};
		std::array<xdraw::color, mp::k_max_params> g_colors{};
		// xui::checkbox exige xui::setting; o ctor registra no registry global de
		// binds e nunca desregistra, entao NUNCA criar em runtime — arrays fixos,
		// construidos uma vez com a DLL (ver nota xui-setting-registry-trap).
		std::array<xui::setting, mp::k_max_params> g_toggles{};
		constexpr std::size_t k_quick_slots = 16;
		std::array<xui::setting, k_quick_slots> g_quick_toggles{};
		std::array<xdraw::color, k_quick_slots> g_quick_colors{};
		xui::setting g_advanced{ false };

		// gravacao automatica: espera o controle parar 150 ms (soltar o slider)
		// ou no maximo 1 a cada 450 ms enquanto arrasta. Cada uma = arquivo +
		// par de materiais novo no engine (teto de 4096 por sessao).
		bool g_live_pending{};
		std::chrono::steady_clock::time_point g_last_change{};
		std::chrono::steady_clock::time_point g_last_live{};
		constexpr auto k_live_settle = std::chrono::milliseconds( 150 );
		constexpr auto k_live_interval = std::chrono::milliseconds( 450 );

		// preview do editor
		xdraw::color g_preview_color{ 255, 255, 255, 255 };
		float g_preview_split{ 0.5f };

		// Island: o preview do modelo vira um card DENTRO do corpo quando cabem
		// duas colunas de pelo menos k_preview_min_col_w ao lado dele (o corpo
		// padrao de 780 cabe: 2 x 264 + 236); senao segue como card solto a
		// direita do menu.
		constexpr auto k_preview_w{ 236.0f };
		constexpr auto k_preview_min_col_w{ 256.0f };
		[[nodiscard]] inline bool preview_docked( float body_w )
		{
#ifdef AMPHS_PREVIEW
			// teste: AMPHS_PREVIEW_MAT_DOCK=0|1 forca o preview solto / encaixado
			static const int s_force = [ ]
			{
				char buf[ 8 ]{};
				return GetEnvironmentVariableA( "AMPHS_PREVIEW_MAT_DOCK", buf, sizeof( buf ) ) > 0 ? ( buf[ 0 ] == '1' ? 1 : 0 ) : -1;
			}( );
			if ( s_force >= 0 ) return s_force == 1;
#endif
			return body_w >= k_preview_min_col_w * 2.0f + k_preview_w + tokens::gap * 2.0f;
		}
		// largura de cada coluna de cards com o preview encaixado (a 3a faixa e o
		// card do preview + a calha de rolagem que as colunas ja reservam)
		[[nodiscard]] inline float docked_col_w( float body_w )
		{
			return std::floor( ( body_w - k_preview_w - tokens::gap * 2.0f ) * 0.5f );
		}

		// card estreito (preview encaixado): combos de preset com o rotulo em cima
		// e frases quebradas em linhas, pra nada sair cortado
		[[nodiscard]] inline bool narrow_card( )
		{
			return xui::layout::avail( ).first < 280.0f;
		}

		// Texto corrido quebrado na largura do card. Desenha direto: o xui::text
		// poria em Title Case um resto de linha com ate 3 palavras.
		inline void wrapped_text( std::string_view text, xdraw::color col )
		{
			const auto width = xui::layout::avail( ).first;
			while ( !text.empty( ) )
			{
				auto end = text.size( );
				while ( end > 1 && xdraw::measure_text( text.substr( 0, end ) ).first > width ) --end;
				if ( end < text.size( ) )
				{
					const auto space = text.substr( 0, end ).find_last_of( ' ' );
					if ( space != std::string_view::npos && space > 0 ) end = space;
				}
				const auto line = text.substr( 0, end );
				const auto r = xui::layout::item( width, xdraw::measure_text( line ).second );
				xui::draw::current( ).text( r.x, r.y, line, col );
				text.remove_prefix( end );
				while ( !text.empty( ) && text.front( ) == ' ' ) text.remove_prefix( 1 );
			}
		}
		float g_preview_zoom{ 0.78f };

		const xdraw::color k_col_warn{ 240, 190, 90, 255 };
		const xdraw::color k_col_error{ 235, 90, 100, 255 };
		const xdraw::color k_col_ok{ 120, 210, 150, 255 };

		constexpr const char* k_builtin_names[ ]{
			"flat", "metallic", "matte", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
			"shaded", "iridescent", "latex", "fresnel glow", "glass", "chrome", "crystal", "flow", "dark matter", "data",
			"purple glow", "metallic 2", "liquid", "weed", "wireframe", "ghost"
		};
		constexpr settings::esp::cham_ids k_builtin_ids[ ]{
			settings::esp::cham_ids::flat, settings::esp::cham_ids::metallic, settings::esp::cham_ids::matte,
			settings::esp::cham_ids::bloom, settings::esp::cham_ids::outlines,
			settings::esp::cham_ids::glow, settings::esp::cham_ids::electric, settings::esp::cham_ids::distortion,
			settings::esp::cham_ids::hologram, settings::esp::cham_ids::pearl,
			settings::esp::cham_ids::shaded, settings::esp::cham_ids::iridescent, settings::esp::cham_ids::latex,
			settings::esp::cham_ids::fresnel_glow, settings::esp::cham_ids::glass, settings::esp::cham_ids::chrome,
			settings::esp::cham_ids::crystal, settings::esp::cham_ids::flow, settings::esp::cham_ids::dark_matter,
			settings::esp::cham_ids::data, settings::esp::cham_ids::purple_glow, settings::esp::cham_ids::metallic2,
			settings::esp::cham_ids::liquid, settings::esp::cham_ids::weed, settings::esp::cham_ids::wireframe, settings::esp::cham_ids::ghost
		};
		static_assert( std::size( k_builtin_names ) == std::size( k_builtin_ids ) );
		constexpr auto k_builtin_count = static_cast< int >( std::size( k_builtin_names ) );

		// "start from": vazio + embutidos (indice 0 = vazio)
		constexpr const char* k_from_names[ ]{
			"empty (flat white)",
			"flat", "metallic", "matte", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
			"shaded", "iridescent", "latex", "fresnel glow", "glass", "chrome", "crystal", "flow", "dark matter", "data",
			"purple glow", "metallic 2", "liquid", "weed", "wireframe", "ghost"
		};
		static_assert( std::size( k_from_names ) == std::size( k_builtin_names ) + 1 );
		constexpr auto k_from_count = static_cast< int >( std::size( k_from_names ) );

		// nomes amigaveis na mesma ordem de mp::k_shaders
		constexpr const char* k_shader_labels[ ]{
			"flat (unlit)", "lit + glow (complex)", "character (iridescent)", "effects (additive / rim)",
			"matte (generic)", "solid color", "wireframe", "holo / foil / glitter (sticker)"
		};
		static_assert( std::size( k_shader_labels ) == mp::k_shader_count );

		// Textura principal: texturas do proprio jogo (VPK, material_thumbs.hpp:
		// patterns/holo; "metal" saiu em 2026-10-09 a pedido) + shader materials
		// (ceus do shader sky animados ao vivo, shader_materials_table.hpp).
		struct texture_pick
		{
			const char* label;
			const char* path;
			int category; // 0 patterns, 1 holo, 2 sky shaders, 3 fx (materiais animados)
			std::span<const std::uint8_t> thumb;
		};
		constexpr const char* k_pick_categories[ ]{ "all", "patterns", "holo", "skies", "fx" };
		constexpr int k_metal_category{ 2 }; // categoria do material_thumbs que nao aparece mais

		const std::vector<texture_pick>& pick_list( )
		{
			static const std::vector<texture_pick> list = [ ]
				{
					std::vector<texture_pick> out;
					for ( const auto& e : material_thumbs::k_entries )
						if ( e.category != k_metal_category )
							out.push_back( { e.label, e.path, e.category, e.thumb } );
					for ( const auto& sl : features::world::shader_materials::k_slots )
						out.push_back( { sl.label, sl.path, sl.square ? 3 : 2, sl.thumb } );
					return out;
				}( );
			return list;
		}
		// SRV das miniaturas, criado na primeira vez que a grade aparece (render thread)
		std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> g_thumb_srv{};
		bool g_thumbs_loaded{};
		float g_grid_scroll{};
		int g_tex_category{}; // 0 = all, senao material_thumbs categoria + 1

		constexpr const char* k_common_params[ ]{
			"F_TRANSLUCENT", "F_ADDITIVE_BLEND", "F_BLEND_MODE", "F_RENDER_BACKFACES", "F_DISABLE_Z_WRITE",
			"F_DISABLE_Z_PREPASS", "F_SELF_ILLUM", "F_IGNOREZ", "F_NO_CULLING", "F_UNLIT", "F_PAINT_VERTEX_COLORS",
			"g_vColorTint", "g_flOpacityScale", "g_flColorBoost", "g_flModelTintAmount",
			"g_flFresnelExponent", "g_flFresnelFalloff", "g_flFresnelMin", "g_flFresnelMax",
			"g_flSelfIllumBrightness", "g_flSelfIllumScale", "g_vSelfIllumTint", "g_vSelfIllumScrollSpeed", "g_flSelfIllumAlbedoFactor",
			"g_vTexCoordScale", "g_vTexCoordScrollSpeed", "g_flMetalness", "g_flRoughness", "g_bFogEnabled",
			"g_tColor", "g_tNormal", "g_tSelfIllumMask", "g_tMask1"
		};
		constexpr auto k_common_count = static_cast< int >( std::size( k_common_params ) );

		void set_status( std::string text, bool ok )
		{
			g_status = std::move( text );
			g_status_ok = ok;
		}

		int find_param( std::string_view name )
		{
			for ( std::size_t i = 0; i < g_edit.params.size( ); ++i )
			{
				if ( g_edit.params[ i ].name == name )
					return static_cast< int >( i );
			}
			return -1;
		}

		bool shader_is( std::initializer_list<std::string_view> names )
		{
			for ( const auto n : names )
			{
				if ( g_edit.shader == n )
					return true;
			}
			return false;
		}

		// Grava agora o que estiver pendente (troca de preset, sair da aba).
		void flush( )
		{
			if ( !g_has_edit || !g_live_pending || mp::is_pack( g_edit.name ) )
				return;
			std::string message{};
			const auto ok = mp::save( g_edit, message );
			g_live_pending = false;
			g_last_live = std::chrono::steady_clock::now( );
			if ( ok )
			{
				g_dirty = false;
				set_status( "saved", true );
			}
			else
			{
				set_status( message, false );
			}
		}

		// Troca o tipo do preset aberto: volta ao que era se esse tipo ja foi
		// visitado nesta edicao, senao converte a partir do modelo base.
		void switch_shader( const char* shader )
		{
			g_shader_stash[ g_edit.shader ] = g_edit;
			if ( const auto it = g_shader_stash.find( shader ); it != g_shader_stash.end( ) )
			{
				g_edit.shader = it->second.shader;
				g_edit.params = it->second.params;
				g_edit.anim = it->second.anim;
			}
			else
			{
				mp::convert_shader( g_edit, shader );
			}
		}

		void select( const std::string& name )
		{
			g_shader_stash.clear( );
			g_confirm_delete.clear( );
			g_live_pending = false;
			g_dirty = false;
			mp::preset p{};
			if ( mp::get( name, p ) )
			{
				g_selected = name;
				g_edit = std::move( p );
				g_original = g_edit;
				g_has_edit = true;
			}
			else
			{
				g_selected.clear( );
				g_edit = {};
				g_original = {};
				g_has_edit = false;
			}
		}

		void request_select( const std::string& name )
		{
			if ( name == g_selected )
				return;
			flush( );
			select( name );
			set_status( {}, true );
		}

		// Preset do pack: a primeira mudanca vira "<nome> copy" (com a mudanca)
		// e o editor passa a mexer na copia. O original nao e tocado.
		void fork_pack( )
		{
			const auto original = g_edit.name;
			std::string message{}, name{};
			const auto text = mp::serialize( g_edit );
			if ( !mp::create( original + " copy", text.c_str( ), message, &name ) )
			{
				set_status( message, false );
				return;
			}
			mp::preset created{};
			if ( !mp::get( name, created ) )
				return;
			g_edit.name = name;
			g_edit.slot = created.slot;
			g_original.name = name;
			g_original.slot = created.slot;
			g_selected = name;
			set_status( std::format( "editing your copy '{}' (original kept)", name ), true );
		}

		void mark_changed( )
		{
			if ( g_has_edit && mp::is_pack( g_edit.name ) )
				fork_pack( );
			g_dirty = true;
			g_live_pending = true;
			g_last_change = std::chrono::steady_clock::now( );
		}

		bool valid_key( std::string_view k )
		{
			if ( k.empty( ) || k.size( ) > 64 )
				return false;
			for ( const auto c : k )
			{
				if ( !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' ) )
					return false;
			}
			return true;
		}

		bool add_param( std::string_view name )
		{
			if ( !valid_key( name ) )
			{
				set_status( "param name: letters, digits and _ only", false );
				return false;
			}
			if ( find_param( name ) >= 0 )
			{
				set_status( std::format( "{} already exists", name ), false );
				return false;
			}
			if ( g_edit.params.size( ) >= mp::k_max_params )
			{
				set_status( "too many params", false );
				return false;
			}
			g_edit.params.push_back( mp::make_param( name ) );
			mark_changed( );
			set_status( std::format( "added {}", name ), true );
			return true;
		}

		bool is_color_vector( const mp::param& p )
		{
			return p.kind == mp::param_kind::vector && p.comps >= 3
				&& ( p.name.find( "Color" ) != std::string::npos || p.name.find( "Tint" ) != std::string::npos );
		}

		std::uint8_t to_byte( float f )
		{
			return static_cast< std::uint8_t >( std::clamp( std::lround( f * 255.0f ), 0l, 255l ) );
		}

		// Um widget por parametro. `display` = rotulo visivel, `uid` = sufixo do
		// id; toggle/col sao o storage fixo do widget. Devolve true se mudou.
		bool draw_param_ex( mp::param& p, std::string_view display, std::string_view uid, xui::setting& t, xdraw::color& col,
			std::string_view intensity_label = {} )
		{
			const auto label = std::format( "{}##{}", display, uid );
			auto changed = false;

			switch ( p.kind )
			{
			case mp::param_kind::flag:
			case mp::param_kind::boolean:
			{
				const auto binary = p.v[ 0 ] == 0.0f || p.v[ 0 ] == 1.0f;
				if ( binary && p.name != "F_BLEND_MODE" )
				{
					t.value = t.armed = p.v[ 0 ] != 0.0f;
					t.bind = {};
					if ( xui::checkbox( label, t ) )
						changed = true;
					const auto now = t.value ? 1.0f : 0.0f;
					changed |= now != p.v[ 0 ];
					p.v[ 0 ] = now;
				}
				else
				{
					auto v = static_cast< int >( std::lround( p.v[ 0 ] ) );
					changed = xui::slider_int( label, v, 0, std::max( 4, v ) );
					p.v[ 0 ] = static_cast< float >( v );
				}
				break;
			}
			case mp::param_kind::integer:
			{
				auto v = static_cast< int >( std::lround( p.v[ 0 ] ) );
				const auto r = std::max( 16, static_cast< int >( p.range ) );
				changed = xui::slider_int( label, v, v < 0 ? -r : 0, r );
				p.v[ 0 ] = static_cast< float >( v );
				break;
			}
			case mp::param_kind::number:
			{
				changed = xui::slider_float( label, p.v[ 0 ], p.v[ 0 ] < 0.0f ? -p.range : 0.0f, p.range, "%.2f" );
				break;
			}
			case mp::param_kind::vector:
			{
				if ( is_color_vector( p ) )
				{
					if ( !xui::overlays::find( xui::make_id( label ) ) )
					{
						const auto k = p.intensity > 0.0f ? p.intensity : 1.0f;
						col = xdraw::color{ to_byte( p.v[ 0 ] / k ), to_byte( p.v[ 1 ] / k ), to_byte( p.v[ 2 ] / k ),
							p.comps >= 4 ? to_byte( p.v[ 3 ] ) : std::uint8_t{ 255 } };
					}
					// o overlay grava a cor entre frames: comparar antes/depois no
					// mesmo frame nunca via a mudanca — usar o retorno do picker
					const auto picked = xui::color_picker( label, col, 0.0f, p.comps >= 4 );
					const auto ilabel = intensity_label.empty( )
						? std::format( "{} intensity##{}i", display, uid )
						: std::format( "{}##{}i", intensity_label, uid );
					const auto int_changed = xui::slider_float( ilabel, p.intensity, 0.05f, std::max( 10.0f, p.range ), "%.2f" );
					if ( picked || int_changed )
					{
						const auto rgba = col.to_float( );
						p.v[ 0 ] = rgba[ 0 ] * p.intensity;
						p.v[ 1 ] = rgba[ 1 ] * p.intensity;
						p.v[ 2 ] = rgba[ 2 ] * p.intensity;
						if ( p.comps >= 4 )
							p.v[ 3 ] = rgba[ 3 ];
						changed = true;
					}
				}
				else
				{
					constexpr const char* k_axis[ ]{ "x", "y", "z", "w" };
					auto neg = false;
					for ( int c = 0; c < p.comps; ++c )
						neg |= p.v[ c ] < 0.0f;
					for ( int c = 0; c < std::clamp( p.comps, 1, 4 ); ++c )
					{
						const auto clabel = std::format( "{} {}##{}_{}", display, k_axis[ c ], uid, c );
						changed |= xui::slider_float( clabel, p.v[ c ], neg ? -p.range : 0.0f, p.range, "%.3f" );
					}
				}
				break;
			}
			case mp::param_kind::texture:
			{
				xui::text( display, tokens::col_text_dim );
				changed = xui::text_input( std::format( "##{}t", uid ), p.text, 240, "materials/....vtex" );
				break;
			}
			}

			return changed;
		}

		bool draw_param( std::size_t i, mp::param& p )
		{
			return draw_param_ex( p, p.name, std::format( "mp{}", i ), g_toggles[ i ], g_colors[ i ] );
		}

		// Controle amigavel de um parametro: se o preset ainda nao tem o
		// parametro, mostra o valor neutro e so cria quando o usuario mexe.
		bool quick_param( std::string_view name, std::string_view display, std::size_t slot, std::string_view intensity_label = {},
			float default_value = -1.0f, float range = 0.0f )
		{
			const auto uid = std::format( "mq{}", slot );
			const auto idx = find_param( name );
			if ( idx >= 0 )
			{
				auto& p = g_edit.params[ static_cast< std::size_t >( idx ) ];
				if ( range > 0.0f )
					p.range = std::max( p.range, range );
				if ( draw_param_ex( p, display, uid, g_toggles[ static_cast< std::size_t >( idx ) ], g_colors[ static_cast< std::size_t >( idx ) ], intensity_label ) )
				{
					mark_changed( );
					return true;
				}
				return false;
			}

			auto tmp = mp::make_param( name );
			if ( tmp.kind == mp::param_kind::flag || tmp.kind == mp::param_kind::boolean )
				tmp.v[ 0 ] = 0.0f;
			if ( default_value >= 0.0f && tmp.kind == mp::param_kind::number )
				tmp.v[ 0 ] = default_value;
			if ( range > 0.0f )
				tmp.range = range;
			if ( draw_param_ex( tmp, display, uid, g_quick_toggles[ slot % k_quick_slots ], g_quick_colors[ slot % k_quick_slots ], intensity_label )
				&& g_edit.params.size( ) < mp::k_max_params )
			{
				g_edit.params.push_back( std::move( tmp ) );
				mark_changed( );
				return true;
			}
			return false;
		}

		void set_texture( std::string_view name, std::string_view path )
		{
			const auto idx = find_param( name );
			if ( idx >= 0 )
			{
				auto& p = g_edit.params[ static_cast< std::size_t >( idx ) ];
				p.kind = mp::param_kind::texture;
				p.text = std::string( path );
			}
			else
			{
				auto p = mp::make_param( name );
				p.text = std::string( path );
				g_edit.params.push_back( std::move( p ) );
			}
		}

		// ── esquerda ─────────────────────────────────────────────────────────

		// Combo de uma categoria; -1 quando o selecionado esta na outra lista.
		void draw_preset_combo( const char* label, int& index, const std::vector<mp::preset>& list, bool animated )
		{
			std::vector<std::string> labels{};
			std::vector<const std::string*> names{};
			for ( const auto& p : list )
			{
				if ( mp::is_animated( p ) != animated )
					continue;
				std::string_view shown = p.name;
				if ( animated && shown.size( ) > 5 && shown.substr( 0, 5 ) == "anim " )
					shown.remove_prefix( 5 );
				labels.push_back( std::format( "{}{}", shown, p.error.empty( ) ? "" : " (invalid)" ) );
				names.push_back( &p.name );
			}

			if ( labels.empty( ) )
			{
				wrapped_text( animated ? "Animated: none (restore the pack below)" : "Custom: none yet", tokens::col_text_dim );
				return;
			}

			std::vector<const char*> ptrs{};
			for ( const auto& l : labels )
				ptrs.push_back( l.c_str( ) );

			// card estreito: rotulo em cima e o combo (sem rotulo) na linha inteira,
			// senao o nome do preset virava "Aur..."
			std::string label_keep{ label };
			if ( const auto cut = label_keep.find( "##" ); cut != std::string::npos && narrow_card( ) )
			{
				xui::text( std::string_view{ label_keep }.substr( 0, cut ), tokens::col_text_dim );
				label_keep.erase( 0, cut );
			}
			label = label_keep.c_str( );

			if ( !xui::overlays::find( xui::make_id( label ) ) )
			{
				index = -1;
				for ( int i = 0; i < static_cast< int >( names.size( ) ); ++i )
				{
					if ( *names[ i ] == g_selected )
						index = i;
				}
			}
			// o combo grava o indice no clique e fica alguns frames fechando:
			// "changed" fica true nesse meio tempo (request_select e idempotente)
			if ( xui::combo( label, index, ptrs.data( ), static_cast< int >( ptrs.size( ) ) )
				&& index >= 0 && index < static_cast< int >( names.size( ) ) )
				request_select( *names[ index ] );
		}

		void draw_left( )
		{
			const auto list = mp::snapshot( );

			if ( xui::begin_child( "PRESETS##mat_presets", 0.0f ) )
			{
				xui::text( "open a material to edit", tokens::col_text );

				draw_preset_combo( "animated##mata", g_anim_index, list, true );
				draw_preset_combo( "custom##matc", g_custom_index, list, false );

				// estaticos embutidos: abrir = editar uma copia "my <nome>"
				{
					// card estreito: rotulo em cima, combo na linha inteira (igual aos de cima)
					const auto narrow = narrow_card( );
					if ( narrow ) xui::text( "built-in", tokens::col_text_dim );
					const auto* builtin_label = narrow ? "##matb" : "built-in##matb";
					const auto id = xui::make_id( builtin_label );
					if ( !xui::overlays::find( id ) )
						g_builtin_index = -1;
					// changed repete nos frames do fechamento: no 2o a copia ja existe
					if ( xui::combo( builtin_label, g_builtin_index, k_builtin_names, k_builtin_count )
						&& g_builtin_index >= 0 && g_builtin_index < k_builtin_count )
					{
						const auto name = std::format( "my {}", k_builtin_names[ g_builtin_index ] );
						const auto exists = std::any_of( list.begin( ), list.end( ), [ & ]( const mp::preset& p ) { return p.name == name; } );
						if ( exists )
						{
							request_select( name );
						}
						else if ( const auto* kv = mp::builtin_kv( k_builtin_ids[ g_builtin_index ] ) )
						{
							flush( );
							std::string message{}, created{};
							const auto ok = mp::create( name, kv, message, &created );
							if ( ok )
								request_select( created );
							set_status( ok ? std::format( "'{}' is your editable copy (original untouched)", created ) : message, ok );
						}
						else
						{
							set_status( "built-in source only available in game", false );
						}
					}
				}

				const mp::preset* sel{};
				for ( const auto& p : list )
				{
					if ( p.name == g_selected )
						sel = &p;
				}

				if ( sel )
				{
					const auto pack = mp::is_pack( sel->name );
					const auto w2 = xui::layout::item_width( 2 );
					if ( xui::button( "duplicate##matp", w2, 22.0f ) )
					{
						flush( );
						std::string message{}, name{};
						// texto do ARQUIVO (chaves amphs_* intactas), nao o KV do engine
						const auto text = mp::serialize( g_has_edit ? g_edit : *sel );
						const auto ok = mp::create( g_edit.name + " copy", text.c_str( ), message, &name );
						set_status( message, ok );
						if ( ok )
							request_select( name );
					}
					xui::layout::same_line( );
					if ( pack )
					{
						if ( xui::button( "reset default##matp", w2, 22.0f ) )
						{
							std::string message{};
							const auto keep = sel->name;
							const auto ok = mp::reset_to_default( keep, message );
							if ( ok )
								select( keep );
							set_status( message, ok );
						}
					}
					else
					{
						const auto confirming = g_confirm_delete == sel->name;
						if ( xui::button( confirming ? "click again to delete##matp" : "delete##matp", w2, 22.0f ) )
						{
							if ( !confirming )
							{
								g_confirm_delete = sel->name;
							}
							else
							{
								std::string message{};
								const auto ok = mp::remove( sel->name, message );
								set_status( message, ok );
								if ( ok )
									select( {} );
							}
						}
					}
					xui::layout::new_line( );
				}

				xui::end_child( );
			}

			if ( xui::begin_child( "CREATE##mat_create", 0.0f ) )
			{
				xui::text( g_has_edit ? "save / new" : "new material", tokens::col_text );
				xui::text_input( "##matnew", g_new_name, 48, "name..." );

				// 1) com um material aberto: salva ELE (com tudo que foi mexido,
				//    textura inclusive) com o nome digitado
				if ( g_has_edit )
				{
					const auto label = std::format( "save '{}' as new##matsaveas", g_new_name.empty( ) ? g_edit.name + " copy" : g_new_name );
					if ( xui::button( label, xui::layout::item_width( ), 24.0f ) )
					{
						flush( );
						std::string message{}, name{};
						const auto text = mp::serialize( g_edit );
						const auto base = g_new_name.empty( ) ? g_edit.name + " copy" : g_new_name;
						const auto ok = mp::create( base, text.c_str( ), message, &name );
						if ( ok )
						{
							g_new_name.clear( );
							request_select( name );
							set_status( std::format( "saved as '{}'", name ), true );
						}
						else
						{
							set_status( message, false );
						}
					}
					xui::layout::separator( );
					xui::text( "or start a fresh one from", tokens::col_text_dim );
				}

				// 2) material novo do zero / de um embutido
				xui::combo( "##matfrom", g_from_index, k_from_names, k_from_count );
				if ( xui::button( "create fresh##matp", xui::layout::item_width( ), 22.0f ) )
				{
					const auto from = std::clamp( g_from_index, 0, k_from_count - 1 );
					const char* kv{};
					std::string base = g_new_name;
					if ( from > 0 )
					{
						kv = mp::builtin_kv( k_builtin_ids[ from - 1 ] );
						if ( base.empty( ) )
							base = std::format( "my {}", k_builtin_names[ from - 1 ] );
					}
					if ( base.empty( ) )
						base = "my material";

					if ( from > 0 && !kv )
					{
						set_status( "built-in source only available in game", false );
					}
					else
					{
						flush( );
						std::string message{}, name{};
						const auto ok = mp::create( base, kv, message, &name );
						set_status( message, ok );
						if ( ok )
						{
							g_new_name.clear( );
							request_select( name );
						}
					}
				}

				xui::end_child( );
			}

			if ( xui::begin_child( "PACK##mat_pack", 0.0f ) )
			{
				xui::text( "files", tokens::col_text );
				const auto w2 = xui::layout::item_width( 2 );
				if ( xui::button( "refresh##matp", w2, 22.0f ) )
				{
					flush( );
					mp::refresh( );
					if ( !g_selected.empty( ) )
					{
						const auto keep = g_selected;
						select( keep );
					}
					set_status( "refreshed", true );
				}
				xui::layout::same_line( );
				if ( xui::button( "open folder##matp", w2, 22.0f ) )
				{
					const auto dir = mp::directory( );
					ShellExecuteW( nullptr, L"open", dir.c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
				}
				xui::layout::new_line( );
				if ( xui::button( "restore animated pack##matp", xui::layout::item_width( ), 22.0f ) )
				{
					const auto n = mp::restore_pack( true );
					if ( g_has_edit && mp::is_pack( g_edit.name ) )
					{
						const auto keep = g_edit.name;
						select( keep );
					}
					set_status( std::format( "{} animated preset(s) restored to default", n ), true );
				}
				xui::end_child( );
			}
		}

		// ── direita ──────────────────────────────────────────────────────────

		void tick_live( )
		{
			if ( !g_live_pending || !g_has_edit || g_edit.name.empty( ) )
				return;
			const auto now = std::chrono::steady_clock::now( );
			const auto settled = now - g_last_change >= k_live_settle;
			const auto overdue = now - g_last_live >= k_live_interval;
			if ( !settled && !overdue )
				return;
			flush( );
		}

		void draw_header( )
		{
			if ( !xui::begin_child( "ACTIONS##mat_actions", 0.0f ) )
				return;

			xui::text( xui::truncate( g_edit.name, xui::layout::avail( ).first ), tokens::col_text );

			if ( mp::is_pack( g_edit.name ) )
				wrapped_text( "Built-in: editing creates your own copy", tokens::col_text_dim );
			else if ( g_dirty )
				xui::text( "saving...", k_col_warn );
			else
				xui::text( "saved automatically", k_col_ok );

			if ( !mp::is_pack( g_edit.name ) && xui::button( "undo changes##mate", xui::layout::item_width( ), 22.0f ) )
			{
				const auto name = g_edit.name;
				const auto slot = g_edit.slot;
				g_edit = g_original;
				g_edit.name = name;
				g_edit.slot = slot;
				g_shader_stash.clear( );
				mark_changed( );
				set_status( "changes undone", true );
			}

			if ( !g_status.empty( ) && g_status != "saved" )
				xui::text( xui::truncate( g_status, xui::layout::avail( ).first ), g_status_ok ? tokens::col_text_dim : k_col_error );

			xui::end_child( );
		}

		void ensure_thumbs( )
		{
			if ( g_thumbs_loaded )
				return;
			g_thumbs_loaded = true;
			const auto& k_textures = pick_list( );
			g_thumb_srv.resize( k_textures.size( ) );
			for ( std::size_t i = 0; i < g_thumb_srv.size( ); ++i )
			{
				const auto& t = k_textures[ i ].thumb;
				g_thumb_srv[ i ] = xdraw::load_texture( std::span<const std::byte>{ reinterpret_cast< const std::byte* >( t.data( ) ), t.size( ) } );
			}
		}

		int current_texture( )
		{
			const auto& k_textures = pick_list( );
			const auto k_texture_count = static_cast< int >( k_textures.size( ) );
			const auto idx = find_param( "g_tColor" );
			const auto current = idx >= 0 ? g_edit.params[ static_cast< std::size_t >( idx ) ].text : std::string( k_textures[ 0 ].path );
			for ( int i = 0; i < k_texture_count; ++i )
			{
				if ( current == k_textures[ i ].path )
					return i;
			}
			return -1; // textura custom (advanced)
		}

		void draw_texture_picker( )
		{
			ensure_thumbs( );
			const auto& k_textures = pick_list( );
			const auto k_texture_count = static_cast< int >( k_textures.size( ) );
			const auto cur = current_texture( );
			auto& c = xui::ctx( );
			auto& dl = xui::draw::current( );

			// linha: [miniatura] texture: nome            (engrenagem = popup)
			{
				constexpr auto k_row_h = 30.0f;
				const auto r = xui::layout::item( xui::layout::avail( ).first, k_row_h );
				const auto th = k_row_h - 4.0f;
				if ( cur >= 0 && g_thumb_srv[ static_cast< std::size_t >( cur ) ] )
					dl.image( r.x, r.y + 2.0f, th, th, g_thumb_srv[ static_cast< std::size_t >( cur ) ].Get( ), xdraw::corner_radius{ 3.0f } );
				else
					dl.rect( r.x, r.y + 2.0f, th, th, tokens::col_text_dim, xdraw::corner_radius{ 3.0f } );
				const std::string name = std::format( "texture: {}", cur >= 0 ? k_textures[ cur ].label : "custom" );
				const auto [tw, tht] = xdraw::measure_text( name );
				dl.text( r.x + th + 8.0f, r.y + ( k_row_h - tht ) * 0.5f, name, tokens::col_text );
			}

			if ( !xui::begin_popup( "##mat_tex_grid", 340.0f ) )
				return;

			// abas de categoria: all / patterns / holo / skies / fx
			{
				constexpr auto k_cat_count = static_cast< int >( std::size( k_pick_categories ) );
				const auto bw = xui::layout::item_width( k_cat_count );
				for ( int k = 0; k < k_cat_count; ++k )
				{
					if ( k )
						xui::layout::same_line( );
					int n{};
					for ( const auto& t : k_textures )
						n += k == 0 || t.category == k - 1;
					const auto lbl = std::format( "{}{} ({})##mtcat{}", k == g_tex_category ? "> " : "", k_pick_categories[ k ], n, k );
					if ( xui::button( lbl, bw, 22.0f ) && g_tex_category != k )
					{
						g_tex_category = k;
						g_grid_scroll = 0.0f;
					}
				}
				xui::layout::new_line( );
			}

			std::vector<int> shown{};
			for ( int i = 0; i < k_texture_count; ++i )
			{
				if ( g_tex_category == 0 || k_textures[ i ].category == g_tex_category - 1 )
					shown.push_back( i );
			}

			// o popup do xui tem teto de 400 px e nao rola: a grade tem viewport
			// e rolagem proprios (roda do mouse + barrinha)
			constexpr int k_cols = 5;
			constexpr auto k_gap = 5.0f;
			constexpr auto k_view_h = 300.0f;
			const auto width = xui::layout::avail( ).first;
			const auto view = xui::layout::item( width, k_view_h );
			const auto cell = std::floor( ( width - 8.0f - k_gap * ( k_cols - 1 ) ) / k_cols );
			const auto row_h = cell + 14.0f + k_gap;
			const auto rows = ( static_cast< int >( shown.size( ) ) + k_cols - 1 ) / k_cols;
			const auto content_h = rows * row_h;
			const auto max_scroll = std::max( 0.0f, content_h - k_view_h );

			auto& input = c.input;
			const auto view_hovered = !c.overlay_blocking( ) && input.in_rect( view );
			if ( view_hovered && input.scroll_delta != 0.0f )
			{
				g_grid_scroll -= input.scroll_delta * row_h * 0.75f;
				input.scroll_delta = 0.0f; // nao rola a coluna de tras junto
			}
			g_grid_scroll = std::clamp( g_grid_scroll, 0.0f, max_scroll );

			auto& pdl = xui::draw::current( );
			pdl.push_clip( view.x, view.y, view.w, view.h );
			for ( int slot = 0; slot < static_cast< int >( shown.size( ) ); ++slot )
			{
				const auto i = shown[ static_cast< std::size_t >( slot ) ];
				const auto col_i = slot % k_cols;
				const auto row_i = slot / k_cols;
				const auto thumb = xui::rect{ view.x + col_i * ( cell + k_gap ), view.y + row_i * row_h - g_grid_scroll, cell, cell };
				if ( thumb.bottom( ) + 14.0f < view.y || thumb.y > view.bottom( ) )
					continue;
				const auto hovered = view_hovered && input.in_rect( thumb );
				const auto selected = i == cur;
				if ( g_thumb_srv[ static_cast< std::size_t >( i ) ] )
					pdl.image( thumb.x, thumb.y, thumb.w, thumb.h, g_thumb_srv[ static_cast< std::size_t >( i ) ].Get( ), xdraw::corner_radius{ 3.0f } );
				const auto border = selected ? c.style.accent : hovered ? tokens::col_text : tokens::col_text_dim.alpha( 60 );
				pdl.rect( thumb.x, thumb.y, thumb.w, thumb.h, border, xdraw::corner_radius{ 3.0f }, selected ? 2.0f : 1.0f );
				const auto label = xui::truncate( k_textures[ i ].label, cell );
				const auto [tw, th] = xdraw::measure_text( label );
				pdl.text( thumb.x + ( cell - tw ) * 0.5f, thumb.bottom( ) + 1.0f, label, selected || hovered ? tokens::col_text : tokens::col_text_dim );

				if ( hovered && input.mouse_clicked && !selected )
				{
					set_texture( "g_tColor", k_textures[ i ].path );
					mark_changed( );
				}
			}
			pdl.pop_clip( );

			// barrinha de rolagem
			if ( max_scroll > 0.0f )
			{
				const auto track = xui::rect{ view.right( ) - 4.0f, view.y, 3.0f, view.h };
				const auto thumb_h = std::max( 24.0f, view.h * ( k_view_h / content_h ) );
				const auto thumb_y = track.y + ( track.h - thumb_h ) * ( g_grid_scroll / max_scroll );
				pdl.rect_filled( track.x, track.y, track.w, track.h, tokens::col_text_dim.alpha( 30 ), xdraw::corner_radius{ 1.5f } );
				pdl.rect_filled( track.x, thumb_y, track.w, thumb_h, tokens::col_text.alpha( 140 ), xdraw::corner_radius{ 1.5f } );
			}

			xui::end_popup( );
		}

		void draw_look( )
		{
			if ( !xui::begin_child( "LOOK##mat_look", 0.0f ) )
				return;

			xui::text( "look", tokens::col_text );

			// tipo (shader) com nome amigavel
			{
				const auto id = xui::make_id( "type##matq" );
				if ( !xui::overlays::find( id ) )
				{
					g_shader_index = -1;
					for ( int i = 0; i < mp::k_shader_count; ++i )
					{
						if ( g_edit.shader == mp::k_shaders[ i ] )
							g_shader_index = i;
					}
				}
				xui::combo( "type##matq", g_shader_index, k_shader_labels, mp::k_shader_count );
				if ( g_shader_index >= 0 && g_shader_index < mp::k_shader_count && g_edit.shader != mp::k_shaders[ g_shader_index ] )
				{
					// base que funciona no shader novo + cor/textura/uv portados (ou o
					// que era, se esse tipo ja foi visitado)
					switch_shader( mp::k_shaders[ g_shader_index ] );
					g_remove_index = 0;
					mark_changed( );
				}
			}

			const auto wire = shader_is( { "tools_wireframe.vfx" } );
			const auto textured = !shader_is( { "solidcolor.vfx", "tools_wireframe.vfx" } );
			const auto uv = shader_is( { "csgo_unlitgeneric.vfx", "csgo_complex.vfx", "csgo_character.vfx", "csgo_effects.vfx" } );

			// textura principal: linha com a miniatura atual + engrenagem que abre
			// a grade de miniaturas (texturas do proprio jogo)
			if ( textured )
				draw_texture_picker( );

			quick_param( wire ? "g_vOverrideColor" : "g_vColorTint", "color", 0, "brightness" );

			if ( shader_is( { "csgo_complex.vfx", "csgo_character.vfx", "csgo_effects.vfx" } ) )
				quick_param( "g_flOpacityScale", "opacity", 1, {}, 1.0f, 1.0f );

			if ( shader_is( { "csgo_complex.vfx" } ) )
			{
				const auto had_glow = find_param( "F_SELF_ILLUM" ) >= 0 && g_edit.params[ static_cast< std::size_t >( find_param( "F_SELF_ILLUM" ) ) ].v[ 0 ] != 0.0f;
				if ( quick_param( "F_SELF_ILLUM", "glow", 2 ) && !had_glow && find_param( "g_tSelfIllumMask" ) < 0 )
					set_texture( "g_tSelfIllumMask", "materials/dev/primary_white_color_tga_21186c76.vtex" );
				if ( find_param( "F_SELF_ILLUM" ) >= 0 && g_edit.params[ static_cast< std::size_t >( find_param( "F_SELF_ILLUM" ) ) ].v[ 0 ] != 0.0f )
					quick_param( "g_flSelfIllumBrightness", "glow strength", 3, {}, 1.0f, 10.0f );
			}
			if ( shader_is( { "csgo_effects.vfx" } ) )
			{
				quick_param( "g_flColorBoost", "glow strength", 3, {}, 1.0f, 20.0f );
				quick_param( "g_flFresnelExponent", "rim (edge glow)", 4, {}, 1.0f, 10.0f );
			}
			if ( shader_is( { "csgo_effects.vfx", "csgo_character.vfx" } ) )
				quick_param( "F_ADDITIVE_BLEND", "additive (brighter, see-through)", 5 );
			if ( shader_is( { "csgo_character.vfx" } ) )
				quick_param( "g_flIridescentStrength", "iridescence", 6, {}, 1.5f, 10.0f );
			if ( shader_is( { "csgo_complex.vfx", "csgo_character.vfx" } ) )
				quick_param( "g_flMetalness", "metallic", 7, {}, 0.0f, 1.0f );
			if ( wire )
				quick_param( "g_LineThickness", "line thickness", 8, {}, 1.0f, 5.0f );

			if ( !wire && !shader_is( { "solidcolor.vfx" } ) )
				quick_param( "F_RENDER_BACKFACES", "double sided", 9 );

			if ( uv )
				quick_param( "g_vTexCoordScrollSpeed", "scroll", 10, {}, -1.0f, 1.0f );

			xui::color_picker( "preview tint (preview only)##mpc", g_preview_color );
			xui::end_child( );
		}

		void draw_animation( )
		{
			if ( !xui::begin_child( "ANIMATION##mat_anim", 0.0f ) )
				return;

			xui::text( "animation", tokens::col_text );
			if ( !mp::is_animated( g_edit ) )
				wrapped_text( "Static - set a scroll above to animate", tokens::col_text_dim );

			auto changed = false;
			changed |= xui::slider_float( "speed##mpa", g_edit.anim.speed, 0.0f, 5.0f, "%.2fx" );
			changed |= xui::slider_float( "direction##mpa", g_edit.anim.direction, -180.0f, 180.0f, "%.0f deg" );
			changed |= xui::slider_float( "pattern size##mpa", g_edit.anim.scale, 0.1f, 8.0f, "%.2fx" );

			auto sheet = false;
			for ( const auto& q : g_edit.params )
				sheet |= q.name == "F_TEXTURE_ANIMATION" && q.v[ 0 ] != 0.0f;
			if ( sheet || !g_edit.anim.sequence.empty( ) )
				changed |= xui::slider_float( "fps (0 = file)##mpa", g_edit.anim.fps, 0.0f, 60.0f, "%.0f" );

			if ( changed )
				mark_changed( );

			xui::end_child( );
		}

		enum class group : int { colors, values, flags, motion, textures };

		group group_of( const mp::param& p )
		{
			switch ( p.kind )
			{
			case mp::param_kind::flag:
			case mp::param_kind::boolean: return group::flags;
			case mp::param_kind::integer:
			case mp::param_kind::number: return group::values;
			case mp::param_kind::texture: return group::textures;
			case mp::param_kind::vector: return is_color_vector( p ) ? group::colors : group::motion;
			}
			return group::values;
		}

		void draw_advanced( )
		{
			if ( !xui::begin_child( "PARAMETERS##mat_params", 0.0f ) )
				return;

			xui::checkbox( "advanced (all shader params)##mpadv", g_advanced );
			if ( !g_advanced.value )
			{
				xui::end_child( );
				return;
			}

			// shader cru
			{
				const auto id = xui::make_id( "shader##mate" );
				if ( !xui::overlays::find( id ) )
				{
					g_raw_shader_index = -1;
					for ( int i = 0; i < mp::k_shader_count; ++i )
					{
						if ( g_edit.shader == mp::k_shaders[ i ] )
							g_raw_shader_index = i;
					}
				}
				xui::combo( "shader##mate", g_raw_shader_index, mp::k_shaders, mp::k_shader_count );
				if ( g_raw_shader_index >= 0 && g_raw_shader_index < mp::k_shader_count && g_edit.shader != mp::k_shaders[ g_raw_shader_index ] )
				{
					switch_shader( mp::k_shaders[ g_raw_shader_index ] );
					g_remove_index = 0;
					mark_changed( );
				}
			}

			xui::text( "frame folder (optional)", tokens::col_text_dim );
			auto seq_changed = xui::text_input( "##mpa_seq", g_edit.anim.sequence, 200, "e.g. materials/chams/prism_vortex" );
			if ( !g_edit.anim.sequence.empty( ) )
				seq_changed |= xui::text_input( "##mpa_seqp", g_edit.anim.sequence_param, 64, "texture param for frames (g_tColor)" );
			if ( seq_changed )
				mark_changed( );

			constexpr const char* k_group_names[ ]{ "colors", "values", "shader flags", "uv & motion", "textures" };
			for ( int g = 0; g < 5; ++g )
			{
				auto any = false;
				for ( std::size_t i = 0; i < g_edit.params.size( ) && i < mp::k_max_params; ++i )
				{
					if ( static_cast< int >( group_of( g_edit.params[ i ] ) ) != g )
						continue;
					if ( !any )
					{
						xui::layout::separator( );
						xui::text( k_group_names[ g ], tokens::col_text );
						any = true;
					}
					if ( draw_param( i, g_edit.params[ i ] ) )
						mark_changed( );
				}
			}

			xui::layout::separator( );
			xui::text( "add parameter", tokens::col_text );
			xui::combo( "common##madd", g_common_index, k_common_params, k_common_count );
			xui::text_input( "##madd_name", g_add_name, 64, "or type a param name..." );
			if ( xui::button( "add##mate", xui::layout::item_width( ), 22.0f ) )
			{
				const std::string name = !g_add_name.empty( ) ? g_add_name
					: std::string( k_common_params[ std::clamp( g_common_index, 0, k_common_count - 1 ) ] );
				if ( add_param( name ) )
					g_add_name.clear( );
			}

			if ( !g_edit.params.empty( ) )
			{
				xui::text( "remove parameter", tokens::col_text );
				std::vector<const char*> pnames{};
				for ( const auto& q : g_edit.params )
					pnames.push_back( q.name.c_str( ) );
				g_remove_index = std::clamp( g_remove_index, 0, static_cast< int >( pnames.size( ) ) - 1 );
				xui::combo( "param##mrem", g_remove_index, pnames.data( ), static_cast< int >( pnames.size( ) ) );
				if ( xui::button( "remove##mate", xui::layout::item_width( ), 22.0f ) )
				{
					const auto idx = static_cast< std::size_t >( std::clamp( g_remove_index, 0, static_cast< int >( g_edit.params.size( ) ) - 1 ) );
					set_status( std::format( "removed {}", g_edit.params[ idx ].name ), true );
					g_edit.params.erase( g_edit.params.begin( ) + static_cast< std::ptrdiff_t >( idx ) );
					g_remove_index = 0;
					mark_changed( );
				}
			}

			xui::end_child( );
		}

		void draw_right( )
		{
			if ( !g_has_edit )
			{
				if ( xui::begin_child( "##mat_editor", 0.0f ) )
				{
					wrapped_text( "Open a material on the left", tokens::col_text_dim );
					wrapped_text( "Everything you change saves by itself", tokens::col_text_dim );
					if ( !g_status.empty( ) )
						xui::text( xui::truncate( g_status, xui::layout::avail( ).first ), g_status_ok ? tokens::col_text_dim : k_col_error );
					xui::end_child( );
				}
				return;
			}

			draw_header( );
			draw_look( );
			draw_animation( );
			draw_advanced( );
			tick_live( );
		}

	} // namespace materials_tab

	// Mesmo painel nativo do preview de ESP (C_CSGO_PreviewPlayer), mas o chams
	// do modelo vira o preset selecionado (player.chams.cpp, set_preview_material).
	void menu::submit_material_preview( ) const
	{
		if ( this->m_tab != static_cast< int >( tab::visuals ) || this->m_subtab != 5 || !this->m_open )
		{
			// saiu da aba / fechou o menu: grava o que ainda estava pendente
			materials_tab::flush( );
			features::esp::player::chams::set_preview_material( -1 );
			auto& c = xui::ctx( );
			if ( c.active_slider == reinterpret_cast< std::uintptr_t >( &materials_tab::g_preview_split ) )
				c.active_slider = xui::null_id;
			return;
		}

		const auto& edit = materials_tab::g_edit;
		if ( materials_tab::g_has_edit && edit.slot >= 0 )
		{
			features::esp::player::chams::set_preview_material(
				static_cast< int >( settings::esp::make_custom_cham( static_cast< std::uint8_t >( edit.slot ) ) ),
				materials_tab::g_preview_color.val );
		}
		else
		{
			// sem preset: modelo puro, mas o chams ainda precisa casar o par
			features::esp::player::chams::set_preview_material( features::esp::player::chams::k_preview_plain );
		}

		auto& econ = features::changer::g_econ_item_system;
		const features::changer::econ_item_system::item_def* agent{};
		for ( const auto* candidate : econ.agents( ) )
		{
			if ( ( candidate->team( ) == 3 || candidate->team( ) == 0 ) && !candidate->model_player.empty( ) )
			{
				agent = candidate;
				break;
			}
		}
		if ( !agent )
		{
			return;
		}

		auto request = features::preview::make_agent_request( static_cast< std::uint16_t >( agent->def_index ) );
		request.compare_chams = true;
		request.viewport_w = 236;
		request.viewport_h = 420;
		features::preview::submit( request );
	}

	void menu::draw_material_preview( float reveal ) const
	{
		if ( this->m_tab != static_cast< int >( tab::visuals ) || this->m_subtab != 5 )
		{
			return;
		}

		const auto fade = std::clamp( reveal, 0.0f, 1.0f );
		if ( fade < 0.02f )
		{
			return;
		}
		const auto alpha = [ fade ]( float value )
		{
			return static_cast< std::uint8_t >( std::clamp( value * fade, 0.0f, 255.0f ) );
		};

		// Island: card de vidro igual aos outros. Com largura sobrando ele entra no
		// layout do corpo, como 3a coluna (draw_materials estreita as outras duas);
		// senao fica solto a direita do menu, alinhado com o topo dos cards.
		constexpr auto k_height{ 440.0f };
		const auto body_w = island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w );
		const auto docked = materials_tab::preview_docked( body_w );
		const auto panel_x = docked
			? this->m_body_x + materials_tab::docked_col_w( body_w ) * 2.0f + tokens::gap * 2.0f
			: this->m_x + this->m_w + 22.0f;
		const auto panel = xui::rect{ std::floor( panel_x ), std::floor( this->m_body_y ), materials_tab::k_preview_w, std::min( k_height, this->m_body_h - 12.0f ) };

		const auto [vw, vh] = xdraw::viewport_size( );
		if ( !docked && panel.right( ) > static_cast< float >( vw ) )
		{
			return;
		}

		auto& dl = xdraw::get( xdraw::layer::middle );
		const auto& st = xui::ctx( ).style;
		{
			// mesmo vidro do card flutuante (begin_child com card_glass): sombra,
			// cena desfocada, tinta escura e filete. Nada de painel opaco proprio.
			const auto cr = st.card_rounding;
			for ( int i = 1; i <= 6; ++i )
			{
				const auto g = static_cast< float >( i ) * 4.0f;
				dl.rect_filled( panel.x - g, panel.y - g + 8.0f, panel.w + g * 2.0f, panel.h + g * 2.0f,
					xdraw::color{ 0, 0, 0, alpha( 21.0f - static_cast< float >( i ) * 3.0f ) }, xdraw::corner_radius{ cr + g } );
			}
			if ( fade > 0.98f )
			{
				dl.rect_filled_blurred( panel.x, panel.y, panel.w, panel.h, xdraw::corner_radius{ cr } );
			}
			dl.rect_filled( panel.x, panel.y, panel.w, panel.h, st.card_glass_bg.alpha( alpha( st.card_glass_bg.a ) ), xdraw::corner_radius{ cr } );
			dl.rect( panel.x, panel.y, panel.w, panel.h, st.card_glass_border.alpha( alpha( st.card_glass_border.a ) ), xdraw::corner_radius{ cr }, 1.0f );
		}

		// titulo do card = nome do preset, em negrito como nos outros cards; ponto
		// amarelo = nao salvo / aplicando
		// (vive ate o fim da funcao: truncate devolve string_view)
		const std::string title = materials_tab::g_has_edit ? materials_tab::g_edit.name : std::string( "Select a preset" );
		{
			const auto pending = materials_tab::g_has_edit && ( materials_tab::g_dirty || materials_tab::g_live_pending );
			// truncate mede na fonte normal; o negrito e mais largo, dai a folga
			const auto shown = xui::truncate( title, panel.w - 64.0f );
			const auto [tw, th] = xdraw::measure_text( shown, st.title_font );
			dl.text( panel.x + 14.0f, panel.y + 12.0f, shown, tokens::col_text.alpha( alpha( materials_tab::g_has_edit ? 255.0f : 170.0f ) ), st.title_font );
			if ( pending )
				dl.rect_filled( panel.x + 14.0f + tw + 7.0f, panel.y + 12.0f + th * 0.5f - 2.5f, 5.0f, 5.0f, materials_tab::k_col_warn.alpha( alpha( 230.0f ) ), xdraw::corner_radius{ 2.5f } );
		}

		const auto view = xui::rect{ panel.x + 10.0f, panel.y + 38.0f, panel.w - 20.0f, panel.h - 48.0f };

		// fundo do modelo: degrade leve pra o translucido/aditivo ter contraste
		dl.rect_filled_gradient( view.x, view.y, view.w, view.h,
			xdraw::color{ 34, 34, 40, alpha( 255 ) }, xdraw::color{ 34, 34, 40, alpha( 255 ) },
			xdraw::color{ 10, 10, 12, alpha( 255 ) }, xdraw::color{ 10, 10, 12, alpha( 255 ) }, xdraw::corner_radius{ 12.0f } );

		const auto split_hot = features::preview::update_comparison_split( view, materials_tab::g_preview_split, this->m_open && fade > 0.98f );

		// roda = zoom, botao direito = reset (so dentro do quadro)
		{
			auto& c = xui::ctx( );
			const auto& input = c.input;
			const auto hovered = this->m_open && fade > 0.98f && !c.overlay_blocking( ) && view.contains( input.mouse_x, input.mouse_y );
			if ( hovered && input.scroll_delta != 0.0f )
				materials_tab::g_preview_zoom = std::clamp( materials_tab::g_preview_zoom * std::pow( 0.9f, input.scroll_delta ), 0.35f, 1.0f );
			if ( hovered && input.rmb_clicked )
			{
				materials_tab::g_preview_zoom = 0.78f;
				materials_tab::g_preview_split = 0.5f;
			}
		}

		const auto frame = features::preview::get_frame( );
		const auto hidden_frame = features::preview::get_occluded_frame( );

		constexpr auto k_raise{ 0.05f };
		auto span_u = 1.0f;
		auto span_v = 1.0f;
		if ( frame.valid && frame.width && frame.height )
		{
			const auto source_aspect = static_cast< float >( frame.width ) / static_cast< float >( frame.height );
			const auto view_aspect = view.w / view.h;
			if ( view_aspect > source_aspect )
				span_v = source_aspect / view_aspect;
			else if ( view_aspect < source_aspect )
				span_u = view_aspect / source_aspect;
		}
		span_u *= materials_tab::g_preview_zoom;
		span_v *= materials_tab::g_preview_zoom;
		const auto center_v = std::clamp( 0.5f + k_raise * materials_tab::g_preview_zoom, span_v * 0.5f, 1.0f - span_v * 0.5f );

		if ( frame.valid && hidden_frame.valid && frame.width == hidden_frame.width && frame.height == hidden_frame.height )
		{
			features::preview::draw_comparison_images( dl, view, hidden_frame.texture, frame.texture, materials_tab::g_preview_split,
				0.5f - span_u * 0.5f, center_v - span_v * 0.5f, 0.5f + span_u * 0.5f, center_v + span_v * 0.5f,
				xdraw::color{ 255, 255, 255, alpha( 255 ) } );

			const float x = view.x + std::round( view.w * materials_tab::g_preview_split );
			const auto line = tokens::col_text_dim.alpha( alpha( split_hot ? 245.0f : 150.0f ) );
			dl.line( x, view.y, x, view.bottom( ), line );
			dl.rect_filled( x - 4, view.y + view.h * 0.5f - 11, 8, 22, tokens::col_elevated.alpha( alpha( 255 ) ), xdraw::corner_radius{ 3.0f } );
			dl.rect( x - 4, view.y + view.h * 0.5f - 11, 8, 22, line, xdraw::corner_radius{ 3.0f } );

		}
		else
		{
			menu::draw_loading_spinner( view, reveal );
			const auto* status = features::preview::status_text( );
			const std::string note = std::format( "Model preview: {}", status ? status : "starting" );
			const auto shown = xui::truncate( note, view.w );
			const auto [tw, th] = xdraw::measure_text( shown );
			dl.text( view.x + ( view.w - tw ) * 0.5f, view.bottom( ) - th - 4.0f, shown, tokens::col_text_dim.alpha( alpha( 170.0f ) ) );
		}

	}

	void menu::draw_materials( float group_w ) const
	{
		(void) group_w;

		// Island: campos e botoes desta aba sao chips (branco 10%, raio 10) em vez
		// da borda fina de antes — continuam visiveis sobre o vidro escuro do card
		const island::chip_style chips{ 24.0f };

		// com o preview encaixado no corpo (menu largo) as duas colunas cedem a
		// faixa da direita pra ele; ver draw_material_preview
		const auto body_w = island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w );
		const auto col_w = materials_tab::preview_docked( body_w )
			? materials_tab::docked_col_w( body_w )
			: ( this->m_body_w - tokens::gap ) * 0.5f;

		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );
		if ( !xui::begin_column( "##mat_col_left", col_w, this->m_body_h ) )
		{
			return;
		}
		materials_tab::draw_left( );
		xui::end_column( );

		xui::layout::set_cursor( this->m_body_x - this->m_x + col_w + tokens::gap, this->m_body_y - this->m_y );
		if ( !xui::begin_column( "##mat_col_right", col_w, this->m_body_h ) )
		{
			return;
		}
		materials_tab::draw_right( );
		xui::end_column( );
	}

} // namespace rendering
