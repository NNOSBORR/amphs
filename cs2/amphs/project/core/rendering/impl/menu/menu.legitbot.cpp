#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

#include "../../rendering.hpp"

namespace rendering {

	namespace humanizer_ui {
		// menu.humanizer.cpp: conteudo do popup "Humanizer" (4 abas)
		void draw_popup( settings::combat::legitbot::weapon_group& wg, int group_idx );
	} // namespace humanizer_ui

	namespace detail {

		constexpr const char* hitbox_names_legit[ ]{ "head", "chest", "stomach", "arms", "legs" };
		constexpr const char* aim_type_names_legit[ ]{ "dynamic", "static" };
		constexpr const char* aim_activation_names_legit[ ]{ "always", "assisted", "on attack" };
		constexpr const char* hitbox_vis_mode_names_legit[ ]{ "target", "all enemies" };
		constexpr const char* disabler_names_legit[ ]{ "flashed", "smoke", "in air" };
		constexpr const char* condition_names_legit[ ]{ "only while scoped", "only while able to shoot" };
		constexpr const char* randomize_names_legit[ ]{ "none", "low", "high" };
		constexpr const char* fov_type_names_legit[ ]{ "degrees", "units" };
		constexpr const char* fov_vis_style_names_legit[ ]{ "on target", "on screen", "both" };
		constexpr const char* hitbox_vis_style_names_legit[ ]{ "heat", "points" };
		// ordem = indices de trigger_hitgroups (settings.hpp)
		constexpr const char* hitgroup_names_trigger[ ]{ "head", "neck", "chest", "stomach", "pelvis", "arms", "legs" };

	} // namespace detail

	void menu::draw_legitbot( float group_w ) const
	{
		auto& s = settings::g_combat;
		auto& lb = s.m_legitbot;
		const auto group_idx = std::clamp( this->m_subtab, 0, static_cast< int >( settings::combat::legitbot::k_group_count ) - 1 );
		auto& wg = lb.groups[ static_cast< std::size_t >( group_idx ) ];

		// sem master switch: aimbot/triggerbot ja ligam cada um sozinho
		lb.enabled.value = true;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto col_w = ( content_w - tokens::gap ) * 0.5f;
		const auto right_x = content_x + col_w + tokens::gap;

		// aim/trigger: so a vista escolhida no switch do header e desenhada. No
		// crawl da busca passa pelas duas (cada item guarda a vista dele); ao
		// navegar ate um resultado o switch troca.
		static constexpr const char* k_views[ ]{ "aim", "trigger" };
		const auto crawl = xui::search::crawling( );
		if ( !crawl && s_nav_section >= 0 )
		{
			this->m_legit_view = std::clamp( s_nav_section, 0, 1 );
			s_nav_section = -1;
		}
		this->m_legit_view = std::clamp( this->m_legit_view, 0, 1 );

		struct section_restore
		{
			~section_restore( ) { s_probe_section = -1; s_probe_section_name = nullptr; }
		} restore{};

		// view 1 (trigger): dano mora aqui. Um min damage so (popup do autowall,
		// so tiro penetrado, mesmo valor do aimbot); damage override (tecla)
		// vale para todo tiro. O "min damage" solto do trigger saiu (10-09 22:55:
		// usuario nao entendia dois min damage).
		const auto draw_shared_right = [ & ]( int view )
			{
				if ( xui::begin_child( "OTHER##legitbot_other", 0.0f ) )
				{
					// cada vista tem o seu autowall/min damage (aim e trigger)
					if ( view == 1 )
					{
						xui::checkbox( "autowall##trigger", wg.trigger_autowall );
						if ( xui::begin_popup( "##trigger_aw_popup", 220.0f ) )
						{
							xui::slider_int( "min damage##trigger_aw", wg.trigger_wall_min_damage, 1, 125, "%d" );
							xui::end_popup( );
						}
					}
					else
					{
						xui::checkbox( "autowall", wg.autowall );
						if ( xui::begin_popup( "##aw_popup", 220.0f ) )
						{
							// neverwin: 0 auto (vida x cycle time), 1..100, HP+N, sync = do trigger
							char md_fmt[ 16 ]{ "%d" };
							if ( wg.min_damage.value <= 0 )
							{
								std::snprintf( md_fmt, sizeof( md_fmt ), "auto" );
							}
							else if ( wg.min_damage.value >= 131 )
							{
								std::snprintf( md_fmt, sizeof( md_fmt ), "sync" );
							}
							else if ( wg.min_damage.value > 100 )
							{
								std::snprintf( md_fmt, sizeof( md_fmt ), "HP+%d", wg.min_damage.value - 100 );
							}
							xui::slider_int( "min damage##aw", wg.min_damage, 0, 131, md_fmt );
							xui::slider_int( "penetration limit##aw", wg.pen_limit, 1, 4, "%d" );
							xui::end_popup( );
						}
					}

					if ( view == 1 )
					{
						xui::checkbox( "damage override##trigger", wg.trigger_damage_override );
						if ( xui::begin_popup( "##trigger_dmg_override_popup", 220.0f ) )
						{
							xui::slider_int( "value##trigger_dmg_override", wg.trigger_damage_override_value, 1, 130, "%d" );
							xui::checkbox( "indicator##trigger_dmg_override", lb.m_damage_indicator.enabled );
							xui::end_popup( );
						}
					}

					xui::end_child( );
				}

				if ( xui::begin_child( "BACKTRACK##legitbot_backtrack", 0.0f ) )
				{
					if ( view == 1 )
					{
						// backtrack proprio do trigger (video primordial 10-13): janela
						// em ms, stop after N shots e skeleton do alcance do lag comp
						xui::checkbox( "backtrack##trigger", wg.trigger_backtrack );
						if ( xui::begin_popup( "##trigger_bt_popup", 240.0f ) )
						{
							xui::slider_int( "max time##trigger_bt", wg.trigger_backtrack_time, 1, 250, "%d ms" );
							xui::slider_int( "stop after shots##trigger_bt", wg.trigger_backtrack_stop_shots, 0, 10, wg.trigger_backtrack_stop_shots.value == 0 ? "off" : "%d" );
							xui::checkbox( "skeleton##trigger_bt", wg.trigger_backtrack_skeleton );
							xui::inline_color( "##col_trigger_bt", lb.trigger_backtrack_color );
							xui::end_popup( );
						}
					}
					else
					{
						xui::checkbox( "backtrack", wg.backtrack );
						if ( xui::begin_popup( "##legit_bt_popup", 220.0f ) )
						{
							xui::slider_int( "ticks##legit_bt", wg.backtrack_ticks, 1, 12, "%d" );
							xui::end_popup( );
						}
					}

					xui::end_child( );
				}

				if ( xui::begin_child( "DISABLERS##legitbot_disablers", 0.0f ) )
				{
					xui::multicombo( "disablers", wg.disablers, detail::disabler_names_legit, 3 );
					// thresholds da neverwin: 0 = qualquer flash/smoke corta, 100 = nunca
					if ( xui::begin_popup( "##disablers_popup", 240.0f ) )
					{
						xui::slider_int( "flash threshold", wg.flash_threshold, 0, 100, "%d%%" );
						xui::slider_int( "smoke threshold", wg.smoke_threshold, 0, 100, "%d%%" );
						xui::end_popup( );
					}

					// so na vista aim: o trigger mantem o card como era (altura)
					if ( view == 0 )
					{
						xui::multicombo( "conditions##aim", wg.aim_conditions, detail::condition_names_legit, 2 );

						// globais (todas as armas)
						xui::checkbox( "automatic weapons", lb.automatic_weapons );
						if ( xui::begin_popup( "##auto_weapons_popup", 220.0f ) )
						{
							xui::slider_int( "interval##auto_weapons", lb.automatic_weapons_interval, 74, 350,
								lb.automatic_weapons_interval.value <= 74 ? "auto" : "%d ms" );
							xui::end_popup( );
						}
						xui::combo( "randomize", lb.randomize.value, detail::randomize_names_legit, 3 );
					}
					xui::end_child( );
				}
			};

		const auto first = crawl ? 0 : this->m_legit_view;
		const auto last = crawl ? 1 : this->m_legit_view;
		for ( auto view = first; view <= last; ++view )
		{
			if ( crawl )
			{
				s_probe_section = view;
				s_probe_section_name = k_views[ view ];
			}

			xui::push_id( static_cast< std::uintptr_t >( view + 900 ) );

			xui::layout::set_cursor( content_x - wx, body_y - wy );
			if ( !xui::begin_column( "##legitbot_col_left", col_w, this->m_body_h ) )
			{
				xui::pop_id( );
				return;
			}

			if ( view == 0 )
			{
				if ( xui::begin_child( "AIMBOT##legitbot_aimbot", 0.0f ) )
				{
					xui::checkbox( "aimbot", wg.aimbot );
					xui::combo( "activation", wg.aim_activation.value, detail::aim_activation_names_legit, 3 );

					// Safe mode clamps (settings::g_misc.safe_mode): marcacao
					// visual na zona travada do slider. Valores da zona vermelha
					// NAO sao usados em jogo — legit::effective_group clampa.
					const auto safe_on = settings::g_misc.safe_mode.value;
					if ( safe_on ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
						settings::combat::legitbot::k_safe_max_fov );
					// fov em graus ou em unidades (neverwin: "58u" = distancia do alvo ao
					// raio da mira); o tipo fica no "..."
					if ( wg.fov_type.value == 1 )
					{
						if ( safe_on ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
							settings::combat::legitbot::k_safe_max_fov_units );
						xui::slider_float( "fov##units", wg.fov_units, 5.0f, 200.0f, "%.0fu" );
					}
					else
					{
						xui::slider_float( "fov", wg.fov, 0.5f, 30.0f, "%.1f°" );
					}
					if ( xui::begin_popup( "##fov_type_popup", 220.0f ) )
					{
						xui::combo( "fov type", wg.fov_type.value, detail::fov_type_names_legit, 2 );
						xui::end_popup( );
					}
					if ( safe_on ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_smooth ) );
					xui::slider_int( "smooth", wg.smooth, 0, 100, "%d%%" );
					// neverwin "smoothing options": forma do caminho + first bullet delay
					if ( xui::begin_popup( "##smooth_popup", 240.0f ) )
					{
						xui::combo( "aim type", wg.aim_type.value, detail::aim_type_names_legit, 2 );
						if ( wg.aim_type.value == 0 )
						{
							xui::slider_int( "easing out", wg.aim_easing, 0, 100, "%d%%" );
						}
						if ( safe_on ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_aim_curve ) );
						xui::slider_int( "aim curve", wg.aim_curve, 0, 100, "%d%%" );
						xui::checkbox( "first bullet delay", wg.aim_first_bullet_delay );
						xui::end_popup( );
					}
					// movimento planejado por alvo (curva, trajetoria, ruido e
					// calibracao do proprio flick); ligado, substitui o caminho do smooth
					xui::checkbox( "humanizer", wg.humanizer );
					if ( xui::begin_popup( "##humanizer_popup", 340.0f ) )
					{
						humanizer_ui::draw_popup( wg, group_idx );
						xui::end_popup( );
					}
					xui::multicombo( "hitboxes", wg.hitboxes, detail::hitbox_names_legit, 5 );
					xui::checkbox( "closest hitbox", wg.closest_hitbox );
					// tecla + valor no "..."
					xui::checkbox( "damage override##aim", wg.damage_override );
					if ( xui::begin_popup( "##aim_dmg_override_popup", 220.0f ) )
					{
						xui::slider_int( "value##aim_dmg_override", wg.damage_override_value, 1, 130, "%d" );
						xui::checkbox( "indicator##aim_dmg_override", lb.m_damage_indicator.enabled );
						xui::end_popup( );
					}
					// reaction time: alvo valido na fov ha X ms antes do aim reagir;
					// switch delay no "..." (neverwin "reaction options")
					xui::slider_int( "reaction time", wg.aim_reaction_time, 0, 500, "%d ms" );
					if ( xui::begin_popup( "##reaction_popup", 240.0f ) )
					{
						if ( safe_on ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_switch_delay ) );
						xui::slider_int( "switch delay", wg.switch_delay, 0, 500, "%d ms" );
						xui::end_popup( );
					}

					xui::checkbox( "quick stop", wg.aim_quick_stop );
					if ( xui::begin_popup( "##aim_quick_stop_popup", 240.0f ) )
					{
						xui::checkbox( "full stop##aim_qs", wg.aim_quick_stop_full );
						xui::slider_int( "reaction time##aim_qs", wg.aim_quick_stop_reaction, 0, 500, "%d ms" );
						xui::end_popup( );
					}

					// pausa (blend 0) ou mistura com o mouse do usuario
					xui::checkbox( "mouse override", wg.mouse_override );
					if ( xui::begin_popup( "##legit_mo_popup", 240.0f ) )
					{
						xui::slider_float( "threshold##legit_mo", wg.mouse_override_threshold, 0.1f, 10.0f, "%.1f°" );
						xui::slider_int( "pause##legit_mo", wg.mouse_override_time, 50, 1000, "%d ms" );
						xui::slider_int( "blend##legit_mo", wg.mouse_override_blend, 0, 100, wg.mouse_override_blend.value > 0 ? "%d%%" : "pause" );
						xui::end_popup( );
					}

					xui::checkbox( "visualize fov", wg.visualize_fov );

					if ( xui::begin_popup( "##fov_color_popup", 220.0f ) )
					{
						xui::combo( "style##fov_vis", wg.fov_vis_style.value, detail::fov_vis_style_names_legit, 3 );
						xui::color_picker( "color##fov", wg.fov_color );
						xui::end_popup( );
					}

					// mancha de calor nas hitboxes do aim (cor + modo no "...")
					xui::checkbox( "visualize hitboxes", wg.visualize_hitboxes );

					if ( xui::begin_popup( "##hitbox_vis_popup", 220.0f ) )
					{
						xui::combo( "show on##hitbox_vis", wg.hitbox_vis_mode.value, detail::hitbox_vis_mode_names_legit, 2 );
						xui::combo( "style##hitbox_vis", wg.hitbox_vis_style.value, detail::hitbox_vis_style_names_legit, 2 );
						xui::color_picker( wg.hitbox_vis_style.value == 1 ? "high priority##hitbox_vis" : "color##hitbox_vis", wg.hitbox_vis_color );
						if ( wg.hitbox_vis_style.value == 1 )
						{
							xui::color_picker( "low priority##hitbox_vis", wg.hitbox_vis_low_color );
						}
						xui::color_picker( "aim point##hitbox_vis", wg.hitbox_vis_point_color );
						xui::end_popup( );
					}

					// marcador que some em 1 s quando o aim trava num alvo novo
					xui::checkbox( "visualize target", wg.visualize_target );
					if ( xui::begin_popup( "##target_vis_popup", 220.0f ) )
					{
						xui::color_picker( "color##target_vis", wg.target_color );
						xui::end_popup( );
					}

					// rastros do spray: sem compensar x compensado (5 s)
					xui::checkbox( "visualize recoil", wg.visualize_recoil );
					if ( xui::begin_popup( "##recoil_vis_popup", 220.0f ) )
					{
						xui::color_picker( "original##recoil_vis", wg.recoil_original_color );
						xui::color_picker( "compensated##recoil_vis", wg.recoil_compensated_color );
						xui::end_popup( );
					}

					xui::end_child( );
				}

				// Card inteiro (mouse override incluso) oculto por
				// features::k_hide_humanize ate validacao em jogo.
				if constexpr ( !features::k_hide_humanize )
				{
					if ( xui::begin_child( "HUMANIZE##legitbot_humanize", 0.0f ) )
					{
						// mouse override foi pro card AIMBOT (10-29)

						// Camada combat/humanize/* (lado comportamental do VACNet): session
						// afeta RT via warmup/peak/fatigue/tilt/flow; perception enfileira
						// estimulos (periferia/flash); aim troca smooth por min-jerk +
						// overshoot + tremor. Todos default OFF -> comportamento antigo.
						auto& m = settings::g_misc;
						xui::checkbox( "humanize session", m.humanize_session );
						if ( xui::begin_popup( "##humanize_session_popup", 240.0f ) )
						{
							xui::slider_int( "rt override##hz", m.humanize_rt_base, 0, 500, "%d ms" );
							xui::end_popup( );
						}
						xui::checkbox( "humanize perception", m.humanize_perception );
						if ( xui::begin_popup( "##humanize_perception_popup", 240.0f ) )
						{
							xui::slider_int( "fov penalty##hz", m.humanize_fov_penalty, 0, 200, "%d%%" );
							xui::slider_int( "flash penalty##hz", m.humanize_flash_penalty, 0, 300, "%d%%" );
							xui::end_popup( );
						}
						xui::checkbox( "humanize aim", m.humanize_aim );
						if ( xui::begin_popup( "##humanize_aim_popup", 240.0f ) )
						{
							xui::slider_int( "flick threshold##hz", m.humanize_aim_flick_threshold, 3, 20, "%d\xC2\xB0" );
							xui::slider_int( "overshoot##hz", m.humanize_aim_overshoot, 0, 200, "%d%%" );
							xui::slider_int( "tremor##hz", m.humanize_aim_tremor, 0, 150, "%d%%" );
							xui::slider_int( "flick duration##hz", m.humanize_aim_duration, 50, 200, "%d%%" );
							xui::end_popup( );
						}

						xui::end_child( );
					}
				}
			}
			else
			{
				// Vista trigger em cards com titulo (como o Semi). Alturas medidas
				// para o corpo de 402px: esquerda ~306, direita ~374 com o
				// draw_shared_right — por isso auto scope/stop moram no ACCURACY
				// (10-09: min damage/override foram pro OTHER, junto do autowall)
				// em vez de um card ASSIST proprio (que passava do corpo e rolava).
				// Rotulos = o que a busca indexa e realca (display + card).
				if ( xui::begin_child( "TRIGGERBOT##legitbot_triggerbot", 0.0f ) )
				{
					xui::checkbox( "triggerbot", wg.triggerbot );
					xui::multicombo( "hitgroups##trigger", wg.trigger_hitgroups, detail::hitgroup_names_trigger, 7 );

					xui::checkbox( "seeded", wg.give_me_your_seed );
					if ( xui::begin_popup( "##trigger_seed_popup", 220.0f ) )
					{
						const auto safe_on_seed = settings::g_misc.safe_mode.value;
						xui::checkbox( "restricted##trigger_seed", wg.trigger_seed_restricted );
						if ( safe_on_seed ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
							static_cast<float>( settings::combat::legitbot::k_safe_max_trigger_seed_strength ) );
						xui::slider_int( "strength##trigger_seed", wg.trigger_seed_strength, 10, 100, "%d%%" );
						xui::checkbox( "silent correction##trigger_seed", wg.trigger_seed_silent );
						if ( wg.trigger_seed_silent.value )
						{
							if ( safe_on_seed ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
								settings::combat::legitbot::k_safe_max_trigger_seed_silent_fov );
							xui::slider_float( "silent fov##trigger_seed", wg.trigger_seed_silent_fov, 0.1f, 5.0f, "%.1f°" );
						}
						xui::end_popup( );
					}

					xui::end_child( );
				}

				if ( xui::begin_child( "TIMING##legitbot_trigger_timing", 0.0f ) )
				{
					const auto safe_on_tt = settings::g_misc.safe_mode.value;
					if ( safe_on_tt ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_trigger_delay ) );
					// = capture delay da neverwin (tempo com a mira no alvo antes do tiro)
					xui::slider_int( "capture delay##trigger", wg.trigger_delay, 0, 500, "%d ms" );
					if ( safe_on_tt ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_trigger_visible_delay ) );
					xui::slider_int( "visible delay##trigger", wg.trigger_visible_delay, 0, 500, "%d ms" );
					if ( safe_on_tt ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
						static_cast<float>( settings::combat::legitbot::k_safe_max_trigger_burst ) );
					xui::slider_int( "burst##trigger", wg.trigger_burst, 0, 100, "%d ms" );

					xui::checkbox( "flick guard##trigger", wg.trigger_flick_guard );
					if ( xui::begin_popup( "##trigger_flick_popup", 220.0f ) )
					{
						if ( safe_on_tt ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
							settings::combat::legitbot::k_safe_max_trigger_flick_speed );
						xui::slider_float( "max speed##trigger_flick", wg.trigger_flick_speed, 0.5f, 10.0f, "%.1f°/tick" );
						if ( safe_on_tt ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_trigger_flick_settle ) );
						xui::slider_int( "on target##trigger_flick", wg.trigger_flick_settle, 0, 500, "%d ms" );
						xui::end_popup( );
					}

					xui::end_child( );
				}
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );
			if ( !xui::begin_column( "##legitbot_col_right", col_w, this->m_body_h ) )
			{
				xui::pop_id( );
				return;
			}

			if ( view == 0 )
			{
				if ( xui::begin_child( "RECOIL##legitbot_rcs", 0.0f ) )
				{
					xui::checkbox( "recoil control", wg.rcs );
					if ( xui::begin_popup( "##rcs_popup", 220.0f ) )
					{
						xui::slider_int( "min##rcs", wg.rcs_min, 50, 150, "%d%%" );
						xui::slider_int( "max##rcs", wg.rcs_max, 50, 150, "%d%%" );
						xui::slider_int( "start bullet##rcs", wg.rcs_start_bullet, 1, 5, "%d" );
						xui::slider_int( "vertical##rcs", wg.rcs_vertical, 0, 100, "%d%%" );
						xui::slider_int( "horizontal##rcs", wg.rcs_horizontal, 0, 100, "%d%%" );
						xui::slider_int( "dampening##rcs", wg.rcs_dampening, -1, 100, wg.rcs_dampening.value < 0 ? "off" : "%d ms" );
						xui::end_popup( );
					}

					xui::checkbox( "standalone rcs", wg.standalone_rcs );
					if ( xui::begin_popup( "##srcs_popup", 220.0f ) )
					{
						xui::slider_int( "strength##srcs", wg.standalone_rcs_strength, 0, 100, "%d%%" );
						xui::slider_int( "min##srcs", wg.standalone_rcs_min, 50, 150, "%d%%" );
						xui::slider_int( "max##srcs", wg.standalone_rcs_max, 50, 150, "%d%%" );
						xui::slider_int( "start bullet##srcs", wg.standalone_rcs_start_bullet, 1, 5, "%d" );
						xui::slider_int( "vertical##srcs", wg.standalone_rcs_vertical, 0, 100, "%d%%" );
						xui::slider_int( "horizontal##srcs", wg.standalone_rcs_horizontal, 0, 100, "%d%%" );
						xui::slider_int( "dampening##srcs", wg.standalone_rcs_dampening, -1, 200, wg.standalone_rcs_dampening.value < 0 ? "off" : "%d ms" );
						xui::checkbox( "crosshair recovery##srcs", wg.standalone_rcs_recovery );
						xui::end_popup( );
					}

					xui::end_child( );
				}
			}
			else
			{
				if ( xui::begin_child( "ACCURACY##legitbot_trigger_accuracy", 0.0f ) )
				{
					const auto safe_on_ac = settings::g_misc.safe_mode.value;
					// hitchance: safe mode TETO (nao floor). Zona vermelha no FINAL do slider.
					if ( safe_on_ac ) xui::next_slider_safe_clamp( std::numeric_limits<float>::quiet_NaN( ),
						static_cast<float>( settings::combat::legitbot::k_safe_max_trigger_hitchance ) );
					xui::slider_int( "hitchance##trigger", wg.trigger_hitchance, 0, 100, "%d%%" );
					// 0 = desligado. "off" cabe na caixa padrao do valor (o "0% (off)"
					// alargava a caixa e desalinhava o trilho do card). Seguro no
					// campo de edicao: parse_edit_number (strtod) sem numero mantem o
					// valor atual, nao lanca excecao.
					if ( safe_on_ac ) xui::next_slider_safe_clamp( static_cast<float>( settings::combat::legitbot::k_safe_min_trigger_min_accuracy ) );
					xui::slider_int( "min accuracy##trigger", wg.trigger_min_accuracy, 0, 100,
						wg.trigger_min_accuracy.value > 0 ? "%d%%" : "off" );
					xui::checkbox( "auto scope", wg.trigger_auto_scope );
					xui::checkbox( "auto stop", wg.trigger_auto_stop );
					xui::checkbox( "accuracy crouch", wg.trigger_accuracy_crouch );

					xui::end_child( );
				}
			}

			draw_shared_right( view );

			xui::end_column( );
			xui::pop_id( );
		}

		if ( group_idx == 0 )
		{
			lb.propagate_from_all( );
		}
	}

} // namespace rendering