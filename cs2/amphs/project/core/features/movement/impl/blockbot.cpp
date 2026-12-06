#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>

#include "../movement.hpp"
#include "../pixel_surf_control.hpp"
#include "../blockbot_prediction.hpp"

namespace features::movement {

	namespace {

		constexpr float k_acquire_radius = 300.0f;
		// A locked target is kept a bit further out so it does not flicker at the edge.
		constexpr float k_release_radius = 450.0f;
		// Player hull is 32u wide: stand just past it, in their path.
		constexpr float k_front_offset = 34.0f;
		constexpr float k_adjacent_offset = 32.0f;
		// Intercept: tempo proprio ate o ponto (s), iteracoes do solve.
		constexpr float k_max_own_time = 0.3f;
		constexpr int k_intercept_iterations = 3;

		// ==== controle puro (sem engine; tests extraem este bloco) ====
		namespace control {

			constexpr float k_dt = 1.0f / 64.0f;
			// Margem da curva de frenagem (u): para um pouco antes do ponto.
			constexpr float k_brake_margin = 2.0f;
			// Deadband de posicao com histerese: entra < 3u (e rel. parado), sai > 8u.
			constexpr float k_settle_enter = 3.0f;
			constexpr float k_settle_exit = 8.0f;
			constexpr float k_settle_speed = 15.0f;
			// Input cheio so ganha do neutro se melhorar o erro de velocidade
			// por esta folga (u/s) - evita tremer entre os dois.
			constexpr float k_input_hysteresis = 4.0f;
			constexpr int k_direction_samples = 48;

			struct vec2
			{
				float x{}, y{};
			};

			[[nodiscard]] inline vec2 add( vec2 a, vec2 b ) { return { a.x + b.x, a.y + b.y }; }
			[[nodiscard]] inline vec2 sub( vec2 a, vec2 b ) { return { a.x - b.x, a.y - b.y }; }
			[[nodiscard]] inline vec2 mul( vec2 a, float s ) { return { a.x * s, a.y * s }; }
			[[nodiscard]] inline float dot( vec2 a, vec2 b ) { return a.x * b.x + a.y * b.y; }
			[[nodiscard]] inline float len( vec2 a ) { return std::hypot( a.x, a.y ); }
			[[nodiscard]] inline bool finite( vec2 a ) { return std::isfinite( a.x ) && std::isfinite( a.y ); }

			// Parametros do modelo de movimento do servidor (mesma matematica do
			// slowwalk_correction no chao e do test_strafer no ar).
			struct physics
			{
				float max_speed{ 250.0f };  // m_flMaxspeed = wishspeed com input cheio
				float accelerate{ 5.5f };   // sv_accelerate (chao)
				float air_accelerate{ 12.0f };
				float air_wishcap{ 30.0f }; // sv_air_max_wishspeed
				float friction{ 5.2f };
				float stop_speed{ 80.0f };
				float surface{ 1.0f };
				bool ground{ true };
			};

			// Um tick: no chao friccao ANTES da aceleracao (slowwalk_correction);
			// no ar sem friccao e wishspeed capado (ref_air_accel_sim do test_strafer).
			// `dir` unitario; input=false = neutro.
			[[nodiscard]] inline vec2 step_velocity( const physics& m, vec2 v, vec2 dir, bool input )
			{
				if ( m.ground )
				{
					const float speed = len( v );
					const float drop = std::max( speed, m.stop_speed ) * m.friction * m.surface * k_dt;
					const float after = std::max( 0.0f, speed - drop );
					v = speed > 0.001f ? mul( v, after / speed ) : vec2{};
					if ( !input )
						return v;
					const float add_speed = m.max_speed - dot( v, dir );
					if ( add_speed <= 0.0f )
						return v;
					return add( v, mul( dir, std::min( m.accelerate * m.max_speed * m.surface * k_dt, add_speed ) ) );
				}
				if ( !input )
					return v;
				const float add_speed = std::min( m.max_speed, m.air_wishcap ) - dot( v, dir );
				if ( add_speed <= 0.0f )
					return v;
				return add( v, mul( dir, std::min( m.air_accelerate * m.max_speed * m.surface * k_dt, add_speed ) ) );
			}

			// Distancia (u) que andamos a mais que o alvo ate a velocidade relativa
			// ao longo do eixo zerar, freando com input cheio contrario (counter
			// strafe: addspeed = maxspeed + u, acelera mais que a friccao sozinha).
			// u = nossa vel. no eixo, w = vel. do alvo no eixo. 1D, tickado.
			[[nodiscard]] inline float brake_distance( const physics& m, float closing, float w )
			{
				if ( !( closing > 0.0f ) )
					return 0.0f;
				float u = w + closing;
				float distance{};
				for ( int i = 0; i < 128; ++i )
				{
					const float before = u - w;
					if ( m.ground )
					{
						const float drop = std::max( std::fabs( u ), m.stop_speed ) * m.friction * m.surface * k_dt;
						u = u > 0.0f ? std::max( 0.0f, u - drop ) : std::min( 0.0f, u + drop );
						const float add_speed = m.max_speed + u;
						if ( add_speed > 0.0f )
							u -= std::min( m.accelerate * m.max_speed * m.surface * k_dt, add_speed );
					}
					else
					{
						const float add_speed = std::min( m.max_speed, m.air_wishcap ) + u;
						if ( add_speed > 0.0f )
							u -= std::min( m.air_accelerate * m.max_speed * m.surface * k_dt, add_speed );
					}
					const float after = u - w;
					if ( after <= 0.0f )
					{
						// Zerou dentro deste tick: so a fracao ate cruzar.
						const float f = before > after ? before / ( before - after ) : 1.0f;
						distance += before * 0.5f * f * k_dt;
						return distance;
					}
					distance += ( before + after ) * 0.5f * k_dt;
				}
				return distance;
			}

			// Curva de chaveamento: maior velocidade de aproximacao da qual ainda
			// da pra frear ate `available` u (bisseccao; brake_distance e monotona).
			[[nodiscard]] inline float closing_curve( const physics& m, float available, float w, float ceiling )
			{
				if ( !( available > 0.0f ) || !( ceiling > 0.0f ) )
					return 0.0f;
				if ( brake_distance( m, ceiling, w ) <= available )
					return ceiling;
				float lo{}, hi{ ceiling };
				for ( int i = 0; i < 16; ++i )
				{
					const float mid = ( lo + hi ) * 0.5f;
					( brake_distance( m, mid, w ) <= available ? lo : hi ) = mid;
				}
				return lo;
			}

			// Angulo ideal de strafe (graus) relativo a velocidade: mesma formula do
			// ref_ideal_angle do test_strafer (ganho maximo com wishspeed capado).
			[[nodiscard]] inline float ideal_air_angle( const physics& m, float speed )
			{
				if ( speed < 1.0f )
					return 15.0f;
				const float accel_speed = m.max_speed * m.air_accelerate * k_dt * m.surface;
				const float cos_theta = accel_speed >= m.air_wishcap
					? m.air_wishcap / ( 2.0f * speed )
					: ( m.air_wishcap - accel_speed ) / speed;
				return std::max( std::acos( std::clamp( cos_theta, -1.0f, 1.0f ) ) * ( 180.0f / std::numbers::pi_v<float> ), 1.0f );
			}

			struct request
			{
				vec2 rel_pos{};         // ponto de bloqueio - nossa origem
				vec2 velocity{};        // nossa velocidade
				vec2 target_velocity{}; // velocidade do alvo na chegada
				physics phys{};
				bool was_settled{};
				bool was_active{};
				bool strafe_side{}; // lado do strafe no ar quando alinhado (alterna)
			};

			struct result
			{
				bool input{};    // input cheio em `dir` (senao neutro)
				vec2 dir{};      // direcao em mundo (unitaria)
				bool settled{};
				vec2 desired{};  // velocidade absoluta pedida (debug/teste)
				bool strafe_side{};
			};

			// Lei de controle, no referencial do alvo:
			//  1) vel. relativa desejada = r_hat * min(s_max, curva(d)): acelera
			//     ate a curva de frenagem, depois segue a curva ate zerar em d.
			//  2) vel. absoluta desejada = vel. do alvo + relativa (casa a
			//     velocidade dele em vez de parar), capada no que o chao permite.
			//  3) escolhe o input de 1 tick (neutro ou cheio em N direcoes) que
			//     deixa a velocidade mais perto da desejada. No chao isso e o
			//     wishdir ao longo do erro (ou o contrario pra frear); no ar
			//     inclui os angulos otimos de strafe.
			[[nodiscard]] inline result solve( const request& in )
			{
				result out{};
				const auto& m = in.phys;
				const float d = len( in.rel_pos );
				const vec2 rel_vel = sub( in.velocity, in.target_velocity );

				out.settled = in.was_settled ? d < k_settle_exit
					: ( d < k_settle_enter && len( rel_vel ) < k_settle_speed );

				const float speed = len( in.velocity );
				const float cap = m.ground ? m.max_speed : std::max( speed, m.max_speed );
				float closing_cmd{};
				vec2 r{};
				if ( !out.settled && d > 0.001f )
				{
					r = mul( in.rel_pos, 1.0f / d );
					const float w = dot( in.target_velocity, r );
					const float closing = dot( in.velocity, r ) - w;
					// Maior s com |vt + r*s| <= cap: fecha o mais rapido possivel
					// sem pedir velocidade que o movimento nao da.
					const float vt2 = dot( in.target_velocity, in.target_velocity );
					const float disc = w * w - ( vt2 - cap * cap );
					const float s_max = std::max( 0.0f, -w + std::sqrt( std::max( 0.0f, disc ) ) );
					// Decisao discreta: o proximo tick anda closing*dt antes de reagir.
					const float available = d - k_brake_margin - std::max( closing, 0.0f ) * k_dt;
					closing_cmd = closing_curve( m, available, w, std::max( s_max, 1.0f ) );
					closing_cmd = std::min( closing_cmd, std::max( s_max, 0.0f ) );
				}
				out.desired = add( in.target_velocity, mul( r, closing_cmd ) );
				if ( const float l = len( out.desired ); l > cap && l > 0.0f )
					out.desired = mul( out.desired, cap / l );

				const vec2 neutral = step_velocity( m, in.velocity, {}, false );
				const float neutral_error = len( sub( neutral, out.desired ) );

				float best_error = std::numeric_limits<float>::max( );
				vec2 best_dir{};
				const auto consider = [ & ]( vec2 dir )
					{
						const float l = len( dir );
						if ( !( l > 0.0001f ) || !std::isfinite( l ) )
							return;
						dir = mul( dir, 1.0f / l );
						const float error = len( sub( step_velocity( m, in.velocity, dir, true ), out.desired ) );
						if ( error < best_error )
						{
							best_error = error;
							best_dir = dir;
						}
					};
				// Erro de velocidade depois da friccao: o wishdir otimo no chao.
				consider( sub( out.desired, neutral ) );
				for ( int i = 0; i < k_direction_samples; ++i )
				{
					const float a = 2.0f * std::numbers::pi_v<float> * static_cast< float >( i ) / k_direction_samples;
					consider( { std::cos( a ), std::sin( a ) } );
				}
				out.strafe_side = in.strafe_side;
				if ( !m.ground && speed > 15.0f )
				{
					const float vel_angle = std::atan2( in.velocity.y, in.velocity.x );
					const float theta = ideal_air_angle( m, speed ) * ( std::numbers::pi_v<float> / 180.0f );
					const vec2 plus{ std::cos( vel_angle + theta ), std::sin( vel_angle + theta ) };
					const vec2 minus{ std::cos( vel_angle - theta ), std::sin( vel_angle - theta ) };
					// Queremos manter/ganhar velocidade (perseguindo, nao freando):
					// mesma regra do ref_air_strafer do test_strafer - vira pro lado
					// do alvo no angulo ideal (curva sem perder vel.) e, alinhado,
					// alterna os lados pra ganhar. Erro guloso de 1 tick perderia
					// vel. na curva e nunca ganharia em linha reta.
					const float desired_speed = len( out.desired );
					const float delta = desired_speed > 1.0f
						? std::remainder( std::atan2( out.desired.y, out.desired.x ) - vel_angle, 2.0f * std::numbers::pi_v<float> )
						: std::numbers::pi_v<float>;
					// Alvo pra tras (>90 graus): curva lenta de strafe nao serve, freia guloso.
					if ( desired_speed >= speed - 10.0f && std::fabs( delta ) < 0.5f * std::numbers::pi_v<float> )
					{
						bool side{};
						if ( std::fabs( delta ) > 2.0f * ( std::numbers::pi_v<float> / 180.0f ) )
							side = delta > 0.0f;
						else
						{
							side = in.strafe_side;
							out.strafe_side = !in.strafe_side;
						}
						out.input = true;
						out.dir = side ? plus : minus;
						return out;
					}
					// Freando/ajuste fino: os angulos de strafe entram como candidatos.
					consider( plus );
					consider( minus );
				}

				const float margin = in.was_active ? 0.0f : k_input_hysteresis;
				if ( best_error + margin < neutral_error )
				{
					out.input = true;
					out.dir = best_dir;
				}
				return out;
			}

		} // namespace control
		// ==== fim controle puro ====

		struct candidate
		{
			std::uintptr_t controller{};
			std::uintptr_t pawn{};
			std::uint32_t handle{};
			math::vector3 origin{};
			math::vector3 velocity{};
			std::uint32_t flags{};
			float simulation_time{};
		};

		// Render thread reads this; create_move writes it.
		struct shared_state
		{
			bool active{};
			bool on_head{};
			std::uint32_t handle{};
			std::uintptr_t pawn{};
			math::vector3 origin{};
			math::vector3 block_point{};
			char name[ 64 ]{};
		};

		std::mutex g_state_mutex{};
		shared_state g_state{};

		void publish( const shared_state& state )
		{
			std::scoped_lock lock( g_state_mutex );
			g_state = state;
		}

		[[nodiscard]] bool read_candidate( std::uintptr_t controller, const systems::local::snapshot& local, candidate& out )
		{
			if ( !controller || controller == local.controller )
				return false;
			if ( !memory::safe_read<bool>( controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
				return false;

			const auto handle = memory::safe_read<std::uint32_t>( controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
			if ( !handle || handle == 0xffffffffu )
				return false;

			const auto pawn = systems::g_entities.lookup( handle );
			if ( !pawn || pawn == local.pawn )
				return false;
			if ( memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 )
				return false;

			const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( team != 2 && team != 3 )
				return false;

			const bool enemy = local.is_this_other_team( team );
			const auto& options = settings::g_movement.m_blockbot;
			if ( enemy && options.ignore_enemies.value )
				return false;
			if ( !enemy && options.ignore_teammates.value )
				return false;

			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node )
				return false;
			// Sem check de m_bDormant: pra pawn de jogador ele e ambiguo no schema e
			// pode ler lixo (ver player.overlay.cpp). Alvo a <450u nao fica dormant.
			const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			const auto velocity = memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );
			const auto flags = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
			if ( !origin || !velocity || !flags )
				return false;
			if ( !std::isfinite( origin->x ) || !std::isfinite( origin->y ) || !std::isfinite( origin->z )
				|| !std::isfinite( velocity->x ) || !std::isfinite( velocity->y ) || !std::isfinite( velocity->z ) )
				return false;

			out = { controller, pawn, handle, *origin, *velocity, *flags,
				memory::safe_read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) ).value_or( 0.0f ) };
			return true;
		}

		// Target standing on our head: their feet sit on top of our hull
		// (72u standing, 54u ducked) and they are roughly centred over us.
		[[nodiscard]] bool is_on_head( const candidate& c, const math::vector3& me )
		{
			const float dz = c.origin.z - me.z;
			return dz >= 45.0f && dz <= 80.0f && std::hypot( c.origin.x - me.x, c.origin.y - me.y ) < 40.0f;
		}

		// Ponto de bloqueio a partir do estado PREVISTO do alvo.
		[[nodiscard]] math::vector3 make_block_point( const detail::blockbot_prediction& pred, const math::vector3& me, bool on_head )
		{
			math::vector3 point{ pred.origin.x, pred.origin.y, pred.origin.z };
			if ( on_head )
				return point;
			const float speed = std::hypot( pred.velocity.x, pred.velocity.y );
			if ( speed > 20.0f )
			{
				// In front of them along their path.
				point.x += pred.velocity.x / speed * k_front_offset;
				point.y += pred.velocity.y / speed * k_front_offset;
			}
			else
			{
				// Standing still: sit flush against them on our side.
				const float dx = me.x - pred.origin.x, dy = me.y - pred.origin.y;
				const float d = std::hypot( dx, dy );
				if ( d > 0.001f )
				{
					point.x += dx / d * k_adjacent_offset;
					point.y += dy / d * k_adjacent_offset;
				}
			}
			return point;
		}

		// CONVAR( ) exige literal (hash consteval): recebe o ponteiro ja resolvido.
		[[nodiscard]] float convar_or( c_convar* var, float fallback )
		{
			if ( !var )
				return fallback;
			const float value = var->get<float>( );
			return std::isfinite( value ) && value >= 0.0f && value < 10000.0f ? value : fallback;
		}

		void jump_step( proto::base_usercmd_pb* base, bool pressed, float when )
		{
			if ( const auto step = systems::g_input.acquire_subtick_step( base->mutable_subtick_moves( ) ) )
			{
				step->set_button( cstypes::command_buttons::in_jump );
				step->set_pressed( pressed );
				step->set_when( when );
				step->set_yaw_delta( 0.0f );
				step->set_analog_forward_delta( 0.0f );
				step->set_analog_left_delta( 0.0f );
			}
		}

	} // namespace

	void blockbot::reset( )
	{
		this->m_target_handle = 0;
		this->m_target_was_grounded = true;
		this->m_jump_held = false;
		this->m_history.reset( );
		this->m_settled = false;
		this->m_input_active = false;
		this->m_strafe_side = false;
		publish( {} );
	}

	void blockbot::on_create_move( systems::input::usercmd* cmd )
	{
		if ( !cmd )
			return;
		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
			return;

		// 10-10 noite: safe mode bloqueia (zera yaw_delta nos subticks = robotico).
		if ( features::movement_safe_blocked( ) )
			return;

		const bool user_jump = ( cmd->buttons.value & cstypes::command_buttons::in_jump ) != 0;

		// Release the synthetic jump from last tick (one press edge, one release
		// edge). Never fabricate a release over a jump the user is holding.
		if ( this->m_jump_held )
		{
			if ( !user_jump )
			{
				jump_step( base, false, 0.0f );
				cmd->buttons.value_changed |= cstypes::command_buttons::in_jump;
			}
			this->m_jump_held = false;
		}

		const auto& options = settings::g_movement.m_blockbot;
		const auto local = systems::g_local.get( );
		if ( !options.enabled.value || !local.pawn || !local.is_alive )
		{
			if ( this->m_target_handle )
				this->reset( );
			return;
		}

		const auto& state = systems::g_prediction.pre( );
		const auto& me = state.networked_origin;

		// ---- target selection -------------------------------------------------
		candidate target{};
		bool found{ false };
		{
			candidate locked{}, head{}, nearest{};
			bool has_locked{}, has_head{}, has_nearest{};
			float nearest_dist{ k_acquire_radius };
			for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
			{
				candidate c{};
				if ( !read_candidate( player.ptr, local, c ) )
					continue;
				const float dist = c.origin.distance( me );
				if ( c.handle == this->m_target_handle && dist < k_release_radius )
				{
					locked = c;
					has_locked = true;
				}
				if ( dist >= k_acquire_radius )
					continue;
				if ( !has_head && is_on_head( c, me ) )
				{
					head = c;
					has_head = true;
				}
				if ( dist < nearest_dist )
				{
					nearest_dist = dist;
					nearest = c;
					has_nearest = true;
				}
			}
			// Someone landing on our head always wins; otherwise keep the lock.
			if ( has_head ) { target = head; found = true; }
			else if ( has_locked ) { target = locked; found = true; }
			else if ( has_nearest ) { target = nearest; found = true; }
		}

		if ( !found )
		{
			if ( this->m_target_handle )
				this->reset( );
			shared_state idle{};
			idle.active = true;
			publish( idle );
			return;
		}

		const bool target_grounded = ( target.flags & cstypes::entity_flags::on_ground ) != 0;
		if ( target.handle != this->m_target_handle )
		{
			// Seed with the current state so switching to an airborne target
			// never reads as a fresh jump. Historico e controle sao por alvo.
			this->m_target_handle = target.handle;
			this->m_target_was_grounded = target_grounded;
			this->m_history.reset( );
			this->m_settled = false;
			this->m_input_active = false;
		}

		// ---- historico do alvo ------------------------------------------------
		{
			// Tempo do snapshot do alvo (simulation time). Invalido = pula o tick:
			// nunca misturar com o tickbase local (anda na frente pela latencia e
			// faria o push rejeitar as amostras reais). push() ja descarta tick
			// repetido / tempo voltando / teleporte.
			const float time = target.simulation_time;
			if ( std::isfinite( time ) && time > 0.0f )
				this->m_history.push( { time, target.origin, target.velocity, target_grounded } );
		}

		const bool on_head = is_on_head( target, me );
		const bool local_grounded = ( state.flags & cstypes::entity_flags::on_ground ) != 0;

		const auto services = memory::safe_read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) ).value_or( 0 );
		const auto own_max_speed = services ? memory::safe_read<float>( services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) ) : std::nullopt;
		const bool own_max_valid = own_max_speed && std::isfinite( *own_max_speed ) && *own_max_speed > 1.0f && *own_max_speed < 1000.0f;
		const float max_speed = own_max_valid ? *own_max_speed : 250.0f;

		float target_max_speed = 250.0f;
		if ( const auto target_services = memory::safe_read<std::uintptr_t>( target.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) ).value_or( 0 ) )
		{
			const auto value = memory::safe_read<float>( target_services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) );
			if ( value && std::isfinite( *value ) && *value > 1.0f && *value < 1000.0f )
				target_max_speed = *value;
		}
		// Alvo agachado no chao anda a ~34% (so limita o cap da previsao).
		if ( target_grounded && ( target.flags & cstypes::entity_flags::ducking ) != 0 )
			target_max_speed *= 0.34f;

		const float vx = state.networked_velocity.x, vy = state.networked_velocity.y;
		const bool own_velocity_valid = std::isfinite( vx ) && std::isfinite( vy );

		// ---- intercept --------------------------------------------------------
		// lead = onde o alvo esta no servidor quando nosso comando chega;
		// + tempo que NOS levamos ate o ponto, resolvido em ponto fixo: vamos
		// pra onde ele VAI estar quando chegarmos (corta, nao persegue).
		detail::blockbot_prediction pred{ target.origin, target.velocity };
		math::vector3 point{ target.origin.x, target.origin.y, target.origin.z };
		{
			float lead = detail::blockbot_lead_time( );
			if ( !std::isfinite( lead ) || lead < 0.0f )
				lead = 2.0f * cstypes::tick_interval;
			float own_time{};
			for ( int i = 0; i < k_intercept_iterations; ++i )
			{
				pred = detail::predict( this->m_history, lead + own_time, target_max_speed );
				if ( !detail::blockbot_finite( pred.origin ) || !detail::blockbot_finite( pred.velocity ) )
					pred = { target.origin, target.velocity };
				point = make_block_point( pred, me, on_head );
				// Em cima da cabeca: so o lead, nao ha caminho a percorrer.
				if ( on_head || !own_velocity_valid )
					break;
				const float dx = point.x - me.x, dy = point.y - me.y;
				const float d = std::hypot( dx, dy );
				if ( !std::isfinite( d ) || d < 0.5f )
					break;
				const float toward = std::max( 0.0f, ( vx * dx + vy * dy ) / d );
				// Chao: acelera de `toward` ate max_speed (media); ar: o que carregamos.
				const float reach = local_grounded ? 0.5f * ( toward + max_speed ) : std::max( std::hypot( vx, vy ), toward );
				own_time = std::clamp( d / std::max( reach, 50.0f ), 0.0f, k_max_own_time );
			}
		}

		{
			shared_state published{};
			published.active = true;
			published.on_head = on_head;
			published.handle = target.handle;
			published.pawn = target.pawn;
			published.origin = target.origin;
			published.block_point = point;
			if ( !memory::safe_string( reinterpret_cast< const char* >( target.controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ),
				published.name, sizeof( published.name ) ) )
				published.name[ 0 ] = '\0';
			publish( published );
		}

		// Other movement owners win the tick.
		if ( g_pixel_surf.active_this_tick( ) || g_texture_bug.active_this_tick( ) || g_edgebug.active_this_tick( ) || g_jumpbug.active_this_tick( )
			|| g_test_strafer.handled_this_tick( ) )
		{
			this->m_target_was_grounded = target_grounded;
			this->m_input_active = false;
			return;
		}

		const auto type = memory::safe_read<std::uint8_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) );
		if ( !type || *type == cstypes::move_type::ladder || *type == cstypes::move_type::noclip )
		{
			this->m_target_was_grounded = target_grounded;
			this->m_input_active = false;
			return;
		}

		// WASD: ativado SEGURANDO a tecla do bind, o blockbot guia sozinho e o
		// WASD do usuario e descartado (pra sair, solta a tecla). Ligado pela
		// caixa (armed, sempre ativo) o usuario andando vence, senao ficaria preso.
		bool strip_user_keys{};
		{
			constexpr auto keys = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
				| cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
			// Walk/duck mudam o wishspeed de um jeito que o modelo nao cobre
			// (m_flMaxspeed pode ou nao ja vir escalado): cede em vez de chutar.
			constexpr auto slow = cstypes::command_buttons::in_sprint | cstypes::command_buttons::in_duck;
			const bool key_driven = !options.enabled.armed;
			const bool user_moving = ( cmd->buttons.value & keys ) != 0 || base->forwardmove( ) != 0.f || base->leftmove( ) != 0.f;
			if ( ( cmd->buttons.value & slow ) != 0 || ( user_moving && !key_driven ) )
			{
				this->m_target_was_grounded = target_grounded;
				this->m_input_active = false;
				return;
			}
			if ( user_moving )
			{
				// tira os steps de subtick das teclas de movimento (compacta o
				// repeated trocando ponteiros; os removidos ficam alocados depois
				// de m_current_size, como o protobuf espera)
				if ( auto* field = base->mutable_subtick_moves( ); field && field->m_rep )
				{
					int kept = 0;
					for ( int i = 0; i < field->m_current_size; ++i )
					{
						const auto element = field->m_rep->elements[ i ];
						const auto step = element ? proto::impl_ptr<proto::subtick_move_step>( element ) : nullptr;
						if ( step && ( step->button( ) & keys ) != 0 )
							continue;
						std::swap( field->m_rep->elements[ kept ], field->m_rep->elements[ i ] );
						++kept;
					}
					field->m_current_size = kept;
				}
				base->set_forwardmove( 0.f );
				base->set_leftmove( 0.f );
				const auto old = cmd->buttons.value;
				cmd->buttons.value &= ~static_cast< decltype( old ) >( keys );
				cmd->buttons.value_changed |= ( old ^ cmd->buttons.value ) & keys;
				strip_user_keys = true;
			}
		}

		// ---- jump sync --------------------------------------------------------
		if ( options.jump_sync.value && this->m_target_was_grounded && !target_grounded
			&& target.velocity.z > 0.0f && local_grounded && !user_jump
			// release + press precisam caber os dois (teto 32).
			&& base->subtick_moves_size( ) >= 0 && base->subtick_moves_size( ) <= 30 )
		{
			// release@1/64 + press@2/64 forces a press edge whatever state the
			// server-side mask was left in (same as bhop's recovery tap).
			jump_step( base, false, 1.0f / 64.0f );
			jump_step( base, true, 2.0f / 64.0f );
			cmd->buttons.value |= cstypes::command_buttons::in_jump;
			cmd->buttons.value_changed |= cstypes::command_buttons::in_jump;
			this->m_jump_held = true;
		}
		this->m_target_was_grounded = target_grounded;

		// ---- movement ---------------------------------------------------------
		if ( !base->viewangles( ) )
			return;
		const float yaw = base->viewangles( )->y( );
		const auto quantize = CONVAR( "sv_quantize_movement_input" );
		if ( !quantize || !std::isfinite( yaw ) )
			return;
		// Rotating the command angle would send shots elsewhere. Faca/zeus
		// usa in_second_attack; o tiro pode estar so no value_changed/scroll,
		// num step de subtick ou no attack1_start_history_index.
		constexpr auto attack_buttons = cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack;
		if ( ( ( cmd->buttons.value | cmd->buttons.value_changed | cmd->buttons.value_scroll ) & attack_buttons ) != 0
			|| cmd->csgo_user_cmd.attack1_start_history_index( ) >= 0 )
			return;
		// Teto de 32 steps por usercmd (estourou = engine dropa TUDO): +1 nosso.
		const int count = base->subtick_moves_size( );
		if ( count < 0 || count > 29 )
			return;
		for ( int i = 0; i < count; ++i )
		{
			const auto step = base->mutable_subtick_moves( i );
			if ( !step || ( step->button( ) & attack_buttons ) != 0 )
				return;
		}
		// An analog chain (pixel surf, strafers, autostop, ...) already
		// owns the axes this tick; button pulses (bhop, our jump) are fine.
		// Airstrafe do usuario ligado no ar sempre monta cadeia -> cedemos aqui.
		for ( int i = 0; i < count; ++i )
		{
			const auto step = base->mutable_subtick_moves( i );
			if ( !step || step->analog_forward_delta( ) != 0.f || step->analog_left_delta( ) != 0.f || step->yaw_delta( ) != 0.f )
				return;
		}

		if ( !own_max_valid || !own_velocity_valid )
			return;
		// Acumulador analogico cru do engine: so usado pros deltas do step
		// (nunca como vetor, entao nao precisa rebase de yaw).
		const auto& previous = state.last_movement_impulses;
		if ( !std::isfinite( previous.x ) || !std::isfinite( previous.y ) )
			return;
		if ( !std::isfinite( point.x ) || !std::isfinite( point.y ) )
			return;

		// ---- controle (referencial do alvo) ------------------------------------
		control::request request{};
		request.rel_pos = { point.x - me.x, point.y - me.y };
		request.velocity = { vx, vy };
		request.target_velocity = { pred.velocity.x, pred.velocity.y };
		request.phys.max_speed = max_speed;
		request.phys.accelerate = convar_or( CONVAR( "sv_accelerate" ), 5.5f );
		request.phys.air_accelerate = convar_or( CONVAR( "sv_airaccelerate" ), 12.0f );
		request.phys.air_wishcap = convar_or( CONVAR( "sv_air_max_wishspeed" ), 30.0f );
		request.phys.friction = convar_or( CONVAR( "sv_friction" ), 5.2f );
		request.phys.stop_speed = convar_or( CONVAR( "sv_stopspeed" ), 80.0f );
		request.phys.surface = std::isfinite( state.surface_friction ) && state.surface_friction > 0.0f && state.surface_friction <= 10.0f
			? state.surface_friction : 1.0f;
		request.phys.ground = local_grounded;
		request.was_settled = this->m_settled;
		request.was_active = this->m_input_active;
		request.strafe_side = this->m_strafe_side;
		if ( !control::finite( request.rel_pos ) || !control::finite( request.target_velocity ) )
			return;

		const auto solved = control::solve( request );
		if ( solved.input && !control::finite( solved.dir ) )
			return;
		this->m_settled = solved.settled;
		this->m_input_active = solved.input;
		this->m_strafe_side = solved.strafe_side;
		// Ocioso e o acumulador ja zerado: nada a mandar, nao emite step nem
		// mexe nas teclas.
		if ( !solved.input && previous.x == 0.0f && previous.y == 0.0f && !strip_user_keys )
			return;

		float forward{}, left{};
		float new_yaw = yaw;
		if ( solved.input )
		{
			if ( quantize->get<bool>( ) )
			{
				// sv_quantize_movement_input=1: a subtick yaw_delta + release pulse
				// gives ZERO server accel (measured in the edgebug work). Like
				// edgebug's apply_steering: full forward all tick with the
				// COMMAND angle carrying the heading (tambem no ar: um wishdir
				// por tick, o strafe otimo escolhido pelo solve).
				// Sem "giradas": em vez de virar o angulo inteiro pro heading, pega a
				// combinacao de W/A/S/D (8 direcoes, 45 graus) mais proxima relativa
				// a onde o usuario olha e gira so o RESIDUO (|r| <= 22.5). No chao,
				// residuo pequeno nem gira (replaneja todo tick); no ar o strafe
				// precisa do angulo exato.
				const auto heading = std::atan2( solved.dir.y, solved.dir.x ) * ( 180.0f / std::numbers::pi_v<float> );
				const auto rel = std::remainder( heading - yaw, 360.0f );
				if ( !std::isfinite( rel ) )
					return;
				const auto octant = std::round( rel / 45.0f );
				auto residual = rel - octant * 45.0f;
				constexpr float k_ground_deadzone = 8.0f;
				if ( local_grounded && std::fabs( residual ) < k_ground_deadzone )
					residual = 0.0f;
				const auto key_angle = octant * 45.0f * ( std::numbers::pi_v<float> / 180.0f );
				const auto kf = std::cos( key_angle ), kl = std::sin( key_angle );
				forward = std::fabs( kf ) > 0.3f ? std::copysign( 1.0f, kf ) : 0.0f;
				left = std::fabs( kl ) > 0.3f ? std::copysign( 1.0f, kl ) : 0.0f;
				new_yaw = residual != 0.0f ? yaw + residual : yaw;
			}
			else
			{
				// Analog input keeps fractional axes: express the world wish in the
				// command frame (make_surf_control's non-quantized path).
				const auto surf = detail::make_surf_control( solved.dir.x, solved.dir.y, yaw, false );
				if ( !std::isfinite( surf.forward ) || !std::isfinite( surf.left ) )
					return;
				forward = surf.forward;
				left = surf.left;
			}
		}

		// Same as edgebug/pixel surf: only the command (pb) angle turns; the
		// camera the user sees is untouched.
		const auto angles = new_yaw != yaw ? base->mutable_viewangles( ) : nullptr;
		if ( new_yaw != yaw && !angles )
			return;
		const auto step = systems::g_input.acquire_subtick_step( base->mutable_subtick_moves( ) );
		if ( !step )
			return;
		if ( angles )
		{
			angles->set_x( std::clamp( angles->x( ), -89.f, 89.f ) );
			angles->set_y( std::remainder( new_yaw, 360.f ) );
			angles->set_z( 0.f );
		}
		step->set_button( 0 );
		step->set_pressed( false );
		step->set_when( 0.f );
		step->set_yaw_delta( 0.f );
		step->set_analog_forward_delta( forward - previous.x );
		step->set_analog_left_delta( left - previous.y );
		base->set_forwardmove( forward );
		base->set_leftmove( left );

		constexpr auto movement_buttons = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
			| cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
		const auto old = cmd->buttons.value;
		cmd->buttons.value = ( old & ~movement_buttons )
			| ( forward > 0.f ? cstypes::command_buttons::in_forward : 0 )
			| ( forward < 0.f ? cstypes::command_buttons::in_back : 0 )
			| ( left > 0.f ? cstypes::command_buttons::in_moveleft : 0 )
			| ( left < 0.f ? cstypes::command_buttons::in_moveright : 0 );
		cmd->buttons.value_changed |= ( old ^ cmd->buttons.value ) & movement_buttons;
	}

	void blockbot::on_render( xdraw::draw_list& draw_list )
	{
		const auto& options = settings::g_movement.m_blockbot;
		if ( !options.enabled.value )
			return;

		shared_state state{};
		{
			std::scoped_lock lock( g_state_mutex );
			state = g_state;
		}
		if ( !state.active )
			return;

		const xdraw::color accent = options.target_color.value;
		const xdraw::color faint{ accent.r, accent.g, accent.b, static_cast< std::uint8_t >( accent.a / 2 ) };

		// Live pawn position (render rate) instead of the 64 Hz snapshot.
		math::vector3 feet{};
		bool has_feet{ false };
		if ( state.handle )
		{
			// A recycled slot resolves to another entity: only trust the live
			// read when it is still the pawn create_move locked; otherwise
			// fall back to the 64 Hz snapshot origin.
			const auto pawn = systems::g_entities.lookup( state.handle );
			feet = state.origin;
			has_feet = std::isfinite( feet.x ) && std::isfinite( feet.y ) && std::isfinite( feet.z );
			if ( pawn && pawn == state.pawn )
			{
				const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
				if ( node )
				{
					if ( const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ) )
					{
						feet = *origin;
						has_feet = std::isfinite( feet.x ) && std::isfinite( feet.y ) && std::isfinite( feet.z );
					}
				}
			}
		}

		const auto world_line = [ & ]( const math::vector3& a, const math::vector3& b, xdraw::color col, float width )
			{
				const auto sa = systems::g_view.project( a ), sb = systems::g_view.project( b );
				if ( !systems::g_view.projection_valid( sa ) || !systems::g_view.projection_valid( sb ) )
					return;
				draw_list.line( sa.x, sa.y, sb.x, sb.y, { 10, 12, 18, 150 }, width + 2.0f );
				draw_list.line( sa.x, sa.y, sb.x, sb.y, col, width );
			};

		if ( options.draw_grid.value && state.handle )
		{
			// 64u square, 8u cells, centred on the spot we are driving to.
			constexpr int cells = 8;
			constexpr float cell = 8.0f;
			const float half = cells * cell * 0.5f;
			const auto& c = state.block_point;
			for ( int i = 0; i <= cells; ++i )
			{
				const float o = -half + static_cast< float >( i ) * cell;
				world_line( { c.x + o, c.y - half, c.z + 1.0f }, { c.x + o, c.y + half, c.z + 1.0f }, faint, 1.0f );
				world_line( { c.x - half, c.y + o, c.z + 1.0f }, { c.x + half, c.y + o, c.z + 1.0f }, faint, 1.0f );
			}
		}

		if ( options.draw_target.value && has_feet )
		{
			constexpr int segments = 24;
			constexpr float radius = 18.0f;
			const float step = 2.0f * std::numbers::pi_v<float> / segments;
			for ( int i = 0; i < segments; ++i )
			{
				const float a0 = step * static_cast< float >( i ), a1 = step * static_cast< float >( i + 1 );
				world_line( { feet.x + std::cos( a0 ) * radius, feet.y + std::sin( a0 ) * radius, feet.z + 1.0f },
					{ feet.x + std::cos( a1 ) * radius, feet.y + std::sin( a1 ) * radius, feet.z + 1.0f }, accent, 1.6f );
			}
		}

		if ( !options.status.value )
			return;

		char line[ 128 ]{};
		if ( state.handle )
			std::snprintf( line, sizeof( line ), "blockbot: %s%s", state.name[ 0 ] ? state.name : "?", state.on_head ? " (head)" : "" );
		else
			std::snprintf( line, sizeof( line ), "blockbot: searching" );

		const auto measured = xdraw::measure_text( line );
		if ( measured.second <= 0.0f )
			return;
		constexpr float pad_x{ 10.0f }, pad_y{ 5.0f };
		const float width = measured.first + pad_x * 2.0f, height = measured.second + pad_y * 2.0f;

		const auto viewport = xdraw::viewport_size( );
		const float screen_w = static_cast< float >( viewport.first ), screen_h = static_cast< float >( viewport.second );
		if ( screen_w <= 0.f || screen_h <= 0.f )
			return;
		auto& nx = settings::g_movement.m_blockbot.pos_x.value;
		auto& ny = settings::g_movement.m_blockbot.pos_y.value;
		const auto constrain = [ ]( float& value, float screen, float extent )
			{
				if ( !std::isfinite( value ) || value < 0.f ) value = -1.f;
				else value = std::clamp( value, 0.f, std::max( 0.f, screen - extent ) / screen );
			};
		constrain( nx, screen_w, width );
		constrain( ny, screen_h, height );
		float x{}, y{};
		const bool grabbable = rendering::hud_drag( xui::fnv1a( "hud_blockbot_status" ), width, height,
			std::max( 0.f, screen_w * .5f - width * .5f ),
			std::clamp( screen_h * .5f + 160.f, 0.f, std::max( 0.f, screen_h - height ) ), nx, ny, x, y );
		x = std::floor( x );
		y = std::floor( y );

		draw_list.rect_filled( x, y, width, height, { 12, 14, 20, 170 }, xdraw::corner_radius{ 8.0f } );
		if ( grabbable )
			draw_list.rect( x - 2.f, y - 2.f, width + 4.f, height + 4.f, accent, xdraw::corner_radius{ 8.f } );
		draw_list.text( x + pad_x, y + pad_y, line, state.handle ? accent : xdraw::color{ 198, 196, 214, 200 } );
	}

} // namespace features::movement
