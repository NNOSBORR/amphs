#pragma once

#include <charconv>
#include <utilities/math/math.hpp>
#include <external/config.hpp>
#include <core/features/world/weather_types.hpp>
#include <core/features/world/sky_objects_types.hpp>

namespace settings {

	struct combat
	{
		struct legitbot
		{
			// 0 = all, 1..6 = weapon categories
			static constexpr auto k_group_count{ 7u };

			struct weapon_group
			{
				xui::setting aimbot{ false, { VK_XBUTTON2, xui::bind_mode::hold_on }, "aimbot", "legitbot" };
				config::val<float> fov{ 5.0f };
				config::val<int> smooth{ 5 };
				config::bools<5> hitboxes{ { true, false, false, false, false } };

				xui::setting rcs{ false, {}, "recoil control", "legitbot" };
				config::val<int> rcs_min{ 95 };
				config::val<int> rcs_max{ 105 };

				xui::setting standalone_rcs{ false, {}, "standalone rcs", "legitbot" };
				config::val<int> standalone_rcs_strength{ 100 };
				config::val<int> standalone_rcs_min{ 95 };
				config::val<int> standalone_rcs_max{ 105 };

				xui::setting triggerbot{ false, { VK_XBUTTON1, xui::bind_mode::hold_on }, "triggerbot", "legitbot" };
				config::val<int> trigger_delay{ 5 };
				config::val<int> trigger_hitchance{ 80 };
				xui::setting trigger_head_only{ false, {}, "trigger head only", "legitbot" }; // legado: fora do menu, configs antigas ainda carregam
				// legado: head, chest, stomach, arms, legs (mesma ordem do `hitboxes` do aim);
				// fora do menu, so vale quando trigger_hitgroups esta todo desmarcado
				config::bools<5> trigger_hitboxes{ { true, true, true, true, true } };
				xui::setting give_me_your_seed{ false, {}, "trigger seed mode", "legitbot" };

				// head, neck, chest, stomach, pelvis, arms, legs (nenhum marcado = todos)
				config::bools<7> trigger_hitgroups{ { true, true, true, true, true, true, true } };
				xui::setting trigger_seed_restricted{ false, {}, "trigger seed restricted", "legitbot" };
				config::val<int> trigger_seed_strength{ 100 };   // 10..100 % do raio da capsula
				// silent correction (Discord 10-09): o seed procura, ate trigger_seed_silent_fov
				// graus da mira, o angulo cuja bala semeada cai no hitbox; so o history muda
				xui::setting trigger_seed_silent{ false, {}, "trigger seed silent", "legitbot" };
				config::val<float> trigger_seed_silent_fov{ 1.0f }; // 0.1..5 graus
				config::val<int> trigger_visible_delay{ 0 };     // ms desde que o alvo ficou visivel
				config::val<int> trigger_burst{ 0 };             // ms extras segurando o ataque
				config::val<int> trigger_min_damage{ 1 };        // 1..125
				config::val<int> trigger_min_accuracy{ 0 };      // 0..100 %, 0 = off
				xui::setting trigger_auto_scope{ false, {}, "trigger auto scope", "legitbot" };
				xui::setting trigger_auto_stop{ false, {}, "trigger auto stop", "legitbot" };
				// agacha enquanto o trigger segura por hitchance/min accuracy: no
				// servidor agachado (FL_DUCKING) o piso de inaccuracy e menor e a
				// recuperacao usa RecoveryTimeCrouch (RE 10-09, UpdateAccuracyPenalty)
				xui::setting trigger_accuracy_crouch{ false, {}, "trigger accuracy crouch", "legitbot" };
				// flick guard (RE MemeSense 10-09, "force mouse speed"): com o mouse do
				// usuario girando mais que trigger_flick_speed graus/tick o trigger so
				// atira se a mira ja esta no alvo ha trigger_flick_settle ms. Corta o
				// tiro no meio de um flick que passa por cima do inimigo
				xui::setting trigger_flick_guard{ false, {}, "trigger flick guard", "legitbot" };
				config::val<float> trigger_flick_speed{ 2.0f };  // 0.5..10 graus/tick
				config::val<int> trigger_flick_settle{ 150 };    // 0..500 ms na mira

				xui::setting autowall{ false, {}, "autowall", "legitbot" };
				config::val<int> min_damage{ 101 };
				// autowall do trigger separado do aim (10-09 22:58: era o MESMO
				// botao nas duas vistas - ligado no aim, o trigger varava parede)
				xui::setting trigger_autowall{ false, {}, "trigger autowall", "legitbot" };
				config::val<int> trigger_wall_min_damage{ 101 };

				// Damage override (sugestao do Discord 10-08, "bind min dmg in aimbot
				// and trigger"): com a tecla
				// ativa o valor vale pra TODO ponto (visivel e penetrado), limitado
				// pela vida do alvo (tiro letal sempre passa). Aim e trigger tem
				// tecla e valor proprios; a lista de binds mostra o numero.
				xui::setting damage_override{ false, {}, "aim damage override", "legitbot" };
				config::val<int> damage_override_value{ 100 };
				xui::setting trigger_damage_override{ false, {}, "trigger damage override", "legitbot" };
				config::val<int> trigger_damage_override_value{ 100 };

				xui::setting backtrack{ false, {}, "backtrack", "legitbot" };
				config::val<int> backtrack_ticks{ 12 };

				// backtrack DO TRIGGER (10-13, video primordial "Lifetime Backtrack"):
				// janela em ms (nao em ticks), e "stop after N shots" = depois de N
				// tiros seguidos no mesmo alvo o trigger volta a atirar na pose atual
				// (0 = nunca para). Skeleton = desenha o record mais velho alcancavel
				// dentro DESTA janela (alcance real do lag comp pro trigger).
				xui::setting trigger_backtrack{ false, {}, "trigger backtrack", "legitbot" };
				config::val<int> trigger_backtrack_time{ 200 };      // 1..250 ms
				config::val<int> trigger_backtrack_stop_shots{ 0 };  // 0 = off, 1..10
				xui::setting trigger_backtrack_skeleton{ false, {}, "trigger backtrack skeleton", "legitbot" };

				xui::setting visualize_fov{ false, {}, "visualize fov", "legitbot" };
				config::col fov_color{ { 255, 255, 255, 150 } };

				// visualize hitboxes (10-16): mancha de "calor" borrada nas capsulas
				// das hitboxes marcadas do aim (cor custom) + ponto da mira no alvo.
				// hitbox_vis_mode: 0 = so o alvo atual, 1 = todos os inimigos
				xui::setting visualize_hitboxes{ false, {}, "visualize hitboxes", "legitbot" };
				config::col hitbox_vis_color{ { 255, 40, 40, 200 } };
				config::val<int> hitbox_vis_mode{ 0 };
				config::col hitbox_vis_point_color{ { 70, 110, 255, 255 } };

				// humanizacao (tudo neutro por padrao = comportamento antigo)
				config::val<int> aim_type{ 0 };        // 0 dynamic (easing por distancia), 1 static (velocidade constante)
				config::val<int> aim_curve{ 0 };       // % de curva lateral na aproximacao
				// 0 always (puxa sempre que o bind do aimbot vale), 1 assisted (passo x cos
				// entre o mouse do usuario e o alvo: parado = nao puxa; RE neverwin 10-28),
				// 2 on attack (so com o IN_ATTACK do usuario)
				config::val<int> aim_activation{ 0 };
				// dynamic: raio do ease-out cubico, 0..100 -> 0..30 graus (neverwin "easing out")
				config::val<int> aim_easing{ 25 };
				xui::setting closest_hitbox{ false, {}, "closest hitbox", "legitbot" };
				config::val<int> switch_delay{ 0 };    // ms antes de travar num alvo novo
				config::bools<3> disablers{ { false, false, false } }; // flashed, smoke, in air
				xui::setting mouse_override{ false, {}, "mouse override", "legitbot" };
				config::val<float> mouse_override_threshold{ 1.0f }; // graus/tick de mouse do usuario
				config::val<int> mouse_override_time{ 250 };         // ms de pausa
				// 0 = pausa (antigo); 1..100 = o aim continua com essa % do passo enquanto o
				// usuario mexe (neverwin "mouse override": mais alto = mais prioridade ao aim)
				config::val<int> mouse_override_blend{ 0 };

				// filtros da neverwin (RE 10-29). Thresholds valem com o disabler marcado:
				// 0 = qualquer flash/smoke corta (igual antes), 100 = nunca corta
				config::val<int> flash_threshold{ 0 };   // % de cegueira tolerada
				config::val<int> smoke_threshold{ 0 };   // % de densidade de smoke no caminho
				config::val<int> pen_limit{ 4 };         // paredes que o autowall do aim atravessa (1..4)
				config::bools<2> aim_conditions{ { false, false } }; // only while scoped, only while able to shoot
				config::val<int> aim_reaction_time{ 0 }; // ms com o alvo valido antes do aim reagir
				xui::setting aim_first_bullet_delay{ false, {}, "aim first bullet delay", "legitbot" };
				xui::setting aim_quick_stop{ false, {}, "aim quick stop", "legitbot" };
				xui::setting aim_quick_stop_full{ false, {}, "aim quick stop full", "legitbot" };
				config::val<int> aim_quick_stop_reaction{ 0 }; // ms

				// recoil (neverwin): bala em que comeca, eixos separados, dampening =
				// SmoothDamp do punch em ms (-1 off), recovery devolve a mira apos o spray
				config::val<int> rcs_start_bullet{ 1 };
				config::val<int> rcs_vertical{ 100 };
				config::val<int> rcs_horizontal{ 100 };
				config::val<int> rcs_dampening{ -1 };
				config::val<int> standalone_rcs_start_bullet{ 2 };
				config::val<int> standalone_rcs_vertical{ 100 };
				config::val<int> standalone_rcs_horizontal{ 100 };
				config::val<int> standalone_rcs_dampening{ -1 };
				xui::setting standalone_rcs_recovery{ false, {}, "standalone rcs recovery", "legitbot" };

				// visualize da neverwin (RE 10-29). fov_type 1 = fov em unidades: distancia
				// do ponto ao raio da mira (o "58u" da neverwin), circulo no mundo em volta
				// do alvo; 0 = graus como sempre foi
				config::val<int> fov_type{ 0 };
				config::val<float> fov_units{ 30.0f };   // 5..200 u
				config::val<int> fov_vis_style{ 2 };   // 0 no alvo, 1 fixo na tela (mira), 2 os dois
				xui::setting visualize_target{ false, {}, "visualize target", "legitbot" };
				config::col target_color{ { 255, 255, 255, 220 } };
				config::val<int> hitbox_vis_style{ 0 };   // 0 calor, 1 pontos low -> high priority
				config::col hitbox_vis_low_color{ { 255, 200, 60, 170 } };
				xui::setting visualize_recoil{ false, {}, "visualize recoil", "legitbot" };
				config::col recoil_original_color{ { 255, 90, 90, 210 } };
				config::col recoil_compensated_color{ { 90, 200, 255, 230 } };

				// Humanizer (2026-11-10, popup do card AIMBOT): cada alvo vira um
				// movimento planejado (combat/humanize/humanizer.*). Curve = progresso
				// x tempo (cubic-bezier x1,y1,x2,y2); Trajectory = arco lateral +
				// ponto de chegada (overshoot) + correcao; Noise = tremor e trancos;
				// Calibration = 24 flicks do proprio usuario (hz_cal_*; moves 0 = nada).
				xui::setting humanizer{ false, {}, "humanizer", "legitbot" };
				config::val<int> hz_preset{ 1 };            // humanizer::k_presets (0 = custom)
				config::val<float> hz_curve_x1{ 0.22f };
				config::val<float> hz_curve_y1{ 0.68f };
				config::val<float> hz_curve_x2{ 0.40f };
				config::val<float> hz_curve_y2{ 1.00f };
				config::val<int> hz_duration{ 100 };        // % do tempo do movimento (50..250)
				config::val<float> hz_curve_threshold{ 2.0f };  // graus: abaixo disso so acompanha
				config::val<float> hz_switch_threshold{ 4.0f }; // graus: alvo pulou mais que isso = replaneja (0 = nunca)
				config::val<int> hz_arc{ 10 };              // % da distancia de desvio lateral (0..40)
				config::val<int> hz_arc_side{ 0 };          // 0 random, 1 left, 2 right
				config::val<int> hz_land{ 4 };              // % de overshoot medio (-15..15)
				config::val<int> hz_land_spread{ 3 };       // +-% aleatorio na chegada
				config::val<int> hz_correction{ 110 };      // ms da correcao apos chegar fora
				config::val<int> hz_shake{ 25 };            // % (100 = 0.08 graus)
				config::val<int> hz_shake_hz{ 8 };          // 3..14 Hz
				config::val<float> hz_jerks{ 0.6f };        // trancos por segundo (0..3)
				config::val<int> hz_speed_var{ 12 };        // +-% no tempo de cada movimento
				xui::setting hz_use_cal{ false, {}, "humanizer use calibration", "legitbot" };
				config::val<int> hz_cal_moves{ 0 };
				config::val<float> hz_cal_a{ 0.0f };        // ms: T = a + b * log2( 1 + D_px / 32 )
				config::val<float> hz_cal_b{ 0.0f };
				config::val<float> hz_cal_x1{ 0.0f };
				config::val<float> hz_cal_y1{ 0.0f };
				config::val<float> hz_cal_x2{ 1.0f };
				config::val<float> hz_cal_y2{ 1.0f };
				config::val<float> hz_cal_land{ 0.0f };     // fracao (0.04 = passa 4%)
				config::val<float> hz_cal_land_sd{ 0.0f };
				config::val<float> hz_cal_arc{ 0.0f };      // fracao da distancia
				config::val<float> hz_cal_arc_sd{ 0.0f };
				config::val<float> hz_cal_shake{ 0.0f };    // px RMS
				config::val<float> hz_cal_jerks{ 0.0f };    // sub-movimentos extras por flick
				config::val<float> hz_cal_speed_sd{ 0.0f }; // desvio relativo do tempo

				void init( std::string_view cat )
				{
					const auto s = std::string( cat );

					this->aimbot.category = s;
					this->rcs.category = s;
					this->standalone_rcs.category = s;
					this->triggerbot.category = s;
					this->trigger_head_only.category = s;
					this->give_me_your_seed.category = s;
					this->trigger_seed_restricted.category = s;
					this->trigger_seed_silent.category = s;
					this->trigger_auto_scope.category = s;
					this->trigger_auto_stop.category = s;
					this->trigger_accuracy_crouch.category = s;
					this->trigger_flick_guard.category = s;
					this->autowall.category = s;
					this->trigger_autowall.category = s;
					this->damage_override.category = s;
					this->trigger_damage_override.category = s;
					this->backtrack.category = s;
					this->trigger_backtrack.category = s;
					this->trigger_backtrack_skeleton.category = s;
					this->visualize_fov.category = s;
					this->visualize_hitboxes.category = s;
					this->closest_hitbox.category = s;
					this->mouse_override.category = s;
					this->aim_first_bullet_delay.category = s;
					this->aim_quick_stop.category = s;
					this->aim_quick_stop_full.category = s;
					this->standalone_rcs_recovery.category = s;
					this->visualize_target.category = s;
					this->visualize_recoil.category = s;
					this->humanizer.category = s;
					this->hz_use_cal.category = s;

					this->hz_preset.reg( s, "humanizer preset" );
					this->hz_curve_x1.reg( s, "humanizer curve x1" );
					this->hz_curve_y1.reg( s, "humanizer curve y1" );
					this->hz_curve_x2.reg( s, "humanizer curve x2" );
					this->hz_curve_y2.reg( s, "humanizer curve y2" );
					this->hz_duration.reg( s, "humanizer duration" );
					this->hz_curve_threshold.reg( s, "humanizer curve threshold" );
					this->hz_switch_threshold.reg( s, "humanizer switch threshold" );
					this->hz_arc.reg( s, "humanizer arc" );
					this->hz_arc_side.reg( s, "humanizer arc side" );
					this->hz_land.reg( s, "humanizer land" );
					this->hz_land_spread.reg( s, "humanizer land spread" );
					this->hz_correction.reg( s, "humanizer correction" );
					this->hz_shake.reg( s, "humanizer shake" );
					this->hz_shake_hz.reg( s, "humanizer shake hz" );
					this->hz_jerks.reg( s, "humanizer jerks" );
					this->hz_speed_var.reg( s, "humanizer speed var" );
					this->hz_cal_moves.reg( s, "humanizer cal moves" );
					this->hz_cal_a.reg( s, "humanizer cal a" );
					this->hz_cal_b.reg( s, "humanizer cal b" );
					this->hz_cal_x1.reg( s, "humanizer cal x1" );
					this->hz_cal_y1.reg( s, "humanizer cal y1" );
					this->hz_cal_x2.reg( s, "humanizer cal x2" );
					this->hz_cal_y2.reg( s, "humanizer cal y2" );
					this->hz_cal_land.reg( s, "humanizer cal land" );
					this->hz_cal_land_sd.reg( s, "humanizer cal land sd" );
					this->hz_cal_arc.reg( s, "humanizer cal arc" );
					this->hz_cal_arc_sd.reg( s, "humanizer cal arc sd" );
					this->hz_cal_shake.reg( s, "humanizer cal shake" );
					this->hz_cal_jerks.reg( s, "humanizer cal jerks" );
					this->hz_cal_speed_sd.reg( s, "humanizer cal speed sd" );

					this->fov.reg( s, "fov" );
					this->smooth.reg( s, "smooth" );
					this->hitboxes.reg( s, "hitboxes" );
					this->rcs_min.reg( s, "rcs min" );
					this->rcs_max.reg( s, "rcs max" );
					this->standalone_rcs_strength.reg( s, "standalone rcs strength" );
					this->standalone_rcs_min.reg( s, "standalone rcs min" );
					this->standalone_rcs_max.reg( s, "standalone rcs max" );
					this->trigger_delay.reg( s, "trigger delay" );
					this->trigger_hitchance.reg( s, "trigger hitchance" );
					this->trigger_hitboxes.reg( s, "trigger hitboxes" );
					this->trigger_hitgroups.reg( s, "trigger hitgroups" );
					this->trigger_seed_strength.reg( s, "trigger seed strength" );
					this->trigger_seed_silent_fov.reg( s, "trigger seed silent fov" );
					this->trigger_visible_delay.reg( s, "trigger visible delay" );
					this->trigger_burst.reg( s, "trigger burst" );
					this->trigger_min_damage.reg( s, "trigger min damage" );
					this->trigger_min_accuracy.reg( s, "trigger min accuracy" );
					this->trigger_flick_speed.reg( s, "trigger flick speed" );
					this->trigger_flick_settle.reg( s, "trigger flick settle" );
					this->min_damage.reg( s, "min damage" );
					this->trigger_wall_min_damage.reg( s, "trigger wall min damage" );
					this->damage_override_value.reg( s, "aim damage override value" );
					this->trigger_damage_override_value.reg( s, "trigger damage override value" );
					this->backtrack_ticks.reg( s, "backtrack ticks" );
					this->trigger_backtrack_time.reg( s, "trigger backtrack time" );
					this->trigger_backtrack_stop_shots.reg( s, "trigger backtrack stop shots" );
					this->fov_color.reg( s, "fov color" );
					this->hitbox_vis_color.reg( s, "hitbox vis color" );
					this->hitbox_vis_mode.reg( s, "hitbox vis mode" );
					this->hitbox_vis_point_color.reg( s, "hitbox vis point color" );
					this->aim_type.reg( s, "aim type" );
					this->aim_curve.reg( s, "aim curve" );
					this->aim_activation.reg( s, "aim activation" );
					this->aim_easing.reg( s, "aim easing" );
					this->switch_delay.reg( s, "switch delay" );
					this->disablers.reg( s, "disablers" );
					this->mouse_override_threshold.reg( s, "mouse override threshold" );
					this->mouse_override_time.reg( s, "mouse override time" );
					this->mouse_override_blend.reg( s, "mouse override blend" );
					this->flash_threshold.reg( s, "flash threshold" );
					this->smoke_threshold.reg( s, "smoke threshold" );
					this->pen_limit.reg( s, "penetration limit" );
					this->aim_conditions.reg( s, "aim conditions" );
					this->aim_reaction_time.reg( s, "aim reaction time" );
					this->aim_quick_stop_reaction.reg( s, "aim quick stop reaction" );
					this->rcs_start_bullet.reg( s, "rcs start bullet" );
					this->rcs_vertical.reg( s, "rcs vertical" );
					this->rcs_horizontal.reg( s, "rcs horizontal" );
					this->rcs_dampening.reg( s, "rcs dampening" );
					this->standalone_rcs_start_bullet.reg( s, "standalone rcs start bullet" );
					this->standalone_rcs_vertical.reg( s, "standalone rcs vertical" );
					this->standalone_rcs_horizontal.reg( s, "standalone rcs horizontal" );
					this->standalone_rcs_dampening.reg( s, "standalone rcs dampening" );
					this->fov_type.reg( s, "fov type" );
					this->fov_units.reg( s, "fov units" );
					this->fov_vis_style.reg( s, "fov vis style" );
					this->target_color.reg( s, "target color" );
					this->hitbox_vis_style.reg( s, "hitbox vis style" );
					this->hitbox_vis_low_color.reg( s, "hitbox vis low color" );
					this->recoil_original_color.reg( s, "recoil original color" );
					this->recoil_compensated_color.reg( s, "recoil compensated color" );
				}
			};

			xui::setting enabled{ false, {}, "enabled", "legitbot" };

			// Clamps anti-VACNet nos valores EFETIVOS do aim e trigger. NAO
			// sobrescreve o que o user salvou (os sliders ficam onde estao); so
			// clampa no caminho de uso (legit::on_create_move). Ligado pelo
			// toggle `settings::g_misc.safe_mode` (popup do avatar, default
			// true). Motivo: VACNet (ML comportamental, nao code scan) marca aimbot:convict por FOV baixo + snap instantaneo
			// + HS% alta; com os limites abaixo o perfil fica na faixa humana.
			//   fov <= 5 graus (nao snapar de longe)
			//   smooth >= 60 (sem travada; 5=snap, >=60 ~ humano)
			//   aim_type = 1 (static: velocidade constante longe, assentamento
			//   proporcional perto do alvo - legit::apply_aimbot)
			//   closest_hitbox = off (sempre peito/stomach, nao snap na cabeca)
			//   mouse_override = on (pausa aim quando user mexe mouse)
			//   trigger_delay >= 120 ms (nao reage em 5ms como bot)
			//   trigger_visible_delay >= 80 ms (reflex humana ~150-250ms, 80 ja ajuda)
			//   trigger_hitchance <= 55 % (deixa errar as vezes)
			//   trigger_flick_guard = on (nao atira no meio de um flick)
			//   trigger_min_accuracy >= 40 % (nao spray fora do inaccuracy do jogo)
			//   damage_override / trigger_damage_override = off (nunca override)
			// Clamps v2 (10-10 pos VACNet-again com safe mode on): __proto__ ainda
			// pegou cooldown jogando 10-3 80%HS em 3 rounds. Com 55% hitchance e
			// headshots livres, VACNet ainda flagga perfil. Endurece pra humanizar
			// pra valer. Visualmente: aim MAIS LENTO, mira peito (nao cabeca),
			// atira menos. Troca "ganhar MM" por "nao tomar cooldown".
			// 10-10: era FLOOR (fov >= 5) — invertido: FOV maior = snap de mais
			// longe. Agora e TETO, fov <= 5.
			static constexpr float  k_safe_max_fov{ 5.0f };
			// fov em unidades: 40u ~ 5 graus a 450u (distancia media de duelo)
			static constexpr float  k_safe_max_fov_units{ 40.0f };
			static constexpr int    k_safe_min_smooth{ 60 };            // v1 40 -> v2 60 (humano ~50-80)
			static constexpr int    k_safe_aim_type{ 1 };
			static constexpr int    k_safe_min_trigger_delay{ 150 };     // v1 120 -> v2 150
			static constexpr int    k_safe_min_trigger_visible_delay{ 150 }; // v1 80 -> v2 120 -> v3 150 (reacao humana ~150-250ms, piso do estudo)
			static constexpr int    k_safe_max_trigger_hitchance{ 35 };  // v1 55 -> v2 35 (atira muito menos)
			static constexpr int    k_safe_min_trigger_min_accuracy{ 55 }; // v1 40 -> v2 55 (precisa muito mais mira pra firar)
			// Body-aim: forca peito+stomach, desliga head/arms/legs. HS% cai ~50%
			// no uso real; alvo humano HS% vai pra ~20-40% em vez de 80%.
			static constexpr bool   k_safe_body_aim{ false }; // 10-31: desligado a pedido (body-aim nao segurava o VAC Live; aim volta a ir na cabeca)
			// Seed trigger (trigger_seed_strength): >= 100% + silent correction =
			// MemeSense-style silent aim shots. Teto 60 impede strength maxima.
			static constexpr int    k_safe_max_trigger_seed_strength{ 60 };
			// Silent correction FOV: 5° e silent aim essencialmente. Cap 1°.
			static constexpr float  k_safe_max_trigger_seed_silent_fov{ 1.0f };
			// Burst: segurar botao >30ms depois de spam parece macro. Cap 30.
			static constexpr int    k_safe_max_trigger_burst{ 30 };
			// Flick guard: setagem minima 150ms (humano reajusta mira ~150-300ms).
			static constexpr int    k_safe_min_trigger_flick_settle{ 150 };
			// Flick guard: velocidade >3°/tick passa a ser flick (bloqueia tiros
			// no meio de flicks). Mantem a sensibilidade de deteccao.
			static constexpr float  k_safe_max_trigger_flick_speed{ 3.0f };
			// switch_delay: humano nao troca de alvo em 1 tick (snap entre dois
			// corpos = aimbot:convict). 180 ms = ~meio tempo de reacao humano.
			static constexpr int    k_safe_min_switch_delay{ 180 };
			// aim_curve > 0 corta a reta perfeita (metrica trivial pro VacNet):
			// 15% ja da uma curvatura perceptivel sem destruir a precisao.
			static constexpr int    k_safe_min_aim_curve{ 15 };

			// Devolve uma COPIA do grupo com os clamps aplicados (quando o safe
			// mode do avatar esta ligado); usada pelo legit no caminho de uso.
			// Safe mode off = copia sem mudanca (user aceitou o risco).
			// Impl em legit.cpp pra evitar include circular com misc.safe_mode.
			weapon_group effective_group( std::uint32_t weapon_type ) const;

			std::array<weapon_group, k_group_count> groups{};

			legitbot( )
			{
				constexpr const char* weapon_names[ ]{ "all", "pistol", "smg", "rifle", "shotgun", "sniper", "lmg" };

				for ( auto i = 0u; i < k_group_count; ++i )
				{
					this->groups[ i ].init( std::string( "legitbot - " ) + weapon_names[ i ] );
				}
			}

			weapon_group& get_group( std::uint32_t weapon_type )
			{
				const auto idx = weapon_type - cstypes::weapon_type::pistol + 1u;
				return this->groups[ idx > 0 && idx < k_group_count ? idx : 3 ];
			}

			const weapon_group& get_group( std::uint32_t weapon_type ) const
			{
				const auto idx = weapon_type - cstypes::weapon_type::pistol + 1u;
				return this->groups[ idx > 0 && idx < k_group_count ? idx : 3 ];
			}

			void propagate_from_all( )
			{
				const auto& src = this->groups[ 0 ];
				for ( std::uint32_t i = 1; i < k_group_count; ++i )
				{
					auto& d = this->groups[ i ];
					d.aimbot.value = src.aimbot.value;
					d.fov.value = src.fov.value;
					d.smooth.value = src.smooth.value;
					d.rcs.value = src.rcs.value;
					d.rcs_min.value = src.rcs_min.value;
					d.rcs_max.value = src.rcs_max.value;
					d.standalone_rcs.value = src.standalone_rcs.value;
					d.standalone_rcs_strength.value = src.standalone_rcs_strength.value;
					d.standalone_rcs_min.value = src.standalone_rcs_min.value;
					d.standalone_rcs_max.value = src.standalone_rcs_max.value;
					d.triggerbot.value = src.triggerbot.value;
					d.trigger_delay.value = src.trigger_delay.value;
					d.trigger_hitchance.value = src.trigger_hitchance.value;
					d.trigger_head_only.value = src.trigger_head_only.value;
					d.give_me_your_seed.value = src.give_me_your_seed.value;
					d.trigger_seed_restricted.value = src.trigger_seed_restricted.value;
					d.trigger_seed_strength.value = src.trigger_seed_strength.value;
					d.trigger_seed_silent.value = src.trigger_seed_silent.value;
					d.trigger_seed_silent_fov.value = src.trigger_seed_silent_fov.value;
					d.trigger_visible_delay.value = src.trigger_visible_delay.value;
					d.trigger_burst.value = src.trigger_burst.value;
					d.trigger_min_damage.value = src.trigger_min_damage.value;
					d.trigger_min_accuracy.value = src.trigger_min_accuracy.value;
					d.trigger_auto_scope.value = src.trigger_auto_scope.value;
					d.trigger_auto_stop.value = src.trigger_auto_stop.value;
					d.trigger_accuracy_crouch.value = src.trigger_accuracy_crouch.value;
					d.trigger_flick_guard.value = src.trigger_flick_guard.value;
					d.trigger_flick_speed.value = src.trigger_flick_speed.value;
					d.trigger_flick_settle.value = src.trigger_flick_settle.value;
					for ( int b = 0; b < 7; ++b )
					{
						d.trigger_hitgroups.values[ b ] = src.trigger_hitgroups.values[ b ];
					}
					d.autowall.value = src.autowall.value;
					d.min_damage.value = src.min_damage.value;
					d.damage_override.value = src.damage_override.value;
					d.trigger_autowall.value = src.trigger_autowall.value;
					d.trigger_wall_min_damage.value = src.trigger_wall_min_damage.value;
					d.damage_override_value.value = src.damage_override_value.value;
					d.trigger_damage_override.value = src.trigger_damage_override.value;
					d.trigger_damage_override_value.value = src.trigger_damage_override_value.value;
					d.backtrack.value = src.backtrack.value;
					d.backtrack_ticks.value = src.backtrack_ticks.value;
					d.trigger_backtrack.value = src.trigger_backtrack.value;
					d.trigger_backtrack_time.value = src.trigger_backtrack_time.value;
					d.trigger_backtrack_stop_shots.value = src.trigger_backtrack_stop_shots.value;
					d.trigger_backtrack_skeleton.value = src.trigger_backtrack_skeleton.value;
					d.visualize_fov.value = src.visualize_fov.value;
					d.fov_color.value = src.fov_color.value;
					d.visualize_hitboxes.value = src.visualize_hitboxes.value;
					d.hitbox_vis_color.value = src.hitbox_vis_color.value;
					d.hitbox_vis_mode.value = src.hitbox_vis_mode.value;
					d.hitbox_vis_point_color.value = src.hitbox_vis_point_color.value;
					for ( int b = 0; b < 5; ++b )
					{
						d.hitboxes.values[ b ] = src.hitboxes.values[ b ];
						d.trigger_hitboxes.values[ b ] = src.trigger_hitboxes.values[ b ];
					}
					d.aim_type.value = src.aim_type.value;
					d.aim_curve.value = src.aim_curve.value;
					d.aim_activation.value = src.aim_activation.value;
					d.aim_easing.value = src.aim_easing.value;
					d.closest_hitbox.value = src.closest_hitbox.value;
					d.switch_delay.value = src.switch_delay.value;
					for ( int b = 0; b < 3; ++b )
					{
						d.disablers.values[ b ] = src.disablers.values[ b ];
					}
					d.mouse_override.value = src.mouse_override.value;
					d.mouse_override_threshold.value = src.mouse_override_threshold.value;
					d.mouse_override_time.value = src.mouse_override_time.value;
					d.mouse_override_blend.value = src.mouse_override_blend.value;
					d.flash_threshold.value = src.flash_threshold.value;
					d.smoke_threshold.value = src.smoke_threshold.value;
					d.pen_limit.value = src.pen_limit.value;
					for ( int b = 0; b < 2; ++b )
					{
						d.aim_conditions.values[ b ] = src.aim_conditions.values[ b ];
					}
					d.aim_reaction_time.value = src.aim_reaction_time.value;
					d.aim_first_bullet_delay.value = src.aim_first_bullet_delay.value;
					d.aim_quick_stop.value = src.aim_quick_stop.value;
					d.aim_quick_stop_full.value = src.aim_quick_stop_full.value;
					d.aim_quick_stop_reaction.value = src.aim_quick_stop_reaction.value;
					d.rcs_start_bullet.value = src.rcs_start_bullet.value;
					d.rcs_vertical.value = src.rcs_vertical.value;
					d.rcs_horizontal.value = src.rcs_horizontal.value;
					d.rcs_dampening.value = src.rcs_dampening.value;
					d.standalone_rcs_start_bullet.value = src.standalone_rcs_start_bullet.value;
					d.standalone_rcs_vertical.value = src.standalone_rcs_vertical.value;
					d.standalone_rcs_horizontal.value = src.standalone_rcs_horizontal.value;
					d.standalone_rcs_dampening.value = src.standalone_rcs_dampening.value;
					d.standalone_rcs_recovery.value = src.standalone_rcs_recovery.value;
					d.fov_type.value = src.fov_type.value;
					d.fov_units.value = src.fov_units.value;
					d.fov_vis_style.value = src.fov_vis_style.value;
					d.visualize_target.value = src.visualize_target.value;
					d.target_color.value = src.target_color.value;
					d.hitbox_vis_style.value = src.hitbox_vis_style.value;
					d.hitbox_vis_low_color.value = src.hitbox_vis_low_color.value;
					d.visualize_recoil.value = src.visualize_recoil.value;
					d.recoil_original_color.value = src.recoil_original_color.value;
					d.recoil_compensated_color.value = src.recoil_compensated_color.value;
					d.humanizer.value = src.humanizer.value;
					d.hz_preset.value = src.hz_preset.value;
					d.hz_curve_x1.value = src.hz_curve_x1.value;
					d.hz_curve_y1.value = src.hz_curve_y1.value;
					d.hz_curve_x2.value = src.hz_curve_x2.value;
					d.hz_curve_y2.value = src.hz_curve_y2.value;
					d.hz_duration.value = src.hz_duration.value;
					d.hz_curve_threshold.value = src.hz_curve_threshold.value;
					d.hz_switch_threshold.value = src.hz_switch_threshold.value;
					d.hz_arc.value = src.hz_arc.value;
					d.hz_arc_side.value = src.hz_arc_side.value;
					d.hz_land.value = src.hz_land.value;
					d.hz_land_spread.value = src.hz_land_spread.value;
					d.hz_correction.value = src.hz_correction.value;
					d.hz_shake.value = src.hz_shake.value;
					d.hz_shake_hz.value = src.hz_shake_hz.value;
					d.hz_jerks.value = src.hz_jerks.value;
					d.hz_speed_var.value = src.hz_speed_var.value;
					d.hz_use_cal.value = src.hz_use_cal.value;
					d.hz_cal_moves.value = src.hz_cal_moves.value;
					d.hz_cal_a.value = src.hz_cal_a.value;
					d.hz_cal_b.value = src.hz_cal_b.value;
					d.hz_cal_x1.value = src.hz_cal_x1.value;
					d.hz_cal_y1.value = src.hz_cal_y1.value;
					d.hz_cal_x2.value = src.hz_cal_x2.value;
					d.hz_cal_y2.value = src.hz_cal_y2.value;
					d.hz_cal_land.value = src.hz_cal_land.value;
					d.hz_cal_land_sd.value = src.hz_cal_land_sd.value;
					d.hz_cal_arc.value = src.hz_cal_arc.value;
					d.hz_cal_arc_sd.value = src.hz_cal_arc_sd.value;
					d.hz_cal_shake.value = src.hz_cal_shake.value;
					d.hz_cal_jerks.value = src.hz_cal_jerks.value;
					d.hz_cal_speed_sd.value = src.hz_cal_speed_sd.value;
				}
			}

			// Bind flips on the "all" group must reach the per-weapon groups with the menu closed.
			void sync_bound_from_all( )
			{
				static constexpr xui::setting weapon_group::* k_bindable[ ]{
					&weapon_group::aimbot,
					&weapon_group::rcs,
					&weapon_group::standalone_rcs,
					&weapon_group::triggerbot,
					&weapon_group::trigger_head_only,
					&weapon_group::give_me_your_seed,
					&weapon_group::autowall,
					&weapon_group::backtrack,
					&weapon_group::visualize_fov,
					&weapon_group::closest_hitbox,
					&weapon_group::mouse_override,
					&weapon_group::trigger_seed_restricted,
					&weapon_group::trigger_auto_scope,
					&weapon_group::trigger_auto_stop,
					&weapon_group::damage_override,
					&weapon_group::trigger_damage_override,
					&weapon_group::trigger_backtrack,
					&weapon_group::trigger_backtrack_skeleton,
					&weapon_group::visualize_hitboxes,
					&weapon_group::visualize_target,
					&weapon_group::visualize_recoil,
					&weapon_group::humanizer,
				};
				constexpr auto k_field_count = sizeof( k_bindable ) / sizeof( k_bindable[ 0 ] );
				static_assert( k_field_count == std::tuple_size_v< decltype( m_sync_prev ) >, "m_sync_prev fora de sincronia com k_bindable" );

				auto& src = this->groups[ 0 ];

				for ( std::size_t f = 0; f < k_field_count; ++f )
				{
					const auto& s = src.*k_bindable[ f ];
					const auto changed = this->m_sync_valid && s.value != this->m_sync_prev[ f ];
					this->m_sync_prev[ f ] = s.value;

					if ( !changed || s.bind.key == 0 )
					{
						continue;
					}

					for ( std::uint32_t i = 1; i < k_group_count; ++i )
					{
						auto& d = this->groups[ i ].*k_bindable[ f ];
						if ( d.bind.key == 0 )
						{
							d.value = s.value;
							d.bind.active = s.bind.active;
						}
					}
				}

				this->m_sync_valid = true;
			}

		private:
			std::array<bool, 22> m_sync_prev{};
			bool m_sync_valid{};

		public:
			// Cor do skeleton do backtrack do trigger (global, nao por arma: o
			// overlay desenha pelo grupo da arma atual publicado pelo legit).
			config::col trigger_backtrack_color{ { 255, 255, 255, 180 }, "legitbot", "trigger backtrack color" };

			// Globais do legit (neverwin "other"): automatic weapons re-aperta o ataque
			// das semi-auto segurando o botao (intervalo em ms, <= 74 = auto pelo
			// cycle time da arma); randomize 0 none / 1 low (+-10%) / 2 high (+-25%)
			// nos tempos e forcas do legit
			xui::setting automatic_weapons{ false, {}, "automatic weapons", "legitbot" };
			config::val<int> automatic_weapons_interval{ 74, "legitbot", "automatic weapons interval" };
			config::val<int> randomize{ 0, "legitbot", "randomize" };

			// Indicador do damage override embaixo da mira (global, nao por arma):
			// so aparece com o override ativo. Desenho em
			// features/misc/impl/damage_indicator.cpp, estado em hud.cpp.
			struct damage_indicator_cfg
			{
				xui::setting enabled{ false, {}, "damage indicator", "damage indicator" };
				config::val<float> pos_x{ -1.0f, "damage indicator", "pos x" };
				config::val<float> pos_y{ -1.0f, "damage indicator", "pos y" };
			} m_damage_indicator{};
		} m_legitbot{};
	};

	// Ajustes por shader material (engrenagem do card no seletor de material do chams).
	// Valem pra toda superficie que usa o shader: chams, editor de materiais, skin.
	// speed/intensity/cores: textura renderizada (sky_shader materials_present);
	// scale/flow/flow angle: UV do material de chams (materials.cpp). Lido do render
	// (Present) e do jogo: mutex + copias.
	struct shader_tune
	{
		float speed{ 1.0f };        // 0..4, escala do tempo do shader
		float scale{ 1.0f };        // 0.25..8, repeticao da textura na malha
		float intensity{ 1.0f };    // 0..3, ganho/exposicao
		float flow{ 0.0f };         // 0..2, rolagem da UV (unidades/s)
		float flow_angle{ 0.0f };   // graus, direcao da rolagem
		float rotation{ 0.0f };     // graus, gira a textura na malha (g_flTexCoordRotation, centro da UV)
		// fill: o draw do modelo troca de pixel shader (sky_shader fill) e o shader cobre o
		// modelo inteiro sem depender da UV — ceu pela direcao da camera, fx em espaco de tela.
		// false = segue a UV da malha (textura do modelo).
		bool fill{ true };
		int fill_mode{ 1 };         // fill: 0 = ceu visto pela camera (gira quando olha em volta), 1 = fixo (preso na tela/arma)
		float offset_x{ 0.0f };     // fill fixo: posicao da imagem (-1..1)
		float offset_y{ 0.0f };
		float edge{ 0.6f };         // contorno (fresnel pela normal reconstruida da profundidade), 0..2
		float detail{ 0.35f };      // sombreado das formas do modelo, 0..1
		std::uint32_t edge_color{ 0xFFFFFFFF }; // RGBA, R no byte baixo
		std::uint32_t light{ 0xFFFFFFFF }; // claro -> esta cor (RGBA, R no byte baixo); branco = original
		std::uint32_t dark{ 0xFFFFFFFF };  // escuro -> esta cor
		bool operator==( const shader_tune& ) const = default;
	};

	struct shader_tune_field : config::custom_field
	{
		static constexpr int k_slots = 128;

		[[nodiscard]] shader_tune get( int slot ) const
		{
			if ( slot < 0 || slot >= k_slots ) return {};
			std::lock_guard lock{ mutex };
			return data[ slot ];
		}

		void set( int slot, const shader_tune& t )
		{
			if ( slot < 0 || slot >= k_slots ) return;
			std::lock_guard lock{ mutex };
			if ( data[ slot ] == t ) return;
			data[ slot ] = t;
			revisions[ slot ] = ++serial;
		}

		// muda quando o ajuste do slot muda (material de chams recria com UV nova)
		[[nodiscard]] std::uint32_t revision( int slot ) const
		{
			if ( slot < 0 || slot >= k_slots ) return 0;
			std::lock_guard lock{ mutex };
			return revisions[ slot ];
		}

		nlohmann::json serialize( ) const override
		{
			std::lock_guard lock{ mutex };
			auto j = nlohmann::json::object( );
			for ( int i = 0; i < k_slots; ++i )
			{
				const auto& t = data[ i ];
				if ( t == shader_tune{} ) continue;
				j[ std::to_string( i ) ] = { { "sp", t.speed }, { "sc", t.scale }, { "in", t.intensity }, { "fl", t.flow }, { "fa", t.flow_angle },
					{ "ro", t.rotation }, { "fi", t.fill }, { "fm", t.fill_mode }, { "ox", t.offset_x }, { "oy", t.offset_y },
					{ "ed", t.edge }, { "dt", t.detail }, { "ec", t.edge_color }, { "li", t.light }, { "dk", t.dark } };
			}
			return j;
		}

		// Sem throw (DLL manual-mapped): checa o tipo antes de cada get.
		void deserialize( const nlohmann::json& j ) override
		{
			std::lock_guard lock{ mutex };
			for ( int i = 0; i < k_slots; ++i )
			{
				data[ i ] = {};
				revisions[ i ] = ++serial;
			}
			if ( !j.is_object( ) ) return;
			for ( auto it = j.begin( ); it != j.end( ); ++it )
			{
				const auto& v = it.value( );
				if ( !v.is_object( ) || it.key( ).empty( ) || it.key( ).size( ) > 3 ) continue;
				const auto slot = std::atoi( it.key( ).c_str( ) );
				if ( slot < 0 || slot >= k_slots ) continue;
				auto& t = data[ slot ];
				const auto num = [ & ]( const char* k, float& out, float lo, float hi )
				{
					if ( const auto f = v.find( k ); f != v.end( ) && f->is_number( ) ) out = std::clamp( f->get<float>( ), lo, hi );
				};
				num( "sp", t.speed, 0.0f, 4.0f );
				num( "sc", t.scale, 0.25f, 8.0f );
				num( "in", t.intensity, 0.0f, 3.0f );
				num( "fl", t.flow, 0.0f, 2.0f );
				num( "fa", t.flow_angle, -360.0f, 360.0f );
				num( "ro", t.rotation, -180.0f, 180.0f );
				if ( const auto f = v.find( "fi" ); f != v.end( ) && f->is_boolean( ) ) t.fill = f->get<bool>( );
				if ( const auto f = v.find( "fm" ); f != v.end( ) && f->is_number_integer( ) ) t.fill_mode = std::clamp( f->get<int>( ), 0, 1 );
				num( "ox", t.offset_x, -1.0f, 1.0f );
				num( "oy", t.offset_y, -1.0f, 1.0f );
				num( "ed", t.edge, 0.0f, 2.0f );
				num( "dt", t.detail, 0.0f, 1.0f );
				if ( const auto f = v.find( "ec" ); f != v.end( ) && f->is_number_unsigned( ) ) t.edge_color = f->get<std::uint32_t>( );
				if ( const auto f = v.find( "li" ); f != v.end( ) && f->is_number_unsigned( ) ) t.light = f->get<std::uint32_t>( );
				if ( const auto f = v.find( "dk" ); f != v.end( ) && f->is_number_unsigned( ) ) t.dark = f->get<std::uint32_t>( );
			}
		}

	private:
		mutable std::mutex mutex{};
		shader_tune data[ k_slots ]{};
		std::uint32_t revisions[ k_slots ]{};
		std::uint32_t serial{};
	};

	struct shader_tunes
	{
		shader_tune_field tunes{};

		shader_tunes( )
		{
			config::detail::register_field( { .key = config::detail::make_key( "shader materials", "tunes" ), .type = config::field_type::custom, .ptr = &tunes, .count = 1 } );
		}
	};

	struct esp
	{
		// int32 (era uint8 ate 10-11): os shader materials precisam de ids acima de 255.
		// config::enm grava como int; config antiga (numero no JSON) le igual.
		enum class cham_ids : std::int32_t
		{
			liquid, metallic, matte, flat, bloom, outlines, glow, electric, distortion, hologram, pearl,
			liquid_ignorez, matte_ignorez, flat_ignorez, bloom_ignorez, outlines_ignorez, glow_ignorez, distortion_ignorez, hologram_ignorez,
			// amphs port (2026-08-05) — appended at the end so saved configs keep their ids.
			shaded, iridescent, latex, fresnel_glow, glass, chrome, crystal, flow, dark_matter, data, purple_glow, metallic2,
			shaded_ignorez, iridescent_ignorez, latex_ignorez, fresnel_glow_ignorez, glass_ignorez, chrome_ignorez, crystal_ignorez, flow_ignorez, dark_matter_ignorez, data_ignorez, purple_glow_ignorez, metallic2_ignorez,
			// weed (2026-08-30) — textura custom compilada via Workshop Tools.
			weed, weed_ignorez,
			rose_warp, rose_warp_ignorez, // appended: preserve existing config IDs
			prism_vortex, prism_vortex_ignorez,
			wireframe, wireframe_ignorez, // appended: never renumber saved materials
			ghost, ghost_ignorez, // 10-16
			ghost_hp, ghost_hp_ignorez, // 10-16: corte do modelo pela vida (sky_shader ghost PS)
			count
		};

		// Presets de material locais (%APPDATA%\amphs.club\materials\*.kv3, ver
		// systems/material_presets.hpp). Faixa de ids FORA do enum para nao
		// renumerar nada salvo: 128..191 = visivel do slot N, 192..255 = gemeo
		// ignorez. O slot e fixo por NOME do preset (slots.txt), entao a config
		// guarda o slot e sobrevive a reordenacao/adicao de presets.
		static constexpr std::uint8_t k_custom_cham_base = 128;
		static constexpr std::uint8_t k_custom_cham_slots = 64;

		[[nodiscard]] static constexpr bool is_custom_cham( cham_ids id )
		{
			const auto v = static_cast< std::int32_t >( id );
			return v >= k_custom_cham_base && v < k_custom_cham_base + 2 * k_custom_cham_slots;
		}

		[[nodiscard]] static constexpr std::uint8_t custom_cham_slot( cham_ids id )
		{
			return static_cast< std::uint8_t >( ( static_cast< std::int32_t >( id ) - k_custom_cham_base ) % k_custom_cham_slots );
		}

		[[nodiscard]] static constexpr bool is_custom_cham_occluded( cham_ids id )
		{
			return static_cast< std::int32_t >( id ) >= k_custom_cham_base + k_custom_cham_slots;
		}

		// Shader materials direto no chams (10-11): os ceus/materiais fx do shader sky
		// (shader_materials_table.hpp, indice estavel do gerador) como material de chams.
		// 256..383 = visivel do shader N, 384..511 = gemeo ignorez (128 slots desde 10-12; era 64 e
		// o gemeo comecava em 320 — o menu so grava o visivel, entao nenhuma config guardava 320+).
		// Ajustes por shader (speed/scale/...) em settings::g_shader_tunes.
		static constexpr std::int32_t k_shader_cham_base = 256;
		static constexpr std::int32_t k_shader_cham_slots = 128;

		[[nodiscard]] static constexpr bool is_shader_cham( cham_ids id )
		{
			const auto v = static_cast< std::int32_t >( id );
			return v >= k_shader_cham_base && v < k_shader_cham_base + 2 * k_shader_cham_slots;
		}

		[[nodiscard]] static constexpr int shader_cham_slot( cham_ids id )
		{
			return ( static_cast< std::int32_t >( id ) - k_shader_cham_base ) % k_shader_cham_slots;
		}

		[[nodiscard]] static constexpr bool is_shader_cham_occluded( cham_ids id )
		{
			return static_cast< std::int32_t >( id ) >= k_shader_cham_base + k_shader_cham_slots;
		}

		[[nodiscard]] static constexpr cham_ids make_shader_cham( int slot, bool occluded = false )
		{
			return static_cast< cham_ids >( k_shader_cham_base + ( slot % k_shader_cham_slots ) + ( occluded ? k_shader_cham_slots : 0 ) );
		}

		[[nodiscard]] static constexpr cham_ids make_custom_cham( std::uint8_t slot, bool occluded = false )
		{
			return static_cast< cham_ids >( k_custom_cham_base + ( slot % k_custom_cham_slots ) + ( occluded ? k_custom_cham_slots : 0 ) );
		}

		// The menu only exposes the base (z-tested) materials; occluded layers resolve
		// to the ignorez twin at apply time. Ignorez ids only survive in old configs.
		static constexpr cham_ids to_visible_cham( cham_ids id )
		{
			if ( is_shader_cham( id ) )
			{
				return make_shader_cham( shader_cham_slot( id ), false );
			}
			if ( is_custom_cham( id ) )
			{
				return make_custom_cham( custom_cham_slot( id ), false );
			}

			switch ( id )
			{
			case cham_ids::liquid_ignorez: return cham_ids::liquid;
			case cham_ids::matte_ignorez: return cham_ids::matte;
			case cham_ids::flat_ignorez: return cham_ids::flat;
			case cham_ids::bloom_ignorez: return cham_ids::bloom;
			case cham_ids::outlines_ignorez: return cham_ids::outlines;
			case cham_ids::glow_ignorez: return cham_ids::glow;
			case cham_ids::distortion_ignorez: return cham_ids::distortion;
			case cham_ids::hologram_ignorez: return cham_ids::hologram;
			case cham_ids::shaded_ignorez: return cham_ids::shaded;
			case cham_ids::iridescent_ignorez: return cham_ids::iridescent;
			case cham_ids::latex_ignorez: return cham_ids::latex;
			case cham_ids::fresnel_glow_ignorez: return cham_ids::fresnel_glow;
			case cham_ids::glass_ignorez: return cham_ids::glass;
			case cham_ids::chrome_ignorez: return cham_ids::chrome;
			case cham_ids::crystal_ignorez: return cham_ids::crystal;
			case cham_ids::flow_ignorez: return cham_ids::flow;
			case cham_ids::dark_matter_ignorez: return cham_ids::dark_matter;
			case cham_ids::data_ignorez: return cham_ids::data;
			case cham_ids::purple_glow_ignorez: return cham_ids::purple_glow;
			case cham_ids::metallic2_ignorez: return cham_ids::metallic2;
			case cham_ids::weed_ignorez: return cham_ids::weed;
			case cham_ids::rose_warp_ignorez: return cham_ids::rose_warp;
			case cham_ids::prism_vortex_ignorez: return cham_ids::prism_vortex;
			case cham_ids::wireframe_ignorez: return cham_ids::wireframe;
			case cham_ids::ghost_ignorez: return cham_ids::ghost;
			case cham_ids::ghost_hp_ignorez: return cham_ids::ghost_hp;
			default: return id;
			}
		}

		static constexpr cham_ids to_occluded_cham( cham_ids id )
		{
			if ( is_shader_cham( id ) )
			{
				return make_shader_cham( shader_cham_slot( id ), true );
			}
			if ( is_custom_cham( id ) )
			{
				return make_custom_cham( custom_cham_slot( id ), true );
			}

			switch ( to_visible_cham( id ) )
			{
			case cham_ids::liquid: return cham_ids::liquid_ignorez;
			case cham_ids::matte: return cham_ids::matte_ignorez;
			case cham_ids::flat: return cham_ids::flat_ignorez;
			case cham_ids::bloom: return cham_ids::bloom_ignorez;
			case cham_ids::outlines: return cham_ids::outlines_ignorez;
			case cham_ids::glow: return cham_ids::glow_ignorez;
			case cham_ids::distortion: return cham_ids::distortion_ignorez;
			case cham_ids::hologram: return cham_ids::hologram_ignorez;
			case cham_ids::shaded: return cham_ids::shaded_ignorez;
			case cham_ids::iridescent: return cham_ids::iridescent_ignorez;
			case cham_ids::latex: return cham_ids::latex_ignorez;
			case cham_ids::fresnel_glow: return cham_ids::fresnel_glow_ignorez;
			case cham_ids::glass: return cham_ids::glass_ignorez;
			case cham_ids::chrome: return cham_ids::chrome_ignorez;
			case cham_ids::crystal: return cham_ids::crystal_ignorez;
			case cham_ids::flow: return cham_ids::flow_ignorez;
			case cham_ids::dark_matter: return cham_ids::dark_matter_ignorez;
			case cham_ids::data: return cham_ids::data_ignorez;
			case cham_ids::purple_glow: return cham_ids::purple_glow_ignorez;
			case cham_ids::metallic2: return cham_ids::metallic2_ignorez;
			case cham_ids::weed: return cham_ids::weed_ignorez;
			case cham_ids::rose_warp: return cham_ids::rose_warp_ignorez;
			case cham_ids::prism_vortex: return cham_ids::prism_vortex_ignorez;
			case cham_ids::wireframe: return cham_ids::wireframe_ignorez;
			case cham_ids::ghost: return cham_ids::ghost_ignorez;
			case cham_ids::ghost_hp: return cham_ids::ghost_hp_ignorez;
			// metallic/electric/pearl have no ignorez twin
			default: return cham_ids::flat_ignorez;
			}
		}

		struct chams_layer
		{
			// Sem nome/categoria por default: quem aparece no menu registra via init()
			// ou inline. Um nome default aqui faria TODAS as layers nao inicializadas
			// dividirem a mesma chave de config e se atropelarem no save.
			xui::setting enabled{};
			config::col color{ { 255, 255, 255, 255 } };
			config::enm<cham_ids> material{ cham_ids::flat };

			void init( std::string_view cat, std::string_view layer_name )
			{
				const auto s = std::string( cat );
				this->enabled.name = std::string( layer_name );
				this->enabled.category = s;
				this->color.reg( s, std::string( layer_name ) + " color" );
				this->material.reg( s, std::string( layer_name ) + " material" );
			}
		};

		struct chams_config
		{
			// legado: o master toggle saiu do menu; fica aqui so pra configs antigas
			// nao falharem no load. O gate real e any(). Sem nome default pelo mesmo
			// motivo da chams_layer (aliasing de chave).
			xui::setting enabled{};
			chams_layer primary{};
			chams_layer secondary{};
			chams_layer overlay{};

			[[nodiscard]] bool any( ) const
			{
				return this->primary.enabled.value || this->secondary.enabled.value || this->overlay.enabled.value;
			}
		};

		struct glow_target
		{
			xui::setting enabled{ false, {}, "glow", "glow" };
			config::col color{ { 255, 255, 255, 75 } };

			void init( std::string_view cat, std::string_view color_name = "color" )
			{
				this->color.reg( cat, color_name );
			}
		};

		struct player
		{
			struct overlay
			{
				xui::setting enabled{ false, {}, "esp overlay", "esp" };

				// Lado da caixa onde um elemento do ESP mora (arrastavel no preview
				// do menu). Mesma ordem dos position_type das barras: left/top/bottom
				// e right no fim, pra config antiga continuar lendo igual.
				enum class side_type : std::uint8_t { left, top, bottom, right };

				struct box
				{
					enum class style_type : std::uint8_t { full, cornered };

					xui::setting enabled{};
					config::enm<style_type> style{ style_type::cornered };
					xui::setting fill{};
					xui::setting outline{};
					config::val<float> corner_length{ 10.0f };

					config::col visible_color{ { 255, 255, 255, 255 } };
					config::col occluded_color{ { 255, 255, 255, 255 } };

					box( ) = default;

					explicit box( const std::string& prefix )
						: enabled{ false, {}, "bounding box", prefix + " box" }
						, fill{ false, {}, "fill", prefix + " box" }
						, outline{ false, {}, "outline", prefix + " box" }
					{
						const auto cat = prefix + " box";
						this->style.reg( cat, "style" );
						this->corner_length.reg( cat, "corner length" );
						this->visible_color.reg( cat, "visible color" );
						this->occluded_color.reg( cat, "occluded color" );
					}
				};

				struct skeleton
				{
					enum class mode : std::uint8_t { normal, backtrack };

					xui::setting enabled{};
					config::enm<mode> type{ mode::backtrack };
					config::val<float> thickness{ 1.5f };

					config::col visible_color{ { 255, 255, 255, 255 } };
					config::col occluded_color{ { 255, 255, 255, 255 } };

					skeleton( ) = default;

					explicit skeleton( const std::string& prefix )
						: enabled{ false, {}, "skeleton", prefix + " skeleton" }
					{
						const auto cat = prefix + " skeleton";
						this->type.reg( cat, "mode" );
						this->thickness.reg( cat, "thickness" );
						this->visible_color.reg( cat, "visible color" );
						this->occluded_color.reg( cat, "occluded color" );
					}
				};

				struct health_bar
				{
					enum class position_type : std::uint8_t { left, top, bottom, right };

					xui::setting enabled{};
					config::enm<position_type> position{ position_type::left };
					xui::setting outline_setting{};
					xui::setting gradient{};
					xui::setting show_value{};
					xui::setting glow{};

					config::col full_color{ { 255, 255, 255, 255 } };
					config::col low_color{ { 255, 255, 255, 255 } };
					config::col background_color{ { 0, 0, 0, 255 } };
					config::col outline_color{ { 0, 0, 0, 255 } };
					config::col text_color{ { 255, 255, 255, 255 } };
					config::col glow_color{ { 255, 255, 255, 255 } };
					config::val<float> glow_strength{ 0.55f };

					health_bar( ) = default;

					explicit health_bar( const std::string& prefix )
						: enabled{ false, {}, "health bar", prefix + " health" }
						, outline_setting{ false, {}, "outline", prefix + " health" }
						, gradient{ false, {}, "gradient", prefix + " health" }
						, show_value{ false, {}, "show value", prefix + " health" }
						, glow{ false, {}, "glow", prefix + " health" }
					{
						const auto cat = prefix + " health";
						this->position.reg( cat, "position" );
						this->full_color.reg( cat, "full color" );
						this->low_color.reg( cat, "low color" );
						this->background_color.reg( cat, "background" );
						this->outline_color.reg( cat, "outline color" );
						this->text_color.reg( cat, "text color" );
						this->glow_color.reg( cat, "glow color" );
						this->glow_strength.reg( cat, "glow strength" );
					}
				};

				struct ammo_bar
				{
					enum class position_type : std::uint8_t { left, top, bottom, right };

					xui::setting enabled{};
					config::enm<position_type> position{ position_type::bottom };
					xui::setting outline_setting{};
					xui::setting gradient{};
					xui::setting show_value{};
					xui::setting glow{};

					config::col full_color{ { 255, 255, 255, 255 } };
					config::col low_color{ { 255, 255, 255, 255 } };
					config::col background_color{ { 0, 0, 0, 255 } };
					config::col outline_color{ { 0, 0, 0, 255 } };
					config::col text_color{ { 255, 255, 255, 255 } };
					config::col glow_color{ { 255, 255, 255, 255 } };
					config::val<float> glow_strength{ 0.55f };

					ammo_bar( ) = default;

					explicit ammo_bar( const std::string& prefix )
						: enabled{ false, {}, "ammo bar", prefix + " ammo" }
						, outline_setting{ false, {}, "outline", prefix + " ammo" }
						, gradient{ false, {}, "gradient", prefix + " ammo" }
						, show_value{ false, {}, "show value", prefix + " ammo" }
						, glow{ false, {}, "glow", prefix + " ammo" }
					{
						const auto cat = prefix + " ammo";
						this->position.reg( cat, "position" );
						this->full_color.reg( cat, "full color" );
						this->low_color.reg( cat, "low color" );
						this->background_color.reg( cat, "background" );
						this->outline_color.reg( cat, "outline color" );
						this->text_color.reg( cat, "text color" );
						this->glow_color.reg( cat, "glow color" );
						this->glow_strength.reg( cat, "glow strength" );
					}
				};

				// Quanto falta pra arma ativa poder atirar (deploy/reload/ferrolho).
				// Some com fade quando pronta. Ver features/esp/readiness_bar.hpp.
				struct readiness_bar
				{
					enum class position_type : std::uint8_t { left, top, bottom, right };

					xui::setting enabled{};
					config::enm<position_type> position{ position_type::bottom };
					xui::setting outline_setting{};

					config::col color{ { 236, 200, 128, 255 } };
					config::col background_color{ { 0, 0, 0, 170 } };
					config::col outline_color{ { 0, 0, 0, 255 } };

					readiness_bar( ) = default;

					explicit readiness_bar( const std::string& prefix )
						: enabled{ false, {}, "readiness bar", prefix + " readiness" }
						, outline_setting{ false, {}, "outline", prefix + " readiness" }
					{
						const auto cat = prefix + " readiness";
						this->position.reg( cat, "position" );
						this->color.reg( cat, "color" );
						this->background_color.reg( cat, "background" );
						this->outline_color.reg( cat, "outline color" );
					}
				};

				// Tags de item embaixo da arma: bomb / kit / zeus / granadas.
				// kit = o MESMO dado da info flag "kit" (m_bHasDefuser), so outra forma
				// de mostrar. Ver features/esp/item_tags.hpp.
				struct item_tags
				{
					enum tag : std::uint8_t
					{
						// Novas tags SEMPRE no fim: a config salva o array por indice.
						bomb = 0, kit, taser, grenades, count
					};

					enum class display_type : std::uint8_t { icon, text, icon_and_text };

					xui::setting enabled{};
					config::bools<count> tags{ { true, true, true, false } };
					config::enm<display_type> display{ display_type::icon_and_text };
					config::enm<side_type> side{ side_type::bottom };

					config::col bomb_color{ { 255, 112, 92, 255 } };
					config::col kit_color{ { 130, 200, 255, 255 } };
					config::col taser_color{ { 240, 220, 110, 255 } };
					config::col grenade_color{ { 225, 225, 225, 255 } };

					item_tags( ) = default;

					explicit item_tags( const std::string& prefix ) : enabled{ false, {}, "item tags", prefix + " item tags" }
					{
						const auto cat = prefix + " item tags";
						this->tags.reg( cat, "tags" );
						this->display.reg( cat, "display" );
						this->side.reg( cat, "side" );
						this->bomb_color.reg( cat, "bomb color" );
						this->kit_color.reg( cat, "kit color" );
						this->taser_color.reg( cat, "taser color" );
						this->grenade_color.reg( cat, "grenade color" );
					}

					// apply_blank_profile zera bools: nenhum marcado = bomb + kit + zeus.
					[[nodiscard]] bool has( tag t ) const
					{
						for ( std::uint32_t i = 0; i < count; ++i )
							if ( this->tags[ i ] )
								return this->tags[ t ];
						return t != grenades;
					}
				};

				struct info_flags
				{
					enum flag : std::uint8_t
					{
						// Novas flags SEMPRE no fim: a config salva o array por indice.
						money = 0, armor, kit, scoped, defusing, flashed, ping, distance, reloading, spotted, hostage, count
					};

					xui::setting enabled{};
					config::bools<count> flags{ { false, false, false, true, true, true, true, false, false, false, false } };
					config::enm<side_type> side{ side_type::right };

					config::col money_color{ { 160, 210, 140, 255 } };
					config::col armor_color{ { 255, 255, 255, 255 } };
					config::col kit_color{ { 255, 255, 255, 255 } };
					config::col scoped_color{ { 255, 255, 255, 255 } };
					config::col defusing_color{ { 255, 255, 255, 255 } };
					config::col flashed_color{ { 255, 255, 255, 255 } };
					config::col distance_color{ { 255, 255, 255, 255 } };
					config::col reloading_color{ { 240, 196, 120, 255 } };
					config::col spotted_color{ { 130, 200, 255, 255 } };
					config::col hostage_color{ { 190, 240, 160, 255 } };

					info_flags( ) = default;

					explicit info_flags( const std::string& prefix ) : enabled{ false, {}, "info flags", prefix + " flags" }
					{
						const auto cat = prefix + " flags";
						this->flags.reg( cat, "flags" );
						this->side.reg( cat, "side" );
						this->money_color.reg( cat, "money color" );
						this->armor_color.reg( cat, "armor color" );
						this->kit_color.reg( cat, "kit color" );
						this->scoped_color.reg( cat, "scoped color" );
						this->defusing_color.reg( cat, "defusing color" );
						this->flashed_color.reg( cat, "flashed color" );
						this->distance_color.reg( cat, "distance color" );
						this->reloading_color.reg( cat, "reloading color" );
						this->spotted_color.reg( cat, "spotted color" );
						this->hostage_color.reg( cat, "hostage color" );
					}

					[[nodiscard]] bool has( flag f ) const { return this->flags[ f ]; }
				};

				struct name
				{
					xui::setting enabled{};
					config::col color{ { 255, 255, 255, 225 } };
					// nome + avatar + aviso de cheater andam juntos
					config::enm<side_type> side{ side_type::top };

					name( ) = default;

					explicit name( const std::string& prefix ) : enabled{ false, {}, "name", prefix + " name" }
					{
						this->color.reg( prefix + " name", "color" );
						this->side.reg( prefix + " name", "side" );
					}
				};

				struct weapon
				{
					enum class display_type : std::uint8_t { text, icon, text_and_icon };

					xui::setting enabled{};
					config::enm<display_type> display{ display_type::text_and_icon };
					config::enm<side_type> side{ side_type::bottom };

					config::col text_color{ { 255, 255, 255, 225 } };
					config::col icon_color{ { 255, 255, 255, 225 } };

					weapon( ) = default;

					explicit weapon( const std::string& prefix ) : enabled{ false, {}, "weapon", prefix + " weapon" }
					{
						const auto cat = prefix + " weapon";
						this->display.reg( cat, "display" );
						this->side.reg( cat, "side" );
						this->text_color.reg( cat, "text color" );
						this->icon_color.reg( cat, "icon color" );
					}
				};

				struct oof_arrow
				{
					xui::setting enabled{};
					xui::setting glow{};
					config::val<float> width{ 20.0f };
					config::val<float> height{ 15.0f };
					config::val<float> radius_x{ 200.0f };
					config::val<float> radius_y{ 200.0f };
					config::val<float> glow_strength{ 1.0f };

					config::col visible_color{ { 255, 255, 255, 255 } };
					config::col occluded_color{ { 255, 255, 255, 255 } };

					// Redesenho 10-16 (features/esp/oof_shapes.hpp). Tudo que nasce
					// ligado e float/int (apply_blank_profile zera xui::setting).
					// style = oof_shapes::pointer_style (0 classic aposentado = dart); color_mode 0 visibilidade, 1 vida.
					config::val<int> style{ 1 };
					config::val<int> color_mode{ 0 };
					config::val<float> thickness{ 3.0f };
					config::val<float> outline{ 1.0f };
					config::col outline_color{ { 0, 0, 0, 170 } };
					// 0..1: perto = maior / longe = mais apagado
					config::val<float> distance_scale{ 0.0f };
					config::val<float> distance_fade{ 0.0f };
					config::val<float> fade_distance{ 40.0f };
					xui::setting pulse{};
					xui::setting snap{};
					xui::setting info_name{};
					xui::setting info_distance{};
					xui::setting info_health{};
					config::col info_color{ { 235, 236, 242, 235 } };

					oof_arrow( ) = default;

					explicit oof_arrow( const std::string& prefix ) : enabled{ false, {}, "oof arrow", prefix + " oof" }, glow{ false, {}, "glow", prefix + " oof" }
						, pulse{ false, {}, "pulse when visible", prefix + " oof" }, snap{ false, {}, "instant direction", prefix + " oof" }
						, info_name{ false, {}, "show name", prefix + " oof" }, info_distance{ false, {}, "show distance", prefix + " oof" }
						, info_health{ false, {}, "show health", prefix + " oof" }
					{
						const auto cat = prefix + " oof";
						this->width.reg( cat, "width" );
						this->height.reg( cat, "height" );
						this->radius_x.reg( cat, "radius x" );
						this->radius_y.reg( cat, "radius y" );
						this->glow_strength.reg( cat, "glow strength" );
						this->visible_color.reg( cat, "visible color" );
						this->occluded_color.reg( cat, "occluded color" );
						this->style.reg( cat, "style" );
						this->color_mode.reg( cat, "color mode" );
						this->thickness.reg( cat, "thickness" );
						this->outline.reg( cat, "outline" );
						this->outline_color.reg( cat, "outline color" );
						this->distance_scale.reg( cat, "distance scale" );
						this->distance_fade.reg( cat, "distance fade" );
						this->fade_distance.reg( cat, "fade distance" );
						this->info_color.reg( cat, "info color" );
					}
				};

				box m_box{};
				skeleton m_skeleton{};
				health_bar m_health_bar{};
				ammo_bar m_ammo_bar{};
				readiness_bar m_readiness_bar{};
				item_tags m_item_tags{};
				info_flags m_info_flags{};
				name m_name{};
                xui::setting m_cheater_warning{};
                config::col m_cheater_warning_color{{238,113,100,255}};
				xui::setting m_avatar{};
				weapon m_weapon{};
				oof_arrow m_oof_arrow{};

				[[nodiscard]] bool any( ) const
				{
					return this->m_box.enabled.value || this->m_skeleton.enabled.value
						|| this->m_health_bar.enabled.value || this->m_ammo_bar.enabled.value
						|| this->m_info_flags.enabled.value || this->m_name.enabled.value || this->m_avatar.value || this->m_cheater_warning.value
						|| this->m_weapon.enabled.value || this->m_oof_arrow.enabled.value
						|| this->m_readiness_bar.enabled.value || this->m_item_tags.enabled.value;
				}

				overlay( ) = default;

				explicit overlay( const char* prefix, bool enabled_default = true )
					: overlay{ std::string{ prefix }, enabled_default }
				{
				}

				explicit overlay( const std::string& prefix, bool enabled_default = true )
					: enabled{ enabled_default, {}, "esp overlay", prefix }
					, m_box{ prefix }
					, m_skeleton{ prefix }
					, m_health_bar{ prefix }
					, m_ammo_bar{ prefix }
					, m_readiness_bar{ prefix }
					, m_item_tags{ prefix }
					, m_info_flags{ prefix }
					, m_name{ prefix }
                    , m_cheater_warning{ false, {}, "cheater warning", prefix }
					, m_avatar{ false, {}, "avatar", prefix }
					, m_weapon{ prefix }
					, m_oof_arrow{ prefix }
				{
                    m_cheater_warning_color.reg(prefix,"cheater warning color");
				}
			};

			std::array<overlay, 2> m_overlay{ { overlay{ "esp enemy" }, overlay{ "esp team", false } } };

			struct sound_esp
			{
				xui::setting enabled{ false, {}, "enabled", "esp enemy sound" };
				xui::setting trail{ false, {}, "trail", "esp enemy sound" };
				xui::setting glow{ true, {}, "glow", "esp enemy sound" };
				config::col color{ { 130, 153, 230, 220 } };
				config::val<float> radius{ 24.0f };
				// Estilo de TODO evento do sound esp (passo/pulo/aterrissagem):
				// 0 classic (anel fino de sempre; zero = config antiga igual),
				// 1.. = animacoes do ex "jump / land effects" (ground_fx.hpp).
				enum style_id : int { classic, shockwave, double_ring, dust, sparks, k_style_count };
				config::val<int> style{ 0, "esp enemy sound", "style" };
				// vida de cada marca em s (1.25 = sound_detail::lifetime de antes)
				config::val<float> duration{ 1.25f, "esp enemy sound", "duration" };
				// pulo/aterrissagem dos inimigos viram eventos do sound esp
				// (aterrissagem cresce com a velocidade de queda). zero = off.
				xui::setting jump_land{ false, {}, "jump / land", "esp enemy sound" };
				xui::setting speed_color{ false, {}, "color by speed", "esp enemy sound" };
				sound_esp()
				{
					color.reg( "esp enemy sound", "color" );
					radius.reg( "esp enemy sound", "radius" );
				}
			} m_sound{};

			struct footprints
			{
				xui::setting enabled{ false, {}, "footprints", "esp enemy footprints" };
				xui::setting glow{ true, {}, "glow", "esp enemy footprints" };
				config::col color{ { 255, 120, 120, 200 } };
				config::val<float> lifetime{ 20.0f };
				config::val<float> spacing{ 30.0f };
				config::val<float> size{ 12.0f };
				footprints()
				{
					color.reg( "esp enemy footprints", "color" );
					lifetime.reg( "esp enemy footprints", "lifetime" );
					spacing.reg( "esp enemy footprints", "spacing" );
					size.reg( "esp enemy footprints", "size" );
				}
			} m_footprints{};

			struct chams
			{
				chams_config enemy
				{
					.enabled = { false, {}, "chams", "chams enemy" },
					.primary = {.enabled = { false, {}, "primary layer", "chams enemy" }, .color = { { 255, 255, 255, 150 }, "chams enemy", "primary color" }, .material = { cham_ids::flat, "chams enemy", "primary material" } },
					.secondary = {.enabled = { false, {}, "secondary layer", "chams enemy" }, .color = { { 255, 255, 255, 118 }, "chams enemy", "secondary color" }, .material = { cham_ids::flat, "chams enemy", "secondary material" } }
				};
				chams_config enemy_ragdoll{ .enabled = { false, {}, "ragdoll chams", "chams enemy ragdoll" } };
				// Render through walls: limpa o bit de PVS cull (scene_object+0x78 bit3)
				// proativamente nos pawns, entao o chams aparece no mapa todo mesmo
				// quando o motor cortaria o pawn por oclusao/PVS.
				xui::setting enemy_through_walls{ false, {}, "render through walls", "chams enemy" };
				xui::setting team_through_walls{ false, {}, "render through walls", "chams team" };
				chams_config team{ .enabled = { false, {}, "chams", "chams team" } };
				chams_config team_ragdoll{ .enabled = { false, {}, "ragdoll chams", "chams team ragdoll" } };
				chams_config local
				{
					.enabled = { false, {}, "chams", "chams local" },
					.overlay = {.enabled = { false, {}, "overlay layer", "chams local" }, .color = { { 255, 255, 255, 175 }, "chams local", "overlay color" }, .material = { cham_ids::outlines, "chams local", "overlay material" } }
				};
				chams_config local_ragdoll{ .enabled = { false, {}, "ragdoll chams", "chams local ragdoll" } };

				chams_config backtrack
				{
					.enabled = { false, {}, "backtrack chams", "chams backtrack" },
					.primary = {.enabled = { false, {}, "primary layer", "chams backtrack" }, .color = { { 255, 255, 255, 25 }, "chams backtrack", "primary color" }, .material = { cham_ids::flat, "chams backtrack", "primary material" } },
					.secondary = {.enabled = { false, {}, "secondary layer", "chams backtrack" }, .color = { { 255, 255, 255, 255 }, "chams backtrack", "secondary color" }, .material = { cham_ids::outlines, "chams backtrack", "secondary material" } }
				};

				xui::setting backtrack_trail {false, {}, "trail", "chams backtrack"};
				config::val<int> backtrack_trail_count {6, "chams backtrack", "trail poses"};
				xui::setting backtrack_trail_fade {true, {}, "trail fade", "chams backtrack"};

				chams_config onshot
				{
					.enabled = { false, {}, "onshot chams",    "chams onshot" },
					.primary = {.enabled = { false,  {}, "primary layer",   "chams onshot" }, .color = { { 255, 100, 100, 200 }, "chams onshot", "primary color" }, .material = { cham_ids::flat, "chams onshot", "primary material" } },
					.secondary = {.enabled = { false, {}, "secondary layer", "chams onshot" }, .color = { { 255, 100, 100, 100 }, "chams onshot", "secondary color" }, .material = { cham_ids::flat, "chams onshot", "secondary material" } },
					.overlay = {.enabled = { false, {}, "overlay layer",   "chams onshot" }, .color = { { 255, 100, 100, 255 }, "chams onshot", "overlay color" }, .material = { cham_ids::outlines, "chams onshot", "overlay material" } },
				};
				config::val<float> onshot_fade_time {0.8f, "chams onshot", "fade time"};

				// Dissolve on death (2026-10-01): o ragdoll "desintegra" (ruido
				// alpha-testado + borda emissiva, ver player.chams.cpp) em vez de ficar
				// no chao. Liga/cor da borda por alvo, como o ragdoll glow; duracao,
				// largura da borda, escala do ruido e "esconder depois" sao globais
				// (como o ragdoll anti-gravity) e aparecem no popup de cada subaba.
				// Designated-init como as chams_config acima: constroi o setting no
				// lugar, sem temporario (o ctor registra `this` no registry de binds).
				struct dissolve_target
				{
					xui::setting enabled{};
					config::col color{ { 255, 140, 40, 255 } };
				};
				dissolve_target enemy_dissolve{ .enabled = { false, {}, "dissolve", "chams enemy ragdoll" }, .color = { { 255, 120, 40, 255 }, "chams enemy ragdoll", "dissolve color" } };
				dissolve_target team_dissolve{ .enabled = { false, {}, "dissolve", "chams team ragdoll" }, .color = { { 80, 170, 255, 255 }, "chams team ragdoll", "dissolve color" } };
				dissolve_target local_dissolve{ .enabled = { false, {}, "dissolve", "chams local ragdoll" }, .color = { { 255, 255, 255, 255 }, "chams local ragdoll", "dissolve color" } };
				config::val<float> dissolve_duration{ 2.0f, "chams dissolve", "duration" };     // 0.5..5 s
				config::val<float> dissolve_edge{ 0.08f, "chams dissolve", "edge width" };      // fracao do threshold
				config::val<float> dissolve_scale{ 2.0f, "chams dissolve", "noise scale" };     // g_vTexCoordScale
				xui::setting dissolve_hide{ true, {}, "hide after dissolve", "chams dissolve" };

				// Layers sem nome/categoria ficam FORA do registry (config::initialize
				// pula setting sem categoria) e nao salvam no cloud config. Tudo que o
				// menu expoe precisa passar por init() aqui.
				chams( )
				{
					this->enemy.overlay.init( "chams enemy", "overlay layer" );

					this->team.primary.init( "chams team", "primary layer" );
					this->team.secondary.init( "chams team", "secondary layer" );
					this->team.overlay.init( "chams team", "overlay layer" );

					this->local.primary.init( "chams local", "primary layer" );
					this->local.secondary.init( "chams local", "secondary layer" );

					this->enemy_ragdoll.primary.init( "chams enemy ragdoll", "primary layer" );
					this->enemy_ragdoll.secondary.init( "chams enemy ragdoll", "secondary layer" );

					this->team_ragdoll.primary.init( "chams team ragdoll", "primary layer" );
					this->team_ragdoll.secondary.init( "chams team ragdoll", "secondary layer" );

					this->local_ragdoll.primary.init( "chams local ragdoll", "primary layer" );
					this->local_ragdoll.secondary.init( "chams local ragdoll", "secondary layer" );
				}
			} m_chams{};

			// Custom .vmdl nos pawns dos OUTROS players (inimigo/aliado). O local
			// segue no player_model do changer (aba skins). Ctor com categoria em
			// vez de designated-init: setting/str registram `this` no registry, e
			// um temporario copiado deixaria ponteiro pendurado la.
			struct model_override
			{
				xui::setting enabled;
				config::str path;
				config::str name;

				explicit model_override( const char* category )
					: enabled{ false, {}, "custom model", category }
					, path{ "", category, "model path" }
					, name{ "", category, "model name" }
				{
				}
			};
			model_override m_enemy_model{ "chams enemy" };
			model_override m_team_model{ "chams team" };

			struct glow
			{
				// 2026-08-05 — alpha default subido de 40 (15%) → 255 (opaco). O outline
				// e desenhado com a alpha da cor devolvida pelo get_glow_color — 15% dava
				// linha praticamente invisivel independente do strength.
				glow_target enemy{ .enabled = { false, {}, "glow", "glow enemy" }, .color = { { 255, 255, 255, 255 }, "glow enemy", "color" } };
				glow_target enemy_ragdoll{ .enabled = { false, {}, "ragdoll glow", "glow enemy" }, .color = { { 255, 255, 255, 255 }, "glow enemy", "ragdoll color" } };
				glow_target team{ .enabled = { false, {}, "glow", "glow team" }, .color = { { 255, 255, 255, 255 }, "glow team", "color" } };
				glow_target team_ragdoll{ .enabled = { false, {}, "ragdoll glow", "glow team" }, .color = { { 255, 255, 255, 255 }, "glow team", "ragdoll color" } };
				glow_target local{ .enabled = { false, {}, "glow", "glow local" }, .color = { { 255, 255, 255, 255 }, "glow local", "color" } };
				glow_target local_ragdoll{ .enabled = { false, {}, "ragdoll glow", "glow local" }, .color = { { 255, 255, 255, 255 }, "glow local", "ragdoll color" } };
				// amphs port: written to C_BaseModelEntity::m_flGlowBackfaceMult while a pawn
				// glows — controls how heavy the outline reads (game default ~1.0).
				config::val<float> strength{ 1.5f, "glow enemy", "strength" };
				// 0 = outline: linha nitida por distancia na silhueta full-res (troca o PS
				// do "Glows: Stencil To Screen", ver esp/glow_outline.hpp). 1 = glow
				// classico do motor (blur 1/4 de resolucao, vaza luz). 2 saiyan,
				// 3 kurama, 4 neon, 5 pulse, 6 electric, 7 rainbow, 8 dashed.
				// Ordem = k_glow_styles do menu.player.cpp (indice salvo na config).
				config::val<int> style{ 0, "glow enemy", "style" };
				// espessura da linha em pixels de tela (linhas) / tamanho da aura (saiyan, kurama)
				config::val<float> thickness{ 2.0f, "glow enemy", "outline thickness" };
				// velocidade das animacoes (0 = parado)
				config::val<float> speed{ 1.0f, "glow enemy", "animation speed" };
		} m_glow{};

	} m_player{};

		struct viewmodel
		{
            chams_layer gloves{};
            // Overlay proprio da luva: o pass de overlay de arms descarta as
            // primitives de luva, entao sem esta layer a luva nao tem overlay.
            chams_layer gloves_overlay{};
            // Legacy profile fields only; the mistaken glow control is no longer rendered.
            struct glow_config : glow_target {
                config::val<int> target{0,"viewmodel glow","target"}; // both, weapon, arms
                glow_config(){
                    enabled.name="glow chams";
                    enabled.category="viewmodel glow";
                    color.value={255,255,255,175};
                    init("viewmodel glow");
                }
            } glow{};
			chams_config weapon
			{
				.enabled = { false, {}, "weapon chams", "viewmodel" },
				.overlay = {.enabled = { false, {}, "overlay layer", "viewmodel weapon" }, .color = { { 255, 255, 255, 175 }, "viewmodel weapon", "overlay color" }, .material = { cham_ids::glow, "viewmodel weapon", "overlay material" } }
			};
			chams_config arms
			{
				.enabled = { false, {}, "arms chams", "viewmodel" },
				.primary = {.enabled = { false, {}, "primary layer", "viewmodel arms" }, .color = { { 255, 255, 255, 255 }, "viewmodel arms", "primary color" }, .material = { cham_ids::outlines, "viewmodel arms", "primary material" } },
				.overlay = {.enabled = { false, {}, "overlay layer", "viewmodel arms" }, .color = { { 255, 255, 255, 255 }, "viewmodel arms", "overlay color" }, .material = { cham_ids::outlines, "viewmodel arms", "overlay material" } }
			};

			// idem player::chams: layers que o menu mostra mas nasceram sem registro
			viewmodel( )
			{
				this->gloves.init( "viewmodel gloves", "glove chams" );
				this->gloves_overlay.init( "viewmodel gloves", "glove overlay" );
				this->weapon.primary.init( "viewmodel weapon", "primary layer" );
				this->weapon.secondary.init( "viewmodel weapon", "secondary layer" );
				this->arms.secondary.init( "viewmodel arms", "secondary layer" );
			}
		} m_viewmodel{};

		struct local_alpha
		{
			xui::setting enabled{ false, {}, "lower opacity", "chams local" };
			config::val<float> opacity{ 0.5f, "chams local", "opacity" };
			xui::setting only_scoped{ false, {}, "only when scoped", "chams local" };
		} m_local_alpha{};

		struct local_accessories
		{
			xui::setting enabled{ false, {}, "accessories", "local accessories" };
			config::val<int> hat{ 0, "local accessories", "hat" };
			config::val<int> eyewear{ 0, "local accessories", "eyewear" };
			struct fit
			{
				config::val<float> scale{ 1.0f }, height{ 0.0f }, forward{ 0.0f }, side{ 0.0f };
				config::val<float> pitch{ 0.0f }, yaw{ 0.0f }, roll{ 0.0f };
				fit( const char* category, float default_height )
				{
					height = default_height;
					scale.reg( category, "size" ); height.reg( category, "height" );
					forward.reg( category, "forward" ); side.reg( category, "side" );
					pitch.reg( category, "pitch" ); yaw.reg( category, "yaw" ); roll.reg( category, "roll" );
				}
			} hat_fit{ "local accessories hat", 5.0f }, eyewear_fit{ "local accessories eyewear", 1.5f };
		} m_local_accessories{};

		// Aura (2026-10-21, ref. "CS2 Shaders > Gun aura"): aura animada em volta da
		// silhueta. Mascara pelo passe do marcador 14x20 no generate_primitives,
		// composta no Present (features/esp/aura.hpp). Nenhum alvo marcado = so a arma
		// (apply_blank_profile zera todo xui::setting, entao nada nasce ligado).
		struct aura
		{
			xui::setting enabled{ false, {}, "aura", "aura" };
			// 0 fire, 1 spirit, 2 lightning, 3 rainbow, 4 void (= k_aura_styles do menu.player.cpp)
			config::val<int> style{ 0, "aura", "style" };
			xui::setting enemies{ false, {}, "enemies", "aura" };
			xui::setting team{ false, {}, "teammates", "aura" };
			xui::setting local{ false, {}, "you (third person)", "aura" };
			xui::setting gun{ false, {}, "your gun", "aura" };
			xui::setting arms{ false, {}, "your arms", "aura" };
			xui::setting custom_color{ false, {}, "custom color", "aura" };
			config::col color{ { 255, 140, 40, 255 }, "aura", "color" };
			config::val<float> size{ 1.0f, "aura", "size" };
			config::val<float> speed{ 1.0f, "aura", "speed" };
			config::val<float> intensity{ 1.0f, "aura", "intensity" };
		} m_aura{};

		struct item
		{
			static constexpr auto k_group_count{ 6u };
			static constexpr const char* k_group_names[ ]{ "pistol", "smg", "rifle", "shotgun", "sniper", "utility" };

			struct overlay
			{
				struct group
				{
					enum class display_type : std::uint8_t { text, icon, text_and_icon };

					config::enm<display_type> display{ display_type::icon };
					config::val<float> max_distance{ 50.0f };
					xui::setting box{ false };
					config::col box_color{ { 180, 195, 255, 230 } };
					config::val<float> box_thickness{ 1.0f };
					config::col text_color{ { 255, 255, 255, 225 } };
					config::col icon_color{ { 255, 255, 255, 225 } };

					void init( std::string_view cat )
					{
						const auto s = std::string( cat );
						this->display.reg( s, "display" );
						this->max_distance.reg( s, "max distance" );
						this->box.name = "box"; this->box.category = s;
						this->box_color.reg( s, "box color" );
						this->box_thickness.reg( s, "box thickness" );
						this->text_color.reg( s, "text color" );
						this->icon_color.reg( s, "icon color" );
					}
				};

				xui::setting enabled{ false, {}, "item esp", "esp items" };
				xui::setting pistol{ false, {}, "pistol", "esp items" };
				xui::setting smg{ false, {}, "smg", "esp items" };
				xui::setting rifle{ false, {}, "rifle", "esp items" };
				xui::setting shotgun{ false, {}, "shotgun", "esp items" };
				xui::setting sniper{ false, {}, "sniper", "esp items" };
				xui::setting utility{ false, {}, "utility", "esp items" };

				std::array<group, k_group_count> groups{};

				overlay( )
				{
					for ( auto i = 0u; i < k_group_count; ++i )
					{
						this->groups[ i ].init( std::string( "esp items - " ) + k_group_names[ i ] );
					}

					this->groups[ 4 ].display = group::display_type::text_and_icon;
					this->groups[ 4 ].max_distance = 100.0f;
					this->groups[ 5 ].display = group::display_type::text_and_icon;
					this->groups[ 5 ].max_distance = 100.0f;
				}

				xui::setting& group_toggle( std::uint32_t id )
				{
					switch ( id )
					{
					case 0: return this->pistol;
					case 1: return this->smg;
					case 2: return this->rifle;
					case 3: return this->shotgun;
					case 4: return this->sniper;
					case 5: return this->utility;
					default: return this->pistol;
					}
				}

				[[nodiscard]] bool is_active( std::uint32_t group_id ) const
				{
					switch ( group_id )
					{
					case 0: return this->pistol.value;
					case 1: return this->smg.value;
					case 2: return this->rifle.value;
					case 3: return this->shotgun.value;
					case 4: return this->sniper.value;
					case 5: return this->utility.value;
					default: return false;
					}
				}

				group& get_group( std::uint32_t group_id )
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}

				const group& get_group( std::uint32_t group_id ) const
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}
			} m_overlay{};

			struct chams
			{
				xui::setting enabled{ false, {}, "item chams", "chams items" };
				xui::setting pistol{ false, {}, "pistol", "chams items" };
				xui::setting smg{ false, {}, "smg", "chams items" };
				xui::setting rifle{ false, {}, "rifle", "chams items" };
				xui::setting shotgun{ false, {}, "shotgun", "chams items" };
				xui::setting sniper{ false, {}, "sniper", "chams items" };
				xui::setting utility{ false, {}, "utility", "chams items" };

				std::array<chams_config, k_group_count> groups{};

				chams( )
				{
					for ( auto i = 0u; i < k_group_count; ++i )
					{
						const auto cat = std::string( "chams items - " ) + k_group_names[ i ];
						this->groups[ i ].primary.init( cat, "primary layer" );
						this->groups[ i ].secondary.init( cat, "secondary layer" );
					}

					this->groups[ 4 ].primary.enabled.value = true;
					this->groups[ 4 ].primary.color = { 255, 255, 255, 255 };
					this->groups[ 4 ].primary.material = cham_ids::flat;

					this->groups[ 5 ].primary.enabled.value = true;
					this->groups[ 5 ].primary.color = { 255, 255, 255, 255 };
					this->groups[ 5 ].primary.material = cham_ids::flat;
				}

				xui::setting& group_toggle( std::uint32_t id )
				{
					switch ( id )
					{
					case 0: return this->pistol;
					case 1: return this->smg;
					case 2: return this->rifle;
					case 3: return this->shotgun;
					case 4: return this->sniper;
					case 5: return this->utility;
					default: return this->pistol;
					}
				}

				[[nodiscard]] bool is_active( std::uint32_t group_id ) const
				{
					switch ( group_id )
					{
					case 0: return this->pistol.value;
					case 1: return this->smg.value;
					case 2: return this->rifle.value;
					case 3: return this->shotgun.value;
					case 4: return this->sniper.value;
					case 5: return this->utility.value;
					default: return false;
					}
				}

				chams_config& get_group( std::uint32_t group_id )
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}

				const chams_config& get_group( std::uint32_t group_id ) const
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}
			} m_chams{};

			struct glow
			{
				xui::setting enabled{ false, {}, "item glow", "glow items" };
				xui::setting pistol{ false, {}, "pistol", "glow items" };
				xui::setting smg{ false, {}, "smg", "glow items" };
				xui::setting rifle{ false, {}, "rifle", "glow items" };
				xui::setting shotgun{ false, {}, "shotgun", "glow items" };
				xui::setting sniper{ false, {}, "sniper", "glow items" };
				xui::setting utility{ false, {}, "utility", "glow items" };

				std::array<glow_target, k_group_count> groups{};

				glow( )
				{
					for ( auto i = 0u; i < k_group_count; ++i )
					{
						const auto cat = std::string( "glow items - " ) + k_group_names[ i ];
						this->groups[ i ].init( cat );
					}

					this->groups[ 4 ].color = { 255, 255, 255, 50 };
					this->groups[ 5 ].color = { 255, 255, 255, 50 };
				}

				xui::setting& group_toggle( std::uint32_t id )
				{
					switch ( id )
					{
					case 0: return this->pistol;
					case 1: return this->smg;
					case 2: return this->rifle;
					case 3: return this->shotgun;
					case 4: return this->sniper;
					case 5: return this->utility;
					default: return this->pistol;
					}
				}

				[[nodiscard]] bool is_active( std::uint32_t group_id ) const
				{
					switch ( group_id )
					{
					case 0: return this->pistol.value;
					case 1: return this->smg.value;
					case 2: return this->rifle.value;
					case 3: return this->shotgun.value;
					case 4: return this->sniper.value;
					case 5: return this->utility.value;
					default: return false;
					}
				}

				glow_target& get_group( std::uint32_t group_id )
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}

				const glow_target& get_group( std::uint32_t group_id ) const
				{
					return this->groups[ group_id < k_group_count ? group_id : 2 ];
				}
			} m_glow{};
		} m_item{};

		struct projectile
		{
			static constexpr auto k_group_count{ 6u };
			static constexpr const char* k_group_names[ ]{ "he grenade", "flashbang", "smoke", "molotov", "decoy", "inferno" };

			struct overlay
			{
				struct infernos
				{
					config::col fill_color{ { 235, 104, 147, 42 }, "esp inferno", "fill color" };
					config::col outline_color{ { 248, 133, 172, 165 }, "esp inferno", "outline color" };
					config::val<float> outline_thickness{ 1.5f, "esp inferno", "outline thickness" };
					xui::setting glow{ false, {}, "glow", "esp inferno" };
					config::val<float> glow_strength{ 0.55f, "esp inferno", "glow strength" };
					xui::setting animate{ true, {}, "animate", "esp inferno" };
					// fill/outline acima = lethal (o fogo machuca o local: inimigo, o
					// proprio, ou time com friendly fire); estes = safe.
					config::col safe_fill_color{ { 120, 220, 150, 38 }, "esp inferno", "safe fill color" };
					config::col safe_outline_color{ { 140, 235, 170, 165 }, "esp inferno", "safe outline color" };
				} m_infernos{};

				// Fogo previsto: o espalhamento do CInferno simulado no ponto de queda
				// do molotov em voo (e do que esta na mao). Estimativa: o servidor
				// sorteia a direcao de cada chama (features/esp/inferno_predict.hpp).
				struct projectile_inferno
				{
					xui::setting enabled{ false, {}, "projectile inferno", "esp projectile inferno" };
					// invertido: apply_blank_profile zera xui::setting (padrao = mostra)
					xui::setting hide_held{ false, {}, "hide held molotov", "esp projectile inferno" };
					config::col fill_color{ { 235, 104, 147, 30 }, "esp projectile inferno", "lethal fill color" };
					config::col outline_color{ { 248, 133, 172, 200 }, "esp projectile inferno", "lethal outline color" };
					config::col safe_fill_color{ { 120, 220, 150, 28 }, "esp projectile inferno", "safe fill color" };
					config::col safe_outline_color{ { 140, 235, 170, 200 }, "esp projectile inferno", "safe outline color" };
				} m_projectile_inferno{};

				struct smoke_area
				{
					xui::setting enabled{ false, {}, "3D area", "esp smoke area" };
					config::col fill_color{ { 140, 130, 240, 28 }, "esp smoke area", "fill color" };
					config::col outline_color{ { 170, 160, 255, 210 }, "esp smoke area", "outline color" };
					config::val<float> radius{ 144.0f, "esp smoke area", "estimated radius" };
					xui::setting animate{ true, {}, "animate", "esp smoke area" };
					xui::setting glow{ false, {}, "glow", "esp smoke area" };
					config::val<float> glow_strength{ 0.55f, "esp smoke area", "glow strength" };
				} m_smoke_area{};

				// world > grenades: cor de verdade do efeito (features/world/grenade_colors.hpp).
				// smoke = g_vSmokeColor do shader do volume (alpha = forca sobre o cinza);
				// fire = copia tingivel do fogo da molotov/incendiary (tools/infernofx).
				// explosion = copia tingivel da explosao da HE (tools/hefx).
				struct grenade_colors
				{
					xui::setting smoke{ false, {}, "smoke color", "grenade colors" };
					config::col smoke_color{ { 120, 175, 255, 255 }, "grenade colors", "smoke tint" };
					// smoke transparency (features/world/smoke_alpha.hpp): opacidade real da
					// smoke, lerp em volta do draw de composicao "MboitFinalPass".
					// smoke_density = opacidade em % (chave de config antiga, mantida).
					xui::setting smoke_transparency{ false, {}, "smoke transparency", "grenade colors" };
					config::val<float> smoke_density{ 40.0f, "grenade colors", "smoke density" };
					xui::setting fire{ false, {}, "fire color", "grenade colors" };
					config::col fire_color{ { 70, 150, 255, 255 }, "grenade colors", "fire tint" };
					config::val<float> fire_brightness{ 1.6f, "grenade colors", "fire brightness" };
					// explosao da HE: copia tingivel da arvore stock (tools/hefx), binding trocado
					xui::setting explosion{ false, {}, "explosion color", "grenade colors" };
					config::col explosion_color{ { 255, 70, 200, 255 }, "grenade colors", "explosion tint" };
					config::val<float> explosion_brightness{ 1.0f, "grenade colors", "explosion brightness" };
					// tela cega da flashbang: PS trocado no draw da layer FlashbangOverlay
					// (features/world/flash_color.hpp); alpha = forca sobre o branco.
					xui::setting flash{ false, {}, "flash color", "grenade colors" };
					config::col flash_color{ { 170, 110, 255, 255 }, "grenade colors", "flash tint" };
				} m_grenade_colors{};

				struct indicator
				{
					static constexpr auto k_group_count{ 6u };
					static constexpr const char* k_group_names[ ]{ "he grenade", "molotov", "inferno", "flashbang", "smoke", "decoy" };

					struct group
					{
						xui::setting enabled{ false, {}, "", "" };
						config::col arc_color{ { 255, 255, 255, 225 } };
						config::col icon_color{ { 255, 255, 255, 225 } };
						config::col background_color{ { 0, 0, 0, 175 } };
						xui::setting glow{ false, {}, "", "" };
						config::val<float> glow_strength{ 1.0f };
						xui::setting timer{ true };
						xui::setting effect_timer{ false };
						xui::setting effect_icon{ false };
						xui::setting offscreen{ true };
						xui::setting damage_self{ false };
						xui::setting damage_enemy{ false };
						xui::setting compact_damage{ true };
						config::val<float> offscreen_radius_x{ 260.0f };
						config::val<float> offscreen_radius_y{ 180.0f };
						config::val<float> offscreen_size{ 18.0f };
						config::val<float> arrow_width{ 20.0f };
						config::val<float> arrow_height{ 11.0f };
						// Redesenho 10-16: style 1 modern, 2 minimal, 3 pill (0 = classic
						// aposentado, desenha modern). pointer = oof_shapes::pointer_style (sem o "arc").
						// Dano/timer/distancia viram chips embaixo do icone.
						config::val<int> style{ 1 };
						config::val<int> pointer{ 1 };
						config::val<float> ring_thickness{ 2.0f };
						config::val<float> danger_pulse{ 1.0f };
						config::col damage_color{ { 255, 92, 92, 255 } };
						config::col self_color{ { 255, 196, 72, 255 } };
						xui::setting show_distance{ false };

						void init( std::string_view cat )
						{
							const auto s = std::string( cat );
							this->enabled.name = std::string( cat );
							this->arc_color.reg( s, "arc color" );
							this->icon_color.reg( s, "icon color" );
							this->background_color.reg( s, "background color" );
							this->glow_strength.reg( s, "glow strength" );
							this->glow.name = "glow"; this->glow.category = s;
							this->timer.name = "timer"; this->timer.category = s;
							this->effect_timer.name = "effect timer"; this->effect_timer.category = s;
							this->effect_icon.name = "effect icon"; this->effect_icon.category = s;
							this->offscreen.name = "offscreen"; this->offscreen.category = s;
							this->damage_self.name = "damage self"; this->damage_self.category = s;
							this->damage_enemy.name = "damage enemy"; this->damage_enemy.category = s;
							this->compact_damage.name = "compact damage"; this->compact_damage.category = s;
							this->offscreen_radius_x.reg(s,"offscreen radius x");
							this->offscreen_radius_y.reg(s,"offscreen radius y");
							this->offscreen_size.reg(s,"offscreen size");
							this->arrow_width.reg(s,"arrow width");
							this->arrow_height.reg(s,"arrow height");
							this->style.reg(s,"style");
							this->pointer.reg(s,"pointer");
							this->ring_thickness.reg(s,"ring thickness");
							this->danger_pulse.reg(s,"danger pulse");
							this->damage_color.reg(s,"damage color");
							this->self_color.reg(s,"self color");
							this->show_distance.name = "show distance"; this->show_distance.category = s;
						}
					};

					std::array<group, k_group_count> groups{};

					indicator( )
					{
						for ( auto i = 0u; i < k_group_count; ++i )
						{
							this->groups[ i ].init( std::string( "esp indicator - " ) + k_group_names[ i ] );
						}

						this->groups[ 2 ].arc_color = { 255, 255, 255, 225 };
					}

					group& get_group( std::uint32_t id )
					{
						return this->groups[ id < k_group_count ? id : 0 ];
					}

					const group& get_group( std::uint32_t id ) const
					{
						return this->groups[ id < k_group_count ? id : 0 ];
					}
				} m_indicator{};

				struct group
				{
					enum class display_type : std::uint8_t { text, icon, text_and_icon };

					config::enm<display_type> display{ display_type::text_and_icon };
					config::val<float> max_distance{ 100.0f };
					config::col text_color{ { 255, 255, 255, 225 } };
					config::col icon_color{ { 255, 255, 255, 225 } };

					void init( std::string_view cat )
					{
						const auto s = std::string( cat );
						this->display.reg( s, "display" );
						this->max_distance.reg( s, "max distance" );
						this->text_color.reg( s, "text color" );
						this->icon_color.reg( s, "icon color" );
					}
				};

				xui::setting enabled{ false, {}, "projectile esp", "esp projectiles" };
				xui::setting he_grenade{ false, {}, "he grenade", "esp projectiles" };
				xui::setting flashbang{ false, {}, "flashbang", "esp projectiles" };
				xui::setting smoke{ false, {}, "smoke", "esp projectiles" };
				xui::setting molotov{ false, {}, "molotov", "esp projectiles" };
				xui::setting decoy{ false, {}, "decoy", "esp projectiles" };
				xui::setting inferno{ false, {}, "inferno", "esp projectiles" };

				std::array<group, 5> groups{};

				overlay( )
				{
					for ( auto i = 0u; i < 5u; ++i )
					{
						this->groups[ i ].init( std::string( "esp projectiles - " ) + k_group_names[ i ] );
					}
				}

				xui::setting& group_toggle( std::uint32_t id )
				{
					switch ( id )
					{
					case 0: return this->he_grenade;
					case 1: return this->flashbang;
					case 2: return this->smoke;
					case 3: return this->molotov;
					case 4: return this->decoy;
					case 5: return this->inferno;
					default: return this->he_grenade;
					}
				}

				[[nodiscard]] bool is_active( std::uint32_t group_id ) const
				{
					switch ( group_id )
					{
					case 0: return this->he_grenade.value;
					case 1: return this->flashbang.value;
					case 2: return this->smoke.value;
					case 3: return this->molotov.value;
					case 4: return this->decoy.value;
					case 5: return this->inferno.value;
					default: return false;
					}
				}

				group& get_group( std::uint32_t group_id )
				{
					return this->groups[ group_id < 5 ? group_id : 0 ];
				}

				const group& get_group( std::uint32_t group_id ) const
				{
					return this->groups[ group_id < 5 ? group_id : 0 ];
				}
			} m_overlay{};

			struct tracers
			{

			} m_tracers{};

			// world > grenades > in flight > grenade trail: rastro de particula real
			// (tools/nadefx) seguindo cada granada em voo. features/world/nade_trail.hpp.
			// apply_blank_profile zera xui::setting: "hide ..." negativos => zero = todas.
			// style/cores/tamanho sao val/col (sobrevivem ao blank profile).
			struct trail
			{
				static constexpr int k_style_count{ 4 }; // ordem = STYLES do tools/nadefx/generate.py

				xui::setting enabled{ false, {}, "grenade trail", "grenade trail" };
				config::val<int> style{ 0, "grenade trail", "style" };
				config::val<float> width{ 1.0f, "grenade trail", "width" };
				config::val<float> lifetime{ 1.2f, "grenade trail", "lifetime" };
				xui::setting hide_own{ false, {}, "hide own", "grenade trail" };
				xui::setting hide_teammates{ false, {}, "hide teammates", "grenade trail" };
				xui::setting hide_enemies{ false, {}, "hide enemies", "grenade trail" };
				// _xray do tools/nadefx: renderer sem depth test, rastro aparece atras da parede
				xui::setting through_walls{ false, {}, "through walls", "grenade trail" };
				// grupo = projectile group (0 he, 1 flash, 2 smoke, 3 molotov/incendiary, 4 decoy); alpha = opacidade
				config::col he_color{ { 255, 72, 60, 255 }, "grenade trail", "he color" };
				config::col flash_color{ { 255, 244, 190, 255 }, "grenade trail", "flash color" };
				config::col smoke_color{ { 205, 212, 224, 255 }, "grenade trail", "smoke color" };
				config::col molotov_color{ { 255, 138, 36, 255 }, "grenade trail", "molotov color" };
				config::col decoy_color{ { 96, 232, 124, 255 }, "grenade trail", "decoy color" };

				config::col& color( std::uint32_t group )
				{
					switch ( group )
					{
					case 1: return this->flash_color;
					case 2: return this->smoke_color;
					case 3: return this->molotov_color;
					case 4: return this->decoy_color;
					default: return this->he_color;
					}
				}
				const config::col& color( std::uint32_t group ) const { return const_cast< trail* >( this )->color( group ); }
			} m_trail{};
		} m_projectile{};

		struct other
		{
			xui::setting bomb_timer{ false, {}, "bomb timer", "other esp" };
			// base = local do plant e timer com folga; danger = timer curto, explodindo
			// e dano letal; safe = dano que voce sobrevive
			config::col bomb_color{ { 255, 255, 255, 255 }, "bomb timer", "color" };
			config::col bomb_danger_color{ { 255, 100, 100, 255 }, "bomb timer", "danger color" };
			config::col bomb_safe_color{ { 160, 210, 140, 255 }, "bomb timer", "safe color" };
			config::val<float> bomb_pos_x{ -1.0f, "bomb timer", "pos x" };
			config::val<float> bomb_pos_y{ -1.0f, "bomb timer", "pos y" };

			// LED do C4 (planted/dropped/costas): copia tingivel tools/c4fx, ver
			// grenade_colors.hpp. Default = vermelho stock da bomba plantada.
			xui::setting bomb_light{ false, {}, "bomb light", "other esp" };
			config::col bomb_light_color{ { 255, 75, 75, 255 }, "bomb light", "color" };
			config::val<float> bomb_light_brightness{ 1.0f, "bomb light", "brightness" };

			xui::setting spectator_list{ false, {}, "spectator list", "other esp" };
			config::val<float> spec_pos_x{ -1.0f, "spectator list", "pos x" };
			config::val<float> spec_pos_y{ -1.0f, "spectator list", "pos y" };

			// dano causado em aliados na partida + aviso antes do kick do servidor
			xui::setting team_damage{ false, {}, "team damage", "other esp" };
			xui::setting team_damage_warning{ true, {}, "team damage warning", "other esp" };
			xui::setting team_damage_chat{ true, {}, "team damage chat", "other esp" };
			config::val<float> td_pos_x{ -1.0f, "team damage", "pos x" };
			config::val<float> td_pos_y{ -1.0f, "team damage", "pos y" };
		} m_other{};
	};

	struct changer
	{
		// Sticker de um slot. offset_x/y vivem no espaco NATIVO de free placement
		// do CS2 ([-0.5, 0.5]), o mesmo que vai no atributo e no protobuf de preview
		// — assim a posicao nao depende do modelo da arma.
		struct applied_sticker
		{
			static constexpr float k_min_offset{ -0.5f };
			static constexpr float k_max_offset{ 0.5f };
			// kit nessa faixa = imagem do usuario (features::changer::sticker_images):
			// id LOCAL calculado do nome do arquivo. Nunca vai pro jogo (o atributo
			// leva o adesivo portador) nem pro sync. Teto do sync_protocol: 1000000.
			static constexpr int k_custom_first{ 800000 };
			static constexpr int k_custom_last{ 999999 };

			bool enabled{};
			int kit{};
			float wear{};
			float scale{ 1.0f };
			float rotation{};
			float offset_x{};
			float offset_y{};

			[[nodiscard]] bool active( ) const { return this->enabled && this->kit > 0; }
			[[nodiscard]] bool custom( ) const { return this->kit >= k_custom_first && this->kit <= k_custom_last; }
			[[nodiscard]] bool has_offset( ) const { return this->offset_x != 0.0f || this->offset_y != 0.0f; }

			bool operator==( const applied_sticker& ) const = default;
		};

		// Chaveiro (charm). id = definition index do item de chaveiro; seed escolhe
		// a variacao de posicao que o jogo sorteia.
		struct applied_keychain
		{
			bool enabled{};
			int id{};
			int seed{};
			float offset_x{};
			float offset_y{};
			float offset_z{};

			[[nodiscard]] bool active( ) const { return this->enabled && this->id > 0; }

			bool operator==( const applied_keychain& ) const = default;
		};

		static constexpr std::size_t k_sticker_slots{ 5 };

		struct applied_skin
		{
			int paint_kit_id{};
			float wear{ 0.01f };
			int seed{};
			bool stattrak{};

			// Custom paintkit colors (g_vColor0..3 injetados no composite material).
			// Guardadas como RGBA empacotado com R no byte BAIXO — mesmo layout do
			// Color_t da Source 2: (a << 24) | (b << 16) | (g << 8) | r
			bool custom_colors{};
			// Ate 8 cores por skin (paintkit_colors::layout_for diz quantas o kit
			// tem e o que cada uma pinta: slot g_vColorN, cor do pattern ou canal
			// de luva). colors_kit = paint kit pra qual as cores foram iniciadas
			// com os valores originais do skin (0 = config antiga, so c0..c3).
			static constexpr int k_max_colors{ 8 };
			std::uint32_t colors[ k_max_colors ]{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
			int colors_kit{};

			std::array<applied_sticker, k_sticker_slots> stickers{};
			applied_keychain keychain{};

			[[nodiscard]] int active_sticker_count( ) const
			{
				auto count{ 0 };
				for ( const auto& sticker : this->stickers )
				{
					count += sticker.active( ) ? 1 : 0;
				}

				return count;
			}

			[[nodiscard]] bool has_cosmetics( ) const
			{
				return this->keychain.active( ) || this->active_sticker_count( ) > 0;
			}

			bool operator==( const applied_skin& ) const = default;
		};

		struct skin_map_field : config::custom_field
		{
			using map_type = std::unordered_map<std::int16_t, applied_skin>;
			map_type data{}; // CT; retained for legacy config migration.
			map_type t_data{};

			map_type& for_team( int team ) { return team == 2 ? t_data : data; }
			const map_type& for_team( int team ) const { return team == 2 ? t_data : data; }

			nlohmann::json serialize( ) const override
			{
				return { {"ct", encode(data)}, {"t", encode(t_data)} };
			}

			void deserialize( const nlohmann::json& j ) override
			{
				data.clear(); t_data.clear();
				if (!j.is_object()) return;
				if (j.contains("ct") || j.contains("t")) {
					decode(j.value("ct", nlohmann::json::object()), data);
					decode(j.value("t", nlohmann::json::object()), t_data);
				} else {
					decode(j, data);
					t_data = data; // Old shared selections start identical, then edit independently.
				}
			}

			static nlohmann::json encode( const map_type& data )
			{
				auto j = nlohmann::json::object( );
				for ( const auto& [def, s] : data )
				{
					j[ std::to_string( def ) ] = nlohmann::json
					{
						{"p", s.paint_kit_id},
						{"w", s.wear},
						{"s", s.seed},
						{"t", s.stattrak},
						{"cc", s.custom_colors},
						{"c0", s.colors[ 0 ]},
						{"c1", s.colors[ 1 ]},
						{"c2", s.colors[ 2 ]},
						{"c3", s.colors[ 3 ]},
						{"c4", s.colors[ 4 ]},
						{"c5", s.colors[ 5 ]},
						{"c6", s.colors[ 6 ]},
						{"c7", s.colors[ 7 ]},
						{"ck", s.colors_kit}
					};

					auto& entry = j[ std::to_string( def ) ];

					// So grava sticker/chaveiro quando existe: config antiga continua
					// carregando, e a nova nao incha com 5 objetos vazios por arma.
					if ( s.active_sticker_count( ) > 0 )
					{
						auto arr = nlohmann::json::array( );
						for ( std::size_t slot{}; slot < s.stickers.size( ); ++slot )
						{
							const auto& sticker = s.stickers[ slot ];
							if ( !sticker.active( ) )
							{
								continue;
							}

							arr.push_back( nlohmann::json
							{
								{"sl", static_cast< int >( slot )},
								{"k", sticker.kit},
								{"w", sticker.wear},
								{"sc", sticker.scale},
								{"r", sticker.rotation},
								{"x", sticker.offset_x},
								{"y", sticker.offset_y}
							} );
						}

						entry[ "st" ] = std::move( arr );
					}

					if ( s.keychain.active( ) )
					{
						entry[ "kc" ] = nlohmann::json
						{
							{"id", s.keychain.id},
							{"sd", s.keychain.seed},
							{"x", s.keychain.offset_x},
							{"y", s.keychain.offset_y},
							{"z", s.keychain.offset_z}
						};
					}
				}

				return j;
			}

			// Sem excecao: value()/stoi lancam com tipo errado e, na DLL manual-mapped,
			// throw nao acha catch (CS2 morre sem log). Campo com tipo errado = default.
			template <class T>
			static T field( const nlohmann::json& j, const char* key, T fallback )
			{
				const auto it = j.find( key );
				if ( it == j.end( ) )
				{
					return fallback;
				}

				if constexpr ( std::is_same_v<T, bool> )
				{
					return it->is_boolean( ) ? it->template get<bool>( ) : it->is_number( ) ? it->template get<double>( ) != 0.0 : fallback;
				}
				else if constexpr ( std::is_floating_point_v<T> )
				{
					if ( !it->is_number( ) )
					{
						return fallback;
					}
					const auto value = it->template get<double>( );
					return std::isfinite( value ) ? static_cast< T >( value ) : fallback;
				}
				else if constexpr ( std::is_unsigned_v<T> )
				{
					if ( it->is_number_unsigned( ) )
					{
						return static_cast< T >( it->template get<std::uint64_t>( ) );
					}
					if ( it->is_number_integer( ) )
					{
						return static_cast< T >( it->template get<std::int64_t>( ) );
					}
					return fallback;
				}
				else
				{
					if ( it->is_number_integer( ) )
					{
						return static_cast< T >( std::clamp<std::int64_t>( it->template get<std::int64_t>( ), INT32_MIN, INT32_MAX ) );
					}
					if ( it->is_number_float( ) && std::isfinite( it->template get<double>( ) ) )
					{
						return static_cast< T >( std::clamp( it->template get<double>( ), double( INT32_MIN ), double( INT32_MAX ) ) );
					}
					return fallback;
				}
			}

			// Uma entrada {"p","w","s",...} -> skin. false = nao e objeto.
			static bool read_skin( const nlohmann::json& v, applied_skin& s )
			{
				if ( !v.is_object( ) )
				{
					return false;
				}

				s = {};
				s.paint_kit_id = field( v, "p", 0 );
				s.wear = field( v, "w", 0.01f );
				s.seed = field( v, "s", 0 );
				s.stattrak = field( v, "t", false );
				s.custom_colors = field( v, "cc", false );
				constexpr const char* color_keys[ applied_skin::k_max_colors ]{ "c0", "c1", "c2", "c3", "c4", "c5", "c6", "c7" };
				for ( int i = 0; i < applied_skin::k_max_colors; ++i )
				{
					s.colors[ i ] = field( v, color_keys[ i ], 0xFFFFFFFFu );
				}
				s.colors_kit = field( v, "ck", 0 );

				if ( const auto st = v.find( "st" ); st != v.end( ) && st->is_array( ) )
				{
					for ( const auto& sticker_json : *st )
					{
						if ( !sticker_json.is_object( ) )
						{
							continue;
						}

						const auto slot = field( sticker_json, "sl", -1 );
						if ( slot < 0 || slot >= static_cast< int >( s.stickers.size( ) ) )
						{
							continue;
						}

						auto& sticker = s.stickers[ static_cast< std::size_t >( slot ) ];
						sticker.kit = field( sticker_json, "k", 0 );
						sticker.enabled = sticker.kit > 0;
						sticker.wear = field( sticker_json, "w", 0.0f );
						sticker.scale = field( sticker_json, "sc", 1.0f );
						sticker.rotation = field( sticker_json, "r", 0.0f );
						sticker.offset_x = field( sticker_json, "x", 0.0f );
						sticker.offset_y = field( sticker_json, "y", 0.0f );
					}
				}

				if ( const auto kc = v.find( "kc" ); kc != v.end( ) && kc->is_object( ) )
				{
					s.keychain.id = field( *kc, "id", 0 );
					s.keychain.enabled = s.keychain.id > 0;
					s.keychain.seed = field( *kc, "sd", 0 );
					s.keychain.offset_x = field( *kc, "x", 0.0f );
					s.keychain.offset_y = field( *kc, "y", 0.0f );
					s.keychain.offset_z = field( *kc, "z", 0.0f );
				}

				return true;
			}

			static void decode( const nlohmann::json& j, map_type& data )
			{
				data.clear( );

				if ( !j.is_object( ) )
				{
					return;
				}

				for ( auto it = j.begin( ); it != j.end( ); ++it )
				{
					const auto& key = it.key( );
					int def{};
					const auto [ end, error ] = std::from_chars( key.data( ), key.data( ) + key.size( ), def );
					if ( error != std::errc{ } || end != key.data( ) + key.size( ) || def <= 0 || def > 32767 )
					{
						continue;
					}

					applied_skin skin{};
					if ( read_skin( it.value( ), skin ) )
					{
						data[ static_cast< std::int16_t >( def ) ] = skin;
					}
				}
			}
		};

		struct agent_selection_field : config::custom_field
		{
			std::int16_t ct_def{};
			std::int16_t t_def{};

			nlohmann::json serialize( ) const override
			{
				return nlohmann::json
				{
					{ "ct", ct_def },
					{ "t", t_def }
				};
			}

			void deserialize( const nlohmann::json& j ) override
			{
				if ( !j.is_object( ) )
				{
					return;
				}

				ct_def = j.value( "ct", static_cast< std::int16_t >( 0 ) );
				t_def = j.value( "t", static_cast< std::int16_t >( 0 ) );
			}
		};

		// Custom weapon model: def index -> .vmdl solto (pack de arma/faca em
		// csgo/). Editado pela UI (thread de render) e lido no FSN (thread do
		// jogo), por isso o mutex e as copias em vez de referencia.
		struct weapon_model_map_field : config::custom_field
		{
			using map_type = std::unordered_map<std::int16_t, std::string>;

			[[nodiscard]] std::string get( std::int16_t def ) const
			{
				std::lock_guard lock{ mutex };
				const auto it = data.find( def );
				return it != data.end( ) ? it->second : std::string{};
			}

			[[nodiscard]] map_type snapshot( ) const
			{
				std::lock_guard lock{ mutex };
				return data;
			}

			void set( std::int16_t def, std::string path )
			{
				std::lock_guard lock{ mutex };
				if ( path.empty( ) ) data.erase( def );
				else data[ def ] = std::move( path );
			}

			template <class Pred>
			void erase_if( Pred pred )
			{
				std::lock_guard lock{ mutex };
				std::erase_if( data, [ & ]( const auto& kv ) { return pred( kv.first ); } );
			}

			nlohmann::json serialize( ) const override
			{
				std::lock_guard lock{ mutex };
				auto j = nlohmann::json::object( );
				for ( const auto& [def, path] : data ) j[ std::to_string( def ) ] = path;
				return j;
			}

			void deserialize( const nlohmann::json& j ) override
			{
				std::lock_guard lock{ mutex };
				data.clear( );
				if ( !j.is_object( ) ) return;
				for ( auto it = j.begin( ); it != j.end( ); ++it )
				{
					try
					{
						if ( it.value( ).is_string( ) && !it.value( ).get<std::string>( ).empty( ) )
							data[ static_cast< std::int16_t >( std::stoi( it.key( ) ) ) ] = it.value( ).get<std::string>( );
					}
					catch ( ... ) {}
				}
			}

		private:
			mutable std::mutex mutex{};
			map_type data{};
		};

		// Efeito de particula por skin (tools/skinfx): envolve a arma/faca em
		// primeira pessoa. Separado do applied_skin de proposito: mexer no efeito
		// nao pode contar como "skin mudou" (o operator== do applied_skin dispara
		// rebuild do material). Editado pela UI, lido no FSN: mutex + copias.
		struct skin_effect
		{
			static constexpr int k_none{ -1 };

			int style{ k_none };              // indice do EFFECTS do generate.py (ordem persistida)
			bool glow{};                      // camada extra de glow por baixo do estilo
			int area{};                       // arma: 0 cano / 2 contorno da arma / 3 os dois (1 = "cano" da v2-v7, le como cano); faca: ignorado
			std::uint32_t color{ 0xFFFFFFFF }; // RGBA com R no byte baixo (igual as custom colors)
			float size{ 1.0f };
			float density{ 1.0f };
			// material glow (skin_glow.cpp): passes extras de material na arma/faca de 1a pessoa.
			// glow_style = indice de skin_glow_presets.hpp (ordem persistida, so acrescentar no fim).
			int glow_style{ k_none };
			std::uint32_t glow_color{ 0xFF40FF40 };  // RGBA, R no byte baixo
			std::uint32_t glow_color2{ 0xFFFF5A1E }; // 2a cor (dual tone)
			float glow_brightness{ 1.0f };           // 0..2.3 (alpha das passes aditivas)
			float glow_speed{ 1.0f };                // 0.5 / 1 / 2 (pan e animacao)
			// shader (skin_glow.cpp): ceu/material do shader sky animado ao vivo como passe de
			// material na arma/faca de 1a pessoa. shader = indice de shader_materials::k_slots
			// (numeracao estavel do gerador), k_none = desligado.
			int shader{ k_none };
			int shader_blend{};                      // 0 cobre (blend), 1 soma (aditivo)
			float shader_opacity{ 1.0f };            // 0..1 (alpha do passe)
			int shader_area{};                       // faca: 0 so lamina, 1 faca inteira; arma: ignorado
			// knife trail (skin_effects.cpp, so faca): indice do TRAILS do generate.py (ordem persistida,
			// so acrescentar no fim), k_none = desligado. Roda junto com qualquer estilo de particula.
			int trail{ k_none };
			std::uint32_t trail_color{ 0xFFFFFFFF }; // RGBA, R no byte baixo
			float trail_width{ 1.0f };               // multiplicador da largura
			float trail_length{ 0.22f };             // vida da particula em s (= comprimento do rastro)

			// so particula (skin_effects.cpp); any( ) inclui o material glow e o shader
			[[nodiscard]] bool active( ) const { return this->style != k_none || this->glow; }
			[[nodiscard]] bool trail_active( ) const { return this->trail != k_none; }
			[[nodiscard]] bool any( ) const { return this->active( ) || this->glow_style != k_none || this->shader != k_none || this->trail_active( ); }
			bool operator==( const skin_effect& ) const = default;
		};

		struct skin_effect_map_field : config::custom_field
		{
			using map_type = std::unordered_map<std::int16_t, skin_effect>;

			[[nodiscard]] skin_effect get( int team, std::int16_t def ) const
			{
				std::lock_guard lock{ mutex };
				const auto& m = team == 2 ? t_data : ct_data;
				const auto it = m.find( def );
				return it != m.end( ) ? it->second : skin_effect{};
			}

			void set( int team, std::int16_t def, const skin_effect& fx )
			{
				std::lock_guard lock{ mutex };
				auto& m = team == 2 ? t_data : ct_data;
				if ( !fx.any( ) ) m.erase( def );
				else m[ def ] = fx;
			}

			nlohmann::json serialize( ) const override
			{
				std::lock_guard lock{ mutex };
				return { { "ct", encode( ct_data ) }, { "t", encode( t_data ) } };
			}

			void deserialize( const nlohmann::json& j ) override
			{
				std::lock_guard lock{ mutex };
				ct_data.clear( );
				t_data.clear( );
				if ( !j.is_object( ) ) return;
				if ( const auto it = j.find( "ct" ); it != j.end( ) ) decode( *it, ct_data );
				if ( const auto it = j.find( "t" ); it != j.end( ) ) decode( *it, t_data );
			}

		private:
			static nlohmann::json encode( const map_type& m )
			{
				auto j = nlohmann::json::object( );
				for ( const auto& [def, fx] : m )
				{
					j[ std::to_string( def ) ] = { { "e", fx.style }, { "g", fx.glow }, { "c", fx.color }, { "sz", fx.size }, { "d", fx.density }, { "a", fx.area },
						{ "ms", fx.glow_style }, { "mc", fx.glow_color }, { "mc2", fx.glow_color2 }, { "mb", fx.glow_brightness }, { "msp", fx.glow_speed },
						{ "sh", fx.shader }, { "shb", fx.shader_blend }, { "sho", fx.shader_opacity }, { "sha", fx.shader_area },
						{ "tr", fx.trail }, { "trc", fx.trail_color }, { "trw", fx.trail_width }, { "trl", fx.trail_length } };
				}
				return j;
			}

			// Sem throw (DLL manual-mapped): checa o tipo antes de cada get.
			static void decode( const nlohmann::json& j, map_type& m )
			{
				if ( !j.is_object( ) ) return;
				for ( auto it = j.begin( ); it != j.end( ); ++it )
				{
					const auto& v = it.value( );
					if ( !v.is_object( ) || it.key( ).empty( ) || it.key( ).size( ) > 6 ) continue;
					const auto def = std::atoi( it.key( ).c_str( ) );
					if ( def <= 0 || def > 0x7fff ) continue;

					skin_effect fx{};
					if ( const auto f = v.find( "e" ); f != v.end( ) && f->is_number_integer( ) ) fx.style = f->get<int>( );
					if ( const auto f = v.find( "g" ); f != v.end( ) && f->is_boolean( ) ) fx.glow = f->get<bool>( );
					if ( const auto f = v.find( "c" ); f != v.end( ) && f->is_number_unsigned( ) ) fx.color = f->get<std::uint32_t>( );
					if ( const auto f = v.find( "sz" ); f != v.end( ) && f->is_number( ) ) fx.size = f->get<float>( );
					if ( const auto f = v.find( "d" ); f != v.end( ) && f->is_number( ) ) fx.density = f->get<float>( );
					if ( const auto f = v.find( "a" ); f != v.end( ) && f->is_number_integer( ) ) fx.area = f->get<int>( );
					// material glow (config antiga nao tem as chaves: fica desligado)
					if ( const auto f = v.find( "ms" ); f != v.end( ) && f->is_number_integer( ) ) fx.glow_style = f->get<int>( );
					if ( const auto f = v.find( "mc" ); f != v.end( ) && f->is_number_unsigned( ) ) fx.glow_color = f->get<std::uint32_t>( );
					if ( const auto f = v.find( "mc2" ); f != v.end( ) && f->is_number_unsigned( ) ) fx.glow_color2 = f->get<std::uint32_t>( );
					if ( const auto f = v.find( "mb" ); f != v.end( ) && f->is_number( ) ) fx.glow_brightness = f->get<float>( );
					if ( const auto f = v.find( "msp" ); f != v.end( ) && f->is_number( ) ) fx.glow_speed = f->get<float>( );
					if ( const auto f = v.find( "sh" ); f != v.end( ) && f->is_number_integer( ) ) fx.shader = f->get<int>( );
					if ( const auto f = v.find( "shb" ); f != v.end( ) && f->is_number_integer( ) ) fx.shader_blend = f->get<int>( );
					if ( const auto f = v.find( "sho" ); f != v.end( ) && f->is_number( ) ) fx.shader_opacity = f->get<float>( );
					if ( const auto f = v.find( "sha" ); f != v.end( ) && f->is_number_integer( ) ) fx.shader_area = f->get<int>( );
					// knife trail (config antiga nao tem: desligado)
					if ( const auto f = v.find( "tr" ); f != v.end( ) && f->is_number_integer( ) ) fx.trail = f->get<int>( );
					if ( const auto f = v.find( "trc" ); f != v.end( ) && f->is_number_unsigned( ) ) fx.trail_color = f->get<std::uint32_t>( );
					if ( const auto f = v.find( "trw" ); f != v.end( ) && f->is_number( ) ) fx.trail_width = f->get<float>( );
					if ( const auto f = v.find( "trl" ); f != v.end( ) && f->is_number( ) ) fx.trail_length = f->get<float>( );
					if ( fx.any( ) ) m[ static_cast< std::int16_t >( def ) ] = fx;
				}
			}

			mutable std::mutex mutex{};
			map_type ct_data{};
			map_type t_data{};
		};

		// Chams do chaveiro (popup "Charm" no modal da arma; neverwin .charm_model /
		// .charm_overlay). Fora do applied_skin pelo mesmo motivo do skin_effect:
		// trocar material nao pode contar como "skin mudou". Por arma (def), vale
		// pros dois times e ao vivo (nao passa pelo Add item). Editado pela UI, lido
		// no generate_primitives (threads de render): mutex + copias, e any( ) sem
		// lock pro caminho quente quando ninguem usa.
		struct charm_cham
		{
			static constexpr std::int32_t k_off{ -1 };

			std::int32_t model{ k_off };               // cham_ids visivel (troca o material) ou k_off
			std::uint32_t model_color{ 0xFFFFFFFF };   // RGBA, R no byte baixo
			std::int32_t overlay{ k_off };             // cham_ids visivel (passe por cima) ou k_off
			std::uint32_t overlay_color{ 0xFFFFFFFF };

			[[nodiscard]] bool active( ) const { return this->model != k_off || this->overlay != k_off; }
			bool operator==( const charm_cham& ) const = default;
		};

		struct charm_chams_map_field : config::custom_field
		{
			using map_type = std::unordered_map<std::int16_t, charm_cham>;

			[[nodiscard]] bool any( ) const { return any_.load( std::memory_order_acquire ); }

			[[nodiscard]] charm_cham get( std::int16_t def ) const
			{
				std::lock_guard lock{ mutex };
				const auto it = data.find( def );
				return it != data.end( ) ? it->second : charm_cham{};
			}

			// default (sem material e cores brancas) apaga a entrada
			void set( std::int16_t def, const charm_cham& value )
			{
				std::lock_guard lock{ mutex };
				if ( value == charm_cham{} ) data.erase( def );
				else data[ def ] = value;
				refresh( );
			}

			nlohmann::json serialize( ) const override
			{
				std::lock_guard lock{ mutex };
				auto j = nlohmann::json::object( );
				for ( const auto& [def, v] : data )
					j[ std::to_string( def ) ] = { { "m", v.model }, { "mc", v.model_color }, { "o", v.overlay }, { "oc", v.overlay_color } };
				return j;
			}

			// Sem throw (DLL manual-mapped): checa o tipo antes de cada get.
			void deserialize( const nlohmann::json& j ) override
			{
				std::lock_guard lock{ mutex };
				data.clear( );
				if ( j.is_object( ) )
				{
					for ( auto it = j.begin( ); it != j.end( ); ++it )
					{
						const auto& v = it.value( );
						if ( !v.is_object( ) || it.key( ).empty( ) || it.key( ).size( ) > 6 ) continue;
						const auto def = std::atoi( it.key( ).c_str( ) );
						if ( def <= 0 || def > 0x7fff ) continue;

						charm_cham c{};
						if ( const auto f = v.find( "m" ); f != v.end( ) && f->is_number_integer( ) ) c.model = f->get<std::int32_t>( );
						if ( const auto f = v.find( "mc" ); f != v.end( ) && f->is_number_unsigned( ) ) c.model_color = f->get<std::uint32_t>( );
						if ( const auto f = v.find( "o" ); f != v.end( ) && f->is_number_integer( ) ) c.overlay = f->get<std::int32_t>( );
						if ( const auto f = v.find( "oc" ); f != v.end( ) && f->is_number_unsigned( ) ) c.overlay_color = f->get<std::uint32_t>( );
						if ( c.model < k_off ) c.model = k_off;
						if ( c.overlay < k_off ) c.overlay = k_off;
						if ( !( c == charm_cham{} ) ) data[ static_cast< std::int16_t >( def ) ] = c;
					}
				}
				refresh( );
			}

		private:
			static constexpr std::int32_t k_off{ charm_cham::k_off };

			void refresh( )
			{
				auto on = false;
				for ( const auto& [def, v] : data ) on |= v.active( );
				any_.store( on, std::memory_order_release );
			}

			mutable std::mutex mutex{};
			map_type data{};
			std::atomic_bool any_{};
		};

        struct random_loadout_settings {
            config::val<int> team{0, "random loadout", "team"}; // Both / CT / T
            config::val<int> rarity{0, "random loadout", "rarity"};
            config::val<int> wear{1, "random loadout", "condition"};
            config::val<int> theme{0, "random loadout", "theme"};
            config::str tag{"", "random loadout", "tag"};
            xui::setting weapons{true, {}, "weapons", "random loadout"};
            xui::setting knives{true, {}, "knives", "random loadout"};
            xui::setting gloves{true, {}, "gloves", "random loadout"};
            xui::setting agents{true, {}, "agents", "random loadout"};
            xui::setting music{false, {}, "music", "random loadout"};
            xui::setting medals{false, {}, "medals", "random loadout"};
            xui::setting graffiti{false, {}, "graffiti", "random loadout"};
            xui::setting charms{false, {}, "charms", "random loadout"};
            xui::setting per_round{false, {}, "per round", "random loadout"};
            config::val<int> stickers{0, "random loadout", "stickers"};
        } random_loadout{};

        // Inventario local (inventory_skins.cpp). apply_blank_profile zera
        // xui::setting, entao o que deve nascer LIGADO tem nome invertido.
        struct inventory_settings {
            // nao recriar os itens do changer quando o GC recarrega o inventario/reinjeta
            xui::setting no_restore{false, {}, "do not restore items", "changer inventory"};
            // sem o card de "Novo item" (tela de recebimento) ao adicionar pelo menu principal
            xui::setting no_reveal{false, {}, "hide new item reveal", "changer inventory"};
        } inventory{};

        // Colecao do inventario local (inventory_skins.cpp) DENTRO da config: so
        // volta numa injecao futura se o usuario salvar a config; carregar outra
        // config troca a colecao. loads sobe a cada deserialize (config carregada).
        struct inventory_items_field : config::custom_field {
            mutable std::mutex mutex{};
            nlohmann::json data = nlohmann::json::array();
            std::uint32_t loads{};
            nlohmann::json serialize() const override {
                std::lock_guard lock{mutex};
                return data;
            }
            void deserialize(const nlohmann::json& j) override {
                std::lock_guard lock{mutex};
                data = j.is_array() ? j : nlohmann::json::array();
                ++loads;
            }
        } inventory_items{};

		skin_map_field skins{};
		agent_selection_field agents{};
		weapon_model_map_field weapon_models{};
		skin_effect_map_field skin_effects{};
		charm_chams_map_field charm_chams{};

		// Custom player model: .vmdl solto de pack de agent replacement. Tem
		// precedencia sobre o agent nativo quando ligado.
		struct player_model_settings
		{
			xui::setting enabled{ false, {}, "custom player model", "agents" };
			config::str path{ "", "agents", "player model path" };
			config::str name{ "", "agents", "player model name" };
		} player_model{};

		// Codigo na tela da C4 (bomb_code.cpp): regrava o atlas de digitos do
		// jogo. code = ate 7 caracteres (bomb_code::sanitize); a UI limita a 7
		// pra string ficar sempre no buffer inline (lida no FSN sem lock).
		struct bomb_code_settings
		{
			xui::setting enabled{ false, {}, "custom bomb code", "c4" };
			config::str code{ "", "c4", "bomb code" };
		} bomb_code{};

		changer( )
		{
			config::detail::register_field( { .key = config::detail::make_key( "changer", "applied skins" ), .type = config::field_type::custom, .ptr = &skins, .count = 1 } );
			config::detail::register_field( { .key = config::detail::make_key( "changer", "agents" ), .type = config::field_type::custom, .ptr = &agents, .count = 1 } );
			config::detail::register_field( { .key = config::detail::make_key( "changer", "inventory items" ), .type = config::field_type::custom, .ptr = &inventory_items, .count = 1 } );
			config::detail::register_field( { .key = config::detail::make_key( "changer", "weapon models" ), .type = config::field_type::custom, .ptr = &weapon_models, .count = 1 } );
			config::detail::register_field( { .key = config::detail::make_key( "changer", "skin effects" ), .type = config::field_type::custom, .ptr = &skin_effects, .count = 1 } );
			config::detail::register_field( { .key = config::detail::make_key( "changer", "charm chams" ), .type = config::field_type::custom, .ptr = &charm_chams, .count = 1 } );
		}
	};

	struct misc
	{
		xui::setting synchronization{ false, {}, "synchronization", "misc" };
		xui::setting amphs_badge{ false, {}, "amphs scoreboard icon", "misc" };
		/// Clamps anti-VACNet do legit (legitbot::effective_group), no popup do
		/// usuario. LIGADO por padrao; desligar e uma acao consciente do usuario.
		xui::setting safe_mode{ true, {}, "safe mode", "misc" };

		// Humanizacao (combat/humanize/*). 3 toggles mestres:
		//   - humanize_session   : maquina warmup/peak/fatigue/tilt/flow afeta RT.
		//   - humanize_perception: trigger/aim passam estimulos por fila log-normal.
		//   - humanize_aim       : smooth e trocado por min-jerk + overshoot + tremor.
		// Todos default OFF -> comportamento antigo preservado.
		xui::setting humanize_session{ false, {}, "humanize session", "humanize" };
		xui::setting humanize_perception{ false, {}, "humanize perception", "humanize" };
		xui::setting humanize_aim{ false, {}, "humanize aim", "humanize" };
		// RT base (ms). 0 = usar o do session_state (fase atual). >0 = override fixo.
		config::val<int> humanize_rt_base{ 0, "humanize", "rt base" };
		// FOV penalty: multiplicador que a periferia aplica ao RT. 0..100%
		config::val<int> humanize_fov_penalty{ 100, "humanize", "fov penalty" };
		// Flash penalty: multiplica RT quando flashado. 0..300%
		config::val<int> humanize_flash_penalty{ 100, "humanize", "flash penalty" };
		// aim_physics
		config::val<int> humanize_aim_flick_threshold{ 8, "humanize", "flick threshold" }; // graus
		config::val<int> humanize_aim_overshoot{ 100, "humanize", "overshoot" };          // 0..200%
		config::val<int> humanize_aim_tremor{ 100, "humanize", "tremor" };                // 0..150%
		config::val<int> humanize_aim_duration{ 100, "humanize", "flick duration" };       // 50..200%

		/// Escala do menu inteiro (1 = 100%). Ajustada arrastando a borda do menu.
		config::val<float> menu_scale{ 1.0f, "misc", "menu ui scale" };
		struct scoreboard_weapons
		{
			xui::setting enabled{ false, {}, "scoreboard weapons", "misc" };
			config::col color{ { 255, 255, 0, 255 }, "misc", "scoreboard weapons color" };
		} m_scoreboard_weapons{};

		struct buy_log
		{
			xui::setting enabled{ false, {}, "buy log", "misc" };
			xui::setting enemies_only{ false, {}, "buy log enemies only", "misc" };
			config::val<float> pos_x{ -1.0f, "buy log", "pos x" };
			config::val<float> pos_y{ -1.0f, "buy log", "pos y" };
		} m_buy_log{};

		// Painel de economia (misc > hud > economy): caixa do time inimigo e
		// previsao da proxima compra. Bools nascem false (apply_blank_profile),
		// por isso a lista por jogador e "hide players" (ligada por padrao).
		struct economy
		{
			xui::setting enabled{ false, {}, "economy", "economy" };
			xui::setting show_allies{ false, {}, "economy show allies", "economy" };
			xui::setting only_buy_time{ false, {}, "economy only buy time", "economy" };
			xui::setting hide_players{ false, {}, "economy hide players", "economy" };
			xui::setting custom_color{ false, {}, "economy custom color", "economy" };
			config::val<int> full_buy{ 4500, "economy", "full buy" };   // CT; T usa 500 a menos
			config::val<int> eco_below{ 2000, "economy", "eco below" };
			config::col color{ { 167, 162, 250, 255 }, "economy", "color" };
			config::val<float> pos_x{ -1.0f, "economy", "pos x" };
			config::val<float> pos_y{ -1.0f, "economy", "pos y" };
		} m_economy{};

		struct name_changer
		{
			xui::setting clantag{ false, {}, "clantag", "name changer" };
			xui::setting override_name{ false, {}, "override name", "name changer" };
			config::str name{ "Player", "name changer", "name" };
		} m_name_changer{};

		// Porte do PluginSense: manda uma msg no chat toda vez que voce mata alguem.
		struct kill_say
		{
			xui::setting enabled{ false, {}, "kill say", "chat" };
			config::str message{ "ez", "chat", "kill say message" };
		} m_kill_say{};

		// Porte do PluginSense: fica repetindo uma msg no chat a cada N segundos.
		struct chat_spammer
		{
			xui::setting enabled{ false, {}, "chat spammer", "chat" };
			config::str message{ "amphs.club", "chat", "chat spammer message" };
			config::val<float> delay{ 3.5f, "chat", "chat spammer delay" };
		} m_chat_spammer{};

		// Voice spammer: as radio commands do CS2 continuam existindo como comando
		// de console, entao da pra disparar a voz do personagem sem encostar no
		// microfone. line = 0 e random, 1..N sao as falas fixas (ordem igual a do
		// k_radio_lines em chat.cpp).
		struct voice_spammer
		{
			xui::setting enabled{ false, {}, "voice spammer", "chat" };
			config::val<int> line{ 0, "chat", "voice spammer line" };
			config::val<float> delay{ 2.0f, "chat", "voice spammer delay" };
		} m_voice_spammer{};

		struct projectile_trajectory
		{
			xui::setting enabled{ false, {}, "projectile trajectory", "trajectory" };
			xui::setting straight_throw{ false, {}, "straight throw", "trajectory" };
			xui::setting show_enemies{ false, {}, "show enemies", "trajectory" };
			xui::setting preview_damage{ false, {}, "HE damage before throw", "trajectory" };
			xui::setting preview_self_damage{ false, {}, "include self damage", "trajectory" };

			config::col held_color{ { 255, 255, 255, 255 }, "trajectory", "held color" };
			config::col thrown_color{ { 255, 255, 255, 255 }, "trajectory", "thrown color" };
			config::col will_deal_damage_held_color{ { 255, 255, 255, 255 }, "trajectory", "will damage held color" };
			config::col will_deal_damage_thrown_color{ { 255, 255, 255, 255 }, "trajectory", "will damage thrown color" };
			config::col enemy_color{ { 255, 80, 80, 255 }, "trajectory", "enemy color" };

			xui::setting glow{ false, {}, "glow", "trajectory" };
			config::val<float> glow_strength{ 1.0f, "trajectory", "glow strength" };

			// Linha da sua granada depois de soltar: desligado = some no arremesso (o
			// grenade trail assume). Granadas inimigas seguem "show enemies".
			xui::setting keep_thrown{ false, {}, "keep line after throw", "trajectory" };

			// Material da linha (render_trajectory). Indice persistido: so acrescentar.
			enum material_kind : int { solid, outline, neon, tube, dashed, dotted, arrows, rainbow, pulse, k_material_count };
			config::val<int> material{ solid, "trajectory", "material" };
			config::val<float> width{ 1.0f, "trajectory", "width" };

			// 10-28 (neverlose): curva do brilho ao longo da linha (1 = queda linear
			// de 60%; maior segura o brilho ate perto da queda), raio dos pontos de
			// quique (0 = herda a largura), brilho correndo pela linha.
			config::val<float> exponent{ 1.0f, "trajectory", "exponent" };
			config::val<float> points_thickness{ 0.0f, "trajectory", "points thickness" };
			xui::setting shimmer{ false, {}, "shimmer", "trajectory" };
			config::val<float> shimmer_strength{ 0.6f, "trajectory", "shimmer strength" };
			xui::setting shimmer_local_only{ false, {}, "shimmer local grenade", "trajectory" };
			// linha de toda granada em voo (sua, do time e inimiga)
			xui::setting thrown{ false, {}, "thrown grenades", "trajectory" };
			// linha da mao so com o pino puxado
			xui::setting pin_pulled_only{ false, {}, "pin pulled only", "trajectory" };
			// ponto final exato do servidor na mao: smoke que cai no fogo estoura ali,
			// molotov que cai na smoke apaga, molotov que bate em player estoura
			xui::setting precise{ false, {}, "precise trajectory", "trajectory" };
			config::col team_damage_color{ { 255, 196, 72, 255 }, "trajectory", "team damage color" };
		} m_projectile_trajectory{};

		// world > grenades > flash: aviso de flashbang voando que vai cegar o local
		// + virada legit pra longe antes do estouro (features/misc/flash_guard.hpp).
		// apply_blank_profile zera os xui::setting: tudo aqui nasce desligado.
		struct flash_guard
		{
			xui::setting warning{ false, {}, "flash warning", "flash guard" };
			config::col warning_color{ { 167, 162, 250, 255 }, "flash guard", "warning color" };
			config::val<int> warning_size{ 0, "flash guard", "warning size" }; // 0 small, 1 normal, 2 large
			config::val<float> warning_min_risk{ 30.0f, "flash guard", "warning min risk" }; // %
			xui::setting warning_sound{ false, {}, "flash warning sound", "flash guard" };
			config::val<float> sound_volume{ 60.0f, "flash guard", "sound volume" };
			xui::setting ignore_team{ false, {}, "ignore team flashes", "flash guard" };
			config::val<float> pos_x{ -1.0f, "flash guard", "pos x" };
			config::val<float> pos_y{ -1.0f, "flash guard", "pos y" };

			// tecla via bind do checkbox (armed: checkbox liga fixo, tecla soma por cima)
			xui::setting dodge{ false, {}, "flash dodge", "flash guard" };
			config::val<float> dodge_speed{ 480.0f, "flash guard", "dodge speed" };     // graus/s de pico
			config::val<float> dodge_min_risk{ 55.0f, "flash guard", "dodge min risk" }; // %
			config::val<float> dodge_angle{ 115.0f, "flash guard", "dodge angle" };     // flash fica a >= N graus do centro
			config::val<int> dodge_curve{ 25, "flash guard", "dodge curve" };           // % de curva lateral (aim_curve)
			xui::setting return_to_aim{ false, {}, "return to aim", "flash guard" };
		} m_flash_guard{};

		// misc > grenades. Lineups por mapa: pacote embutido (tools/grenade_pack/grenade_db.lua),
		// map guides do proprio jogo (game/csgo/annotations) e os salvos pelo usuario
		// (%APPDATA%\amphs.club\grenades). Ver features/misc/grenade_helper.hpp.
		struct grenade_helper
		{
			xui::setting enabled{ false, {}, "grenade helper", "grenade helper" };
			// smoke, flash, he, molotov
			config::bools<4> types{ { true, true, true, true }, "grenade helper", "types" };
			xui::setting show_unarmed{ false, {}, "show without grenade", "grenade helper" };
			xui::setting show_manual{ true, {}, "show manual lineups", "grenade helper" };
			xui::setting show_landing{ true, {}, "show landing spot", "grenade helper" };
			config::val<float> max_distance{ 25.0f, "grenade helper", "max distance" };

			// config::apply_blank_profile zera todo xui::setting no init: fonte de
			// lineup ligada por padrao tem que ser "hide" (false = carrega).
			xui::setting hide_builtin{ false, {}, "hide built-in lineups", "grenade helper" };
			xui::setting hide_game_guides{ false, {}, "hide game map guides", "grenade helper" };

			config::col smoke_color{ { 205, 210, 225, 255 }, "grenade helper", "smoke color" };
			config::col flash_color{ { 255, 236, 120, 255 }, "grenade helper", "flash color" };
			config::col he_color{ { 255, 105, 95, 255 }, "grenade helper", "he color" };
			config::col molotov_color{ { 255, 150, 50, 255 }, "grenade helper", "molotov color" };

			// Segura a tecla perto de um spot: anda ate a posicao, mira e arremessa
			// (com pulo/agachado/forca do lineup). Lineup "manual" so posiciona e mira.
			xui::setting auto_throw{ false, { 0, xui::bind_mode::hold_on }, "auto throw", "grenade helper" };
			// Lineups de pacote/guia (nao gravados no jogo do usuario) podem errar:
			// o auto throw so usa eles se o usuario escolher. Os gravados sempre valem.
			xui::setting auto_presets{ false, {}, "auto preset grenades", "grenade helper" };
			xui::setting auto_move{ true, {}, "walk to spot", "grenade helper" };
			config::val<float> aim_time{ 0.15f, "grenade helper", "aim time" };
			config::val<float> activation_radius{ 160.0f, "grenade helper", "activation radius" };

			// Gravacao automatica (igual o movement record): todo arremesso seu vira um
			// lineup em "recent throws" com posicao, mira, tecnica e onde caiu.
			xui::setting auto_record{ true, {}, "record my throws", "grenade helper" };
			xui::setting auto_save{ false, {}, "auto save recorded throws", "grenade helper" };
		} m_grenade_helper{};

		// misc > grenades > grenade aim (features/misc/grenade_aim.hpp): escolhe o
		// angulo do arremesso pra granada cair/detonar no inimigo. Checkbox arma,
		// tecla segura por cima (hold_on). Tipos: he, molotov, flash, smoke -
		// apply_blank_profile zera bools, entao nenhum marcado = he + molotov.
		struct grenade_aim
		{
			xui::setting enabled{ false, { 0, xui::bind_mode::hold_on }, "grenade aim", "grenade aim" };
			config::bools<4> types{ { true, true, false, false }, "grenade aim", "types" };
			config::val<float> fov{ 25.0f, "grenade aim", "fov" };
			config::val<float> max_distance{ 1600.0f, "grenade aim", "max distance" };
			xui::setting silent{ false, {}, "silent", "grenade aim" };
			xui::setting show_solution{ false, {}, "show solution", "grenade aim" };
		} m_grenade_aim{};

		struct impacts
		{
			enum class sound_type : int { shop_click, home_click, bell, killcard, bullet_casing, coin_pickup, item_drop, popcan, key_press, custom };
			enum class marker_type : int { classic, damage, both, fortnite };
			enum class bullet_impact_type : int { overlay, sparks, both };

			xui::setting hit_log{ false, {}, "hit logs", "impacts" };
			config::val<float> hit_log_duration{ 3.5f, "impacts", "hit log duration" };
			// posicao normalizada do bloco de logs; negativo = canto superior esquerdo
			config::val<float> log_pos_x{ -1.0f, "hit log", "pos x" };
			config::val<float> log_pos_y{ -1.0f, "hit log", "pos y" };
			xui::setting console_log{ false, {}, "console logs", "impacts" };
			xui::setting chat_log{ false, {}, "chat logs", "impacts" };

			xui::setting miss_log{ false, {}, "miss logs", "impacts" };
			config::val<float> miss_log_duration{ 4.5f, "impacts", "miss log duration" };

			xui::setting hit_sound{ false, {}, "hit sound", "impacts" };
			config::enm<sound_type> hit_sound_type{ sound_type::killcard, "impacts", "hit sound type" };
			config::val<float> hit_sound_volume{ 25.0f, "impacts", "hit sound volume" };
			config::str custom_hit_sound{ "hit.wav", "impacts", "custom hit sound" };

			xui::setting death_sound{ false, {}, "death sound", "impacts" };
			config::enm<sound_type> death_sound_type{ sound_type::bell, "impacts", "death sound type" };
			config::val<float> death_sound_volume{ 20.0f, "impacts", "death sound volume" };
			config::str custom_death_sound{ "kill.wav", "impacts", "custom death sound" };

			xui::setting hit_effect{ false, {}, "hit effect", "impacts" };
			config::col hit_effect_color{ { 255, 255, 255, 255 }, "impacts", "hit effect color" };
			config::val<float> hit_effect_duration{ 0.75f, "impacts", "hit effect duration" };
			config::val<float> hit_effect_strength{ 60.0f, "impacts", "hit effect strength" };
			// Animacao de borda (postfx screen_fx): 0 pulse .. 7 flames.
			config::val<int> hit_effect_style{ 0, "impacts", "hit effect style" };
			xui::setting hit_effect_rainbow{ false, {}, "hit effect rainbow", "impacts" };

			// amphs port: kill effects — particle catalog played on the victim on kill.
			// Index 26 (soul fade) is the old "death effect" visual.
			xui::setting kill_effect{ false, {}, "kill effects", "impacts" };
			config::val<int> kill_effect_index{ 26, "impacts", "kill effect index" };
			config::val<float> kill_effect_intensity{ 0.0f, "impacts", "kill effect intensity" };
			xui::setting kill_effect_custom_color{ false, {}, "kill effect custom color", "impacts" };
			config::col kill_effect_color{ { 255, 255, 255, 255 }, "impacts", "kill effect color" };
			// custom effect knobs. motion (soul rise / angel soul): speed scales time
			// (1 = ~4.2 s rise), height the distance, size the sprite. contract
			// (killfx_*): size, density, duration and speed go to CP2/CP3.
			config::val<float> kill_effect_speed{ 1.0f, "impacts", "kill effect speed" };
			config::val<float> kill_effect_height{ 1.0f, "impacts", "kill effect height" };
			config::val<float> kill_effect_size{ 1.0f, "impacts", "kill effect size" };
			config::val<float> kill_effect_density{ 1.0f, "impacts", "kill effect density" };
			config::val<float> kill_effect_duration{ 1.0f, "impacts", "kill effect duration" };

			xui::setting bullet_impact_effect{ false, {}, "bullet impacts", "impacts" };
			config::enm<bullet_impact_type> bullet_impact_effect_type{ bullet_impact_type::overlay, "impacts", "bullet impact type" };
			config::col bullet_impact_effect_fill_color{ { 255, 255, 255, 85 }, "impacts", "bullet impact fill color" };
			config::col bullet_impact_effect_edge_color{ { 255, 255, 255, 255 }, "impacts", "bullet impact edge color" };
			config::col bullet_impact_effect_color_spark{ { 255, 255, 255, 255 }, "impacts", "bullet impact spark color" };
			config::val<float> bullet_impact_effect_duration{ 2.5f, "impacts", "bullet impact duration" };
			xui::setting bullet_impact_effect_glow{ false, {}, "glow", "bullet impacts" };
			config::val<float> bullet_impact_effect_glow_strength{ 1.0f, "bullet impacts", "glow strength" };

			xui::setting bullet_tracers{ false, {}, "bullet tracers", "impacts" };
			config::col bullet_tracer_color{ { 255, 255, 255, 255 }, "impacts", "bullet tracer color" };
			config::val<float> bullet_tracer_duration{ 0.5f, "impacts", "bullet tracer duration" };
			// Particula por estilo (tools/tracerfx): 0 laser .. 9 stars. Ordem persistida.
			config::val<int> bullet_tracer_style{ 0, "impacts", "bullet tracer style" };
			config::val<float> bullet_tracer_width{ 1.0f, "impacts", "bullet tracer width" };

			xui::setting hit_marker{ false, {}, "hit marker", "impacts" };
			config::enm<marker_type> hit_marker_type{ marker_type::classic, "impacts", "hit marker type" };
			config::val<float> hit_marker_duration{ 2.5f, "impacts", "hit marker duration" };
			config::col hit_marker_color{ { 255, 255, 255, 255 }, "impacts", "hit marker color" };
			xui::setting hit_marker_glow{ false, {}, "glow", "hit marker" };
			config::val<float> hit_marker_glow_strength{ 1.0f, "hit marker", "glow strength" };
			// Fortnite-style outline color (kept for back-compat; nao usado pelos sprites)
			config::col hit_marker_fortnite_outline{ { 168, 40, 210, 255 }, "impacts", "hit marker fortnite outline" };
			// quanto o numero sobe ao longo da vida (curva quartica, estilo Fortnite/PluginSense)
			config::val<float> hit_marker_fortnite_rise{ 160.0f, "impacts", "hit marker fortnite rise" };
			// cor do numero em headshot (corpo usa hit_marker_color); tamanho dos digitos
			config::col hit_marker_fortnite_headshot{ { 255, 60, 60, 255 }, "impacts", "hit marker fortnite headshot" };
			config::val<float> hit_marker_fortnite_scale{ 1.0f, "impacts", "hit marker fortnite scale" };
			// junta hits no mesmo alvo dentro de 0.3s num numero so (combo Fortnite)
			xui::setting hit_marker_accumulate{ true, {}, "accumulate damage", "hit marker" };
		} m_impacts{};

		struct removals
		{
			xui::setting crosshair{ false, {}, "remove crosshair", "removals" };
			xui::setting scope{ false, {}, "remove scope", "removals" };
			xui::setting skybox_fog{ false, {}, "remove skybox fog", "removals" };
			xui::setting overhead{ false, {}, "remove overhead", "removals" };
			xui::setting legs{ false, {}, "remove legs", "removals" };
			xui::setting skybox_3d{ false, {}, "remove 3d skybox", "removals" };
			xui::setting recoil{ false, {}, "remove recoil", "removals" };
			xui::setting decals{ false, {}, "remove decals", "removals" };
			xui::setting smoke{ false, {}, "remove smoke", "removals" };
			config::val<float> flash_alpha{ 25.0f, "removals", "flash alpha" };
			// amphs port: first person viewmodel pieces and the map fog.
			xui::setting hands{ false, {}, "remove hands", "removals" };
			xui::setting weapon{ false, {}, "remove weapon", "removals" };
			xui::setting fog{ false, {}, "remove fog", "removals" };
			xui::setting fullbright{ false, {}, "fullbright", "removals" };
			// cor do fullbright (atributo da view; branco = mundo todo aceso por igual)
			config::col fullbright_color{ { 255, 255, 255, 255 }, "removals", "fullbright color" };
		} m_removals{};

		struct camera
		{
			// FOV changer always-on (amphs View section — no master toggle)
			xui::setting change_fov{ false, {}, "custom fov", "camera" };
			config::val<float> fov{ 90.0f, "camera", "fov" };

			// Override Zoom / scoped FOV (0 = off when using override toggle)
			xui::setting scoped_fov_override{ false, {}, "scoped fov override", "camera" };
			config::val<float> scoped_fov{ 0.0f, "camera", "scoped fov" };

			xui::setting thirdperson{ false, { VK_MBUTTON, xui::bind_mode::toggle }, "thirdperson", "camera" };
			config::val<float> thirdperson_distance{ 100.0f, "camera", "thirdperson distance" };
			config::val<float> thirdperson_hull_size{ 12.0f, "camera", "thirdperson hull size" };

			// freecam (Discord 10-09): camera solta pelo mapa (WASD, espaco/ctrl
			// sobe/desce, shift acelera); o player fica parado mirando onde estava
			xui::setting freecam{ false, { 0, xui::bind_mode::toggle }, "freecam", "camera" };
			config::val<float> freecam_speed{ 400.0f, "camera", "freecam speed" };
			// runtime, fora da config: freecam desenhando agora
			bool freecam_live{};
			// camera fora do olho: chams/glow/hat/acessorios do player local valem
			[[nodiscard]] bool external_view( ) const { return thirdperson.value || freecam_live; }

			// override aspect ratio (porte da neverwin): valor em % do aspect nativo da
			// tela (100 = nativo); scaling 0 = horizontal (FOV horizontal segue o aspect,
			// o 4:3 esticado classico), 1 = vertical (mantem o FOV horizontal nativo).
			// O viewmodel FOV e convertido junto.
			xui::setting override_aspect{ false, {}, "override aspect ratio", "camera" };
			config::val<int> aspect_scaling{ 0, "camera", "aspect scaling" };
			config::val<int> aspect_value{ 100, "camera", "aspect value" };
			// legado (aspect absoluto, 1.0 = off): migrado pra aspect_value no 1o frame
			xui::setting change_aspect_ratio{ false, {}, "custom aspect ratio", "camera" };
			config::val<float> aspect_ratio{ 1.0f, "camera", "aspect ratio" };
		} m_camera{};

		// FOV / viewmodel / hand offsets / hand rotation — porte do amphs View panel
		struct viewmodel_adjust
		{
			// Always-on like amphs fov_changer (UI has no master toggle)
			xui::setting enabled{ false, {}, "viewmodel adjust", "viewmodel" };
			config::val<float> offset_x{ 0.0f, "viewmodel", "hand x" }; // F/B
			config::val<float> offset_y{ 0.0f, "viewmodel", "hand y" }; // L/R
			config::val<float> offset_z{ 0.0f, "viewmodel", "hand z" }; // U/D
			config::val<float> fov{ 68.0f, "viewmodel", "viewmodel fov" };

			// Hand Rotation (C_CS2HudModelArms::UpdateAndSetupView)
			xui::setting rotate{ false, {}, "hand rotation", "viewmodel" };
			config::val<float> roll{ 0.0f, "viewmodel", "roll" };
			config::val<float> pitch{ 0.0f, "viewmodel", "pitch" };
			config::val<float> yaw{ 0.0f, "viewmodel", "yaw" };
			// 0=Off, 1=Constant, 2=On Turn
			config::val<int> spin_mode{ 0, "viewmodel", "spin mode" };
			config::val<float> spin_speed{ 180.0f, "viewmodel", "spin speed" };

			// Override Modifiers (neverwin): % de cada parcela do calc do viewmodel,
			// 100 = jogo, 0 = sem, 200 = dobro (in air vai so ate 100)
			xui::setting modifiers{ false, {}, "override modifiers", "viewmodel" };
			config::val<int> bobbing{ 100, "viewmodel", "bobbing" };
			config::val<int> rotation_sway{ 100, "viewmodel", "rotation sway" };
			config::val<int> velocity_sway{ 100, "viewmodel", "velocity sway" };
			config::val<int> in_air_offset{ 100, "viewmodel", "in air offset" };
			config::val<int> lower_weapon{ 100, "viewmodel", "lower weapon" };
			config::val<int> ladder_bob{ 100, "viewmodel", "ladder bob" };
		} m_viewmodel_adjust{};

		// Escala a gravidade dos cadaveres pelo convar client ragdoll_gravity_scale.
		// Valor negativo faz o corpo subir; 1.0 e o padrao do jogo.
		struct ragdoll_gravity
		{
			xui::setting enabled{ false, {}, "ragdoll anti-gravity", "ragdoll" };
			config::val<float> scale{ -0.5f, "misc", "ragdoll gravity" };
		} m_ragdoll_gravity{};

		struct hud
		{
            struct music_cfg {
                xui::setting enabled{false, {}, "music player", "music player"};
                config::val<int> source{0,"music player","source"};
                config::val<float> pos_x{-1.0f, "music player", "pos x"};
                config::val<float> pos_y{-1.0f, "music player", "pos y"};
            } m_music{};
			struct crosshair
			{
				xui::setting enabled{ false, {}, "crosshair overlay", "crosshair" };
				config::val<float> size{ 1.0f, "crosshair", "size" };
				config::val<float> outline{ 1.0f, "crosshair", "outline" };
				config::col color{ { 255, 255, 255, 255 }, "crosshair", "color" };
				config::col outline_color{ { 15, 15, 25, 200 }, "crosshair", "outline color" };
				// Force Crosshair: quando o jogo pede pra ESCONDER o crosshair (mode=1
				// em CCSGO_HudReticle::Apply — faca, granada, C4, defusa etc), forcamos
				// mode=2 pra manter o crosshair NATIVO do player desenhado.
				// Campo novo NO FIM do struct pra nao shiftar offsets dos existentes.
				xui::setting force_crosshair{ false, {}, "force crosshair", "crosshair" };
			} m_crosshair{};

			struct scope
			{
				xui::setting enabled{ false, {}, "scope overlay", "scope overlay" };
				config::val<float> line_length{ 125.0f, "scope overlay", "line length" };
				config::val<float> gap{ 8.0f, "scope overlay", "gap" };
				config::val<float> thickness{ 0.5f, "scope overlay", "thickness" };
				config::val<float> anim_speed{ 10.0f, "scope overlay", "anim speed" };
				config::col color{ { 255, 255, 255, 255 }, "scope overlay", "color" };
				xui::setting fade_in{ false, {}, "fade in", "scope overlay" };

				xui::setting glow{ false, {}, "glow", "scope overlay" };
				config::val<float> glow_strength{ 1.0f, "scope overlay", "glow strength" };

				// 0 = linhas com gap dinamico (spread), 1 = classico (lente redonda +
				// linhas de ponta a ponta) com transparencia ajustavel
				config::val<int> style{ 0, "scope overlay", "style" };
				config::col lens_color{ { 0, 0, 0, 255 }, "scope overlay", "lens color" };
				config::val<float> lens_alpha{ 100.0f, "scope overlay", "lens alpha" };
				config::val<float> lens_size{ 100.0f, "scope overlay", "lens size" };
			} m_scope{};

			struct hat
			{
				enum class hat_type : std::uint8_t { kasa, bucket };

				xui::setting enabled{ false, {}, "hat", "hat" };
				config::enm<hat_type> type{ hat_type::kasa, "hat", "type" };
				config::col color{ { 255, 255, 255, 160 }, "hat", "color" };
				config::col secondary_color{ { 255, 255, 255, 160 }, "hat", "secondary color" };
				xui::setting glow{ false, {}, "glow", "hat" };
				config::val<float> glow_strength{ 1.0f, "hat", "glow strength" };
			} m_hat{};

			// Movement Record ghost inputs: W/A/S/D, jump, duck and PX/JB/EB events.
			struct ghost_keys
			{
				xui::setting enabled{ false, {}, "ghost keys", "ghost keys" };
				// 0 = the local player's keys (always on), 1 = the nearest ghost route.
				config::val<int> source{ 0, "ghost keys", "source" };
				// 0 = always, 1 = a key appears only while pressed.
				config::val<int> visibility{ 0, "ghost keys", "visibility" };
				config::val<float> scale{ 1.0f, "ghost keys", "size" };
				xui::setting rainbow{ false, {}, "ghost keys rainbow", "ghost keys" };
				config::val<float> rainbow_speed{ 1.0f, "ghost keys", "rainbow speed" };
				config::col color{ { 165, 121, 244, 235 }, "ghost keys", "color" };
				config::val<float> background{ 0.35f, "ghost keys", "background" };
				xui::setting events{ true, {}, "ghost keys events", "ghost keys" };
				xui::setting header{ true, {}, "ghost keys header", "ghost keys" };
				config::val<float> pos_x{ -1.0f, "ghost keys", "pos x" };
				config::val<float> pos_y{ -1.0f, "ghost keys", "pos y" };
			} m_ghost_keys{};

			// PX / JB / EB: the local player's pixel surf, jump bug and edge bug.
			struct move_indicators
			{
				xui::setting enabled{ false, {}, "movement indicators", "movement indicators" };
				config::val<float> scale{ 1.0f, "movement indicators", "size" };
				config::val<int> layout{ 0, "movement indicators", "layout" }; // 0 row, 1 column
				// 0 = always, 1 = an indicator appears only when its event happens.
				config::val<int> visibility{ 0, "movement indicators", "visibility" };
				xui::setting rainbow{ false, {}, "movement indicators rainbow", "movement indicators" };
				config::val<float> rainbow_speed{ 1.0f, "movement indicators", "rainbow speed" };
				config::col color{ { 132, 235, 183, 235 }, "movement indicators", "color" };
				config::val<float> background{ 0.35f, "movement indicators", "background" };
				config::val<float> hold{ 0.8f, "movement indicators", "hold" };
				config::val<float> pos_x{ -1.0f, "movement indicators", "pos x" };
				config::val<float> pos_y{ -1.0f, "movement indicators", "pos y" };
			} m_move_indicators{};

			struct velocity
			{
				xui::setting counter{ false, {}, "velocity counter", "velocity hud" };
				xui::setting chart{ false, {}, "velocity chart", "velocity hud" };
                config::val<int> counter_size{1,"velocity hud","counter size"};
				config::col color{ { 165, 121, 244, 230 }, "velocity hud", "color" };
				config::col chart_end_color{ { 102, 215, 164, 230 }, "velocity hud", "chart end color" };
				// 0 = fully transparent (panel, pills and chart draw text/graph only).
				config::val<float> background{ 0.0f, "velocity hud", "background" };
				config::val<float> bottom_offset{ 80.0f, "velocity hud", "bottom offset" };
				config::val<float> chart_width{ 280.0f, "velocity hud", "chart width" };
				config::val<float> chart_height{ 64.0f, "velocity hud", "chart height" };
			} m_velocity{};

			// Estiliza os paineis REAIS da HUD do CS2 via Panorama (game_hud.cpp).
			struct game_hud
			{
				xui::setting enabled{ false, {}, "custom game hud", "custom game hud" };
				config::col color{ { 255, 176, 0, 230 }, "custom game hud", "color" };
				xui::setting rainbow{ false, {}, "custom game hud rainbow", "custom game hud" };
				config::val<float> rainbow_speed{ 1.0f, "custom game hud", "rainbow speed" };
				xui::setting glow{ false, {}, "custom game hud glow", "custom game hud" };
				config::val<float> glow_strength{ 0.6f, "custom game hud", "glow strength" };
				config::val<float> scale{ 1.0f, "custom game hud", "scale" };
				xui::setting classic_layout{ true, {}, "custom game hud classic layout", "custom game hud" };

				// cores por grupo (vida / colete / municao / dinheiro)
				xui::setting separate_colors{ false, {}, "custom game hud separate colors", "custom game hud" };
				config::col health_color{ { 255, 90, 90, 230 }, "custom game hud", "health color" };
				config::col armor_color{ { 110, 175, 255, 230 }, "custom game hud", "armor color" };
				config::col ammo_color{ { 255, 210, 90, 230 }, "custom game hud", "ammo color" };
				config::col money_color{ { 120, 230, 120, 230 }, "custom game hud", "money color" };
				// tambem pinta o resto da HUD que usa a cor do cl_hud_color (radar, killfeed...)
				xui::setting colorize_all{ false, {}, "custom game hud colorize all", "custom game hud" };

				xui::setting rainbow_wave{ true, {}, "custom game hud rainbow wave", "custom game hud" };
				xui::setting custom_glow_color{ false, {}, "custom game hud custom glow color", "custom game hud" };
				config::col glow_color{ { 255, 255, 255, 220 }, "custom game hud", "glow color" };

				// vida/municao baixas piscam em vermelho
				xui::setting low_health{ true, {}, "custom game hud low health", "custom game hud" };
				config::val<int> low_health_threshold{ 25, "custom game hud", "low health threshold" };
				xui::setting low_ammo{ true, {}, "custom game hud low ammo", "custom game hud" };
				config::val<int> low_ammo_threshold{ 25, "custom game hud", "low ammo threshold" };

				config::val<float> opacity{ 1.0f, "custom game hud", "opacity" };
				config::val<float> offset_y{ 0.0f, "custom game hud", "offset y" };
				config::val<float> side_margin{ 40.0f, "custom game hud", "side margin" };

				// kill streak, center logo, health bar, ammo bar, money, radar, killfeed, team counter, weapon selection
				config::bools<9> hide{ { false, false, false, false, false, false, false, false, false }, "custom game hud", "hide" };

				xui::setting team_color{ false, {}, "custom game hud team color", "custom game hud" };
				xui::setting health_gradient{ false, {}, "custom game hud health gradient", "custom game hud" };
				xui::setting damage_flash{ false, {}, "custom game hud damage flash", "custom game hud" };
				xui::setting swap_sides{ false, {}, "custom game hud swap sides", "custom game hud" };
				// health, armor, ammo, chat, alerts, voice, damage indicator, player health bars, bottom gradient
				// 0 = cs2 (restyle da HUD nativa), 1 = scaleform (placas estilo CS:GO antigo, desenho nosso)
				config::val<int> hud_style{ 0, "custom game hud", "hud style" };
				config::bools<9> hide_extra{ { false, false, false, false, false, false, false, false, false }, "custom game hud", "hide extra" };
				// TAB/scoreboard estilo CS:GO (restyle do painel real via Panorama):
				// independente do "custom game hud" (vale com ele ligado ou nao).
				xui::setting csgo_scoreboard{ false, {}, "custom game hud csgo scoreboard", "custom game hud" };
			} m_game_hud{};
		} m_hud{};

		struct post_process
		{
			struct chromatic_aberration
			{
				xui::setting enabled{ false, {}, "chromatic aberration", "post process" };
				config::val<float> intensity{ 0.003f, "post process", "chromatic aberration intensity" };
			} m_chromatic_aberration{};
		} m_post_process{};

		struct dlight
		{
			// Master enable — gates the whole feature. Each mode (local/enemies/
			// teammates) then chooses independently whether it participates.
			xui::setting enabled{ false, {}, "dynamic light", "misc" };
			// Self toggle — default TRUE so users upgrading from the pre-toggle
			// behavior keep their local light when they enable the master row.
			xui::setting self_enabled{ true, {}, "dynamic light local", "misc" };
			// (self color/radius/z_offset kept at top level for backward-compat
			// with configs saved under "dlight" before per-group splits landed.)
			config::col color{ { 255, 255, 255, 255 }, "dlight", "color" };
			config::val<float> radius{ 300.0f, "dlight", "radius" };
			config::val<float> z_offset{ 2.0f, "dlight", "z offset" };

			struct enemies_cfg
			{
				xui::setting enabled{ false, {}, "dynamic light enemies", "misc" };
				config::col color{ { 255, 60, 60, 255 }, "dlight enemies", "color" };
				config::val<float> radius{ 300.0f, "dlight enemies", "radius" };
				config::val<float> z_offset{ 2.0f, "dlight enemies", "z offset" };
			} m_enemies{};

			struct teammates_cfg
			{
				xui::setting enabled{ false, {}, "dynamic light teammates", "misc" };
				config::col color{ { 60, 180, 255, 255 }, "dlight teammates", "color" };
				config::val<float> radius{ 300.0f, "dlight teammates", "radius" };
				config::val<float> z_offset{ 2.0f, "dlight teammates", "z offset" };
			} m_teammates{};
		} m_dlight{};

		// Flashlight (10-13, video primordial): cone de luz saindo da camera,
		// desenhado por shader no meio do frame (world/impl/flashlight.cpp):
		// disco redondo na tela, so nas superficies, some com a distancia.
		// Menu em world > effects, abaixo do dynamic light. Tecla propria.
		struct flashlight_cfg
		{
			xui::setting enabled{ false, {}, "flashlight", "misc" };
			// false = so com arma de fogo (faca/granada/C4 apagam a lanterna)
			xui::setting all_weapons{ false, {}, "flashlight all weapons", "misc" };
			config::col color{ { 255, 244, 214, 255 }, "flashlight", "color" };
			// rainbow: cor gira no matiz (ignora `color`), velocidade em voltas/s
			xui::setting rainbow{ false, {}, "flashlight rainbow", "misc" };
			config::val<float> rainbow_speed{ 0.5f, "flashlight", "rainbow speed" };
			config::val<float> brightness{ 83.0f, "flashlight", "brightness" }; // 1..200 %
			config::val<float> size{ 80.0f, "flashlight", "size" };             // 1..200 % (abertura do cone)
			config::val<float> reach{ 700.0f, "flashlight", "reach" };         // alcance (u); 2x isso = apagado
		} m_flashlight{};

		struct autobuy
		{
			xui::setting enabled{ false, {}, "auto buy", "autobuy" };
			config::val<int> primary_weapon{ 3, "autobuy", "primary weapon" };
			config::val<int> secondary_weapon{ 3, "autobuy", "secondary weapon" };
			xui::setting armor{ false, {}, "armor", "autobuy" };
			xui::setting defuser{ false, {}, "defuser", "autobuy" };
			xui::setting taser{ false, {}, "taser", "autobuy" };
			config::bools<5> grenades{ { true, true, true, false, false }, "autobuy", "grenades" };
		} m_autobuy{};


		xui::setting preserve_killfeed{ false, {}, "preserve killfeed", "misc" };
		xui::setting reveal_radar{ false, {}, "reveal radar", "misc" };
		xui::setting reveal_votes{ false, {}, "reveal votes", "misc" };
		// reveal votes = painel overlay; reveal_votes_chat = print no chat. Independentes.
		xui::setting reveal_votes_chat{ false, {}, "reveal votes chat", "misc" };
		config::val<float> votes_pos_x{ -1.0f, "reveal votes", "pos x" };
		config::val<float> votes_pos_y{ -1.0f, "reveal votes", "pos y" };
		xui::setting disable_game_logs{ false, {}, "disable game logs", "misc" };
		xui::setting auto_accept{ false, {}, "auto accept", "misc" };
		config::val<float> accept_delay{ 0.0f, "misc", "accept delay" };
		// 0 = accept, 1 = accept e sai do lobby logo em seguida
		config::val<int> accept_mode{ 0, "misc", "accept mode" };
		// botao "cancel match" injetado abaixo do ACCEPT no popup de partida
		xui::setting accept_cancel_button{ true, {}, "cancel match button", "misc" };
		xui::setting spec_enemies{ false, {}, "spectate enemies", "misc" };
		// anti afk: sem input real (teclado/mouse) por N segundos, pulsa
		// +forward/+back pelo console pra nao tomar kick por idle
		xui::setting anti_afk{ false, {}, "anti afk", "misc" };
		config::val<float> anti_afk_interval{ 30.0f, "misc", "anti afk interval" };
		// SEM USO: auto sv_cheats virou sempre ativo (other::do_auto_sv_cheats).
		// Mantida so pra nao mexer no layout dos configs salvos.
		xui::setting auto_sv_cheats{ false, {}, "auto sv_cheats", "misc" };
		config::val<int> menu_key{ VK_INSERT, "misc", "menu key" };

		struct watermark_cfg
		{
			xui::setting enabled  { false, {}, "watermark",       "watermark" };
			// posicao normalizada da tela (0..1); negativo = ainda no canto padrao
			config::val<float> pos_x{ -1.0f, "watermark", "pos x" };
			config::val<float> pos_y{ -1.0f, "watermark", "pos y" };
			xui::setting show_fps { false, {}, "show fps",        "watermark" };
			xui::setting show_ping{ false, {}, "show ping",       "watermark" };
			xui::setting show_time{ false, {}, "show time",       "watermark" };
			xui::setting show_user{ false, {}, "show user",       "watermark" };
			xui::setting show_map { false, {}, "show map",        "watermark" };
			xui::setting show_tick{ false, {}, "show tick",       "watermark" };
			xui::setting show_velocity{ false, {}, "show velocity", "watermark" };
			xui::setting show_config{ false, {}, "show config",   "watermark" };
		} m_watermark{};

		struct keybind_list_cfg
		{
			xui::setting enabled{ false, {}, "keybind list", "hud" };
			config::val<float> pos_x{ -1.0f, "keybinds", "pos x" };
			config::val<float> pos_y{ -1.0f, "keybinds", "pos y" };
		} m_keybind_list{};

		struct widgets_cfg
		{
			enum class style : std::uint8_t { modern, classic, neo, glass };

			config::enm<style> widget_style{ style::modern, "widgets", "style" };

			struct glass_cfg
			{
				config::col text_color{ { 255, 255, 255, 255 }, "glass widget", "text color" };
				config::col icon_color{ { 255, 255, 255, 255 }, "glass widget", "icon color" };
				xui::setting per_stat_icon_colors{ false, {}, "per stat icon colors", "glass widget" };
				config::col logo_icon_color{ { 255, 255, 255, 255 }, "glass widget", "logo icon color" };
				config::col fps_icon_color{ { 255, 255, 255, 255 }, "glass widget", "fps icon color" };
				config::col ping_icon_color{ { 255, 255, 255, 255 }, "glass widget", "ping icon color" };
				config::col time_icon_color{ { 255, 255, 255, 255 }, "glass widget", "time icon color" };
				config::col vel_icon_color{ { 255, 255, 255, 255 }, "glass widget", "velocity icon color" };
				config::col warn_text_color{ { 255, 92, 92, 255 }, "glass widget", "warn text color" };
				config::col warn_icon_color{ { 255, 92, 92, 255 }, "glass widget", "warn icon color" };
				config::val<int> ping_warn_threshold{ 80, "glass widget", "ping warn threshold" };
				config::col bg_color{ { 12, 14, 20, 155 }, "glass widget", "background color" };
				config::col shadow_color{ { 0, 0, 0, 255 }, "glass widget", "shadow color" };
				config::col avatar_ring_color{ { 255, 255, 255, 40 }, "glass widget", "avatar ring color" };
				config::val<float> blur_strength{ 1.0f, "glass widget", "blur strength" };
				config::val<float> shadow_strength{ 1.4f, "glass widget", "shadow strength" };
				config::val<float> shadow_spread{ 1.2f, "glass widget", "shadow spread" };
				config::val<float> icon_size{ 15.0f, "glass widget", "icon size" };
				config::val<float> pill_height{ 32.0f, "glass widget", "pill height" };
				config::val<float> section_gap{ 16.0f, "glass widget", "section gap" };
				config::val<float> pad_x{ 14.0f, "glass widget", "padding x" };
				xui::setting show_avatar{ false, {}, "show avatar", "glass widget" };
			} m_glass{};
		} m_widgets{};

		struct server_lagger
		{
			xui::setting enabled{ false, {}, "server lagger", "exploit" };
			config::val<int> mode{ 0, "exploit", "server lagger mode" };
			config::val<int> amount{ 1, "exploit", "server lagger amount" };
		} m_server_lagger{};

		// Aba misc > chicken: pet do CS2 (C_Chicken com dono) e frango de mapa.
		// Tudo local — ninguem mais ve. Indices de grupo casam com
		// features::misc::chicken::group (my pet, other pets, map).
		struct chicken
		{
			struct group
			{
				xui::setting glow{};
				config::col glow_color{};
				esp::chams_layer visible{};
				esp::chams_layer occluded{};
				xui::setting hide{};

				xui::setting name{};
				xui::setting owner{};
				xui::setting stage{};
				xui::setting distance{};
				xui::setting box{};
				xui::setting owner_line{};
				config::col text_color{};      // nome
				config::col owner_color{};
				config::col stage_color{};
				config::col distance_color{};
				config::col box_color{};
				config::col line_color{};
				config::val<float> max_distance{};

				// Texto do ESP: fonte 0 inter, 1 inter bold, 2 pixel; tamanho 0..2
				// (petite/normal/big do rendering::fonts); estilo = xdraw::text_style.
				config::val<int> font{};
				config::val<int> font_size{};
				config::val<int> text_style{};

				explicit group( const std::string& cat, xdraw::color base )
					: glow{ false, {}, "glow", cat }
					, glow_color{ base, cat, "glow color" }
					, hide{ false, {}, "hide", cat }
					, name{ false, {}, "name", cat }
					, owner{ false, {}, "owner", cat }
					, stage{ false, {}, "life stage", cat }
					, distance{ false, {}, "distance", cat }
					, box{ false, {}, "box", cat }
					, owner_line{ false, {}, "owner line", cat }
					, text_color{ { 255, 255, 255, 255 }, cat, "text color" }
					, owner_color{ { 200, 200, 200, 255 }, cat, "owner color" }
					, stage_color{ { 180, 220, 150, 255 }, cat, "stage color" }
					, distance_color{ { 170, 170, 170, 255 }, cat, "distance color" }
					, box_color{ base, cat, "box color" }
					, line_color{ base, cat, "line color" }
					, max_distance{ 150.0f, cat, "max distance" }
					, font{ 0, cat, "font" }
					, font_size{ 0, cat, "font size" }
					, text_style{ 2, cat, "text style" }
				{
					this->visible.init( cat, "chams visible" );
					this->occluded.init( cat, "chams occluded" );
					this->visible.color.value = base;
					this->occluded.color.value = { base.r, base.g, base.b, 120 };
				}
			};

			group m_groups[ 3 ]{
				group{ "chicken - my pet", { 255, 214, 92, 255 } },
				group{ "chicken - other pets", { 120, 190, 255, 255 } },
				group{ "chicken - map", { 255, 255, 255, 255 } }
			};

			// estilo: 0 = so o meu pet, 1 = todos os pets, 2 = todo frango
			xui::setting style{ false, {}, "style changer", "chicken - style" };
			config::val<int> style_target{ 0, "chicken - style", "target" };
			config::val<int> breed{ 0, "chicken - style", "breed" };
			config::val<int> color{ 0, "chicken - style", "color" };
			xui::setting rainbow{ false, {}, "cycle colors", "chicken - style" };
			config::val<float> rainbow_speed{ 1.0f, "chicken - style", "cycle speed" };
			config::val<float> scale{ 1.0f, "chicken - style", "scale" };

			xui::setting accessories{ false, {}, "accessories", "chicken - accessories" };
			config::val<int> hat{ 0, "chicken - accessories", "hat" };
			config::val<int> eyewear{ 0, "chicken - accessories", "eyewear" };
			config::val<float> hat_scale{ 1.0f, "chicken - accessories", "hat scale" };
			config::val<float> hat_height{ 0.0f, "chicken - accessories", "hat height" };

			xui::setting animation{ false, {}, "force animation", "chicken - animation" };
			config::val<int> anim{ 0, "chicken - animation", "animation" };
			xui::setting look_at_me{ false, {}, "look at me", "chicken - animation" };

			xui::setting effect{ false, {}, "pet effect", "chicken - effects" };
			config::val<int> effect_type{ 0, "chicken - effects", "effect type" };
			config::val<float> effect_interval{ 2.0f, "chicken - effects", "effect interval" };

			xui::setting custom_name{ false, {}, "custom name", "chicken - name" };
			config::str name{ "amphs", "chicken - name", "name" };

			// Pet local no inventario (menu principal / popup de crescimento).
			config::val<int> fake_stage{ 3, "chicken - fake pet", "stage" };
			config::val<int> fake_seed{ 1, "chicken - fake pet", "seed" };
			// Frango client-only que te segue na partida (so voce ve).
			xui::setting follower{ false, {}, "pet follows me", "chicken - fake pet" };
			// Distancia (metros) que o seguidor guarda de voce. Parado, ele passeia
			// em volta; "stay put" desliga o passeio (invertido: blank profile zera bool).
			config::val<float> follow_distance{ 2.5f, "chicken - fake pet", "follow distance" };
			xui::setting stay_put{ false, {}, "stay put", "chicken - fake pet" };
			// Racao: quanto tempo o pet fica comendo (s).
			config::val<float> eat_time{ 8.0f, "chicken - food", "eat time" };

			xui::setting hide_all{ false, {}, "hide all chickens", "chicken - misc" };
			xui::setting mute{ false, {}, "mute chickens", "chicken - misc" };
		} m_chicken{};

		// Aba misc > pets > custom pet: pet 3D (features::misc::custom_pet).
		// Indices casam com k_builtin_names / k_mode_names / k_motion_names.
		struct custom_pet
		{
			xui::setting enabled{ false, {}, "custom pet", "pets - custom" };
			config::val<int> source{ 0, "pets - custom", "source" };          // custom_pet::source (fofos, monstros, modelo proprio)
			config::val<int> builtin{ 0, "pets - custom", "pet" };
			config::val<int> monster{ 0, "pets - custom", "monster" };
			config::val<int> color{ 0, "pets - custom", "color" };            // material group c0..c9
			xui::setting rainbow{ false, {}, "cycle colors", "pets - custom" };
			config::val<float> rainbow_speed{ 1.0f, "pets - custom", "cycle speed" };
			config::str model{ "", "pets - custom", "model" };                // caminho .vmdl do engine
			config::val<int> mode{ 0, "pets - custom", "mode" };
			config::val<int> motion{ 0, "pets - custom", "motion" };
			config::val<float> size{ 1.0f, "pets - custom", "size" };
			config::val<float> anim_speed{ 1.0f, "pets - custom", "animation speed" };
			config::val<float> follow_distance{ 1.5f, "pets - custom", "follow distance" };   // m
			config::val<float> orbit_radius{ 1.2f, "pets - custom", "orbit radius" };         // m
			config::val<float> orbit_speed{ 1.0f, "pets - custom", "orbit speed" };
			// blank profile zera xui::setting no init: os que nascem ligados vao invertidos
			xui::setting real_size{ false, {}, "real size", "pets - custom" };
			xui::setting no_shadow{ false, {}, "no shadow", "pets - custom" };
			xui::setting name_tag{ false, {}, "name tag", "pets - custom" };
			config::str name{ "buddy", "pets - custom", "name" };
			config::col name_color{ { 255, 255, 255, 255 }, "pets - custom", "name color" };
		} m_custom_pet{};

		// Performance mode (misc > other). Preset 0 = off: nada muda. Os toggles
		// so valem no preset custom (balanced/max fps usam a tabela fixa em
		// features/misc/impl/performance.cpp). apply_blank_profile zera os bools
		// (zero = desligado), os val<> guardam o default. Prioridade/timer sao
		// opt-in em qualquer preset != off; nenhum preset liga.
		struct performance
		{
			config::val<int> preset{ 0, "performance", "preset" };
			xui::setting postfx_off{ false, {}, "disable amphs postfx", "performance" };
			xui::setting world_fx_off{ false, {}, "pause weather and sky objects", "performance" };
			xui::setting no_3d_skybox{ false, {}, "no 3d skybox", "performance" };
			xui::setting no_decals{ false, {}, "no decals", "performance" };
			xui::setting reduce_shadows{ false, {}, "reduce shadows", "performance" };
			config::val<float> shadow_distance{ 1000.0f, "performance", "shadow distance" };
			xui::setting no_shadows{ false, {}, "no dynamic shadows", "performance" };
			xui::setting low_particles{ false, {}, "low particle detail", "performance" };
			xui::setting fewer_ragdolls{ false, {}, "fewer ragdolls", "performance" };
			config::val<int> ragdoll_limit{ 3, "performance", "ragdoll limit" };
			xui::setting cosmetic_off{ false, {}, "skip ropes and ssao", "performance" };
			xui::setting high_priority{ false, {}, "high process priority", "performance" };
			xui::setting timer_resolution{ false, {}, "1ms timer resolution", "performance" };
			xui::setting show_cost{ false, {}, "show amphs cost", "performance" };
			xui::setting overlay{ false, {}, "performance overlay", "performance" };
		} m_performance{};
	};

	struct movement
	{
        struct recorder {
            xui::setting enabled{true, {}, "enabled", "movement recorder"};
            xui::setting record{false, {VK_F6, xui::bind_mode::hold_on}, "record", "movement recorder"};
            xui::setting stop{false, {VK_F7, xui::bind_mode::hold_on}, "stop", "movement recorder"};
            xui::setting play{false, {VK_F8, xui::bind_mode::hold_on}, "play", "movement recorder"};
            xui::setting cancel{false, {0, xui::bind_mode::hold_on}, "cancel", "movement recorder"};
            xui::setting world{true, {}, "start marker", "movement recorder"};
            xui::setting path{true, {}, "route path", "movement recorder"};
            xui::setting ghost{true, {}, "ghost preview", "movement recorder"};
            xui::setting ghost_all{false, {}, "ghost on all routes", "movement recorder"};
            config::enm<esp::cham_ids> ghost_material{esp::cham_ids::wireframe, "movement recorder", "ghost material"};
            xui::setting ghost_speed_color{true, {}, "ghost speed color", "movement recorder"};
            config::col ghost_color{{145, 158, 244, 235}, "movement recorder", "ghost color"};
            xui::setting ghost_walls{false, {}, "ghost through walls", "movement recorder"};
            // Replay a route's skeleton on the current agent even if it was
            // recorded with another one (shared core bones + rigid extras).
            xui::setting ghost_any_agent{true, {}, "ghost any agent", "movement recorder"};
            config::val<int> ghost_trail{0, "movement recorder", "ghost trail"};
            config::val<float> ghost_trail_gap{0.08f, "movement recorder", "ghost trail spacing"};
            xui::setting camera{false, {}, "camera playback", "movement recorder"};
            xui::setting hide_playing{false, {}, "hide while playing", "movement recorder"};
            xui::setting only_nearby{false, {}, "only nearby", "movement recorder"};
            config::val<float> nearby_radius{512.f, "movement recorder", "nearby radius"};
            config::val<float> start_radius{64.f, "movement recorder", "start radius"};
            // Start marker look: runner icon + acquisition ring.
            config::col marker_color{{206, 150, 255, 240}, "movement recorder", "marker color"};
            xui::setting marker_glow{true, {}, "marker glow", "movement recorder"};
            config::col marker_glow_color{{206, 150, 255, 170}, "movement recorder", "marker glow color"};
            xui::setting marker_rainbow{false, {}, "marker rainbow", "movement recorder"};
            // Toast + screen pill when the player is inside a playable start.
            xui::setting ready_alert{true, {}, "ready alert", "movement recorder"};
            // Off: attack/use pass through during playback (Stop/Cancel binds abort).
            xui::setting stop_on_attack{false, {}, "stop on attack", "movement recorder"};
            // Route path line: 0 speed ramp, 1 custom color, 2 rainbow.
            config::val<int> path_style{0, "movement recorder", "path style"};
            config::col path_color{{206, 150, 255, 200}, "movement recorder", "path color"};
            config::val<float> path_width{1.6f, "movement recorder", "path width"};
            xui::setting path_glow{false, {}, "path glow", "movement recorder"};
            xui::setting path_flow{true, {}, "path flow", "movement recorder"};
        } m_recorder{};
        // Line that follows the local player's feet.
        struct trail {
            xui::setting enabled{false, {}, "enabled", "movement trail"};
            config::col color{{206, 150, 255, 230}, "movement trail", "color"};
            xui::setting rainbow{false, {}, "rainbow", "movement trail"};
            config::val<float> rainbow_speed{1.f, "movement trail", "rainbow speed"};
            config::val<float> length{384.f, "movement trail", "length"};
            config::val<float> lifetime{1.5f, "movement trail", "lifetime"};
            config::val<float> width{2.f, "movement trail", "width"};
            xui::setting glow{true, {}, "glow", "movement trail"};
            // type 1/2: real particles dropped at the feet (tools/playerfx), like the
            // PlayerTrails server plugin. features/movement/player_particles.hpp.
            static constexpr int k_particle_styles{9};
            config::val<int> type{0, "movement trail", "type"};  // 0 line, 1 particles, 2 line + particles
            config::val<int> particle_style{0, "movement trail", "particle style"};
            config::val<float> particle_density{1.f, "movement trail", "particle density"};
            config::val<float> particle_size{1.f, "movement trail", "particle size"};
            config::val<float> particle_spread{1.f, "movement trail", "particle spread"};
            [[nodiscard]] bool draws_line() const { return type.value != 1; }
            [[nodiscard]] bool drops_particles() const { return type.value == 1 || type.value == 2; }
        } m_trail{};
        struct event_feedback {
            xui::setting enabled, chat, sound, visual;
            // Feed on screen, bottom-left: "amphs - edge bug - 401 u/s"
            // (impacts::render_movement_feed).
            // Inverted name: xui::setting is born false in a blank profile.
            xui::setting hide_screen;
            config::enm<misc::impacts::sound_type> sound_type;
            config::val<float> volume;
            config::str custom_sound;
            config::col color;
            config::val<float> duration, strength;
            // Animacao de borda (postfx screen_fx), mesma lista do hit effect.
            config::val<int> style;
            xui::setting rainbow;
            explicit event_feedback(const char* group, int default_style)
                : enabled{false, {}, "enabled", group}, chat{true, {}, "chat", group},
                  sound{false, {}, "sound", group}, visual{false, {}, "visual", group},
                  hide_screen{false, {}, "hide screen log", group},
                  sound_type{misc::impacts::sound_type::bell, group, "sound type"},
                  volume{25.f, group, "volume"}, custom_sound{"hit.wav", group, "custom sound"},
                  color{{132,154,224,255}, group, "color"},
                  duration{.5f, group, "duration"}, strength{30.f, group, "strength"},
                  style{default_style, group, "style"}, rainbow{false, {}, "rainbow", group} {}
        };
        struct event_logs {
            // Estilos padrao diferentes do hit effect (pulse): neon, shockwave, ripple.
            event_feedback pixel{"movement events - pixel surf", 6}, edge{"movement events - edge bug", 1}, jump{"movement events - jump bug", 2};
            // Screen feed block position (normalized, -1 = default bottom-left).
            config::val<float> feed_pos_x{-1.f, "movement events", "feed pos x"};
            config::val<float> feed_pos_y{-1.f, "movement events", "feed pos y"};
            config::val<float> feed_duration{8.f, "movement events", "feed duration"};
            [[nodiscard]] bool any_enabled() const { return pixel.enabled.value || edge.enabled.value || jump.enabled.value; }
        } m_events{};
		xui::setting bhop{ false, {}, "bhop", "movement" };
		// Dropa uma porcentagem dos pulos p/ nao parecer autobhop perfeito
		// (speedhack:convict do VacNet puxa 100% hit rate como feature). 0 = sem
		// drop (comportamento antigo); default 15% deixa a cadeia com saltos
		// atrasados ocasionais ao jeito humano. Clampa 0..50 no uso.
		config::val<int> bhop_miss_chance{ 15, "movement", "bhop miss chance" };
		xui::setting airstrafe{ false, {}, "airstrafe", "movement" };
		// 10-28 port do air strafe da NL (neverwin.dll 0x1801F8670). Sliders com
		// os defaults estaticos da DLL (100/65/50/45). Na NL view angles nasce
		// ligado; aqui todo xui::setting nasce false, entao o strafer trata
		// "nenhum modo marcado" como view angles.
		xui::setting airstrafe_avoid_collisions{ false, {}, "avoid collisions", "movement - airstrafe" };
		xui::setting airstrafe_view_angles{ false, {}, "view angles", "movement - airstrafe" };
		xui::setting airstrafe_movement_keys{ false, {}, "movement keys", "movement - airstrafe" };
		xui::setting airstrafe_only_jump{ false, {}, "only while holding jump", "movement - airstrafe" };
		xui::setting airstrafe_stop_shift{ false, {}, "stop on shift key", "movement - airstrafe" };
		xui::setting airstrafe_stop_release{ false, {}, "stop on key release", "movement - airstrafe" };
		config::val<int> airstrafe_subticks{ 100, "movement - airstrafe", "subticks" };
		config::val<int> airstrafe_turn_speed{ 65, "movement - airstrafe", "turn speed" };
		// 0..201; 201 = "inf" (desliza sempre, sem olhar o angulo da parede).
		config::val<int> airstrafe_corner_distance{ 50, "movement - airstrafe", "corner distance" };
		config::val<int> airstrafe_wall_slide{ 45, "movement - airstrafe", "wall slide" };
		xui::setting pixel_surf{ false, {}, "pixel surf", "movement" };
		// Entry approach strafes for along-wall speed while closing in (pixel_surf_entry.hpp).
		xui::setting pixel_surf_speed_gain{ true, {}, "pixel surf speed gain", "movement" };
		// v23 wall jump assist: on the ground near a surfable wall, jump steers into
		// the face and (up to N commands) waits for contact (pixel_surf_wall_jump.hpp).
		struct { const bool value{ false }; } pixel_surf_wall_jump; // removido do menu 2026-10-04
		config::val<int> pixel_surf_jump_delay{ 16, "movement", "pixel surf max jump delay ticks" };
		// Advanced Pixel Surf (2026-10-13): engine-predicted entry on ledge lips /
		// walls (pixel_hunt.hpp) + ride of lip pins + plan hysteresis + mouse turn.
		// Removido do menu 2026-10-13 (usuario: "nao funciona, muito ruim"); codigo fica inerte.
		struct { const bool value{ false }; } pixel_surf_advanced;
		// Search budget per command in microseconds (no menu; texture bug / advanced use at least 1500).
		config::val<int> pixel_surf_hunt_budget{ 1500, "movement", "pixel surf hunt budget us" };
		// Balls on nearby walls where a pixel surf is viable (pixel_surf_spots.cpp).
		struct { const bool value{ false }; } pixel_surf_spots; // removido do menu 2026-10-04
		config::col pixel_surf_spots_color{ { 132, 235, 183, 235 }, "movement", "pixel surf spots color" };
		config::val<float> pixel_surf_spots_radius{ 300.f, "movement", "pixel surf spots radius" };
        // Texture bug (2026-10-31): wall strafe no ar (impl/texture_bug.cpp) - empurra
        // na parede mais perto no angulo do magic (v.wish = magic < cap 30 do ar).
        // Bind V hold_on (armado = sempre ligado). distance = folga maxima do casco
        // ate a face (1..50 u; o leque a frente alcanca ate 3x).
        xui::setting texture_bug{ false, { 'V', xui::bind_mode::hold_on }, "texture bug", "movement" };
        config::val<float> texture_bug_magic{ 27.866333f, "movement", "texture bug magic" };
        config::val<float> texture_bug_distance{ 5.f, "movement", "texture bug distance" };
        // Optional crouch held for N ticks when the hull first overlaps the wall
        // (FinishDuck/FixPlayerCrouchStuck vector). Default off.
        xui::setting texture_bug_duck{ false, {}, "texture bug duck on overlap", "movement" };
        config::val<int> texture_bug_duck_ticks{ 1, "movement", "texture bug duck ticks" };
        // Push straight into a seam for at most this many ticks before giving up on it.
        config::val<int> texture_bug_push_ticks{ 32, "movement", "texture bug push ticks" };
		xui::setting jumpbug{ false, {}, "jumpbug", "movement" };
		xui::setting fastladder{ false, {}, "fastladder", "movement" };
		xui::setting fireman{ false, {}, "fireman", "movement" };
		xui::setting edgejump{ false, { 'E', xui::bind_mode::hold_on}, "edgejump", "movement" };
		xui::setting edgestop{ false, { 'N', xui::bind_mode::hold_on}, "edgestop", "movement" };
        // One movement policy: enabling Edge Bug enables automatic correction.
        // Only presentation is configurable; obsolete tuning keys are unregistered.
        xui::setting edgebug{ false, {}, "edgebug", "movement" };
        xui::setting edgebug_indicator{ true, {}, "edgebug indicator", "movement" };
        xui::setting edgebug_readout{ true, {}, "edgebug readout", "movement" };
        // Free yaw (2026-10-16): off = the mouse slides the spot along the lip
        // inside its catch window; on = the old fixed spot.
        xui::setting edgebug_lock_spot{ false, {}, "edgebug lock spot", "movement" };
        // Free yaw (2026-11-15): Edge Bug / Pixel Surf / Texture Bug steer the
        // tick with subtick turns (+d at when 0, back at when 1) and the
        // command keeps the mouse yaw, so the body/legs do not twitch to the
        // movement heading. On = the old way (heading in the command angle).
        // Inverted name: xui::setting is born false in a blank profile.
        xui::setting steer_command_yaw{ false, {}, "steer command yaw", "movement" };
        config::val<float> edgebug_pos_x{ -1.f, "edgebug status", "pos x" };
        config::val<float> edgebug_pos_y{ -1.f, "edgebug status", "pos y" };
		xui::setting slowwalk{ false, { 'P', xui::bind_mode::hold_on}, "slowwalk", "movement" };
		config::val<float> slowwalk_speed{ 33.0f, "movement", "slowwalk speed" };
		xui::setting quickstop{ false, {}, "quick stop", "movement" };
		xui::setting slidewalk{ false, {}, "slide walk", "movement" };

		struct test_strafer
		{
			xui::setting enabled{ false, {}, "test strafer", "movement" };
		} m_test_strafer{};

		struct velocity_debug
		{
			xui::setting enabled{ false, {}, "velocity debug", "movement" };
			xui::setting reset_on_land{ false, {}, "reset peak on land", "movement - velocity debug" };
		} m_velocity_debug{};

		// Blockbot: locks onto a nearby player and physically blocks them
		// (blockbot.cpp). Checkbox arms it permanently; the bind (unset by
		// default) ORs on top like every other hold_on movement bind.
		struct blockbot
		{
			xui::setting enabled{ false, { 0, xui::bind_mode::hold_on }, "blockbot", "movement" };
			xui::setting jump_sync{ false, {}, "jump sync", "movement - blockbot" };
			xui::setting ignore_enemies{ false, {}, "ignore enemies", "movement - blockbot" };
			xui::setting ignore_teammates{ false, {}, "ignore teammates", "movement - blockbot" };
			xui::setting draw_target{ true, {}, "draw target", "movement - blockbot" };
			config::col target_color{ { 206, 150, 255, 230 }, "movement - blockbot", "target color" };
			xui::setting draw_grid{ false, {}, "draw grid", "movement - blockbot" };
			xui::setting status{ true, {}, "status", "movement - blockbot" };
			// Normalized screen position (0..1); -1 = default spot. Draggable
			// while the menu is open (rendering::hud_drag).
			config::val<float> pos_x{ -1.f, "blockbot status", "pos x" };
			config::val<float> pos_y{ -1.f, "blockbot status", "pos y" };
		} m_blockbot{};
	};

	struct world
	{
		struct weather
		{
			using weather_type = world_weather::type;

			xui::setting enabled{ false, {}, "particles world", "weather" };
			config::val<float> quantity{ 100.0f, "weather", "quantity" };
			config::val<float> speed{ 1.0f, "weather", "speed" };
			xui::setting collision{ false, {}, "particle collision", "weather" };
			config::enm<weather_type> type{ weather_type::snow, "weather", "type" };
			config::bools<world_weather::effects.size()> effects{ std::initializer_list<bool>{}, "weather", "effects" };
			config::val<bool> selection_initialized{ false, "weather", "selection initialized" };
			void migrate_selection() {
				world_weather::migrate_selection(type.value, selection_initialized.value, effects.values);
			}
			config::col color{ { 255, 255, 255, 144 }, "weather", "color" };
			struct effect_controls {
				config::val<float> quantity{100.0f}, speed{1.0f}, size{1.0f};
				config::col color{xdraw::color{255, 255, 255, 144}};
			};
			std::array<effect_controls, world_weather::effects.size()> per_effect{};
			config::val<bool> controls_initialized{false, "weather", "per effect initialized"};
			int editing_effect{}; // UI storage must outlive the combo overlay.
			weather() {
				for (std::size_t i = 0; i < per_effect.size(); ++i) {
					const auto category = std::string{"weather effect "} + std::to_string(static_cast<unsigned>(world_weather::effects[i].id));
					auto& effect = per_effect[i];
					effect.quantity.reg(category, "quantity");
					effect.speed.reg(category, "speed");
					effect.size.reg(category, "size");
					effect.color.reg(category, "color");
				}
			}
			void migrate_controls() {
				if (controls_initialized.value) return;
				for (auto& effect : per_effect) {
					effect.quantity.value = quantity.value;
					effect.speed.value = speed.value;
					effect.color.value = color.value;
					effect.size.value = 1.0f;
				}
				controls_initialized.value = true;
			}

			xui::setting lightning{false, {}, "lightning", "weather"};
			config::val<float> lightning_frequency{4.0f, "weather", "lightning frequency"};
			// Legacy frequency retained for older profiles; the redesigned effect uses seconds.
			config::val<float> lightning_interval{3.0f, "weather", "lightning interval"};
			config::val<float> lightning_intensity{1.0f, "weather", "lightning intensity"};
			// 0 = natural: gerador procedural do motor (mesma receita do raio do
			// pet/galinha, escalada pro ceu); 1 = classic: o raio v3 de 8 pontos.
			config::val<int> lightning_style{0, "weather", "lightning style"};

			xui::setting fog_enabled{ false, {}, "fog", "weather" };
			config::val<float> fog_density{ 0.5f, "weather", "fog density" };
			config::val<float> fog_anisotropy{ 0.5f, "weather", "fog anisotropy" };
			config::val<float> fog_draw_distance{ 8000.0f, "weather", "fog draw distance" };
			config::col fog_color{ { 255, 255, 255, 255 }, "weather", "fog color" };

			xui::setting wetness{ false, {}, "wetness", "weather" };
			config::val<float> wetness_density{ 1.8f, "weather", "wetness density" };
			config::val<float> wetness_speed{ 0.8f, "weather", "wetness speed" };

			// Frost NATIVO do CS2 (update 2026-11-11; world/impl/frost.cpp): geada
			// em maos/luvas, armas, players e galinhas pelo sistema do proprio jogo
			// (convar r_csgo_frost_force = 1). Cresce ao ar livre em "grow time",
			// derrete debaixo de teto em "melt time"; "indoors" = nunca derrete
			// (hook do teste de ceu). apply_blank_profile zera os bools: zero =
			// desligado / derrete debaixo de teto como no jogo.
			xui::setting frost{ false, {}, "frost", "weather" };
			xui::setting frost_indoors{ false, {}, "frost indoors", "weather" };
			config::val<float> frost_grow_time{ 4.0f, "weather", "frost grow time" };
			config::val<float> frost_melt_time{ 10.0f, "weather", "frost melt time" };

			xui::setting rain_droplets{ false, {}, "rain droplets", "weather" };
			config::val<float> rain_droplets_intensity{ 1.0f, "weather", "rain droplets intensity" };
			config::val<float> rain_droplets_density{ 1.0f, "weather", "rain droplets density" };
			config::val<float> rain_droplets_speed{ 0.35f, "weather", "rain droplets speed" };
			config::val<float> rain_droplets_size{ 1.0f, "weather", "rain droplets size" };
			config::val<float> rain_droplets_fog{ 0.35f, "weather", "rain droplets fog" };
			// 0 = gotas ignoram o movimento; 1 = pulo/queda/flick normais.
			config::val<float> rain_droplets_react{ 1.0f, "weather", "rain droplets react" };

			// Material de VERDADE no chao (world/impl/surface_weather.cpp, desde
			// 2026-10-06; antes era pass de tela no postfx_depth): snow cover troca
			// o material dos pisos pelas texturas de neve do jogo; puddles escurece
			// e alisa o piso (reflexo dos cubemaps do mapa). "amount"/"coverage" =
			// nivel de cobertura (< .25 chao externo, < .5 + telhados/escadas,
			// resto todo piso). sparkle = roughness da neve; "puddles ripple" agora
			// e o "patches" do menu. noise scale ficou sem uso (chave mantida).
			// "auto" liga enquanto o clima de particulas correspondente estiver
			// ativo (puddles: rain OU rain droplets). apply_blank_profile zera
			// bools: zero = desligado.
			xui::setting snow_cover{ false, {}, "snow cover", "weather" };
			xui::setting snow_cover_auto{ false, {}, "snow cover auto", "weather" };
			config::val<float> snow_cover_amount{ 0.6f, "weather", "snow cover amount" };
			config::col snow_cover_color{ { 240, 245, 255, 255 }, "weather", "snow cover color" };
			config::val<float> snow_cover_sparkle{ 0.5f, "weather", "snow cover sparkle" };
			config::val<float> snow_cover_noise_scale{ 1.0f, "weather", "snow cover noise scale" };
			// Neve NATIVA por direcao da face (2026-11-17, mesmo combo do de_cbble
			// nevado: csgo_environment_blend F_BLEND_BY_FACING_DIRECTION_N +
			// g_bSnowLayerN). So em mapa csgo_environment (inferno/ancient/train/
			// italy/cbble...); lightmappedgeneric (dust2/mirage) segue so no chao.
			// Nome invertido: bool nasce false no perfil em branco e o padrao e LIGADO.
			xui::setting snow_cover_tops_off{ false, {}, "snow cover tops off", "weather" };
			// Neve no TOPO de props (folhas, tampas de caixa, beirais, telhados):
			// pass de tela NO MEIO do frame do jogo (postfx_depth.cpp, object
			// snow), antes de particulas/fumaca e da HUD. Desde 10-07 substitui a
			// troca do material inteiro do prop (surface_weather m.objects = false).
			xui::setting snow_on_objects{ false, {}, "snow on objects", "weather" };
			// Neve FUNDA (world/impl/deep_snow.cpp, 2026-10-11): malha 3D gerada da
			// geometria do mapa (traces), desenhada no meio do frame com depth.
			// depth = espessura em cima das coisas (u); ground = no chao andavel;
			// drifts = monte no pe da parede; softness = arredondado/montes;
			// level = 0 dusting .. 4 blizzard, 5 custom (sliders mexidos a mao).
			xui::setting deep_snow{ false, {}, "deep snow", "weather" };
			config::val<int> deep_snow_level{ 2, "weather", "deep snow level" };
			config::val<float> deep_snow_depth{ 8.0f, "weather", "deep snow depth" };
			config::val<float> deep_snow_ground{ 2.0f, "weather", "deep snow ground" };
			config::val<float> deep_snow_drifts{ 0.6f, "weather", "deep snow drifts" };
			config::val<float> deep_snow_softness{ 0.6f, "weather", "deep snow softness" };
			config::val<float> deep_snow_distance{ 3072.0f, "weather", "deep snow distance" };

			xui::setting puddles{ false, {}, "puddles", "weather" };
			xui::setting puddles_auto{ false, {}, "puddles auto", "weather" };
			// Chaves novas (antes "puddles amount"/"puddles reflection", 0.5/0.8):
			// os valores antigos cobriam o chao inteiro; config salva cai no padrao novo.
			config::val<float> puddles_amount{ 0.3f, "weather", "puddles coverage" };
			config::val<float> puddles_reflection{ 0.5f, "weather", "puddles reflectivity" };
			config::val<float> puddles_ripple{ 0.6f, "weather", "puddles ripple" };
			// Debug da profundidade: so interno (AMPHS_DEPTH_DEBUG_VIEW em postfx_depth.cpp).

			xui::setting wind{ false, {}, "wind", "weather" };
			config::val<float> wind_strength{ 3.0f, "weather", "wind strength" };
			config::val<float> wind_direction{ 0.0f, "weather", "wind direction" };
			config::val<float> wind_turbulence{ 1.0f, "weather", "wind turbulence" };

			// Chuva com impacto (2026-10-07, tools/rainfx): rain_fx_v3 = a chuva de
			// sempre + filhos que nascem onde cada gota morre (respingo + gotinhas,
			// anel no chao) e nevoa baixa perto do player; CP5 = (splash, ripples,
			// mist), 0..2, 0 = camada desligada. Som = loops do proprio CS2 (exterior
			// / interior debaixo de teto) via rain_audio. apply_blank_profile zera os
			// xui::setting: amounts/volumes sao val (sobrevivem).
			xui::setting rain_fx{ false, {}, "rain effects", "weather" };
			config::val<float> rain_splash{ 1.0f, "weather", "rain splash" };
			config::val<float> rain_ripples{ 1.0f, "weather", "rain ripples" };
			config::val<float> rain_mist{ 0.6f, "weather", "rain mist" };
			// Chuva v4 (2026-10-28, desenho da neverwin): quantity/speed/size do
			// particles world viram density/gravidade/espessura; center bias puxa
			// a taxa dos aneis de fora (450..1350 u) pro de dentro; glow = 2a camada
			// aditiva na cor (alpha = forca) em gota, respingo e anel.
			config::val<float> rain_center_bias{ 35.0f, "weather", "rain center bias" };
			config::val<float> rain_max_tilt{ 80.0f, "weather", "rain max tilt" };
			xui::setting rain_glow{ false, {}, "rain glow", "weather" };
			config::col rain_glow_color{ { 150, 190, 255, 110 }, "weather", "rain glow color" };
			xui::setting rain_sound{ false, {}, "rain sound", "weather" };
			config::val<float> rain_sound_volume{ 60.0f, "weather", "rain sound volume" };
			xui::setting thunder_sound{ false, {}, "thunder sound", "weather" };
			config::val<float> thunder_sound_volume{ 80.0f, "weather", "thunder sound volume" };
		} m_weather{};

		// SO PRA MIGRACAO (2026-10-06): o "jump / land effects" separado virou
		// parte do sound esp (esp > enemies > sound esp: "jump / land" + "style").
		// finalize_binds le estas chaves antigas e zera; nada mais usa.
		struct jump_fx_legacy
		{
			xui::setting enabled{ false, {}, "jump / land effects", "jump fx" };
			// 0 shockwave ring, 1 double ring, 2 dust burst, 3 sparks (= sound style - 1)
			config::val<int> style{ 0, "jump fx", "style" };
			xui::setting speed_color{ false, {}, "color by speed", "jump fx" };
		} m_jump_fx_legacy{};

		// Blood color (world > effects, features/world/blood_color.hpp): troca o
		// sangue de impacto (csblood: spray, nevoa, gotas e decals no chao/parede)
		// pelas copias recoloraveis de tools/bloodfx. Desligado (zero do blank
		// profile) = sangue vermelho vanilla, nada e trocado. Chaves:
		//   "blood.blood color", "blood.mode", "blood.color", "blood.rainbow speed".
		struct blood
		{
			// ordem = combo do menu (indice persistido); neon = set aditivo "_n"
			enum mode_id : int { custom, neon, rainbow, black, white, k_mode_count };

			xui::setting enabled{ false, {}, "blood color", "blood" };
			config::val<int> mode{ 0, "blood", "mode" };
			config::col color{ { 70, 200, 255, 255 }, "blood", "color" };
			config::val<float> rainbow_speed{ 1.0f, "blood", "rainbow speed" };
		} m_blood{};

		// Sky objects (world > scene, features/world/sky_objects.hpp): camadas
		// de ceu feitas de particulas (uma por camada ligada). Estado zero =
		// tudo desligado (o blank profile zera os xui::setting); cor e valores
		// sao col/val e mantem os defaults. Chaves:
		//   "sky objects.preset", "sky objects.distance",
		//   "sky objects.sky <nome>" (checkbox da camada),
		//   "sky objects <key>.color|density|speed|height|size".
		// Nunca copiar um layer (o xui::setting registra `this`).
		struct sky_objects
		{
			struct layer
			{
				layer( ) = default;
				layer( const layer& ) = delete;
				layer& operator=( const layer& ) = delete;

				xui::setting enabled{};
				config::col color{};
				config::val<float> density{ 1.0f };
				config::val<float> speed{ 1.0f };
				// domo: deslocamento vertical (u); objeto: elevacao (graus)
				config::val<float> height{};
				config::val<float> size{ 1.0f };
			};

			// Checkbox mestre ("sky objects.sky objects"): liga o conjunto; as
			// camadas guardam o proprio on/off. Blank profile = desligado.
			xui::setting enabled{ false, {}, "sky objects", "sky objects" };
			// 0 = custom. O menu escreve os valores do preset nas camadas
			// quando o combo muda (world_sky::presets).
			config::val<int> preset{ 0, "sky objects", "preset" };
			// Raio do domo / distancia dos objetos SO quando a view nao tem far
			// plane finito; com far, o runtime usa 85% dele (atras do mapa).
			config::val<float> distance{ world_sky::k_distance_default, "sky objects", "distance" };
			std::array<layer, world_sky::k_layer_count> layers{};

			sky_objects( )
			{
				for ( std::size_t i = 0; i < layers.size( ); ++i )
				{
					const auto& d = world_sky::layers[ i ];
					const auto category = std::string{ "sky objects " } + d.key;
					auto& l = layers[ i ];
					// xui::setting: chave montada no config::initialize a partir
					// de category/name (ainda na init estatica aqui).
					l.enabled.name = std::string{ "sky " } + d.name;
					l.enabled.category = "sky objects";
					l.color.value = xdraw::color{ d.r, d.g, d.b, d.a };
					l.density.value = d.density;
					l.speed.value = d.speed;
					l.height.value = d.height;
					l.size.value = d.size;
					l.color.reg( category, "color" );
					l.density.reg( category, "density" );
					l.speed.reg( category, "speed" );
					l.height.reg( category, "height" );
					l.size.reg( category, "size" );
				}
			}
		} m_sky_objects{};

		struct scene
		{
			struct skyboxing
			{
				xui::setting custom_skybox{ false, {}, "skybox material", "scene" };
				config::val<int> selected_skybox{ 0, "scene", "selected skybox" };

				xui::setting animated_skybox{ false, {}, "animated skybox", "scene" };
				config::val<int> selected_anim_skybox{ 0, "scene", "selected anim skybox" };
				config::val<float> anim_skybox_fps{ 30.0f, "scene", "anim skybox fps" };
				config::val<float> anim_skybox_scale{ 1.0f, "scene", "anim skybox scale" };
				config::val<float> anim_skybox_rotation_x{ 0.0f, "scene", "anim skybox rotation x" };
				config::val<float> anim_skybox_rotation_y{ 0.0f, "scene", "anim skybox rotation y" };
				config::val<float> anim_skybox_rotation_z{ 0.0f, "scene", "anim skybox rotation z" };
				config::val<float> anim_skybox_intensity{ 1.0f, "scene", "anim skybox intensity" };
				config::col anim_skybox_primary_color{ { 255, 255, 255, 255 }, "scene", "anim skybox primary color" };

				// Carrega 1 a cada N quadros. Cada quadro e um cubemap inteiro
				// residente (um set 512² de 120 quadros = 240 MB de VRAM), entao
				// isto e o unico controle de memoria que nao exige recompilar
				// asset. O fps efetivo e dividido junto, entao a duracao do ciclo
				// e o sentido do movimento nao mudam — so a suavidade.
				// Legacy profile compatibility; no longer exposed in the menu.
				// Playback now uses every frame regardless of this saved value.
				config::val<int> anim_skybox_stride{ 1, "scene", "anim skybox stride" };

				// Toca 0->N->0 em vez de 0->N. Dobra a duracao do ciclo para o
				// mesmo numero de quadros. So fica bom se a animacao for
				// reversivel (nuvem, nebulosa); com movimento direcional a volta
				// parece fita rebobinando.
				xui::setting anim_skybox_pingpong{ false, {}, "anim skybox ping-pong", "scene" };

				// Sky chams: domo client-side em volta da camera desenhado so com um
				// cham (estatico ou preset animado do pack). Tamanho = raio em unidades:
				// geometria do mapa mais longe que isso fica atras do domo.
				xui::setting sky_chams{ false, {}, "sky chams", "scene" };
				config::enm<esp::cham_ids> sky_chams_material{ esp::cham_ids::flow, "scene", "sky chams material" };
				config::col sky_chams_color{ { 255, 255, 255, 255 }, "scene", "sky chams color" };
				config::val<float> sky_chams_size{ 8000.0f, "scene", "sky chams size" };
				config::val<float> sky_chams_height{ 0.0f, "scene", "sky chams height" };

				// Shader sky (features/world/sky_shader.hpp): ceu procedural por shader
				// HLSL (packs no formato Starline: embutidos + %APPDATA%\amphs.club\sky)
				// no lugar do ceu do mapa. Pack salvo pelo id do json; sliders do pack
				// em "values" ("pack:param=valor,...;") pra sobreviver a troca de pack.
				xui::setting shader_sky{ false, {}, "shader sky", "scene" };
				config::str shader_sky_pack{ "amphs_skies", "scene", "shader sky pack" };
				config::str shader_sky_values{ "", "scene", "shader sky values" };
				config::val<int> shader_sky_quality{ 0, "scene", "shader sky quality" };       // 0 realtime, 1 cached (cubemap)
				config::val<int> shader_sky_resolution{ 0, "scene", "shader sky resolution" }; // 0 do pack, 1 256, 2 512, 3 1024, 4 2048
				config::val<float> shader_sky_rate{ 30.0f, "scene", "shader sky rate" };       // cached: atualizacoes/s (0 = parado)
				config::val<int> shader_sky_path{ 0, "scene", "shader sky path" };             // legado: ignorado (so ceu do mapa desde 10-09)
				config::val<float> shader_sky_brightness{ 1.0f, "scene", "shader sky brightness" };
				config::val<float> shader_sky_speed{ 1.0f, "scene", "shader sky speed" };
				config::val<float> shader_sky_rotation{ 0.0f, "scene", "shader sky rotation" };
				config::val<float> shader_sky_tilt{ 0.0f, "scene", "shader sky tilt" };
				config::val<float> shader_sky_spin{ 0.0f, "scene", "shader sky spin" };
				config::col shader_sky_primary{ { 255, 255, 255, 255 }, "scene", "shader sky primary" };     // branco/branco = cor original
				config::col shader_sky_secondary{ { 255, 255, 255, 255 }, "scene", "shader sky secondary" };

				// live sky (sky_shader + sky_prelude.hlsli amphs_live_*): camadas por cima do
				// ceu do shader sky (nuvens, tempestade, sol/lua, aurora, efeitos). Fica no
				// popup "custom skies" (custom_color) e so vale com ele ligado (live_on).
				// Cores de nuvem/astro = cloud_color/sun_color (as mesmas do tint do mapa);
				// skybox_color tinge o gradiente. Shader sky desligado = base vira o
				// gradiente live_sky_top/bottom. Toggles sao xui::setting (nascem false no
				// perfil em branco); numeros guardam o default.
				xui::setting live_sky{ false, {}, "live sky", "scene" };
				config::col live_sky_top{ { 18, 28, 58, 255 }, "scene", "live sky top" };
				config::col live_sky_bottom{ { 92, 110, 150, 255 }, "scene", "live sky bottom" };

				xui::setting live_clouds{ false, {}, "live clouds", "scene" };
				config::val<int> live_cloud_style{ 0, "scene", "live cloud style" };            // 0 puffy, 1 wispy, 2 layered
				config::val<float> live_cloud_opacity{ 1.0f, "scene", "live cloud opacity" };
				config::val<float> live_cloud_cover{ 0.45f, "scene", "live cloud cover" };
				config::val<float> live_cloud_speed{ 1.0f, "scene", "live cloud speed" };
				config::val<float> live_cloud_drift{ 45.0f, "scene", "live cloud drift" };      // graus
				config::val<float> live_cloud_size{ 1.0f, "scene", "live cloud size" };
				config::val<float> live_cloud_softness{ 0.35f, "scene", "live cloud softness" };
				config::val<float> live_cloud_brightness{ 1.0f, "scene", "live cloud brightness" };
				config::val<float> live_cloud_horizon{ 0.3f, "scene", "live cloud horizon" };   // fade no horizonte

				xui::setting live_storm{ false, {}, "live storm", "scene" };
				xui::setting live_storm_bolts{ false, {}, "live storm bolts", "scene" };
				config::val<float> live_storm_darkness{ 0.6f, "scene", "live storm darkness" };
				config::val<float> live_storm_flashes{ 0.4f, "scene", "live storm flashes" };   // por segundo
				config::val<float> live_storm_power{ 1.0f, "scene", "live storm power" };

				xui::setting live_orb{ false, {}, "live orb", "scene" };
				config::val<int> live_orb_style{ 0, "scene", "live orb style" };                // 0 sun, 1 moon, 2 ringed planet
				config::val<float> live_orb_size{ 1.0f, "scene", "live orb size" };
				config::val<float> live_orb_height{ 35.0f, "scene", "live orb height" };        // graus
				config::val<float> live_orb_direction{ 120.0f, "scene", "live orb direction" }; // graus
				config::val<float> live_orb_glow{ 0.6f, "scene", "live orb glow" };
				config::val<float> live_orb_brightness{ 6.0f, "scene", "live orb brightness" };
				config::val<float> live_orb_phase{ 0.5f, "scene", "live orb phase" };           // lua: 0 nova, 0.5 cheia
				// 0 = no lugar da luz real do mapa (sombras batem), 1 = custom (height/direction)
				config::val<int> live_orb_position{ 0, "scene", "live orb position" };
				// custom: a luz real do mapa (sombras) segue o astro (scene.cpp patch_sun_light)
				xui::setting live_orb_shadows{ false, {}, "live orb shadows", "scene" };

				xui::setting live_aurora{ false, {}, "live aurora", "scene" };
				config::col live_aurora_color_a{ { 50, 255, 150, 255 }, "scene", "live aurora color a" };
				config::col live_aurora_color_b{ { 157, 70, 255, 255 }, "scene", "live aurora color b" };
				config::val<float> live_aurora_strength{ 1.0f, "scene", "live aurora strength" };
				config::val<float> live_aurora_speed{ 1.0f, "scene", "live aurora speed" };
				config::val<float> live_aurora_height{ 1.0f, "scene", "live aurora height" };
				config::val<float> live_aurora_wave{ 1.0f, "scene", "live aurora wave" };

				xui::setting live_meteors{ false, {}, "live meteors", "scene" };
				config::val<float> live_meteor_rate{ 0.5f, "scene", "live meteor rate" };        // por segundo
				xui::setting live_stars{ false, {}, "live stars", "scene" };
				config::val<float> live_stars_amount{ 0.6f, "scene", "live stars amount" };
				xui::setting live_horizon{ false, {}, "live horizon", "scene" };
				config::col live_horizon_color{ { 255, 140, 80, 255 }, "scene", "live horizon color" };
				config::val<float> live_horizon_glow{ 1.0f, "scene", "live horizon glow" };
				config::val<float> live_haze{ 0.0f, "scene", "live haze" };
				xui::setting live_rainbow{ false, {}, "live rainbow", "scene" };
				config::val<float> live_rainbow_strength{ 0.6f, "scene", "live rainbow strength" };

				xui::setting custom_color{ false, {}, "skybox color", "scene" };
				config::col skybox_color{ { 255, 255, 255, 255 }, "scene", "skybox color value" };
				config::col cloud_color{ { 255, 255, 255, 0 }, "scene", "cloud color" };
				config::col sun_color{ { 255, 255, 255, 255 }, "scene", "sun color" };

				// live sky efetivo: camadas so com o "custom skies" ligado
				[[nodiscard]] bool live_on( ) const { return custom_color.value && live_sky.value; }
				// astro custom puxando a luz do mapa junto
				[[nodiscard]] bool live_orb_drives_light( ) const
				{
					return live_on( ) && live_orb.value && live_orb_position.value == 1 && live_orb_shadows.value;
				}
			};

			skyboxing skybox{};

			xui::setting lighting{ false, {}, "lighting", "scene" };
			config::col lighting_color{ { 255, 255, 255, 255 }, "scene", "lighting color" };
			config::val<float> lighting_intensity{ 0.85f, "scene", "lighting intensity" };
			config::vec3 lighting_rotation{ { -0.9f, 0.3f, 0.2f }, "scene", "lighting rotation" };

			// Sun direction (amphs port): the renderer ignores the light entity's
			// angles, the direction lives in the scene light object that the light
			// binner re-reads every frame. Height is the pitch the maps use
			// (positive = sun coming down), direction is the yaw it comes from.
			xui::setting sun_direction{ false, {}, "sun direction", "scene" };
			config::val<float> sun_yaw{ 0.0f, "scene", "sun direction yaw" };
			config::val<float> sun_height{ 60.0f, "scene", "sun direction height" };

			xui::setting world_setting{ false, {}, "world color", "scene" };
			config::col world_color{ { 255, 255, 255, 255 }, "scene", "world color value" };
			// Nightmode (porte neverwin): multiplica mundo/props pela cor, escurece
			// ceu/nuvens, apaga o sol e trava a exposicao (scene.cpp / exposure.cpp)
			xui::setting nightmode{ false, {}, "nightmode", "scene" };
			config::col nightmode_color{ { 64, 68, 92, 255 }, "scene", "nightmode color" };

			// porte do amphs antigo: troca o MATERIAL do mundo por um cham solido
			// (props via material swap no batch draw; paredes/chao agregados = cor
			// solida no lightdata, material la nao e trocavel)
			xui::setting world_chams{ false, {}, "world chams", "scene" };
			config::enm<esp::cham_ids> world_chams_material{ esp::cham_ids::flat, "scene", "world chams material" };
			config::col world_chams_color{ { 255, 0, 0, 255 }, "scene", "world chams color" };
			// replace = troca o material (comportamento original); tint = mantem
			// o material do mapa e so escreve a cor da primitiva (COLOR0), entao
			// alpha-test/blend/decal continuam funcionando.
			// none = mapa original, so o overlay (world_chams_overlay) por cima.
			enum class chams_mode : std::uint8_t { replace, tint, none };
			config::enm<chams_mode> world_chams_mode{ chams_mode::replace, "scene", "world chams mode" };
			// Overlay: segundo draw das mesmas primitivas com outro material (glow,
			// outlines, wireframe...) por cima do resultado do world chams, igual a
			// layer overlay dos player chams. Segue as categorias abaixo.
			xui::setting world_chams_overlay{ false, {}, "world chams overlay", "scene" };
			config::enm<esp::cham_ids> world_chams_overlay_material{ esp::cham_ids::glow, "scene", "world chams overlay material" };
			config::col world_chams_overlay_color{ { 255, 255, 255, 175 }, "scene", "world chams overlay color" };
			// No modo replace, quais categorias recebem a troca de material. As
			// desligadas caem no tint. Defaults = so o que nao quebra visualmente
			// (foliage perde o alpha-test, vidro/agua vira bloco, decal z-fighta).
			xui::setting world_chams_cat_world{ true, {}, "world chams brushes", "scene" };
			xui::setting world_chams_cat_props{ true, {}, "world chams props", "scene" };
			xui::setting world_chams_cat_blend{ true, {}, "world chams blends", "scene" };
			xui::setting world_chams_cat_foliage{ false, {}, "world chams foliage", "scene" };
			xui::setting world_chams_cat_glass{ false, {}, "world chams glass", "scene" };
			xui::setting world_chams_cat_decals{ false, {}, "world chams decals", "scene" };
			// Hue cycle: gira o H da cor configurada no tempo (S/V ficam). Nao
			// cria material — so muda a cor escrita na primitiva.
			xui::setting world_chams_hue_cycle{ false, {}, "world chams hue cycle", "scene" };
			config::val<float> world_chams_hue_speed{ 30.0f, "scene", "world chams hue speed" };
			// 0 = todos os materiais no mesmo hue; 1 = cada material com um
			// deslocamento proprio ao longo do espectro inteiro.
			config::val<float> world_chams_hue_spread{ 0.0f, "scene", "world chams hue spread" };
			// Console: lista material visto mas nao pintado (e por que).
			xui::setting world_chams_debug{ false, {}, "world chams debug log", "scene" };

			// Transparencia dos objetos penetraveis (props estaticos = materiais
			// /models/ do mapa: caixas, barris, portas, carros). O material do prop
			// e trocado por um clone TRANSLUCIDO do proprio material (texturas
			// preservadas, get_or_create_clone) e o alpha vai na cor da primitiva.
			// Paredes/chao agregados nao tem material trocavel e ficam opacos.
			xui::setting prop_transparency{ false, {}, "prop transparency", "scene" };
			config::val<float> prop_alpha{ 45.0f, "scene", "prop transparency alpha" };
			// 0 = material original (a layer Fade aplica a opacidade por instancia,
			// igual ao prop fade do motor), 1 = clone translucido, 2 = clone fosco com
			// g_flOpacityScale. Em teste 10-14.
			config::val<int> prop_material_mode{ 0, "scene", "prop transparency material" };

			// World theme (features/world/world_theme.hpp, 2026-10-14): troca as
			// texturas do mapa (chao e parede) pelas de um tema (world_theme_table.hpp)
			// no MATERIAL de verdade, mesmo pipeline de clone do snow cover. index =
			// posicao na tabela (so cresce); apply = 0 chao, 1 chao + paredes, 2 +
			// props; scale multiplica o tiling; tint/brightness multiplicam a cor.
			xui::setting world_theme{ false, {}, "world theme", "scene" };
			config::val<int> world_theme_index{ 0, "scene", "world theme index" };
			config::val<int> world_theme_apply{ 1, "scene", "world theme apply" };
			config::val<float> world_theme_scale{ 1.0f, "scene", "world theme scale" };
			config::val<float> world_theme_brightness{ 1.0f, "scene", "world theme brightness" };
			config::col world_theme_tint{ { 255, 255, 255, 255 }, "scene", "world theme tint" };
			// 10-14 lote 2: mode 0 = tema pronto, 1 = custom (floor/wall = indice em
			// k_surfaces, escolhidos a mao); random = sorteia um tema a cada mapa.
			config::val<int> world_theme_mode{ 0, "scene", "world theme mode" };
			config::val<int> world_theme_floor{ 0, "scene", "world theme floor surface" };
			config::val<int> world_theme_wall{ 1, "scene", "world theme wall surface" };
			xui::setting world_theme_random{ false, {}, "world theme random each map", "scene" };

			xui::setting bloom{ false, {}, "bloom", "scene" };
			config::val<float> bloom_value{ 2.0f, "scene", "bloom value" };

			xui::setting gamma{ false, {}, "gamma", "scene" };
			config::val<float> gamma_value{ 2.2f, "scene", "gamma value" };

			// Time of day (features/world/time_of_day.hpp): 0 off, 1 dawn, 2 noon,
			// 3 sunset, 4 night, 5 midnight, 6 cycle. Off = 0 de proposito (o
			// apply_blank_profile nao zera config::val, mas o estado "nada
			// ligado" tem que ser o zero). Camada aplicada por cima de sky/world
			// color, lighting, sun direction, fog e bloom — nunca escreve neles.
			config::val<int> time_of_day{ 0, "scene", "time of day" };
			config::val<float> time_of_day_strength{ 1.0f, "scene", "time of day strength" };
			config::val<float> time_of_day_transition{ 2.0f, "scene", "time of day transition" };
			config::val<float> time_of_day_day_length{ 10.0f, "scene", "time of day day length" };
			config::val<float> time_of_day_start_hour{ 6.0f, "scene", "time of day start hour" };

			// Exposure lock (features/world/exposure.hpp): trava a auto-exposicao
			// do post processing volume da camera em base * fator. Sem isso o
			// tonemap compensa qualquer escurecimento e a "noite" fica lavada.
			xui::setting exposure{ false, {}, "exposure", "scene" };
			config::val<float> exposure_value{ 1.0f, "scene", "exposure value" };

			// Night lights (features/world/night_lights.hpp): luminarias do mapa
			// acendem como luz dinamica do motor. mode 0 = auto (acende conforme o
			// time of day / world color escurece o mapa), 1 = sempre. "fill
			// lights" = acende tambem as luzes do mapa SEM lampada perto (interior).
			xui::setting night_lights{ false, {}, "night lights", "scene" };
			config::val<int> night_lights_mode{ 0, "scene", "night lights mode" };
			config::val<float> night_lights_brightness{ 1.0f, "scene", "night lights brightness" };
			config::val<float> night_lights_range{ 1.0f, "scene", "night lights range" };
			config::val<int> night_lights_count{ 16, "scene", "night lights count" };
			config::val<float> night_lights_flicker{ 0.3f, "scene", "night lights flicker" };
			config::val<float> night_lights_glow{ 1.0f, "scene", "night lights lamp glow" };
			config::col night_lights_color{ { 255, 166, 88, 255 }, "scene", "night lights color" };
			xui::setting night_lights_fill{ false, {}, "night lights fill lights", "scene" };

			// Atmosphere (features/world/atmosphere.hpp): combo que escreve um
			// conjunto de settings de ceu/luz/clima/postfx de uma vez. 0 = off
			// (o menu desfaz pro estado de antes do primeiro preset da sessao).
			config::val<int> atmosphere{ 0, "scene", "atmosphere" };

			xui::setting dof{ false, {}, "depth of field", "scene" };
			config::val<float> dof_near_blurry{ 0.0f, "scene", "dof near blurry" };
			config::val<float> dof_near_crisp{ 5.0f, "scene", "dof near crisp" };
			config::val<float> dof_far_crisp{ 600.0f, "scene", "dof far crisp" };
			config::val<float> dof_far_blurry{ 1400.0f, "scene", "dof far blurry" };

			xui::setting ambient{ false, {}, "ambient", "scene" };
			config::col ambient_color{ { 255, 255, 255, 255 }, "scene", "ambient color" };
			config::val<float> ambient_intensity{ 1.1f, "scene", "ambient intensity" };

			// PostFX (port do amphs — pos-processo D3D11 no Present).
			// Motion Blur = acumulacao exponencial do backbuffer.
			// Chromatic Aberration = deslocamento radial R/B (ReShade-style).
			xui::setting motion_blur{ false, {}, "motion blur", "scene" };
			xui::setting god_rays{ false, {}, "god rays", "scene" };
			xui::setting god_rays_include_hud{ false, {}, "god rays include HUD", "scene" };
			config::val<float> god_rays_intensity{ 1.0f, "scene", "god rays intensity" };
			config::val<float> god_rays_length{ 0.65f, "scene", "god rays length" };
			config::val<float> god_rays_decay{ 0.96f, "scene", "god rays decay" };
			config::val<float> god_rays_threshold{ 0.65f, "scene", "god rays threshold" };
			config::col god_rays_color{ { 255, 244, 220, 255 }, "scene", "god rays color" };
			config::val<float> motion_blur_amount{ 0.55f, "scene", "motion blur amount" };

			xui::setting chromatic_aberration{ false, {}, "chromatic aberration", "scene" };
			config::val<float> chromatic_aberration_amount{ 1.0f, "scene", "chromatic aberration amount" };
			config::val<float> chromatic_aberration_falloff{ 0.65f, "scene", "chromatic aberration edge focus" };

			// PostFX "looks" (postfx.cpp, fullscreen pass cada um, ordem na apply()).
			// Night vision: luma -> fosforo, ganho, glow, grao animado, ocular.
			// "include HUD" = HUD vira fonte do glow (mesmo esquema do god rays).
			xui::setting nvg{ false, {}, "night vision", "scene" };
			xui::setting nvg_include_hud{ false, {}, "night vision include HUD", "scene" };
			config::col nvg_color{ { 120, 255, 140, 255 }, "scene", "night vision color" };
			config::val<float> nvg_gain{ 1.4f, "scene", "night vision gain" };
			config::val<float> nvg_vignette{ 0.7f, "scene", "night vision vignette" };
			config::val<float> nvg_grain{ 0.35f, "scene", "night vision grain" };
			config::val<float> nvg_glow{ 0.6f, "scene", "night vision glow" };

			// Thermal: luma -> paleta de calor (0 white hot, 1 black hot, 2 ironbow).
			// Chams flat BRANCO em player = "quente"; hot players forca a cor
			// primaria do chams de player pra branco enquanto ligado.
			xui::setting thermal{ false, {}, "thermal", "scene" };
			config::val<int> thermal_palette{ 2, "scene", "thermal palette" };
			config::val<float> thermal_blur{ 0.6f, "scene", "thermal blur" };
			config::val<float> thermal_grain{ 0.15f, "scene", "thermal grain" };
			xui::setting thermal_hot_players{ true, {}, "thermal hot players", "scene" };

			// Retro / CRT: pixelizacao, scanlines, barril (fora = preto), mascara RGB.
			xui::setting crt{ false, {}, "retro crt", "scene" };
			config::val<int> crt_pixel_size{ 3, "scene", "crt pixel size" };
			config::val<float> crt_scanlines{ 0.45f, "scene", "crt scanlines" };
			config::val<int> crt_scanline_count{ 240, "scene", "crt scanline count" };
			config::val<float> crt_curvature{ 0.12f, "scene", "crt curvature" };
			xui::setting crt_rgb_mask{ true, {}, "crt rgb mask", "scene" };
			config::val<float> crt_chroma{ 0.4f, "scene", "crt chroma split" };
			config::val<float> crt_vignette{ 0.35f, "scene", "crt vignette" };

			// Psychedelic (postfx): chroma animado, matiz girando, onda, caleidoscopio.
			xui::setting psychedelic{ false, {}, "psychedelic", "scene" };
			config::val<float> psychedelic_chroma{ 1.5f, "scene", "psychedelic chroma strength" };
			config::val<float> psychedelic_chroma_speed{ 1.0f, "scene", "psychedelic chroma speed" };
			xui::setting psychedelic_swirl{ false, {}, "psychedelic swirl", "scene" };
			config::val<float> psychedelic_hue_speed{ 0.15f, "scene", "psychedelic hue speed" };
			xui::setting psychedelic_wave{ false, {}, "psychedelic wave", "scene" };
			config::val<float> psychedelic_wave_amp{ 0.01f, "scene", "psychedelic wave amplitude" };
			config::val<float> psychedelic_wave_freq{ 10.0f, "scene", "psychedelic wave frequency" };
			xui::setting psychedelic_kaleido{ false, {}, "psychedelic kaleidoscope", "scene" };
			config::val<int> psychedelic_kaleido_segments{ 6, "scene", "psychedelic kaleidoscope segments" };

			// Color grading procedural (sem LUT). Preset: 0 cinematic, 1 noir,
			// 2 anime, 3 vintage, 4 cold, 5 custom (sliders abaixo).
			xui::setting color_grading{ false, {}, "color grading", "scene" };
			config::val<int> color_grading_preset{ 0, "scene", "color grading preset" };
			config::val<float> grade_exposure{ 0.0f, "scene", "grade exposure" };
			config::val<float> grade_contrast{ 1.0f, "scene", "grade contrast" };
			config::val<float> grade_saturation{ 1.0f, "scene", "grade saturation" };
			config::val<float> grade_temperature{ 0.0f, "scene", "grade temperature" };
			config::val<float> grade_tint{ 0.0f, "scene", "grade tint" };
			config::val<float> grade_shadows{ 0.0f, "scene", "grade shadows" };
			config::val<float> grade_highlights{ 0.0f, "scene", "grade highlights" };
			config::val<float> grade_split{ 0.0f, "scene", "grade teal orange" };
			config::val<float> grade_glow{ 0.0f, "scene", "grade glow" };

			xui::setting film_grain{ false, {}, "film grain", "scene" };
			config::val<float> film_grain_intensity{ 0.3f, "scene", "film grain intensity" };
			config::val<float> film_grain_size{ 1.5f, "scene", "film grain size" };
			xui::setting film_grain_animated{ true, {}, "film grain animated", "scene" };

			xui::setting vignette{ false, {}, "vignette", "scene" };
			config::val<float> vignette_strength{ 0.6f, "scene", "vignette strength" };
			config::val<float> vignette_radius{ 0.55f, "scene", "vignette radius" };
			config::val<float> vignette_softness{ 0.5f, "scene", "vignette softness" };
			config::col vignette_color{ { 0, 0, 0, 255 }, "scene", "vignette color" };

			// Graphics enhancer / "modo grafico" (postfx_ps_gfx*.hlsl): so qualidade de
			// imagem — ssao, sharpen (CAS), clarity, bloom, vibrance. Cor, contraste e
			// vinheta ficam no color grading / vignette. Checkbox zera no blank profile;
			// modo: 0 hd, 1 cinematic, 2 vivid, 3 custom (sliders gfx_*).
			xui::setting graphics{ false, {}, "graphics", "scene" };
			config::val<int> graphics_mode{ 0, "scene", "graphics mode" };
			config::val<float> graphics_strength{ 1.0f, "scene", "graphics strength" };
			config::val<float> gfx_sharpen{ 0.4f, "scene", "graphics sharpen" };
			config::val<float> gfx_clarity{ 0.25f, "scene", "graphics clarity" };
			config::val<float> gfx_vibrance{ 0.3f, "scene", "graphics vibrance" };
			config::val<float> gfx_bloom{ 0.15f, "scene", "graphics bloom" };
			// SSAO (postfx_ps_gfx_ao*, precisa do postfx_depth): intensidade 0..1.5
			// (0 = nem pede captura de profundidade), raio em unidades do mundo.
			config::val<float> gfx_ssao{ 0.6f, "scene", "graphics ssao" };
			config::val<float> gfx_ssao_radius{ 48.0f, "scene", "graphics ssao radius" };
			// SO PRA MIGRACAO de config antiga (finalize_binds le e zera; nada mais
			// usa). Mesmas chaves de antes: "graphics preset" (0 off, 1 hd .. 4
			// custom) e o "sharpen" solto do pass do grade (+ "sharpen strength").
			config::val<int> legacy_graphics_preset{ 0, "scene", "graphics preset" };
			xui::setting legacy_sharpen{ false, {}, "sharpen", "scene" };
			config::val<float> legacy_sharpen_strength{ 0.5f, "scene", "sharpen strength" };

			// Kill shockwave (postfx): onda radial saindo do inimigo morto + mundo
			// dessaturado por um instante; o inimigo (mascara pelos ossos) fica colorido.
			xui::setting kill_shockwave{ false, {}, "kill shockwave", "scene" };
			config::val<float> kill_shockwave_strength{ 1.0f, "scene", "kill shockwave strength" };
			config::val<float> kill_shockwave_duration{ 0.6f, "scene", "kill shockwave duration" };
			xui::setting kill_shockwave_desaturate{ true, {}, "kill shockwave desaturate", "scene" };
			config::val<float> kill_shockwave_desaturate_amount{ 1.0f, "scene", "kill shockwave desaturate amount" };
			xui::setting kill_shockwave_keep_enemy{ true, {}, "kill shockwave keep enemy color", "scene" };
			config::col kill_shockwave_color{ { 190, 150, 255, 255 }, "scene", "kill shockwave color" };
		} m_scene{};
	};

	inline combat g_combat{};
	inline esp g_esp{};
	inline shader_tunes g_shader_tunes{};
	inline changer g_changer{};
	inline misc g_misc{};
	inline movement g_movement{};
	inline world g_world{};

	inline void finalize_binds( )
	{
		// Configs antigas guardavam o master ("chams"/"ragdoll chams"/...) ligado com as
		// layers desligadas; o menu novo so tem toggles por layer (gate = any()), entao o
		// master true era ignorado no load e a feature voltava desligada. Migra master
		// ligado -> primary layer e zera o master pra saves futuros ficarem limpos.
		const auto migrate_legacy_chams = [ ]( esp::chams_config& c )
		{
			if ( c.enabled.value && !c.any( ) )
			{
				c.primary.enabled.value = true;
			}

			c.enabled.value = false;
		};

		auto& ch = g_esp.m_player.m_chams;

		for ( auto* c : { &ch.enemy, &ch.enemy_ragdoll, &ch.team, &ch.team_ragdoll, &ch.local, &ch.local_ragdoll, &ch.backtrack, &ch.onshot } )
		{
			migrate_legacy_chams( *c );
		}

		migrate_legacy_chams( g_esp.m_viewmodel.weapon );
		migrate_legacy_chams( g_esp.m_viewmodel.arms );
        for(auto* cfg : {&g_esp.m_viewmodel.weapon,&g_esp.m_viewmodel.arms}) {
            if(!cfg->primary.enabled.value && cfg->secondary.enabled.value) {
                cfg->primary.enabled.value=true;
                cfg->primary.enabled.armed=cfg->secondary.enabled.armed;
                cfg->primary.enabled.bind=cfg->secondary.enabled.bind;
                cfg->primary.color.value=cfg->secondary.color.value;
                cfg->primary.material.value=esp::to_visible_cham(cfg->secondary.material.value);
            }
            cfg->secondary.enabled.value=false;
            cfg->secondary.enabled.armed=false;
            cfg->secondary.enabled.bind={};
        }

		// Modo grafico (2026-10-06): o combo "graphics preset" (0 off, 1 hd .. 4
		// custom) virou checkbox "graphics" + "graphics mode" (0 hd .. 3 custom),
		// e o "sharpen" solto (pass do grade) virou o CAS do modo grafico. Roda
		// depois de todo load; zera os legados, entao o proximo save ja sai limpo.
		auto& sc = g_world.m_scene;
		if ( sc.legacy_graphics_preset.value > 0 )
		{
			sc.graphics.value = true;
			sc.graphics_mode.value = std::clamp( sc.legacy_graphics_preset.value - 1, 0, 3 );
		}
		sc.legacy_graphics_preset.value = 0;
		// Sharpen antigo sem modo grafico: custom so com sharpen (resto em 0 =
		// mesmo look de antes). Com modo grafico ligado, o CAS dele ja cobre.
		if ( sc.legacy_sharpen.value && !sc.graphics.value )
		{
			sc.graphics.value = true;
			sc.graphics_mode.value = 3;
			sc.graphics_strength.value = 1.0f;
			const float strength = sc.legacy_sharpen_strength.value;
			sc.gfx_sharpen.value = std::isfinite( strength ) ? std::clamp( strength, 0.0f, 1.0f ) : 0.5f;
			sc.gfx_clarity.value = sc.gfx_vibrance.value = sc.gfx_bloom.value = sc.gfx_ssao.value = 0.0f;
		}
		sc.legacy_sharpen.value = false;
		sc.legacy_sharpen.armed = false;
		sc.legacy_sharpen.bind = {};

		// Jump / land effects (2026-10-06) virou evento do sound esp. Config
		// antiga com ele ligado: liga "jump / land" do sound esp com o estilo
		// equivalente (o "style" do sound vale pra todo evento; so troca se
		// ainda estiver no classic). Nao liga o sound esp em si.
		auto& jl = g_world.m_jump_fx_legacy;
		auto& snd = g_esp.m_player.m_sound;
		if ( jl.enabled.value || jl.enabled.armed )
		{
			snd.jump_land.value = true;
			if ( snd.style.value == esp::player::sound_esp::classic )
				snd.style.value = std::clamp( jl.style.value, 0, 3 ) + 1;
			if ( jl.speed_color.value )
				snd.speed_color.value = true;
		}
		jl.enabled.value = false;
		jl.enabled.armed = false;
		jl.enabled.bind = {};
		jl.style.value = 0;
		jl.speed_color.value = false;
		jl.speed_color.armed = false;
		jl.speed_color.bind = {};
	}

} // namespace settings

