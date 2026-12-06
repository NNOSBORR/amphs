#include <pch/pch.hpp>
#include <ShlObj.h>
#include <filesystem>

#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/rendering/hud_fonts.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::misc {

	namespace
	{
		// Desvio aceito entre a bala prevista pelo seed e a real: no spread
		// exato carrega a folga de +-3% da inaccuracy (~0,05 grau no cone de 1,8) mais o ponto mirado — 0,25.
		// No ar a faixa de inaccuracy e larga (15%): com inaccuracy 0,43 (cone
		// ~24 graus) o log local deu sdev 0,12-0,30 em tiros que ACERTARAM — o
		// seed estava certo e o anel contava como errado. Piso de 3% do cone.
		float seed_tolerance( const impacts::shot_diag& d )
		{
			constexpr auto base{ 0.25f };
			const auto cone_deg = std::isfinite( d.inaccuracy ) ? d.inaccuracy * 57.2958f : 0.0f;
			return std::fmaxf( base, cone_deg * 0.03f );
		}
	} // namespace

	namespace detail {

		constexpr std::uint32_t invalid_particle_effect{ static_cast<std::uint32_t>( -1 ) };
		// Prefixo do chat: "amphs" no branco do menu + ".club" em roxo, separador
		// roxo apagado. O gradiente periwinkle "[amphs.club] -" era o visual de
		// outro cheat.
		constexpr const char* k_chat_prefix =
			"<font color='#FFFFFF'>amphs</font><font color='#B084FF'>.club</font>"
			"<font color='#6E5A96'> \xC2\xBB </font>"; // U+00BB em UTF-8

		[[nodiscard]] std::string chat_white( std::string_view text )
		{
			return std::format( "<font color='#FFFFFF'>{}</font>", text );
		}

		[[nodiscard]] std::string chat_dim( std::string_view text )
		{
			return std::format( "<font color='#CCCCCC'>{}</font>", text );
		}

		[[nodiscard]] std::string format_hit_chat_message( const std::string& name, int damage, const std::string& hitgroup, int health, const std::string& reason = {} )
		{
			const auto damage_str = std::to_string( damage );

			if ( !reason.empty( ) )
			{
				return chat_dim( "hit " ) + chat_white( name ) + chat_dim( " for " ) + chat_white( damage_str ) + chat_dim( " in " ) + chat_white( hitgroup ) + chat_dim( std::format( ", {} ({} remaining)", reason, health ) );
			}

			return chat_dim( "hit " ) + chat_white( name ) + chat_dim( " for " ) + chat_white( damage_str ) + chat_dim( " in " ) + chat_white( hitgroup ) + chat_dim( std::format( " ({} remaining)", health ) );
		}

		[[nodiscard]] std::string format_knife_chat_message( const std::string& name, int damage, int health )
		{
			return chat_dim( "knifed " ) + chat_white( name ) + chat_dim( " for " ) + chat_white( std::to_string( damage ) ) + chat_dim( std::format( " ({} remaining)", health ) );
		}

		[[nodiscard]] std::string format_taser_chat_message( const std::string& name )
		{
			return chat_dim( "zapped the fuck out of " ) + chat_white( name );
		}

		void chat_print( const char* msg, bool require_alive )
		{
			const auto local = systems::g_local.get( );
			if ( !local.is_valid( ) || systems::g_local.is_in_cinematic( ) || !local.pawn )
			{
				return;
			}

			// hit/miss logs so fazem sentido vivo; reveal votes precisa sair morto tambem.
			if ( require_alive && !local.is_alive )
			{
				return;
			}

			const auto hud_element = memory::call<std::uintptr_t>( PATTERN (patterns::find_hud_element), xs( "CCSGO_HudVoiceStatus" ) );
			if ( !hud_element )
			{
				return;
			}

			const auto voice = hud_element - 32;
			char buf[ 1024 ];
			std::snprintf( buf, sizeof( buf ), "%s%s", k_chat_prefix, msg );

			std::uint8_t flags[ 2 ]{ 1, 0 };
			memory::call<void>( PATTERN (patterns::set_voice_data), voice, buf, 0xFFFFFFFF, flags );
		}

		// o default de require_alive mora na declaracao em misc.hpp.
		void chat_print_vixy( const char* msg, bool require_alive )
		{
			chat_print( msg, require_alive );
		}

	} // namespace detail

	void impacts::on_movement_command(systems::input::usercmd* cmd)
	{
		std::unique_lock lock(m_mtx);
		const auto local=systems::g_local.get();
        const bool indicators=settings::g_misc.m_hud.m_move_indicators.enabled.value;
        if ((!settings::g_movement.m_events.any_enabled() && !indicators) || !cmd || !local.pawn || !local.is_alive) {
			m_movement_tracker.reset();m_pixel_feedback.reset();m_movement_events.clear();m_indicator_pixel_active.store(false);return;
		}
		const auto health=memory::safe_read<int>(local.pawn + SCHEMA("C_BaseEntity", "m_iHealth"_hash));
		if (!health || *health<=0) {m_movement_tracker.reset();m_pixel_feedback.reset();m_movement_events.clear();return;}
		const auto& state=systems::g_prediction.pre();
        bool pixel_confirmed=false;
        // Texture key: the old texture mode ran inside pixel surf (no pixel
        // events then); the wall strafe (k_texture_bug_wall_strafe) leaves
        // pixel surf in pixel mode, so its catches still announce.
        if((settings::g_movement.m_events.pixel.enabled.value || indicators) && settings::g_movement.pixel_surf.value
            && (features::k_texture_bug_wall_strafe || !settings::g_movement.texture_bug.value)) {
            const auto move_type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
            const auto scale=memory::safe_read<float>(local.pawn+SCHEMA("C_BaseEntity","m_flGravityScale"_hash));
            const auto gravity=CONVAR("sv_gravity");
            const bool eligible=move_type && *move_type!=cstypes::move_type::ladder
                && *move_type!=cstypes::move_type::noclip && !(state.flags & cstypes::entity_flags::on_ground);
            pixel_confirmed=m_pixel_feedback.observe({local.pawn,cmd->command_number,local.team,
                state.networked_origin.x,state.networked_origin.y,state.networked_origin.z,state.networked_velocity.z,
                scale && gravity ? *scale * gravity->get<float>() : 0.f,eligible,
                features::movement::g_pixel_surf.active_this_tick()});
        } else m_pixel_feedback.reset();
		features::movement::detail::movement_event_sample sample{local.pawn,cmd->command_number,local.team,*health,
			state.networked_origin.z,state.networked_velocity.z,
			(state.flags & cstypes::entity_flags::on_ground)!=0,
			pixel_confirmed,
			features::movement::g_edgebug.active_this_tick(),features::movement::g_jumpbug.active_this_tick(),
            (cmd->buttons.value & cstypes::command_buttons::in_jump)!=0};
		sample.speed_xy=std::hypot(state.networked_velocity.x,state.networked_velocity.y);
		const auto batch=m_movement_tracker.observe(sample);
		const auto now_ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		using kind=features::movement::detail::movement_event_kind;
		for (int i=0;i<batch.count;++i) switch (batch.entries[i].kind) {
			case kind::pixel_start: m_indicator_ms[0].store(now_ms);m_indicator_pixel_active.store(true);break;
			case kind::pixel_end: m_indicator_pixel_active.store(false);break;
			case kind::edge_bug: m_indicator_ms[1].store(now_ms);break;
			case kind::jump_bug: m_indicator_ms[2].store(now_ms);break;
		}
		for (int i=0;i<batch.count && m_movement_events.size()<8;++i) m_movement_events.push_back(batch.entries[i]);
	}

	impacts::movement_indicator_state impacts::movement_indicators() const
	{
		const auto now_ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		const auto age=[&](const std::atomic<long long>& at){const auto v=at.load();return v?static_cast<float>(now_ms-v)/1000.f:-1.f;};
		return {age(m_indicator_ms[0]),age(m_indicator_ms[1]),age(m_indicator_ms[2]),m_indicator_pixel_active.load()};
	}

	void impacts::flush_movement_events()
	{
		std::vector<features::movement::detail::movement_event> events;
		{std::unique_lock lock(m_mtx);events.swap(m_movement_events);}
		const auto& cfg=settings::g_movement.m_events;
		const auto local=systems::g_local.get();
        if (!cfg.any_enabled() || !local.pawn || !local.is_alive || systems::g_local.is_in_cinematic()) return;
		using kind=features::movement::detail::movement_event_kind;
		for (const auto& event:events) {
			const bool pixel=event.kind==kind::pixel_start || event.kind==kind::pixel_end;
			const auto& output=pixel?cfg.pixel:event.kind==kind::edge_bug?cfg.edge:cfg.jump;
			if (!output.enabled.value) continue;
            if(pixel) diag::writef(diag::level::info,"[pixel events] %s chain=%d duration=%.3f chat=%d sound=%d visual=%d",
                event.kind==kind::pixel_start ? "start" : "end",event.chain,event.duration,
                output.chat.value?1:0,output.sound.value?1:0,output.visual.value?1:0);
            const int speed=static_cast<int>(std::lround(std::clamp(event.speed,0.f,99999.f)));
            if (output.chat.value) {
                char text[96]{};
                if (event.kind==kind::pixel_start) {
                    if (event.chain>1) std::snprintf(text,sizeof(text),"pixelsurf [x%d] | %d u/s",event.chain,speed);
                    else std::snprintf(text,sizeof(text),"pixelsurf | %d u/s",speed);
                }
                else if (pixel) std::snprintf(text,sizeof(text),"Pixel Surf ended | %.2fs",event.duration);
				else std::snprintf(text,sizeof(text),"%s | %d u/s",event.kind==kind::edge_bug?"Edge Bug":"Jump Bug",speed);
				detail::chat_print_vixy(text);
			}
            if (!output.hide_screen.value && event.kind!=kind::pixel_end) {
                char text[48]{};
                if (event.kind==kind::pixel_start) {
                    if (event.chain>1) std::snprintf(text,sizeof(text),"pixel surf [x%d] - %d u/s",event.chain,speed);
                    else std::snprintf(text,sizeof(text),"pixel surf - %d u/s",speed);
                }
                else std::snprintf(text,sizeof(text),"%s - %d u/s",event.kind==kind::edge_bug?"edge bug":"jump bug",speed);
                push_movement_feed(text);
            }
			if (event.kind==kind::pixel_end) continue;
			if (output.sound.value) play_sound(output.sound_type,std::clamp(output.volume.value,1.f,100.f),output.custom_sound.value);
			if (output.visual.value) trigger_movement_visual(pixel?0:event.kind==kind::edge_bug?1:2);
		}
	}

	void impacts::on_render_early( xdraw::draw_list& draw_list )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );

		this->render_bullet_impact_overlays( draw_list, current_time );
	}

	void impacts::on_frame_stage_notify( )
	{
		{
			// Frame-stage updates can overlap Present, which renders the same impact vectors.
			std::unique_lock lock( this->m_mtx );

			if ( this->m_buffered_impact_time > 0.0f )
			{
				this->flush_buffered_impacts( );
				this->m_buffered_impacts.clear( );
				this->m_buffered_impact_time = -1.0f;
			}
		}

		this->flush_movement_events();
		// Texture Bug glide (impl/texture_bug.cpp, create-move thread): drained
		// every frame, printed with the Pixel Surf chat toggle.
		if ( const int tb_speed = features::movement::g_texture_bug.take_glide_announce( ); tb_speed > 0 )
		{
			const auto& pixel_events = settings::g_movement.m_events.pixel;
			if ( pixel_events.enabled.value && pixel_events.chat.value )
			{
				char text[ 64 ]{};
				std::snprintf( text, sizeof( text ), "texturebug | %d u/s", tb_speed );
				detail::chat_print_vixy( text );
			}
			if ( pixel_events.enabled.value && !pixel_events.hide_screen.value )
			{
				char text[ 48 ]{};
				std::snprintf( text, sizeof( text ), "texture bug - %d u/s", tb_speed );
				this->push_movement_feed( text );
			}
		}
		this->prune_kill_effects( );
	}

	void impacts::on_level_change( )
	{
		this->release_kill_effects( );

		std::unique_lock lock( this->m_mtx );

		this->m_hitmarkers.clear( );
		this->m_logs.clear( );
		this->m_pending_hits.clear( );
		this->m_pending_shots.clear( );
		this->m_bullet_impacts.clear( );
		this->m_buffered_impacts.clear( );
		this->m_buffered_impact_time = -1.0f;
		m_movement_tracker.reset();m_pixel_feedback.reset();m_movement_events.clear();m_movement_feed.clear();
		features::world::g_screen_fx.clear( );
	}

	void impacts::on_render( xdraw::draw_list& draw_list )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );

		{
			std::unique_lock lock( this->m_mtx );
			this->check_misses( );
		}

		this->render_hit_markers( draw_list, current_time );
		this->render_logs( draw_list, current_time );
		this->render_movement_feed( draw_list );
	}

	namespace
	{
		[[nodiscard]] double feed_now( )
		{
			return std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		}

		[[nodiscard]] xdraw::color feed_mix( xdraw::color a, xdraw::color b, float t )
		{
			const auto l = [ t ]( std::uint8_t x, std::uint8_t y ) { return static_cast< std::uint8_t >( std::lround( x + ( y - x ) * t ) ); };
			return { l( a.r, b.r ), l( a.g, b.g ), l( a.b, b.b ), l( a.a, b.a ) };
		}
	}

	void impacts::push_movement_feed( const char* text )
	{
		if ( !text || !*text )
			return;
		std::unique_lock lock( this->m_mtx );
		movement_feed_entry entry{};
		std::snprintf( entry.text, sizeof( entry.text ), "%s", text );
		entry.born = feed_now( );
		this->m_movement_feed.push_back( entry );
		// bloco do video: ~6 linhas, a mais velha sai primeiro
		constexpr std::size_t k_max_lines{ 6 };
		for ( std::size_t live = 0, i = this->m_movement_feed.size( ); i-- > 0; )
		{
			auto& e = this->m_movement_feed[ i ];
			if ( e.fade_out_at >= 0.0f )
				continue;
			if ( ++live > k_max_lines )
				e.fade_out_at = static_cast< float >( entry.born - e.born );
		}
	}

	// "amphs - edge bug - 401 u/s", pilha no canto inferior esquerdo: faixa
	// escura que some pra direita atras de cada linha, marca com brilho
	// correndo letra a letra na cor de destaque, resto em branco. Linha nova
	// entra embaixo com fade + deslize curto; saindo, encolhe e as outras sobem.
	void impacts::render_movement_feed( xdraw::draw_list& draw_list )
	{
		std::unique_lock lock( this->m_mtx );

		auto& cfg = settings::g_movement.m_events;
		const auto [ vw, vh ] = xdraw::viewport_size( );
		const auto screen_h = static_cast< float >( vh );
		if ( vw <= 0 || vh <= 0 )
			return;
		const auto wants = [ ]( const auto& o ) { return o.enabled.value && !o.hide_screen.value; };
		if ( this->m_movement_feed.empty( ) && !wants( cfg.pixel ) && !wants( cfg.edge ) && !wants( cfg.jump ) )
			return;

		auto* const font = rendering::g_hud_fonts.medium[ rendering::fonts::size::petite ];
		auto* const brand_font = rendering::g_hud_fonts.bold[ rendering::fonts::size::petite ];
		const auto& s = xui::ctx( ).style;

		constexpr auto h{ 19.0f };
		constexpr auto spacing{ 1.0f };
		constexpr auto fade_in{ 0.18f };
		constexpr auto fade_out{ 0.45f };
		constexpr auto handle_w{ 190.0f };
		constexpr std::string_view k_brand{ "amphs" };
		constexpr std::string_view k_sep{ " - " };

		auto block_x{ 0.0f };
		auto block_y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_movement_feed" ), handle_w, h,
			14.0f, std::floor( screen_h * 0.70f ), cfg.feed_pos_x.value, cfg.feed_pos_y.value, block_x, block_y );

		const auto now = feed_now( );
		const auto t = static_cast< float >( std::fmod( now, 3600.0 ) );
		const auto dt = xdraw::delta_time( );
		const auto lifetime = std::clamp( cfg.feed_duration.value, 2.0f, 20.0f );

		const auto brand_w = xdraw::measure_text( k_brand, brand_font ).first;
		const auto sep_w = xdraw::measure_text( k_sep, font ).first;

		const auto draw_line = [ & ]( float x, float y, std::string_view body, float alpha )
		{
			const auto body_w = xdraw::measure_text( body, font ).first;
			const auto line_w = brand_w + sep_w + body_w;

			// faixa: preto translucido na esquerda sumindo depois do texto
			const xdraw::color shade{ 0, 0, 0, static_cast< std::uint8_t >( 125.0f * alpha ) };
			const xdraw::color clear{ 0, 0, 0, 0 };
			const auto band_x = x - 10.0f;
			const auto solid_w = line_w * 0.55f + 10.0f;
			draw_list.rect_filled( band_x, y, solid_w, h, shade );
			draw_list.rect_filled_gradient( band_x + solid_w, y, line_w * 0.45f + 60.0f, h, shade, clear, clear, shade );

			const auto shadow = xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 200.0f * alpha ) };
			auto tx = std::floor( x );

			// marca: cada letra pulsa entre o destaque escuro e o destaque claro,
			// com fase deslocada por letra (o brilho "corre" pela palavra)
			const auto bright = feed_mix( s.accent, xdraw::color{ 255, 255, 255, 255 }, 0.30f );
			const auto dark = feed_mix( s.accent, xdraw::color{ 30, 20, 40, 255 }, 0.55f );
			for ( std::size_t i = 0; i < k_brand.size( ); ++i )
			{
				const auto ch = k_brand.substr( i, 1 );
				const auto k = 0.5f + 0.5f * std::sin( t * 4.2f - static_cast< float >( i ) * 0.85f );
				auto col = feed_mix( dark, bright, k );
				col.a = static_cast< std::uint8_t >( 255.0f * alpha );
				const auto [ cw, chh ] = xdraw::measure_text( ch, brand_font );
				const auto ty = std::floor( y + ( h - chh ) * 0.5f );
				draw_list.text( tx + 1.0f, ty + 1.0f, ch, shadow, brand_font );
				draw_list.text( tx, ty, ch, col, brand_font );
				tx += cw;
			}

			const auto rest_col = s.text.alpha( static_cast< std::uint8_t >( s.text.a * alpha ) );
			for ( const auto part : { k_sep, body } )
			{
				const auto [ pw, ph ] = xdraw::measure_text( part, font );
				const auto ty = std::floor( y + ( h - ph ) * 0.5f );
				draw_list.text( tx + 1.0f, ty + 1.0f, part, shadow, font );
				draw_list.text( tx, ty, part, rest_col, font );
				tx += pw;
			}
			return line_w;
		};

		if ( rendering::g_menu.is_open( ) && this->m_movement_feed.empty( ) )
			draw_line( block_x, block_y, "edge bug - 0 u/s", 1.0f );

		if ( grabbable )
			draw_list.rect( block_x - 4.0f, block_y - 2.0f, handle_w + 8.0f, h + 4.0f, s.accent, xdraw::corner_radius{ 6.0f } );

		auto y_target{ 0.0f };
		auto extent_w{ handle_w };
		for ( auto it = this->m_movement_feed.begin( ); it != this->m_movement_feed.end( ); )
		{
			const auto age = static_cast< float >( now - it->born );
			if ( it->fade_out_at < 0.0f && age > lifetime - fade_out )
				it->fade_out_at = age;

			auto alpha = std::clamp( age / fade_in, 0.0f, 1.0f );
			auto collapse = 1.0f;
			if ( it->fade_out_at >= 0.0f )
			{
				const auto out = std::clamp( 1.0f - ( age - it->fade_out_at ) / fade_out, 0.0f, 1.0f );
				if ( out <= 0.0f )
				{
					it = this->m_movement_feed.erase( it );
					continue;
				}
				alpha = std::min( alpha, out );
				collapse = out;
			}

			if ( it->y_s < 0.0f ) it->y_s = y_target;
			it->y_s += ( y_target - it->y_s ) * std::min( 14.0f * dt, 1.0f );

			// deslize de entrada: 10px da esquerda com ease-out
			const auto enter = std::clamp( age / 0.25f, 0.0f, 1.0f );
			const auto slide = -10.0f * ( 1.0f - enter ) * ( 1.0f - enter );

			if ( alpha > 0.01f )
				extent_w = std::max( extent_w, draw_line( block_x + slide, block_y + it->y_s, it->text, alpha ) );

			y_target += ( h + spacing ) * collapse;
			++it;
		}

		rendering::hud_occupy( xui::fnv1a( "hud_movement_feed" ), block_x, block_y, extent_w,
			std::max( h, y_target - spacing ) );
	}

	void impacts::on_report_hit( std::uintptr_t msg )
	{
		const auto& cfg = settings::g_misc.m_impacts;

		if ( !cfg.hit_marker.value && !cfg.hit_sound.value && !cfg.hit_effect.value )
		{
			return;
		}

		const auto position = memory::read<math::vector3>( msg + 0x18 );
		if ( !std::isfinite( position.x ) || !std::isfinite( position.y ) || !std::isfinite( position.z ) || position.length_sqr( ) < 1.0f )
		{
			return;
		}

		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );

		std::unique_lock lock( this->m_mtx );

		this->m_pending_hits.push_back( { position, current_time } );

		if ( this->m_pending_hits.size( ) > 10 )
		{
			this->m_pending_hits.erase( this->m_pending_hits.begin( ) );
		}
	}

	void impacts::on_player_hurt( std::uintptr_t event )
	{
		if ( !event )
		{
			return;
		}

		const auto data = this->parse_event( event );
		if ( !data.victim_pawn )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_impacts;
		const auto is_kill = data.health <= 0;

		// Onshot chams trigger on any confirmed hit by the local player.
		// Fatal hits also leave a frozen pose; death must not cancel its fade.
		features::esp::player::g_chams.os( ).push( data.victim_pawn );

		if ( cfg.hit_marker )
		{
			const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
			const auto current_time = memory::read<float>( global_vars + 0x30 );
			auto position = math::vector3{};
			auto has_position{ false };

			// Report-hit contains the most accurate contact point, but it is not
			// guaranteed to arrive before player_hurt. Use it when available and
			// fall back to the confirmed shot impact or the victim's position.
			const auto game_scene_node = memory::read<std::uintptr_t>( data.victim_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			if ( game_scene_node )
			{
				const auto origin = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
				const auto view_offset = memory::read<math::vector3>( data.victim_pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );

				position = origin + view_offset * 0.75f;
				has_position = true;
			}

			std::unique_lock lock( this->m_mtx );

			auto best_idx{ SIZE_MAX };
			auto best_diff{ 0.5f };

			for ( auto i = 0ull; i < this->m_pending_hits.size( ); ++i )
			{
				const auto diff = std::abs( current_time - this->m_pending_hits[ i ].time );
				if ( diff < best_diff )
				{
					best_diff = diff;
					best_idx = i;
				}
			}

			if ( best_idx != SIZE_MAX )
			{
				position = this->m_pending_hits[ best_idx ].position;
				has_position = true;
				this->m_pending_hits.erase( this->m_pending_hits.begin( ) + best_idx );
			}
			else
			{
				for ( auto it = this->m_pending_shots.rbegin( ); it != this->m_pending_shots.rend( ); ++it )
				{
					if ( it->victim_pawn == data.victim_pawn && it->impact_confirmed && current_time - it->impact_time <= 1.0f )
					{
						position = it->impact_position;
						has_position = true;
						break;
					}
				}
			}

			if ( has_position )
			{
				// hitgroup 1 = cabeca no CS2; combina com o headshot color dos numeros Fortnite.
				const auto headshot = data.hitgroup == 1;

				// Acumulacao estilo Fortnite: hits no mesmo alvo dentro de 0.3s viram um
				// numero so que cresce, ao inves de varios numeros empilhados.
				auto accumulated{ false };

				if ( cfg.hit_marker_accumulate )
				{
					for ( auto& marker : this->m_hitmarkers )
					{
						if ( marker.victim == data.victim_pawn && ( current_time - marker.time ) < 0.3f )
						{
							marker.damage += data.damage;
							marker.position = position;
							marker.time = current_time;
							marker.headshot = marker.headshot || headshot;
							accumulated = true;
							break;
						}
					}
				}

				if ( !accumulated )
				{
					this->m_hitmarkers.push_back( { position, current_time, data.damage, headshot, data.victim_pawn } );

					if ( this->m_hitmarkers.size( ) > 10 )
					{
						this->m_hitmarkers.erase( this->m_hitmarkers.begin( ) );
					}
				}
			}

			std::erase_if( this->m_pending_hits, [ & ]( const auto& entry ) { return current_time - entry.time > 0.5f; } );
		}

		if ( is_kill && cfg.death_sound.value )
		{
			this->play_sound( cfg.death_sound_type, cfg.death_sound_volume, cfg.custom_death_sound.value );
		}

		if ( cfg.hit_sound.value )
		{
			this->play_sound( cfg.hit_sound_type, cfg.hit_sound_volume, cfg.custom_hit_sound.value );
		}

		if ( is_kill && cfg.kill_effect.value )
		{
			this->play_kill_effect( data.victim_pawn );
		}

		// world > kill shockwave (postfx): onda + mundo cinza, inimigo colorido.
		if ( is_kill && settings::g_world.m_scene.kill_shockwave.value )
		{
			features::world::g_kill_wave.trigger( data.victim_pawn );
		}

		if ( cfg.hit_effect.value )
		{
			this->play_hit_effect( );
		}

		// console/chat logs saem de dentro do add_hit_log, entao ele precisa rodar
		// mesmo com o hit log visual desligado
		if ( cfg.hit_log.value || cfg.console_log.value || cfg.chat_log.value )
		{
			this->add_hit_log( data );
		}
	}

	void impacts::on_bullet_impact( std::uintptr_t event )
	{
		if ( !event )
		{
			return;
		}

		const auto userid_key = cstypes::make_event_hash( "userid" );
		const auto controller = memory::call<std::uintptr_t>(PATTERN (patterns::game_event_get_controller), event, &userid_key );

		if ( controller != systems::g_local.get( ).controller )
		{
			return;
		}

		const auto x = memory::call<float>(PATTERN (patterns::game_event_get_float), event, "x", 0.0f );
		const auto y = memory::call<float>(PATTERN (patterns::game_event_get_float), event, "y", 0.0f );
		const auto z = memory::call<float>(PATTERN (patterns::game_event_get_float), event, "z", 0.0f );

		{
			std::unique_lock lock( this->m_mtx );
			const auto pos = math::vector3{ x, y, z };
			const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
			const auto current_time = memory::read<float>( global_vars + 0x30 );
			shot_record* matched_shot{};
			auto best_score{ -FLT_MAX };

			// Server shot callbacks and bullet-impact events preserve command order.
			// Match the oldest shot that does not have an impact before considering
			// extra impacts from an already matched shot.
			for ( auto& shot : this->m_pending_shots )
			{
				if ( shot.resolved || shot.impact_confirmed )
				{
					continue;
				}

				const auto age = current_time - shot.time;
				if ( age < -0.05f || age > 1.0f )
				{
					continue;
				}

				const auto origin = shot.shoot_position;
				const auto impact_delta = pos - origin;
				if ( impact_delta.length_sqr( ) < 1.0f )
				{
					continue;
				}

				math::vector3 expected_direction{};
				math::helpers::angle_vectors_left( shot.aim_angle, &expected_direction );
				const auto alignment = expected_direction.dot( impact_delta.normalized( ) );
				if ( alignment > -0.25f )
				{
					matched_shot = &shot;
					break;
				}
			}

			if ( !matched_shot )
			{
				for ( auto& shot : this->m_pending_shots )
				{
					if ( shot.resolved || !shot.impact_confirmed )
					{
						continue;
					}

					const auto age = current_time - shot.time;
					if ( age < -0.05f || age > 1.0f )
					{
						continue;
					}

					const auto origin = shot.shoot_position;
					const auto impact_delta = pos - origin;
					if ( impact_delta.length_sqr( ) < 1.0f )
					{
						continue;
					}

					math::vector3 expected_direction{};
					math::helpers::angle_vectors_left( shot.aim_angle, &expected_direction );
					const auto score = expected_direction.dot( impact_delta.normalized( ) ) * 4.0f - std::fabs( age );

					if ( score > best_score )
					{
						best_score = score;
						matched_shot = &shot;
					}
				}
			}

			if ( matched_shot )
			{
				const auto target_origin = matched_shot->skeleton[ 0 ].position;
				const auto dist_sq = ( pos - target_origin ).length_sqr( );

				if ( !matched_shot->impact_confirmed || dist_sq < matched_shot->best_impact_dist_sq )
				{
					matched_shot->impact_position = pos;
					matched_shot->best_impact_dist_sq = dist_sq;
					matched_shot->impact_time = current_time;
					matched_shot->impact_confirmed = true;
				}
			}

			this->check_misses( );

			const auto& cfg = settings::g_misc.m_impacts;
			if ( cfg.bullet_impact_effect.value || cfg.bullet_tracers.value )
			{
				const auto type = cfg.bullet_impact_effect_type.value;
				const auto show_overlay = type == settings::misc::impacts::bullet_impact_type::overlay || type == settings::misc::impacts::bullet_impact_type::both;

				if ( cfg.bullet_tracers.value || show_overlay )
				{
					const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
					const auto current_time = memory::read<float>( global_vars + 0x30 );

					if ( current_time != this->m_buffered_impact_time )
					{
						this->flush_buffered_impacts( );

						this->m_buffered_impact_time = current_time;
						this->m_buffered_impacts.clear( );

						const auto local_pawn = systems::g_local.get( ).pawn;
						if ( local_pawn )
						{
							const auto game_scene_node = memory::read<std::uintptr_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
							const auto origin = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
							const auto view_offset = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
							this->m_buffered_eye_position = origin + view_offset;
						}
					}

					this->m_buffered_impacts.push_back( math::vector3{ x, y, z } );
				}
			}
		}

		const auto& cfg = settings::g_misc.m_impacts;
		if ( cfg.bullet_impact_effect.value )
		{
			const auto type = cfg.bullet_impact_effect_type.value;
			const auto show_sparks = type == settings::misc::impacts::bullet_impact_type::sparks || type == settings::misc::impacts::bullet_impact_type::both;

			if ( show_sparks )
			{
				this->play_bullet_impact_effect( math::vector3{ x, y, z } );
			}
		}
	}

	void impacts::on_base_fire_guns_get_inaccuracy( std::uintptr_t weapon, float inaccuracy )
	{
		const auto owner_handle = memory::read<std::uint32_t>( weapon + SCHEMA( "C_BaseEntity", "m_hOwnerEntity"_hash ) );
		const auto owner = systems::g_entities.lookup( owner_handle );

		if ( !owner || owner != systems::g_local.get( ).pawn )
		{
			return;
		}

		std::unique_lock lock( this->m_mtx );

		for ( auto it = this->m_pending_shots.begin( ); it != this->m_pending_shots.end( ); ++it )
		{
			if ( !it->server_confirmed )
			{
				it->server_inaccuracy = inaccuracy;
				it->server_confirmed = true;
				break;
			}
		}
	}

	void impacts::on_boom( std::uintptr_t victim_pawn, int hitgroup, float damage, float hitchance, float inaccuracy, float spread, const math::vector3& aim_angle, const math::vector3& shoot_position, int tick, const std::array<systems::bones::data, 27>& skeleton, const shot_diag* shot_info )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );

		std::unique_lock lock( this->m_mtx );

		const auto target_velocity = memory::read<math::vector3>( victim_pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );

		this->m_pending_shots.push_back(
			{
				.victim_pawn = victim_pawn,
				.hitgroup = hitgroup,
				.damage = damage,
				.hitchance = hitchance,
				.predicted_inaccuracy = inaccuracy,
				.predicted_spread = spread,
				.server_inaccuracy = 0.0f,
				.aim_angle = aim_angle,
				.shoot_position = shoot_position,
				.tick = tick,
				.time = current_time,
				.skeleton = skeleton,
				.resolved = false,
				.server_confirmed = false,
				.impact_confirmed = false,
				.target_velocity = target_velocity,
				.weapon_type = features::combat::g_shared.ctx( ).weapon_type,
				.diag = shot_info ? *shot_info : shot_diag{},
			} );

		if ( this->m_pending_shots.size( ) > 10 )
		{
			this->m_pending_shots.erase( this->m_pending_shots.begin( ) );
		}
	}

	const char* impacts::classify_shot_deviation( const shot_record& shot ) const
	{
		return this->analyze_shot( shot ).reason;
	}

	// Por que um tiro do trigger nao deu o dano esperado. Ordem importa: cada
	// teste so roda se os anteriores nao explicaram o tiro.
	//   angle mismatch : a bala saiu muito fora do cone (mira nao aplicada /
	//                    punch / indice de historico errado)
	//   (tiro que DEU dano em outro hitgroup: spread se a bala real nao cruza a
	//    hitbox mirada do record; senao pose do servidor diferente — nunca
	//    occlusion, a bala chegou no alvo)
	//   spread (parede): a bala parou antes do alvo, mas o raio IDEAL estava
	//                    livre — foi o desvio do spread que bateu na quina
	//   penetration    : parou antes, o raio ideal tambem bate na parede e o
	//                    autowall disse que atravessava (otimista)
	//   occlusion      : parou antes, raio ideal bloqueado, tiro era direto
	//                    (algo no caminho que o scan nao viu: outro player, porta)
	//   prediction     : olho (shoot pos) ou inaccuracy do servidor != previsto
	//   spread         : a bala desviou e nao cruzou as hitboxes do record
	//   (a bala CRUZOU as hitboxes do record e nao deu dano -> o servidor tinha
	//    outra pose naquele instante)
	//   extrapolation  : record previsto (ping > sv_maxunlag) errou a posicao
	//   lagcomp        : record na borda da janela / alvo andando
	//   animation      : alvo parado, pose do servidor diferente da nossa
	impacts::shot_analysis impacts::analyze_shot( const shot_record& shot, bool registered_hit ) const
	{
		shot_analysis out{};

		if ( !shot.impact_confirmed )
		{
			const auto local = systems::g_local.get( );
			const auto victim_health = shot.victim_pawn
				? memory::safe_read<int>( shot.victim_pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) )
				: std::optional<int>{ };

			if ( !local.is_alive )
			{
				out.reason = "death";
			}
			else if ( !victim_health || *victim_health <= 0 )
			{
				out.reason = "target died";
			}
			else
			{
				out.reason = "no impact";
			}

			return out;
		}

		const auto origin = shot.shoot_position;

		math::vector3 ideal_forward{};
		math::helpers::angle_vectors_left( shot.aim_angle, &ideal_forward );

		const auto to_impact = shot.impact_position - origin;
		out.impact_dist = to_impact.length( );
		const auto aim_point = shot.diag.valid ? shot.diag.aim_point : shot.skeleton[ 0 ].position;
		out.target_dist = ( aim_point - origin ).length( );

		if ( out.impact_dist <= 0.1f )
		{
			out.reason = "occlusion";
			return out;
		}

		const auto impact_dir = to_impact * ( 1.0f / out.impact_dist );
		const auto dot = std::clamp( ideal_forward.dot( impact_dir ), -1.0f, 1.0f );
		out.deviation_deg = math::helpers::rad_to_deg( std::acosf( dot ) );

		const auto inaccuracy = shot.server_confirmed ? shot.server_inaccuracy : shot.predicted_inaccuracy;
		out.cone_deg = math::helpers::rad_to_deg( std::atanf( std::max( inaccuracy, 0.0f ) + std::max( shot.predicted_spread, 0.0f ) ) );

		out.through_record = this->ray_distance_to_nearest_hitbox( shot, impact_dir ) <= 0.5f;
		out.ideal_through = this->ray_distance_to_nearest_hitbox( shot, ideal_forward ) <= 0.5f;
		out.aimed_through = shot.hitgroup > 0
			? this->ray_distance_to_nearest_hitbox( shot, impact_dir, shot.hitgroup ) <= 0.5f
			: out.through_record;

		const auto& d = shot.diag;
		const auto blocked = !registered_hit && out.impact_dist < out.target_dist - 4.0f;

		// No spread exato: a direcao da bala foi prevista pelo seed. Bala real
		// fora dela = seed/tick/inaccuracy errados ("seed"); dentro dela o
		// spread NAO explica o miss (a bala foi onde devia) -> pose/lagcomp.
		out.seed_dev = this->seed_deviation( shot );
		const auto seeded = d.valid && d.no_spread && d.ns_exact;
		const auto seed_ok = out.seed_dev >= 0.0f && out.seed_dev <= seed_tolerance( d );
		const auto* const spread_reason = seeded ? "seed" : "spread";
		if ( blocked )
		{
			// O raio da MIRA estava livre ate o alvo? (mundo + outros players,
			// mesma mascara do resto do cheat; para 6 u antes do ponto mirado
			// para nao contar o proprio alvo).
			const auto local = systems::g_local.get( );
			const auto end = origin + ideal_forward * std::max( out.target_dist - 6.0f, 1.0f );
			const auto tr = systems::g_tracing.trace( origin, end, local.pawn );
			out.ideal_blocked = tr.fraction < 0.999f && tr.hit_entity != shot.victim_pawn;
		}

		if ( out.deviation_deg > std::max( out.cone_deg * 3.0f, 2.0f ) )
		{
			out.reason = "angle mismatch";
		}
		else if ( registered_hit )
		{
			// Acertou o alvo em outro hitgroup: a bala chegou, nao e occlusion.
			if ( !out.aimed_through && !seed_ok )
			{
				out.reason = spread_reason;
			}
			else if ( d.valid && d.extrapolated )
			{
				out.reason = "extrapolation";
			}
			else if ( shot.target_velocity.length_2d( ) > 5.0f || ( d.valid && d.edge_ticks <= 0 ) )
			{
				out.reason = "lagcomp";
			}
			else
			{
				out.reason = "animation";
			}
		}
		else if ( blocked && !out.ideal_blocked && !seed_ok )
		{
			// Mira livre, bala desviada bateu na parede/quina: spread.
			out.reason = spread_reason;
		}
		else if ( blocked )
		{
			out.reason = d.valid && d.penetrated ? "penetration" : "occlusion";
		}
		else if ( shot.server_confirmed && std::fabsf( shot.server_inaccuracy - shot.predicted_inaccuracy ) > 0.003f && !out.through_record )
		{
			out.reason = "prediction";
		}
		else if ( !out.through_record && !seed_ok )
		{
			out.reason = spread_reason;
		}
		else if ( d.valid && d.extrapolated )
		{
			out.reason = "extrapolation";
		}
		else if ( d.valid && d.edge_ticks <= 0 )
		{
			out.reason = "lagcomp";
		}
		else if ( shot.target_velocity.length_2d( ) > 5.0f )
		{
			out.reason = "lagcomp";
		}
		else
		{
			out.reason = "animation";
		}

		return out;
	}

	void impacts::write_shot_diag( const shot_record& shot, const shot_analysis& analysis, const char* kind, std::string_view name, int dealt_hitgroup ) const
	{
		const auto& d = shot.diag;
		if ( !d.valid )
		{
			return;
		}

		const auto* group = systems::g_hitboxes.hitgroup_to_name( shot.hitgroup );
		const auto* got = dealt_hitgroup >= 0 ? systems::g_hitboxes.hitgroup_to_name( dealt_hitgroup ) : nullptr;

		const auto line = std::format(
			"[trigger {}] {} reason={} hb={}{}{} hc={:.0f}% need={:.0f}% ns={}{} sdev={:.2f} inacc={:.4f}/{:.4f}{} w={} dmg={:.0f}{} age={}t edge={}t ping={:.0f}ms L={} rt={}+{:.2f}{} pt={} now={}{}{} extrap={} dev={:.2f} cone={:.2f} thru={}/{}/{} wallray={} imp={:.0f}/{:.0f} spd={:.0f}",
			kind,
			name,
			analysis.reason,
			group ? group : "?",
			got ? "->" : "",
			got ? got : "",
			shot.hitchance * 100.0f,
			d.needed_hc * 100.0f,
			d.no_spread ? 1 : 0,
			d.no_spread ? ( d.ns_exact ? "(exact)" : "(hc gate)" ) : "",
			analysis.seed_dev,
			d.inaccuracy_pre,
			d.inaccuracy,
			d.jump ? " JUMP" : "",
			d.weapon_def,
			shot.damage,
			d.penetrated ? " wall" : "",
			d.record_age,
			d.edge_ticks,
			d.latency * 1000.0f,
			d.lerp_ticks,
			d.render_tick,
			d.render_frac,
			d.render_from_ring ? "R" : "",
			d.player_tick,
			d.now_tick,
			d.from_ring ? "r" : "b",
			d.current_pose ? " cur" : "",
			d.extrapolated ? 1 : 0,
			analysis.deviation_deg,
			analysis.cone_deg,
			analysis.through_record ? 1 : 0,
			analysis.ideal_through ? 1 : 0,
			analysis.aimed_through ? 1 : 0,
			analysis.ideal_blocked ? 1 : 0,
			analysis.impact_dist,
			analysis.target_dist,
			shot.target_velocity.length_2d( ) );

		if ( settings::g_misc.m_impacts.console_log.value )
		{
			logging::console::print_raw( line.c_str( ) );
		}
		else
		{
			diag::write( diag::level::info, line.c_str( ) );
		}
	}

	impacts::hit_data impacts::parse_event( std::uintptr_t event )
	{
		const auto attacker_key = cstypes::make_event_hash( "attacker" );
		const auto userid_key = cstypes::make_event_hash( "userid" );

		const auto attacker = memory::call<std::uintptr_t>( PATTERN (patterns::game_event_get_controller), event, &attacker_key );
		const auto victim = memory::call<std::uintptr_t>( PATTERN (patterns::game_event_get_controller), event, &userid_key );

		const auto local = systems::g_local.get( );

		if ( attacker != local.controller || victim == local.controller )
		{
			return {};
		}

		const auto victim_pawn = memory::call<std::uintptr_t>(PATTERN (patterns::game_event_get_pawn), event, &userid_key );
		if ( !victim_pawn )
		{
			return {};
		}

		const auto victim_team = memory::read<int>( victim_pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		if ( !local.is_this_other_team( victim_team ) )
		{
			return {};
		}

		const auto damage = memory::call<int>( PATTERN (patterns::game_event_get_int), event, "dmg_health", false );
		const auto hitgroup = memory::call<int>( PATTERN (patterns::game_event_get_int), event, "hitgroup", false );

		auto expected_hitgroup{ 0 };
		auto expected_damage{ 0.0f };
		auto was_aimbot{ false };
		auto weapon_type{ 0u };
		std::string mismatch_reason{};
		math::vector3 impact_pos{};

		{
			std::unique_lock lock( this->m_mtx );

			if ( !this->m_pending_hits.empty( ) )
			{
				impact_pos = this->m_pending_hits.back( ).position;
			}

			auto matched_shot = this->m_pending_shots.end( );
			for ( auto it = this->m_pending_shots.begin( ); it != this->m_pending_shots.end( ); ++it )
			{
				if ( it->victim_pawn != victim_pawn || it->resolved )
				{
					continue;
				}

				if ( matched_shot == this->m_pending_shots.end( ) ||
					( it->impact_confirmed && ( !matched_shot->impact_confirmed || it->impact_time > matched_shot->impact_time ) ) )
				{
					matched_shot = it;
				}
			}

			if ( matched_shot != this->m_pending_shots.end( ) )
			{
				expected_hitgroup = matched_shot->hitgroup;
				was_aimbot = true;
				weapon_type = matched_shot->weapon_type;
				expected_damage = matched_shot->damage;
				matched_shot->resolved = true;

				if ( expected_hitgroup > 0 && hitgroup != expected_hitgroup )
				{
					const auto analysis = this->analyze_shot( *matched_shot, true );
					mismatch_reason = analysis.reason;

					// Acertou, mas outra hitbox: mesma linha de diagnostico.
					if ( matched_shot->diag.valid )
					{
						this->write_shot_diag( *matched_shot, analysis, "hit", this->get_player_name( victim ), hitgroup );
					}
				}
				else if ( matched_shot->diag.valid )
				{
					// Acerto limpo: antes nao saia linha nenhuma, e o log so mostrava
					// erro (40 headshots seguidos no log 10-22 pareciam tiro perdido).
					const auto line = std::format( "[trigger hit] {} ok hb={} pt={} now={}{}",
						this->get_player_name( victim ),
						systems::g_hitboxes.hitgroup_to_name( hitgroup ),
						matched_shot->diag.player_tick, matched_shot->diag.now_tick,
						matched_shot->diag.jump ? " JUMP" : "" );
					if ( settings::g_misc.m_impacts.console_log.value )
					{
						logging::console::print_raw( line.c_str( ) );
					}
					else
					{
						diag::write( diag::level::info, line.c_str( ) );
					}
				}
			}
		}

		if ( !was_aimbot )
		{
			if ( local.pawn )
			{
				const auto weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
				if ( weapon_services )
				{
					const auto weapon_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
					const auto weapon = weapon_handle ? systems::g_entities.lookup( weapon_handle ) : 0;

					if ( weapon )
					{
						const auto weapon_vdata = memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 );
						if ( weapon_vdata )
						{
							weapon_type = memory::read<std::uint32_t>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_WeaponType"_hash ) );
						}
					}
				}
			}
		}


		return
		{
			.victim = victim,
			.victim_pawn = victim_pawn,
			.damage = damage,
			.health = memory::call<int>( PATTERN (patterns::game_event_get_int), event, "health", false ),
			.hitgroup = hitgroup,
			.expected_hitgroup = expected_hitgroup,
			.was_aimbot = was_aimbot,
			.mismatch_reason = std::move( mismatch_reason ),
			.weapon_type = weapon_type,
			.expected_damage = expected_damage
		};
	}

	std::string impacts::get_player_name( std::uintptr_t controller )
	{
		const auto name_ptr = memory::read<std::uintptr_t>( controller + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) );
		if ( !name_ptr )
		{
			return "unknown";
		}

		auto name = memory::read_string( name_ptr, 64 );

		std::transform( name.begin( ), name.end( ), name.begin( ), ::tolower );

		return name;
	}

	std::string impacts::get_player_name_from_pawn( std::uintptr_t pawn )
	{
		const auto controller_handle = memory::read<std::uint32_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_hController"_hash ) );
		if ( !controller_handle )
		{
			return "unknown";
		}

		const auto controller = systems::g_entities.lookup( controller_handle );
		if ( !controller )
		{
			return "unknown";
		}

		return this->get_player_name( controller );
	}

	float impacts::distance_to_nearest_hitbox( const shot_record& shot ) const
	{
		if ( shot.impact_position.length_sqr( ) < 1.0f )
		{
			return -1.0f;
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( shot.victim_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			return -1.0f;
		}

		const auto hitbox_set = systems::g_hitboxes.query( game_scene_node );
		if ( hitbox_set.count <= 0 )
		{
			return -1.0f;
		}

		auto best_dist{ FLT_MAX };

		for ( const auto& entry : hitbox_set )
		{
			if ( entry.bone < 0 || entry.bone >= static_cast< int >( shot.skeleton.size( ) ) )
			{
				continue;
			}

			const auto& bone = shot.skeleton[ entry.bone ];
			if ( bone.position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			auto dist{ FLT_MAX };
			if ( entry.radius > 0.001f )
			{
				const auto capsule_start = bone.rotation.rotate_vector( entry.mins ) + bone.position;
				const auto capsule_end = bone.rotation.rotate_vector( entry.maxs ) + bone.position;
				const auto segment = capsule_end - capsule_start;
				const auto segment_length_sq = segment.length_sqr( );
				const auto t = segment_length_sq > 0.001f
					? std::clamp( ( shot.impact_position - capsule_start ).dot( segment ) / segment_length_sq, 0.0f, 1.0f )
					: 0.0f;
				dist = ( shot.impact_position - ( capsule_start + segment * t ) ).length( ) - entry.radius;
			}
			else
			{
				auto inverse = bone.rotation;
				inverse.x = -inverse.x;
				inverse.y = -inverse.y;
				inverse.z = -inverse.z;
				const auto local = inverse.rotate_vector( shot.impact_position - bone.position );
				const math::vector3 closest
				{
					std::clamp( local.x, entry.mins.x, entry.maxs.x ),
					std::clamp( local.y, entry.mins.y, entry.maxs.y ),
					std::clamp( local.z, entry.mins.z, entry.maxs.z )
				};
				dist = ( local - closest ).length( );
			}

			if ( dist < best_dist )
			{
				best_dist = dist;
			}
		}

		return best_dist;
	}

	float impacts::ray_distance_to_nearest_hitbox( const shot_record& shot, const math::vector3& direction, int hitgroup ) const
	{
		const auto game_scene_node = memory::read<std::uintptr_t>( shot.victim_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			return FLT_MAX;
		}

		const auto hitbox_set = systems::g_hitboxes.query( game_scene_node );
		if ( hitbox_set.count <= 0 )
		{
			return FLT_MAX;
		}

		auto best_dist{ FLT_MAX };
		const auto& shoot_position = shot.shoot_position;

		for ( const auto& entry : hitbox_set )
		{
			if ( entry.bone < 0 || entry.bone >= static_cast< int >( shot.skeleton.size( ) ) )
			{
				continue;
			}

			if ( hitgroup >= 0 && systems::g_hitboxes.hitgroup_from_hitbox( entry.index ) != hitgroup )
			{
				continue;
			}

			const auto& bone = shot.skeleton[ entry.bone ];
			if ( bone.position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			auto dist{ FLT_MAX };
			if ( entry.radius > 0.001f )
			{
				const auto capsule_start = bone.rotation.rotate_vector( entry.mins ) + bone.position;
				const auto capsule_end = bone.rotation.rotate_vector( entry.maxs ) + bone.position;
				const auto segment = capsule_end - capsule_start;
				const auto to_start = capsule_start - shoot_position;
				const auto perpendicular_segment = segment - direction * segment.dot( direction );
				const auto perpendicular_start = to_start - direction * to_start.dot( direction );
				const auto perpendicular_length_sq = perpendicular_segment.length_sqr( );
				auto segment_t = perpendicular_length_sq > 1.0e-6f
					? std::clamp( -perpendicular_start.dot( perpendicular_segment ) / perpendicular_length_sq, 0.0f, 1.0f )
					: 0.0f;
				auto segment_point = capsule_start + segment * segment_t;
				auto ray_t = ( segment_point - shoot_position ).dot( direction );

				if ( ray_t < 0.0f )
				{
					const auto segment_length_sq = segment.length_sqr( );
					segment_t = segment_length_sq > 1.0e-6f
						? std::clamp( ( shoot_position - capsule_start ).dot( segment ) / segment_length_sq, 0.0f, 1.0f )
						: 0.0f;
					segment_point = capsule_start + segment * segment_t;
					ray_t = 0.0f;
				}

				const auto ray_point = shoot_position + direction * ray_t;
				dist = ( segment_point - ray_point ).length( ) - entry.radius;
			}
			else
			{
				auto inverse = bone.rotation;
				inverse.x = -inverse.x;
				inverse.y = -inverse.y;
				inverse.z = -inverse.z;
				const auto local_origin = inverse.rotate_vector( shoot_position - bone.position );
				const auto local_direction = inverse.rotate_vector( direction );
				auto entry_t{ 0.0f };
				auto exit_t{ FLT_MAX };

				const auto intersect_axis = [ & ]( float origin, float delta, float minimum, float maximum )
				{
					if ( std::fabs( delta ) < 1.0e-8f )
					{
						return origin >= minimum && origin <= maximum;
					}

					auto first = ( minimum - origin ) / delta;
					auto second = ( maximum - origin ) / delta;
					if ( first > second ) std::swap( first, second );
					entry_t = std::max( entry_t, first );
					exit_t = std::min( exit_t, second );
					return entry_t <= exit_t;
				};

				if ( intersect_axis( local_origin.x, local_direction.x, entry.mins.x, entry.maxs.x ) &&
					intersect_axis( local_origin.y, local_direction.y, entry.mins.y, entry.maxs.y ) &&
					intersect_axis( local_origin.z, local_direction.z, entry.mins.z, entry.maxs.z ) )
				{
					dist = 0.0f;
				}
				else
				{
					const auto center = ( entry.mins + entry.maxs ) * 0.5f;
					const auto extents = ( entry.maxs - entry.mins ) * 0.5f;
					const auto to_center = center - local_origin;
					const auto projection = std::max( to_center.dot( local_direction ), 0.0f );
					dist = std::max( ( to_center - local_direction * projection ).length( ) - extents.length( ), 0.0f );
				}
			}

			if ( dist < best_dist )
			{
				best_dist = dist;
			}
		}

		return best_dist;
	}

	void impacts::add_hit_log( const hit_data& data )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );
		const auto& cfg = settings::g_misc.m_impacts;

		std::unique_lock lock( this->m_mtx );

		log entry{};
		entry.name = this->get_player_name( data.victim );
		entry.damage = data.damage;
		entry.health = data.health;
		entry.time = current_time;
		entry.offset.set_stiffness( 260.0f );
		entry.offset.set_damping( 18.0f );
		entry.offset.snap( -16.0f );
		entry.offset.set_target( 0.0f );
		entry.alpha.fade_in( 0.25f );
		entry.snapped = false;
		entry.duration = cfg.hit_log_duration;
		entry.hitgroup = systems::g_hitboxes.hitgroup_to_name( data.hitgroup );
		entry.weapon_type = data.weapon_type;

		if ( data.was_aimbot && !data.mismatch_reason.empty( ) )
		{
			const auto expected_name = systems::g_hitboxes.hitgroup_to_name( data.expected_hitgroup );
			entry.reason = std::format( "{} was expected ({})", expected_name, data.mismatch_reason );
		}
		else if ( data.was_aimbot && data.health > 0 && data.expected_damage > 0.0f && static_cast< float >( data.damage ) < data.expected_damage )
		{
			entry.reason = std::format( "expected {:.0f} damage, dealt {}", data.expected_damage, data.damage );
		}

		if ( cfg.console_log.value || cfg.chat_log.value )
		{
			std::string plain_msg{};
			std::string chat_msg{};

			if ( data.weapon_type == cstypes::weapon_type::taser )
			{
				plain_msg = std::format( "zapped the fuck out of {}", entry.name );
				chat_msg = detail::format_taser_chat_message( entry.name );
			}
			else if ( data.weapon_type == cstypes::weapon_type::knife )
			{
				plain_msg = std::format( "knifed {} for {} ({} remaining)", entry.name, entry.damage, entry.health );
				chat_msg = detail::format_knife_chat_message( entry.name, entry.damage, entry.health );
			}
			else if ( !entry.reason.empty( ) )
			{
				plain_msg = std::format( "hit {} for {} in {}, {} ({} remaining)", entry.name, entry.damage, entry.hitgroup, entry.reason, entry.health );
				chat_msg = detail::format_hit_chat_message( entry.name, entry.damage, entry.hitgroup, entry.health, entry.reason );
			}
			else
			{
				plain_msg = std::format( "hit {} for {} in {} ({} remaining)", entry.name, entry.damage, entry.hitgroup, entry.health );
				chat_msg = detail::format_hit_chat_message( entry.name, entry.damage, entry.hitgroup, entry.health );
			}

			if ( cfg.console_log.value )
			{
				logging::console::print( xs( "{}" ), plain_msg );
			}

			if ( cfg.chat_log.value )
			{
				detail::chat_print_vixy( chat_msg.c_str( ) );
			}
		}

		if ( cfg.hit_log.value )
		{
			this->m_logs.push_back( std::move( entry ) );

			if ( this->m_logs.size( ) > 5 )
			{
				this->m_logs.erase( this->m_logs.begin( ) );
			}
		}

	}

	void impacts::add_miss_log( const shot_record& shot, const char* reason )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );
		const auto& cfg = settings::g_misc.m_impacts;

		const auto name = this->get_player_name_from_pawn( shot.victim_pawn );
		const auto group = systems::g_hitboxes.hitgroup_to_name( shot.hitgroup );

		// Linha compacta com os numeros de lag comp do tiro.
		if ( shot.diag.valid )
		{
			this->write_shot_diag( shot, this->analyze_shot( shot ), "miss", name, -1 );
		}

		if ( cfg.console_log.value || cfg.chat_log.value )
		{
			std::string plain_msg{};
			std::string chat_msg{};

			{
				plain_msg = std::format( "missed {}, targeted {} (hc={:.0f}%, dmg={:.0f}, reason={})", name, group, shot.hitchance * 100.0f, shot.damage, reason );
				chat_msg = detail::chat_dim( "missed " ) + detail::chat_white( name ) + detail::chat_dim( ", targeted " ) + detail::chat_white( group ) + detail::chat_dim( std::format( " (hc={:.0f}%, dmg={:.0f}, reason={})", shot.hitchance * 100.0f, shot.damage, reason ) );
			}

			if ( cfg.console_log.value )
			{
				logging::console::print( xs( "{}" ), plain_msg );
			}

			if ( cfg.chat_log.value )
			{
				detail::chat_print_vixy( chat_msg.c_str( ) );
			}
		}

		if ( !cfg.miss_log.value )
		{
			return;
		}

		log entry{};
		entry.name = name;

		entry.reason = reason;

		entry.damage = 0;
		entry.health = -1;
		entry.time = current_time;
		entry.offset.set_stiffness( 260.0f );
		entry.offset.set_damping( 18.0f );
		entry.offset.snap( -16.0f );
		entry.offset.set_target( 0.0f );
		entry.alpha.fade_in( 0.25f );
		entry.snapped = false;
		entry.is_miss = true;
		entry.duration = settings::g_misc.m_impacts.miss_log_duration;
		entry.weapon_type = shot.weapon_type;

		this->m_logs.push_back( std::move( entry ) );

		if ( this->m_logs.size( ) > 5 )
		{
			this->m_logs.erase( this->m_logs.begin( ) );
		}

	}

	float impacts::seed_deviation( const shot_record& shot ) const
	{
		const auto& d = shot.diag;
		// No spread exato depende do seed (o angulo enviado ja desconta o desvio
		// sorteado): a bala prevista vai do olho ao ponto mirado.
		if ( !d.valid || !d.no_spread || !d.ns_exact || !shot.impact_confirmed )
		{
			return -1.0f;
		}

		const auto origin = shot.shoot_position;
		const auto to_impact = shot.impact_position - origin;
		const auto dist = to_impact.length( );
		if ( dist <= 0.1f )
		{
			return -1.0f;
		}

		const auto predicted = d.aim_point - origin;
		if ( predicted.length_sqr( ) < 1.0f )
		{
			return -1.0f;
		}

		const auto dot = std::clamp( predicted.normalized( ).dot( to_impact * ( 1.0f / dist ) ), -1.0f, 1.0f );
		return math::helpers::rad_to_deg( std::acosf( dot ) );
	}

	void impacts::check_misses( )
	{
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto current_time = memory::read<float>( global_vars + 0x30 );

		constexpr auto hurt_grace_period{ 0.35f };
		constexpr auto absolute_timeout{ 1.0f };

		const auto& cfg = settings::g_misc.m_impacts;

		for ( auto it = this->m_pending_shots.begin( ); it != this->m_pending_shots.end( ); )
		{
			if ( it->resolved )
			{
				it = this->m_pending_shots.erase( it );
				continue;
			}

			const auto elapsed = current_time - it->time;
			const auto impact_elapsed = it->impact_confirmed ? ( current_time - it->impact_time ) : 0.0f;
			const auto is_stale = it->impact_confirmed && impact_elapsed > hurt_grace_period;
			const auto is_expired = elapsed > absolute_timeout;

			if ( is_stale || is_expired )
			{
				// A predicted trigger command is not necessarily a shot (notably
				// while cocking the R8). Discard it unless the server fire path or
				// a bullet impact confirms that a round was emitted.
				if ( !it->server_confirmed && !it->impact_confirmed )
				{
					it = this->m_pending_shots.erase( it );
					continue;
				}

				it->resolved = true;

				// console/chat logs tambem saem do add_miss_log (que gateia o visual
				// por miss_log internamente)
				if ( cfg.miss_log.value || cfg.console_log.value || cfg.chat_log.value )
				{
					// sem impacto: death / target died / no impact
					const auto* reason = this->classify_shot_deviation( *it );
					this->add_miss_log( *it, reason );
				}

				it = this->m_pending_shots.erase( it );
				continue;
			}

			++it;
		}
	}

	void impacts::render_hit_markers( xdraw::draw_list& draw_list, float time )
	{
		const auto& cfg = settings::g_misc.m_impacts;

		std::unique_lock lock( this->m_mtx );

		for ( auto it = this->m_hitmarkers.begin( ); it != this->m_hitmarkers.end( ); )
		{
			const auto duration = cfg.hit_marker_duration;
			const auto elapsed = time - it->time;

			if ( elapsed > duration )
			{
				it = this->m_hitmarkers.erase( it );
				continue;
			}

			const auto screen = systems::g_view.project( it->position );
			const auto progress = elapsed / duration;

			const auto ease_out = 1.0f - ( progress * progress );
			const auto alpha = static_cast< std::uint8_t >( ease_out * 255.0f );
			const auto color = xdraw::color( cfg.hit_marker_color.value.r, cfg.hit_marker_color.value.g, cfg.hit_marker_color.value.b, alpha );

			const auto x = screen.x, y = screen.y;

			const auto is_fortnite = cfg.hit_marker_type == settings::misc::impacts::marker_type::fortnite;
			const auto show_classic = !is_fortnite && ( cfg.hit_marker_type == settings::misc::impacts::marker_type::classic || cfg.hit_marker_type == settings::misc::impacts::marker_type::both );
			const auto show_damage = !is_fortnite && ( cfg.hit_marker_type == settings::misc::impacts::marker_type::damage || cfg.hit_marker_type == settings::misc::impacts::marker_type::both );

			if ( is_fortnite )
			{
				// Design portado do PluginSense (CFortniteDamage): o numero e feito de
				// sprites (digitos brancos com outline embutido), tintados pela cor do
				// corpo ou de headshot. O numero inteiro sobe numa curva quartica e some
				// no fim; cada digito da um "pop" elastico escalonado da esquerda pra direita.
				if ( !systems::g_view.projection_valid( screen ) )
				{
					++it;
					continue;
				}

				const auto& digits = rendering::g_fonts.fortnite_digits;
				const auto src_w = static_cast< float >( rendering::g_fonts.fortnite_digit_w );
				const auto src_h = static_cast< float >( rendering::g_fonts.fortnite_digit_h );

				if ( !digits[ 0 ] || src_w <= 0.0f || src_h <= 0.0f )
				{
					++it;
					continue;
				}

				const auto quart_in = []( float t )
				{
					t = std::clamp( t, 0.0f, 1.0f );
					return t * t * t * t;
				};

				const auto elastic_out = []( float t )
				{
					t = std::clamp( t, 0.0f, 1.0f );
					if ( t <= 0.0f || t >= 1.0f )
					{
						return t;
					}

					constexpr auto c4 = ( 2.0f * std::numbers::pi_v<float> ) / 3.0f;
					return std::pow( 2.0f, -10.0f * t ) * std::sin( ( t * 10.0f - 0.75f ) * c4 ) + 1.0f;
				};

				// fade quartico: opaco quase a vida toda e some rapido no fim (igual PluginSense).
				const auto fade = quart_in( progress );
				const auto life_alpha = 1.0f - fade;
				if ( life_alpha <= 0.0f )
				{
					++it;
					continue;
				}

				const auto damage_text = std::to_string( it->damage );
				const auto base_scale = std::clamp( cfg.hit_marker_fortnite_scale.value, 0.25f, 3.0f ) * 0.5f;
				const auto digit_advance = src_w * base_scale;
				const auto total_width = digit_advance * static_cast< float >( damage_text.size( ) );
				const auto start_x = x - total_width * 0.5f + digit_advance * 0.5f;
				const auto base_y = y - fade * cfg.hit_marker_fortnite_rise.value;

				const auto& tint_rgb = it->headshot ? cfg.hit_marker_fortnite_headshot.value : cfg.hit_marker_color.value;
				const auto tint_a = static_cast< std::uint8_t >( std::clamp( life_alpha, 0.0f, 1.0f ) * 255.0f );
				const auto glow_on = static_cast< bool >( cfg.hit_marker_glow );

				for ( auto i = 0ull; i < damage_text.size( ); ++i )
				{
					const auto digit = damage_text[ i ] - '0';
					if ( digit < 0 || digit > 9 || !digits[ digit ] )
					{
						continue;
					}

					// cada digito tem uma duracao de pop um pouco maior -> cascata; (elastic - fade)
					// faz o digito estourar (overshoot) e depois encolher junto com o fade.
					const auto digit_duration = 1.0f + static_cast< float >( i + 1 ) * 0.25f;
					const auto elastic = elastic_out( elapsed / digit_duration );
					const auto anim_scale = std::max( 0.01f, base_scale * ( elastic - fade ) );

					const auto w = src_w * anim_scale;
					const auto h = src_h * anim_scale;
					const auto cx = start_x + static_cast< float >( i ) * digit_advance;
					const auto px = cx - w * 0.5f;
					const auto py = base_y - h * 0.5f;

					const auto srv = digits[ digit ].Get( );

					if ( glow_on )
					{
						const auto glow_a = static_cast< std::uint8_t >( static_cast< float >( tint_a ) * cfg.hit_marker_glow_strength );
						if ( glow_a > 0 )
						{
							xdraw::get_glow( ).image( px, py, w, h, srv, xdraw::color{ tint_rgb.r, tint_rgb.g, tint_rgb.b, glow_a } );
						}
					}

					draw_list.image( px, py, w, h, srv, xdraw::color{ tint_rgb.r, tint_rgb.g, tint_rgb.b, tint_a } );
				}

				++it;
				continue;
			}

			auto size{ 0.0f };
			auto gap{ 0.0f };

			if ( show_classic )
			{
				const auto expand_progress = std::min( elapsed * 20.0f, 1.0f );
				const auto ease_expand = 1.0f - std::pow( 1.0f - expand_progress, 4.0f );

				const auto base_size{ 10.0f };
				const auto base_gap{ 3.0f };
				const auto expand_amount = 6.0f * ( 1.0f - ease_expand );

				size = base_size + expand_amount;
				gap = base_gap + expand_amount * 0.3f;
			}

			constexpr auto thickness{ 1.25f };

			auto draw_arm = [ & ]( xdraw::draw_list& target, float x1, float y1, float x2, float y2, xdraw::color col, float thick )
				{
					const auto dx = x2 - x1;
					const auto dy = y2 - y1;
					const auto len = std::sqrt( dx * dx + dy * dy );

					if ( len < 0.001f )
					{
						return;
					}

					const auto col_clear = xdraw::color{ col.r, col.g, col.b, 0 };
					const auto mx = ( x1 + x2 ) * 0.5f;
					const auto my = ( y1 + y2 ) * 0.5f;

					const float pts[ ]{ x1, y1, mx, my, x2, y2 };
					const xdraw::color cols[ ]{ col_clear, col, col };

					target.polyline_gradient( pts, cols, false, thick );
				};

			auto damage_text = std::string{};
			auto draw_x{ 0.0f };
			auto draw_y{ 0.0f };

			if ( show_damage )
			{
				const auto base_offset = show_classic ? 20.0f : 0.0f;

				damage_text = std::to_string( it->damage );
				const auto [text_w, text_h] = xdraw::measure_text( damage_text );

				const auto text_x = x - text_w * 0.5f;
				const auto text_y = y - base_offset - text_h * 0.5f;

				const auto shake_progress = std::max( 0.0f, 1.0f - elapsed * 8.0f );
				const auto shake_x = std::sin( elapsed * 50.0f ) * shake_progress * 3.0f;
				const auto shake_y = std::cos( elapsed * 45.0f ) * shake_progress * 2.0f;

				draw_x = text_x + shake_x;
				draw_y = text_y + shake_y;
			}

			if ( cfg.hit_marker_glow && alpha > 0 )
			{
				auto& glow = xdraw::get_glow( );
				const auto glow_a = static_cast< std::uint8_t >( static_cast< float >( alpha ) * cfg.hit_marker_glow_strength );
				const auto glow_col = xdraw::color{ cfg.hit_marker_color.value.r, cfg.hit_marker_color.value.g, cfg.hit_marker_color.value.b, glow_a };

				if ( show_classic )
				{
					for ( auto t = 0; t < 3; ++t )
					{
						const auto glow_thick = thickness + 1.0f + static_cast< float >( t ) * 2.0f;

						draw_arm( glow, x - size, y - size, x - gap, y - gap, glow_col, glow_thick );
						draw_arm( glow, x + size, y - size, x + gap, y - gap, glow_col, glow_thick );
						draw_arm( glow, x - size, y + size, x - gap, y + gap, glow_col, glow_thick );
						draw_arm( glow, x + size, y + size, x + gap, y + gap, glow_col, glow_thick );
					}
				}

				if ( show_damage )
				{
					glow.text( draw_x, draw_y, damage_text, glow_col );
				}
			}

			if ( show_classic )
			{
				draw_arm( draw_list, x - size, y - size, x - gap, y - gap, color, thickness );
				draw_arm( draw_list, x + size, y - size, x + gap, y - gap, color, thickness );
				draw_arm( draw_list, x - size, y + size, x - gap, y + gap, color, thickness );
				draw_arm( draw_list, x + size, y + size, x + gap, y + gap, color, thickness );
			}

			if ( show_damage )
			{
				draw_list.text( draw_x, draw_y, damage_text, color );
			}

			++it;
		}
	}

	void impacts::render_logs( xdraw::draw_list& draw_list, float time )
	{
		std::unique_lock lock( this->m_mtx );

		const auto& s = xui::ctx( ).style;

		// H4 (2026-10-23): texto puro com sombra, sem fundo.
		//   [hit] nome in head for 138 (0 hp)
		//   [miss] nome due to spread
		// Entrada nova vai pra BAIXO e desliza 16px da esquerda com um quique;
		// na saida a linha encolhe junto com o alpha e as de baixo sobem suave.
		constexpr auto fade_ratio{ 0.8f };
		constexpr auto entry_spacing{ 2.0f };
		constexpr auto base_x{ 15.0f };
		constexpr auto base_y{ 15.0f };
		constexpr auto h{ 18.0f };
		constexpr auto r{ 6.0f };

		// bloco arrastavel com o menu aberto. O handle e fixo porque a largura das
		// linhas so e conhecida dentro do loop, e a primeira linha sempre cobre ele.
		constexpr auto handle_w{ 170.0f };
		auto block_x{ 0.0f };
		auto block_y{ 0.0f };
		auto& log_cfg = settings::g_misc.m_impacts;
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_hitlog" ), handle_w, h,
			base_x, base_y, log_cfg.log_pos_x.value, log_cfg.log_pos_y.value, block_x, block_y );

		using rendering::log_span;
		using rendering::log_tone;

		// sem log nenhum nao havia o que agarrar: com o menu aberto mostra um alvo
		if ( rendering::g_menu.is_open( ) && this->m_logs.empty( ) )
		{
			static constexpr log_span k_placeholder[ ]{ { "[hit] ", log_tone::tag_hit }, { "hit log", log_tone::dim } };
			rendering::draw_log_line( draw_list, block_x, block_y, h, k_placeholder, std::size( k_placeholder ), 1.0f );
		}

		if ( grabbable )
		{
			draw_list.rect( block_x - 4.0f, block_y - 2.0f, handle_w + 8.0f, h + 4.0f, s.accent, xdraw::corner_radius{ r } );
		}

		const auto dt = xdraw::delta_time( );
		auto y_target{ 0.0f };
		auto log_extent_w{ handle_w };

		for ( auto it = this->m_logs.begin( ); it != this->m_logs.end( ); )
		{
			const auto elapsed = time - it->time;
			const auto duration = it->duration;
			const auto fade_start = duration * fade_ratio;

			if ( elapsed > duration && it->alpha.finished( ) )
			{
				it = this->m_logs.erase( it );
				continue;
			}

			const auto leaving = elapsed > fade_start;
			if ( leaving && it->alpha.alpha( ) > 0.5f )
			{
				it->alpha.fade_out( 0.3f );
			}

			it->offset.update( );
			it->alpha.update( );

			if ( !it->snapped && it->offset.settled( ) )
			{
				it->offset.snap( 0.0f );
				it->snapped = true;
			}

			const auto alpha = it->alpha.alpha( );
			const auto slide_x = it->snapped ? 0.0f : it->offset.value( );

			// posicao suavizada: nasce no lugar certo, depois segue o alvo
			if ( it->y_s < 0.0f ) it->y_s = y_target;
			it->y_s += ( y_target - it->y_s ) * std::min( 14.0f * dt, 1.0f );

			if ( alpha > 0.01f )
			{
				std::array<log_span, 12> spans{};
				std::size_t n{};
				const auto add = [ & ]( std::string_view t, log_tone tone ) { if ( n < spans.size( ) ) spans[ n++ ] = { t, tone }; };

				const auto damage_text = std::to_string( it->damage );
				const auto hp_text = std::format( " ({} hp)", std::max( it->health, 0 ) );

				if ( it->is_miss )
				{
					add( "[miss] ", log_tone::tag_miss );
					add( it->name, log_tone::main );
					add( " due to ", log_tone::dim );
					add( it->reason, log_tone::miss_value );
					if ( !it->hitgroup.empty( ) )
					{
						add( " ", log_tone::dim );
						add( it->hitgroup, log_tone::dim );
					}
				}
				else if ( it->weapon_type == cstypes::weapon_type::knife )
				{
					add( "[hit] ", log_tone::tag_hit );
					add( "knifed ", log_tone::dim );
					add( it->name, log_tone::main );
					add( " for ", log_tone::dim );
					add( damage_text, log_tone::hit_value );
					add( hp_text, log_tone::dim );
				}
				else if ( it->weapon_type == cstypes::weapon_type::taser )
				{
					add( "[hit] ", log_tone::tag_hit );
					add( "zapped ", log_tone::dim );
					add( it->name, log_tone::main );
				}
				else
				{
					add( "[hit] ", log_tone::tag_hit );
					add( it->name, log_tone::main );
					add( " in ", log_tone::dim );
					add( it->hitgroup, log_tone::main );
					add( " for ", log_tone::dim );
					add( damage_text, log_tone::hit_value );
					add( hp_text, log_tone::dim );
					if ( !it->reason.empty( ) )
					{
						add( ", ", log_tone::dim );
						add( it->reason, log_tone::dim );
					}
				}

				const auto x = block_x + slide_x;
				const auto y = block_y + it->y_s;
				rendering::draw_log_line( draw_list, x, y, h, spans.data( ), n, alpha );

				log_extent_w = std::max( log_extent_w, rendering::measure_log_line( spans.data( ), n ) + slide_x );
			}

			// saindo: a linha encolhe com o alpha, as de baixo sobem junto
			y_target += ( h + entry_spacing ) * ( leaving ? alpha : 1.0f );
			++it;
		}

		// area real do bloco (cresce com as entradas) para o layout do HUD
		rendering::hud_occupy( xui::fnv1a( "hud_hitlog" ), block_x, block_y, log_extent_w,
			std::max( h, y_target - entry_spacing ) );
	}

	void impacts::render_bullet_impact_overlays( xdraw::draw_list& draw_list, float time )
	{
		const auto& cfg = settings::g_misc.m_impacts;

		if ( !cfg.bullet_impact_effect.value )
		{
			return;
		}

		const auto type = cfg.bullet_impact_effect_type.value;
		if ( type == settings::misc::impacts::bullet_impact_type::sparks )
		{
			return;
		}

		std::unique_lock lock( this->m_mtx );

		const auto duration = cfg.bullet_impact_effect_duration.value;
		constexpr auto half_size{ 1.75f };

		for ( auto it = this->m_bullet_impacts.begin( ); it != this->m_bullet_impacts.end( ); )
		{
			const auto elapsed = time - it->time;

			if ( elapsed > duration )
			{
				it = this->m_bullet_impacts.erase( it );
				continue;
			}

			const auto progress = elapsed / duration;
			const auto fade = 1.0f - ( progress * progress );
			const auto alpha = static_cast< std::uint8_t >( fade * 255.0f );

			if ( alpha == 0 )
			{
				++it;
				continue;
			}

			const math::vector3 corners[ 8 ]
			{
				it->position + math::vector3{ -half_size, -half_size, -half_size },
				it->position + math::vector3{  half_size, -half_size, -half_size },
				it->position + math::vector3{  half_size,  half_size, -half_size },
				it->position + math::vector3{ -half_size,  half_size, -half_size },
				it->position + math::vector3{ -half_size, -half_size,  half_size },
				it->position + math::vector3{  half_size, -half_size,  half_size },
				it->position + math::vector3{  half_size,  half_size,  half_size },
				it->position + math::vector3{ -half_size,  half_size,  half_size },
			};

			float sx[ 8 ]{}, sy[ 8 ]{};
			auto all_valid{ true };

			for ( auto i = 0; i < 8; ++i )
			{
				const auto proj = systems::g_view.project( corners[ i ] );
				if ( !systems::g_view.projection_valid( proj ) )
				{
					all_valid = false;
					break;
				}

				sx[ i ] = proj.x;
				sy[ i ] = proj.y;
			}

			if ( !all_valid )
			{
				++it;
				continue;
			}

			const auto scale_alpha = [ alpha ]( xdraw::color c ) -> xdraw::color { return xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( ( c.a / 255.0f ) * ( alpha / 255.0f ) * 255.0f ) }; };
			const auto fill_col = scale_alpha( cfg.bullet_impact_effect_fill_color.value );
			const auto edge_col = scale_alpha( cfg.bullet_impact_effect_edge_color.value );

			constexpr int faces[ 6 ][ 4 ]
			{
				{ 0, 3, 2, 1 },
				{ 4, 5, 6, 7 },
				{ 0, 1, 5, 4 },
				{ 2, 3, 7, 6 },
				{ 0, 4, 7, 3 },
				{ 1, 2, 6, 5 },
			};

			for ( const auto& f : faces )
			{
				float poly[ 8 ]
				{
					sx[ f[ 0 ] ], sy[ f[ 0 ] ],
					sx[ f[ 1 ] ], sy[ f[ 1 ] ],
					sx[ f[ 2 ] ], sy[ f[ 2 ] ],
					sx[ f[ 3 ] ], sy[ f[ 3 ] ],
				};

				draw_list.convex_filled( { poly, 8 }, fill_col );
			}

			constexpr std::pair<int, int> edges[ 12 ]
			{
				{ 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
				{ 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
				{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
			};

			if ( cfg.bullet_impact_effect_glow )
			{
				auto& glow = xdraw::get_glow( );

				const auto edge_glow_a = static_cast< std::uint8_t >( static_cast< float >( edge_col.a ) * cfg.bullet_impact_effect_glow_strength );
				const auto edge_glow_col = xdraw::color{ edge_col.r, edge_col.g, edge_col.b, edge_glow_a };

				const auto fill_glow_a = static_cast< std::uint8_t >( static_cast< float >( fill_col.a ) * cfg.bullet_impact_effect_glow_strength );
				const auto fill_glow_col = xdraw::color{ fill_col.r, fill_col.g, fill_col.b, fill_glow_a };

				for ( const auto& f : faces )
				{
					float poly[ 8 ]
					{
						sx[ f[ 0 ] ], sy[ f[ 0 ] ],
						sx[ f[ 1 ] ], sy[ f[ 1 ] ],
						sx[ f[ 2 ] ], sy[ f[ 2 ] ],
						sx[ f[ 3 ] ], sy[ f[ 3 ] ],
					};

					glow.convex_filled( { poly, 8 }, fill_glow_col );
				}

				for ( const auto& [a, b] : edges )
				{
					const float line[ 4 ]{ sx[ a ], sy[ a ], sx[ b ], sy[ b ] };
					glow.polyline( { line, 4 }, edge_glow_col, false, 1.0f );
				}
			}

			for ( const auto& [a, b] : edges )
			{
				const float line[ 4 ]{ sx[ a ], sy[ a ], sx[ b ], sy[ b ] };
				draw_list.polyline( { line, 4 }, edge_col, false, 1.0f );
			}

			++it;
		}
	}

	namespace custom_sound_detail {

		[[nodiscard]] std::wstring sounds_directory( )
		{
			wchar_t app_data[ MAX_PATH ]{};
			if ( FAILED( SHGetFolderPathW( nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, app_data ) ) )
			{
				return {};
			}

			const auto root = std::wstring( app_data ) + L"\\vixy";
			const auto sounds = root + L"\\sounds";

			CreateDirectoryW( root.c_str( ), nullptr );
			CreateDirectoryW( sounds.c_str( ), nullptr );

			return sounds;
		}

		[[nodiscard]] std::string sanitize_filename( std::string_view name )
		{
			std::string out{};
			out.reserve( name.size( ) );

			for ( const auto c : name )
			{
				if ( std::isalnum( static_cast< unsigned char >( c ) ) || c == '_' || c == '-' || c == '.' )
				{
					out.push_back( static_cast< char >( c ) );
				}
			}

			return out;
		}

		[[nodiscard]] bool has_extension( std::string_view name, std::string_view ext )
		{
			if ( name.size( ) < ext.size( ) )
			{
				return false;
			}

			return _strnicmp( name.data( ) + name.size( ) - ext.size( ), ext.data( ), ext.size( ) ) == 0;
		}

void play_engine_path( const char* sound_path, float volume )
		{
			struct
			{
				char padding[ 1080 ];
				int argc;
				const char** argv;
			} args{};

			char volume_str[ 16 ];
			std::snprintf( volume_str, sizeof( volume_str ), "%.2f", volume / 100.0f );

			const char* sound_args[ ]{ "playvol", sound_path, volume_str };
			args.argc = 3;
			args.argv = sound_args;

			memory::call<void>( PATTERN (patterns::play_sound), 0.0f, &args );
		}

		void play_wav_direct( const std::wstring& path, float volume )
		{
			using PlaySoundW_t = BOOL( WINAPI* )( LPCWSTR, HMODULE, DWORD );
			using waveOutSetVolume_t = UINT( WINAPI* )( UINT_PTR, DWORD );

			static const auto winmm = manual_resolver::ensure_loaded( L"winmm.dll" );

			if ( !winmm )
			{
				return;
			}

			static const auto play_fn = reinterpret_cast<PlaySoundW_t>( manual_resolver::get_proc( winmm, "PlaySoundW" ) );
			if ( !play_fn )
			{
				return;
			}

			static const auto set_vol_fn = reinterpret_cast<waveOutSetVolume_t>( manual_resolver::get_proc( winmm, "waveOutSetVolume" ) );
			if ( set_vol_fn )
			{
				const auto level = static_cast<WORD>( std::clamp( volume / 100.0f, 0.0f, 1.0f ) * 0xFFFFu );
				const DWORD vol = static_cast<DWORD>( level ) | ( static_cast<DWORD>( level ) << 16 );
				set_vol_fn( static_cast<UINT_PTR>( static_cast<UINT>( -1 ) ), vol ); // WAVE_MAPPER
			}

			// SND_FILENAME(0x20000) | SND_ASYNC(0x1) | SND_NODEFAULT(0x2)
			play_fn( path.c_str( ), nullptr, 0x00020003u );
		}

		[[nodiscard]] std::wstring resolve_sound_path( std::string_view filename )
		{
			const auto sanitized = sanitize_filename( filename );
			if ( sanitized.empty( ) )
			{
				return {};
			}

			const auto directory = sounds_directory( );
			if ( directory.empty( ) )
			{
				return {};
			}

			const auto wide_name = std::wstring( sanitized.begin( ), sanitized.end( ) );
			const auto full_path = directory + L"\\" + wide_name;

			if ( !std::filesystem::exists( full_path ) )
			{
				return {};
			}

			return full_path;
		}


} // namespace custom_sound_detail

	std::string impacts::custom_sounds_directory_narrow( )
	{
		const auto directory = custom_sound_detail::sounds_directory( );
		if ( directory.empty( ) )
		{
			return {};
		}

		return std::string( directory.begin( ), directory.end( ) );
	}

	std::vector<std::string> impacts::list_custom_sounds( )
	{
		std::vector<std::string> files{};

		const auto directory = custom_sound_detail::sounds_directory( );
		if ( directory.empty( ) )
		{
			return files;
		}

		std::error_code ec{};
		for ( const auto& entry : std::filesystem::directory_iterator( directory, ec ) )
		{
			if ( ec || !entry.is_regular_file( ) )
			{
				continue;
			}

			const auto filename = entry.path( ).filename( ).string( );
			if ( filename.empty( ) )
			{
				continue;
			}

			if ( !custom_sound_detail::has_extension( filename, ".wav" ) )
			{
				continue;
			}

			files.push_back( filename );
		}

		std::sort( files.begin( ), files.end( ) );
		return files;
	}

	void impacts::play_custom_sound( std::string_view filename, float volume ) const
	{
		const auto path = custom_sound_detail::resolve_sound_path( filename );
		if ( !path.empty( ) )
		{
			custom_sound_detail::play_wav_direct( path, volume );
		}
	}

	void impacts::play_sound( settings::misc::impacts::sound_type type, float volume, std::string_view custom_file )
	{
		if ( type == settings::misc::impacts::sound_type::custom )
		{
			this->play_custom_sound( custom_file, volume );
			return;
		}

		const char* sound_path{ nullptr };

		switch ( type )
		{
		case settings::misc::impacts::sound_type::shop_click:
			sound_path = "sounds/ui/panorama/mainmenu_press_shop_01";
			break;
		case settings::misc::impacts::sound_type::home_click:
			sound_path = "sounds/ui/panorama/mainmenu_press_home_01";
			break;
		case settings::misc::impacts::sound_type::bell:
			sound_path = "sounds/training/timer_bell";
			break;
		case settings::misc::impacts::sound_type::killcard:
			sound_path = "sounds/ui/killcard_1";
			break;
		case settings::misc::impacts::sound_type::bullet_casing:
			sound_path = "sounds/weapons/fx/tink/bullet_casing_07";
			break;
		case settings::misc::impacts::sound_type::coin_pickup:
			sound_path = "sounds/ui/coin_pickup_01";
			break;
		case settings::misc::impacts::sound_type::item_drop:
			sound_path = "sounds/ui/item_drop";
			break;
		case settings::misc::impacts::sound_type::popcan:
			sound_path = "sounds/physics/metal/metal_popcan_impact_hard3";
			break;
		case settings::misc::impacts::sound_type::key_press:
			sound_path = "sounds/weapons/c4/key_press7";
			break;
		default:
			return;
		}

		custom_sound_detail::play_engine_path( sound_path, volume );
	}

	// Hit effect e eventos de movimento viraram animacoes de borda no postfx
	// (world::screen_fx + postfx_ps_screen.hlsl); o vinheta 2D antigo saiu.
	void impacts::play_hit_effect( )
	{
		features::world::g_screen_fx.fire_hit( );
	}

	void impacts::trigger_movement_visual( int slot )
	{
		features::world::g_screen_fx.fire_movement( features::world::screen_fx::pixel_surf + slot );
	}

	void impacts::play_kill_effect( std::uintptr_t victim_pawn, bool track_bound )
	{
		const auto particle_manager = memory::read<std::uintptr_t>( addresses::globals::particle_manager );
		if ( !particle_manager )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_impacts;

		const auto index = killfx::resolve( cfg.kill_effect_index.value );

		// Multi-kill guard ported from amphs: 600ms between spawns plus at most 3
		// spawns per 3s window — bursts overflow the engine's effect/sound queues.
		const auto now = static_cast< std::uint64_t >( GetTickCount64( ) );
		if ( now - this->m_kill_effect_last_spawn < 600 )
		{
			return;
		}

		auto in_window = 0;
		for ( const auto stamp : this->m_kill_effect_recent )
		{
			if ( stamp && now - stamp < 3000 )
			{
				++in_window;
			}
		}

		if ( in_window >= 3 )
		{
			return;
		}

		this->m_kill_effect_last_spawn = now;
		this->m_kill_effect_recent[ this->m_kill_effect_recent_idx ] = now;
		this->m_kill_effect_recent_idx = ( this->m_kill_effect_recent_idx + 1 ) % this->m_kill_effect_recent.size( );

		const auto path = killfx::k_effects[ index ].path;

		if ( !this->m_kill_effect_loaded[ index ] )
		{
			struct buffer_string
			{
				std::uint32_t m_unknown1{};
				std::uint32_t m_unknown2{ 0xc00000c8 };

				union
				{
					std::uintptr_t m_str_ptr;
					std::uint8_t data[ 0xc8 ];
				};

				std::uintptr_t m_unknown3{};
				std::uintptr_t m_unknown4{};
			} buffer;

			memory::call<void>(PATTERN (patterns::init_particle_path_buffer), &buffer, path );

			buffer.m_unknown4 = 'fcpv';

			memory::call<void>(PATTERN (patterns::resource_system_precache), addresses::globals::resource_system, &buffer, "" );

			this->m_kill_effect_loaded[ index ] = true;
		}

		math::vector3 color{ 255.0f, 255.0f, 255.0f };
		if ( cfg.kill_effect_custom_color.value )
		{
			color = { static_cast< float >( cfg.kill_effect_color.value.r ), static_cast< float >( cfg.kill_effect_color.value.g ), static_cast< float >( cfg.kill_effect_color.value.b ) };
		}

		// Soul fade follows the ragdoll: a single instance bound to the victim.
		// The engine tears it down with the entity, so it is not tracked.
		if ( killfx::has( index, killfx::bound ) && !killfx::has( index, killfx::contract ) )
		{
			auto effect_index{ detail::invalid_particle_effect };
			memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, path, 8, 0ll, 0ll, 0ll, 0 );

			if ( effect_index == detail::invalid_particle_effect )
			{
				return;
			}

			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 2, &color, 0 );

			struct
			{
				std::intptr_t xy{ 0x7f7fffff7f7fffffll };
				int z{ 0x7f7fffff };
			} default_pos;

			memory::call<bool>(PATTERN (patterns::particle_set_entity_binding), particle_manager, effect_index, 0, victim_pawn, 1, nullptr, &default_pos, 1, 0ll );
			memory::call<bool>(PATTERN (patterns::particle_set_entity_binding), particle_manager, effect_index, 1, victim_pawn, 1, nullptr, &default_pos, 1, 0ll );
            // A movement effect follows a living pawn, so it needs explicit
            // expiry; it cannot rely on a ragdoll being destroyed.
            if (track_bound) {
                std::unique_lock lock(m_mtx);
                m_kill_effects_tracked.push_back({effect_index,now});
            }
			return;
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( victim_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			return;
		}

		const auto position = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
		if ( position.length_sqr( ) < 1.0f )
		{
			return;
		}

		// Intensity stacks up to 3 jittered instances of the same effect.
		const auto intensity = std::clamp( cfg.kill_effect_intensity.value, 0.0f, 1.0f );

		// Motion contract (tools/soulfx): CP0 = death origin, CP1 = tint (custom color
		// or pale default), CP2.x = size, CP3 = (lifetime, rise speed, accel) solved from
		// the speed/height sliders. Unset CPs read 0, so all four are always written.
		// Tracked for the ghost's life + 1.3 s (children trail ~1 s behind).
		if ( killfx::has( index, killfx::motion ) )
		{
			math::vector3 tint = color;
			if ( !cfg.kill_effect_custom_color.value )
			{
				tint = index == killfx::k_angel_soul_index ? math::vector3{ 255.0f, 242.0f, 218.0f } : math::vector3{ 196.0f, 232.0f, 255.0f };
			}

			const math::vector3 size{ std::clamp( cfg.kill_effect_size.value, 0.3f, 3.0f ), 0.0f, 0.0f };
			const auto motion = killfx::solve_soul_motion( cfg.kill_effect_speed.value, cfg.kill_effect_height.value );
			const math::vector3 motion_cp{ motion.lifetime, motion.velocity, motion.accel };

			auto effect_index{ detail::invalid_particle_effect };
			memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, path, 8, 0ll, 0ll, 0ll, 0 );

			if ( effect_index == detail::invalid_particle_effect )
			{
				return;
			}

			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 0, &position, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 1, &tint, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 2, &size, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 3, &motion_cp, 0 );

			std::unique_lock lock( this->m_mtx );
			this->m_kill_effects_tracked.push_back( { effect_index, now, static_cast< std::uint32_t >( ( motion.lifetime + 1.3f ) * 1000.0f ) } );
			return;
		}

		// Contract effects (tools/killfx_*, CONTRACT.md): one instance, every CP written
		// before the first simulate. CP4 = the local player's eye (killer); falls back to
		// a point above the body. Destroyed at life_ms * duration + 1.5 s.
		if ( killfx::has( index, killfx::contract ) )
		{
			const auto& fx = killfx::k_effects[ index ];
			const auto tint = cfg.kill_effect_custom_color.value ? color : math::vector3{ static_cast< float >( fx.r ), static_cast< float >( fx.g ), static_cast< float >( fx.b ) };
			const math::vector3 shape{ std::clamp( cfg.kill_effect_size.value, 0.3f, 3.0f ), std::clamp( cfg.kill_effect_density.value, 0.25f, 2.5f ), 0.0f };
			const auto duration = std::clamp( cfg.kill_effect_duration.value, 0.3f, 3.0f );
			const math::vector3 timing{ duration, std::clamp( cfg.kill_effect_speed.value, 0.3f, 3.0f ), 0.0f };
			const math::vector3 reserved{};

			auto killer = position + math::vector3{ 0.0f, 0.0f, 64.0f };
			if ( const auto local_pawn = systems::g_local.get( ).pawn )
			{
				const auto local_node = memory::read<std::uintptr_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
				if ( local_node )
				{
					const auto origin = memory::read<math::vector3>( local_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
					const auto view_offset = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
					if ( origin.length_sqr( ) > 1.0f )
					{
						killer = origin + view_offset;
					}
				}
			}

			auto effect_index{ detail::invalid_particle_effect };
			memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, path, 8, 0ll, 0ll, 0ll, 0 );

			if ( effect_index == detail::invalid_particle_effect )
			{
				return;
			}

			if ( fx.flags & killfx::bound )
			{
				struct
				{
					std::intptr_t xy{ 0x7f7fffff7f7fffffll };
					int z{ 0x7f7fffff };
				} default_pos;

				// CP0 + CP6 skinned to the victim: CP6 carries Valve's character snapshot
				// (character_taser_bodyfx.vsnap, like soul fade's CP1) for model emission.
				memory::call<bool>(PATTERN (patterns::particle_set_entity_binding), particle_manager, effect_index, 0, victim_pawn, 1, nullptr, &default_pos, 1, 0ll );
				memory::call<bool>(PATTERN (patterns::particle_set_entity_binding), particle_manager, effect_index, 6, victim_pawn, 1, nullptr, &default_pos, 1, 0ll );
			}
			else
			{
				memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 0, &position, 0 );
			}

			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 1, &tint, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 2, &shape, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 3, &timing, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 4, &killer, 0 );
			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 5, &reserved, 0 );

			std::unique_lock lock( this->m_mtx );
			this->m_kill_effects_tracked.push_back( { effect_index, now, static_cast< std::uint32_t >( static_cast< float >( fx.life_ms ) * duration ) + 1500u } );
			return;
		}

		const auto count = std::min( 1 + static_cast< int >( intensity * 2.0f + 0.5f ), 3 );

		for ( auto i = 0; i < count; ++i )
		{
			auto spawn_position = position;
			if ( i > 0 )
			{
				spawn_position.x += static_cast< float >( ( i * 41 ) % 17 ) - 8.0f;
				spawn_position.y += static_cast< float >( ( i * 67 ) % 17 ) - 8.0f;
				spawn_position.z += static_cast< float >( ( i * 23 ) % 13 );
			}

			auto effect_index{ detail::invalid_particle_effect };
			memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, path, 8, 0ll, 0ll, 0ll, 0 );

			if ( effect_index == detail::invalid_particle_effect )
			{
				continue;
			}

			memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 0, &spawn_position, 0 );

			if ( killfx::has( index, killfx::color_cp1 ) )
			{
				memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 1, &color, 0 );
			}

			std::unique_lock lock( this->m_mtx );
			this->m_kill_effects_tracked.push_back( { effect_index, now } );
		}
	}

	void impacts::prune_kill_effects( )
	{
		std::unique_lock lock( this->m_mtx );

		if ( this->m_kill_effects_tracked.empty( ) )
		{
			return;
		}

		const auto particle_manager = memory::read<std::uintptr_t>( addresses::globals::particle_manager );
		const auto now = static_cast< std::uint64_t >( GetTickCount64( ) );

		std::erase_if( this->m_kill_effects_tracked, [ & ]( const tracked_kill_effect& fx )
		{
			if ( now - fx.spawn_tick <= fx.lifetime_ms )
			{
				return false;
			}

			if ( particle_manager )
			{
				memory::call<void>(PATTERN (patterns::particle_destroy_effect), particle_manager, fx.effect_index, true, true );
			}

			return true;
		} );
	}

	void impacts::release_kill_effects( )
	{
		std::unique_lock lock( this->m_mtx );

		if ( this->m_kill_effects_tracked.empty( ) )
		{
			return;
		}

		const auto particle_manager = memory::read<std::uintptr_t>( addresses::globals::particle_manager );
		if ( particle_manager )
		{
			for ( const auto& fx : this->m_kill_effects_tracked )
			{
				memory::call<void>(PATTERN (patterns::particle_destroy_effect), particle_manager, fx.effect_index, true, true );
			}
		}

		this->m_kill_effects_tracked.clear( );
	}

	void impacts::on_level_shutdown( )
	{
		this->release_kill_effects( );
        std::unique_lock lock(m_mtx);
        m_movement_tracker.reset();m_pixel_feedback.reset();m_movement_events.clear();
        features::world::g_screen_fx.clear( );
	}

	void impacts::play_bullet_impact_effect( const math::vector3& position )
	{
		const auto particle_manager = memory::read<std::uintptr_t>( addresses::globals::particle_manager );
		if ( !particle_manager )
		{
			return;
		}

		constexpr auto particle_path{ "particles/embedded/sparks.vpcf" };

		if ( !this->m_bullet_impact_effect_loaded )
		{
			struct buffer_string
			{
				std::uint32_t m_unknown1{};
				std::uint32_t m_unknown2{ 0xc00000c8 };

				union
				{
					std::uintptr_t m_str_ptr;
					std::uint8_t data[ 0xc8 ];
				};

				std::uintptr_t m_unknown3{};
				std::uintptr_t m_unknown4{};
			} buffer;

			memory::call<void>(PATTERN (patterns::init_particle_path_buffer), &buffer, particle_path );

			buffer.m_unknown4 = 'fcpv';

			memory::call<void>(PATTERN (patterns::resource_system_precache), addresses::globals::resource_system, &buffer, "" );

			this->m_bullet_impact_effect_loaded = true;
		}

		auto effect_index{ detail::invalid_particle_effect };
		memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, particle_path, 8, 0ll, 0ll, 0ll, 0 );

		if ( effect_index == detail::invalid_particle_effect )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_impacts;

		memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 0, &position, 0 );

		const math::vector3 color{ static_cast< float >( cfg.bullet_impact_effect_color_spark.value.r ), static_cast< float >( cfg.bullet_impact_effect_color_spark.value.g ), static_cast< float >( cfg.bullet_impact_effect_color_spark.value.b ) };
		memory::call<bool>(PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 1, &color, 0 );
	}

	void impacts::play_bullet_tracer( const math::vector3& position )
	{
		const auto particle_manager = memory::read<std::uintptr_t>( addresses::globals::particle_manager );
		if ( !particle_manager || !systems::g_local.get( ).is_alive )
		{
			return;
		}

		// tools/tracerfx: mesma ordem do STYLES do generate.py (indice persistido no config).
		constexpr const char* k_tracer_paths[ ]{
			"particles/embedded/tracer_laser.vpcf",  "particles/embedded/tracer_energy.vpcf",
			"particles/embedded/tracer_lightning.vpcf", "particles/embedded/tracer_plasma.vpcf",
			"particles/embedded/tracer_wave.vpcf",   "particles/embedded/tracer_smoke.vpcf",
			"particles/embedded/tracer_fire.vpcf",   "particles/embedded/tracer_pearls.vpcf",
			"particles/embedded/tracer_solid.vpcf",  "particles/embedded/tracer_stars.vpcf" };
		constexpr int k_tracer_count{ static_cast< int >( std::size( k_tracer_paths ) ) };

		const int style = std::clamp( settings::g_misc.m_impacts.bullet_tracer_style.value, 0, k_tracer_count - 1 );
		const auto particle_path{ k_tracer_paths[ style ] };
		const auto loaded_bit{ 1u << style };

		if ( !( this->m_bullet_tracers_loaded & loaded_bit ) )
		{
			struct buffer_string
			{
				std::uint32_t m_unknown1{};
				std::uint32_t m_unknown2{ 0xc00000c8 };

				union
				{
					std::uintptr_t m_str_ptr;
					std::uint8_t data[ 0xc8 ];
				};

				std::uintptr_t m_unknown3{};
				std::uintptr_t m_unknown4{};
			} buffer;

			memory::call<void>(PATTERN (patterns::init_particle_path_buffer), &buffer, particle_path );

			buffer.m_unknown4 = 'fcpv';

			memory::call<void>(PATTERN (patterns::resource_system_precache), addresses::globals::resource_system, &buffer, "" );

			this->m_bullet_tracers_loaded |= loaded_bit;
		}

		auto effect_index{ detail::invalid_particle_effect };
		memory::call<int*>(PATTERN (patterns::particle_create_effect), particle_manager, &effect_index, particle_path, 8, 0ll, 0ll, 0ll, 0 );

		if ( effect_index == detail::invalid_particle_effect )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_impacts;

		memory::call<bool>( PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 0, &this->m_buffered_eye_position, 0 );
		memory::call<bool>( PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 1, &position, 0 );

		const math::vector3 color{ static_cast< float >( cfg.bullet_tracer_color.value.r ), static_cast< float >( cfg.bullet_tracer_color.value.g ), static_cast< float >( cfg.bullet_tracer_color.value.b ) };
		memory::call<bool>( PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 2, &color, 0 );

		const math::vector3 lifetime{ cfg.bullet_tracer_duration, 0.0f, 0.0f };
		memory::call<bool>( PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 3, &lifetime, 0 );

		// CP4.x multiplica o raio de todos os renderers; CP nao setado le 0 = tracer invisivel.
		const math::vector3 width{ std::clamp( cfg.bullet_tracer_width.value, 0.25f, 4.0f ), 0.0f, 0.0f };
		memory::call<bool>( PATTERN (patterns::particle_set_control_point), particle_manager, effect_index, 4, &width, 0 );
	}

	void impacts::flush_buffered_impacts( )
	{
		if ( this->m_buffered_impacts.empty( ) )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_impacts;
		const auto& final_pos = this->m_buffered_impacts.back( );

		const auto ray = final_pos - this->m_buffered_eye_position;
		const auto ray_len = ray.length( );

		if ( ray_len < 0.1f )
		{
			return;
		}

		const auto ray_dir = ray * ( 1.0f / ray_len );

		for ( const auto& impact : this->m_buffered_impacts )
		{
			const auto to_impact = impact - this->m_buffered_eye_position;
			const auto proj = to_impact.dot( ray_dir );
			const auto corrected = this->m_buffered_eye_position + ray_dir * std::max( proj, 0.0f );

			const auto type = cfg.bullet_impact_effect_type.value;
			const auto show_overlay = type == settings::misc::impacts::bullet_impact_type::overlay || type == settings::misc::impacts::bullet_impact_type::both;

			if ( cfg.bullet_impact_effect.value && show_overlay )
			{
				this->m_bullet_impacts.push_back( { corrected,  this->m_buffered_impact_time } );

				if ( this->m_bullet_impacts.size( ) > 64 )
				{
					this->m_bullet_impacts.erase( this->m_bullet_impacts.begin( ) );
				}
			}
		}

		if ( cfg.bullet_tracers.value )
		{
			this->play_bullet_tracer( final_pos );
		}
	}

} // namespace features::misc
