#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::combat {

	void shared::lagcomp::predict_movement( extrapolation_data& data, std::uintptr_t skip_entity ) const
	{
		if ( !addresses::globals::game_trace_manager )
		{
			return;
		}

		const auto sv_gravity = CONVAR ("sv_gravity")->get<float>( );

		if ( data.flags & cstypes::entity_flags::on_ground )
		{
			data.velocity.z = 0.0f;
		}
		else
		{
			data.velocity.z -= sv_gravity * cstypes::tick_interval;
		}

		const auto move_end = data.origin + data.velocity * cstypes::tick_interval;

		auto trace_result = systems::g_tracing.trace_hull(
			data.origin, move_end,
			data.obb_mins, data.obb_maxs,
			skip_entity, 0x1c3003, 4
		);

		if ( trace_result.fraction != 1.0f )
		{
			for ( auto i = 0; i < 2; ++i )
			{
				const auto dot = data.velocity.dot( trace_result.normal );
				data.velocity -= trace_result.normal * dot;

				const auto adjust = data.velocity.dot( trace_result.normal );
				if ( adjust < 0.0f )
				{
					data.velocity -= trace_result.normal * adjust;
				}

				const auto remaining_fraction = 1.0f - trace_result.fraction;
				const auto clip_end = trace_result.end_pos + data.velocity * ( cstypes::tick_interval * remaining_fraction );

				trace_result = systems::g_tracing.trace_hull(
					trace_result.end_pos, clip_end,
					data.obb_mins, data.obb_maxs,
					skip_entity, 0x1c3003, 4
				);

				if ( trace_result.fraction == 1.0f )
				{
					break;
				}
			}
		}

		// The final trace may start at a collision point. Its end position is the
		// clipped destination even when that follow-up trace completes fully.
		data.origin = trace_result.end_pos;

		const auto ground_end = math::vector3{ data.origin.x, data.origin.y, data.origin.z - 2.0f };
		const auto ground_trace = systems::g_tracing.trace_hull(
			data.origin, ground_end,
			data.obb_mins, data.obb_maxs,
			skip_entity, 0x1c3003, 4
		);

		data.flags &= ~cstypes::entity_flags::on_ground;

		if ( ground_trace.fraction != 1.0f && ground_trace.normal.z > 0.7f )
		{
			data.flags |= cstypes::entity_flags::on_ground;
		}
	}

	// Ping acima do sv_maxunlag (ex.: 200-300 ms com o padrao 0.2 s): o servidor
	// so volta o alvo ate `agora - sv_maxunlag`, mas o record mais novo que temos
	// ja e mais velho que isso — nenhum record e alcancavel e o aim nao tinha em
	// quem atirar. Aqui o ultimo record e empurrado para o futuro ate 1 tick
	// dentro do piso de rewind, e o tiro e carimbado nesse tick: o servidor
	// avalia o alvo exatamente onde a previsao o colocou.
	//
	// So roda quando NAO ha record valido (o legit chama no lugar do vazio):
	// com ping normal isto nunca e consultado.
	std::optional<shared::lagcomp::record> shared::lagcomp::extrapolate( std::uintptr_t pawn )
	{
		// Simtime parado alem do sv_maxunlag: o servidor nao tem track (poda) e
		// atira na pose ATUAL. Extrapolar a pose do ultimo simtime errava o alvo
		// que girou parado (log 10-08: recs=0 extrap=1 spd=0 yawnow 55-78).
		// Antes do lock: current( ) pega o mesmo shared_mutex.
		if ( !lagcomp::server_has_track( pawn ) )
		{
			return this->current( pawn );
		}

		std::shared_lock records_lock( this->m_records_mtx );

		auto it = this->m_records.find( pawn );
		if ( it == this->m_records.end( ) || it->second.empty( ) )
		{
			return std::nullopt;
		}

		const auto& latest = it->second.front( );
		if ( !latest.valid || latest.bone_count <= 0 || latest.is_valid( ) )
		{
			return std::nullopt;
		}

		const auto unlag = lagcomp::window( );
		if ( !unlag || unlag->current_time - latest.simulation_time > 1.0f )
		{
			return std::nullopt;
		}

		// Tick mais antigo que o servidor ainda restaura (floor ja tem 1 tick de
		// folga contra o erro de `now`). O tiro carimba render = tick + L + 1
		// (render_tick_for), entao o servidor restaura exatamente este tick.
		auto target_tick = unlag->floor_tick( );

		// A pose do record e a desenhada no frame da captura, que fica atras do
		// simtime (restore_ticks; ~2 ticks com ping 90, mais com fakelag). Prever
		// a partir do simtime andava esses ticks a menos: com ping alto (so
		// extrapolacao alcanca a janela) a bala passava atras do alvo.
		const auto base_ticks = lagcomp::restore_ticks( latest, unlag->lerp_ticks );

		// Record mais novo "novo demais" (ping ~0, servidor local): o render
		// passaria de `now`. Mesma pose, carimbada no ultimo tick aceito.
		if ( base_ticks > static_cast< float >( unlag->ceil_tick( ) ) )
		{
			auto clamped = latest;
			clamped.tick = unlag->ceil_tick( );
			clamped.simulation_time = cstypes::ticks_to_time( clamped.tick );
			clamped.extrapolated = true;
			clamped.is_applied = false;
			return clamped;
		}

		target_tick = std::min( target_tick, unlag->ceil_tick( ) );
		const auto ticks_to_extrapolate = static_cast< int >( std::lround( static_cast< float >( target_tick ) - base_ticks ) );

		if ( ticks_to_extrapolate <= 0 || ticks_to_extrapolate > k_max_predict_ticks )
		{
			return std::nullopt;
		}

		const auto stamp = [ & ]( record out ) -> record
			{
				out.simulation_time = cstypes::ticks_to_time( target_tick );
				out.tick = target_tick;
				out.extrapolated = true;
				out.is_applied = false;
				return out;
			};

		const auto velocity = memory::read<math::vector3>( pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );
		const auto speed = std::sqrtf( velocity.x * velocity.x + velocity.y * velocity.y );
		const auto flags = memory::read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );

		// Parado no chao: a pose do ultimo record JA e onde ele vai estar.
		if ( !std::isfinite( speed ) || ( speed < 1.0f && ( flags & cstypes::entity_flags::on_ground ) ) )
		{
			return stamp( latest );
		}

		float direction = std::atan2f( velocity.y, velocity.x ) * ( 180.0f / 3.14159265f );
		float direction_change = 0.0f;

		if ( it->second.size( ) > 1 )
		{
			const auto& prev = it->second[ 1 ];
			const auto dt = latest.simulation_time - prev.simulation_time;
			const auto origin_delta = latest.origin - prev.origin;

			if ( prev.valid && dt > 0.0f && dt <= 0.25f && ( origin_delta.x != 0.0f || origin_delta.y != 0.0f ) )
			{
				const auto prev_dir = std::atan2f( origin_delta.y, origin_delta.x ) * ( 180.0f / 3.14159265f );

				auto angle_diff = direction - prev_dir;
				while ( angle_diff > 180.0f ) angle_diff -= 360.0f;
				while ( angle_diff < -180.0f ) angle_diff += 360.0f;

				// Virada brusca (jiggle/counter-strafe): reta nenhuma acerta.
				if ( std::fabsf( angle_diff ) > 35.0f )
				{
					return std::nullopt;
				}

				direction_change = ( angle_diff / dt ) * cstypes::tick_interval;
			}
		}

		if ( std::fabsf( direction_change ) > 6.0f )
		{
			direction_change = 0.0f;
		}

		// Aceleracao no chao (2026-10-21): velocidade constante errava o peek
		// do HvH — o inimigo freia (counter-strafe) ou arranca, e com 6-10 ticks
		// de previsao a 250 u/s isso e 25-40 u fora. Variacao de velocidade
		// escalar medida nos 3 records mais novos (u/s por segundo), presa no
		// que o movimento do CS2 consegue (atrito + accel ~ 3000 u/s^2). Freando
		// para em 0 (nunca inverte); arrancando nao passa de max(vel, 260).
		auto speed_accel{ 0.0f };
		if ( it->second.size( ) > 2 && ( flags & cstypes::entity_flags::on_ground ) )
		{
			const auto& r0 = it->second[ 0 ];
			const auto& r1 = it->second[ 1 ];
			const auto& r2 = it->second[ 2 ];
			const auto dt1 = r0.simulation_time - r1.simulation_time;
			const auto dt2 = r1.simulation_time - r2.simulation_time;
			if ( r1.valid && r2.valid && dt1 > 0.0f && dt2 > 0.0f && dt1 <= 0.25f && dt2 <= 0.25f )
			{
				const auto d1 = r0.origin - r1.origin;
				const auto d2 = r1.origin - r2.origin;
				const auto s1 = std::sqrtf( d1.x * d1.x + d1.y * d1.y ) / dt1;
				const auto s2 = std::sqrtf( d2.x * d2.x + d2.y * d2.y ) / dt2;
				const auto accel = ( s1 - s2 ) / ( 0.5f * ( dt1 + dt2 ) );
				if ( std::isfinite( accel ) )
				{
					speed_accel = std::clamp( accel, -3000.0f, 3000.0f );
				}
			}
		}
		const auto speed_cap = std::fmaxf( speed, 260.0f );

		const auto collision = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pCollision"_hash ) );
		math::vector3 obb_mins{ -16.0f, -16.0f, 0.0f }, obb_maxs{ 16.0f, 16.0f, 72.0f };

		if ( collision )
		{
			obb_mins = memory::read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMins"_hash ) );
			obb_maxs = memory::read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMaxs"_hash ) );
		}

		extrapolation_data data{};
		data.origin = latest.origin;
		data.velocity = velocity;
		data.obb_mins = obb_mins;
		data.obb_maxs = obb_maxs;
		data.flags = flags;
		data.sim_time = latest.simulation_time;
		data.direction = direction;

		for ( auto i = 0; i < ticks_to_extrapolate; ++i )
		{
			data.direction += direction_change;
			while ( data.direction > 180.0f ) data.direction -= 360.0f;
			while ( data.direction < -180.0f ) data.direction += 360.0f;

			const auto rad = data.direction * ( 3.14159265f / 180.0f );
			auto current_speed = std::sqrtf( data.velocity.x * data.velocity.x + data.velocity.y * data.velocity.y );
			if ( speed_accel != 0.0f && ( data.flags & cstypes::entity_flags::on_ground ) )
			{
				current_speed = std::clamp( current_speed + speed_accel * cstypes::tick_interval, 0.0f, speed_cap );
			}
			data.velocity.x = std::cosf( rad ) * current_speed;
			data.velocity.y = std::sinf( rad ) * current_speed;

			data.sim_time += cstypes::tick_interval;

			this->predict_movement( data, pawn );
		}

		const auto origin_delta = data.origin - latest.origin;
		if ( !std::isfinite( origin_delta.x ) || !std::isfinite( origin_delta.y ) || !std::isfinite( origin_delta.z ) )
		{
			return std::nullopt;
		}

		auto extrap_record = stamp( latest );
		extrap_record.origin = data.origin;

		for ( auto i = 0; i < extrap_record.bone_count && i < 128; ++i )
		{
			extrap_record.bones[ i ].position.x += origin_delta.x;
			extrap_record.bones[ i ].position.y += origin_delta.y;
			extrap_record.bones[ i ].position.z += origin_delta.z;
		}

		return extrap_record;
	}

	shared::lagcomp::record* shared::lagcomp::predicted( std::uintptr_t pawn )
	{
		auto rec = this->extrapolate( pawn );
		if ( !rec )
		{
			return nullptr;
		}

		// Mesmo thread do run() (stage 6 / create_move), igual aos record* de
		// get_valid_records: o slot so some no run() quando o pawn sai/morre.
		auto& slot = this->m_predicted[ pawn ];
		slot = std::move( *rec );
		return &slot;
	}

} // namespace features::combat
