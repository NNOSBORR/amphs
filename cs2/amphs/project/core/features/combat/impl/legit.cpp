#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/random/random.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/combat/humanize/humanize.hpp>
#include <core/features/combat/humanize/humanizer.hpp>
#include <core/features/esp/player_visibility.hpp>
#include <protection/game_addresses.hpp>

// Impl do helper declarado em settings.hpp (settings::combat::legitbot). O
// legitbot e nested em `struct combat`, por isso precisa do nome qualificado
// completo aqui fora. Fica neste arquivo porque legitbot vem ANTES de misc no
// header, e precisamos de `g_misc.safe_mode` pra decidir se aplica os clamps.
settings::combat::legitbot::weapon_group
settings::combat::legitbot::effective_group( std::uint32_t weapon_type ) const
{
	auto out = this->get_group( weapon_type );
	if ( !::settings::g_misc.safe_mode.value )
	{
		return out;
	}

	if ( out.fov.value > k_safe_max_fov )              out.fov.value = k_safe_max_fov;
	if ( out.fov_units.value > k_safe_max_fov_units )  out.fov_units.value = k_safe_max_fov_units;
	if ( out.smooth.value < k_safe_min_smooth )        out.smooth.value = k_safe_min_smooth;
	out.aim_type.value = k_safe_aim_type;
	out.closest_hitbox.value = false;
	out.mouse_override.value = true;
	if ( out.trigger_delay.value < k_safe_min_trigger_delay )
		out.trigger_delay.value = k_safe_min_trigger_delay;
	if ( out.trigger_visible_delay.value < k_safe_min_trigger_visible_delay )
		out.trigger_visible_delay.value = k_safe_min_trigger_visible_delay;
	if ( out.trigger_hitchance.value > k_safe_max_trigger_hitchance )
		out.trigger_hitchance.value = k_safe_max_trigger_hitchance;
	if ( out.trigger_min_accuracy.value < k_safe_min_trigger_min_accuracy )
		out.trigger_min_accuracy.value = k_safe_min_trigger_min_accuracy;
	if ( out.switch_delay.value < k_safe_min_switch_delay )
		out.switch_delay.value = k_safe_min_switch_delay;
	if ( out.aim_curve.value < k_safe_min_aim_curve )
		out.aim_curve.value = k_safe_min_aim_curve;
	out.trigger_flick_guard.value = true;
	out.damage_override.value = false;
	out.trigger_damage_override.value = false;

	// Clamps v3 (10-10 pos tooltip clean): trigger seed/burst/flick tambem
	// perigosos. Teto no seed strength + silent fov + burst + flick speed;
	// floor no flick settle. Valores salvos do user ficam intactos; so o
	// caminho de uso e clampado.
	// v4 (10-10 noite, pos VACNet cooldown com safe mode on): seed trigger E
	// silent correction DESLIGADOS INTEIROS. Clamp em strength/silent_fov nao
	// bastou — seed trigger e silent aim via spread prediction, pattern
	// server-side (inaccuracy_seed casando com HS sem mouse delta correspondente)
	// e detectado pela VACNet mesmo com strength baixo. Caminho semi-legit sem
	// seed = aim puro + trigger com visible delay humano, perfil nao-robo.
	out.give_me_your_seed.value = false;
	out.trigger_seed_silent.value = false;
	if ( out.trigger_seed_strength.value > k_safe_max_trigger_seed_strength )
		out.trigger_seed_strength.value = k_safe_max_trigger_seed_strength;
	if ( out.trigger_seed_silent_fov.value > k_safe_max_trigger_seed_silent_fov )
		out.trigger_seed_silent_fov.value = k_safe_max_trigger_seed_silent_fov;
	if ( out.trigger_burst.value > k_safe_max_trigger_burst )
		out.trigger_burst.value = k_safe_max_trigger_burst;
	if ( out.trigger_flick_settle.value < k_safe_min_trigger_flick_settle )
		out.trigger_flick_settle.value = k_safe_min_trigger_flick_settle;
	if ( out.trigger_flick_speed.value > k_safe_max_trigger_flick_speed )
		out.trigger_flick_speed.value = k_safe_max_trigger_flick_speed;

	// Body-aim: aim e trigger NAO podem usar head/arms/legs. Peito+stomach so.
	// hitboxes layout em weapon_group: {head, chest, stomach, arms, legs} (5).
	// trigger_hitboxes mesma ordem (legacy). trigger_hitgroups layout:
	// {head, neck, chest, stomach, pelvis, arms, legs} (7).
	// Atribuicao elemento a elemento porque `values` e C array e nao aceita
	// list-init pos declaracao.
	if ( k_safe_body_aim )
	{
		out.hitboxes.values[ 0 ] = false; // head
		out.hitboxes.values[ 1 ] = true;  // chest
		out.hitboxes.values[ 2 ] = true;  // stomach
		out.hitboxes.values[ 3 ] = false; // arms
		out.hitboxes.values[ 4 ] = false; // legs
		out.trigger_hitboxes.values[ 0 ] = false;
		out.trigger_hitboxes.values[ 1 ] = true;
		out.trigger_hitboxes.values[ 2 ] = true;
		out.trigger_hitboxes.values[ 3 ] = false;
		out.trigger_hitboxes.values[ 4 ] = false;
		out.trigger_hitgroups.values[ 0 ] = false; // head
		out.trigger_hitgroups.values[ 1 ] = false; // neck
		out.trigger_hitgroups.values[ 2 ] = true;  // chest
		out.trigger_hitgroups.values[ 3 ] = true;  // stomach
		out.trigger_hitgroups.values[ 4 ] = true;  // pelvis
		out.trigger_hitgroups.values[ 5 ] = false; // arms
		out.trigger_hitgroups.values[ 6 ] = false; // legs
	}

	return out;
}

namespace features::combat {

	namespace {

		// pixels por unidade de tangente na tela. O fov do CViewSetup e o
		// HORIZONTAL de 4:3 (90): em 16:9 a tela abre mais (~106) e a conta com
		// a largura saia ~33% maior. Pela altura serve pra qualquer aspecto
		// (inclusive 4:3 esticado)
		float screen_focal( )
		{
			const auto [screen_w, screen_h] = xdraw::viewport_size( );

			// 10-31: focal tirado da propria view-projection (linha y = P11 x eixo up
			// da camera). O fov do CViewSetup (view+0x18) nao acompanhava o zoom do
			// scope: no AWP o circulo saia 2,25x (9x no 2o zoom) menor que a area
			// real do aim - "puxa antes da bolinha"
			if ( systems::g_view.has_camera( ) )
			{
				const auto m = systems::g_view.matrix( );
				const auto row_y = std::sqrtf( m[ 1 ][ 0 ] * m[ 1 ][ 0 ] + m[ 1 ][ 1 ] * m[ 1 ][ 1 ] + m[ 1 ][ 2 ] * m[ 1 ][ 2 ] );
				const auto row_w = std::sqrtf( m[ 3 ][ 0 ] * m[ 3 ][ 0 ] + m[ 3 ][ 1 ] * m[ 3 ][ 1 ] + m[ 3 ][ 2 ] * m[ 3 ][ 2 ] );
				if ( std::isfinite( row_y ) && std::isfinite( row_w ) && row_y > 1e-4f && row_w > 1e-4f )
				{
					return static_cast< float >( screen_h ) * 0.5f * row_y / row_w;
				}
			}

			const auto tan_half = std::tanf( math::helpers::deg_to_rad( std::clamp( systems::g_view.fov( ), 1.0f, 170.0f ) ) * 0.5f );
			return ( static_cast< float >( screen_h ) * 0.5f ) / std::fmaxf( tan_half * 0.75f, 1e-3f );
		}

		// O engine nao tem hitgroup de pelvis: hitgroup_from_hitbox manda o
		// hitbox 2 (pelvis, ordem padrao do CS2: head, neck, pelvis, stomach,
		// chest...) para stomach (3). Por isso pelvis e separado pelo indice
		// do HITBOX, nao pelo hitgroup.
		constexpr int k_pelvis_hitbox{ 2 };

		// hitgroup do engine -> indice do multicombo "trigger hitgroups"
		// (head, neck, chest, stomach, pelvis, arms, legs).
		// apply_blank_profile zera o bools no init: nada marcado = todos
		// permitidos. Migracao: novo todo desmarcado + legado `trigger_hitboxes`
		// com algo marcado = usa o legado (head->head+neck, stomach->stomach+pelvis).
		bool trigger_hitgroup_allowed( const settings::combat::legitbot::weapon_group& config, int hitgroup, int hitbox )
		{
			int idx{ -1 };
			switch ( hitgroup )
			{
			case 1: idx = 0; break;
			case 8: idx = 1; break;
			case 2: idx = 2; break;
			case 3: idx = hitbox == k_pelvis_hitbox ? 4 : 3; break;
			case 4: case 5: idx = 5; break;
			case 6: case 7: idx = 6; break;
			default: break;
			}

			if ( idx < 0 )
			{
				return false;
			}

			auto any_new{ false };
			for ( const auto v : config.trigger_hitgroups.values )
			{
				any_new = any_new || v;
			}

			if ( any_new )
			{
				return config.trigger_hitgroups.values[ static_cast< std::size_t >( idx ) ];
			}

			auto any_legacy{ false };
			for ( const auto v : config.trigger_hitboxes.values )
			{
				any_legacy = any_legacy || v;
			}

			if ( any_legacy )
			{
				// novo indice -> legado (head, chest, stomach, arms, legs)
				static constexpr int k_legacy[ 7 ]{ 0, 0, 1, 2, 2, 3, 4 };
				return config.trigger_hitboxes.values[ static_cast< std::size_t >( k_legacy[ idx ] ) ];
			}

			return true;
		}

	} // namespace

	void legit::on_create_move( systems::input::usercmd* cmd )
	{
		// flag do comando anterior ja foi lido pelo autostop (roda antes do legit)
		this->m_should_stop = false;

		// Humanizacao: session_state + perception_gate + aim_physics config.
		// Sempre chamado, mas internamente respeita os toggles do settings.
		humanize::begin_cmd( g_shared.ctx( ).current_tick, g_shared.ctx( ).current_time );

		// R8 do trigger: so o caminho do revolver devolve a contagem; qualquer
		// return antes dele (morto, recarga, disabler, troca de arma) solta o ciclo
		const auto cock_ticks = std::exchange( this->m_trigger_cock_ticks, 0 );
		// tick em que o R8 dispara com o gatilho puxado (estado predito pelo
		// comando anterior); lido aqui, antes do simulate deste comando
		this->m_trigger_r8_ready_tick = 0;
		if ( const auto off = SCHEMA( "C_CSWeaponBase", "m_nPostponeFireReadyTicks"_hash ); off && g_shared.ctx( ).valid && g_shared.ctx( ).weapon )
		{
			this->m_trigger_r8_ready_tick = memory::read<int>( g_shared.ctx( ).weapon + off );
		}
		this->m_trigger_r8_clip = g_shared.ctx( ).valid && g_shared.ctx( ).weapon
			? memory::read<int>( g_shared.ctx( ).weapon + SCHEMA( "C_BasePlayerWeapon", "m_iClip1"_hash ) )
			: -1;

		// accuracy crouch: apply_triggerbot pede o agachamento e este guard
		// resolve no FIM do comando (qualquer return), como o duck_edge do
		// edgebug: passo de subtick na transicao + mascara enquanto segura (so a
		// mascara nao agacha). Depois do tiro segura ate m_trigger_duck_until.
		struct trigger_duck_guard
		{
			systems::input::usercmd* cmd{};
			legit* self{};

			void edge( bool pressed ) const
			{
				const auto base = cmd->csgo_user_cmd.mutable_base( );
				if ( !base )
				{
					return;
				}
				const auto step = systems::g_input.acquire_subtick_step( base->mutable_subtick_moves( ) );
				if ( !step )
				{
					return;
				}
				step->set_button( cstypes::command_buttons::in_duck );
				step->set_pressed( pressed );
				step->set_when( 0.0f );
				step->set_yaw_delta( 0.0f );
				step->set_analog_forward_delta( 0.0f );
				step->set_analog_left_delta( 0.0f );
			}

			~trigger_duck_guard( )
			{
				if ( !cmd )
				{
					return;
				}

				const auto now = g_shared.ctx( ).current_time;
				const auto want = self->m_trigger_duck_want
					|| ( self->m_trigger_duck_held && now >= 0.0f && now < self->m_trigger_duck_until );
				const auto user_held = ( cmd->buttons.value & cstypes::command_buttons::in_duck ) != 0;

				if ( want && !user_held )
				{
					if ( !self->m_trigger_duck_held )
					{
						edge( true );
						cmd->buttons.value_changed |= cstypes::command_buttons::in_duck;
					}
					cmd->buttons.value |= cstypes::command_buttons::in_duck;
					self->m_trigger_duck_held = true;
				}
				else
				{
					// nunca fabrica soltura por cima de um agachamento do jogador
					if ( self->m_trigger_duck_held && !user_held )
					{
						edge( false );
						cmd->buttons.value_changed |= cstypes::command_buttons::in_duck;
					}
					self->m_trigger_duck_held = false;
				}
				self->m_trigger_duck_want = false;
			}
		} trigger_duck{ cmd, this };

		// auto scope apertou IN_ATTACK2 no comando anterior: marca a soltura
		// como borda, senao o servidor ve o botao "preso"
		if ( this->m_trigger_scope_pressed )
		{
			this->m_trigger_scope_pressed = false;
			if ( !( cmd->buttons.value & cstypes::command_buttons::in_second_attack ) )
			{
				cmd->buttons.value_changed |= cstypes::command_buttons::in_second_attack;
			}
		}

		// sem arma valida nao ha skeleton do backtrack do trigger (faca, morto...)
		this->m_trigger_bt_visual_ticks.store( 0, std::memory_order_relaxed );
		// idem alvo do visualize hitboxes (find_target republica logo abaixo)
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			this->m_vis_pawn = 0;
		}

		auto& ctx = g_shared.ctx( );
		if ( !ctx.valid )
		{
			this->m_mo_have_prev = false;
			return;
		}

		if ( ctx.weapon_type < cstypes::weapon_type::pistol || ctx.weapon_type > cstypes::weapon_type::lmg )
		{
			this->m_mo_have_prev = false;
			return;
		}

		// Safe mode: effective_group devolve copia com clamps anti-VACNet quando
		// o toggle legitbot.safe_mode esta ligado (settings.hpp). Sem o toggle,
		// cai no comportamento antigo (copia 1:1 do grupo salvo).
		const auto config = settings::g_combat.m_legitbot.effective_group( ctx.weapon_type );
		// skeleton do backtrack do trigger (overlay do ESP le na thread de render)
		this->m_trigger_bt_visual_ticks.store( config.trigger_backtrack.value && config.trigger_backtrack_skeleton.value ? legit::trigger_backtrack_ticks( config ) : 0, std::memory_order_relaxed );
		const auto view_angles = systems::g_input.get_view_angles( );
		const auto local = systems::g_local.get( );
		const auto aim_punch = g_shared.get_aim_punch( local.pawn );

		this->m_cached_view_angles = view_angles;
		this->m_cached_aim_punch = aim_punch;

		// visualize recoil: um ponto por tiro (m_iShotsFired subiu). Original = view do
		// 1o tiro + punch (o spray sem compensar); compensado = view + punch atual
		if ( config.visualize_recoil.value )
		{
			const auto shots = memory::read<int>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_iShotsFired"_hash ) );
			if ( shots <= 0 )
			{
				this->m_recoil_prev_shots = 0;
			}
			else if ( shots > this->m_recoil_prev_shots )
			{
				if ( this->m_recoil_prev_shots == 0 )
				{
					this->m_recoil_spray_start = view_angles;
				}

				auto original = math::vector3{ this->m_recoil_spray_start.x + aim_punch.x, this->m_recoil_spray_start.y + aim_punch.y, 0.0f };
				auto compensated = math::vector3{ view_angles.x + aim_punch.x, view_angles.y + aim_punch.y, 0.0f };
				math::helpers::normalize_angles( original );
				math::helpers::normalize_angles( compensated );

				const std::scoped_lock lock( this->m_vis_mutex );
				auto& mark = this->m_vis_recoil[ static_cast< std::size_t >( this->m_vis_recoil_next ) ];
				mark = { original, compensated, hclock::now( ), shots };
				this->m_vis_recoil_next = ( this->m_vis_recoil_next + 1 ) % static_cast< int >( this->m_vis_recoil.size( ) );
				this->m_recoil_prev_shots = shots;
			}
		}

		// visualize fov: circulo no alvo do aim (tick anterior) se o ponto dele
		// esta visivel; senao no inimigo visivel mais perto da mira. Atras da
		// parede nao desenha no player
		if ( config.visualize_fov.value )
		{
			const auto eye = g_shared.get_interpolated_shoot_position( local.pawn, false );
			std::uintptr_t prev_pawn{};
			math::vector3 prev_point{};
			{
				const std::scoped_lock lock( this->m_vis_mutex );
				prev_pawn = this->m_vis_lock_pawn; // m_vis_pawn ja foi zerado neste tick
				prev_point = this->m_vis_point;
			}

			math::vector3 fov_center{};
			if ( config.aimbot.value && prev_pawn && prev_point.length_sqr( ) >= 1.0f )
			{
				const auto tr = systems::g_tracing.trace( eye, prev_point, local.pawn );
				if ( features::esp::player_visibility::trace_visible( tr.hit_entity, prev_pawn, tr.fraction, tr.all_solid ) )
				{
					fov_center = prev_point;
				}
			}
			if ( fov_center.length_sqr( ) < 1.0f )
			{
				this->vis_closest_enemy( config, false, &fov_center, &eye );
			}

			const std::scoped_lock lock( this->m_vis_mutex );
			this->m_vis_fov_center = fov_center;
		}
		else
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			this->m_vis_fov_center = {};
		}

		if ( config.standalone_rcs.value )
		{
			this->update_standalone_rcs( view_angles, aim_punch, config, !config.aimbot.value, local );
		}

		this->update_mouse_override( view_angles, config );
		this->update_flick_speed( view_angles );
		this->apply_automatic_weapons( cmd, local );

		this->m_target = {};

		// disablers (flashed / no ar) cortam aimbot e triggerbot
		const auto in_air = ( memory::read<std::uint32_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) ) & cstypes::entity_flags::on_ground ) == 0;
		// flashed: corta acima do flash threshold (0 = qualquer flash, 100 = nunca)
		const auto flash_blocks = config.disablers.values[ 0 ] && config.flash_threshold.value < 100
			&& this->flash_amount( local ) > this->randomize( static_cast< float >( std::max( config.flash_threshold.value, 0 ) ) / 100.0f );
		if ( flash_blocks || ( config.disablers.values[ 2 ] && in_air ) )
		{
			// solta o hold do triggerbot tambem
			this->m_trigger_pending_pawn = 0;
			this->m_trigger_release_time = 0.0f;
			return;
		}

		this->m_smoke_count = 0;
		if ( config.disablers.values[ 1 ] && config.smoke_threshold.value < 100 )
		{
			this->m_smoke_limit = this->randomize( static_cast< float >( std::max( config.smoke_threshold.value, 0 ) ) / 100.0f );
			this->collect_smokes( );
		}

		// visibilidade p/ visible delay, auto stop e auto scope: rastreia mesmo
		// com a tecla do trigger solta (inimigo ja visto antes de apertar nao
		// reinicia o tempo) e mesmo recarregando
		const auto trigger_bound = config.triggerbot.value || config.triggerbot.bind.key != 0;
		const auto is_revolver = ctx.item_def_idx == cstypes::item_definition_index::weapon_r8_revolver;
		const auto need_visibility = config.trigger_visible_delay.value > 0 || config.trigger_auto_stop.value || config.trigger_auto_scope.value || is_revolver;
		if ( trigger_bound && need_visibility )
		{
			auto vis_angles = view_angles;
			if ( config.rcs.value && aim_punch.length_sqr( ) > 0.0001f )
			{
				vis_angles.x += aim_punch.x;
				vis_angles.y += aim_punch.y;
				math::helpers::normalize_angles( vis_angles );
			}

			// predicao: olho daqui a k_predict_ticks na velocidade atual. Pega o
			// inimigo que vai aparecer no peek antes dele estar de fato visivel,
			// senao o freio chega depois do crosshair ja ter passado
			constexpr auto k_predict_ticks{ 4.0f };
			const auto eye = g_shared.get_interpolated_shoot_position( local.pawn, false );
			auto velocity = systems::g_prediction.pre( ).networked_velocity;
			velocity.z = 0.0f;
			const auto predicted_eye = eye + velocity * ( cstypes::tick_interval * k_predict_ticks );

			this->update_trigger_visibility( eye, predicted_eye, vis_angles, local );
		}
		else
		{
			this->m_visibility_tick = 0;
		}

		if ( config.triggerbot.value )
		{
			// auto stop: inimigo visivel (ou quase) perto da mira ja freia; o
			// alvo exato no crosshair tambem freia em apply_triggerbot
			constexpr auto k_stop_fov{ 10.0f };
			// autowall do trigger: inimigo atras de parede que a bala atravessa
			// (com o dano minimo) tambem freia/da zoom. Antes so o visivel contava
			// e o wallbang so freava com o alvo ja exato na mira (tarde)
			const auto wall_near = [ & ]( float fov )
				{
					if ( !config.trigger_autowall.value || ( config.give_me_your_seed.value && config.trigger_seed_restricted.value ) )
					{
						return false;
					}
					const auto eye = g_shared.get_interpolated_shoot_position( local.pawn, false );
					auto angles = view_angles;
					if ( config.rcs.value && aim_punch.length_sqr( ) > 0.0001f )
					{
						angles.x += aim_punch.x;
						angles.y += aim_punch.y;
						math::helpers::normalize_angles( angles );
					}
					return this->enemy_near_through_walls( eye, angles, fov, local, trigger_wall_damage( config ) );
				};

			if ( config.trigger_auto_stop.value && ( this->trigger_enemy_near( k_stop_fov ) || wall_near( k_stop_fov ) ) )
			{
				this->m_should_stop = true;
				this->trigger_debug( 0 );
			}

			// auto scope antecipado: sniper sem zoom com inimigo perto da mira
			// ja aperta o zoom, sem esperar o alvo cair no crosshair (com seed a
			// bala sem zoom quase nunca "acerta", entao antes nunca dava zoom)
			constexpr auto k_scope_fov{ 15.0f };
			if ( config.trigger_auto_scope.value && ctx.weapon_type == cstypes::weapon_type::sniper && !ctx.is_scoped
				&& ( this->trigger_enemy_near( k_scope_fov ) || wall_near( k_scope_fov ) ) )
			{
				this->trigger_press_scope( cmd );
			}
		}

		if ( !g_shared.can_shoot( cmd, local.controller, false ) )
		{
			return;
		}

		auto shoot_position = g_shared.get_interpolated_shoot_position( local.pawn, false );
		ctx.spread = g_shared.get_spread( );
		ctx.inaccuracy = g_shared.get_inaccuracy( true );

		systems::g_prediction.simulate( cmd, local, [ & ]
			{
				shoot_position = g_shared.get_interpolated_shoot_position( local.pawn, false );

				ctx.spread = g_shared.get_spread( );
				ctx.inaccuracy = g_shared.get_inaccuracy( true );
			} );

		// O simulate( ) acima roda com a flag de replay (frametime 0, o pawn nao
		// anda): a inaccuracy dele e a do FIM do tick anterior. O servidor atira
		// depois do DoMovement deste comando (pulo, atrito, aceleracao), entao a
		// inaccuracy do tiro sai do modelo pos-movimento (RE 10-08/10-09).
		// Seed precisa do valor exato do servidor (post); hitchance e min accuracy
		// ficam com o pior dos dois (value).
		{
			const auto shot = g_shared.predict_shot_inaccuracy( cmd, local.pawn );
			ctx.inaccuracy = config.give_me_your_seed.value ? shot.post : shot.value;
			this->m_trigger_shot = shot;

			// 10-18 22:05 (log: 10/10 tiros seed acertaram, varios "nao
			// deterministicos" a inacc 0.08-0.14): o .deterministic falha ate
			// com a penalidade decaindo (1/64 fixo nos dois lados, RE 10-09 =
			// exata) e a folga de +-4% so atrasava o tiro. Folga so onde o
			// modelo de 1 tick realmente chuta: ar, pulo, andando > 30% da max
			const auto velocity = memory::read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
			const auto max_speed = std::fmaxf( ctx.weapon_max_speed, 1.0f );
			this->m_trigger_shot_unpredictable = shot.jump || !shot.on_ground_post
				|| !std::isfinite( velocity.x ) || !std::isfinite( velocity.y )
				|| velocity.length_2d( ) > max_speed * 0.30f;

			// no ar / pulando com seed (10-18 "seed nao mata pulando"): a
			// inaccuracy de ar sai do |vz| no FIM do tick do tiro (curva do pulo,
			// AWP 0.3-0.6) e o modelo de gravidade/impulso errava o spread. Roda
			// 1 tick do movimento do proprio jogo com o comando deste tick (o
			// mesmo self-check do pixel surf) e usa velocidade/chao de la
			this->m_trigger_shot_simulated = false;
			if ( config.triggerbot.value && config.give_me_your_seed.value && ( shot.jump || !shot.on_ground_post ) )
			{
				const auto base = cmd->csgo_user_cmd.base( );
				systems::prediction::chain_input in{};
				in.yaw = base && base->viewangles( ) ? base->viewangles( )->y( ) : view_angles.y;
				in.forward = base ? std::clamp( std::roundf( base->forwardmove( ) ), -1.0f, 1.0f ) : 0.0f;
				in.left = base ? std::clamp( std::roundf( base->leftmove( ) ), -1.0f, 1.0f ) : 0.0f;
				in.duck = ( cmd->buttons.value & cstypes::command_buttons::in_duck ) != 0;
				in.jump = ( cmd->buttons.value & cstypes::command_buttons::in_jump ) != 0;

				systems::prediction::chain_tick out{};
				auto got{ false };
				const auto ran = systems::g_prediction.simulate_chain( cmd, local, 1,
					[ & ]( int ) { return in; },
					[ & ]( int, const systems::prediction::chain_tick& t ) { out = t; got = true; return false; } );

				if ( ran > 0 && got && std::isfinite( out.velocity.x ) && std::isfinite( out.velocity.y ) && std::isfinite( out.velocity.z ) )
				{
					const auto ground_post = ( out.flags & cstypes::entity_flags::on_ground ) != 0;
					const auto inaccuracy = g_shared.get_inaccuracy_at_state( local.pawn, out.velocity, ground_post );
					if ( std::isfinite( inaccuracy ) && inaccuracy >= 0.0f )
					{
						this->trigger_debug( 14, this->m_trigger_shot.post, inaccuracy );
						this->m_trigger_shot.post = inaccuracy;
						this->m_trigger_shot.value = std::fmaxf( this->m_trigger_shot.pre, inaccuracy );
						this->m_trigger_shot.on_ground_post = ground_post;
						this->m_trigger_shot_simulated = true;
						ctx.inaccuracy = inaccuracy;
					}
				}
			}
		}

		auto detection_angles = view_angles;
		if ( config.rcs.value && aim_punch.length_sqr( ) > 0.0001f )
		{
			detection_angles.x += aim_punch.x;
			detection_angles.y += aim_punch.y;
			math::helpers::normalize_angles( detection_angles );
		}

		if ( config.aimbot.value )
		{
			this->m_target = this->find_target( shoot_position, detection_angles, config, local );
			{
				const std::scoped_lock lock( this->m_vis_mutex );
				this->m_vis_pawn = this->m_target.has_target( ) ? this->m_target.pawn : 0;
				this->m_vis_point = this->m_target.best_point.position;

				// marcador do visualize target: alvo novo do aim
				if ( this->m_vis_pawn && this->m_vis_pawn != this->m_vis_lock_pawn )
				{
					this->m_vis_lock_time = hclock::now( );
				}
				this->m_vis_lock_pawn = this->m_vis_pawn;

				// fade dos pontos de hitbox: idade de cada inimigo valido (m_seen)
				const auto now_clock = hclock::now( );
				const auto now_time = ctx.current_time;
				for ( std::size_t i = 0; i < this->m_seen.size( ); ++i )
				{
					const auto& e = this->m_seen[ i ];
					const auto age = now_time - e.last;
					this->m_vis_seen[ i ].pawn = e.pawn;
					this->m_vis_seen[ i ].last = now_clock - std::chrono::duration_cast< hclock::duration >( std::chrono::duration<float>( std::clamp( age, 0.0f, 10.0f ) ) );
				}
			}
			if ( this->m_target.has_target( ) )
			{
				this->aim_debug( this->m_target.best_point.visible ? 2 : 3, this->m_target.best_point.damage, static_cast< float >( this->m_target.health ), this->m_target.fov );
				// assisted vive do mouse do usuario: o mouse override (forcado pelo
				// safe mode) pausaria justamente quando ele ajuda. Blend > 0: em vez
				// de pausar, o aim segue com essa fracao do passo
				const auto mo_active = config.mouse_override.value && config.aim_activation.value != 1 && hclock::now( ) < this->m_mo_until;
				const auto mo_blend = static_cast< float >( std::clamp( config.mouse_override_blend.value, 0, 100 ) ) / 100.0f;
				const auto overridden = mo_active && mo_blend <= 0.0f;
				auto assist{ 1.0f };
				if ( config.aim_activation.value == 1 )
				{
					assist = std::max( 0.0f, this->assist_factor( detection_angles, this->m_target.aim_angle ) );
				}
				else if ( config.aim_activation.value == 2 && !( cmd->buttons.value & cstypes::command_buttons::in_attack ) )
				{
					assist = 0.0f;
				}
				if ( mo_active && !overridden )
				{
					assist *= mo_blend;
				}

				// conditions: only while scoped (arma com zoom) / only while able to shoot
				auto gated{ false };
				if ( config.aim_conditions.values[ 0 ] && !ctx.is_scoped && ctx.weapon_vdata
					&& memory::read<int>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_nZoomLevels"_hash ) ) > 0 )
				{
					gated = true;
					this->aim_debug( 6 );
				}
				if ( config.aim_conditions.values[ 1 ] && !g_shared.can_shoot( cmd, local.controller, true ) )
				{
					gated = true;
				}

				if ( !gated && !this->switch_delay_blocks( this->m_target.pawn, config ) && !overridden && assist > 0.0f )
				{
					this->apply_aimbot( cmd, this->m_target, view_angles, aim_punch, config, local, assist );
				}

				// first bullet delay (neverwin): o 1o tiro so sai com a mira (view +
				// punch) dentro da hitbox do alvo; segura o ataque ate o aim chegar
				if ( config.aim_first_bullet_delay.value && ( cmd->buttons.value & cstypes::command_buttons::in_attack )
					&& memory::read<int>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_iShotsFired"_hash ) ) == 0 )
				{
					const auto dist = ( this->m_target.best_point.position - shoot_position ).length( );
					const auto radius = this->m_target.best_point.cfg_index == 0 ? 3.5f : 5.0f;
					const auto tolerance = dist > 1.0f ? std::atan2f( radius, dist ) * ( 180.0f / std::numbers::pi_v<float> ) : 180.0f;
					const auto off = math::helpers::angle_distance( detection_angles, this->m_target.aim_angle );
					if ( off > tolerance )
					{
						cmd->buttons.value &= ~cstypes::command_buttons::in_attack;
						cmd->buttons.value_changed &= ~cstypes::command_buttons::in_attack;
						cmd->buttons.value_scroll &= ~cstypes::command_buttons::in_attack;
						cmd->csgo_user_cmd.set_attack1_start_history_index( -1 );
						this->aim_debug( 5, off, tolerance );
					}
				}
			}

			// quick stop (neverwin): inimigo valido na fov (antes do reaction time do
			// aim) e arma pronta -> freia; sem full stop so quando o usuario nao
			// segura WASD (completa o counter-strafe), com full stop sempre
			if ( config.aim_quick_stop.value && this->m_quick_stop_pawn && g_shared.can_shoot( cmd, local.controller, true )
				&& this->seen_for( this->m_quick_stop_pawn ) * 1000.0f >= static_cast< float >( std::max( config.aim_quick_stop_reaction.value, 0 ) ) * this->seen_jitter( this->m_quick_stop_pawn ) )
			{
				constexpr auto k_moves = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
					| cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
				if ( config.aim_quick_stop_full.value || !( cmd->buttons.value & k_moves ) )
				{
					this->m_should_stop = true;
				}
			}
		}
		else
		{
			this->m_last_aim_pawn = 0;
			this->m_switch_pending_pawn = 0;
		}

		// Tiro do proprio jogador so rebobina o servidor se o comando carregar o
		// carimbo do record. 10-29: era o record do ALVO DO AIMBOT (escolhido por
		// dano, so com aimbot ligado e alvo dentro do FOV dele) — tiro manual sem
		// aimbot nunca rebobinava e, com aimbot, carimbava um record que a mira
		// podia nem estar em cima. Agora: o record que a bala (view + punch)
		// atravessa. O triggerbot carimba o dele depois e sobrescreve.
		if ( config.backtrack.value && ( cmd->buttons.value & cstypes::command_buttons::in_attack ) )
		{
			auto bullet_angles = math::vector3{ view_angles.x + aim_punch.x, view_angles.y + aim_punch.y, 0.0f };
			math::helpers::normalize_angles( bullet_angles );
			if ( const auto record = this->crosshair_record( shoot_position, bullet_angles, config, local ) )
			{
				this->stamp_record( cmd, record );
			}
		}

		// hold ANTES do can_shoot em todos os modos: o botao segue puxado nos
		// ticks em que a arma cicla. 10-18: com burst 0 o hold so rodava com a
		// arma pronta - soltava no tick seguinte ao tiro e REAPERTAVA quando ela
		// ficava pronta de novo (hold 45-140 ms > ciclo de SMG/fuzil 70-100 ms):
		// 2o tiro sem seed, com recuo, = o "miss" do seed trigger. Agora com
		// burst 0 o hold_trigger solta 1 tick antes da arma ficar pronta.
		if ( config.triggerbot.value && this->hold_trigger( cmd, config ) )
		{
			return;
		}

		if ( !g_shared.can_shoot( cmd, local.controller ) )
		{
			return;
		}

		// R8: um aperto de ~85 ms nao chega a disparar (o cao precisa de ~0,2 s
		// puxado) e o tiro que sobrava saia atrasado, fora do carimbo
		if ( config.triggerbot.value && is_revolver )
		{
			this->revolver_trigger( cmd, cock_ticks, shoot_position, view_angles, aim_punch, config, local );
			return;
		}

		if ( config.triggerbot.value )
		{
			this->apply_triggerbot( cmd, shoot_position, view_angles, aim_punch, config, local );
		}
	}

	void legit::on_render( xdraw::draw_list& draw_list )
	{
		const auto& ctx = g_shared.ctx( );
		if ( !ctx.valid )
		{
			return;
		}

		if ( ctx.weapon_type < cstypes::weapon_type::pistol || ctx.weapon_type > cstypes::weapon_type::lmg )
		{
			return;
		}

		// Safe mode: ver nota em legit::on_create_move (linha ~183).
		const auto config = settings::g_combat.m_legitbot.effective_group( ctx.weapon_type );

		if ( config.visualize_fov.value )
		{
			this->draw_fov_world( draw_list, config );
		}

		if ( config.visualize_hitboxes.value )
		{
			this->draw_hitbox_heat( draw_list, config );
		}

		if ( config.visualize_target.value )
		{
			this->draw_target_marker( draw_list, config );
		}

		if ( config.visualize_recoil.value )
		{
			this->draw_recoil_trails( draw_list, config );
		}
	}

	void legit::draw_hitbox_heat( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const
	{
		if ( !systems::g_frame_data.valid( ) || !systems::g_view.has_camera( ) )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return;
		}

		std::uintptr_t aim_pawn{};
		math::vector3 aim_point{};
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			aim_pawn = this->m_vis_pawn;
			aim_point = this->m_vis_point;
		}

		// inimigos vivos; sem alvo do aim (tecla solta), o modo "target" mostra
		// o inimigo mais perto da mira dentro do fov - preview de quem ele pegaria
		struct candidate
		{
			std::uintptr_t pawn{};
			float fov{};
		};

		std::array<candidate, 64> enemies{};
		auto enemy_count{ 0 };
		auto closest = -1;

		const auto camera = systems::g_frame_data.origin( );
		const auto view_angles = this->m_cached_view_angles;

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( enemy_count >= static_cast< int >( enemies.size( ) ) )
			{
				break;
			}

			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller( p.ptr ) )
			{
				continue;
			}

			if ( !memory::safe_read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( memory::safe_read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 ) );
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto team = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( !local.is_this_other_team( team ) || memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 )
			{
				continue;
			}

			const auto chest = systems::g_bones.get( pawn, cstypes::bone_ids::spine_3 ).position;
			if ( chest.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto fov = math::helpers::angle_distance( view_angles, math::helpers::calculate_angle( camera, chest ) );
			if ( this->in_fov( camera, view_angles, chest, fov, config ) && ( closest < 0 || fov < enemies[ closest ].fov ) )
			{
				closest = enemy_count;
			}

			enemies[ enemy_count++ ] = { pawn, fov };
		}

		auto& glow = xdraw::get_glow( );
		const auto all = config.hitbox_vis_mode.value == 1;
		const auto focus = aim_pawn ? aim_pawn : ( closest >= 0 ? enemies[ closest ].pawn : 0 );

		for ( auto i = 0; i < enemy_count; ++i )
		{
			const auto pawn = enemies[ i ].pawn;
			// estilo 1 (neverwin): pontos low -> high priority, os outros somem 0,5 s
			// depois de deixarem de ser alvo valido
			const auto points = config.hitbox_vis_style.value == 1;
			if ( pawn == focus )
			{
				points ? this->draw_pawn_points( draw_list, glow, pawn, config, 1.0f ) : this->draw_pawn_heat( draw_list, glow, pawn, config, 1.0f );
			}
			else if ( all )
			{
				points ? this->draw_pawn_points( draw_list, glow, pawn, config, 0.5f ) : this->draw_pawn_heat( draw_list, glow, pawn, config, 0.5f );
			}
		}

		// ponto exato da mira (so com o aim travado)
		if ( aim_pawn && aim_point.length_sqr( ) > 1.0f )
		{
			const auto sp = systems::g_view.project( aim_point );
			if ( systems::g_view.projection_valid( sp ) )
			{
				const auto& pc = config.hitbox_vis_point_color.value;
				glow.circle_filled( sp.x, sp.y, 6.0f, xdraw::color{ pc.r, pc.g, pc.b, static_cast< std::uint8_t >( pc.a * 0.7f ) } );
				draw_list.circle_filled( sp.x, sp.y, 2.5f, xdraw::color{ pc.r, pc.g, pc.b, pc.a } );
			}
		}
	}

	void legit::draw_pawn_heat( xdraw::draw_list& draw_list, xdraw::draw_list& glow, std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float intensity ) const
	{
		const auto game_scene_node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
		if ( !game_scene_node )
		{
			return;
		}

		const auto hitbox_set = systems::g_hitboxes.query( game_scene_node, true );
		if ( hitbox_set.count <= 0 )
		{
			return;
		}

		const auto focal = screen_focal( );
		const auto camera = systems::g_frame_data.origin( );

		const auto& c = config.hitbox_vis_color.value;
		const auto alpha = static_cast< float >( c.a ) * intensity;
		const auto with_alpha = [ & ]( float a )
			{
				return xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( std::clamp( a, 0.0f, 255.0f ) ) };
			};

		for ( const auto& hb : hitbox_set )
		{
			// agrupamento do scan: head 0 | chest 4-6 | stomach 2-3 |
			// arms 13-18 | legs 7-10 (pescoco/pes ficam de fora, o aim nao mira la)
			auto cfg_idx{ -1 };
			switch ( hb.index )
			{
			case 0: cfg_idx = 0; break;
			case 4: case 5: case 6: cfg_idx = 1; break;
			case 2: case 3: cfg_idx = 2; break;
			case 13: case 14: case 15: case 16: case 17: case 18: cfg_idx = 3; break;
			case 7: case 8: case 9: case 10: cfg_idx = 4; break;
			default: break;
			}

			if ( cfg_idx < 0 || !config.hitboxes.values[ static_cast< std::size_t >( cfg_idx ) ] )
			{
				continue;
			}

			const auto bone = systems::g_bones.get( pawn, static_cast< std::uint32_t >( hb.bone ) );
			if ( bone.position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto a = bone.rotation.rotate_vector( hb.mins ) + bone.position;
			const auto b = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
			const auto radius = std::max( hb.radius, 1.5f );

			// amostras ao longo da capsula a ~0.7 raio: as sobreposicoes somam
			// alfa e o miolo do corpo fica mais "quente", como mapa de calor
			const auto length = ( b - a ).length( );
			const auto steps = std::clamp( static_cast< int >( length / ( radius * 0.7f ) ), 1, 12 );

			for ( auto s = 0; s <= steps; ++s )
			{
				const auto t = static_cast< float >( s ) / static_cast< float >( steps );
				const auto p = a + ( b - a ) * t;

				const auto dist = ( p - camera ).length( );
				if ( dist < 1.0f )
				{
					continue;
				}

				const auto sp = systems::g_view.project( p );
				if ( !systems::g_view.projection_valid( sp ) )
				{
					continue;
				}

				const auto r = radius / dist * focal;
				if ( r < 0.5f || r > 600.0f )
				{
					continue;
				}

				// halo borrado (camada de glow) + nucleo em aneis concentricos
				glow.circle_filled( sp.x, sp.y, r * 1.35f, with_alpha( alpha * 0.55f ) );
				draw_list.circle_filled( sp.x, sp.y, r, with_alpha( alpha * 0.10f ) );
				draw_list.circle_filled( sp.x, sp.y, r * 0.7f, with_alpha( alpha * 0.12f ) );
				draw_list.circle_filled( sp.x, sp.y, r * 0.4f, with_alpha( alpha * 0.16f ) );
			}
		}
	}

	void legit::invalidate_if_needed( )
	{
		const auto local = systems::g_local.get( );
		if ( !local.is_alive || !local.pawn || !local.controller )
		{
			this->m_trigger_release_time = 0.0f;
			this->m_trigger_pending_pawn = 0;
			this->m_trigger_delay_start = 0.0f;
			this->m_should_stop = false;
			this->m_visibility_tick = 0;
		}
	}

	legit::target_result legit::find_target( const math::vector3& shoot_position, const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local ) const
	{
		target_result best{};
		this->m_quick_stop_pawn = 0;
		this->m_quick_stop_fov = 999.0f;

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller(p.ptr) )
			{
				continue;
			}

			if ( !memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
			{
				continue;
			}

			const auto pawn_handle = memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( pawn_handle );

			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto team = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			if ( !local.is_this_other_team( team ) )
			{
				continue;
			}

			const auto health = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
			if ( health <= 0 )
			{
				continue;
			}

			if ( memory::read<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bGunGameImmunity"_hash ) ) )
			{
				continue;
			}

			auto records = g_shared.lc( ).get_valid_records( pawn );
			// Ping acima do sv_maxunlag: nenhum record alcancavel, mira na previsao.
			if ( records.empty( ) )
			{
				if ( const auto predicted = g_shared.lc( ).predicted( pawn ) )
				{
					records.push_back( predicted );
				}
			}
			if ( records.empty( ) || !records.front( ) || !records.front( )->valid )
			{
				continue;
			}

			// With backtrack on, sample newest / mid / oldest-in-window instead of
			// every record — the same fixed budget the triggerbot already pays, so
			// the extra penetration scans stay bounded per player.
			const auto candidates = this->select_records( records, config );

			for ( const auto record : candidates )
			{
				if ( !record || !record->valid )
				{
					continue;
				}

				const auto point = this->scan_player( pawn, record, shoot_position, view_angles, config, local, health );
				if ( !point.valid )
				{
					continue;
				}

				const auto aim = math::helpers::calculate_angle( shoot_position, point.position );
				const auto fov = math::helpers::angle_distance( view_angles, aim );

				// quick stop olha o inimigo antes do reaction time (neverwin separa)
				if ( fov < this->m_quick_stop_fov )
				{
					this->m_quick_stop_pawn = pawn;
					this->m_quick_stop_fov = fov;
				}

				// reaction time: o alvo so conta depois de X ms valido na fov
				if ( this->reaction_blocks( pawn, config.aim_reaction_time.value ) )
				{
					this->aim_debug( 4, this->seen_for( pawn ) * 1000.0f, static_cast< float >( config.aim_reaction_time.value ) );
					continue;
				}

				// assisted: o alvo pra onde o mouse ja esta indo ganha (fov / k)
				auto rank_fov = fov;
				if ( config.aim_activation.value == 1 )
				{
					if ( const auto k = this->assist_factor( view_angles, aim ); k >= 0.0f )
					{
						rank_fov = std::min( 180.0f, fov / std::max( k, 0.05f ) );
					}
				}

				const auto can_kill = point.damage >= static_cast< float >( health );
				const auto best_can_kill = best.has_target( ) && best.best_point.damage >= static_cast< float >( best.health );

				auto score{ 1000.0f };

				if ( config.closest_hitbox.value )
				{
					score += 180.0f - rank_fov;
				}
				else if ( can_kill && !best_can_kill )
				{
					score += 10000.0f + point.damage;
				}
				else if ( can_kill == best_can_kill )
				{
					score += point.damage * 100.0f + ( 180.0f - rank_fov );
				}
				else
				{
					continue;
				}

				if ( !best.has_target( ) || score > best.score )
				{
					best.pawn = pawn;
					best.aim_angle = aim;
					best.hitchance = 1.0f;
					best.score = score;
					best.fov = fov;
					best.health = health;
					best.record = record;
					best.best_point = point;
				}
			}
		}

		return best;
	}

	namespace {

		// {mais novo, mais velho dentro da janela, meio}: orcamento fixo de 3
		// scans por jogador, o mesmo que aim e trigger sempre pagaram.
		std::array<shared::lagcomp::record*, 3> select_records_window( const std::vector<shared::lagcomp::record*>& records, int max_ticks )
		{
			std::array<shared::lagcomp::record*, 3> out{ records.front( ), nullptr, nullptr };

			if ( records.size( ) < 2 )
			{
				return out;
			}

			const auto newest_tick = records.front( )->tick;

			auto oldest_idx{ 0ull };
			for ( auto i = 0ull; i < records.size( ); ++i )
			{
				if ( records[ i ] && records[ i ]->valid && newest_tick - records[ i ]->tick <= max_ticks )
				{
					oldest_idx = i;
				}
			}

			if ( oldest_idx == 0 )
			{
				return out;
			}

			out[ 1 ] = records[ oldest_idx ];

			const auto mid = oldest_idx / 2;
			if ( mid > 0 && mid != oldest_idx && records[ mid ] && records[ mid ]->valid )
			{
				out[ 2 ] = records[ mid ];
			}

			return out;
		}

	} // namespace

	std::array<shared::lagcomp::record*, 3> legit::select_records( const std::vector<shared::lagcomp::record*>& records, const settings::combat::legitbot::weapon_group& config )
	{
		if ( !config.backtrack.value || records.size( ) < 2 )
		{
			return { records.front( ), nullptr, nullptr };
		}

		const auto max_ticks = std::clamp( config.backtrack_ticks.value, 1, static_cast< int >( shared::lagcomp::k_max_records ) );
		return select_records_window( records, max_ticks );
	}

	int legit::trigger_backtrack_ticks( const settings::combat::legitbot::weapon_group& config )
	{
		// ms -> ticks do servidor (64 tick = 15,625 ms); teto = records guardados
		const auto ms = std::clamp( config.trigger_backtrack_time.value, 1, 250 );
		const auto ticks = static_cast< int >( std::lround( static_cast< float >( ms ) / ( cstypes::tick_interval * 1000.0f ) ) );
		return std::clamp( ticks, 1, static_cast< int >( shared::lagcomp::k_max_records ) );
	}

	std::array<shared::lagcomp::record*, 3> legit::select_trigger_records( const std::vector<shared::lagcomp::record*>& records, const settings::combat::legitbot::weapon_group& config, bool stop_backtrack )
	{
		if ( !config.trigger_backtrack.value || stop_backtrack || records.size( ) < 2 )
		{
			return { records.front( ), nullptr, nullptr };
		}

		return select_records_window( records, legit::trigger_backtrack_ticks( config ) );
	}

	bool legit::trigger_backtrack_stopped( std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float now ) const
	{
		const auto stop_shots = config.trigger_backtrack_stop_shots.value;
		if ( !config.trigger_backtrack.value || stop_shots <= 0 || pawn != this->m_trigger_bt_pawn )
		{
			return false;
		}

		// sequencia acabou (1 s sem tiro): volta a backtrackear
		if ( now - this->m_trigger_bt_last_shot > 1.0f )
		{
			return false;
		}

		return this->m_trigger_bt_shots >= stop_shots;
	}

	legit::scan_point legit::scan_player( std::uintptr_t pawn, shared::lagcomp::record* record, const math::vector3& shoot_position, const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, int health ) const
	{
		// damage override (tecla): vale pra todo ponto, visivel ou penetrado;
		// limitado pela vida (dano >= vida ja mata). Sem ele, so o
		// autowall tem minimo, como antes.
		const auto override_damage = config.damage_override.value
			? std::min( static_cast< float >( std::clamp( config.damage_override_value.value, 1, 130 ) ), static_cast< float >( std::max( health, 1 ) ) )
			: 0.0f;

		struct hitbox_entry
		{
			std::size_t cfg_index;
			std::uint32_t bone_id;
			int hitgroup;
		};

		constexpr std::array<hitbox_entry, 7> hitbox_map
		{ {
			{ 0, cstypes::bone_ids::head,             1 },
			{ 1, cstypes::bone_ids::spine_3,          2 },
			{ 2, cstypes::bone_ids::spine_2,          3 },
			{ 3, cstypes::bone_ids::left_shoulder,    4 },
			{ 3, cstypes::bone_ids::right_shoulder,   5 },
			{ 4, cstypes::bone_ids::left_knee,        6 },
			{ 4, cstypes::bone_ids::right_knee,       7 },
		} };

		const auto pen_ctx = g_shared.pen( ).prepare_target( pawn, record );
		const auto skeleton = g_shared.lc( ).get_skeleton( *record );

		scan_point best{};
		best.fov = 999.0f;
		best.damage = -1.0f;

		for ( const auto& [cfg_idx, bone_id, hitgroup] : hitbox_map )
		{
			if ( !config.hitboxes.values[ cfg_idx ] )
			{
				continue;
			}

			const auto bone_index = static_cast< std::size_t >( bone_id );
			if ( bone_index >= 27 )
			{
				continue;
			}

			const auto& bone = skeleton[ bone_index ];
			if ( bone.position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto aim = math::helpers::calculate_angle( shoot_position, bone.position );
			const auto fov = math::helpers::angle_distance( view_angles, aim );

			if ( !this->in_fov( shoot_position, view_angles, bone.position, fov, config ) )
			{
				continue;
			}

			if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, bone.position ) )
			{
				continue;
			}

			shared::penetration::result pen{};
			if ( !g_shared.pen( ).run( shoot_position, bone.position, pen_ctx, local.pawn, local.team, pen ) )
			{
				if ( config.autowall.value )
				{
					this->aim_debug( 0, fov );
				}
				continue;
			}

			const auto visible = !pen.penetrated;
			if ( !visible && !config.autowall.value )
			{
				continue;
			}

			if ( override_damage > 0.0f )
			{
				if ( pen.damage < override_damage )
				{
					continue;
				}
			}
			// 10-09 23:10 ("autowall do aim nao funciona"): o min damage nao era
			// limitado pela vida - com o padrao 101 nenhum wallbang de fuzil
			// (~30-60 de dano) passava, so tiro de AWP. Agora: alcancar o min
			// damage OU matar (dano >= vida), igual ao trigger
			else if ( !visible && pen.damage < this->aim_min_damage( config, health ) )
			{
				this->aim_debug( 1, pen.damage, this->aim_min_damage( config, health ) );
				continue;
			}

			if ( !visible && pen.walls > std::clamp( config.pen_limit.value, 1, 4 ) )
			{
				this->aim_debug( 7, static_cast< float >( pen.walls ), static_cast< float >( config.pen_limit.value ) );
				continue;
			}

			// closest hitbox: o osso mais perto da mira, nao o de mais dano
			const auto is_better = config.closest_hitbox.value
				? fov < best.fov
				: ( pen.damage > best.damage ) || ( pen.damage == best.damage && fov < best.fov );
			if ( is_better )
			{
				best.position = bone.position;
				best.damage = pen.damage;
				best.fov = fov;
				best.hitgroup = pen.hitgroup;
				best.cfg_index = cfg_idx;
				best.bone_index = static_cast< int >( bone_index );
				best.visible = visible;
				best.is_center = true;
				best.valid = true;
			}
		}

		return best;
	}

	void legit::apply_aimbot( systems::input::usercmd* cmd, const target_result& tgt, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, float assist )
	{
		auto aim_angle = tgt.aim_angle;

		if ( config.rcs.value )
		{
			this->apply_rcs( aim_angle, aim_punch, config, local );
		}

		// zoom do scope (1 sem zoom, ~0,44 AWP 1o zoom, ~0,11 no 2o): o passo do
		// smooth e em graus, e no scope 1 grau ocupa 2,25x/9x a tela - smooth 60
		// virava trava. Escala igual a sensibilidade do mouse no scope
		const auto fov_adjust = memory::read<float>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_flFOVSensitivityAdjust"_hash ) );
		const auto zoom_scale = std::isfinite( fov_adjust ) && fov_adjust > 0.0f ? std::clamp( fov_adjust, 0.05f, 1.0f ) : 1.0f;

		// Humanizer (popup do card AIMBOT): movimento planejado por alvo (curva,
		// arco, chegada, correcao, tremor). Vale com qualquer smooth (o smooth
		// vira o multiplicador do tempo); estado zera ao trocar de alvo ou
		// quando o aim ficou parado (mira solta / sem alvo)
		if ( config.humanizer.value )
		{
			namespace hz = humanize::humanizer;
			static hz::state s_hz{};
			static std::uintptr_t s_hz_pawn{};
			static int s_hz_tick{ -1000 };

			const auto tick = g_shared.ctx( ).current_tick;
			if ( tgt.pawn != s_hz_pawn || tick - s_hz_tick > 2 || tick < s_hz_tick )
			{
				hz::reset( s_hz );
				s_hz.rng ^= static_cast< std::uint32_t >( tick * 2654435761u ) | 1u;
			}
			s_hz_pawn = tgt.pawn;
			s_hz_tick = tick;

			const auto sens = CONVAR( "sensitivity" )->get<float>( );
			const auto ptr_mul = hz::pointer_speed_mul( );
			const auto base_dpp = std::isfinite( sens ) && sens > 0.0f ? sens * 0.022f / ptr_mul : 0.022f;
			hz::set_deg_per_px_hint( base_dpp );

			const auto params = hz::resolve( config, config.smooth.value, base_dpp * zoom_scale, zoom_scale );
			const auto out = hz::step( s_hz, params, view_angles.x, view_angles.y, aim_angle.x, aim_angle.y, cstypes::tick_interval );
			aim_angle.x = out.pitch;
			aim_angle.y = out.yaw;
			math::helpers::normalize_angles( aim_angle );
		}
		else if ( config.smooth.value > 0 )
		{
			auto delta = aim_angle - view_angles;
			math::helpers::normalize_angles( delta );

			const auto delta_length = std::sqrtf( delta.x * delta.x + delta.y * delta.y );
			if ( delta_length < 0.001f )
			{
				this->m_remainder_x = 0.0f;
				this->m_remainder_y = 0.0f;
				return;
			}

			// Humanize aim: substitui o smooth gaussiano por aim_physics
			// (min-jerk + overshoot + tremor). Fallback para o caminho antigo
			// quando o toggle `humanize aim` esta OFF.
			if ( ::settings::g_misc.humanize_aim.value )
			{
				// slider smooth do legit continua valendo como "velocidade do
				// aim": smooth=1 (rapido) ate smooth=100 (lento). Sem isso o
				// humanize ignorava o slider e grudava.
				humanize::aim::set_user_smooth( config.smooth.value );

				static humanize::aim::state s_aim_state{};
				const auto dt_s = cstypes::tick_interval;
				const auto step_result = humanize::aim::step(
					s_aim_state,
					view_angles.x, view_angles.y,
					aim_angle.x,   aim_angle.y,
					delta_length,  dt_s );

				aim_angle.x = view_angles.x + ( step_result.next_pitch - view_angles.x ) * zoom_scale;
				aim_angle.y = view_angles.y + std::remainder( step_result.next_yaw - view_angles.y, 360.0f ) * zoom_scale;
				math::helpers::normalize_angles( aim_angle );
			}
			else
			{
				// modelo neverwin (RE 10-29): velocidade angular constante de
				// 1 / (10 * (smooth/100)^2) graus por tick: 25 -> 1,6 (102 deg/s),
				// 50 -> 0,4, 60 -> 0,28, 100 -> 0,1. Antes o passo era fracao do que
				// faltava / smooth (25 -> 1..4% por tick, alvo andando nunca era
				// alcancado): so funcionava com smooth perto de 0
				const auto smooth_pct = static_cast< float >( std::clamp( config.smooth.value, 0, 100 ) ) / 100.0f;
				const auto speed = this->randomize( 1.0f / ( std::min( 1.0f, smooth_pct * smooth_pct ) * 10.0f ) ) * zoom_scale;
				const auto distance_factor = std::clamp( delta_length / 10.0f, 0.0f, 1.0f );

				auto step = std::min( speed, delta_length );

				// dynamic: ease-out cubico dentro do raio (easing out 100% = 30 graus);
				// static (forcado pelo safe mode) chega em velocidade constante
				if ( config.aim_type.value == 0 )
				{
					const auto radius = static_cast< float >( std::clamp( config.aim_easing.value, 0, 100 ) ) / 100.0f * 30.0f;
					if ( radius > 0.0f && delta_length < radius )
					{
						const auto t = 1.0f - std::max( delta_length / radius, 0.001f );
						step *= 1.0f - t * t * t;
					}
				}

				step = std::min( step * random::normal_clamped( 1.0f, 0.06f, 0.85f, 1.15f ), delta_length );

				const auto scale = step / delta_length;
				auto move_x = delta.x * scale;
				auto move_y = delta.y * scale;

				if ( config.aim_curve.value > 0 )
				{
					// curva: componente perpendicular que some conforme chega no alvo
					const auto curve_pct = static_cast< float >( std::clamp( config.aim_curve.value, 0, 100 ) );
					const auto curve = curve_pct / 100.0f * 0.5f * distance_factor * this->m_curve_side;
					const auto perp_x = -move_y * curve;
					const auto perp_y = move_x * curve;
					move_x += perp_x;
					move_y += perp_y;
				}

				aim_angle = view_angles + math::vector3{ move_x, move_y, 0.0f };
				math::helpers::normalize_angles( aim_angle );
			}
		}

		// assisted / on attack: so a fracao k do passo (mouse de lado puxa menos).
		// yaw pelo caminho curto: aim normalizado do outro lado de +-180 dava ~360
		auto want_x = ( aim_angle.x - view_angles.x ) * assist;
		auto want_y = std::remainder( aim_angle.y - view_angles.y, 360.0f ) * assist;

		want_x += this->m_remainder_x;
		want_y += this->m_remainder_y;

		const auto sensitivity = CONVAR ("sensitivity")->get<float>( );
		const auto deg_per_count = sensitivity * 0.022f * fov_adjust;
		if ( !std::isfinite( deg_per_count ) || deg_per_count <= 1e-6f || !std::isfinite( want_x ) || !std::isfinite( want_y ) )
		{
			this->m_remainder_x = 0.0f;
			this->m_remainder_y = 0.0f;
			return;
		}

		const auto counts_x = std::roundf( want_x / deg_per_count );
		const auto counts_y = std::roundf( want_y / deg_per_count );

		this->m_remainder_x = want_x - counts_x * deg_per_count;
		this->m_remainder_y = want_y - counts_y * deg_per_count;

		systems::g_legit_input.add_mouse_delta( counts_x * deg_per_count, counts_y * deg_per_count );

		// o que injetamos nao conta como mouse do usuario no proximo tick
		this->m_mo_prev_pending_x = systems::g_legit_input.pending_pitch( );
		this->m_mo_prev_pending_y = systems::g_legit_input.pending_yaw( );
		this->m_flick_prev_pending_x = this->m_mo_prev_pending_x;
		this->m_flick_prev_pending_y = this->m_mo_prev_pending_y;
	}

	bool legit::apply_triggerbot( systems::input::usercmd* cmd, const math::vector3& eye_position, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, bool fire )
	{
		const auto& ctx = g_shared.ctx( );
		const auto seed_mode = config.give_me_your_seed.value;
		// restricted: seed so com ponto VISIVEL (ignora autowall) e passando
		// pelos mesmos filtros do modo normal (hitchance, delays, min accuracy)
		const auto seed_restricted = seed_mode && config.trigger_seed_restricted.value;
		const auto full_checks = !seed_mode || seed_restricted;

		// seed strength escala o raio da capsula
		const auto seed_scale = static_cast< float >( std::clamp( config.trigger_seed_strength.value, 10, 100 ) ) / 100.0f;

		// 10-18 ("seed da uma missada boa"): a bala semeada e exata, mas a
		// capsula e a do NOSSO record - a pose que o servidor restaura no lag
		// comp difere uns decimos de unidade. Antes o unrestricted aceitava a
		// capsula inteira (1.0 do raio) e o tiro de raspao na borda errava.
		// Agora os dois modos exigem a bala dentro de 0.8 do raio (antes do
		// strength). Restricted era 0.9.
		constexpr auto k_seed_radius{ 0.8f };
		const auto seed_radius = [ & ]( const systems::hitboxes::entry& hb )
			{
				return ( hb.radius > 0.0f ? hb.radius : 1.8f ) * k_seed_radius * seed_scale;
			};

		// no ar / pulando / andando rapido a inaccuracy prevista (post) sai de
		// um modelo aproximado do movimento: ali a bala do mesmo seed tambem
		// tem que acertar com a inaccuracy +-4%.
		// Parado/devagar no chao a previsao e exata e nao ha folga
		// No ar com o tick simulado pelo jogo o vz e exato; sobra so o fatiamento
		// de subtick do strafe (velocidade horizontal): folga de 1,5%
		const auto seed_tolerance = this->m_trigger_shot_simulated ? 0.015f
			: this->m_trigger_shot_unpredictable ? 0.04f : 0.0f;

		// origem da bala: shoot_position da entrada do history que o servidor
		// usa no tiro (attack1_start_history_index = ultima). O interpolado
		// calculado aqui pode divergir do que o engine gravou nela
		auto shoot_position = eye_position;
		if ( seed_mode )
		{
			if ( const auto size = cmd->csgo_user_cmd.input_history_size( ); size > 0 )
			{
				const auto entry = cmd->csgo_user_cmd.mutable_input_history( size - 1 );
				if ( entry && entry->has_shoot_position( ) )
				{
					if ( const auto sp = entry->shoot_position( ) )
					{
						const auto history_eye = math::vector3{ sp->x( ), sp->y( ), sp->z( ) };
						const auto diff = ( history_eye - eye_position ).length( );
						if ( std::isfinite( diff ) && history_eye.length_sqr( ) > 1.0f && diff < 16.0f )
						{
							if ( diff > 0.25f )
							{
								this->trigger_debug( 12, diff );
							}
							shoot_position = history_eye;
						}
					}
				}
			}
		}

		// dano minimo (10-09 22:55, usuario: "dois min damage, nao entendi"):
		// um valor so, o min damage do autowall DO TRIGGER, so para tiro penetrado
		// (limitado pela vida do alvo: tiro letal sempre passa). Tiro visivel
		// nao tem minimo - quem filtra parte do corpo sao os hitgroups.
		// trigger_min_damage saiu do menu e da logica (config antiga carrega e
		// e ignorada). damage override (tecla) vale para TODO tiro.
		const auto override_on = config.trigger_damage_override.value;
		const auto override_damage = static_cast< float >( std::clamp( config.trigger_damage_override_value.value, 1, 130 ) );
		const auto autowall_min_damage = static_cast< float >( config.trigger_wall_min_damage.value );
		const auto damage_ok = [ & ]( const shared::penetration::result& r, int health )
			{
				if ( override_on )
				{
					return r.damage >= std::min( override_damage, static_cast< float >( std::max( health, 1 ) ) );
				}

				if ( !r.penetrated )
				{
					return r.damage > 0.0f;
				}

				const auto wall_required = std::min( autowall_min_damage, static_cast< float >( std::max( health, 1 ) ) );
				if ( r.damage < wall_required )
				{
					this->trigger_debug( 8, r.damage, wall_required );
					return false;
				}
				return true;
			};

		// angulo onde a bala sai: o servidor usa history.view_angles + aim punch
		// (CSBaseGunFire). Tiro normal manda o history nativo (= view_angles),
		// entao testa SEMPRE em view + punch — com RCS ligado a camera ja esta
		// compensada e view + punch cai no alvo; sem RCS e onde o recuo leva a
		// bala. Antes o tiro normal mandava view - punch (bala sem recuo, um
		// no-recoil silencioso) e testava view + punch so com RCS: teste e bala
		// divergiam no spray. Seed mantem o comportamento antigo.
		auto corrected_angles = view_angles;
		if ( ( !seed_mode || config.rcs.value ) && aim_punch.length_sqr( ) > 0.0001f )
		{
			corrected_angles.x += aim_punch.x;
			corrected_angles.y += aim_punch.y;
			math::helpers::normalize_angles( corrected_angles );
		}

		// seed: o servidor semeia com SHA1( f(pitch), f(yaw), attack tick ), f =
		// round(x*2)/2, sobre o angulo do history + punch, e o attack tick e o
		// player_tick_count do history (shot_stamp_tick). Antes
		// o trigger usava m_nTickBase e mandava o angulo ja com punch (servidor
		// somava de novo): a bala prevista nunca era a real.
		// Sem restricted o trigger caca seed: alem do angulo exato testa os 8
		// baldes de 0.5 graus vizinhos (cada um e outro seed); o desvio vai so
		// no history, a camera nao mexe.
		struct seed_shot
		{
			math::vector3 angles{};
			math::vector3 dir{};
			// escopeta: direcao de cada chumbo (o servidor tira todos do mesmo
			// seed, RandomSeed(seed+1) em 0x180298E90); pellet_count <= 1 = arma comum
			std::array<math::vector3, 16> pellets{};
			int pellet_count{};
			// fora do deterministico: a mesma bala com inaccuracy -tol / +tol
			std::array<math::vector3, 2> variants{};
			int variant_count{};
		};
		std::array<seed_shot, 9> seed_shots{};
		auto seed_shot_count{ 0 };

		// silent correction: em vez dos 9 baldes fixos, cada balde de seed ate
		// silent_fov graus da mira vira candidato e o angulo DENTRO do balde e
		// resolvido para a bala semeada cair no centro do hitbox. Vence o menor
		// desvio da mira; a camera nao mexe (so o history)
		const auto seed_silent = seed_mode && config.trigger_seed_silent.value;
		const auto silent_fov = std::clamp( config.trigger_seed_silent_fov.value, 0.1f, 5.0f );

		struct silent_bucket
		{
			math::vector3 center{};
			math::vector2 spread{};
			float dist{};
		};
		constexpr auto k_silent_steps{ 11 };
		std::array<silent_bucket, ( 2 * k_silent_steps + 1 ) * ( 2 * k_silent_steps + 1 )> silent_buckets{};
		auto silent_bucket_count{ 0 };
		auto hit_dev{ FLT_MAX };
		math::vector3 silent_angles{};

		// desvio "plano" da mira (pitch/yaw em graus): o mesmo nos baldes e nos
		// candidatos, para o corte por distancia do laco ser exato
		const auto plane_dev = [ & ]( const math::vector3& a )
			{
				return std::hypotf( a.x - corrected_angles.x, std::remainderf( a.y - corrected_angles.y, 360.0f ) );
			};

		const auto seeded_dir = [ ]( const math::vector3& angles, const math::vector2& spread )
			{
				math::vector3 forward{}, left{}, up{};
				math::helpers::angle_vectors_left( angles, &forward, &left, &up );
				return ( forward + left * spread.x + up * spread.y ).normalized( );
			};

		auto attack_tick = memory::read<std::int32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );
		if ( seed_mode )
		{
			if ( const auto size = cmd->csgo_user_cmd.input_history_size( ); size > 0 )
			{
				if ( const auto entry = cmd->csgo_user_cmd.mutable_input_history( size - 1 ); entry && entry->has_player_tick_count( ) )
				{
					attack_tick = entry->player_tick_count( );
				}
			}
		}

		if ( seed_silent )
		{
			// baldes de 0,5 grau: seed = SHA1( round( x * 2 ) / 2, ... )
			const auto base_x = std::round( corrected_angles.x * 2.0f ) * 0.5f;
			const auto base_y = std::round( corrected_angles.y * 2.0f ) * 0.5f;
			const auto steps = std::min( static_cast< int >( std::ceil( silent_fov * 2.0f ) ) + 1, k_silent_steps );
			// meia diagonal do balde: um angulo dentro dele fica a ate isso do centro
			constexpr auto k_half_diag{ 0.36f };

			for ( auto i = -steps; i <= steps; ++i )
			{
				for ( auto j = -steps; j <= steps; ++j )
				{
					auto center = math::vector3{ base_x + static_cast< float >( i ) * 0.5f, base_y + static_cast< float >( j ) * 0.5f, 0.0f };
					if ( center.x < -89.0f || center.x > 89.0f )
					{
						continue;
					}

					const auto dist = plane_dev( center );
					if ( dist > silent_fov + k_half_diag )
					{
						continue;
					}

					center.y = std::remainderf( center.y, 360.0f );
					const auto seed = g_shared.get_spread_seed( center, attack_tick );
					const auto spread = g_shared.calculate_spread( static_cast< int >( seed ), std::fminf( ctx.inaccuracy, 1.0f ), ctx.spread, ctx.recoil_index, ctx.item_def_idx, ctx.num_bullets );
					silent_buckets[ static_cast< std::size_t >( silent_bucket_count++ ) ] = { center, spread, dist };
				}
			}

			std::sort( silent_buckets.begin( ), silent_buckets.begin( ) + silent_bucket_count,
				[ ]( const silent_bucket& a, const silent_bucket& b ) { return a.dist < b.dist; } );
		}
		else if ( seed_mode )
		{
			const auto offsets = seed_restricted ? 1 : 9;
			for ( auto i = 0; i < offsets; ++i )
			{
				// 0 = exato, depois os 4 lados e as 4 diagonais
				constexpr float k_offsets[ 9 ][ 2 ]{ { 0, 0 }, { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 }, { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
				auto angles = corrected_angles;
				angles.x += k_offsets[ i ][ 0 ] * 0.5f;
				angles.y += k_offsets[ i ][ 1 ] * 0.5f;
				if ( angles.x < -89.0f || angles.x > 89.0f )
				{
					continue;
				}
				math::helpers::normalize_angles( angles );
				angles.z = 0.0f;

				const auto seed = g_shared.get_spread_seed( angles, attack_tick );

				math::vector3 forward{}, left{}, up{};
				math::helpers::angle_vectors_left( angles, &forward, &left, &up );

				auto& shot = seed_shots[ seed_shot_count++ ];
				shot.angles = angles;
				std::array<math::vector2, 16> spreads{};
				const auto pellets = g_shared.calculate_spread_pellets( static_cast< int >( seed ), std::fminf( ctx.inaccuracy, 1.0f ), ctx.spread, ctx.recoil_index, ctx.item_def_idx, ctx.num_bullets, spreads.data( ), static_cast< int >( spreads.size( ) ) );
				for ( auto p = 0; p < pellets; ++p )
				{
					shot.pellets[ static_cast< std::size_t >( p ) ] = ( forward + left * spreads[ static_cast< std::size_t >( p ) ].x + up * spreads[ static_cast< std::size_t >( p ) ].y ).normalized( );
				}
				shot.pellet_count = ctx.num_bullets > 1 ? pellets : 0;
				shot.dir = shot.pellets[ 0 ];

				if ( seed_tolerance > 0.0f && shot.pellet_count <= 1 )
				{
					for ( const auto scale : { 1.0f - seed_tolerance, 1.0f + seed_tolerance } )
					{
						const auto spread = g_shared.calculate_spread( static_cast< int >( seed ), std::fminf( ctx.inaccuracy * scale, 1.0f ), ctx.spread, ctx.recoil_index, ctx.item_def_idx, ctx.num_bullets );
						shot.variants[ static_cast< std::size_t >( shot.variant_count++ ) ] = seeded_dir( angles, spread );
					}
				}
			}
		}

		auto hit_pawn{ 0ull };
		auto hit_health{ 0 };
		shared::penetration::result pen{};
		shared::lagcomp::record* hit_record{ nullptr };
		auto found{ false };
		// ponto mirado do alvo escolhido (log de miss do impacts)
		math::vector3 hit_point_aim{};
		auto hit_shot{ 0 };

		const auto gather_records = [ & ]( std::uintptr_t pawn ) -> std::array<shared::lagcomp::record*, 3>
			{
				std::array<shared::lagcomp::record*, 3> out{ nullptr, nullptr, nullptr };

				auto records = g_shared.lc( ).get_valid_records( pawn );
				if ( records.empty( ) )
				{
					if ( const auto predicted = g_shared.lc( ).predicted( pawn ) )
					{
						records.push_back( predicted );
					}
				}
				if ( records.empty( ) || !records.front( ) || !records.front( )->valid )
				{
					return out;
				}

				// Backtrack proprio do trigger (janela em ms, stop after N shots);
				// desligado = so a pose atual. O do aim (config.backtrack) nao entra aqui.
				return legit::select_trigger_records( records, config, this->trigger_backtrack_stopped( pawn, config, ctx.current_time ) );
			};

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller(p.ptr) )
			{
				continue;
			}

			if ( !memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
			{
				continue;
			}

			const auto pawn_handle = memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( pawn_handle );

			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto team = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			if ( !local.is_this_other_team( team ) )
			{
				continue;
			}

			const auto health = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
			if ( health <= 0 )
			{
				continue;
			}

			if ( memory::read<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bGunGameImmunity"_hash ) ) )
			{
				continue;
			}

			const auto recs = gather_records( pawn );
			if ( !recs[ 0 ] )
			{
				continue;
			}

			const auto game_scene_node = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			const auto hitbox_set = systems::g_hitboxes.query( game_scene_node );

			for ( const auto rec : recs )
			{
				if ( !rec )
				{
					continue;
				}

				const auto skeleton = g_shared.lc( ).get_skeleton( *rec );

				if ( seed_silent )
				{
					for ( const auto& hb : hitbox_set )
					{
						if ( hb.bone < 0 || hb.bone >= static_cast< int >( skeleton.size( ) ) )
						{
							continue;
						}

						const auto& bone = skeleton[ static_cast< std::size_t >( hb.bone ) ];
						if ( bone.position.length_sqr( ) < 1.0f )
						{
							continue;
						}

						const auto hitgroup = systems::g_hitboxes.hitgroup_from_hitbox( hb.index );
						if ( !trigger_hitgroup_allowed( config, hitgroup, hb.index ) )
						{
							continue;
						}

						const auto capsule_start = bone.rotation.rotate_vector( hb.mins ) + bone.position;
						const auto capsule_end = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
						const auto radius = seed_radius( hb );
						const auto aim = math::helpers::calculate_angle( shoot_position, ( capsule_start + capsule_end ) * 0.5f );

						// o spread tira a bala no maximo uns poucos graus do angulo base
						if ( plane_dev( aim ) > silent_fov + 6.0f )
						{
							continue;
						}

						// alvo ja achado com desvio menor: nenhum candidato deste hitbox ganha
						const auto limit = std::min( silent_fov, hit_dev );

						auto best_dev{ FLT_MAX };
						math::vector3 best_angles{};
						math::vector3 best_dir{};
						auto best_fraction{ 1.0f };

						for ( auto b = 0; b < silent_bucket_count; ++b )
						{
							const auto& bucket = silent_buckets[ static_cast< std::size_t >( b ) ];
							// ordenados por distancia: dai pra frente nada fica abaixo do limite
							if ( bucket.dist - 0.36f > std::min( limit, best_dev ) )
							{
								break;
							}

							// angulo base cuja bala semeada aponta para o centro do hitbox:
							// 3 passos de correcao pelo angulo real da direcao semeada
							auto angles = aim;
							for ( auto it = 0; it < 3; ++it )
							{
								const auto got = math::helpers::calculate_angle( {}, seeded_dir( angles, bucket.spread ) );
								angles.x += aim.x - got.x;
								angles.y += std::remainderf( aim.y - got.y, 360.0f );
							}

							// fica dentro do balde (senao o seed muda)
							angles.x = std::clamp( angles.x, bucket.center.x - 0.24f, bucket.center.x + 0.24f );
							angles.y = bucket.center.y + std::clamp( std::remainderf( angles.y - bucket.center.y, 360.0f ), -0.24f, 0.24f );
							angles.z = 0.0f;
							if ( angles.x < -89.0f || angles.x > 89.0f )
							{
								continue;
							}
							math::helpers::normalize_angles( angles );

							const auto dev = plane_dev( angles );
							if ( dev > limit || dev >= best_dev )
							{
								continue;
							}

							const auto dir = seeded_dir( angles, bucket.spread );
							auto fraction{ 1.0f };
							if ( !g_shared.ray_vs_capsule( shoot_position, dir * ctx.range, capsule_start, capsule_end, radius, fraction ) )
							{
								continue;
							}

							best_dev = dev;
							best_angles = angles;
							best_dir = dir;
							best_fraction = fraction;
						}

						if ( best_dev == FLT_MAX )
						{
							continue;
						}

						// confere o seed do angulo final (o balde assumido pode errar
						// na borda do arredondamento): bala recalculada tem que acertar
						{
							const auto seed = g_shared.get_spread_seed( best_angles, attack_tick );
							const auto spread = g_shared.calculate_spread( static_cast< int >( seed ), std::fminf( ctx.inaccuracy, 1.0f ), ctx.spread, ctx.recoil_index, ctx.item_def_idx, ctx.num_bullets );
							best_dir = seeded_dir( best_angles, spread );
							if ( !g_shared.ray_vs_capsule( shoot_position, best_dir * ctx.range, capsule_start, capsule_end, radius, best_fraction ) )
							{
								continue;
							}

							// fora do deterministico a bala tambem acerta com a
							// inaccuracy +-tol (o solver mirou o centro com a nominal)
							auto robust{ true };
							for ( auto v = 0; v < ( seed_tolerance > 0.0f ? 2 : 0 ) && robust; ++v )
							{
								const auto scale = v == 0 ? 1.0f - seed_tolerance : 1.0f + seed_tolerance;
								const auto variant = g_shared.calculate_spread( static_cast< int >( seed ), std::fminf( ctx.inaccuracy * scale, 1.0f ), ctx.spread, ctx.recoil_index, ctx.item_def_idx, ctx.num_bullets );
								auto variant_fraction{ 1.0f };
								robust = g_shared.ray_vs_capsule( shoot_position, seeded_dir( best_angles, variant ) * ctx.range, capsule_start, capsule_end, radius, variant_fraction );
							}
							if ( !robust )
							{
								this->trigger_debug( 13, ctx.inaccuracy, seed_tolerance * 100.0f );
								continue;
							}
						}

						const auto hit_point = shoot_position + best_dir * ctx.range * best_fraction;
						if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, hit_point ) )
						{
							continue;
						}

						const auto pen_ctx = g_shared.pen( ).prepare_target( pawn, rec );
						shared::penetration::result candidate_pen{};
						if ( !g_shared.pen( ).run( shoot_position, hit_point, pen_ctx, local.pawn, local.team, candidate_pen ) )
						{
							continue;
						}

						if ( candidate_pen.penetrated && ( seed_restricted || !config.trigger_autowall.value ) )
						{
							continue;
						}

						if ( !damage_ok( candidate_pen, health ) )
						{
							continue;
						}

						hit_pawn = pawn;
						hit_health = health;
						hit_record = rec;
						pen = candidate_pen;
						hit_dev = best_dev;
						silent_angles = best_angles;
						hit_point_aim = hit_point;
						found = true;
					}
				}
				else if ( seed_mode )
				{
					// o candidato de menor desvio ganha; um alvo ja achado com
					// desvio menor nao e trocado por outro mais longe da mira
					auto rec_hit{ false };
					for ( auto s = 0; s < seed_shot_count && !rec_hit; ++s )
					{
						if ( found && s > hit_shot )
						{
							break;
						}

						// escopeta: soma o dano de todos os chumbos que caem num hitbox
						// permitido (cada um bate no 1o hitbox do caminho). O tiro vale
						// se a soma passar no min damage, nao so o 1o chumbo
						if ( seed_shots[ s ].pellet_count > 1 )
						{
							shared::penetration::result best_pellet{};
							auto total_damage{ 0.0f };
							auto pellets_hit{ 0 };
							math::vector3 best_pellet_point{};

							for ( auto pi = 0; pi < seed_shots[ s ].pellet_count; ++pi )
							{
								const auto& pellet_dir = seed_shots[ s ].pellets[ static_cast< std::size_t >( pi ) ];

								const systems::hitboxes::entry* near_hb{ nullptr };
								auto near_fraction{ FLT_MAX };
								for ( const auto& hb : hitbox_set )
								{
									if ( hb.bone < 0 || hb.bone >= static_cast< int >( skeleton.size( ) ) )
									{
										continue;
									}

									const auto& bone = skeleton[ static_cast< std::size_t >( hb.bone ) ];
									if ( bone.position.length_sqr( ) < 1.0f )
									{
										continue;
									}

									const auto capsule_start = bone.rotation.rotate_vector( hb.mins ) + bone.position;
									const auto capsule_end = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
									const auto radius = seed_radius( hb );

									auto fraction{ 1.0f };
									if ( g_shared.ray_vs_capsule( shoot_position, pellet_dir * ctx.range, capsule_start, capsule_end, radius, fraction ) && fraction < near_fraction )
									{
										near_fraction = fraction;
										near_hb = &hb;
									}
								}

								if ( !near_hb || !trigger_hitgroup_allowed( config, systems::g_hitboxes.hitgroup_from_hitbox( near_hb->index ), near_hb->index ) )
								{
									continue;
								}

								const auto hit_point = shoot_position + pellet_dir * ctx.range * near_fraction;
								if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, hit_point ) )
								{
									continue;
								}

								const auto pen_ctx = g_shared.pen( ).prepare_target( pawn, rec );
								shared::penetration::result pellet_pen{};
								if ( !g_shared.pen( ).run( shoot_position, hit_point, pen_ctx, local.pawn, local.team, pellet_pen ) )
								{
									continue;
								}

								if ( pellet_pen.penetrated && ( seed_restricted || !config.trigger_autowall.value ) )
								{
									continue;
								}

								if ( !trigger_hitgroup_allowed( config, pellet_pen.hitgroup, pellet_pen.hitbox ) )
								{
									continue;
								}

								total_damage += pellet_pen.damage;
								++pellets_hit;
								if ( pellets_hit == 1 || pellet_pen.damage > best_pellet.damage )
								{
									best_pellet = pellet_pen;
									best_pellet_point = hit_point;
								}
							}

							if ( pellets_hit == 0 )
							{
								continue;
							}

							best_pellet.damage = total_damage;
							if ( !damage_ok( best_pellet, health ) )
							{
								continue;
							}

							if ( !found || s < hit_shot || best_pellet.damage > pen.damage )
							{
								hit_pawn = pawn;
								hit_health = health;
								hit_record = rec;
								pen = best_pellet;
								hit_point_aim = best_pellet_point;
								hit_shot = s;
								found = true;
							}

							rec_hit = true;
							continue;
						}

						const auto& bullet_dir = seed_shots[ s ].dir;
						for ( const auto& hb : hitbox_set )
						{
							if ( hb.bone < 0 || hb.bone >= static_cast< int >( skeleton.size( ) ) )
							{
								continue;
							}

							const auto& bone = skeleton[ static_cast< std::size_t >( hb.bone ) ];
							if ( bone.position.length_sqr( ) < 1.0f )
							{
								continue;
							}

							const auto capsule_start = bone.rotation.rotate_vector( hb.mins ) + bone.position;
							const auto capsule_end = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
							// sem restricted a capsula e a inteira (restricted mantem a
							// folga de 0.9 do raio)
							const auto radius = seed_radius( hb );

							auto fraction{ 1.0f };
							if ( !g_shared.ray_vs_capsule( shoot_position, bullet_dir * ctx.range, capsule_start, capsule_end, radius, fraction ) )
							{
								continue;
							}

							// inaccuracy nao deterministica: a mesma bala com +-tol
							// tem que cair na mesma capsula
							auto robust{ true };
							for ( auto v = 0; v < seed_shots[ s ].variant_count && robust; ++v )
							{
								auto variant_fraction{ 1.0f };
								robust = g_shared.ray_vs_capsule( shoot_position, seed_shots[ s ].variants[ static_cast< std::size_t >( v ) ] * ctx.range, capsule_start, capsule_end, radius, variant_fraction );
							}
							if ( !robust )
							{
								this->trigger_debug( 13, ctx.inaccuracy, seed_tolerance * 100.0f );
								continue;
							}

							const auto hitgroup = systems::g_hitboxes.hitgroup_from_hitbox( hb.index );

							if ( !trigger_hitgroup_allowed( config, hitgroup, hb.index ) )
							{
								continue;
							}

							const auto hit_point = shoot_position + bullet_dir * ctx.range * fraction;
							if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, hit_point ) )
							{
								continue;
							}
							const auto pen_ctx = g_shared.pen( ).prepare_target( pawn, rec );

							shared::penetration::result candidate_pen{};
							if ( !g_shared.pen( ).run( shoot_position, hit_point, pen_ctx, local.pawn, local.team, candidate_pen ) )
							{
								continue;
							}

							if ( candidate_pen.penetrated && ( seed_restricted || !config.trigger_autowall.value ) )
							{
								continue;
							}

							if ( !damage_ok( candidate_pen, health ) )
							{
								continue;
							}

							if ( !found || s < hit_shot || candidate_pen.damage > pen.damage )
							{
								hit_pawn = pawn;
								hit_health = health;
								hit_record = rec;
								pen = candidate_pen;
								hit_point_aim = hit_point;
								hit_shot = s;
								found = true;
							}

							rec_hit = true;
							break;
						}
					}
				}
				else
				{
					const systems::hitboxes::entry* closest_hb{ nullptr };
					auto closest_fov{ FLT_MAX };

					for ( const auto& entry : hitbox_set )
					{
						if ( entry.bone < 0 || entry.bone >= static_cast< int >( skeleton.size( ) ) )
						{
							continue;
						}

						const auto& bone = skeleton[ static_cast< std::size_t >( entry.bone ) ];
						if ( bone.position.length_sqr( ) < 1.0f )
						{
							continue;
						}

						const auto center = bone.rotation.rotate_vector( ( entry.mins + entry.maxs ) * 0.5f ) + bone.position;
						const auto aim = math::helpers::calculate_angle( shoot_position, center );
						const auto fov = math::helpers::angle_distance( corrected_angles, aim );

						if ( fov > 2.0f )
						{
							continue;
						}

						if ( !trigger_hitgroup_allowed( config, systems::g_hitboxes.hitgroup_from_hitbox( entry.index ), entry.index ) )
						{
							continue;
						}

						if ( fov < closest_fov )
						{
							closest_fov = fov;
							closest_hb = &entry;
						}
					}

					if ( !closest_hb )
					{
						continue;
					}

					const auto& bone = skeleton[ static_cast< std::size_t >( closest_hb->bone ) ];
					const auto target_point = bone.rotation.rotate_vector( ( closest_hb->mins + closest_hb->maxs ) * 0.5f ) + bone.position;
					if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, target_point ) )
					{
						continue;
					}
					const auto pen_ctx = g_shared.pen( ).prepare_target( pawn, rec );

					shared::penetration::result candidate_pen{};
					if ( !g_shared.pen( ).run( shoot_position, target_point, pen_ctx, local.pawn, local.team, candidate_pen ) )
					{
						continue;
					}

					if ( candidate_pen.penetrated && !config.trigger_autowall.value )
					{
						continue;
					}

					if ( !damage_ok( candidate_pen, health ) )
					{
						continue;
					}

					if ( !found || candidate_pen.damage > pen.damage )
					{
						hit_pawn = pawn;
						hit_health = health;
						hit_record = rec;
						pen = candidate_pen;
						hit_point_aim = target_point;
						found = true;
					}
				}
			}
		}

		if ( !found )
		{
			// pending nao zera aqui: a folga de 100 ms em m_trigger_last_found
			// decide se o delay recomeca
			return false;
		}

		if ( !trigger_hitgroup_allowed( config, pen.hitgroup, pen.hitbox ) )
		{
			this->m_trigger_pending_pawn = 0;
			return false;
		}

		if ( !damage_ok( pen, hit_health ) )
		{
			this->m_trigger_pending_pawn = 0;
			return false;
		}

		// alvo valido na mira: o autostop freia no proximo comando
		if ( config.trigger_auto_stop.value )
		{
			this->m_should_stop = true;
		}

		// o delay conta desde o alvo aparecer na mira, inclusive enquanto
		// o auto scope ou a precisao ainda seguram o tiro. Vale em todos os
		// modos (antes o seed sem restricted pulava o delay inteiro). Folga de
		// 100 ms: no seed a bala semeada acerta num tick e erra no outro, e
		// cada erro reiniciava a contagem
		if ( this->m_trigger_pending_pawn != hit_pawn || ctx.current_time - this->m_trigger_last_found > 0.1f
			|| ctx.current_time < this->m_trigger_last_found )
		{
			this->m_trigger_pending_pawn = hit_pawn;
			this->m_trigger_delay_start = ctx.current_time;
		}
		this->m_trigger_last_found = ctx.current_time;

		// auto scope: sniper sem zoom aperta IN_ATTACK2 e nao atira ate estar
		// scopado (o aperto antecipado, com inimigo perto da mira, ja roda em
		// on_create_move)
		if ( config.trigger_auto_scope.value && ctx.weapon_type == cstypes::weapon_type::sniper && !ctx.is_scoped )
		{
			this->trigger_press_scope( cmd );
			return false;
		}

		// hitchance: so fora do seed ou com restricted (o seed ja garante a bala)
		if ( full_checks )
		{
			const auto skeleton = g_shared.lc( ).get_skeleton( *hit_record );
			const auto game_scene_node = memory::read<std::uintptr_t>( hit_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			const auto hitbox_set = systems::g_hitboxes.query( game_scene_node );

			const systems::hitboxes::entry* best_hb{ nullptr };

			for ( const auto& entry : hitbox_set )
			{
				if ( entry.index == pen.hitbox )
				{
					best_hb = &entry;
					break;
				}
			}

			if ( best_hb && best_hb->bone >= 0 && best_hb->bone < static_cast< int >( skeleton.size( ) ) )
			{
				hit_record->apply( );
				const auto hc = g_shared.calculate_hitchance( shoot_position, corrected_angles, *best_hb, skeleton[ static_cast< std::size_t >( best_hb->bone ) ], ctx.inaccuracy, ctx.spread );
				hit_record->restore( );

				const auto min_hc = static_cast< float >( config.trigger_hitchance.value ) / 100.0f;
				if ( hc < min_hc && !g_shared.is_max_accuracy( ctx.inaccuracy ) )
				{
					// segura sem zerar o delay: o auto stop ainda esta freando e a
					// precisao sobe sozinha (zerar empurrava o delay para depois)
					this->trigger_debug( 5, hc * 100.0f, min_hc * 100.0f );
					this->trigger_accuracy_duck( config );
					return false;
				}
			}
		}

		// min accuracy: segura o tiro (sem zerar o delay) ate a arma assentar.
		// Seed sem restricted no ar nao passa por ela: no ar a precisao nunca
		// chega perto da de parado (AWP 0%) e o seed ja decide se a bala acerta
		// (10-18: "seed nao mata pulando", log "waiting accuracy 0/55%")
		const auto seed_airborne = seed_mode && !seed_restricted && ( this->m_trigger_shot.jump || !this->m_trigger_shot.on_ground_post );
		if ( config.trigger_min_accuracy.value > 0 && !seed_airborne )
		{
			const auto min_accuracy = static_cast< float >( std::clamp( config.trigger_min_accuracy.value, 0, 100 ) ) / 100.0f;
			const auto accuracy = weapon_accuracy( ctx.inaccuracy );
			if ( accuracy < min_accuracy )
			{
				this->trigger_debug( 4, accuracy * 100.0f, min_accuracy * 100.0f );
				this->trigger_accuracy_duck( config );
				return false;
			}
		}

		const auto delay_ms = static_cast< float >( std::max( config.trigger_delay.value, 0 ) );
		const auto elapsed_ms = ( ctx.current_time - this->m_trigger_delay_start ) * 1000.0f;
		if ( elapsed_ms < delay_ms )
		{
			this->trigger_debug( 2, elapsed_ms, delay_ms );
			return false;
		}

		// flick guard: mouse do usuario girando rapido = a mira so esta passando
		// por cima do alvo. Atira so se ela ja esta nele ha trigger_flick_settle
		// ms (m_trigger_delay_start = alvo apareceu na mira). Nao zera o delay:
		// o flick freando em cima do inimigo libera o tiro no tick seguinte
		if ( config.trigger_flick_guard.value && this->m_flick_speed >= 0.0f )
		{
			auto limit = config.trigger_flick_speed.value;
			limit = std::isfinite( limit ) ? std::clamp( limit, 0.5f, 10.0f ) : 2.0f;
			if ( this->m_flick_speed > limit )
			{
				const auto settle_ms = static_cast< float >( std::clamp( config.trigger_flick_settle.value, 0, 500 ) );
				if ( elapsed_ms < settle_ms )
				{
					this->trigger_debug( 10, this->m_flick_speed, limit );
					return false;
				}
			}
		}

		// visible delay: tempo desde o inimigo ficar VISIVEL (qualquer osso, nao
		// precisa estar na mira). So para tiro visivel; wallbang nao tem
		// "aparecer na tela" e fica so com o delay normal
		if ( config.trigger_visible_delay.value > 0 && !pen.penetrated )
		{
			const auto visible_for = this->trigger_visible_for( hit_pawn );
			const auto visible_ms = static_cast< float >( std::clamp( config.trigger_visible_delay.value, 0, 1000 ) );
			if ( visible_for < 0.0f || visible_for * 1000.0f < visible_ms )
			{
				this->trigger_debug( 3, std::max( visible_for, 0.0f ) * 1000.0f, visible_ms );
				return false;
			}
		}

		// Perception gate (independente do trigger_visible_delay): quando ligado,
		// o trigger so pode atirar depois que o perception_gate liberou o
		// estimulo enemy_visible desse alvo. Delay vem da sessao (log-normal,
		// nao fixo), com penalidade por FOV/flash. Alvos atras de parede
		// (penetrated) passam direto - humano nao "ve" wallbangs com os olhos.
		if ( ::settings::g_misc.humanize_perception.value && !pen.penetrated )
		{
			const auto entity_key = static_cast< int >( hit_pawn & 0xFFFFFFF );
			if ( !humanize::perception::is_perceived(
			         humanize::perception::stimulus_kind::enemy_visible, entity_key ) )
			{
				this->trigger_debug( 3, 0.0f, 0.0f );
				return false;
			}
		}

		if ( !fire )
		{
			return true;
		}

		if ( seed_silent )
		{
			this->trigger_debug( 7, hit_dev, ctx.inaccuracy );
		}
		else
		{
			this->trigger_debug( 6, static_cast< float >( seed_mode ? hit_shot : -1 ), ctx.inaccuracy );
		}

		g_shared.last_shoot_tick( ) = memory::read<std::int32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );

		// stop after N shots (backtrack do trigger): conta tiros seguidos no mesmo
		// alvo; pausa > 1 s ou alvo novo zera a sequencia.
		if ( hit_pawn != this->m_trigger_bt_pawn || ctx.current_time - this->m_trigger_bt_last_shot > 1.0f )
		{
			this->m_trigger_bt_pawn = hit_pawn;
			this->m_trigger_bt_shots = 0;
		}
		++this->m_trigger_bt_shots;
		this->m_trigger_bt_last_shot = ctx.current_time;

		// agachado pelo accuracy crouch: segue agachado no tiro e um pouco
		// depois (o servidor roda UpdateAccuracyPenalty antes do disparo com o
		// FL_DUCKING deste comando; soltar agora subiria a penalidade p/ o piso
		// de pe justo no tiro)
		if ( this->m_trigger_duck_held )
		{
			this->m_trigger_duck_until = ctx.current_time + 0.25f;
		}

		const auto record_stamp = shared::lagcomp::render_stamp_for( *hit_record );
		const auto input_history_size = cmd->csgo_user_cmd.input_history_size( );
		// seed: history = angulo semeado - punch (o servidor soma o punch de
		// volta e chega exatamente no angulo do seed previsto). Tiro normal:
		// history nativo (view), a bala sai em view + punch = corrected_angles
		auto history_angles = seed_mode
			? math::vector3{ view_angles.x - aim_punch.x, view_angles.y - aim_punch.y, 0.0f }
			: math::vector3{ view_angles.x, view_angles.y, 0.0f };
		if ( seed_silent )
		{
			history_angles = math::vector3{ silent_angles.x - aim_punch.x, silent_angles.y - aim_punch.y, 0.0f };
			math::helpers::normalize_angles( history_angles );
		}
		else if ( seed_mode && hit_shot < seed_shot_count )
		{
			const auto& shot_angles = seed_shots[ hit_shot ].angles;
			history_angles = math::vector3{ shot_angles.x - aim_punch.x, shot_angles.y - aim_punch.y, 0.0f };
			math::helpers::normalize_angles( history_angles );
		}

		for ( auto i = 0; i < input_history_size; ++i )
		{
			const auto entry = cmd->csgo_user_cmd.mutable_input_history( i );
			if ( !entry )
			{
				continue;
			}

			if ( const auto angles = entry->mutable_view_angles( ) )
			{
				angles->set_x( history_angles.x );
				angles->set_y( history_angles.y );
			}

			// Servidor volta clamp( render ) - ( L + 1 ): carimbo do record
			// (render tick/fracao do ring na captura = pose que o cliente via).
			entry->set_render_tick_count( record_stamp.tick );
			entry->set_render_tick_fraction( record_stamp.frac );

			if ( entry->has_sv_interp0( ) )
			{
				const auto interp = entry->mutable_sv_interp0( );
				interp->set_src_tick( -1 );
				interp->set_dst_tick( -1 );
				interp->set_frac( 0.0f );
			}

			if ( entry->has_sv_interp1( ) )
			{
				const auto interp = entry->mutable_sv_interp1( );
				interp->set_src_tick( -1 );
				interp->set_dst_tick( -1 );
				interp->set_frac( 0.0f );
			}

			if ( entry->has_cl_interp( ) )
			{
				const auto interp = entry->mutable_cl_interp( );
				interp->set_frac( 0.0f );
			}
		}

		cmd->buttons.value |= cstypes::command_buttons::in_attack;
		cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;

		if ( input_history_size > 0 )
		{
			cmd->csgo_user_cmd.set_attack1_start_history_index( input_history_size - 1 );
		}

		// tiro do trigger entra no rastreio do impacts: o log
		// de miss compara impacto x record, olho x servidor e inaccuracy x
		// servidor e da o motivo (spread / prediction / lagcomp / animation).
		// Linha "[trigger miss] ..." no amphs_init.log (ou console)
		{
			features::misc::impacts::shot_diag shot_info{};
			shot_info.valid = true;
			shot_info.aim_point = hit_point_aim;
			shot_info.record_tick = hit_record->tick;
			shot_info.render_tick = record_stamp.tick;
			shot_info.render_frac = record_stamp.frac;
			shot_info.render_from_ring = record_stamp.from_ring;
			shot_info.player_tick = attack_tick;
			shot_info.tick_base = memory::read<std::int32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );
			shot_info.no_spread = seed_mode;
			shot_info.ns_exact = seed_mode && !this->m_trigger_shot_unpredictable;
			shot_info.needed_hc = full_checks ? static_cast< float >( config.trigger_hitchance.value ) / 100.0f : 0.0f;
			shot_info.inaccuracy = ctx.inaccuracy;
			shot_info.inaccuracy_pre = this->m_trigger_shot.pre;
			shot_info.jump = this->m_trigger_shot.jump;
			shot_info.penetrated = pen.penetrated;
			shot_info.current_pose = hit_record->current_pose;
			shot_info.extrapolated = hit_record->extrapolated;
			shot_info.weapon_def = ctx.item_def_idx;
			if ( const auto unlag = shared::lagcomp::window( ) )
			{
				shot_info.now_tick = unlag->now_tick;
				shot_info.record_age = unlag->now_tick - hit_record->tick;
				shot_info.edge_ticks = hit_record->tick - unlag->floor_tick( );
				shot_info.lerp_ticks = unlag->lerp_ticks;
				shot_info.latency = unlag->latency;
				shot_info.from_ring = unlag->from_ring;
			}

			// angulo base da bala no servidor = history + punch
			auto shot_angles = math::vector3{ history_angles.x + aim_punch.x, history_angles.y + aim_punch.y, 0.0f };
			math::helpers::normalize_angles( shot_angles );
			features::misc::g_impacts.on_boom( hit_pawn, pen.hitgroup, pen.damage, seed_mode ? 1.0f : 0.0f, ctx.inaccuracy, ctx.spread, shot_angles, shoot_position, hit_record->tick, g_shared.lc( ).get_skeleton( *hit_record ), &shot_info );
		}

		// burst: ms extras segurando o ataque depois do tiro (0 = so o hold humano)
		const auto burst = static_cast< float >( std::clamp( config.trigger_burst.value, 0, 100 ) ) / 1000.0f;
		this->m_trigger_release_time = ctx.current_time + random::hold_duration( ) + burst;
		return true;
	}

	void legit::revolver_trigger( systems::input::usercmd* cmd, int cock_ticks, const math::vector3& shoot_position, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local )
	{
		// o usuario puxando o gatilho na mao: deixa (o botao do comando vem do
		// input real a cada tick, o nosso aperto nao persiste)
		if ( cmd->buttons.value & cstypes::command_buttons::in_attack )
		{
			return;
		}

		constexpr auto k_cock_fov{ 15.0f };
		// fallback sem o campo de schema: ciclo de engatilhar do R8
		constexpr auto k_cock_ticks_fallback{ 13 };

		// O R8 dispara sozinho no primeiro comando com client_tick >=
		// m_nPostponeFireReadyTicks enquanto o gatilho segue puxado (INT_MAX/0 =
		// nao esta engatilhando). Antes contava 13 ticks no chute: se o cao
		// ficava pronto antes, o tiro saia sozinho onde a mira estivesse; se
		// ficava depois, saia atrasado e fora do carimbo do trigger.
		// 10-09 22:55: comparar com o client_tick deixava o servidor disparar
		// antes (o client_tick anda atras do tick em que ESTE comando roda) - o
		// botao seguia puxado, o cao rearmava e o R8 atirava sem parar. O
		// comando roda no m_nTickBase; uma margem de 1 tick solta/decide antes.
		const auto base_cmd = cmd->csgo_user_cmd.base( );
		const auto tick_base = memory::read<int>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );
		const auto client_tick = base_cmd ? base_cmd->client_tick( ) : tick_base;
		const auto ready_tick = this->m_trigger_r8_ready_tick;
		const auto have_ready = ready_tick > 0 && ready_tick != std::numeric_limits<int>::max( );
		const auto schema_ok = SCHEMA( "C_CSWeaponBase", "m_nPostponeFireReadyTicks"_hash ) != 0;

		const auto release = [ & ]( )
			{
				cmd->buttons.value &= ~cstypes::command_buttons::in_attack;
				cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
				cmd->buttons.value_scroll &= ~cstypes::command_buttons::in_attack;
				cmd->csgo_user_cmd.set_attack1_start_history_index( -1 );
			};

		if ( cock_ticks == 0 )
		{
			this->m_trigger_r8_clip_start = this->m_trigger_r8_clip;
		}
		else if ( this->m_trigger_r8_clip >= 0 && this->m_trigger_r8_clip_start >= 0 && this->m_trigger_r8_clip < this->m_trigger_r8_clip_start )
		{
			// a bala saiu sem o trigger decidir (tick previsto errado): solta e
			// encerra o ciclo - nunca seguir puxando, senao rearma e atira de novo
			logging::console::print( "[trigger] r8 fired on its own: cock {} ticks, ready {}, tickbase {}, client {}\n", cock_ticks, ready_tick, tick_base, client_tick );
			release( );
			return;
		}

		auto fires_now = false;
		if ( cock_ticks > 0 )
		{
			fires_now = schema_ok ? ( have_ready && tick_base + 1 >= ready_tick ) : cock_ticks >= k_cock_ticks_fallback;
		}

		if ( fires_now )
		{
			// cao pronto: o gatilho segue puxado so se o trigger atirar agora
			// (o carimbo do tiro vale para ESTE tick); senao solta, porque o
			// tiro sairia sozinho na direcao errada, e o ciclo recomeca
			const auto fired = this->apply_triggerbot( cmd, shoot_position, view_angles, aim_punch, config, local );
			logging::console::print( "[trigger] r8 hammer ready: cock {} ticks, ready {}, tickbase {}, client {} -> {}\n",
				cock_ticks, ready_tick, tick_base, client_tick, fired ? "fire" : "no target, release" );
			if ( !fired )
			{
				release( );
			}
			return;
		}

		// alvo ja na mira ou inimigo visivel perto dela: engatilha. O plano
		// roda todo tick para delay/visible delay contarem durante o ciclo
		const auto wants = this->apply_triggerbot( cmd, shoot_position, view_angles, aim_punch, config, local, false );
		// atras da parede o inimigo nao entra no rastreio de visibilidade: com
		// tiro atravessando liberado (seed sem restricted / autowall) qualquer
		// inimigo perto da mira tambem engatilha
		const auto walls = config.trigger_autowall.value && !( config.give_me_your_seed.value && config.trigger_seed_restricted.value );
		if ( cock_ticks == 0 && !wants && !this->trigger_enemy_near( k_cock_fov )
			&& !( walls && this->enemy_near_through_walls( shoot_position, view_angles, k_cock_fov, local, trigger_wall_damage( config ) ) ) )
		{
			return;
		}

		// segura como um humano: borda de "pressionado" so no primeiro tick do
		// ciclo; nos seguintes o botao so continua baixo (antes marcava
		// value_changed todo tick, o servidor via um aperto novo por tick)
		cmd->buttons.value |= cstypes::command_buttons::in_attack;
		if ( cock_ticks == 0 )
		{
			cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
			cmd->buttons.value_scroll |= cstypes::command_buttons::in_attack;

			if ( const auto history_index = cmd->csgo_user_cmd.input_history_size( ) - 1; history_index >= 0 )
			{
				cmd->csgo_user_cmd.set_attack1_start_history_index( history_index );
			}
		}

		// trava de seguranca: sem o campo pronto depois de ~1 s puxando (schema
		// errado/arma trocada), solta e recomeca em vez de segurar para sempre
		if ( cock_ticks > 64 )
		{
			logging::console::print( "[trigger] r8 hammer never ready after 64 ticks (ready {}, tickbase {}), releasing\n", ready_tick, tick_base );
			release( );
			return;
		}

		this->m_trigger_cock_ticks = cock_ticks + 1;
	}

	float legit::trigger_wall_damage( const settings::combat::legitbot::weapon_group& config )
	{
		return config.trigger_damage_override.value
			? static_cast< float >( std::clamp( config.trigger_damage_override_value.value, 1, 130 ) )
			: static_cast< float >( config.trigger_wall_min_damage.value );
	}

	bool legit::enemy_near_through_walls( const math::vector3& shoot_position, const math::vector3& view_angles, float max_fov, const systems::local::snapshot& local, float wall_damage ) const
	{
		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller( p.ptr ) )
			{
				continue;
			}

			if ( !memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ) );
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			if ( !local.is_this_other_team( memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ) ) )
			{
				continue;
			}

			// sem record valido = fora da rede (dormente): posicao velha
			const auto records = g_shared.lc( ).get_valid_records( pawn );
			if ( records.empty( ) || !records.front( ) )
			{
				continue;
			}

			// cabeca e peito pelos ossos do record (antes: so o peito estimado
			// pela origem - atras da parede o peito da ~20 de dano e o auto stop
			// nunca freava mesmo com tiro de cabeca letal atravessando)
			const auto skeleton = g_shared.lc( ).get_skeleton( *records.front( ) );
			const auto health = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
			const auto pen_ctx = wall_damage >= 0.0f ? g_shared.pen( ).prepare_target( pawn, records.front( ) ) : shared::penetration::run_context{};

			for ( const auto bone_id : { cstypes::bone_ids::head, cstypes::bone_ids::spine_3 } )
			{
				const auto bone_index = static_cast< std::size_t >( bone_id );
				if ( bone_index >= skeleton.size( ) || skeleton[ bone_index ].position.length_sqr( ) < 1.0f )
				{
					continue;
				}

				const auto& point = skeleton[ bone_index ].position;
				if ( math::helpers::angle_distance( view_angles, math::helpers::calculate_angle( shoot_position, point ) ) > max_fov )
				{
					continue;
				}

				if ( wall_damage < 0.0f )
				{
					return true;
				}

				// a bala chega com dano? (visivel tambem conta)
				shared::penetration::result pen{};
				if ( g_shared.pen( ).run( shoot_position, point, pen_ctx, local.pawn, local.team, pen )
					&& pen.damage >= std::min( wall_damage, static_cast< float >( std::max( health, 1 ) ) ) )
				{
					return true;
				}
			}
		}

		return false;
	}

	bool legit::hold_trigger( systems::input::usercmd* cmd, const settings::combat::legitbot::weapon_group& config )
	{
		if ( this->m_trigger_release_time <= 0.0f )
		{
			return false;
		}

		const auto& ctx = g_shared.ctx( );
		const auto user_held = ( cmd->buttons.value & cstypes::command_buttons::in_attack ) != 0;
		const auto burst = config.trigger_burst.value > 0;

		// fim do hold consome este tick sem atirar: da a borda de soltura antes
		// do proximo tiro (marcada quando o usuario nao esta segurando)
		const auto release = [ & ]( )
			{
				this->m_trigger_release_time = 0.0f;
				this->m_trigger_pending_pawn = 0;
				if ( !user_held )
				{
					cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
				}
				return true;
			};

		// relogio voltou (troca de mapa) tambem encerra
		const auto remaining = this->m_trigger_release_time - ctx.current_time;
		if ( remaining <= 0.0f || remaining > 1.0f )
		{
			return release( );
		}

		// burst 0 = um tiro so: solta 1 tick antes da arma ficar pronta de novo
		// (o comando roda no m_nTickBase; mesma margem do R8). Segurar ate ali
		// e seguro: a arma ainda cicla e o botao baixo nao dispara nada
		if ( !burst && ctx.weapon )
		{
			const auto local = systems::g_local.get( );
			const auto tick_base = memory::read<int>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );
			const auto next_primary = memory::read<int>( ctx.weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"_hash ) );
			if ( tick_base >= g_shared.last_shoot_tick( ) + 2 && tick_base + 1 >= next_primary )
			{
				return release( );
			}
		}

		// segue puxado como um humano: a borda de aperto foi no tick do tiro;
		// marcar value_changed todo tick e um aperto novo por tick para o
		// servidor (refire em pistola semi). Burst mantem o aperto por tick (e o
		// que dispara de novo nas semi)
		cmd->buttons.value |= cstypes::command_buttons::in_attack;
		if ( burst )
		{
			cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
		}

		if ( config.trigger_auto_stop.value )
		{
			this->m_should_stop = true;
		}

		return true;
	}

	void legit::update_trigger_visibility( const math::vector3& shoot_position, const math::vector3& predicted_position, const math::vector3& view_angles, const systems::local::snapshot& local )
	{
		const auto& ctx = g_shared.ctx( );
		const auto tick = ctx.current_tick;

		// buraco de ticks (flash, morto, trigger desligado): ninguem foi visto
		// continuamente, recomeca do zero. Folga de 4 ticks para fps baixo
		const auto continuous = this->m_visibility_tick != 0 && tick >= this->m_visibility_tick && tick - this->m_visibility_tick <= 4;
		if ( !continuous )
		{
			this->m_visibility = {};
		}
		this->m_visibility_tick = tick;

		// poucos ossos espalhados pelo corpo bastam
		static constexpr std::uint32_t k_probe_bones[ ]
		{
			cstypes::bone_ids::head,
			cstypes::bone_ids::spine_3,
			cstypes::bone_ids::pelvis,
			cstypes::bone_ids::left_knee,
			cstypes::bone_ids::right_knee,
		};

		// a predicao (olho daqui a alguns ticks) so e testada perto da mira:
		// e o que importa para auto stop / auto scope e corta trace a toa
		constexpr auto k_predict_fov{ 20.0f };
		const auto predict = ( predicted_position - shoot_position ).length_sqr( ) > 0.25f;

		std::array<visibility_entry, k_max_visibility> next{};
		auto count{ 0 };

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( count >= k_max_visibility )
			{
				break;
			}

			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller( p.ptr ) )
			{
				continue;
			}

			if ( !memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
			{
				continue;
			}

			const auto pawn_handle = memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( pawn_handle );
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto team = memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			if ( !local.is_this_other_team( team ) )
			{
				continue;
			}

			if ( memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) <= 0 )
			{
				continue;
			}

			auto visible_now{ false };
			auto visible_soon{ false };
			auto best_fov{ 180.0f };

			for ( const auto bone_id : k_probe_bones )
			{
				const auto point = systems::g_bones.get( pawn, bone_id ).position;
				if ( !std::isfinite( point.x ) || !std::isfinite( point.y ) || !std::isfinite( point.z ) || point.length_sqr( ) < 1.0f )
				{
					continue;
				}

				// atras de smoke (so coletada com o disabler de smoke) nao conta
				if ( this->m_smoke_count > 0 && this->line_through_smoke( shoot_position, point ) )
				{
					continue;
				}

				const auto fov = math::helpers::angle_distance( view_angles, math::helpers::calculate_angle( shoot_position, point ) );

				const auto tr = systems::g_tracing.trace( shoot_position, point, local.pawn );
				if ( features::esp::player_visibility::trace_visible( tr.hit_entity, pawn, tr.fraction, tr.all_solid ) )
				{
					visible_now = true;
					best_fov = std::min( best_fov, fov );
					continue;
				}

				if ( predict && fov <= k_predict_fov )
				{
					const auto ptr = systems::g_tracing.trace( predicted_position, point, local.pawn );
					if ( features::esp::player_visibility::trace_visible( ptr.hit_entity, pawn, ptr.fraction, ptr.all_solid ) )
					{
						visible_soon = true;
						best_fov = std::min( best_fov, fov );
					}
				}
			}

			if ( !visible_now && !visible_soon )
			{
				continue;
			}

			auto since{ -1.0f };
			auto previously_visible = false;
			if ( visible_now )
			{
				since = ctx.current_time;
				for ( const auto& e : this->m_visibility )
				{
					if ( e.pawn == pawn && e.since >= 0.0f )
					{
						since = e.since;
						previously_visible = true;
						break;
					}
				}

				// Perception gate: inimigo NOVO em LOS vira um estimulo
				// (`enemy_visible`) com delay log-normal. O trigger passa a
				// consumir isto em vez de reagir no primeiro frame visivel.
				if ( !previously_visible && ::settings::g_misc.humanize_perception.value )
				{
					// pawn como int-chave: estavel enquanto o alvo existir
					const auto entity_key = static_cast< int >( pawn & 0xFFFFFFF );
					humanize::perception::submit(
						humanize::perception::stimulus_kind::enemy_visible,
						entity_key, ctx.current_tick, best_fov );
				}
			}

			next[ static_cast< std::size_t >( count++ ) ] = { pawn, since, best_fov };
		}

		this->m_visibility = next;
	}

	float legit::trigger_visible_for( std::uintptr_t pawn ) const
	{
		if ( !pawn || this->m_visibility_tick == 0 )
		{
			return -1.0f;
		}

		for ( const auto& e : this->m_visibility )
		{
			if ( e.pawn == pawn )
			{
				return e.since < 0.0f ? -1.0f : std::max( g_shared.ctx( ).current_time - e.since, 0.0f );
			}
		}

		return -1.0f;
	}

	bool legit::trigger_enemy_near( float max_fov ) const
	{
		if ( this->m_visibility_tick == 0 )
		{
			return false;
		}

		for ( const auto& e : this->m_visibility )
		{
			if ( e.pawn && e.fov <= max_fov )
			{
				return true;
			}
		}

		return false;
	}

	void legit::trigger_press_scope( systems::input::usercmd* cmd )
	{
		// janela de 0.3 s evita ciclar o zoom (awp: 1 -> 2 -> 0) enquanto o
		// m_bIsScoped ainda nao refletiu o aperto
		const auto& ctx = g_shared.ctx( );
		const auto since_press = ctx.current_time - this->m_trigger_scope_time;
		if ( since_press >= 0.0f && since_press <= 0.3f )
		{
			return;
		}

		cmd->buttons.value |= cstypes::command_buttons::in_second_attack;
		cmd->buttons.value_changed |= cstypes::command_buttons::in_second_attack;
		this->m_trigger_scope_time = ctx.current_time;
		this->m_trigger_scope_pressed = true;
		this->trigger_debug( 1 );
	}

	void legit::trigger_accuracy_duck( const settings::combat::legitbot::weapon_group& config )
	{
		if ( !config.trigger_accuracy_crouch.value )
		{
			return;
		}

		// so no chao: no ar o servidor usa o termo de ar, agachar nao ajuda
		if ( ( systems::g_prediction.pre( ).flags & cstypes::entity_flags::on_ground ) == 0 )
		{
			return;
		}

		this->m_trigger_duck_want = true;
		this->trigger_debug( 9 );
	}

	void legit::aim_debug( int reason, float a, float b, float c ) const
	{
		if ( reason < 0 || reason >= static_cast< int >( this->m_aim_debug_time.size( ) ) )
		{
			return;
		}

		const auto now = g_shared.ctx( ).current_time;
		auto& last = this->m_aim_debug_time[ static_cast< std::size_t >( reason ) ];
		if ( now >= last && now - last < 1.0f )
		{
			return;
		}
		last = now;

		switch ( reason )
		{
		case 0: logging::console::print( "[aim] wall point: bullet does not get through (fov {:.1f})\n", a ); break;
		case 1: logging::console::print( "[aim] wall point too weak {:.0f}/{:.0f} dmg (autowall min damage)\n", a, b ); break;
		case 2: logging::console::print( "[aim] target visible: dmg {:.0f}, hp {:.0f}, fov {:.1f}\n", a, b, c ); break;
		case 3: logging::console::print( "[aim] target THROUGH WALL: dmg {:.0f}, hp {:.0f}, fov {:.1f}\n", a, b, c ); break;
		case 4: logging::console::print( "[aim] reaction time: target valid for {:.0f}/{:.0f} ms\n", a, b ); break;
		case 5: logging::console::print( "[aim] first bullet delay: crosshair {:.2f} deg off (hitbox {:.2f}), holding the shot\n", a, b ); break;
		case 6: logging::console::print( "[aim] only while scoped: not scoped\n" ); break;
		case 7: logging::console::print( "[aim] penetration limit: {:.0f} walls > {:.0f}\n", a, b ); break;
		default: break;
		}
	}

	void legit::trigger_debug( int reason, float a, float b )
	{
		// no maximo 1x por segundo por motivo: o log e por comando e lotaria o
		// arquivo
		if ( reason < 0 || reason >= static_cast< int >( this->m_trigger_debug_time.size( ) ) )
		{
			return;
		}

		const auto now = g_shared.ctx( ).current_time;
		auto& last = this->m_trigger_debug_time[ static_cast< std::size_t >( reason ) ];
		if ( now >= last && now - last < 1.0f )
		{
			return;
		}
		last = now;

		switch ( reason )
		{
		case 0: logging::console::print( "[trigger] auto stop: enemy near crosshair\n" ); break;
		case 1: logging::console::print( "[trigger] auto scope: zoom pressed\n" ); break;
		case 2: logging::console::print( "[trigger] waiting delay {:.0f}/{:.0f} ms\n", a, b ); break;
		case 3: logging::console::print( "[trigger] waiting visible delay {:.0f}/{:.0f} ms\n", a, b ); break;
		case 4: logging::console::print( "[trigger] waiting accuracy {:.0f}/{:.0f}%\n", a, b ); break;
		case 5: logging::console::print( "[trigger] hitchance too low {:.0f}/{:.0f}%\n", a, b ); break;
		case 6: logging::console::print( "[trigger] fire (seed shot {:.0f}, inacc {:.4f})\n", a, b ); break;
		case 7: logging::console::print( "[trigger] fire (silent seed, {:.2f} deg off, inacc {:.4f})\n", a, b ); break;
		case 8: logging::console::print( "[trigger] wall shot too weak {:.0f}/{:.0f} dmg (autowall min damage)\n", a, b ); break;
		case 9: logging::console::print( "[trigger] accuracy crouch: ducking while accuracy recovers\n" ); break;
		case 10: logging::console::print( "[trigger] flick guard: mouse {:.1f} deg/tick > {:.1f}, holding\n", a, b ); break;
		case 11: logging::console::print( "[trigger] r8 hammer ready after {:.0f} ticks: {}\n", a, b > 0.5f ? "fire" : "no target, release" ); break;
		case 12: logging::console::print( "[trigger] history shoot position differs {:.2f} u from interpolated eye (using history)\n", a ); break;
		case 14: logging::console::print( "[trigger] air seed: engine tick inacc {:.4f} -> {:.4f}\n", a, b ); break;
		case 13: logging::console::print( "[trigger] seed not robust: inacc {:.4f} (air/moving), bullet leaves capsule at +-{:.0f}%\n", a, b ); break;
		default: break;
		}
	}

	float legit::weapon_accuracy( float inaccuracy )
	{
		// precisao = inaccuracy de parado em pe (modo de tiro atual) / inaccuracy
		// atual, limitado a 1. 100% = tao preciso quanto parado em pe (agachado
		// tambem da 100%); andando, no ar ou com penalidade de tiro cai.
		// is_max_accuracy nao serve aqui: fora sniper ele so olha velocidade e
		// ignora a penalidade do spray.
		const auto& ctx = g_shared.ctx( );
		const auto stand_offset = SCHEMA( "CCSWeaponBaseVData", "m_flInaccuracyStand"_hash );
		if ( !ctx.weapon || !ctx.weapon_vdata || stand_offset <= 0 )
		{
			// metrica indisponivel: nao bloqueia o tiro
			return 1.0f;
		}

		// CFiringModeFloat: [0] primario, [1] secundario (scope / burst)
		const auto stand_pair = memory::read<std::pair<float, float>>( ctx.weapon_vdata + stand_offset );
		const auto mode_offset = SCHEMA( "C_CSWeaponBase", "m_weaponMode"_hash );
		const auto mode = mode_offset > 0 ? memory::read<int>( ctx.weapon + mode_offset ) : 0;
		const auto stand = mode == 1 ? stand_pair.second : stand_pair.first;

		if ( !std::isfinite( stand ) || stand <= 0.0f || !std::isfinite( inaccuracy ) )
		{
			return 1.0f;
		}

		if ( inaccuracy <= stand )
		{
			return 1.0f;
		}

		return std::clamp( stand / inaccuracy, 0.0f, 1.0f );
	}

	shared::lagcomp::record* legit::crosshair_record( const math::vector3& shoot_position, const math::vector3& bullet_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local ) const
	{
		math::vector3 forward{};
		math::helpers::angle_vectors_left( bullet_angles, &forward );
		const auto ray_end = forward * 8192.0f;

		// Entrada do raio na hitbox, em fracao de 8192 u (capsula ou OBB no
		// espaco do osso, mesma geometria do calculate_hitchance_group).
		const auto hit_fraction = [ & ]( const shared::lagcomp::record& rec, const systems::hitboxes::set& hitboxes )
			{
				auto best{ 2.0f };
				const auto bone_limit = std::min( rec.bone_count, 128 );
				for ( const auto& hb : hitboxes )
				{
					if ( hb.bone < 0 || hb.bone >= bone_limit )
					{
						continue;
					}

					const auto& bone = rec.bones[ hb.bone ];
					auto fraction{ 2.0f };
					if ( hb.radius > 0.001f )
					{
						const auto a = bone.rotation.rotate_vector( hb.mins ) + bone.position;
						const auto b = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
						if ( !g_shared.ray_vs_capsule( shoot_position, ray_end, a, b, hb.radius, fraction ) )
						{
							continue;
						}
					}
					else
					{
						auto inverse = bone.rotation;
						inverse.x = -inverse.x;
						inverse.y = -inverse.y;
						inverse.z = -inverse.z;
						const auto origin = inverse.rotate_vector( shoot_position - bone.position );
						const auto direction = inverse.rotate_vector( ray_end );
						auto entry{ 0.0f };
						auto exit{ 1.0f };
						auto inside{ true };
						for ( auto axis = 0; axis < 3 && inside; ++axis )
						{
							const auto o = ( &origin.x )[ axis ];
							const auto d = ( &direction.x )[ axis ];
							const auto lo = ( &hb.mins.x )[ axis ];
							const auto hi = ( &hb.maxs.x )[ axis ];
							if ( std::fabsf( d ) < 1e-6f )
							{
								inside = o >= lo && o <= hi;
								continue;
							}
							auto t0 = ( lo - o ) / d;
							auto t1 = ( hi - o ) / d;
							if ( t0 > t1 )
							{
								std::swap( t0, t1 );
							}
							entry = std::fmaxf( entry, t0 );
							exit = std::fminf( exit, t1 );
							inside = entry <= exit;
						}
						if ( !inside )
						{
							continue;
						}
						fraction = entry;
					}

					best = std::fminf( best, fraction );
				}
				return best;
			};

		const auto max_ticks = std::clamp( config.backtrack_ticks.value, 1, static_cast< int >( shared::lagcomp::k_max_records ) );
		shared::lagcomp::record* best_record{};
		auto best_fraction{ 2.0f };

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller( p.ptr ) ||
				!memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ) );
			if ( !pawn || pawn == local.pawn ||
				!local.is_this_other_team( memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ) ) ||
				memory::read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) <= 0 ||
				memory::read<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bGunGameImmunity"_hash ) ) )
			{
				continue;
			}

			const auto records = g_shared.lc( ).get_valid_records( pawn );
			if ( records.empty( ) || !records.front( ) || !records.front( )->game_scene_node )
			{
				continue;
			}

			const auto hitboxes = systems::g_hitboxes.query( records.front( )->game_scene_node );
			if ( hitboxes.count <= 0 )
			{
				continue;
			}

			// Mais novo primeiro: se a pose atual ja esta na mira, ela ganha e o
			// tiro sai sem rebobinar; senao o 1o record (mais novo) que o raio pega.
			const auto newest_tick = records.front( )->tick;
			for ( const auto rec : records )
			{
				if ( !rec || !rec->valid || rec->extrapolated || newest_tick - rec->tick > max_ticks )
				{
					continue;
				}

				const auto fraction = hit_fraction( *rec, hitboxes );
				if ( fraction <= 1.0f )
				{
					// entre jogadores, o primeiro corpo no caminho da bala
					if ( fraction < best_fraction )
					{
						best_fraction = fraction;
						best_record = rec;
					}
					break;
				}
			}
		}

		return best_record;
	}

	void legit::stamp_record( systems::input::usercmd* cmd, shared::lagcomp::record* record ) const
	{
		const auto stamp = shared::lagcomp::render_stamp_for( *record );
		const auto input_history_size = cmd->csgo_user_cmd.input_history_size( );

		for ( auto i = 0; i < input_history_size; ++i )
		{
			const auto entry = cmd->csgo_user_cmd.mutable_input_history( i );
			if ( !entry )
			{
				continue;
			}

			// Servidor volta clamp( render ) - ( L + 1 ): carimbo do record
			// (render tick/fracao do ring na captura = pose que o cliente via).
			entry->set_render_tick_count( stamp.tick );
			entry->set_render_tick_fraction( stamp.frac );

			if ( entry->has_sv_interp0( ) )
			{
				const auto interp = entry->mutable_sv_interp0( );
				interp->set_src_tick( -1 );
				interp->set_dst_tick( -1 );
				interp->set_frac( 0.0f );
			}

			if ( entry->has_sv_interp1( ) )
			{
				const auto interp = entry->mutable_sv_interp1( );
				interp->set_src_tick( -1 );
				interp->set_dst_tick( -1 );
				interp->set_frac( 0.0f );
			}

			if ( entry->has_cl_interp( ) )
			{
				const auto interp = entry->mutable_cl_interp( );
				interp->set_frac( 0.0f );
			}
		}
	}

	void legit::apply_rcs( math::vector3& aim_angle, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local )
	{
		// start bullet (neverwin): antes dessa bala o aim nao compensa; o randomize
		// dos eixos e sorteado uma vez por spray (sortear por tick tremia a mira)
		const auto shots_fired = memory::read<int>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_iShotsFired"_hash ) );
		if ( shots_fired < std::clamp( config.rcs_start_bullet.value, 1, 5 ) || aim_punch.length_sqr( ) < 0.0001f )
		{
			this->m_rcs_damp_pos = aim_punch;
			this->m_rcs_damp_vel = {};
			this->m_rcs_rand = { this->randomize( 1.0f ), this->randomize( 1.0f ) };
			return;
		}

		const auto punch = this->damp_punch( aim_punch, config.rcs_dampening.value, this->m_rcs_damp_pos, this->m_rcs_damp_vel );
		const auto factor = this->compute_rcs_factor( config.rcs_min.value, config.rcs_max.value );
		const auto vertical = static_cast< float >( std::clamp( config.rcs_vertical.value, 0, 100 ) ) / 100.0f * this->m_rcs_rand.x;
		const auto horizontal = static_cast< float >( std::clamp( config.rcs_horizontal.value, 0, 100 ) ) / 100.0f * this->m_rcs_rand.y;

		aim_angle.x -= punch.x * factor * vertical;
		aim_angle.y -= punch.y * factor * horizontal;
		math::helpers::normalize_angles( aim_angle );
	}

	void legit::update_standalone_rcs( const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, bool apply, const systems::local::snapshot& local )
	{
		// start bullet 2 = o "shots_fired > 1" de antes. Recovery (neverwin "crosshair
		// recovery"): soltou o spray, segue o punch voltando a zero e a mira retorna
		// ao ponto de partida
		const auto shots_fired = memory::read<int>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_iShotsFired"_hash ) );
		const auto spraying = shots_fired >= std::clamp( config.standalone_rcs_start_bullet.value, 1, 5 );
		const auto recovering = !spraying && config.standalone_rcs_recovery.value && this->m_old_punch.length_sqr( ) > 1e-6f;

		if ( spraying || recovering )
		{
			if ( spraying && this->m_old_punch.length_sqr( ) <= 1e-6f )
			{
				this->m_srcs_rand = { this->randomize( 1.0f ), this->randomize( 1.0f ) };
			}

			const auto punch = this->damp_punch( aim_punch, config.standalone_rcs_dampening.value, this->m_srcs_damp_pos, this->m_srcs_damp_vel );
			const auto factor = this->compute_rcs_factor( config.standalone_rcs_min.value, config.standalone_rcs_max.value );
			const auto scale = static_cast< float >( config.standalone_rcs_strength.value ) / 100.0f;
			const auto vertical = static_cast< float >( std::clamp( config.standalone_rcs_vertical.value, 0, 100 ) ) / 100.0f * this->m_srcs_rand.x;
			const auto horizontal = static_cast< float >( std::clamp( config.standalone_rcs_horizontal.value, 0, 100 ) ) / 100.0f * this->m_srcs_rand.y;

			const auto punch_scaled = math::vector3
			{
				punch.x * scale * factor * vertical,
				punch.y * scale * factor * horizontal,
				0.0f
			};

			if ( apply )
			{
				auto new_angles = view_angles;
				new_angles.x += this->m_old_punch.x - punch_scaled.x;
				new_angles.y += this->m_old_punch.y - punch_scaled.y;
				math::helpers::normalize_angles( new_angles );

				systems::g_input.set_view_angles( new_angles );
			}

			this->m_old_punch = punch_scaled;
			if ( recovering && punch_scaled.length_sqr( ) <= 1e-6f )
			{
				this->m_old_punch = {};
			}
		}
		else
		{
			this->m_old_punch = {};
			this->m_srcs_damp_pos = aim_punch;
			this->m_srcs_damp_vel = {};
		}
	}

	math::vector3 legit::damp_punch( const math::vector3& punch, int damp_ms, math::vector3& pos, math::vector3& vel ) const
	{
		// SmoothDamp (Unity) igual sub_18029BE40 da neverwin: omega = 2/T, teto de
		// 720 graus/s; T = dampening em ms (+ randomize). -1 = off (punch cru)
		if ( damp_ms < 0 )
		{
			pos = punch;
			vel = {};
			return punch;
		}

		const auto smooth_time = std::fmaxf( 0.001f, this->randomize( static_cast< float >( damp_ms ) ) / 1000.0f );
		const auto omega = 2.0f / smooth_time;
		const auto x = omega * cstypes::tick_interval;
		const auto decay = 1.0f / ( 1.0f + x + 0.48f * x * x + 0.235f * x * x * x );

		auto change = pos - punch;
		change.z = 0.0f;
		const auto max_change = smooth_time * 720.0f;
		if ( const auto len = change.length( ); len > max_change && len > 0.0f )
		{
			change = change * ( max_change / len );
		}

		const auto temp = ( vel + change * omega ) * cstypes::tick_interval;
		vel = ( vel - temp * omega ) * decay;
		auto out = punch + ( change + temp ) * decay;
		out.z = 0.0f;

		// passou do alvo: crava no punch
		if ( ( punch - pos ).dot( out - punch ) > 0.0f )
		{
			out = punch;
			vel = {};
		}

		pos = out;
		return out;
	}

	float legit::compute_rcs_factor( int rand_min, int rand_max ) const
	{
		const auto seed = static_cast< std::uint32_t >( g_shared.ctx( ).current_time * 1000.0f );
		const auto t = static_cast< float >( seed % 1000 ) / 1000.0f;
		const auto min_scale = static_cast< float >( rand_min ) / 100.0f;
		const auto max_scale = static_cast< float >( rand_max ) / 100.0f;
		return min_scale + ( max_scale - min_scale ) * t;
	}

	void legit::draw_fov( xdraw::draw_list& draw_list, const math::vector3& view_angles, const math::vector3& aim_punch, float fov_degrees, const config::col& color, bool rcs_active ) const
	{
		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const auto sw = static_cast< float >( screen_w );
		const auto sh = static_cast< float >( screen_h );

		const auto aimbot_fov_rad = math::helpers::deg_to_rad( fov_degrees );
		const auto radius = std::tanf( aimbot_fov_rad ) * screen_focal( );

		auto offset_x{ 0.0f };
		auto offset_y{ 0.0f };

		if ( rcs_active )
		{
			const auto punch_magnitude = aim_punch.length_sqr( );
			const auto current_time = g_shared.ctx( ).current_time;

			if ( punch_magnitude > 0.5f )
			{
				this->m_last_significant_punch_time = current_time;
			}

			const auto time_since = current_time - this->m_last_significant_punch_time;
			if ( time_since < 0.3f && punch_magnitude > 0.01f )
			{
				auto corrected = view_angles;
				corrected.x -= aim_punch.x;
				corrected.y -= aim_punch.y;
				math::helpers::normalize_angles( corrected );

				math::vector3 center_dir{}, corrected_dir{};
				math::helpers::angle_vectors_left( view_angles, &center_dir );
				math::helpers::angle_vectors_left( corrected, &corrected_dir );

				const auto render_origin = systems::g_frame_data.origin( );
				const auto cs = systems::g_view.project( render_origin + center_dir * 1000.0f );
				const auto ns = systems::g_view.project( render_origin + corrected_dir * 1000.0f );

				if ( systems::g_view.projection_valid( cs ) && systems::g_view.projection_valid( ns ) )
				{
					offset_x = ( cs.x - ns.x ) * 0.5f;
					offset_y = ( cs.y - ns.y ) * 0.5f;
				}
			}
		}

		const auto cx = sw * 0.5f + offset_x;
		const auto cy = sh * 0.5f + offset_y;
		const auto& c = color.value;

		draw_list.circle( cx, cy, radius, xdraw::color{ c.r, c.g, c.b, c.a }, 1.5f, 64 );
	}

	float legit::ray_distance( const math::vector3& eye, const math::vector3& view_angles, const math::vector3& point )
	{
		// neverwin sub_18029AD80: distancia do ponto ao raio da mira (atras do olho =
		// distancia ate o olho)
		math::vector3 dir{};
		math::helpers::angle_vectors_left( view_angles, &dir );

		const auto d = point - eye;
		const auto t = d.dot( dir );
		if ( t <= 0.0f )
		{
			return d.length( );
		}

		return ( d - dir * t ).length( );
	}

	bool legit::in_fov( const math::vector3& eye, const math::vector3& view_angles, const math::vector3& point, float angle_fov, const settings::combat::legitbot::weapon_group& config ) const
	{
		if ( config.fov_type.value != 1 )
		{
			return angle_fov <= config.fov.value;
		}

		return ray_distance( eye, view_angles, point ) <= config.fov_units.value;
	}

	std::uintptr_t legit::vis_closest_enemy( const settings::combat::legitbot::weapon_group& config, bool limit_fov, math::vector3* chest_out, const math::vector3* eye ) const
	{
		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return 0;
		}

		const auto camera = eye ? *eye : systems::g_frame_data.origin( );
		// mesma referencia do find_target: view + punch quando o rcs esta ligado
		auto view_angles = this->m_cached_view_angles;
		if ( config.rcs.value && this->m_cached_aim_punch.length_sqr( ) > 0.0001f )
		{
			view_angles.x += this->m_cached_aim_punch.x;
			view_angles.y += this->m_cached_aim_punch.y;
			math::helpers::normalize_angles( view_angles );
		}

		std::uintptr_t best{};
		auto best_fov{ 999.0f };
		math::vector3 best_chest{};

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller || player_list::ignored_controller( p.ptr ) )
			{
				continue;
			}

			if ( !memory::safe_read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( memory::safe_read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 ) );
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto team = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( !local.is_this_other_team( team ) || memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 )
			{
				continue;
			}

			// neverwin (sub_1802A5940): o centro e o ponto VALIDO mais perto da linha
			// da mira, na mesma medida do aim (unidades ou graus) e so hitbox ligada -
			// o circulo marca exatamente onde o aim engata
			struct bone_pick
			{
				std::size_t cfg;
				std::uint32_t bone;
			};
			constexpr std::array<bone_pick, 7> k_bones{ {
				{ 0, cstypes::bone_ids::head },
				{ 1, cstypes::bone_ids::spine_3 },
				{ 2, cstypes::bone_ids::spine_2 },
				{ 3, cstypes::bone_ids::left_shoulder },
				{ 3, cstypes::bone_ids::right_shoulder },
				{ 4, cstypes::bone_ids::left_knee },
				{ 4, cstypes::bone_ids::right_knee },
			} };

			std::array<std::pair<float, math::vector3>, 7> picks{};
			auto pick_count{ 0u };
			for ( const auto& [cfg, bone] : k_bones )
			{
				if ( !config.hitboxes.values[ cfg ] )
				{
					continue;
				}
				const auto pos = systems::g_bones.get( pawn, bone ).position;
				if ( pos.length_sqr( ) < 1.0f )
				{
					continue;
				}
				const auto metric = config.fov_type.value == 1
					? ray_distance( camera, view_angles, pos )
					: math::helpers::angle_distance( view_angles, math::helpers::calculate_angle( camera, pos ) );
				if ( std::isfinite( metric ) && metric < best_fov )
				{
					picks[ pick_count++ ] = { metric, pos };
				}
			}
			std::sort( picks.begin( ), picks.begin( ) + pick_count, []( const auto& l, const auto& r ) { return l.first < r.first; } );

			// atras da parede nao conta: o mais perto da mira que estiver visivel
			for ( auto i = 0u; i < pick_count; ++i )
			{
				const auto& [metric, point] = picks[ i ];
				if ( eye )
				{
					const auto tr = systems::g_tracing.trace( camera, point, local.pawn );
					if ( !features::esp::player_visibility::trace_visible( tr.hit_entity, pawn, tr.fraction, tr.all_solid ) )
					{
						continue;
					}
				}

				const auto fov = math::helpers::angle_distance( view_angles, math::helpers::calculate_angle( camera, point ) );
				if ( limit_fov && !this->in_fov( camera, view_angles, point, fov, config ) )
				{
					break;
				}

				best_fov = metric;
				best = pawn;
				best_chest = point;
				break;
			}
		}

		if ( chest_out )
		{
			*chest_out = best_chest;
		}
		return best;
	}

	void legit::draw_fov_world( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const
	{
		// neverwin: o fov e desenhado NO ALVO - circulo no mundo com o raio do fov
		// (unidades, ou dist x tan(graus)); a mira dentro dele = o aim engata. Alvo =
		// ponto do aim ou peito do inimigo visivel mais perto da mira. "on target" sem
		// alvo nao desenha nada: cair no circulo da tela fazia os dois ficarem
		// alternando toda vez que o inimigo entrava/saia de visao
		if ( !systems::g_frame_data.valid( ) || !systems::g_view.has_camera( ) )
		{
			return;
		}

		// centro publicado no create_move (so alvo visivel; trace la, nao aqui)
		math::vector3 center{};
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			center = this->m_vis_fov_center;
		}

		const auto camera = systems::g_frame_data.origin( );
		const auto dist = ( center - camera ).length( );
		const auto have_center = center.length_sqr( ) >= 1.0f && dist >= 1.0f;

		const auto now = hclock::now( );
		const auto dt = std::chrono::duration<float>( now - this->m_vis_fov_time ).count( );
		this->m_vis_fov_time = now;
		const auto stale = dt < 0.0f || dt > 0.5f;

		// style: 0 so no alvo, 1 so fixo na mira, 2 os dois
		const auto style = std::clamp( config.fov_vis_style.value, 0, 2 );
		if ( style != 0 )
		{
			// fixo na tela: em unidades vira o angulo que essas unidades ocupam na
			// distancia do alvo (sem alvo, 800 u = duelo medio)
			auto degrees = config.fov.value;
			if ( config.fov_type.value == 1 )
			{
				degrees = math::helpers::rad_to_deg( std::atanf( config.fov_units.value / ( have_center ? dist : 800.0f ) ) );
			}
			this->draw_fov( draw_list, this->m_cached_view_angles, this->m_cached_aim_punch, degrees, config.fov_color, config.rcs.value );
		}

		if ( style == 1 )
		{
			this->m_vis_fov_radius = -1.0f;
			this->m_vis_fov_alpha = 0.0f;
			return;
		}

		// fade curto de entrada/saida (~150 ms): o alvo entra e sai de visao toda
		// hora e o circulo aparecendo/sumindo seco incomoda
		const auto fade = stale ? 1.0f : 1.0f - std::expf( -dt * 18.0f );
		this->m_vis_fov_alpha += ( ( have_center ? 1.0f : 0.0f ) - this->m_vis_fov_alpha ) * fade;

		if ( have_center )
		{
			this->m_vis_fov_last = center;
		}
		else if ( this->m_vis_fov_alpha < 0.02f || this->m_vis_fov_radius < 0.0f )
		{
			// sumiu de vez: o proximo alvo comeca com o raio dele, sem herdar
			this->m_vis_fov_alpha = 0.0f;
			this->m_vis_fov_radius = -1.0f;
			return;
		}

		// saindo: some no ultimo ponto com o ultimo raio
		const auto sp = systems::g_view.project( this->m_vis_fov_last );
		if ( !systems::g_view.projection_valid( sp ) )
		{
			return;
		}

		if ( have_center )
		{
			const auto focal = screen_focal( );
			const auto radius_world = config.fov_type.value == 1
				? config.fov_units.value
				: dist * std::tanf( math::helpers::deg_to_rad( std::clamp( config.fov.value, 0.1f, 80.0f ) ) );
			const auto target_r = radius_world / dist * focal;

			// suaviza o raio (o alvo anda / troca de alvo nao pisca)
			if ( this->m_vis_fov_radius < 0.0f || stale )
			{
				this->m_vis_fov_radius = target_r;
			}
			else
			{
				this->m_vis_fov_radius += ( target_r - this->m_vis_fov_radius ) * ( 1.0f - std::expf( -dt * 14.0f ) );
			}
		}

		const auto& c = config.fov_color.value;
		const auto a = std::clamp( this->m_vis_fov_alpha, 0.0f, 1.0f );
		const auto col = xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( c.a * a ) };
		const auto r = this->m_vis_fov_radius;
		if ( r < 4.0f )
		{
			draw_list.circle_filled( sp.x, sp.y, 2.5f, col );
			return;
		}

		draw_list.circle( sp.x, sp.y, r, col, 1.5f, 64 );
		draw_list.circle_filled( sp.x, sp.y, 1.5f, xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( c.a * 0.7f * a ) } );
	}

	void legit::draw_target_marker( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const
	{
		// neverwin: ao travar num alvo novo, anel no ponto do aim que some em 1 s
		if ( !systems::g_frame_data.valid( ) || !systems::g_view.has_camera( ) )
		{
			return;
		}

		std::uintptr_t pawn{};
		math::vector3 point{};
		hclock::time_point lock_time{};
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			pawn = this->m_vis_lock_pawn;
			point = this->m_vis_point;
			lock_time = this->m_vis_lock_time;
		}

		if ( !pawn || point.length_sqr( ) < 1.0f )
		{
			return;
		}

		const auto t = std::chrono::duration<float>( hclock::now( ) - lock_time ).count( );
		if ( t < 0.0f || t > 1.0f )
		{
			return;
		}

		const auto sp = systems::g_view.project( point );
		const auto dist = ( point - systems::g_frame_data.origin( ) ).length( );
		if ( !systems::g_view.projection_valid( sp ) || dist < 1.0f )
		{
			return;
		}

		const auto focal = screen_focal( );
		const auto base = std::clamp( 3.0f / dist * focal, 5.0f, 40.0f );
		// fecha no ponto enquanto some
		const auto r = base * ( 1.0f + ( 1.0f - t ) * 0.8f );

		const auto& c = config.target_color.value;
		const auto alpha = static_cast< float >( c.a ) * ( 1.0f - t );
		auto& glow = xdraw::get_glow( );
		glow.circle( sp.x, sp.y, r, xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( alpha * 0.6f ) }, 4.0f, 48 );
		draw_list.circle( sp.x, sp.y, r, xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( alpha ) }, 2.0f, 48 );
	}

	void legit::draw_recoil_trails( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const
	{
		// neverwin sub_1802A5330: rastro do spray original x compensado, projetado a
		// 4096u do olho, quadradinho por tiro; entra em 50 ms, fica 5 s, sai em 100 ms
		if ( !systems::g_frame_data.valid( ) || !systems::g_view.has_camera( ) )
		{
			return;
		}

		std::array<recoil_mark, 64> marks{};
		auto next{ 0 };
		{
			const std::scoped_lock lock( this->m_vis_mutex );
			marks = this->m_vis_recoil;
			next = this->m_vis_recoil_next;
		}

		const auto camera = systems::g_frame_data.origin( );
		const auto now = hclock::now( );

		const auto draw_trail = [ & ]( bool original, const config::col& color )
			{
				const auto& c = color.value;
				auto have_prev{ false };
				auto prev_x{ 0.0f };
				auto prev_y{ 0.0f };
				auto prev_shot{ 0 };

				for ( std::size_t i = 0; i < marks.size( ); ++i )
				{
					const auto& m = marks[ ( static_cast< std::size_t >( next ) + i ) % marks.size( ) ];
					if ( m.shot <= 0 )
					{
						have_prev = false;
						continue;
					}

					const auto age = std::chrono::duration<float>( now - m.time ).count( );
					auto fade{ 0.0f };
					if ( age >= 0.0f && age < 0.05f )
					{
						fade = age / 0.05f;
					}
					else if ( age >= 0.05f && age <= 5.05f )
					{
						fade = 1.0f;
					}
					else if ( age > 5.05f )
					{
						fade = 1.0f - std::fminf( ( age - 5.05f ) / 0.1f, 1.0f );
					}
					if ( fade <= 0.0f )
					{
						have_prev = false;
						continue;
					}

					math::vector3 dir{};
					math::helpers::angle_vectors_left( original ? m.original : m.compensated, &dir );
					const auto sp = systems::g_view.project( camera + dir * 4096.0f );
					if ( !systems::g_view.projection_valid( sp ) )
					{
						have_prev = false;
						continue;
					}

					const auto col = xdraw::color{ c.r, c.g, c.b, static_cast< std::uint8_t >( static_cast< float >( c.a ) * fade ) };
					// spray novo (contador de tiros voltou) nao emenda no anterior
					if ( have_prev && m.shot > prev_shot )
					{
						draw_list.line( prev_x, prev_y, sp.x, sp.y, col, 1.5f );
					}
					draw_list.rect_filled( sp.x - 2.0f, sp.y - 2.0f, 4.0f, 4.0f, col );

					have_prev = true;
					prev_x = sp.x;
					prev_y = sp.y;
					prev_shot = m.shot;
				}
			};

		draw_trail( true, config.recoil_original_color );
		draw_trail( false, config.recoil_compensated_color );
	}

	void legit::draw_pawn_points( xdraw::draw_list& draw_list, xdraw::draw_list& glow, std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float intensity ) const
	{
		// neverwin: pontos nas hitboxes, cor de low (membros) a high priority (cabeca
		// e corpo); quem nao e o foco some 0,5 s depois de deixar de ser alvo valido
		if ( intensity < 1.0f )
		{
			auto age{ 999.0f };
			{
				const std::scoped_lock lock( this->m_vis_mutex );
				for ( const auto& e : this->m_vis_seen )
				{
					if ( e.pawn == pawn )
					{
						age = std::chrono::duration<float>( hclock::now( ) - e.last ).count( );
						break;
					}
				}
			}

			const auto fade = std::clamp( 1.0f - age / 0.5f, 0.0f, 1.0f );
			if ( fade <= 0.0f )
			{
				return;
			}
			intensity *= fade;
		}

		const auto game_scene_node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
		if ( !game_scene_node )
		{
			return;
		}

		const auto hitbox_set = systems::g_hitboxes.query( game_scene_node, true );
		if ( hitbox_set.count <= 0 )
		{
			return;
		}

		const auto focal = screen_focal( );
		const auto camera = systems::g_frame_data.origin( );

		const auto& high = config.hitbox_vis_color.value;
		const auto& low = config.hitbox_vis_low_color.value;
		const auto mix = []( std::uint8_t a, std::uint8_t b, float t )
			{
				return static_cast< std::uint8_t >( std::clamp( static_cast< float >( a ) + ( static_cast< float >( b ) - static_cast< float >( a ) ) * t, 0.0f, 255.0f ) );
			};

		for ( const auto& hb : hitbox_set )
		{
			auto cfg_idx{ -1 };
			switch ( hb.index )
			{
			case 0: cfg_idx = 0; break;
			case 4: case 5: case 6: cfg_idx = 1; break;
			case 2: case 3: cfg_idx = 2; break;
			case 13: case 14: case 15: case 16: case 17: case 18: cfg_idx = 3; break;
			case 7: case 8: case 9: case 10: cfg_idx = 4; break;
			default: break;
			}

			if ( cfg_idx < 0 || !config.hitboxes.values[ static_cast< std::size_t >( cfg_idx ) ] )
			{
				continue;
			}

			const auto bone = systems::g_bones.get( pawn, static_cast< std::uint32_t >( hb.bone ) );
			if ( bone.position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto priority = cfg_idx <= 2 ? 1.0f : 0.35f;
			const auto alpha = static_cast< float >( mix( low.a, high.a, priority ) ) * intensity;
			const auto col = xdraw::color{ mix( low.r, high.r, priority ), mix( low.g, high.g, priority ), mix( low.b, high.b, priority ), static_cast< std::uint8_t >( std::clamp( alpha, 0.0f, 255.0f ) ) };
			const auto halo = xdraw::color{ col.r, col.g, col.b, static_cast< std::uint8_t >( std::clamp( alpha * 0.45f, 0.0f, 255.0f ) ) };

			const auto a = bone.rotation.rotate_vector( hb.mins ) + bone.position;
			const auto b = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
			const auto center = ( a + b ) * 0.5f;

			// cabeca = 1 ponto; o resto = pontas + centro da capsula (centro maior)
			const std::array<math::vector3, 3> pts{ center, a, b };
			const auto count = cfg_idx == 0 ? 1u : 3u;
			for ( auto i = 0u; i < count; ++i )
			{
				const auto dist = ( pts[ i ] - camera ).length( );
				if ( dist < 1.0f )
				{
					continue;
				}

				const auto sp = systems::g_view.project( pts[ i ] );
				if ( !systems::g_view.projection_valid( sp ) )
				{
					continue;
				}

				auto r = std::clamp( std::max( hb.radius, 1.5f ) / dist * focal * 0.22f, 1.5f, 4.0f );
				if ( i == 0 )
				{
					r *= 1.3f;
				}

				glow.circle_filled( sp.x, sp.y, r * 2.2f, halo );
				draw_list.circle_filled( sp.x, sp.y, r, col );
			}
		}
	}

	bool legit::is_flashed( const systems::local::snapshot& local ) const
	{
		// removals > flash alpha e % do alpha maximo (100 = normal, 0 = sem efeito);
		// abaixo de 50% a tela nao fica branca, entao nao conta como cego
		const auto removal_alpha = settings::g_misc.m_removals.flash_alpha.value;
		if ( std::isfinite( removal_alpha ) && removal_alpha < 50.0f )
		{
			return false;
		}

		const auto duration = memory::read<float>( local.pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashDuration"_hash ) );
		if ( !std::isfinite( duration ) || duration <= 0.0f )
		{
			return false;
		}

		// m_flFlashBangTime = curtime em que o flash acaba; ignora o fade final
		const auto flash_end = memory::read<float>( local.pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashBangTime"_hash ) );
		return std::isfinite( flash_end ) && flash_end - g_shared.ctx( ).current_time > 0.5f;
	}

	void legit::collect_smokes( )
	{
		this->m_smoke_count = 0;

		const auto current_time = g_shared.ctx( ).current_time;

		for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
		{
			if ( this->m_smoke_count >= k_max_smokes )
			{
				break;
			}

			if ( !e.ptr || e.schema_hash != "C_SmokeGrenadeProjectile"_hash )
			{
				continue;
			}

			const auto begin = memory::read<int>( e.ptr + SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash ) );
			if ( begin <= 0 || !memory::read<bool>( e.ptr + SCHEMA( "C_SmokeGrenadeProjectile", "m_bDidSmokeEffect"_hash ) ) )
			{
				continue;
			}

			// fade da neverwin vai ate 22 s (some entre 17 e 22)
			const auto age = current_time - static_cast< float >( begin ) * cstypes::tick_interval;
			if ( age > 22.0f )
			{
				continue;
			}

			math::vector3 pos{};
			const auto pos_offset = SCHEMA( "C_SmokeGrenadeProjectile", "m_vSmokeDetonationPos"_hash );
			if ( pos_offset > 0 )
			{
				pos = memory::safe_read<math::vector3>( e.ptr + pos_offset ).value_or( math::vector3{} );
			}

			if ( pos.length_sqr( ) < 1.0f )
			{
				const auto node = memory::read<std::uintptr_t>( e.ptr + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
				if ( !node )
				{
					continue;
				}

				pos = memory::read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			}

			if ( !std::isfinite( pos.x ) || !std::isfinite( pos.y ) || !std::isfinite( pos.z ) )
			{
				continue;
			}

			// o volume sobe a partir do ponto de detonacao
			this->m_smoke_age[ static_cast< std::size_t >( this->m_smoke_count ) ] = age;
			this->m_smokes[ static_cast< std::size_t >( this->m_smoke_count++ ) ] = pos + math::vector3{ 0.0f, 0.0f, 48.0f };
		}
	}

	bool legit::line_through_smoke( const math::vector3& from, const math::vector3& to ) const
	{
		// smoke threshold: corta so acima da densidade tolerada (0 = qualquer smoke)
		return this->smoke_density( from, to ) > this->m_smoke_limit;
	}

	float legit::smoke_density( const math::vector3& from, const math::vector3& to ) const
	{
		// sem os voxels: densidade = crescimento x fade da neverwin (smoothstep de
		// (t-0,1)/1,4 e (t-22)/-5) x o quanto o raio entra no nucleo da esfera
		constexpr auto k_radius{ 144.0f };

		const auto smoothstep = []( float v )
			{
				v = std::clamp( v, 0.0f, 1.0f );
				return v * v * ( 3.0f - 2.0f * v );
			};

		const auto seg = to - from;
		const auto seg_len_sq = seg.length_sqr( );

		auto best{ 0.0f };
		for ( auto i = 0; i < this->m_smoke_count; ++i )
		{
			const auto& center = this->m_smokes[ static_cast< std::size_t >( i ) ];

			auto t{ 0.0f };
			if ( seg_len_sq > 1e-4f )
			{
				t = std::clamp( ( center - from ).dot( seg ) / seg_len_sq, 0.0f, 1.0f );
			}

			const auto dist = ( center - ( from + seg * t ) ).length( );
			if ( dist >= k_radius )
			{
				continue;
			}

			const auto age = this->m_smoke_age[ static_cast< std::size_t >( i ) ];
			const auto core = std::clamp( ( k_radius - dist ) / ( k_radius * 0.35f ), 0.0f, 1.0f );
			best = std::fmaxf( best, smoothstep( ( age - 0.1f ) / 1.4f ) * smoothstep( ( age - 22.0f ) / -5.0f ) * core );
		}

		return best;
	}

	float legit::flash_amount( const systems::local::snapshot& local ) const
	{
		// removals > flash alpha abaixo de 50%: a tela nao fica branca
		const auto removal_alpha = settings::g_misc.m_removals.flash_alpha.value;
		if ( std::isfinite( removal_alpha ) && removal_alpha < 50.0f )
		{
			return 0.0f;
		}

		// neverwin compara m_flFlashScreenshotAlpha direto com o threshold
		auto alpha = memory::safe_read<float>( local.pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashScreenshotAlpha"_hash ) ).value_or( 0.0f );
		if ( !std::isfinite( alpha ) || alpha < 0.0f )
		{
			alpha = 0.0f;
		}
		if ( alpha > 1.0f )
		{
			alpha /= 255.0f;
		}
		if ( alpha <= 0.0f && this->is_flashed( local ) )
		{
			alpha = 1.0f;
		}

		return std::clamp( alpha, 0.0f, 1.0f );
	}

	float legit::randomize( float value ) const
	{
		const auto level = settings::g_combat.m_legitbot.randomize.value;
		if ( level <= 0 )
		{
			return value;
		}

		const auto amp = level >= 2 ? 0.25f : 0.10f;
		return value * random::floating( 1.0f - amp, 1.0f + amp );
	}

	float legit::aim_min_damage( const settings::combat::legitbot::weapon_group& config, int health ) const
	{
		const auto hp = std::max( health, 1 );
		auto value = config.min_damage.value;
		if ( value >= 131 )
		{
			value = config.trigger_wall_min_damage.value;
		}

		if ( value > 100 )
		{
			return static_cast< float >( hp + std::min( value, 130 ) - 100 );
		}

		if ( value > 0 )
		{
			return static_cast< float >( std::min( value, hp ) );
		}

		// auto (neverwin sub_18029C4F0): (vida+1) x cycle time x 1,25, teto 70 na
		// scout e 105 na AWP; nunca acima do dano da arma - 5
		const auto& ctx = g_shared.ctx( );
		const auto cycle = ctx.weapon_vdata ? memory::read<float>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flCycleTime"_hash ) ) : 0.1f;
		const auto damage = ctx.weapon_vdata ? memory::read<int>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_nDamage"_hash ) ) : 30;
		auto wanted = static_cast< int >( static_cast< float >( std::max( health, 9 ) + 1 ) * ( std::isfinite( cycle ) ? cycle : 0.1f ) * 1.25f );
		if ( ctx.item_def_idx == cstypes::item_definition_index::weapon_ssg_08 )
		{
			wanted = std::min( wanted, 70 );
		}
		else if ( ctx.item_def_idx == cstypes::item_definition_index::weapon_awp )
		{
			wanted = std::min( wanted, 105 );
		}

		return static_cast< float >( std::max( 1, std::min( damage - 5, wanted ) ) );
	}

	bool legit::reaction_blocks( std::uintptr_t pawn, int reaction_ms ) const
	{
		const auto now = g_shared.ctx( ).current_time;

		seen_entry* slot{};
		auto* oldest = &this->m_seen[ 0 ];
		for ( auto& e : this->m_seen )
		{
			if ( e.pawn == pawn )
			{
				slot = &e;
				break;
			}
			if ( e.last < oldest->last )
			{
				oldest = &e;
			}
		}

		// sumiu por mais de 250 ms (ou o relogio voltou): conta de novo
		if ( !slot || now < slot->last || now - slot->last > 0.25f )
		{
			if ( !slot )
			{
				slot = oldest;
			}
			slot->pawn = pawn;
			slot->first = now;
			slot->jitter = this->randomize( 1.0f );
		}
		slot->last = now;

		return reaction_ms > 0 && ( now - slot->first ) * 1000.0f < static_cast< float >( reaction_ms ) * slot->jitter;
	}

	float legit::seen_jitter( std::uintptr_t pawn ) const
	{
		for ( const auto& e : this->m_seen )
		{
			if ( e.pawn == pawn )
			{
				return e.jitter;
			}
		}
		return 1.0f;
	}

	float legit::seen_for( std::uintptr_t pawn ) const
	{
		const auto now = g_shared.ctx( ).current_time;
		for ( const auto& e : this->m_seen )
		{
			if ( e.pawn == pawn && now >= e.last && now - e.last <= 0.25f )
			{
				return std::fmaxf( now - e.first, 0.0f );
			}
		}
		return 0.0f;
	}

	void legit::apply_automatic_weapons( systems::input::usercmd* cmd, const systems::local::snapshot& local )
	{
		// neverwin sub_18029EE30: semi-auto (pistola, escopeta, sniper) com o ataque
		// segurado ganha um aperto novo (borda) a cada intervalo com a arma pronta.
		// Intervalo <= 74 = auto: min(cycle - 0,01 s, 75 ms)
		const auto& lb = settings::g_combat.m_legitbot;
		if ( !lb.automatic_weapons.value || !( cmd->buttons.value & cstypes::command_buttons::in_attack ) )
		{
			this->m_auto_last_press = -1.0f;
			this->m_auto_held = false;
			return;
		}

		const auto& ctx = g_shared.ctx( );
		if ( !ctx.weapon_vdata || ctx.item_def_idx == cstypes::item_definition_index::weapon_r8_revolver
			|| ( ctx.weapon_type != cstypes::weapon_type::pistol && ctx.weapon_type != cstypes::weapon_type::shotgun && ctx.weapon_type != cstypes::weapon_type::sniper ) )
		{
			return;
		}

		if ( memory::read<bool>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_bIsFullAuto"_hash ) ) )
		{
			return;
		}

		auto interval{ 0.0f };
		if ( lb.automatic_weapons_interval.value <= 74 )
		{
			const auto cycle = memory::read<float>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flCycleTime"_hash ) );
			interval = std::fminf( std::isfinite( cycle ) ? cycle - 0.01f : 0.075f, this->randomize( 0.075f ) );
		}
		else
		{
			interval = this->randomize( static_cast< float >( std::min( lb.automatic_weapons_interval.value, 350 ) ) / 1000.0f );
		}

		// 10-31: antes so marcava value_changed com o botao sempre baixo - a arma
		// semi-auto nunca via o gatilho solto e nao atirava de novo. Agora o
		// usuario segura e aqui vira solta/aperta: solto enquanto a arma nao esta
		// pronta (ou o intervalo nao passou), aperto novo no tick em que fica
		const auto release = [ & ]( )
			{
				cmd->buttons.value &= ~cstypes::command_buttons::in_attack;
				if ( this->m_auto_held )
				{
					cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
				}
				cmd->buttons.value_scroll &= ~cstypes::command_buttons::in_attack;
				cmd->csgo_user_cmd.set_attack1_start_history_index( -1 );
				this->m_auto_held = false;
			};

		const auto now = ctx.current_time;
		const auto due = this->m_auto_last_press < 0.0f || now < this->m_auto_last_press || now - this->m_auto_last_press >= interval;
		if ( !due || !g_shared.can_shoot( cmd, local.controller, true ) )
		{
			// 1o aperto do usuario (ainda sem tiro nosso): deixa como esta
			if ( this->m_auto_last_press >= 0.0f )
			{
				release( );
			}
			return;
		}

		// pronto mas o aperto anterior ainda esta baixo: solta 1 tick antes
		if ( this->m_auto_held )
		{
			release( );
			return;
		}

		cmd->buttons.value |= cstypes::command_buttons::in_attack;
		cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
		cmd->buttons.value_scroll |= cstypes::command_buttons::in_attack;
		if ( const auto history_index = cmd->csgo_user_cmd.input_history_size( ) - 1; history_index >= 0 )
		{
			cmd->csgo_user_cmd.set_attack1_start_history_index( history_index );
		}
		this->m_auto_last_press = now;
		this->m_auto_held = true;
	}

	void legit::update_mouse_override( const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config )
	{
		if ( !config.aimbot.value || !config.mouse_override.value )
		{
			this->m_mo_have_prev = false;
			return;
		}

		const auto pend_x = systems::g_legit_input.pending_pitch( );
		const auto pend_y = systems::g_legit_input.pending_yaw( );

		const auto tick = g_shared.ctx( ).current_tick;

		// so compara com a amostra do tick anterior; buraco maior = baseline velho
		if ( this->m_mo_have_prev && tick - this->m_mo_prev_tick == 1 )
		{
			// esperado = view anterior + o que foi aplicado do nosso delta desde entao
			const auto dx = view_angles.x - ( this->m_mo_prev_view.x + ( this->m_mo_prev_pending_x - pend_x ) );
			auto dy = view_angles.y - ( this->m_mo_prev_view.y + ( this->m_mo_prev_pending_y - pend_y ) );

			if ( std::isfinite( dx ) && std::isfinite( dy ) )
			{
				dy = std::remainder( dy, 360.0f );

				auto threshold = config.mouse_override_threshold.value;
				threshold = std::isfinite( threshold ) ? std::clamp( threshold, 0.1f, 10.0f ) : 1.0f;
				const auto pause_ms = std::clamp( config.mouse_override_time.value, 50, 1000 );

				if ( std::sqrtf( dx * dx + dy * dy ) > threshold )
				{
					this->m_mo_until = hclock::now( ) + std::chrono::milliseconds( pause_ms );
				}
			}
		}

		this->m_mo_prev_tick = tick;
		this->m_mo_prev_view = view_angles;
		this->m_mo_prev_pending_x = pend_x;
		this->m_mo_prev_pending_y = pend_y;
		this->m_mo_have_prev = true;
	}

	void legit::update_flick_speed( const math::vector3& view_angles )
	{
		const auto pend_x = systems::g_legit_input.pending_pitch( );
		const auto pend_y = systems::g_legit_input.pending_yaw( );
		const auto tick = g_shared.ctx( ).current_tick;

		// mesma conta do mouse override, mas sempre ligada (o trigger roda sem
		// aimbot): so vale contra a amostra do tick anterior, e o que o aimbot
		// injetou desde entao nao e mouse do usuario
		this->m_flick_speed = -1.0f;
		if ( this->m_flick_have_prev && tick - this->m_flick_prev_tick == 1 )
		{
			const auto dx = view_angles.x - ( this->m_flick_prev_view.x + ( this->m_flick_prev_pending_x - pend_x ) );
			const auto dy = std::remainder( view_angles.y - ( this->m_flick_prev_view.y + ( this->m_flick_prev_pending_y - pend_y ) ), 360.0f );
			if ( std::isfinite( dx ) && std::isfinite( dy ) )
			{
				this->m_flick_speed = std::sqrtf( dx * dx + dy * dy );
				// assisted: guarda a direcao; parado ela vale mais 1 s (neverwin)
				if ( this->m_flick_speed > 0.005f )
				{
					this->m_assist_dir_x = dx / this->m_flick_speed;
					this->m_assist_dir_y = dy / this->m_flick_speed;
					this->m_assist_dir_time = hclock::now( );
				}
			}
		}

		this->m_flick_prev_tick = tick;
		this->m_flick_prev_view = view_angles;
		this->m_flick_prev_pending_x = pend_x;
		this->m_flick_prev_pending_y = pend_y;
		this->m_flick_have_prev = true;
	}

	float legit::assist_factor( const math::vector3& view_angles, const math::vector3& aim_angle ) const
	{
		if ( hclock::now( ) - this->m_assist_dir_time > std::chrono::seconds( 1 ) )
		{
			return -1.0f;
		}

		auto delta = aim_angle - view_angles;
		math::helpers::normalize_angles( delta );
		const auto len = std::sqrtf( delta.x * delta.x + delta.y * delta.y );
		if ( !std::isfinite( len ) || len < 0.0001f )
		{
			return 1.0f;
		}

		return std::clamp( ( delta.x * this->m_assist_dir_x + delta.y * this->m_assist_dir_y ) / len, 0.0f, 1.0f );
	}

	bool legit::switch_delay_blocks( std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config )
	{
		const auto now = hclock::now( );

		const auto adopt = [ & ]( )
			{
				// so gasta RNG com curva ligada (sequencia padrao fica igual)
				if ( this->m_last_aim_pawn != pawn && config.aim_curve.value > 0 )
				{
					this->m_curve_side = random::floating( 0.0f, 1.0f ) < 0.5f ? -1.0f : 1.0f;
				}

				this->m_last_aim_pawn = pawn;
				this->m_last_aim_time = now;
				this->m_switch_pending_pawn = 0;
			};

		// alvo antigo velho demais: nao e troca, e alvo novo
		if ( this->m_last_aim_pawn && now - this->m_last_aim_time > std::chrono::seconds( 1 ) )
		{
			this->m_last_aim_pawn = 0;
		}

		if ( pawn == this->m_last_aim_pawn || !this->m_last_aim_pawn || config.switch_delay.value <= 0 )
		{
			adopt( );
			return false;
		}

		if ( this->m_switch_pending_pawn != pawn )
		{
			this->m_switch_pending_pawn = pawn;
			this->m_switch_start = now;
			this->m_switch_jitter = this->randomize( 1.0f );
		}

		if ( now - this->m_switch_start < std::chrono::milliseconds( static_cast< int >( static_cast< float >( std::min( config.switch_delay.value, 500 ) ) * this->m_switch_jitter ) ) )
		{
			return true;
		}

		adopt( );
		return false;
	}

	int legit::hitgroup_to_cfg( int hitgroup )
	{
		static constexpr int table[ ]{ -1, 0, 1, 2, 3, 3, 4, 4 };

		if ( hitgroup < 0 || hitgroup >= static_cast< int >( std::size( table ) ) )
		{
			return -1;
		}

		return table[ hitgroup ];
	}

} // namespace features::combat
