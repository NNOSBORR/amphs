#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/misc/region_changer.hpp>
#include <core/features/misc/performance.hpp>
#include <utilities/grenade_cloud/grenade_cloud.hpp>

#include "../../rendering.hpp"

namespace rendering {

	namespace detail {

		constexpr const char* sound_types[ ]{ "shop click", "home click", "bell", "killcard", "bullet casing", "coin pickup", "item drop", "popcan", "key press", "custom" };
		constexpr auto k_sound_type_count{ static_cast< int >( std::size( sound_types ) ) };

		void draw_custom_sound_picker( config::str& file_setting, std::string_view combo_label, std::string_view preview_id, float preview_volume )
		{
			const auto files = features::misc::impacts::list_custom_sounds( );

			static std::vector<std::string> cached_files{};
			static std::vector<const char*> cached_ptrs{};
			cached_files = files;
			cached_ptrs.clear( );
			cached_ptrs.reserve( cached_files.size( ) );

			for ( const auto& file : cached_files )
			{
				cached_ptrs.push_back( file.c_str( ) );
			}

			if ( !cached_ptrs.empty( ) )
			{
				auto selected{ 0 };
				for ( auto i = 0; i < static_cast< int >( cached_files.size( ) ); ++i )
				{
					if ( cached_files[ static_cast< std::size_t >( i ) ] == file_setting.value )
					{
						selected = i;
						break;
					}
				}

				if ( xui::combo( combo_label, selected, cached_ptrs.data( ), static_cast< int >( cached_ptrs.size( ) ) ) )
				{
					file_setting = cached_files[ static_cast< std::size_t >( selected ) ];
				}
			}

			xui::text_input( "file", file_setting.value, 64, "hit.wav" );

			if ( xui::button( preview_id, 96.0f, 22.0f ) )
			{
				features::misc::g_impacts.play_custom_sound( file_setting.value, preview_volume );
			}
		}
		// "steal name": lista os jogadores da partida e copia o nick escolhido pro
		// campo de nome do name changer. So leitura — nada e aplicado sem o botao.
		// Corta no limite de BYTES do campo sem partir codepoint no meio. O substr
		// cru picava um nick russo/japones ao meio e o que sobrava era UTF-8 invalido,
		// entao o nome inteiro virava lixo em vez de so ficar curto.
		[[nodiscard]] std::string utf8_truncate( std::string_view text, std::size_t max_bytes )
		{
			if ( text.size( ) <= max_bytes )
			{
				return std::string{ text };
			}

			auto cut = max_bytes;
			while ( cut > 0 && ( static_cast< unsigned char >( text[ cut ] ) & 0xC0 ) == 0x80 )
			{
				--cut;
			}

			return std::string{ text.substr( 0, cut ) };
		}

		// CS2 aceita bem mais que 32 bytes no userinfo, e nick multibyte estoura
		// esse limite com poucos caracteres (japones = 3 bytes por letra).
		constexpr std::size_t k_name_max_bytes{ 64 };

		void draw_name_stealer( config::str& name_setting, xui::setting& override_name, float width )
		{
			const auto players = features::misc::other::list_match_players( );

			static std::vector<std::string> cached_labels{};
			static std::vector<const char*> cached_ptrs{};
			cached_labels.clear( );
			cached_ptrs.clear( );
			cached_labels.reserve( players.size( ) );
			cached_ptrs.reserve( players.size( ) );

			for ( const auto& player : players )
			{
				cached_labels.push_back( ( player.is_enemy ? "[enemy] " : "[team] " ) + player.name );
			}

			// os c_str() so podem ser coletados depois do vector parar de crescer
			for ( const auto& label : cached_labels )
			{
				cached_ptrs.push_back( label.c_str( ) );
			}

			if ( cached_ptrs.empty( ) )
			{
				xui::text( "no players in match", tokens::col_text_dim );
				return;
			}

			static auto selected{ 0 };
			if ( selected >= static_cast< int >( cached_ptrs.size( ) ) )
			{
				selected = 0;
			}

			xui::combo( "steal from##nc", selected, cached_ptrs.data( ), static_cast< int >( cached_ptrs.size( ) ) );

			if ( xui::button( "copy name##nc", width, 22.0f ) )
			{
				name_setting = utf8_truncate( players[ static_cast< std::size_t >( selected ) ].name, k_name_max_bytes );
				override_name.value = true;
			}
		}

		constexpr const char* marker_types[ ]{ "classic", "damage", "both", "fortnite" };
		// Animacoes de borda do postfx (world::screen_fx) — ordem = `style` do shader.
		constexpr const char* screen_fx_styles[ ]{ "pulse", "shockwave", "ripple", "electric",
			"glitch", "heartbeat", "neon", "flames" };
		constexpr auto k_screen_fx_style_count{ static_cast< int >( std::size( screen_fx_styles ) ) };
		static_assert( k_screen_fx_style_count == features::world::screen_fx::k_style_count );

		constexpr const char* accept_modes[ ]{ "accept", "accept + leave" };
		constexpr const char* scope_modes[ ]{ "default", "remove", "custom" };
		constexpr const char* scope_styles[ ]{ "lines", "classic" };
		constexpr const char* primary_weapons[ ]{ "none", "rifle", "scoped rifle", "scout", "awp", "auto sniper" };
		constexpr const char* secondary_weapons[ ]{ "none", "dual elites", "five-seven/tec-9", "deagle", "revolver" };
		constexpr const char* grenade_names[ ]{ "molotov", "he grenade", "smoke", "flashbang", "decoy" };

		// ORDEM ACOPLADA: 0 = random, 1..N tem que bater com detail::k_radio_lines
		// em core/features/misc/impl/chat.cpp. Mexeu la, mexe aqui.
		constexpr const char* voice_lines[ ]{
			"random", "cover me", "take the point", "hold position", "follow me",
			"taking fire", "go go go", "fall back", "stick together",
			"get in position", "storm the front", "report in", "roger that",
			"enemy spotted", "need backup", "sector clear", "in position",
			"reporting in", "get out", "negative", "enemy down", "cheer"
		};
		constexpr auto k_voice_line_count{ static_cast< int >( std::size( voice_lines ) ) };

		// Chams do pet: mesma lista do menu.player.cpp (la e static interno). So os
		// materiais base; o layer occluded pega o gemeo ignorez na hora de aplicar.
		constexpr const char* k_chicken_cham_names[ ]{
			"flat", "metallic", "matte", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
			"shaded", "iridescent", "latex", "fresnel glow", "glass", "chrome", "crystal", "flow", "dark matter", "data", "purple glow", "metallic 2", "liquid", "weed", "wireframe", "ghost"
		};
		constexpr settings::esp::cham_ids k_chicken_cham_ids[ ]{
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
		static_assert( std::size( k_chicken_cham_names ) == std::size( k_chicken_cham_ids ) );

		// O combo int guarda ponteiro pro indice entre frames: storage estatico.
		void draw_chicken_chams( const char* label, const char* popup_id, settings::esp::chams_layer& layer )
		{
			layer.material.value = settings::esp::to_visible_cham( layer.material.value );

			xui::checkbox( label, layer.enabled );
			if ( !xui::begin_popup( popup_id, 220.0f ) )
			{
				return;
			}

			static std::unordered_map<std::uintptr_t, int> storage{};
			const auto id = xui::make_id( "material" );
			auto& stored = storage[ id ];
			constexpr auto count = static_cast< int >( std::size( k_chicken_cham_names ) );

			if ( !xui::overlays::find( id ) )
			{
				stored = 0;
				for ( auto i = 0; i < count; ++i )
				{
					if ( k_chicken_cham_ids[ i ] == layer.material.value )
					{
						stored = i;
						break;
					}
				}
			}

			xui::combo( "material", stored, k_chicken_cham_names, count );
			if ( stored >= 0 && stored < count )
			{
				layer.material.value = k_chicken_cham_ids[ stored ];
			}

			xui::color_picker( "color", layer.color );
			xui::end_popup( );
		}

		constexpr const char* chicken_groups[ ]{ "my pet", "other pets", "map chickens" };
		constexpr const char* chicken_fonts[ ]{ "inter", "inter bold", "pixel" };
		constexpr const char* chicken_font_sizes[ ]{ "small", "medium", "large" };
		constexpr const char* chicken_text_styles[ ]{ "plain", "outline", "shadow" };


		// misc > exploit > region changer. A selecao espelha o firewall (permitida =
		// nao bloqueada) e so e ressincronizada quando o bloqueio real muda, pra nao
		// apagar o que o usuario esta marcando enquanto o ping atualiza.
		void draw_region_changer( float width )
		{
			namespace rc = features::misc::region_changer;

			static auto requested{ false };
			if ( !requested )
			{
				requested = true;
				rc::request_refresh( );
			}

			static rc::snapshot snap{};
			static auto seen_version{ ~0ull };
			static std::string seen_state{};
			static std::vector<std::string> labels{};
			static std::vector<const char*> ptrs{};
			static bool allowed[ 256 ]{};

			if ( const auto v = rc::version( ); v != seen_version )
			{
				seen_version = v;
				snap = rc::get( );

				std::string state{};
				auto any_blocked{ false };
				for ( const auto& r : snap.regions )
				{
					state += r.key;
					state += r.blocked ? '1' : '0';
					any_blocked |= r.blocked;
				}

				if ( state != seen_state )
				{
					seen_state = std::move( state );
					for ( std::size_t i = 0; i < std::size( allowed ); ++i )
					{
						allowed[ i ] = i < snap.regions.size( ) && any_blocked && !snap.regions[ i ].blocked;
					}
				}

				labels.clear( );
				for ( const auto& r : snap.regions )
				{
					if ( labels.size( ) >= std::size( allowed ) )
					{
						break;
					}
					labels.push_back( r.ping >= 0 ? std::format( "{}  [{} ms]", r.label, r.ping ) : r.label );
				}

				ptrs.clear( );
				for ( const auto& label : labels )
				{
					ptrs.push_back( label.c_str( ) );
				}
			}

			xui::text( snap.message.empty( ) ? "loading..." : snap.message, tokens::col_text_dim );

			const auto busy = snap.status == rc::state::loading || snap.status == rc::state::applying;

			if ( ptrs.empty( ) )
			{
				if ( !busy && xui::button( "retry##region", width, 22.0f ) )
				{
					rc::request_refresh( true );
				}
				// sem lista ainda da pra desfazer bloqueios antigos (vem do registro)
				if ( !busy && xui::button( "unblock all##region", width, 22.0f ) )
				{
					rc::unblock_all( );
				}
				return;
			}

			xui::multicombo( "play in##region", allowed, ptrs.data( ), static_cast< int >( ptrs.size( ) ) );

			if ( xui::button( "apply##region", width, 22.0f ) && !busy )
			{
				std::vector<bool> selection( ptrs.size( ) );
				auto any{ false };
				for ( std::size_t i = 0; i < selection.size( ); ++i )
				{
					selection[ i ] = allowed[ i ];
					any |= allowed[ i ];
				}

				// nada marcado = nao ha onde jogar: trata como desbloquear tudo
				if ( any )
				{
					rc::apply( selection );
				}
				else
				{
					rc::unblock_all( );
				}
			}

			if ( xui::button( "unblock all##region", width, 22.0f ) && !busy )
			{
				rc::unblock_all( );
			}

			if ( xui::button( "refresh##region", width, 22.0f ) && !busy )
			{
				rc::request_refresh( true );
			}

		}

		// ---- misc > grenades ------------------------------------------------

		using grenade_lineup = features::misc::grenade_helper::lineup;
		using grenade_nade = features::misc::grenade_helper::nade;
		using grenade_power = features::misc::grenade_helper::strength;

		constexpr const char* grenade_libraries[ ]{ "local", "public" };

		grenade_cloud::item lineup_to_cloud( const grenade_lineup& l, const std::string& map )
		{
			grenade_cloud::item it{};
			it.local_id = l.id;
			it.name = l.name;
			it.desc = l.desc;
			it.map = map;
			it.type = static_cast< int >( l.type );
			it.stand[ 0 ] = l.stand.x; it.stand[ 1 ] = l.stand.y; it.stand[ 2 ] = l.stand.z;
			it.land[ 0 ] = l.land.x; it.land[ 1 ] = l.land.y; it.land[ 2 ] = l.land.z;
			it.pitch = l.pitch;
			it.yaw = l.yaw;
			it.has_land = l.has_land;
			it.jump = l.jump;
			it.jump_delay_ticks = l.jump_delay_ticks;
			it.crouch = l.crouch;
			it.manual = l.manual;
			it.strength = static_cast< int >( l.power );
			it.power_fraction = l.power_fraction;
			it.run_ticks = l.run_ticks;
			it.strafe = l.strafe;
			return it;
		}

		grenade_lineup lineup_from_cloud( const grenade_cloud::item& it )
		{
			grenade_lineup l{};
			// id proprio da copia local: o "add" de duas pessoas diferentes nao colide
			l.id = "cloud-" + std::to_string( it.id );
			l.name = it.name;
			l.desc = it.author.empty( ) ? it.desc : ( it.desc.empty( ) ? "by " + it.author : it.desc + "\nby " + it.author );
			l.type = static_cast< grenade_nade >( std::clamp( it.type, 0, 4 ) );
			l.stand = { it.stand[ 0 ], it.stand[ 1 ], it.stand[ 2 ] };
			l.land = { it.land[ 0 ], it.land[ 1 ], it.land[ 2 ] };
			l.pitch = it.pitch;
			l.yaw = it.yaw;
			l.has_land = it.has_land;
			l.jump = it.jump;
			l.jump_delay_ticks = it.jump_delay_ticks;
			l.crouch = it.crouch;
			l.manual = it.manual;
			l.power = static_cast< grenade_power >( std::clamp( it.strength, 0, 2 ) );
			l.power_fraction = it.power_fraction;
			l.run_ticks = it.run_ticks;
			l.strafe = std::clamp( it.strafe, -1, 1 );
			return l;
		}

		std::string grenade_technique( bool jump, bool crouch, bool manual, int power, int run_ticks, int strafe = 0 )
		{
			const std::string run_word = run_ticks <= 0 ? std::string{} : strafe < 0 ? "run-left" : strafe > 0 ? "run-right" : "run";
			std::string out = !run_word.empty( ) ? run_word + ( jump ? " jump throw" : " throw" ) : ( jump ? "jump throw" : "throw" );
			if ( run_ticks > 0 ) out += " (" + std::to_string( run_ticks ) + " ticks)";
			if ( power == 1 ) out += ", middle";
			if ( power == 2 ) out += ", right click";
			if ( crouch ) out += ", crouch";
			if ( manual ) out += ", manual";
			return out;
		}

		std::string grenade_label( const grenade_lineup& l )
		{
			return std::string{ features::misc::grenade_helper::k_type_names[ static_cast< int >( l.type ) ] } + " | " + l.name;
		}

		// Aviso ao passar o mouse na ULTIMA linha desenhada (mesmo desenho do
		// tooltip do Safe Mode: camada top, fora do clip do card).
		void hover_tip( const char* title, const char* message, float min_x, float max_x )
		{
			const auto* win = xui::layout::current_window( );
			if ( !win || xui::search::crawling( ) )
			{
				return;
			}
			const auto& ui = xui::ctx( );
			const auto& last = win->last_item;
			const auto row = xui::rect{ win->bounds.x + last.x, win->bounds.y + last.y, last.w, last.h };
			const auto& clips = xui::draw::current( ).clip_stack;
			const auto pointer_visible = clips.empty( ) ||
				( ui.input.mouse_x >= clips.back( ).left && ui.input.mouse_x < clips.back( ).right &&
				  ui.input.mouse_y >= clips.back( ).top && ui.input.mouse_y < clips.back( ).bottom );
			if ( ui.overlay_blocking( ) || !pointer_visible || !ui.input.in_rect( row ) )
			{
				return;
			}

			constexpr xdraw::color amber{ 245, 195, 65, 255 };
			const auto title_size = xdraw::measure_text( title );
			const auto message_size = xdraw::measure_text( message );
			const auto width = std::max( title_size.first, message_size.first ) + 20.0f;
			const auto height = title_size.second + message_size.second + 22.0f;
			const auto box = xui::rect{ std::max( min_x, std::min( row.x, max_x - width ) ), row.bottom( ) + 6.0f, width, height };
			auto& tip = xdraw::get( xdraw::layer::top );
			tip.rect_filled( box.x, box.y, box.w, box.h, xdraw::color{ 22, 22, 26, 250 }, xdraw::corner_radius{ 4.0f } );
			tip.rect( box.x, box.y, box.w, box.h, amber.alpha( 150 ), xdraw::corner_radius{ 4.0f } );
			tip.text( box.x + 10.0f, box.y + 9.0f, title, amber );
			tip.text( box.x + 10.0f, box.y + 13.0f + title_size.second, message, tokens::col_text_dim );
		}

		// Performance mode (card proprio na coluna direita de misc > other).
		// Preset balanced/max: os toggles do custom espelham o preset, entao
		// mexer em qualquer um parte do que estava valendo e vira "custom".
		void draw_performance( )
		{
			namespace perf = features::misc::performance;
			auto& cfg = settings::g_misc.m_performance;
			static constexpr const char* presets[ ]{ "off", "balanced", "max fps", "custom" };

			cfg.preset.value = std::clamp( cfg.preset.value, 0, 3 );
			xui::combo( "performance mode##perf", cfg.preset.value, presets, 4 );
			const auto preset = std::clamp( cfg.preset.value, 0, 3 );
			if ( !perf::toggles_match_preset( preset ) )
			{
				perf::seed_toggles_from_preset( preset );
			}

			const auto to_custom = [ &cfg ]( bool changed )
				{
					if ( changed && cfg.preset.value != perf::custom )
					{
						cfg.preset.value = perf::custom;
					}
				};

			xui::text( "custom options", tokens::col_text_dim );
			if ( xui::begin_popup( "##perf_options_popup", 250.0f ) )
			{
				xui::text( preset == perf::custom ? "custom" : "editing switches to custom", tokens::col_text_dim );
				to_custom( xui::checkbox( "disable amphs postfx##perf", cfg.postfx_off ) );
				to_custom( xui::checkbox( "pause weather##perf", cfg.world_fx_off ) );
				to_custom( xui::checkbox( "no 3d skybox##perf", cfg.no_3d_skybox ) );
				to_custom( xui::checkbox( "no decals##perf", cfg.no_decals ) );
				to_custom( xui::checkbox( "reduce shadows##perf", cfg.reduce_shadows ) );
				if ( cfg.reduce_shadows.value )
				{
					to_custom( xui::slider_float( "shadow distance##perf", cfg.shadow_distance.value, 200.0f, 4000.0f, "%.0f" ) );
				}
				to_custom( xui::checkbox( "no dynamic shadows##perf", cfg.no_shadows ) );
				to_custom( xui::checkbox( "low particle detail##perf", cfg.low_particles ) );
				to_custom( xui::checkbox( "fewer ragdolls##perf", cfg.fewer_ragdolls ) );
				if ( cfg.fewer_ragdolls.value )
				{
					to_custom( xui::slider_int( "ragdoll limit##perf", cfg.ragdoll_limit.value, 1, 16 ) );
				}
				to_custom( xui::checkbox( "skip ropes and ssao##perf", cfg.cosmetic_off ) );

				// opt-in em qualquer preset ligado; nenhum preset liga sozinho
				xui::text( "windows (opt-in)", tokens::col_text_dim );
				xui::checkbox( "high process priority##perf", cfg.high_priority );
				xui::checkbox( "1ms timer resolution##perf", cfg.timer_resolution );

				const auto r = perf::get_readout( );
				char status[ 96 ]{};
				std::snprintf( status, sizeof( status ), "convars: %d ok, %d blocked, %d missing",
					r.convars_applied, r.convars_blocked, r.convars_missing );
				xui::text( status, tokens::col_text_dim );
				xui::end_popup( );
			}

			const auto r = perf::get_readout( );
			char line[ 128 ]{};
			if ( r.valid )
			{
				std::snprintf( line, sizeof( line ), "%.0f fps   %.2f ms   1%% low %.0f", r.fps, r.avg_ms, r.low1_fps );
			}
			else
			{
				std::snprintf( line, sizeof( line ), "measuring..." );
			}
			xui::text( line, tokens::col_text_dim );

			xui::checkbox( "show amphs cost##perf", cfg.show_cost );
			if ( cfg.show_cost.value && r.cost_valid )
			{
				using b = perf::bucket;
				const auto at = [ &r ]( b which ) { return r.cost_ms[ static_cast< std::size_t >( which ) ]; };
				std::snprintf( line, sizeof( line ), "amphs %.2f ms/frame",
					at( b::overlay ) + at( b::game ) + at( b::world ) + at( b::chams ) );
				xui::text( line, tokens::col_text_dim );
				std::snprintf( line, sizeof( line ), "ui %.2f  game %.2f  world %.2f  chams %.2f",
					at( b::overlay ), at( b::game ), at( b::world ), at( b::chams ) );
				xui::text( line, tokens::col_text_dim );
			}
			xui::checkbox( "performance overlay##perf", cfg.overlay );
		}

		// combo de strings dinamicas: os c_str() precisam viver ate o proximo frame
		struct dynamic_combo
		{
			std::vector<std::string> labels{};
			std::vector<const char*> ptrs{};
			int selected{};

			bool draw( std::string_view label )
			{
				ptrs.clear( );
				for ( const auto& s : labels ) ptrs.push_back( s.c_str( ) );
				if ( ptrs.empty( ) ) return false;
				selected = std::clamp( selected, 0, static_cast< int >( ptrs.size( ) ) - 1 );
				return xui::combo( label, selected, ptrs.data( ), static_cast< int >( ptrs.size( ) ) );
			}
		};

	} // namespace detail

	void menu::draw_movement( float group_w )
	{
		if ( this->m_subtab == 1 )
		{
			this->draw_movement_record( group_w );
			return;
		}

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto col_w = ( content_w - tokens::gap ) * 0.5f;
		const auto right_x = content_x + col_w + tokens::gap;
		const auto body_h = this->m_body_h;

		const auto subtab = this->m_subtab;

		xui::layout::set_cursor( content_x - wx, body_y - wy );

		if ( subtab == 0 )
		{
			auto& mov = settings::g_movement;

			if ( !xui::begin_column( "##misc_col_movement", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "MOVEMENT##misc_movement", 0.0f ) )
			{
				// 10-12 tarde: safe_mode nao bloqueia mais movimento. Observacao
				// em jogo foi que o VACLive marca pelo evento de kill (aim/HS%),
				// nao por padrao de movimentacao. Subtick strafe/edgebug/pixel
				// surf dependem so do proprio toggle.
				xui::checkbox( "bhop", mov.bhop );
				// 10-17: miss chance (default 15%) rodava sem slider = 15% dos
				// hops perdidos sem o usuario poder mudar. 0 = bhop perfeito.
				if ( xui::begin_popup( "##bhop_popup", 220.0f ) )
				{
					xui::slider_int( "miss chance##bhop", mov.bhop_miss_chance.value, 0, 50, "%d%%" );
					xui::end_popup( );
				}
				// 10-28: air strafe de volta, agora o port da NL (airstrafe.cpp).
				xui::checkbox( "air strafe", mov.airstrafe );
				if ( xui::begin_popup( "##airstrafe_popup", 260.0f ) )
				{
					xui::checkbox( "avoid collisions##as", mov.airstrafe_avoid_collisions );
					// Igual a NL: com movement keys + stop on key release, o modo
					// view angles nao tem efeito (tecla solta = freia).
					if ( !( mov.airstrafe_movement_keys.value && mov.airstrafe_stop_release.value ) )
						xui::checkbox( "view angles##as", mov.airstrafe_view_angles );
					xui::checkbox( "movement keys##as", mov.airstrafe_movement_keys );
					xui::checkbox( "only while holding jump##as", mov.airstrafe_only_jump );
					xui::checkbox( "stop on shift key##as", mov.airstrafe_stop_shift );
					if ( mov.airstrafe_movement_keys.value )
						xui::checkbox( "stop on key release##as", mov.airstrafe_stop_release );
					xui::slider_int( "subticks##as", mov.airstrafe_subticks.value, 0, 100, "%d%%" );
					xui::slider_int( "turn speed##as", mov.airstrafe_turn_speed.value, 0, 100, "%d%%" );
					if ( mov.airstrafe_avoid_collisions.value )
					{
						xui::slider_int( "corner distance##as", mov.airstrafe_corner_distance.value, 0, 201,
							mov.airstrafe_corner_distance.value >= 201 ? "inf" : "%d" );
						xui::slider_int( "wall slide##as", mov.airstrafe_wall_slide.value, 0, 90, "%d\xC2\xB0" );
					}
					xui::end_popup( );
				}
				xui::checkbox( "subtick strafe", mov.m_test_strafer.enabled );
				// 2026-10-04: wall jump assist, jump delay e contact marker fora do menu.
				// 2026-10-13: "advanced" saiu do menu (ruim em jogo); sem popup.
				// 2026-10-15: pixel surf e texture bug ocultos (features::k_hide_pixel_surf).
				if constexpr ( !features::k_hide_pixel_surf )
				{
					xui::checkbox( "pixel surf", mov.pixel_surf );
					// 2026-10-17: texture bug fora do menu (features::k_hide_texture_bug).
					// 2026-10-31: de volta como wall strafe (impl/texture_bug.cpp), bind V.
					if constexpr ( !features::k_hide_texture_bug )
					{
						xui::checkbox( "texture bug", mov.texture_bug );
						if ( xui::begin_popup( "##texture_bug_popup", 240.0f ) )
						{
							// Projecao do empurrao na velocidade; tem que ficar abaixo do cap 30 do ar.
							xui::slider_float( "magic##tb", mov.texture_bug_magic, 20.0f, 29.99f, "%.3f" );
							xui::slider_float( "wall distance##tb", mov.texture_bug_distance, 1.0f, 50.0f, "%.0f u" );
							xui::end_popup( );
						}
					}
				}
				xui::checkbox( "jumpbug", mov.jumpbug );
				xui::checkbox( "fastladder", mov.fastladder );
				// fireman retirado por enquanto (2026-09-27): religar descomentando aqui e em cheat.cpp
				// xui::checkbox( "instant fireman", mov.fireman );
				xui::checkbox( "edgejump", mov.edgejump );
				xui::checkbox( "edgestop", mov.edgestop );
				xui::checkbox( "edgebug", mov.edgebug );
				if ( xui::begin_popup( "##edgebug_popup", 240.0f ) )
				{
                    xui::checkbox( "edge indicator##eb", mov.edgebug_indicator );
                    xui::checkbox( "status##eb", mov.edgebug_readout );
                    xui::checkbox( "lock spot##eb", mov.edgebug_lock_spot );
                    // free yaw (subtick) is the default; this brings back the old heading in the command
                    xui::checkbox( "turn body with steer##eb", mov.steer_command_yaw );
					xui::end_popup( );
				}
				xui::checkbox( "slowwalk", mov.slowwalk );

				if ( xui::begin_popup( "##slowwalk_popup", 220.0f ) )
				{
					xui::slider_float( "speed", mov.slowwalk_speed, 1.0f, 100.0f, "%.0f%%" );
					xui::end_popup( );
				}
				// quick stop (2026-10-21): counter-strafe ao soltar W/A/S/D.
				xui::checkbox( "quick stop", mov.quickstop );
				// slide walk v2 (2026-10-19): impulso analogico invertido no fim do tick.
				xui::checkbox( "slide walk", mov.slidewalk );
				xui::checkbox( "blockbot", mov.m_blockbot.enabled );
				if ( xui::begin_popup( "##blockbot_popup", 240.0f ) )
				{
					auto& bb = mov.m_blockbot;
					xui::checkbox( "jump sync##bb", bb.jump_sync );
					xui::checkbox( "ignore enemies##bb", bb.ignore_enemies );
					xui::checkbox( "ignore teammates##bb", bb.ignore_teammates );
					xui::checkbox( "draw target##bb", bb.draw_target );
					xui::color_picker( "target color##bb", bb.target_color );
					xui::checkbox( "draw grid##bb", bb.draw_grid );
					xui::checkbox( "status##bb", bb.status );
					// -1 = default spot; the box is also draggable with the menu open.
					xui::slider_float( "status x##bb", bb.pos_x, -1.0f, 1.0f, "%.2f" );
					xui::slider_float( "status y##bb", bb.pos_y, -1.0f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				xui::end_child( );
			}

			xui::end_column( );
            xui::layout::set_cursor(right_x-wx,body_y-wy);
            if (!xui::begin_column("##misc_movement_events_column",col_w,body_h)) return;
            if (xui::begin_child("EVENTS##movement_events",0.f)) {
                auto& logs=mov.m_events;
                xui::text("Log events",tokens::col_text_dim);
                const auto row=[](const char* label,const char* id,auto& output,int fx_slot) {
                    xui::checkbox(label,output.enabled);
                    if (xui::begin_popup(id,240.f)) {
                        xui::checkbox("Hide screen log",output.hide_screen);
                        xui::checkbox("Chat event",output.chat);
                        xui::checkbox("Sound",output.sound);
                        if (output.sound.value) {
                            xui::combo("Sound type",output.sound_type.value,detail::sound_types,detail::k_sound_type_count);
                            xui::slider_float("Volume",output.volume,1.f,100.f,"%.0f%%");
                            if (output.sound_type.value==settings::misc::impacts::sound_type::custom)
                                detail::draw_custom_sound_picker(output.custom_sound,"File","Preview",output.volume.value);
                        }
                        xui::checkbox("Visual effect",output.visual);
                        if (output.visual.value) {
                                xui::combo("Style",output.style.value,detail::screen_fx_styles,detail::k_screen_fx_style_count);
                                xui::color_picker("Color",output.color);
                                xui::checkbox("Rainbow",output.rainbow);
                                xui::slider_float("Duration",output.duration,.1f,2.f,"%.1fs");
                                xui::slider_float("Strength",output.strength,1.f,100.f,"%.0f%%");
                                if (xui::button("Test",200.f,24.f)) features::world::g_screen_fx.fire_movement(fx_slot);
                        }
                        xui::end_popup();
                    }
                };
                using fx=features::world::screen_fx;
                if constexpr (!features::k_hide_pixel_surf) row("Pixel Surf","##pixel_event_options",logs.pixel,fx::pixel_surf);
                row("Edge Bug","##edge_event_options",logs.edge,fx::edge_bug);
                row("Jump Bug","##jump_event_options",logs.jump,fx::jump_bug);
                xui::slider_float("Screen log time",logs.feed_duration,2.f,20.f,"%.0fs");
                xui::end_child();
            }
            if (xui::begin_child("VELOCITY##movement_velocity",0.f)) {
                auto& hud=settings::g_misc.m_hud;
                xui::checkbox("key display",hud.m_ghost_keys.enabled);
                if (xui::begin_popup("##ghost_keys_popup",230.f)) {
                    auto& keys=hud.m_ghost_keys;
                    static const char* sources[]={"My keys","Ghost route"};
                    xui::combo("Source",keys.source.value,sources,2);
                    static const char* key_shows[]={"Always","Only when pressed"};
                    xui::combo("Show",keys.visibility.value,key_shows,2);
                    xui::slider_float("Size",keys.scale.value,.6f,2.f,"%.1fx");
                    xui::checkbox("Rainbow",keys.rainbow);
                    if (keys.rainbow.value) xui::slider_float("Rainbow speed",keys.rainbow_speed.value,.2f,4.f,"%.1fx");
                    else xui::color_picker("Color##ghost_keys",keys.color);
                    xui::slider_float("Background",keys.background.value,0.f,1.f,"%.2f");
                    if (keys.source.value==1) xui::checkbox("Route name",keys.header);
                    xui::end_popup();
                }
                xui::checkbox("PX / JB / EB",hud.m_move_indicators.enabled);
                if (xui::begin_popup("##move_indicators_popup",230.f)) {
                    auto& ind=hud.m_move_indicators;
                    static const char* layouts[]={"Row","Column"};
                    xui::combo("Layout",ind.layout.value,layouts,2);
                    static const char* indicator_shows[]={"Always","Only when it happens"};
                    xui::combo("Show##ind",ind.visibility.value,indicator_shows,2);
                    xui::slider_float("Size##ind",ind.scale.value,.6f,2.f,"%.1fx");
                    xui::checkbox("Rainbow##ind",ind.rainbow);
                    if (ind.rainbow.value) xui::slider_float("Rainbow speed##ind",ind.rainbow_speed.value,.2f,4.f,"%.1fx");
                    else xui::color_picker("Color##ind",ind.color);
                    xui::slider_float("Background##ind",ind.background.value,0.f,1.f,"%.2f");
                    xui::slider_float("Hold time",ind.hold.value,.2f,3.f,"%.1fs");
                    xui::end_popup();
                }
				xui::checkbox( "velocity counter", hud.m_velocity.counter );
                if (xui::begin_popup("##velocity_counter_popup",220.f)) {
                    static const char* sizes[]={"Small (12 px)","Medium (20 px)","Large (28 px)"};
                    xui::combo("Number size",hud.m_velocity.counter_size.value,sizes,3);
                    xui::color_picker("Color##counter",hud.m_velocity.color);
                    xui::end_popup();
                }
				xui::checkbox( "velocity chart", hud.m_velocity.chart );
				if ( xui::begin_popup( "##velocity_hud_popup", 220.0f ) )
				{
					xui::color_picker( "color##velocity", hud.m_velocity.color );
					xui::color_picker( "graph end##velocity", hud.m_velocity.chart_end_color );
					xui::slider_float( "bottom offset", hud.m_velocity.bottom_offset, 20.0f, 200.0f, "%.0f" );
					xui::slider_float( "chart width", hud.m_velocity.chart_width, 120.0f, 320.0f, "%.0f" );
					xui::slider_float( "chart height", hud.m_velocity.chart_height, 24.0f, 80.0f, "%.0f" );
					xui::end_popup( );
				}
				auto& trail = settings::g_movement.m_trail;
				xui::checkbox( "player trail", trail.enabled );
				if ( xui::begin_popup( "##player_trail_popup", 240.0f ) )
				{
					static const char* trail_types[ ]{ "Line", "Particles", "Line + particles" };
					xui::combo( "Trail type", trail.type.value, trail_types, static_cast<int>( std::size( trail_types ) ) );
					if ( trail.drops_particles( ) )
					{
						// ordem = STYLES de tools/playerfx/generate.py (indice persistido)
						static const char* styles[ ]{ "Aura", "Confetti", "Glitter", "Embers", "Leaves", "Orbs", "Dust", "Stars", "Snow" };
						static_assert( std::size( styles ) == settings::movement::trail::k_particle_styles );
						xui::combo( "Particles", trail.particle_style.value, styles, static_cast<int>( std::size( styles ) ) );
						xui::slider_float( "Particle density", trail.particle_density.value, 0.25f, 4.0f, "%.2fx" );
						xui::slider_float( "Particle size", trail.particle_size.value, 0.25f, 3.0f, "%.2fx" );
						xui::slider_float( "Particle spread", trail.particle_spread.value, 0.25f, 3.0f, "%.2fx" );
					}
					xui::color_picker( "Trail color", trail.color.value );
					xui::checkbox( "Trail rainbow", trail.rainbow );
					if ( trail.rainbow.value )
						xui::slider_float( "Rainbow speed", trail.rainbow_speed.value, 0.1f, 5.0f, "%.1fx" );
					xui::slider_float( "Fade time", trail.lifetime.value, 0.2f, 6.0f, "%.1f s" );
					if ( trail.draws_line( ) )
					{
						xui::slider_float( "Trail distance", trail.length.value, 32.0f, 2048.0f, "%.0f u" );
						xui::slider_float( "Trail width", trail.width.value, 0.5f, 6.0f, "%.1f px" );
						xui::checkbox( "Trail glow", trail.glow );
					}
					xui::end_popup( );
				}
                xui::end_child();
            }
            xui::end_column();

		}

	}

	void menu::draw_misc( float group_w ) const
	{
		auto& m = settings::g_misc;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto col_w = ( content_w - tokens::gap ) * 0.5f;
		const auto right_x = content_x + col_w + tokens::gap;
		const auto body_h = this->m_body_h;

		// Preserve the internal page identifiers used by existing controls.
		const auto subtab = this->m_subtab + 1;

		xui::layout::set_cursor( content_x - wx, body_y - wy );

		if ( subtab == 1 )
		{
			auto& impacts = m.m_impacts;
			auto& ab = m.m_autobuy;

			if ( !xui::begin_column( "##misc_col_other_left", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "IMPACTS##misc_impacts", 0.0f ) )
			{
				xui::checkbox( "hit logs", impacts.hit_log );
				if ( xui::begin_popup( "##hitlog_popup", 220.0f ) )
				{
					xui::slider_float( "duration##hl", impacts.hit_log_duration, 0.5f, 10.0f, "%.1fs" );
					xui::end_popup( );
				}

				xui::checkbox( "console logs", impacts.console_log );
				xui::checkbox( "chat logs", impacts.chat_log );

				xui::checkbox( "miss logs", impacts.miss_log );
				if ( xui::begin_popup( "##misslog_popup", 220.0f ) )
				{
					xui::slider_float( "duration##ml", impacts.miss_log_duration, 0.5f, 10.0f, "%.1fs" );
					xui::end_popup( );
				}

				xui::checkbox( "hit sound", impacts.hit_sound );
				if ( xui::begin_popup( "##hitsound_popup", 220.0f ) )
				{
					xui::combo( "type##hs", impacts.hit_sound_type.value, detail::sound_types, detail::k_sound_type_count );

					xui::slider_float( "volume##hs", impacts.hit_sound_volume, 1.0f, 100.0f, "%.0f%%" );

					if ( impacts.hit_sound_type.value == settings::misc::impacts::sound_type::custom )
					{
						detail::draw_custom_sound_picker( impacts.custom_hit_sound, "sound##hs", "preview##hs", impacts.hit_sound_volume.value );
					}

					xui::end_popup( );
				}

				xui::checkbox( "hit marker", impacts.hit_marker );
				if ( xui::begin_popup( "##hitmarker_popup", 220.0f ) )
				{
					xui::combo( "type##hm", impacts.hit_marker_type.value, detail::marker_types, 4 );

					xui::slider_float( "duration##hm", impacts.hit_marker_duration, 0.1f, 5.0f, "%.1fs" );
					xui::color_picker( "color##hm", impacts.hit_marker_color );
					xui::checkbox( "accumulate##hm", impacts.hit_marker_accumulate );

					if ( impacts.hit_marker_type.value == settings::misc::impacts::marker_type::fortnite )
					{
						xui::color_picker( "headshot##hm_fn", impacts.hit_marker_fortnite_headshot );
						xui::slider_float( "scale##hm_fn", impacts.hit_marker_fortnite_scale, 0.5f, 3.0f, "%.1fx" );
						xui::slider_float( "rise##hm_fn", impacts.hit_marker_fortnite_rise, 0.0f, 400.0f, "%.0fpx" );
					}

					xui::end_popup( );
				}

				xui::checkbox( "hit effect", impacts.hit_effect );
				if ( xui::begin_popup( "##hitfx_popup", 240.0f ) )
				{
					xui::combo( "style##hitfx", impacts.hit_effect_style.value, detail::screen_fx_styles, detail::k_screen_fx_style_count );
					xui::color_picker( "color##hitfx", impacts.hit_effect_color );
					xui::checkbox( "rainbow##hitfx", impacts.hit_effect_rainbow );
					xui::slider_float( "duration##hitfx", impacts.hit_effect_duration, 0.1f, 5.0f, "%.1fs" );
					xui::slider_float( "strength##hitfx", impacts.hit_effect_strength, 1.0f, 100.0f, "%.0f%%" );
					if ( xui::button( "test##hitfx", 200.0f, 24.0f ) )
					{
						features::world::g_screen_fx.fire_hit( );
					}
					xui::end_popup( );
				}

				xui::checkbox( "death sound", impacts.death_sound );
				if ( xui::begin_popup( "##deathsound_popup", 220.0f ) )
				{
					xui::combo( "type##ds", impacts.death_sound_type.value, detail::sound_types, detail::k_sound_type_count );

					xui::slider_float( "volume##ds", impacts.death_sound_volume, 1.0f, 100.0f, "%.0f%%" );

					if ( impacts.death_sound_type.value == settings::misc::impacts::sound_type::custom )
					{
						detail::draw_custom_sound_picker( impacts.custom_death_sound, "sound##ds", "preview##ds", impacts.death_sound_volume.value );
					}

					xui::end_popup( );
				}

				xui::checkbox( "kill effects", impacts.kill_effect );
				if ( xui::begin_popup( "##killfx_popup", 240.0f ) )
				{
					namespace killfx = features::misc::killfx;

					// game = stock vpk systems, custom = ours (embedded, editable knobs).
					// Switching source jumps to that source's first entry.
					static constexpr const char* k_sources[ ]{ "game", "custom" };
					const auto current = killfx::resolve( impacts.kill_effect_index.value );
					auto src = killfx::k_effects[ current ].src == killfx::source::custom ? 1 : 0;

					int indices[ killfx::k_effect_count ]{};
					const char* names[ killfx::k_effect_count ]{};

					if ( xui::segmented( "##killfx_source", src, k_sources, 2 ) )
					{
						if ( killfx::list( src ? killfx::source::custom : killfx::source::game, indices, names ) > 0 )
						{
							impacts.kill_effect_index.value = indices[ 0 ];
						}
					}

					const auto count = killfx::list( src ? killfx::source::custom : killfx::source::game, indices, names );

					// The combo's dropdown keeps a POINTER to `current` and writes the click
					// into it later (overlay pass) -> it must outlive this frame. Apply the
					// click on the frame combo() reports it, then resync from the config.
					static int s_selected{};
					if ( xui::combo( "effect##killfx", s_selected, names, count ) && s_selected >= 0 && s_selected < count )
					{
						impacts.kill_effect_index.value = indices[ s_selected ];
					}

					s_selected = 0;
					for ( auto i = 0; i < count; ++i )
					{
						if ( indices[ i ] == killfx::resolve( impacts.kill_effect_index.value ) )
						{
							s_selected = i;
						}
					}

					if ( killfx::has( killfx::resolve( impacts.kill_effect_index.value ), killfx::motion ) )
					{
						xui::slider_float( "speed##killfx", impacts.kill_effect_speed, 0.2f, 2.0f, "%.2fx" );
						xui::slider_float( "height##killfx", impacts.kill_effect_height, 0.3f, 2.5f, "%.2fx" );
						xui::slider_float( "size##killfx", impacts.kill_effect_size, 0.4f, 2.5f, "%.2fx" );
					}
					else if ( killfx::has( killfx::resolve( impacts.kill_effect_index.value ), killfx::contract ) )
					{
						xui::slider_float( "size##killfx", impacts.kill_effect_size, 0.4f, 2.5f, "%.2fx" );
						xui::slider_float( "density##killfx", impacts.kill_effect_density, 0.25f, 2.5f, "%.2fx" );
						xui::slider_float( "duration##killfx", impacts.kill_effect_duration, 0.3f, 3.0f, "%.2fx" );
						xui::slider_float( "speed##killfx", impacts.kill_effect_speed, 0.3f, 3.0f, "%.2fx" );
					}
					else if ( !killfx::has( killfx::resolve( impacts.kill_effect_index.value ), killfx::bound ) )
					{
						xui::slider_float( "intensity##killfx", impacts.kill_effect_intensity, 0.0f, 1.0f, "%.2f" );
					}

					if ( killfx::supports_color( killfx::resolve( impacts.kill_effect_index.value ) ) )
					{
						xui::checkbox( "custom color##killfx", impacts.kill_effect_custom_color );
						if ( impacts.kill_effect_custom_color )
						{
							xui::color_picker( "color##killfx", impacts.kill_effect_color );
						}
					}

					xui::end_popup( );
				}

				xui::checkbox ("scoreboard weapons", m.m_scoreboard_weapons.enabled);
				if (xui::begin_popup ("##scoreboardeq_popup", 220.0f)) {
					xui::color_picker ("color##scoreboardeq", m.m_scoreboard_weapons.color);
					xui::end_popup ();
				}

				// "<nick> bought [icones]" — widget arrastavel com o menu aberto
				xui::checkbox( "buy log", m.m_buy_log.enabled );
				if ( xui::begin_popup( "##buylog_popup", 220.0f ) )
				{
					xui::checkbox( "enemies only##buylog", m.m_buy_log.enemies_only );
					xui::end_popup( );
				}

				// PluginSense-style: manda uma msg no chat toda vez que voce mata alguem.
				xui::checkbox( "kill say", m.m_kill_say.enabled );
				if ( xui::begin_popup( "##killsay_popup", 240.0f ) )
				{
					xui::text_input( "message##ks", m.m_kill_say.message.value, 128, "ez" );
					xui::end_popup( );
				}

				// PluginSense-style: fica repetindo uma msg no chat a cada N segundos.
				xui::checkbox( "chat spammer", m.m_chat_spammer.enabled );
				if ( xui::begin_popup( "##chatspam_popup", 240.0f ) )
				{
					xui::text_input( "message##cs", m.m_chat_spammer.message.value, 128, "amphs.club" );
					xui::slider_float( "delay##cs", m.m_chat_spammer.delay, 0.5f, 30.0f, "%.1fs" );
					xui::end_popup( );
				}

				// dispara as radio commands do jogo, entao sai a voz do personagem.
				xui::checkbox( "voice spammer", m.m_voice_spammer.enabled );
				if ( xui::begin_popup( "##voicespam_popup", 240.0f ) )
				{
					xui::combo( "line##vs", m.m_voice_spammer.line, detail::voice_lines, detail::k_voice_line_count );
					// minimo 1s: abaixo disso o anti-spam de radio do server descarta.
					xui::slider_float( "delay##vs", m.m_voice_spammer.delay, 1.0f, 30.0f, "%.1fs" );
					xui::end_popup( );
				}

				// bullet impacts e bullet tracers foram para world > world visuals

				xui::end_child( );
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );

			if ( !xui::begin_column( "##misc_col_other_right", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "OTHER##misc_other", 0.0f ) )
			{
				// ragdoll anti-gravity mudou para a aba players, junto do ragdoll chams

				xui::checkbox( "reveal radar", m.reveal_radar );
				// independentes: so o painel, so o chat, ou os dois
				xui::checkbox( "reveal votes overlay", m.reveal_votes );
				xui::checkbox( "reveal votes chat", m.reveal_votes_chat );
				xui::checkbox( "preserve killfeed", m.preserve_killfeed );
				xui::checkbox( "disable game logs", m.disable_game_logs );

				xui::checkbox( "auto accept", m.auto_accept );
				if ( xui::begin_popup( "##autoaccept_popup", 220.0f ) )
				{
					xui::combo( "mode##aa", m.accept_mode, detail::accept_modes, 2 );
					xui::slider_float( "delay##aa", m.accept_delay, 0.0f, 10.0f, "%.1fs" );
					xui::end_popup( );
				}
				xui::checkbox( "cancel match button", m.accept_cancel_button );

				// morto: mouse1 = proximo alvo, mouse2 = anterior (inimigos incluidos)
				xui::checkbox( "spectate enemies", m.spec_enemies );

				// sem input real por N s: pulsa frente/tras pra nao tomar kick por idle
				xui::checkbox( "anti afk", m.anti_afk );
				if ( xui::begin_popup( "##antiafk_popup", 220.0f ) )
				{
					xui::slider_float( "idle time##afk", m.anti_afk_interval, 5.0f, 120.0f, "%.0fs" );
					xui::end_popup( );
				}

				// auto sv_cheats (local) e sempre ativo: sem checkbox (other::do_auto_sv_cheats)

				xui::checkbox( "auto buy", ab.enabled );
				if ( xui::begin_popup( "##autobuy_popup", 220.0f ) )
				{
					xui::combo( "primary##ab", ab.primary_weapon, detail::primary_weapons, 6 );
					xui::combo( "secondary##ab", ab.secondary_weapon, detail::secondary_weapons, 5 );
					xui::checkbox( "armor##ab", ab.armor );
					xui::checkbox( "defuser##ab", ab.defuser );
					xui::checkbox( "taser##ab", ab.taser );
					xui::multicombo( "grenades##ab", ab.grenades, detail::grenade_names, 5 );
					xui::end_popup( );
				}

				// clantag and the name override are one feature (settings::name_changer)
				// and share a row: the column has no room for one row per toggle.
				xui::checkbox( "name changer", m.m_name_changer.override_name );
				if ( xui::begin_popup( "##namechanger_popup", 220.0f ) )
				{
					xui::checkbox( "clantag##nc", m.m_name_changer.clantag );
					xui::text_input( "name##nc", m.m_name_changer.name.value, detail::k_name_max_bytes, "player name..." );
					detail::draw_name_stealer( m.m_name_changer.name, m.m_name_changer.override_name, 196.0f );
					xui::end_popup( );
				}

				// sem toggle: o estado vive no firewall, a linha so abre o popup
				xui::text( "region changer", tokens::col_text_dim );
				if ( xui::begin_popup( "##region_popup", 260.0f ) )
				{
					detail::draw_region_changer( 236.0f );
					xui::end_popup( );
				}

				xui::end_child( );
			}

			if ( xui::begin_child( "PERFORMANCE##misc_performance", 0.0f ) )
			{
				detail::draw_performance( );
				xui::end_child( );
			}

			xui::end_column( );
		}

		// removals mudou para a aba world (subaba propria, ao lado de world visuals)

		if ( subtab == 2 )
		{
			// FOV Changer (porte do amphs "View"). Cada bloco tem toggle proprio: antes
			// abrir a aba ligava os dois a forca e sobrescrevia o FOV/viewmodel do
			// jogador (viewmodel_* sao cvars salvos na config do CS2).
			auto& cam = m.m_camera;
			auto& vm = m.m_viewmodel_adjust;

			if ( !xui::begin_column( "##misc_col_cam_left", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "VIEW##misc_view", 0.0f ) )
			{
				xui::checkbox( "custom fov", cam.change_fov );
				if ( cam.change_fov.value )
				{
					xui::slider_float( "field of view", cam.fov, 60.0f, 160.0f, "%.0f" );
					// so tem efeito com o custom fov ligado (camera::do_fov_change)
					xui::slider_float( "override zoom", cam.scoped_fov, 0.0f, 120.0f, "%.0f" );
				}

				xui::checkbox( "viewmodel adjust", vm.enabled );
				if ( vm.enabled.value )
				{
					xui::slider_float( "viewmodel fov", vm.fov, 30.0f, 160.0f, "%.0f" );

					xui::slider_float( "hand x (f/b)", vm.offset_x, -30.0f, 30.0f, "%.1f" );
					xui::slider_float( "hand y (l/r)", vm.offset_y, -30.0f, 30.0f, "%.1f" );
					xui::slider_float( "hand z (u/d)", vm.offset_z, -30.0f, 30.0f, "%.1f" );

					if ( xui::button( "reset hand", col_w - 24.0f, 22.0f ) )
					{
						vm.offset_x.value = 0.0f;
						vm.offset_y.value = 0.0f;
						vm.offset_z.value = 0.0f;
					}
				}

				xui::checkbox( "hand rotation", vm.rotate );
				if ( xui::begin_popup( "##handrot_popup", 240.0f ) )
				{
					static const char* spin_modes[ ]{ "off", "constant", "on turn" };
					xui::combo( "spin", vm.spin_mode, spin_modes, 3 );
					if ( vm.spin_mode.value != 0 )
					{
						xui::slider_float( "speed", vm.spin_speed, 10.0f, 1080.0f, "%.0f" );
					}
					xui::slider_float( "roll", vm.roll, -180.0f, 180.0f, "%.0f" );
					xui::slider_float( "pitch", vm.pitch, -180.0f, 180.0f, "%.0f" );
					xui::slider_float( "yaw", vm.yaw, -180.0f, 180.0f, "%.0f" );
					if ( xui::button( "reset rotation", 200.0f, 22.0f ) )
					{
						vm.roll.value = 0.0f;
						vm.pitch.value = 0.0f;
						vm.yaw.value = 0.0f;
						vm.spin_mode.value = 0;
						vm.spin_speed.value = 180.0f;
					}
					xui::end_popup( );
				}

				xui::checkbox( "override modifiers", vm.modifiers );
				if ( vm.modifiers.value )
				{
					xui::slider_int( "bobbing", vm.bobbing, 0, 200, "%d%%" );
					xui::slider_int( "rotation sway", vm.rotation_sway, 0, 200, "%d%%" );
					xui::slider_int( "velocity sway", vm.velocity_sway, 0, 200, "%d%%" );
					xui::slider_int( "in air offset", vm.in_air_offset, 0, 100, "%d%%" );
					xui::slider_int( "lower weapon", vm.lower_weapon, 0, 200, "%d%%" );
					xui::slider_int( "ladder bob", vm.ladder_bob, 0, 200, "%d%%" );
				}

				xui::checkbox( "override aspect ratio", cam.override_aspect );
				if ( cam.override_aspect.value )
				{
					static const char* scaling_modes[ ]{ "horizontal", "vertical" };
					xui::combo( "scaling", cam.aspect_scaling, scaling_modes, 2 );
					xui::slider_int( "aspect value", cam.aspect_value, 20, 250, "%d%%" );
				}

				cam.scoped_fov_override.value = cam.scoped_fov.value > 0.5f;

				xui::end_child( );
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );

			if ( !xui::begin_column( "##misc_col_cam_right", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "CAMERA##misc_camera_other", 0.0f ) )
			{
				xui::checkbox( "thirdperson", cam.thirdperson );
				if ( cam.thirdperson.value )
				{
					xui::slider_float( "distance", cam.thirdperson_distance, 30.0f, 300.0f, "%.0f" );
					xui::slider_float( "hull size", cam.thirdperson_hull_size, 0.0f, 20.0f, "%.0f" );
				}

				// velocidade sempre visivel: com bind o checkbox fica desmarcado
				xui::checkbox( "freecam", cam.freecam );
				xui::slider_float( "freecam speed", cam.freecam_speed, 50.0f, 3000.0f, "%.0f" );

				xui::end_child( );
			}

			xui::end_column( );
		}

		if ( subtab == 3 )
		{
			auto& hud = m.m_hud;

			if ( !xui::begin_column( "##misc_col_hud_left", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "HUD##misc_hud", 0.0f ) )
			{
				xui::checkbox( "crosshair overlay", hud.m_crosshair.enabled );
				if ( xui::begin_popup( "##xhair_popup", 220.0f ) )
				{
					xui::slider_float( "size##xhair", hud.m_crosshair.size, 0.5f, 10.0f, "%.1f" );
					xui::slider_float( "outline##xhair", hud.m_crosshair.outline, 0.0f, 4.0f, "%.1f" );
					xui::color_picker( "color##xhair", hud.m_crosshair.color );
					xui::color_picker( "outline color##xhair", hud.m_crosshair.outline_color );
					xui::end_popup( );
				}

				xui::checkbox( "force crosshair", hud.m_crosshair.force_crosshair );

				// scope: default = lente do jogo, remove = sem nada, custom = remove a
				// lente do jogo e desenha a nossa. Derivado dos dois toggles que ja
				// existiam (removals > remove scope + scope overlay), que seguem
				// sendo a fonte da verdade na config.
				{
					// static: o dropdown do xui guarda &mode e escreve nele depois que
					// esta funcao ja retornou (local na pilha = corrupcao)
					static int mode{};
					auto& removal = m.m_removals.scope;
					const auto derived = hud.m_scope.enabled.value ? 2 : ( removal.value ? 1 : 0 );
					if ( xui::combo( "scope", mode, detail::scope_modes, 3 ) )
					{
						removal.value = mode != 0;
						hud.m_scope.enabled.value = mode == 2;
					}
					else
					{
						mode = derived;
					}
				}

				if ( hud.m_scope.enabled.value )
				{
					xui::checkbox( "scope overlay", hud.m_scope.enabled );
					if ( xui::begin_popup( "##scope_popup", 220.0f ) )
					{
						xui::combo( "style##scope", hud.m_scope.style, detail::scope_styles, 2 );
						if ( hud.m_scope.style.value == 1 )
						{
							xui::color_picker( "lens color##scope", hud.m_scope.lens_color );
							xui::slider_float( "transparency##scope", hud.m_scope.lens_alpha, 0.0f, 100.0f, "%.0f%%" );
							xui::slider_float( "lens size##scope", hud.m_scope.lens_size, 50.0f, 150.0f, "%.0f%%" );
						}
						else
						{
							xui::slider_float( "line length", hud.m_scope.line_length, 10.0f, 500.0f, "%.0f" );
							xui::slider_float( "gap##scope", hud.m_scope.gap, 0.0f, 50.0f, "%.0f" );
						}
						xui::slider_float( "thickness##scope", hud.m_scope.thickness, 0.5f, 5.0f, "%.2f" );
						xui::slider_float( "anim speed", hud.m_scope.anim_speed, 1.0f, 30.0f, "%.0f" );
						xui::color_picker( "color##scope", hud.m_scope.color );
						xui::checkbox( "fade in##scope", hud.m_scope.fade_in );

						xui::layout::separator( );

						xui::checkbox( "glow##scope", hud.m_scope.glow );
						xui::slider_float( "glow strength##scope", hud.m_scope.glow_strength, 0.1f, 1.0f, "%.2f" );
						xui::end_popup( );
					}
				}



				xui::end_child( );
			}

			// custom game hud: opcoes divididas em linhas com popup proprio — o popup
			// do xui nao tem scroll, um so estourava a tela.
			if ( xui::begin_child( "GAME HUD##misc_game_hud", 0.0f ) )
			{
				auto& gh = hud.m_game_hud;

				xui::checkbox( "custom game hud", gh.enabled );
				if ( xui::begin_popup( "##game_hud_colors", 230.0f ) )
				{
					static const char* hud_styles[ ]{ "cs2", "scaleform" };
					xui::combo( "style##gh", gh.hud_style.value, hud_styles, 2 );
					xui::checkbox( "rainbow##gh", gh.rainbow );
					if ( gh.rainbow.value )
					{
						xui::slider_float( "rainbow speed##gh", gh.rainbow_speed.value, 0.2f, 4.0f, "%.1fx" );
						xui::checkbox( "rainbow wave##gh", gh.rainbow_wave );
					}
					else
					{
						xui::checkbox( "team color##gh", gh.team_color );
						if ( !gh.team_color.value )
						{
							xui::checkbox( "separate colors##gh", gh.separate_colors );
							if ( gh.separate_colors.value )
							{
								xui::color_picker( "health##ghc", gh.health_color );
								xui::color_picker( "armor##ghc", gh.armor_color );
								xui::color_picker( "ammo##ghc", gh.ammo_color );
								xui::color_picker( "money##ghc", gh.money_color );
								xui::color_picker( "other##ghc", gh.color );
							}
							else
							{
								xui::color_picker( "color##gh", gh.color );
							}
						}
					}
					xui::checkbox( "health gradient##gh", gh.health_gradient );
					xui::checkbox( "colorize whole hud##gh", gh.colorize_all );
					xui::end_popup( );
				}

				xui::checkbox( "hud glow", gh.glow );
				if ( xui::begin_popup( "##game_hud_glow", 220.0f ) )
				{
					xui::slider_float( "glow strength##gh", gh.glow_strength.value, 0.1f, 1.0f, "%.2f" );
					xui::checkbox( "custom glow color##gh", gh.custom_glow_color );
					if ( gh.custom_glow_color.value )
						xui::color_picker( "glow color##gh", gh.glow_color );
					xui::end_popup( );
				}

				xui::checkbox( "low health flash", gh.low_health );
				if ( xui::begin_popup( "##game_hud_low_hp", 220.0f ) )
				{
					xui::slider_int( "health below##gh", gh.low_health_threshold.value, 1, 100 );
					xui::end_popup( );
				}

				xui::checkbox( "low ammo flash", gh.low_ammo );
				if ( xui::begin_popup( "##game_hud_low_ammo", 220.0f ) )
				{
					xui::slider_int( "ammo below %##gh", gh.low_ammo_threshold.value, 1, 100, "%d%%" );
					xui::end_popup( );
				}

				xui::checkbox( "damage flash", gh.damage_flash );

				xui::checkbox( "csgo scoreboard", gh.csgo_scoreboard );

				xui::checkbox( "classic layout", gh.classic_layout );
				if ( xui::begin_popup( "##game_hud_layout", 230.0f ) )
				{
					xui::checkbox( "swap sides##gh", gh.swap_sides );
					xui::slider_float( "side margin##gh", gh.side_margin.value, 0.0f, 400.0f, "%.0fpx" );
					xui::slider_float( "scale##gh", gh.scale.value, 0.6f, 2.0f, "%.1fx" );
					xui::slider_float( "height##gh", gh.offset_y.value, 0.0f, 600.0f, "%.0fpx" );
					xui::slider_float( "opacity##gh", gh.opacity.value, 0.1f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				static const char* hide_names[ ]{ "kill streak", "center logo", "health bar", "ammo bar", "money", "radar", "killfeed", "team counter", "weapon selection" };
				xui::multicombo( "hide hud", gh.hide, hide_names, 9 );
				static const char* hide_extra_names[ ]{ "health", "armor", "ammo", "chat", "alerts", "voice status", "damage indicator", "player health bars", "bottom gradient" };
				xui::multicombo( "hide more", gh.hide_extra, hide_extra_names, 9 );

				xui::end_child( );
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );

			if ( !xui::begin_column( "##misc_col_hud_right", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "WATERMARK##misc_watermark", 0.0f ) )
			{
                xui::checkbox("music player", hud.m_music.enabled);
                if(xui::begin_popup("##music_player_popup",200.f)) {
                    static const char* sources[]{"Automatic","Spotify","Browser / YouTube"};
                    xui::combo("Source",hud.m_music.source.value,sources,3);
                    xui::end_popup();
                }
				xui::checkbox( "watermark", m.m_watermark.enabled );
				if ( xui::begin_popup( "##watermark_popup", 200.0f ) )
				{
					xui::checkbox( "fps##wm",      m.m_watermark.show_fps );
					xui::checkbox( "ping##wm",     m.m_watermark.show_ping );
					xui::checkbox( "time##wm",     m.m_watermark.show_time );
					xui::checkbox( "user##wm",     m.m_watermark.show_user );
					xui::checkbox( "map##wm",      m.m_watermark.show_map );
					xui::checkbox( "tick rate##wm",m.m_watermark.show_tick );
					xui::checkbox( "velocity##wm", m.m_watermark.show_velocity );
					xui::checkbox( "config##wm",   m.m_watermark.show_config );
					xui::end_popup( );
				}

				// com o menu aberto ela fica visivel para ser arrastada; fechado,
				// so aparece enquanto algum bind estiver ligado
				xui::checkbox( "keybind list", m.m_keybind_list.enabled );

				// caixa do time inimigo + previsao da proxima compra (economy.overlay.cpp)
				xui::checkbox( "economy", m.m_economy.enabled );
				if ( xui::begin_popup( "##economy_popup", 240.0f ) )
				{
					auto& eco = m.m_economy;
					xui::checkbox( "show allies##eco", eco.show_allies );
					xui::checkbox( "only buy time##eco", eco.only_buy_time );
					xui::checkbox( "hide player list##eco", eco.hide_players );
					xui::slider_int( "full buy##eco", eco.full_buy.value, 2500, 8000, "$%d" );
					xui::slider_int( "eco below##eco", eco.eco_below.value, 500, 4000, "$%d" );
					xui::checkbox( "custom color##eco", eco.custom_color );
					if ( eco.custom_color.value )
					{
						xui::color_picker( "color##eco", eco.color.value );
					}
					xui::end_popup( );
				}

				xui::end_child( );
			}

			xui::end_column( );
		}

		if ( subtab == 4 )
		{
			// pets: "custom pet" (pet 3D). A pagina "chicken" (pet do CS2) esta fora
			// (custom_pet::k_hide_chicken): sem ela nao ha pilula e o custom ocupa o corpo.
			// Com as duas, so a escolhida e desenhada; no crawl da busca passa pelas
			// duas e, ao navegar ate um resultado, a pilula troca.
			constexpr bool k_hide_chicken = features::misc::custom_pet::k_hide_chicken;
			static int s_pet_page{ k_hide_chicken ? 1 : 0 };
			static constexpr const char* k_pet_pages[ ]{ "chicken", "custom pet" };
			constexpr float k_bar_h = 26.0f;
			const auto crawl = xui::search::crawling( );
			if ( !crawl && s_nav_section >= 0 )
			{
				s_pet_page = std::clamp( s_nav_section, 0, 1 );
				s_nav_section = -1;
			}
			s_pet_page = k_hide_chicken ? 1 : std::clamp( s_pet_page, 0, 1 );

			struct section_restore
			{
				~section_restore( ) { s_probe_section = -1; s_probe_section_name = nullptr; }
			} restore{};

			if constexpr ( !k_hide_chicken )
			{
				// linha de pilulas: container sem fundo/padding/rolagem (igual World ESP)
				xui::layout::set_cursor( content_x - wx, body_y - wy );
				xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
				xui::push_style_var( xui::style_var::window_pad_x, 0.0f );
				xui::push_style_var( xui::style_var::window_pad_y, 0.0f );
				const auto bar_open = xui::begin_child( "##pets_pages", content_w - 14.0f, k_bar_h, false );
				xui::pop_style_var( 2 );
				xui::pop_style_color( 1 );
				if ( bar_open )
				{
					xui::segmented( "##pets_page", s_pet_page, k_pet_pages, 2, k_bar_h );
					xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
					xui::end_child( );
					xui::pop_style_color( 1 );
				}
			}

			const auto pets_y = k_hide_chicken ? body_y : body_y + k_bar_h + 6.0f;
			const auto pets_h = k_hide_chicken ? body_h : body_h - ( k_bar_h + 6.0f );

			const auto draw_chicken_page = [ & ]( )
			{
				xui::layout::set_cursor( content_x - wx, pets_y - wy );

				auto& ck = m.m_chicken;
				using feature = features::misc::chicken;

				if ( !xui::begin_column( "##misc_col_chicken_left", col_w, pets_h ) )
				{
					return;
				}

				if ( xui::begin_child( "VISUALS##chicken_visuals", 0.0f ) )
				{
					// Qual grupo os controles abaixo editam. Static: o combo guarda o
					// ponteiro do indice entre frames.
					static int s_group{ 0 };
					xui::combo( "target##ckgrp", s_group, detail::chicken_groups, 3 );
					s_group = std::clamp( s_group, 0, 2 );
					auto& grp = ck.m_groups[ s_group ];

					// ID por grupo: sem isso animacao do checkbox, popups e o indice
					// do material dos chams (keyed pelo label) vazam de um grupo pro outro.
					xui::push_id( static_cast< std::uintptr_t >( 0xC4C0 + s_group ) );

					xui::checkbox( "glow##ck", grp.glow );
					if ( xui::begin_popup( "##ck_glow_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckglow", grp.glow_color );
						xui::end_popup( );
					}

					detail::draw_chicken_chams( "chams visible##ck", "##ck_chams_vis_popup", grp.visible );
					detail::draw_chicken_chams( "chams occluded##ck", "##ck_chams_occ_popup", grp.occluded );

					xui::checkbox( "name##ck", grp.name );
					if ( xui::begin_popup( "##ck_name_popup", 230.0f ) )
					{
						xui::color_picker( "color##ckname", grp.text_color );
						xui::combo( "font##ck", grp.font.value, detail::chicken_fonts, 3 );
						xui::combo( "size##ckfont", grp.font_size.value, detail::chicken_font_sizes, 3 );
						xui::combo( "style##ckfont", grp.text_style.value, detail::chicken_text_styles, 3 );
						xui::slider_float( "max distance##ck", grp.max_distance, 10.0f, 500.0f, "%.0fm" );
						xui::end_popup( );
					}

					xui::checkbox( "owner##ck", grp.owner );
					if ( xui::begin_popup( "##ck_owner_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckowner", grp.owner_color );
						xui::end_popup( );
					}

					xui::checkbox( "life stage##ck", grp.stage );
					if ( xui::begin_popup( "##ck_stage_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckstage", grp.stage_color );
						xui::end_popup( );
					}

					xui::checkbox( "distance##ck", grp.distance );
					if ( xui::begin_popup( "##ck_dist_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckdist", grp.distance_color );
						xui::end_popup( );
					}

					xui::checkbox( "box##ck", grp.box );
					if ( xui::begin_popup( "##ck_box_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckbox", grp.box_color );
						xui::end_popup( );
					}

					xui::checkbox( "owner line##ck", grp.owner_line );
					if ( xui::begin_popup( "##ck_line_popup", 220.0f ) )
					{
						xui::color_picker( "color##ckline", grp.line_color );
						xui::end_popup( );
					}

					xui::checkbox( "hide##ck", grp.hide );

					xui::pop_id( );

					xui::end_child( );
				}

				if ( xui::begin_child( "MISC##chicken_misc", 0.0f ) )
				{
					xui::checkbox( "hide all chickens", ck.hide_all );
					xui::checkbox( "mute chickens", ck.mute );
					xui::end_child( );
				}

				if ( xui::begin_child( "FOOD##chicken_food", 0.0f ) )
				{
					// Comedouro do jogo: em partida cai na sua frente e o pet seguidor
					// (e frango de mapa que passar perto) come; no menu, do lado do pet.
					// largura do card de verdade: a coluna e mais estreita que col_w
					// (barra de rolagem no meio) e col_w - 24 estourava a borda
					const auto half = ( xui::layout::avail( ).first - 6.0f ) * 0.5f;
					if ( xui::button( "drop food##ckfood", half, 22.0f ) )
					{
						features::misc::g_chicken.request_food( feature::food_action::drop );
					}

					xui::layout::same_line( 6.0f );
					if ( xui::button( "remove food##ckfood", half, 22.0f ) )
					{
						features::misc::g_chicken.request_food( feature::food_action::remove );
					}

					if ( const auto status = features::misc::g_chicken.food_status( ); !status.empty( ) )
					{
						xui::text( status, tokens::col_text_dim );
					}

					xui::end_child( );
				}

				xui::end_column( );

				xui::layout::set_cursor( right_x - wx, pets_y - wy );

				if ( !xui::begin_column( "##misc_col_chicken_right", col_w, pets_h ) )
				{
					return;
				}

				if ( xui::begin_child( "STYLE##chicken_style", 0.0f ) )
				{
					xui::checkbox( "style changer", ck.style );
					if ( xui::begin_popup( "##ck_style_popup", 240.0f ) )
					{
						xui::combo( "apply to##ck", ck.style_target.value, feature::k_target_names, static_cast< int >( std::size( feature::k_target_names ) ) );
						xui::combo( "breed##ck", ck.breed.value, feature::k_breed_names, static_cast< int >( std::size( feature::k_breed_names ) ) );

						// cor = material group do .vmdl; 0 mantem a do pet. A raca
						// "original" usa o maximo da catalana (13) so pro slider.
						const auto colors = feature::color_count( ck.breed.value > 0 ? ck.breed.value : 1 );
						if ( colors > 0 )
						{
							ck.color.value = std::clamp( ck.color.value, 0, colors );
							xui::slider_int( "color##ck", ck.color.value, 0, colors, ck.color.value == 0 ? "original" : "%d" );
							xui::checkbox( "cycle colors##ck", ck.rainbow );
							if ( ck.rainbow.value )
							{
								xui::slider_float( "cycle speed##ck", ck.rainbow_speed, 0.2f, 10.0f, "%.1f/s" );
							}
						}

						xui::slider_float( "scale##ck", ck.scale, 0.25f, 4.0f, "%.2fx" );
						xui::end_popup( );
					}

					xui::checkbox( "accessories", ck.accessories );
					if ( xui::begin_popup( "##ck_acc_popup", 240.0f ) )
					{
						xui::combo( "hat##ck", ck.hat.value, feature::k_hat_names, static_cast< int >( std::size( feature::k_hat_names ) ) );
						xui::combo( "eyewear##ck", ck.eyewear.value, feature::k_eyewear_names, static_cast< int >( std::size( feature::k_eyewear_names ) ) );
						xui::slider_float( "size##ckacc", ck.hat_scale, 0.25f, 3.0f, "%.2fx" );
						xui::slider_float( "height##ckacc", ck.hat_height, -10.0f, 10.0f, "%.1f" );
						xui::end_popup( );
					}

					xui::checkbox( "force animation", ck.animation );
					if ( xui::begin_popup( "##ck_anim_popup", 240.0f ) )
					{
						xui::combo( "animation##ck", ck.anim.value, feature::k_anim_names, static_cast< int >( std::size( feature::k_anim_names ) ) );
						xui::end_popup( );
					}

					xui::checkbox( "look at me", ck.look_at_me );

					xui::checkbox( "pet effect", ck.effect );
					if ( xui::begin_popup( "##ck_fx_popup", 240.0f ) )
					{
						xui::combo( "effect##ck", ck.effect_type.value, feature::k_effect_names, static_cast< int >( std::size( feature::k_effect_names ) ) );
						xui::slider_float( "interval##ck", ck.effect_interval, 0.25f, 10.0f, "%.2fs" );
						xui::end_popup( );
					}

					xui::checkbox( "custom name", ck.custom_name );
					if ( xui::begin_popup( "##ck_name_text_popup", 240.0f ) )
					{
						xui::text_input( "name##cktext", ck.name.value, 32, "pet name..." );
						xui::end_popup( );
					}

					xui::end_child( );
				}

				if ( xui::begin_child( "FAKE PET##chicken_fake_pet", 0.0f ) )
				{
					// Pet local no inventario: aparece no menu principal e toca a
					// animacao de crescimento do jogo, mesmo sem ter o pet.
					// Raca, cor e tamanho vem do style changer acima.
					xui::text( "fake pet (uses style changer)", tokens::col_text_dim );
					xui::combo( "stage##ckfake", ck.fake_stage.value, feature::k_fake_stage_names, 4 );
					xui::slider_int( "look seed##ckfake", ck.fake_seed.value, 0, 1000, "%d" );
					// Frango client-only que anda atras de voce em qualquer partida.
					xui::checkbox( "pet follows me (match)", ck.follower );
					if ( xui::begin_popup( "##ck_follow_popup", 240.0f ) )
					{
						xui::slider_float( "follow distance##ckfollow", ck.follow_distance, 1.0f, 8.0f, "%.1f m" );
						xui::checkbox( "stay put (no wandering)##ckfollow", ck.stay_put );
						xui::slider_float( "eat time##ckfollow", ck.eat_time, 2.0f, 30.0f, "%.0fs" );
						xui::end_popup( );
					}

					const auto fake_btn_w = xui::layout::avail( ).first;
					if ( xui::button( "add & equip##ckfake", fake_btn_w, 22.0f ) )
					{
						features::misc::g_chicken.request_fake_pet( feature::fake_action::equip );
					}

					if ( xui::button( "play hatch / growth##ckfake", fake_btn_w, 22.0f ) )
					{
						features::misc::g_chicken.request_fake_pet( feature::fake_action::animate );
					}

					if ( const auto status = features::misc::g_chicken.fake_status( ); !status.empty( ) )
					{
						xui::text( status, tokens::col_text_dim );
					}

					xui::end_child( );
				}

				xui::end_column( );
			};

			const auto draw_custom_page = [ & ]( )
			{
				auto& cp = m.m_custom_pet;
				namespace pet = features::misc::custom_pet;
				const auto full_w = col_w - 24.0f;

				xui::layout::set_cursor( content_x - wx, pets_y - wy );
				if ( !xui::begin_column( "##misc_col_pet_left", col_w, pets_h ) )
				{
					return;
				}

				if ( xui::begin_child( "PET##cpet_pet", 0.0f ) )
				{
					// pet 3D de verdade no mapa: fofos (pecas animadas por codigo), monstrinhos
					// (esqueleto + sequencias) ou modelo proprio
					xui::checkbox( "custom pet", cp.enabled );
					// pilula: fofos | modelo proprio (monstros fora por hora). source salvo: 0 / 2.
					static int s_source_pill{ 0 };
					if ( cp.source.value == 1 ) cp.source.value = 0;
					const int want_pill = cp.source.value == 2 ? 1 : 0;
					if ( xui::segmented( "##cpet_source", s_source_pill, pet::k_source_names, 2, 22.0f ) )
					{
						cp.source.value = s_source_pill == 1 ? 2 : 0;
					}
					else
					{
						s_source_pill = want_pill;
					}

					if ( cp.source.value == 0 )
					{
						cp.builtin.value = std::clamp( cp.builtin.value, 0, pet::k_builtin_count - 1 );
						xui::combo( "pet##cpet", cp.builtin.value, pet::k_builtin_names, pet::k_builtin_count );
					}
					else if ( cp.source.value == 1 )   // monstros: fora por hora (PETFX_HAS_MONSTERS)
					{
						cp.monster.value = std::clamp( cp.monster.value, 0, pet::k_monster_count - 1 );
						xui::combo( "monster##cpet", cp.monster.value, pet::k_monster_names, pet::k_monster_count );
						xui::text( "walks, idles, jumps, dances, nods", tokens::col_text_dim );
					}
					else
					{
						// .vmdl_c soltos em <csgo>\custom_pets. O combo guarda &indice e
						// escreve depois: indice static, ressincronizado so quando o
						// caminho muda por fora (config carregada / texto digitado).
						const auto& list = pet::custom_models( );
						static std::vector<const char*> s_items{};
						static int s_model_idx{ 0 };
						static int s_applied_idx{ -1 };
						static std::string s_synced{ "\x01" };
						s_items.assign( 1, "- typed path -" );
						for ( const auto& f : list ) s_items.push_back( f.c_str( ) );
						if ( cp.model.value != s_synced )
						{
							const auto it = std::find( list.begin( ), list.end( ), cp.model.value );
							s_model_idx = it == list.end( ) ? 0 : static_cast< int >( it - list.begin( ) ) + 1;
							s_applied_idx = s_model_idx;
							s_synced = cp.model.value;
						}
						s_model_idx = std::clamp( s_model_idx, 0, static_cast< int >( s_items.size( ) ) - 1 );
						xui::combo( "model##cpet", s_model_idx, s_items.data( ), static_cast< int >( s_items.size( ) ) );
						if ( s_model_idx != s_applied_idx )
						{
							s_applied_idx = s_model_idx;
							if ( s_model_idx > 0 )
							{
								cp.model.value = list[ s_model_idx - 1 ];
								s_synced = cp.model.value;
							}
						}
						if ( list.empty( ) )
						{
							xui::text( "put .vmdl_c in csgo/custom_pets", tokens::col_text_dim );
						}

						// qualquer modelo do jogo tambem vale (ex.: models/chicken/chicken.vmdl)
						xui::text_input( "path##cpet", cp.model.value, 260, "models/.../pet.vmdl" );

						const auto half = ( full_w - 6.0f ) * 0.5f;
						if ( xui::button( "open folder##cpet", half, 22.0f ) ) pet::open_custom_folder( );
						xui::layout::same_line( 6.0f );
						if ( xui::button( "rescan##cpet", half, 22.0f ) ) pet::refresh_custom_models( );
						xui::checkbox( "real size##cpet", cp.real_size );

						if ( const auto st = pet::status( ); !st.empty( ) )
						{
							xui::text( st, tokens::col_text_dim );
						}
					}

					xui::end_child( );
				}

				if ( cp.source.value != 2 && xui::begin_child( "PREVIEW##cpet_preview", 0.0f ) )
				{
					const auto r = xui::layout::item( full_w, 150.0f );
					if ( !crawl )
					{
						auto& dl = xui::draw::current( );
						dl.rect_filled( r.x, r.y, r.w, r.h, xdraw::color{ 0, 0, 0, 40 }, xdraw::corner_radius{ 6.0f, 6.0f, 6.0f, 6.0f } );
						pet::draw_preview( dl, r.x, r.y, r.w, r.h );
					}
					xui::end_child( );
				}

				xui::end_column( );

				xui::layout::set_cursor( right_x - wx, pets_y - wy );
				if ( !xui::begin_column( "##misc_col_pet_right", col_w, pets_h ) )
				{
					return;
				}

				if ( xui::begin_child( "BEHAVIOR##cpet_behavior", 0.0f ) )
				{
					cp.mode.value = std::clamp( cp.mode.value, 0, pet::k_mode_count - 1 );
					cp.motion.value = std::clamp( cp.motion.value, 0, pet::k_motion_count - 1 );
					xui::combo( "mode##cpet", cp.mode.value, pet::k_mode_names, pet::k_mode_count );
					switch ( static_cast< pet::mode >( cp.mode.value ) )
					{
					case pet::mode::follow:
						xui::slider_float( "follow distance##cpet", cp.follow_distance.value, 0.5f, 8.0f, "%.1f m" );
						break;
					case pet::mode::orbit:
						xui::slider_float( "orbit radius##cpet", cp.orbit_radius.value, 0.5f, 6.0f, "%.1f m" );
						xui::slider_float( "orbit speed##cpet", cp.orbit_speed.value, 0.1f, 5.0f, "%.1fx" );
						break;
					case pet::mode::stay_here:
						if ( xui::button( "place here##cpet", full_w, 22.0f ) ) pet::place_here( );
						break;
					default:
						break;
					}
					xui::combo( "animation##cpet", cp.motion.value, pet::k_motion_names, pet::k_motion_count );
					xui::slider_float( "animation speed##cpet", cp.anim_speed.value, 0.1f, 4.0f, "%.1fx" );
					xui::slider_float( "size##cpet", cp.size.value, 0.2f, 4.0f, "%.2fx" );
					xui::end_child( );
				}

				if ( xui::begin_child( "LOOK##cpet_look", 0.0f ) )
				{
					if ( cp.source.value != 2 )
					{
						cp.color.value = std::clamp( cp.color.value, 0, pet::k_color_count - 1 );
						xui::combo( "color##cpet", cp.color.value, pet::k_color_names, pet::k_color_count );
						xui::checkbox( "cycle colors##cpet", cp.rainbow );
						if ( cp.rainbow.value )
						{
							xui::slider_float( "cycle speed##cpet", cp.rainbow_speed.value, 0.2f, 10.0f, "%.1f/s" );
						}
					}
					xui::checkbox( "no shadow##cpet", cp.no_shadow );
					xui::checkbox( "name tag##cpet", cp.name_tag );
					if ( xui::begin_popup( "##cpet_name_popup", 230.0f ) )
					{
						xui::text_input( "name##cpetname", cp.name.value, 32, "buddy" );
						xui::color_picker( "color##cpetname", cp.name_color.value );
						xui::end_popup( );
					}
					xui::end_child( );
				}

				xui::end_column( );
			};

			const auto first = crawl && !k_hide_chicken ? 0 : s_pet_page;
			const auto last = crawl && !k_hide_chicken ? 1 : s_pet_page;
			for ( auto page = first; page <= last; ++page )
			{
				if ( crawl && !k_hide_chicken )
				{
					s_probe_section = page;
					s_probe_section_name = k_pet_pages[ page ];
				}
				if ( page == 0 ) draw_chicken_page( );
				else draw_custom_page( );
			}
		}

		if ( subtab == 5 )
		{
			auto& lag = m.m_server_lagger;

			if ( !xui::begin_column( "##misc_col_exploit", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "LAGGER##exploit_lagger", 0.0f ) )
			{
				xui::checkbox( "server lagger", lag.enabled );
				if ( xui::begin_popup( "##svlag_popup", 220.0f ) )
				{
					static const char* modes[]{ "mode 1", "mode 2" };
					xui::combo( "mode", lag.mode.value, modes, 2 );
					xui::slider_int( "amount", lag.amount.value, 1, 14, "%d" );

					xui::end_popup( );
				}

				xui::end_child( );
			}

			xui::end_column( );
		}

	}

	void menu::draw_grenades( float group_w ) const
	{
		( void ) group_w;
		auto& m = settings::g_misc;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto col_w = ( content_w - tokens::gap ) * 0.5f;
		const auto right_x = content_x + col_w + tokens::gap;
		const auto body_h = this->m_body_h;

		xui::layout::set_cursor( content_x - wx, body_y - wy );

		{
			auto& gh = m.m_grenade_helper;
			auto& helper = features::misc::g_grenade_helper;
			const auto info = helper.info( );
			const auto button_w = col_w - 24.0f;

			if ( !xui::begin_column( "##misc_col_grenades_left", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "HELPER##grenade_helper", 0.0f ) )
			{
				xui::checkbox( "grenade helper", gh.enabled );
				if ( xui::begin_popup( "##gh_popup", 250.0f ) )
				{
					xui::multicombo( "types##gh", gh.types, features::misc::grenade_helper::k_type_names, 4 );
					xui::checkbox( "show without grenade##gh", gh.show_unarmed );
					xui::checkbox( "show manual lineups##gh", gh.show_manual );
					xui::checkbox( "show landing spot##gh", gh.show_landing );
					xui::slider_float( "max distance##gh", gh.max_distance, 5.0f, 100.0f, "%.0fm" );
					xui::color_picker( "smoke##ghcol", gh.smoke_color );
					xui::color_picker( "flash##ghcol", gh.flash_color );
					xui::color_picker( "he grenade##ghcol", gh.he_color );
					xui::color_picker( "molotov##ghcol", gh.molotov_color );
					xui::layout::separator( );
					auto reload = xui::checkbox( "hide built-in lineups##gh", gh.hide_builtin );
					reload |= xui::checkbox( "hide game map guides##gh", gh.hide_game_guides );
					if ( reload )
					{
						helper.request_reload( );
					}
					xui::text( "built-in: 2179 lineups, 17 maps", tokens::col_text_dim );
					xui::end_popup( );
				}

				// "..." na frente do nome = clica e aperta a tecla (so funciona segurando)
				gh.auto_throw.bind_hint = true;
				xui::checkbox( "auto grenade", gh.auto_throw );
				if ( xui::begin_popup( "##gh_auto_popup", 250.0f ) )
				{
					xui::checkbox( "walk to spot##gh", gh.auto_move );
					xui::slider_float( "aim time##gh", gh.aim_time, 0.0f, 1.0f, "%.2fs" );
					xui::slider_float( "activation radius##gh", gh.activation_radius, 32.0f, 400.0f, "%.0fu" );
					xui::end_popup( );
				}

				// Sem isso o auto grenade so joga o que o usuario gravou; os presets
				// continuam aparecendo no mapa pra jogar na mao.
				xui::checkbox( "preset grenades", gh.auto_presets );
				detail::hover_tip( "Preset lineups may miss.", "Use auto grenade on your recorded throws instead.",
					content_x, content_x + content_w );

				const auto total = info.builtin + info.game + info.custom;
				xui::text( info.map.empty( ) ? "join a map to load lineups" : info.map + " - " + std::to_string( total ) + " lineups", tokens::col_text_dim );
				xui::end_child( );
			}

			// grenade aim (features/misc/grenade_aim.hpp): escolhe o angulo do
			// arremesso pra granada cair no inimigo; sem solucao, arremesso normal.
			if ( !features::misc::k_grenade_aim_retired && xui::begin_child( "AIM##grenade_aim", 0.0f ) )
			{
				auto& ga = m.m_grenade_aim;
				static constexpr const char* k_aim_types[ ]{ "he grenade", "molotov", "flash", "smoke" };
				ga.enabled.bind_hint = true;
				xui::checkbox( "grenade aim", ga.enabled );
				if ( xui::begin_popup( "##ga_popup", 250.0f ) )
				{
					xui::multicombo( "types##ga", ga.types, k_aim_types, 4 );
					xui::slider_float( "fov##ga", ga.fov, 1.0f, 180.0f, "%.0f\xC2\xB0" );
					xui::slider_float( "max distance##ga", ga.max_distance, 200.0f, 4000.0f, "%.0fu" );
					xui::checkbox( "silent##ga", ga.silent );
					xui::text( "none picked = he + molotov", tokens::col_text_dim );
					xui::end_popup( );
				}
				xui::checkbox( "show solution##ga", ga.show_solution );
				xui::end_child( );
			}

			if ( xui::begin_child( "RECORD##grenade_record", 0.0f ) )
			{
				xui::checkbox( "record my throws", gh.auto_record );
				if ( xui::begin_popup( "##gh_record_popup", 230.0f ) )
				{
					xui::checkbox( "auto save##ghrec", gh.auto_save );
					xui::end_popup( );
				}

				static detail::dynamic_combo s_recent{};
				static std::string s_recent_name{};
				const auto recent = helper.recent( );
				s_recent.labels.clear( );
				for ( const auto& l : recent )
				{
					s_recent.labels.push_back( detail::grenade_label( l ) + ( l.has_land ? "" : " (flying...)" ) );
				}

				if ( !recent.empty( ) )
				{
					if ( s_recent.draw( "recent throws##gh" ) )
					{
						s_recent_name.clear( );
					}
					const auto& sel = recent[ static_cast< std::size_t >( s_recent.selected ) ];
					xui::text( detail::grenade_technique( sel.jump, sel.crouch, sel.manual, static_cast< int >( sel.power ), sel.run_ticks, sel.strafe ), tokens::col_text_dim );
					xui::text_input( "name##ghrec", s_recent_name, 48, sel.name );
					if ( xui::button( "save##ghrec", button_w, 22.0f ) )
					{
						helper.request_save_recent( sel.id, s_recent_name );
						s_recent_name.clear( );
					}
					if ( xui::button( "discard##ghrec", button_w, 22.0f ) )
					{
						helper.request_discard_recent( sel.id );
					}
				}

				// status so por alguns segundos depois de algo acontecer
				if ( !info.status.empty( ) && std::chrono::steady_clock::now( ) - info.status_time < std::chrono::seconds( 4 ) )
				{
					xui::text( info.status, tokens::col_text_dim );
				}
				xui::end_child( );
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );
			if ( !xui::begin_column( "##misc_col_grenades_right", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "LIBRARY##grenade_library", 0.0f ) )
			{
				static int s_library{};
				static std::string s_cloud_map{};
				xui::combo( "library##gh", s_library, detail::grenade_libraries, 2 );
				xui::layout::separator( );

				const auto cloud = grenade_cloud::get( );
				// primeira visita / troca de mapa: busca sozinho
				if ( !info.map.empty( ) && s_cloud_map != info.map )
				{
					s_cloud_map = info.map;
					grenade_cloud::refresh( info.map );
				}

				if ( s_library == 0 )
				{
					static detail::dynamic_combo s_mine{};
					static std::string s_rename{};
					const auto mine = helper.custom( );
					s_mine.labels.clear( );
					for ( const auto& l : mine )
					{
						const auto published = std::ranges::find_if( cloud.mine, [ & ]( const grenade_cloud::item& c ) { return c.local_id == l.id; } );
						std::string tag = published == cloud.mine.end( ) ? "" : published->is_public ? " [public]" : " [cloud]";
						s_mine.labels.push_back( detail::grenade_label( l ) + tag );
					}

					if ( mine.empty( ) )
					{
						xui::text( "No saved lineups on this map.", tokens::col_text_dim );
					}
					else
					{
						s_mine.draw( "my lineups##gh" );
						const auto& sel = mine[ static_cast< std::size_t >( s_mine.selected ) ];
						xui::text( detail::grenade_technique( sel.jump, sel.crouch, sel.manual, static_cast< int >( sel.power ), sel.run_ticks, sel.strafe ), tokens::col_text_dim );

						xui::text_input( "rename##gh", s_rename, 48, sel.name );
						if ( xui::button( "apply name##gh", button_w, 22.0f ) && !s_rename.empty( ) )
						{
							helper.request_rename_custom( sel.id, s_rename );
							s_rename.clear( );
						}

						const auto published = std::ranges::find_if( cloud.mine, [ & ]( const grenade_cloud::item& c ) { return c.local_id == sel.id; } );
						if ( published == cloud.mine.end( ) || !published->is_public )
						{
							if ( xui::button( "publish##gh", button_w, 22.0f ) )
							{
								grenade_cloud::publish( detail::lineup_to_cloud( sel, info.map ), true );
							}
						}
						else if ( xui::button( "make private##gh", button_w, 22.0f ) )
						{
							grenade_cloud::set_public( published->id, false );
						}
						if ( published != cloud.mine.end( ) && xui::button( "remove from cloud##gh", button_w, 22.0f ) )
						{
							grenade_cloud::remove( published->id );
						}
						if ( xui::button( "delete##gh", button_w, 22.0f ) )
						{
							helper.request_delete_custom( sel.id );
						}
					}
				}
				else
				{
					static std::string s_search{};
					static detail::dynamic_combo s_public{};
					xui::text_input( "search##gh", s_search, 48, "name or author" );
					if ( xui::button( cloud.busy ? "loading...##gh" : "refresh##gh", button_w, 22.0f ) && !cloud.busy && !info.map.empty( ) )
					{
						grenade_cloud::refresh( info.map, s_search );
					}

					s_public.labels.clear( );
					for ( const auto& it : cloud.public_items )
					{
						s_public.labels.push_back( std::string{ features::misc::grenade_helper::k_type_names[ std::clamp( it.type, 0, 4 ) ] } + " | " + it.name + " - " + it.author );
					}

					if ( cloud.public_items.empty( ) )
					{
						xui::text( info.map.empty( ) ? "join a map first" : "no public lineups for this map yet", tokens::col_text_dim );
					}
					else
					{
						s_public.draw( "public lineups##gh" );
						const auto& sel = cloud.public_items[ static_cast< std::size_t >( s_public.selected ) ];
						xui::text( detail::grenade_technique( sel.jump, sel.crouch, sel.manual, sel.strength, sel.run_ticks, sel.strafe ), tokens::col_text_dim );
						xui::text( "by " + sel.author + ", " + std::to_string( sel.downloads ) + " downloads", tokens::col_text_dim );
						if ( !sel.desc.empty( ) )
						{
							xui::text( sel.desc.substr( 0, 60 ), tokens::col_text_dim );
						}
						if ( xui::button( "add to my lineups##gh", button_w, 22.0f ) )
						{
							helper.request_import( detail::lineup_from_cloud( sel ), sel.map );
							grenade_cloud::count_download( sel.id );
						}
					}
				}

				// status da nuvem: na aba public, ou enquanto publica/apaga pela local
				if ( !cloud.status.empty( ) && ( s_library == 1 || cloud.busy ) )
				{
					xui::text( cloud.status, tokens::col_text_dim );
				}
				xui::end_child( );
			}

			xui::end_column( );
		}
	}

} // namespace rendering
