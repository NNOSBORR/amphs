#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/movement/contact_probe.hpp>

namespace features::combat {

	namespace detail {

		struct bullet_trace_record
		{
			float enter_fraction;
			float exit_fraction;
			float damage_applied;
			int team_at_contact;
			std::uint16_t enter_contact_ix;
			std::uint16_t exit_contact_ix;
			std::uint8_t can_penetrate;
			std::uint8_t pad[ 3 ];
		};

	} // namespace detail

	void shared::penetration::prepare( std::uintptr_t weapon_vdata, std::uintptr_t weapon )
	{
		if ( !weapon_vdata || !weapon )
		{
			return;
		}

		this->m_weapon_data = weapon_data
		{
			.damage = static_cast< float >( memory::read<int>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_nDamage"_hash ) ) ),
			.penetration = memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flPenetration"_hash ) ),
			.range_modifier = memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flRangeModifier"_hash ) ),
			.range = memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flRange"_hash ) ),
			.armor_ratio = memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flArmorRatio"_hash ) ),
			.headshot_multiplier = memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flHeadshotMultiplier"_hash ) )
		};
	}

	shared::penetration::run_context shared::penetration::prepare_target( std::uintptr_t target_pawn, lagcomp::record* record ) const
	{
		run_context ctx{};
		ctx.target_pawn = target_pawn;
		ctx.record = record;
		if ( record && record->game_scene_node )
		{
			ctx.hitboxes = systems::g_hitboxes.query( record->game_scene_node );
		}

		ctx.target_armor = memory::read<int>( target_pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) );
		ctx.target_team = memory::read<int>( target_pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );

		if ( ctx.target_armor > 0 )
		{
			const auto services = memory::read<std::uintptr_t>( target_pawn + SCHEMA( "C_BasePlayerPawn", "m_pItemServices"_hash ) );
			if ( services )
			{
				ctx.has_helmet = memory::read<bool>( services + SCHEMA( "CCSPlayer_ItemServices", "m_bHasHelmet"_hash ) );
			}
		}

		ctx.scales =
		{
			.ct_head = CONVAR ("mp_damage_scale_ct_head")->get<float>( ),
			.t_head = CONVAR ("mp_damage_scale_t_head")->get<float>( ),
			.ct_body = CONVAR ("mp_damage_scale_ct_body")->get<float>( ),
			.t_body = CONVAR ("mp_damage_scale_t_body")->get<float>( )
		};

		ctx.armor_ratio = this->m_weapon_data.armor_ratio;
		ctx.headshot_multiplier = this->m_weapon_data.headshot_multiplier;

		const auto head_only = CONVAR( "mp_damage_headshot_only" );
		ctx.head_only = head_only && head_only->get<bool>( );

		return ctx;
	}

	bool shared::penetration::run( const math::vector3& start, const math::vector3& end, const run_context& ctx, std::uintptr_t local_pawn, int local_team, result& out ) const
	{
		if ( this->m_weapon_data.damage <= 0.0f )
		{
			return false;
		}

		const auto direction = ( end - start ).normalized( );
		const auto trace_delta = direction * this->m_weapon_data.range;

		auto filter = systems::g_tracing.make_filter( local_pawn, 0x1c300b, 3, 15 );
		// Scanning calls this hundreds of times in a frame. Reuse the large
		// trace buffer per worker instead of allocating and freeing 7 KB per point.
		// constinit + tls_var: thread_local geraria TLS estatico (quebra em
		// manual map) e um static comum geraria magic static. Ver utilities/tls.hpp.
		static constinit utilities::tls_var< systems::tracing::trace_data > trace_storage{};
		auto* trace = &trace_storage.get( );
		*trace = {};
		trace->array_pointer = &trace->elements;
		trace->hit_array_pointer = &trace->hit_elements;

		g_shared.m_current_autowall_record = ctx.record;
		g_shared.m_autowalling = true;

		// The hitbox-transform hook supplies this thread's record directly.
		// Do not swap the live entity pose: Present may read it concurrently.
		systems::g_tracing.setup_trace( trace, start, trace_delta, filter, 4, true );

		g_shared.m_autowalling = false;
		g_shared.m_current_autowall_record = nullptr;

		const auto num_hits = trace->num_hits;
		const auto hit_array = reinterpret_cast< std::uintptr_t >( trace->hit_array_pointer );

		if ( num_hits <= 0 )
		{
			out = {};
			return false;
		}

		const auto surface_array = reinterpret_cast< std::uintptr_t >( trace->array_pointer );

		memory::call<void> (PATTERN (patterns::trace_bullet), trace, this->m_weapon_data.damage, this->m_weapon_data.penetration, this->m_weapon_data.range_modifier, 4, local_team, static_cast<std::uintptr_t>(0));

		auto actual_hitbox{ -1 };
		auto closest_hitbox_fraction{ 1.0f };
		if ( ctx.record )
		{
			for ( const auto& hitbox : ctx.hitboxes )
			{
				if ( hitbox.bone < 0 || hitbox.bone >= ctx.record->bone_count )
				{
					continue;
				}

				const auto& bone = ctx.record->bones[ hitbox.bone ];
				auto fraction{ 1.0f };
				auto intersects{ false };

				if ( hitbox.radius > 0.001f )
				{
					const auto capsule_start = bone.rotation.rotate_vector( hitbox.mins ) + bone.position;
					const auto capsule_end = bone.rotation.rotate_vector( hitbox.maxs ) + bone.position;
					intersects = g_shared.ray_vs_capsule( start, trace_delta, capsule_start, capsule_end, hitbox.radius, fraction );
				}
				else
				{
					auto inverse = bone.rotation;
					inverse.x = -inverse.x;
					inverse.y = -inverse.y;
					inverse.z = -inverse.z;

					const auto local_origin = inverse.rotate_vector( start - bone.position );
					const auto local_delta = inverse.rotate_vector( trace_delta );
					auto entry{ 0.0f };
					auto exit{ 1.0f };

					const auto intersect_axis = [ & ]( float origin, float delta, float minimum, float maximum )
						{
							if ( std::fabsf( delta ) < 1.0e-8f )
							{
								return origin >= minimum && origin <= maximum;
							}

							auto first = ( minimum - origin ) / delta;
							auto second = ( maximum - origin ) / delta;
							if ( first > second ) std::swap( first, second );
							entry = std::max( entry, first );
							exit = std::min( exit, second );
							return entry <= exit;
						};

					intersects = intersect_axis( local_origin.x, local_delta.x, hitbox.mins.x, hitbox.maxs.x ) &&
						intersect_axis( local_origin.y, local_delta.y, hitbox.mins.y, hitbox.maxs.y ) &&
						intersect_axis( local_origin.z, local_delta.z, hitbox.mins.z, hitbox.maxs.z );
					fraction = entry;
				}

				if ( intersects && fraction < closest_hitbox_fraction )
				{
					closest_hitbox_fraction = fraction;
					actual_hitbox = hitbox.index;
				}
			}
		}

		auto penetrated{ false };
		auto walls{ 0 };

		for ( auto i = 0; i < num_hits; ++i )
		{
			auto hit = reinterpret_cast< detail::bullet_trace_record* >( hit_array + i * sizeof( detail::bullet_trace_record ) );
			const auto damage = *reinterpret_cast< float* >( reinterpret_cast< std::uintptr_t >( hit ) + 8 );

			if ( damage <= 0.0f )
			{
				break;
			}

			if ( ( hit->can_penetrate & 1 ) != 0 )
			{
				penetrated = true;
				++walls;

				if ( *reinterpret_cast< float* >( reinterpret_cast< std::uintptr_t >( hit ) + 4 ) == 1.0f )
				{
					break;
				}

				continue;
			}

			const auto trace_holder = surface_array + sizeof( systems::tracing::trace_array_element ) * ( hit->enter_contact_ix & 0x7fff );
			const auto hit_handle = memory::read<std::uint32_t>( trace_holder + 0x2c );
			const auto hit_entity = systems::g_entities.lookup( hit_handle );

			if ( !hit_entity || hit_entity != ctx.target_pawn )
			{
				continue;
			}

			// Hitbox que o ENGINE acertou (reverie ReadTargetImpact):
			// segmento tipo 1 (+0x33) carrega o CHitBox* em +0x10. E o mesmo
			// clip do servidor na pose do record (hook de transforms), entao a
			// 1a hitbox do raio sai daqui; a geometria propria fica de fallback.
			auto engine_hitbox{ -1 };
			for ( const auto contact : { static_cast< unsigned >( hit->enter_contact_ix & 0x7fff ), static_cast< unsigned >( hit->exit_contact_ix & 0x7fff ) } )
			{
				if ( contact >= std::tuple_size_v< decltype( systems::tracing::trace_data::elements ) > )
				{
					continue;
				}

				const auto segment = surface_array + sizeof( systems::tracing::trace_array_element ) * contact;
				if ( memory::read<std::uint8_t>( segment + 0x33 ) != 1 || memory::read<std::uint32_t>( segment + 0x2c ) != hit_handle )
				{
					continue;
				}

				engine_hitbox = systems::hitboxes::hitbox_from_pointer( ctx.hitboxes, memory::read<std::uintptr_t>( segment + 0x10 ) );
				if ( engine_hitbox >= 0 )
				{
					break;
				}
			}

			if ( engine_hitbox >= 0 )
			{
				actual_hitbox = engine_hitbox;
			}

			if ( actual_hitbox < 0 )
			{
				continue;
			}

			out.hitbox = actual_hitbox;
			out.hitgroup = systems::g_hitboxes.hitgroup_from_hitbox( actual_hitbox );
			out.penetrated = penetrated;
			out.walls = walls;
			out.damage = damage;

			this->scale_damage( out.hitgroup, ctx.target_armor, ctx.has_helmet, ctx.target_team, ctx.armor_ratio, ctx.headshot_multiplier, ctx.scales, out.damage );
			if ( ctx.head_only && out.hitgroup != 1 )
			{
				out.damage = 0.0f;
			}

			return true;
		}

		out = {};
		return false;
	}

	void shared::penetration::scale_damage( int hitgroup, int armor, bool has_helmet, int team, float armor_ratio, float headshot_multiplier, const damage_scales& scales, float& damage ) const
	{
		const auto is_ct = ( team == 3 );
		const auto head_scale = is_ct ? scales.ct_head : scales.t_head;
		const auto body_scale = is_ct ? scales.ct_body : scales.t_body;

		switch ( hitgroup )
		{
		case 1:
			damage *= headshot_multiplier * head_scale;
			break;
		case 2:
		case 4:
		case 5:
		case 8:
			damage *= body_scale;
			break;
		case 3:
			damage *= 1.25f * body_scale;
			break;
		case 6:
		case 7:
			damage *= 0.75f * body_scale;
			break;
		default:
			break;
		}

		const auto is_head = ( hitgroup == 1 );
		const auto is_armored = ( hitgroup >= 1 && hitgroup <= 5 ) || ( hitgroup == 8 );

		if ( armor <= 0 || !is_armored || ( is_head && !has_helmet ) )
		{
			damage = std::floor( damage );
			return;
		}

		constexpr auto armor_bonus{ 0.5f };
		const auto armor_ratio_scaled = armor_ratio * 0.5f;

		auto damage_to_health = damage * armor_ratio_scaled;
		auto damage_to_armor = ( damage - damage_to_health ) * armor_bonus;

		if ( damage_to_armor > static_cast< float >( armor ) )
		{
			damage_to_health = damage - ( static_cast< float >( armor ) / armor_bonus );
		}

		damage = std::floor( damage_to_health );
	}

	bool shared::lagcomp::record::setup( std::uintptr_t pawn, bool at_current_time )
	{
		this->pawn = pawn;
		this->game_scene_node = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );

		if ( !this->game_scene_node )
		{
			return false;
		}

		this->bone_cache = memory::read<std::uintptr_t>( this->game_scene_node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x80 );
		if ( !this->bone_cache )
		{
			return false;
		}

		this->bone_count = memory::read<int>( this->game_scene_node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x8c );
		if ( this->bone_count <= 0 )
		{
			return false;
		}
		this->bone_count = std::min( this->bone_count, 128 );

		const auto abs_origin = memory::read<math::vector3>( this->game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
		const auto abs_rotation = memory::read<math::vector3>( this->game_scene_node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) );
		if ( !std::isfinite( abs_origin.x ) || !std::isfinite( abs_origin.y ) || !std::isfinite( abs_origin.z ) )
		{
			return false;
		}

		// Network origin is encoded. Records and bones must stay in the same
		// evaluated world-space coordinate system.
		this->origin = abs_origin;
		this->rotation = abs_rotation;

		{
			const auto eye_angles = memory::read<math::vector3>( pawn + SCHEMA( "C_CSPlayerPawn", "m_angEyeAngles"_hash ) );
			this->eye_pitch = std::isfinite( eye_angles.x ) ? eye_angles.x : 0.0f;
			this->eye_yaw = std::isfinite( eye_angles.y ) ? eye_angles.y : 0.0f;
		}

		this->simulation_time = memory::read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) );

		this->shot_time = -1.0f;
		this->shooting = false;
		if ( const auto weapon_services = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ) )
		{
			const auto weapon_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
			if ( const auto weapon = systems::g_entities.lookup( weapon_handle ) )
			{
				const auto last_shot = memory::read<float>( weapon + SCHEMA( "C_CSWeaponBase", "m_fLastShotTime"_hash ) );
				this->shot_time = std::isfinite( last_shot ) ? last_shot : -1.0f;
			}
		}

		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		if ( !global_vars )
		{
			return false;
		}

		const auto backup_current_time = memory::read<float>( global_vars + 0x30 );
		const auto backup_tick_count = memory::read<int>( global_vars + 0x44 );
		if ( !at_current_time )
		{
			memory::write<float>( global_vars + 0x30, this->simulation_time );
			memory::write<int>( global_vars + 0x44, cstypes::time_to_ticks( this->simulation_time ) );
		}

		memory::call<void>(PATTERN (patterns::game_scene_node_set_mesh_group), this->game_scene_node, 0xfffff );
		memory::call<void>(PATTERN (patterns::game_scene_node_set_skeleton), this->game_scene_node, 0x100 );

		if ( !at_current_time )
		{
			memory::write<int>( global_vars + 0x44, backup_tick_count );
			memory::write<float>( global_vars + 0x30, backup_current_time );
		}

		this->bone_cache = memory::read<std::uintptr_t>( this->game_scene_node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x80 );
		if ( !this->bone_cache )
		{
			return false;
		}

		// Skeleton evaluation can reallocate the buffer and change its length.
		const auto evaluated_count = memory::safe_read<int>( this->game_scene_node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x8c );
		if ( !evaluated_count || *evaluated_count <= 0 || *evaluated_count > 4096 )
			return false;
		this->buffer_bone_count = *evaluated_count;
		this->bone_count = std::min( this->buffer_bone_count, 128 );
		std::memcpy( this->bones, reinterpret_cast< void* >( this->bone_cache ), sizeof( systems::bones::data ) * this->bone_count );

		this->tick = cstypes::time_to_ticks( this->simulation_time );

		// Slot do frame input ring (40 B, ReadFrameInput client 0x180D04F20):
		// +0x00 frame, +0x04 render tick, +0x08 render frac, +0x0C/+0x10 player.
		this->has_render = false;
		if ( addresses::globals::frame_input_ring_base && addresses::globals::frame_input_ring_idx )
		{
			const auto idx = static_cast< unsigned >( memory::read<int>( addresses::globals::frame_input_ring_idx ) ) % 10u;
			const auto slot = addresses::globals::frame_input_ring_base + 40ull * idx;
			const auto ring_tick = memory::read<int>( slot + 0x04 );
			const auto ring_frac = memory::read<float>( slot + 0x08 );
			if ( ring_tick > 0 && std::isfinite( ring_frac ) && ring_frac >= 0.0f && ring_frac < 1.0f )
			{
				this->render_tick = ring_tick;
				this->render_frac = ring_frac;
				this->has_render = true;
			}
		}

		this->valid = true;

		return true;
	}

	std::optional<shared::lagcomp::unlag_window> shared::lagcomp::window( )
	{
		// RE 2026-10-08 (ida_work/cs2_20261008/shot_lagcomp_re.md):
		//   target = clamp( render_tick, now - sv_maxunlag, now )   0x180EC49E0 / 0x180EBB400
		//   pose   = target - ( round( LerpTime*64 ) + 1 ) ticks      0x180ED891B..0x180ED898C
		// `now` e o tickcount do servidor quando ele roda o NOSSO comando, que
		// e o player tick que o cliente carimba (o servidor o prende em
		// [srv-3, srv+1]). Antes: curtime + latency — se curtime ja era o
		// tempo previsto a latencia entrava 2x e a janela perdia ~ping.
		const auto local = systems::g_local.get( );
		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );

		if ( !local.pawn || !global_vars )
		{
			return std::nullopt;
		}

		const auto max_unlag = [ ]
			{
				const auto server_limit = CONVAR ("sv_maxunlag")->get<float>( );
				const auto player_limit = CONVAR ("sv_maxunlag_player")->get<float>( );
				return player_limit > 0.0f ? std::min( server_limit, player_limit ) : server_limit;
			}( );

		if ( !std::isfinite( max_unlag ) )
		{
			return std::nullopt;
		}

		unlag_window out{};
		out.max_unlag = std::clamp( max_unlag, 0.0f, 2.0f );

		// L: o servidor usa round( LerpTime*64 ) do atirador (controller+0x5A8,
		// cl_interp_ratio/64). get_interp_amount do cliente devolve o mesmo
		// valor (1/64 por padrao).
		if ( const auto get_interp = PATTERN( patterns::get_interp_amount ) )
		{
			const auto lerp = memory::call<float>( get_interp, local.pawn );
			if ( std::isfinite( lerp ) && lerp >= 0.0f && lerp < 0.5f )
			{
				out.lerp_ticks = static_cast< int >( lerp / cstypes::tick_interval + 0.5f );
			}
		}

		if ( const auto net_channel = memory::call<std::uintptr_t>( PATTERN( patterns::get_net_channel ), 0, 0 ) )
		{
			const auto latency = memory::call_vfunc<float>( net_channel, 10, 0 );
			if ( std::isfinite( latency ) && latency >= 0.0f && latency < 5.0f )
			{
				out.latency = latency;
			}
		}

		const auto tick_base = local.controller
			? memory::read<int>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) )
			: 0;

		auto ring_tick{ 0 };
		if ( addresses::globals::frame_input_ring_base && addresses::globals::frame_input_ring_idx )
		{
			const auto idx = static_cast< unsigned >( memory::read<int>( addresses::globals::frame_input_ring_idx ) ) % 10u;
			ring_tick = memory::read<int>( addresses::globals::frame_input_ring_base + 40ull * idx + 0x0c );
		}

		if ( ring_tick > 0 && ( tick_base <= 0 || std::abs( ring_tick - tick_base ) <= 64 ) )
		{
			out.now_tick = ring_tick;
			out.from_ring = true;
		}
		else if ( tick_base > 0 )
		{
			out.now_tick = tick_base;
		}
		else
		{
			const auto current_time = memory::read<float>( global_vars + 0x30 );
			if ( !std::isfinite( current_time ) )
			{
				return std::nullopt;
			}

			out.now_tick = cstypes::time_to_ticks( current_time + out.latency );
		}

		// O servidor ignora o render tick se ele estiver a mais de 200 ms da
		// estimativa dele (now - latency): so pesa com sv_maxunlag > 0.2.
		const auto reach_seconds = std::min( out.max_unlag, out.latency + 0.2f );

		// Dois limites (RE 2026-10-08, shot_lagcomp_re.md):
		//  - clamp do render: render >= now - reach  ->  pose >= now - reach - (L+1)
		//  - poda do track: RecordDataIntoTrack (fim do frame now-1) apaga record
		//    com simtime < curtime - sv_maxunlag  ->  pose >= (now-1) - maxunlag.
		// A poda e 1 tick MAIS restritiva que o clamp (com L = 1): o record que o
		// log mostrava com edge=0 estava na borda da poda, e qualquer erro de 1
		// tick no `now` do servidor fazia ele restaurar outro record.
		// Folga sobre o mais restritivo dos dois: era 2 ticks fixos; agora sai da
		// calibracao do relogio (clock_margin, 0,5..2 ticks conforme a variacao
		// medida entre o tick previsto e o tick do servidor). Com 100 ms de ping
		// o record mais novo ja nascia na borda (age 11t, edge 0) e os 2 ticks
		// fixos jogavam fora o unico historico que sobrava.
		const auto safety_ticks = clock_margin( );
		const auto now_f = static_cast< float >( out.now_tick );
		const auto clamp_floor = now_f - reach_seconds / cstypes::tick_interval - static_cast< float >( out.lerp_ticks + 1 );
		const auto prune_floor = now_f - 1.0f - out.max_unlag / cstypes::tick_interval;
		const auto floor_tick = std::max( clamp_floor, prune_floor ) + safety_ticks;

		out.current_time = cstypes::ticks_to_time( out.now_tick );
		out.budget = std::max( 0.0f, ( now_f - floor_tick ) * cstypes::tick_interval );
		return out;
	}

	namespace
	{
		// Calibracao do relogio (2026-10-21). O piso da janela depende do tick em
		// que o servidor RODA o nosso comando; o cliente so tem o tick previsto
		// (player tick do ring). Erro tipico = variacao da chegada dos pacotes.
		// A cada snapshot novo (stage 6): d = tick previsto - tick do snapshot.
		// A media de d e ping + fila (constante); o que importa e o quanto d
		// oscila — e o quanto o servidor pode rodar o comando depois do previsto.
		// Escrito so no stage 6 (lagcomp::run); lido por window() de qualquer
		// thread (scan paralelo) via atomics.
		struct clock_calibration
		{
			int last_server_tick{};
			int samples{};
			float mean{};
			float dev{};
		};
		clock_calibration g_clock{};
		std::atomic<float> g_clock_margin{ 2.0f };
		std::atomic<float> g_clock_mean{ 0.0f };
		std::atomic<float> g_clock_dev{ -1.0f };
		std::atomic<int> g_snapshot_tick{ 0 };

		constexpr auto k_clock_min_samples{ 64 };   // ~1 s de snapshots a 64/s
		constexpr auto k_clock_alpha{ 0.03f };      // EWMA: ~0,5 s de memoria
		constexpr auto k_margin_min{ 0.5f };
		constexpr auto k_margin_max{ 2.0f };
	} // namespace

	void shared::lagcomp::sample_clock( int now_tick )
	{
		// Sem outro player vivo (fim de round) nao ha tick de snapshot: mantem a
		// calibracao; troca de mapa cai no salto > 64 abaixo.
		const auto srv = server_tick( );
		if ( srv <= 0 || now_tick <= 0 )
		{
			return;
		}

		if ( srv == g_clock.last_server_tick )
		{
			return;
		}

		const auto d = static_cast< float >( now_tick - srv );

		// Troca de mapa / reconexao / salto grande: recomeca.
		if ( g_clock.samples > 0 && std::fabs( d - g_clock.mean ) > 64.0f )
		{
			g_clock = {};
		}

		g_clock.last_server_tick = srv;
		if ( g_clock.samples == 0 )
		{
			g_clock.mean = d;
			g_clock.dev = 0.5f;
		}
		else
		{
			g_clock.mean += k_clock_alpha * ( d - g_clock.mean );
			g_clock.dev += k_clock_alpha * ( std::fabs( d - g_clock.mean ) - g_clock.dev );
		}
		++g_clock.samples;

		// Snapshot e tick previsto andam em passo de 1 tick: d oscila ~0,3 mesmo
		// numa conexao perfeita. Folga = 0,5 + 1,5 x desvio acima disso (perda,
		// fakelag do proprio cliente, jitter de rota), presa em [0,5, 2].
		auto margin = k_margin_max;
		if ( g_clock.samples >= k_clock_min_samples )
		{
			margin = std::clamp( k_margin_min + 1.5f * std::max( 0.0f, g_clock.dev - 0.3f ), k_margin_min, k_margin_max );
		}

		g_clock_margin.store( margin, std::memory_order_relaxed );
		g_clock_mean.store( g_clock.mean, std::memory_order_relaxed );
		g_clock_dev.store( g_clock.samples >= k_clock_min_samples ? g_clock.dev : -1.0f, std::memory_order_relaxed );
	}

	float shared::lagcomp::clock_margin( )
	{
		return g_clock_margin.load( std::memory_order_relaxed );
	}

	shared::lagcomp::clock_stats shared::lagcomp::clock( )
	{
		return { g_clock_mean.load( std::memory_order_relaxed ), g_clock_dev.load( std::memory_order_relaxed ), clock_margin( ) };
	}

	namespace
	{
		// Tick restaurado pelo carimbo do ring, ou nada se nao vale usar. A
		// pose desenhada fica ATRAS do simtime: ~2 ticks com ping 90 (log HvH
		// 10-21: eng=87117+0.30 contra record 87117 -> restore 87115.3; o guarda
		// antigo de -2 recusava e o tiro caia no carimbo do simtime), mais com
		// fakelag (o salto entre snapshots). 8 ticks cobre isso sem aceitar
		// slot de ring de outro frame.
		std::optional<float> ring_restore( const shared::lagcomp::record& rec, int lerp_ticks )
		{
			constexpr auto k_max_behind{ 8.0f };
			if ( !rec.has_render || rec.extrapolated || rec.current_pose )
			{
				return std::nullopt;
			}

			const auto restore = static_cast< float >( rec.render_tick ) + rec.render_frac - static_cast< float >( lerp_ticks + 1 );
			const auto rec_tick = static_cast< float >( rec.tick );
			if ( restore < rec_tick - k_max_behind || restore > rec_tick + 0.5f )
			{
				return std::nullopt;
			}

			return restore;
		}
	} // namespace

	float shared::lagcomp::restore_ticks( const record& rec, int lerp_ticks )
	{
		return ring_restore( rec, lerp_ticks ).value_or( static_cast< float >( rec.tick ) );
	}

	shared::lagcomp::render_stamp shared::lagcomp::render_stamp_for( const record& rec )
	{
		const auto w = window( );
		const auto lerp_ticks = w ? w->lerp_ticks : 1;

		// O record e a pose INTERPOLADA do render, nao a do simtime: com o tick
		// do simtime e fracao 0 o servidor restaurava o record exato enquanto o
		// cliente tinha escaneado ate 1 intervalo de snapshot atras (com fakelag,
		// o salto inteiro) — o "animation" que dominava os misses.
		if ( ring_restore( rec, lerp_ticks ) )
		{
			return { rec.render_tick, rec.render_frac, true };
		}

		return { rec.tick + lerp_ticks + 1, 0.0f, false };
	}

	int shared::lagcomp::server_tick( )
	{
		// Era net_client vfunc 23 +892: constante a sessao inteira (log 10-21:
		// clk=4526860 / 1850 / -499, dev -1) -> calibracao nunca passou da 1a
		// amostra e a folga ficou presa em 2 ticks, matando o record mais novo
		// a partir de ~95 ms de ping. Agora: maior simtime entre os players
		// vivos do ultimo snapshot (gravado no run, stage 6).
		return g_snapshot_tick.load( std::memory_order_relaxed );
	}

	bool shared::lagcomp::server_has_track( std::uintptr_t pawn )
	{
		const auto srv = server_tick( );
		const auto w = window( );
		if ( !pawn || srv <= 0 || !w )
		{
			return true; // sem como saber: assume o caminho normal (records)
		}

		const auto simulation_time = memory::read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) );
		if ( !std::isfinite( simulation_time ) || simulation_time <= 0.0f )
		{
			return true;
		}

		// Track podado: simtime mais velho que sv_maxunlag (+2 ticks de folga
		// para nao trocar de modo exatamente na borda).
		const auto stale_ticks = srv - cstypes::time_to_ticks( simulation_time );
		return stale_ticks <= static_cast< int >( w->max_unlag / cstypes::tick_interval ) + 2;
	}

	std::optional<shared::lagcomp::record> shared::lagcomp::current( std::uintptr_t pawn ) const
	{
		std::shared_lock records_lock( this->m_records_mtx );

		const auto it = this->m_current.find( pawn );
		if ( it == this->m_current.end( ) || !it->second.valid || it->second.bone_count <= 0 )
		{
			return std::nullopt;
		}

		auto out = it->second;
		// Sem track no servidor o render tick nao rebobina nada; carimba o
		// tick mais novo aceito so para o resto do pipeline (window/log).
		if ( const auto w = window( ) )
		{
			out.tick = w->ceil_tick( );
			out.simulation_time = cstypes::ticks_to_time( out.tick );
		}
		out.is_applied = false;
		return out;
	}

	bool shared::lagcomp::record::is_valid( ) const
	{
		if ( !this->valid )
		{
			return false;
		}

		// Pose atual de alvo sem track: o servidor nao rebobina, sempre vale.
		if ( this->current_pose )
		{
			return true;
		}

		const auto w = lagcomp::window( );
		if ( !w )
		{
			return false;
		}

		// Teto: render = restore + L + 1 nao pode passar de `now` (o servidor
		// prende e restauraria o tick anterior). So acontece com ping ~0
		// (servidor local / bots).
		// Piso e teto medidos no tick que o servidor RESTAURA (carimbo do ring),
		// nao no simtime: com ping alto o restore fica ~2 ticks mais velho e o
		// record na borda caia fora da janela do servidor (clamp do render).
		const auto restore = lagcomp::restore_ticks( *this, w->lerp_ticks );
		if ( restore > static_cast< float >( w->ceil_tick( ) ) )
		{
			return false;
		}

		return restore * cstypes::tick_interval >= w->floor( ) - cstypes::tick_interval * 0.01f;
	}

	bool shared::lagcomp::record::matches_bone_buffer( ) const
	{
		if ( !this->pawn || !this->game_scene_node || !this->bone_cache ||
			this->buffer_bone_count <= 0 || this->buffer_bone_count > 4096 ||
			this->bone_count != std::min( this->buffer_bone_count, 128 ) )
			return false;
		const auto node = memory::safe_read<std::uintptr_t>( this->pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !node || *node != this->game_scene_node )
			return false;
		const auto state = *node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
		const auto buffer = memory::safe_read<std::uintptr_t>( state + 0x80 );
		const auto count = memory::safe_read<int>( state + 0x8c );
		return buffer && *buffer == this->bone_cache && count && *count == this->buffer_bone_count;
	}

	void shared::lagcomp::record::apply( )
	{
		if ( !this->valid || this->is_applied || !this->game_scene_node )
		{
			return;
		}

		// Never transplant a historical pose into a replacement model/buffer.
		if ( !this->matches_bone_buffer( ) )
		{
			return;
		}

		const auto size = sizeof( systems::bones::data ) * this->bone_count;
		std::memcpy( this->bones_backup, reinterpret_cast< void* >( this->bone_cache ), size );
		std::memcpy( reinterpret_cast< void* >( this->bone_cache ), this->bones, size );

		this->is_applied = true;
	}

	void shared::lagcomp::record::restore( )
	{
		if ( !this->valid || !this->is_applied || !this->bone_cache )
		{
			return;
		}

		this->is_applied = false;
		// A callback between apply and restore may retire or rebuild the skeleton.
		// The saved destination is no longer ours if its current owner changed.
		if ( !this->matches_bone_buffer( ) )
			return;
		const auto size = sizeof( systems::bones::data ) * this->bone_count;
		std::memcpy( reinterpret_cast< void* >( this->bone_cache ), this->bones_backup, size );
	}

	void shared::lagcomp::run( )
	{
		std::unique_lock records_lock( this->m_records_mtx );

		const auto local = systems::g_local.get( );
		if ( !local.is_alive )
		{
			this->m_records.clear( );
			this->m_predicted.clear( );
			this->m_current.clear( );
			return;
		}

		std::unordered_set<std::uintptr_t> active{};
		auto snapshot_tick{ 0 };

		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller )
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

			// Tick do snapshot = simtime mais novo entre TODOS os players (aliados
			// tambem): quem nao segura pacote tem simtime = tick em que o servidor
			// rodou o comando dele, o que chega neste snapshot.
			snapshot_tick = std::max( snapshot_tick, cstypes::time_to_ticks( memory::read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) ) ) );

			const auto team = memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			if ( !local.is_this_other_team( team ) )
			{
				continue;
			}

			active.insert( pawn );
		}

		// Stage 6 = logo depois do snapshot: amostra do relogio na mesma fase
		// sempre (o tick do snapshot acabou de chegar).
		g_snapshot_tick.store( snapshot_tick, std::memory_order_relaxed );
		if ( const auto w = lagcomp::window( ) )
		{
			lagcomp::sample_clock( w->now_tick );
		}

		std::erase_if( this->m_records, [ & ]( const auto& pair ) { return !active.contains( pair.first ); } );
		std::erase_if( this->m_predicted, [ & ]( const auto& pair ) { return !active.contains( pair.first ); } );
		std::erase_if( this->m_current, [ & ]( const auto& pair ) { return !active.contains( pair.first ); } );

		struct pending_record
		{
			std::uintptr_t pawn{};
			int simulation_tick{};
		};

		std::vector<pending_record> pending;
		pending.reserve( active.size( ) );

		for ( const auto& pawn : active )
		{
			const auto health = memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
			if ( health <= 0 )
			{
				this->m_records.erase( pawn );
				this->m_predicted.erase( pawn );
				this->m_current.erase( pawn );
				continue;
			}

			// Simtime parado alem do sv_maxunlag: o servidor nao tem track e atira
			// na pose atual. Recaptura a pose viva (esqueleto no relogio atual);
			// um record do simtime velho teria o yaw/pose de segundos atras.
			if ( !lagcomp::server_has_track( pawn ) )
			{
				record now_rec{};
				if ( now_rec.setup( pawn, true ) )
				{
					now_rec.current_pose = true;
					this->m_current[ pawn ] = std::move( now_rec );
				}
			}
			else
			{
				this->m_current.erase( pawn );
			}

			auto& records = this->m_records[ pawn ];
			const auto simulation_time = memory::read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) );
			const auto simulation_tick = cstypes::time_to_ticks( simulation_time );

			if ( records.empty( ) || simulation_tick > records.front( ).tick )
			{
				pending.push_back( { pawn, simulation_tick } );
			}

			// Com ping acima do sv_maxunlag NENHUM record fica valido; podar tudo
			// deixava a previsao (extrapolate) sem ponto de partida. Os dois mais
			// novos ficam (origem + direcao), ate envelhecerem 1 s.
			const auto unlag = lagcomp::window( );
			while ( !records.empty( ) && !records.back( ).is_valid( ) &&
				( records.size( ) > 2 || !unlag || unlag->current_time - records.back( ).simulation_time > 1.0f ) )
			{
				records.pop_back( );
			}
		}

		if ( pending.empty( ) )
		{
			return;
		}

		for ( auto& p : pending )
		{
			record rec{};

			if ( rec.setup( p.pawn ) )
			{
				auto& records = this->m_records[ p.pawn ];

				// Teleport break (RE shot_lagcomp_re.md, RecordDataIntoTrack 0x180ED28B0):
				// record que andou > 64 u do anterior apaga o historico do servidor.
				// Fakelag/lag exploit no HvH faz isso o tempo todo; mirar num record
				// mais velho que o salto e restaurar pose que o servidor nao tem mais.
				// 10-29: revertido o porte neverwin de 10-28 (limite escalado pelo
				// gap de ticks + quebra por buffer_bone_count diferente) — a quebra
				// por contagem de ossos zerava a trilha do backtrack chams.
				if ( !records.empty( ) && ( rec.origin - records.front( ).origin ).length_sqr( ) > 64.0f * 64.0f )
				{
					records.clear( );
				}

				// Onshot: tiro dentro de (simtime anterior, simtime] (reverie
				// RecordDataIntoTrack). Sem anterior, so o ultimo tick.
				const auto previous_time = records.empty( ) ? rec.simulation_time - cstypes::tick_interval : records.front( ).simulation_time;
				rec.shooting = rec.shot_time > 0.0f && rec.shot_time > previous_time && rec.shot_time <= rec.simulation_time + 0.001f;

				records.emplace_front( std::move( rec ) );
			}
		}

		for ( auto& [pawn, records] : this->m_records )
		{
			for ( auto& rec : records )
			{
				rec.was_valid = rec.is_valid( );
			}
		}
	}

	shared::lagcomp::record* shared::lagcomp::get_oldest_was_valid( std::uintptr_t pawn )
	{
		std::shared_lock records_lock( this->m_records_mtx );

		auto it = this->m_records.find( pawn );
		if ( it == this->m_records.end( ) || it->second.empty( ) )
		{
			return nullptr;
		}

		for ( auto rit = it->second.rbegin( ); rit != it->second.rend( ); ++rit )
		{
			if ( rit->was_valid )
			{
				return &( *rit );
			}
		}

		return nullptr;
	}

	std::optional<shared::lagcomp::visual_record> shared::lagcomp::get_oldest_was_valid_visual( std::uintptr_t pawn, int max_ticks ) const
	{
		std::shared_lock records_lock( this->m_records_mtx );

		const auto it = this->m_records.find( pawn );
		if ( it == this->m_records.end( ) || it->second.empty( ) )
		{
			return std::nullopt;
		}

		// mais novo primeiro: a janela conta a partir dele (igual select_records)
		const auto newest_tick = it->second.front( ).tick;

		for ( auto rit = it->second.rbegin( ); rit != it->second.rend( ); ++rit )
		{
			if ( !rit->was_valid || newest_tick - rit->tick > max_ticks )
			{
				continue;
			}

			visual_record out{};
			out.origin = rit->origin;
			for ( auto i = 0; i < 27; ++i )
			{
				out.bones[ i ] = rit->bones[ i ];
			}

			return out;
		}

		return std::nullopt;
	}

	std::vector<shared::lagcomp::chams_record> shared::lagcomp::get_chams_records( std::uintptr_t pawn, int count ) const
	{
		std::shared_lock records_lock( this->m_records_mtx );
		std::vector<chams_record> result;
		const auto it = this->m_records.find( pawn );
		if ( it == this->m_records.end( ) )
			return result;

		std::vector<const record*> candidates;
		for ( const auto& rec : it->second )
			if ( rec.was_valid && rec.bone_count > 0 && rec.bone_count <= 128 )
				candidates.push_back( &rec );

		const auto wanted = std::min( static_cast<int>( candidates.size( ) ), std::clamp( count, 1, 16 ) );
		result.reserve( wanted );
		for ( int i = 0; i < wanted; ++i )
		{
			// One pose preserves the old oldest-tick mode; a trail spans the history.
			const auto index = wanted == 1 ? candidates.size( ) - 1
				: static_cast<std::size_t>( i ) * ( candidates.size( ) - 1 ) / ( wanted - 1 );
			const auto& rec = *candidates[ index ];
			auto& out = result.emplace_back( );
			out.origin = rec.origin;
			out.bone_count = rec.bone_count;
			std::copy_n( rec.bones, rec.bone_count, out.bones.begin( ) );
		}
		// Copy the pose under the lock: render-stage consumers must not retain
		// pointers into history that is erased when a pawn dies.
		return result;
	}

	std::vector<shared::lagcomp::record*> shared::lagcomp::get_valid_records( std::uintptr_t pawn )
	{
		std::shared_lock records_lock( this->m_records_mtx );

		std::vector<record*> result;

		auto it = this->m_records.find( pawn );
		if ( it == this->m_records.end( ) )
		{
			return result;
		}

		result.reserve( it->second.size( ) );

		for ( auto& rec : it->second )
		{
			if ( rec.is_valid( ) )
			{
				result.push_back( &rec );
			}
		}

		if ( result.empty( ) )
		{
			return result;
		}

		const auto newest_tick = result.front( )->tick;

		result.erase(
			std::remove_if( result.begin( ), result.end( ), [ newest_tick ]( const record* rec )
				{
					return ( newest_tick - rec->tick ) > k_max_records;
				} ),
			result.end( )
		);

		return result;
	}

	std::array<systems::bones::data, 27> shared::lagcomp::get_skeleton( const record& record ) const
	{
		std::array<systems::bones::data, 27> skeleton;

		if ( record.valid )
		{
			for ( auto i = 0; i < 27; ++i )
			{
				skeleton[ i ] = record.bones[ i ];
			}
		}

		return skeleton;
	}

	void shared::shoot_history::snapshot( std::uintptr_t local_pawn, std::uintptr_t weapon_services )
	{
		this->m_count = 0;

		if ( !weapon_services )
		{
			return;
		}

		{
			const auto net_client = addresses::globals::network_client_service;
			if ( !net_client )
			{
				return;
			}

			const auto tick_state = memory::call_vfunc<std::uintptr_t>( net_client, 23 );
			if ( !tick_state )
			{
				return;
			}

			this->m_server_tick = memory::read<int>( tick_state + 892 );
		}

		{
			const auto idx_raw = memory::read<int>( addresses::globals::frame_input_ring_idx );
			const auto idx = static_cast< unsigned >( idx_raw ) % 10u;
			const auto slot = addresses::globals::frame_input_ring_base + 40ull * idx;

			this->m_client_tick = memory::read<int>( slot + 0x0c );
		}

		const auto tail = memory::read<int>( weapon_services + 872 );
		const auto count = memory::read<int>( weapon_services + 876 );

		if ( count <= 0 || count > 32 || tail < 0 || tail >= 32 )
		{
			return;
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto idx = ( tail + i ) % 32;
			const auto off = weapon_services + 232 + 20ull * idx;

			auto& e = this->m_entries[ i ];
			e.tick = memory::read<int>( off + 0x00 );
			e.fraction = memory::read<float>( off + 0x04 );
			e.position.x = memory::read<float>( off + 0x08 );
			e.position.y = memory::read<float>( off + 0x0C );
			e.position.z = memory::read<float>( off + 0x10 );
		}

		this->m_count = count;
	}

	void shared::update( )
	{
		this->m_ctx = {};

		const auto local = systems::g_local.get( );
		if ( !local.pawn )
		{
			return;
		}

		const auto global_vars = memory::read<std::uintptr_t>( addresses::globals::global_vars );
		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );

		if ( !global_vars || !movement_services )
		{
			return;
		}

		this->m_ctx.current_tick = memory::read<int>( global_vars + 0x44 );
		this->m_ctx.current_time = memory::read<float>( global_vars + 0x30 );
		this->m_ctx.is_scoped = memory::read<bool>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) );
		this->m_ctx.ticks_since_land = this->m_ctx.current_tick - memory::read<int>( movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_ModernJump"_hash ) + SCHEMA( "CCSPlayerModernJump", "m_nLastLandedTick"_hash ) );
		this->m_ctx.weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );

		if ( !this->m_ctx.weapon_services )
		{
			return;
		}

		const auto weapon_handle = memory::read<std::uint32_t>( this->m_ctx.weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
		if ( !weapon_handle )
		{
			return;
		}

		this->m_ctx.weapon = systems::g_entities.lookup( weapon_handle );
		if ( !this->m_ctx.weapon )
		{
			return;
		}

		this->m_ctx.weapon_vdata = memory::read<std::uintptr_t>( this->m_ctx.weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 );
		if ( !this->m_ctx.weapon_vdata )
		{
			return;
		}

		this->m_ctx.range = memory::read<float>( this->m_ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flRange"_hash ) );
		this->m_ctx.weapon_type = memory::read<std::uint32_t>( this->m_ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_WeaponType"_hash ) );
		this->m_ctx.item_def_idx = memory::read<std::uint16_t>( this->m_ctx.weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash ) + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
		this->m_ctx.num_bullets = memory::read<int>( this->m_ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_nNumBullets"_hash ) );
		this->m_ctx.recoil_index = memory::read<float>( this->m_ctx.weapon + SCHEMA( "C_CSWeaponBase", "m_flRecoilIndex"_hash ) );
		this->m_ctx.weapon_max_speed = memory::read<float>( this->m_ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flMaxSpeed"_hash ) );
		this->m_ctx.valid = true;

		this->m_pen.prepare( this->m_ctx.weapon_vdata, this->m_ctx.weapon );
	}

	void shared::invalidate_if_needed( )
	{
		const auto local = systems::g_local.get( );
		if ( !local.is_alive || !local.pawn || !local.controller )
		{
			this->m_ctx = {};
			this->m_last_shoot_tick = 0;
		}
	}

	std::uint32_t shared::get_spread_seed( const math::vector3& angles, int tick ) const
	{
		return memory::call<std::uint32_t>(PATTERN (patterns::get_tick_view_angles), nullptr, &angles, tick );
	}

	math::vector2 shared::calculate_spread( int seed, float accuracy, float spread, float recoil_index, int item_def_idx, int num_bullets ) const
	{
		// 0x180298E90 (server) == 0x180D23960 (client): escreve num_bullets
		// floats em CADA array de saida. Antes o destino era &out.x/&out.y (1
		// float cada): escopeta (9 chumbos) passava por cima da pilha. Aqui
		// arrays proprios.
		constexpr auto k_max_bullets{ 32 };
		float xs[ k_max_bullets ]{};
		float ys[ k_max_bullets ]{};
		const auto bullets = std::clamp( num_bullets, 1, k_max_bullets );

		memory::call<void>(PATTERN (patterns::weapon_calculate_spread), static_cast< std::int16_t >( item_def_idx ), bullets, 0, static_cast< std::uint32_t >( seed + 1 ), accuracy, spread, recoil_index, xs, ys );

		return math::vector2{ xs[ 0 ], ys[ 0 ] };
	}

	int shared::calculate_spread_pellets( int seed, float accuracy, float spread, float recoil_index, int item_def_idx, int num_bullets, math::vector2* out, int max_out ) const
	{
		constexpr auto k_max_bullets{ 32 };
		float xs[ k_max_bullets ]{};
		float ys[ k_max_bullets ]{};
		const auto bullets = std::clamp( num_bullets, 1, k_max_bullets );

		memory::call<void>(PATTERN (patterns::weapon_calculate_spread), static_cast< std::int16_t >( item_def_idx ), bullets, 0, static_cast< std::uint32_t >( seed + 1 ), accuracy, spread, recoil_index, xs, ys );

		const auto count = std::min( bullets, max_out );
		for ( auto i = 0; i < count; ++i )
		{
			out[ i ] = math::vector2{ xs[ i ], ys[ i ] };
		}
		return count;
	}

	math::vector3 shared::get_aim_punch( std::uintptr_t local_pawn ) const
	{
		math::vector3 out{};

		memory::call<void>(PATTERN (patterns::get_aim_punch), memory::read<std::uintptr_t>( local_pawn + SCHEMA( "C_CSPlayerPawn", "m_pAimPunchServices"_hash ) ), &out, 0u );

		return out;
	}

	float shared::calculate_hitchance( const math::vector3& shoot_position, const math::vector3& aim_angle, const systems::hitboxes::entry& hitbox, const systems::bones::data& bone, float inaccuracy, float spread, int samples ) const
	{
		const auto total = spread + inaccuracy;
		if ( total < 0.0001f )
		{
			return 1.0f;
		}

		if ( samples <= 0 )
		{
			return 0.0f;
		}

		const auto capsule_start = bone.rotation.rotate_vector( hitbox.mins ) + bone.position;
		const auto capsule_end = bone.rotation.rotate_vector( hitbox.maxs ) + bone.position;
		const auto is_capsule = hitbox.radius > 0.001f;
		auto inverse_rotation = bone.rotation;
		inverse_rotation.x = -inverse_rotation.x;
		inverse_rotation.y = -inverse_rotation.y;
		inverse_rotation.z = -inverse_rotation.z;
		const auto box_ray_origin = inverse_rotation.rotate_vector( shoot_position - bone.position );

		const auto ray_vs_box = [ & ]( const math::vector3& ray_direction )
		{
			const auto direction = inverse_rotation.rotate_vector( ray_direction );
			auto entry{ 0.0f };
			auto exit{ 1.0f };

			const auto intersect_axis = [ & ]( float origin, float delta, float minimum, float maximum )
			{
				if ( std::fabs( delta ) < 1.0e-8f )
				{
					return origin >= minimum && origin <= maximum;
				}

				auto first = ( minimum - origin ) / delta;
				auto second = ( maximum - origin ) / delta;
				if ( first > second )
				{
					std::swap( first, second );
				}

				entry = std::max( entry, first );
				exit = std::min( exit, second );
				return entry <= exit;
			};

			return intersect_axis( box_ray_origin.x, direction.x, hitbox.mins.x, hitbox.maxs.x ) &&
				intersect_axis( box_ray_origin.y, direction.y, hitbox.mins.y, hitbox.maxs.y ) &&
				intersect_axis( box_ray_origin.z, direction.z, hitbox.mins.z, hitbox.maxs.z );
		};

		math::vector3 forward{}, left{}, up{};
		math::helpers::angle_vectors_left( aim_angle, &forward, &left, &up );

		auto cached_samples{ 0 };
		const auto* table = this->spread_table( inaccuracy, spread, samples, cached_samples );

		auto hits{ 0 };

		for ( auto i = 0; i < samples; ++i )
		{
			const auto calculated_spread = i < cached_samples
				? table[ i ]
				: this->calculate_spread( i, inaccuracy, spread, this->m_ctx.recoil_index, this->m_ctx.item_def_idx, this->m_ctx.num_bullets );
			const auto direction = forward + ( left * calculated_spread.x ) + ( up * calculated_spread.y );
			const auto ray_end = direction.normalized( ) * 8192.0f;

			auto hit{ false };
			if ( is_capsule )
			{
				auto fraction{ 1.0f };
				hit = this->ray_vs_capsule( shoot_position, ray_end, capsule_start, capsule_end, hitbox.radius, fraction );
			}
			else
			{
				hit = ray_vs_box( ray_end );
			}

			if ( hit )
			{
				++hits;
			}
		}

		return static_cast< float >( hits ) / static_cast< float >( samples );
	}

	const math::vector2* shared::spread_table( float inaccuracy, float spread, int samples, int& out_cached ) const
	{
		// Every candidate in a scan uses the same weapon state. The engine spread
		// function is much more expensive than the capsule test, so calculate each
		// deterministic seed once and reuse it for all candidate points.
		struct spread_cache
		{
			float inaccuracy{};
			float spread{};
			float recoil_index{};
			int item_def_idx{};
			int num_bullets{};
			int count{};
			bool initialized{};
			std::array<math::vector2, 256> values{};
		};

		// constinit + tls_var: thread_local quebra em manual map (utilities/tls.hpp).
		static constinit utilities::tls_var< spread_cache > cache_storage{};
		auto& cache = cache_storage.get( );
		if ( !cache.initialized || cache.inaccuracy != inaccuracy || cache.spread != spread ||
			cache.recoil_index != this->m_ctx.recoil_index || cache.item_def_idx != this->m_ctx.item_def_idx ||
			cache.num_bullets != this->m_ctx.num_bullets )
		{
			cache.inaccuracy = inaccuracy;
			cache.spread = spread;
			cache.recoil_index = this->m_ctx.recoil_index;
			cache.item_def_idx = this->m_ctx.item_def_idx;
			cache.num_bullets = this->m_ctx.num_bullets;
			cache.count = 0;
			cache.initialized = true;
		}

		const auto cached_samples = std::clamp( samples, 0, static_cast< int >( cache.values.size( ) ) );
		for ( auto i = cache.count; i < cached_samples; ++i )
		{
			cache.values[ i ] = this->calculate_spread( i, inaccuracy, spread, this->m_ctx.recoil_index, this->m_ctx.item_def_idx, this->m_ctx.num_bullets );
		}
		cache.count = std::max( cache.count, cached_samples );

		out_cached = cached_samples;
		return cache.values.data( );
	}

	float shared::calculate_hitchance_group( const math::vector3& shoot_position, const math::vector3& aim_angle, const lagcomp::record& record, const systems::hitboxes::set& hitboxes, int aimed_hitbox, float inaccuracy, float spread, int samples, float required ) const
	{
		const auto total = spread + inaccuracy;
		if ( total < 0.0001f )
		{
			return 1.0f;
		}

		if ( samples <= 0 || !record.valid )
		{
			return 0.0f;
		}

		// Tronco: outra hitbox do tronco so conta se der dano >= o da mirada
		// (hitbox_accepts). Cabeca e membros exigem a propria hitbox.
		const auto accepts = [ & ]( int index ) { return hitbox_accepts( aimed_hitbox, index ); };

		// O servidor para na PRIMEIRA hitbox do raio: com o alvo de costas e
		// pitch down o pescoco/peito fica na frente da cabeca e a bala que passa
		// pela cabeca registra peito (log 10-22: 178 head->chest, sdev 0.00).
		// Por isso entram todas as hitboxes e so conta se a mais proxima e aceita.
		struct shape
		{
			math::vector3 a{};
			math::vector3 b{};
			math::vector3 mins{};
			math::vector3 maxs{};
			math::vector3 local_origin{};
			math::quaternion inverse{};
			math::vector3 bound_center{};
			float bound_radius_sq{};
			float radius{};
			bool capsule{};
			bool accepted{};
		};

		std::array<shape, 32> shapes{};
		auto shape_count{ 0 };
		auto accepted_count{ 0 };
		const auto bone_limit = std::min( record.bone_count, 128 );

		for ( const auto& hb : hitboxes )
		{
			if ( shape_count >= static_cast< int >( shapes.size( ) ) )
			{
				break;
			}

			if ( hb.bone < 0 || hb.bone >= bone_limit )
			{
				continue;
			}

			const auto& bone = record.bones[ hb.bone ];
			auto& s = shapes[ shape_count++ ];
			s.accepted = accepts( hb.index );
			accepted_count += s.accepted ? 1 : 0;
			s.capsule = hb.radius > 0.001f;
			s.radius = hb.radius;
			s.a = bone.rotation.rotate_vector( hb.mins ) + bone.position;
			s.b = bone.rotation.rotate_vector( hb.maxs ) + bone.position;
			s.mins = hb.mins;
			s.maxs = hb.maxs;
			s.inverse = bone.rotation;
			s.inverse.x = -s.inverse.x;
			s.inverse.y = -s.inverse.y;
			s.inverse.z = -s.inverse.z;
			s.local_origin = s.inverse.rotate_vector( shoot_position - bone.position );
			// Esfera envolvente: corta rapido as hitboxes longe do raio.
			s.bound_center = ( s.a + s.b ) * 0.5f;
			const auto bound = ( s.b - s.a ).length( ) * 0.5f + s.radius + 0.5f;
			s.bound_radius_sq = bound * bound;
		}

		if ( accepted_count == 0 )
		{
			return 0.0f;
		}

		const auto ray_vs_box = [ ]( const shape& s, const math::vector3& ray_direction, float& out_fraction )
			{
				const auto direction = s.inverse.rotate_vector( ray_direction );
				auto entry{ 0.0f };
				auto exit{ 1.0f };

				const auto intersect_axis = [ & ]( float origin, float delta, float minimum, float maximum )
					{
						if ( std::fabs( delta ) < 1.0e-8f )
						{
							return origin >= minimum && origin <= maximum;
						}

						auto first = ( minimum - origin ) / delta;
						auto second = ( maximum - origin ) / delta;
						if ( first > second )
						{
							std::swap( first, second );
						}

						entry = std::max( entry, first );
						exit = std::min( exit, second );
						return entry <= exit;
					};

				const auto hit = intersect_axis( s.local_origin.x, direction.x, s.mins.x, s.maxs.x ) &&
					intersect_axis( s.local_origin.y, direction.y, s.mins.y, s.maxs.y ) &&
					intersect_axis( s.local_origin.z, direction.z, s.mins.z, s.maxs.z );
				out_fraction = entry;
				return hit;
			};

		const auto shape_fraction = [ & ]( const shape& s, const math::vector3& unit_dir, const math::vector3& ray_end, float& out_fraction )
			{
				const auto to_center = s.bound_center - shoot_position;
				const auto along = to_center.dot( unit_dir );
				if ( to_center.length_sqr( ) - along * along > s.bound_radius_sq )
				{
					return false;
				}

				return s.capsule
					? this->ray_vs_capsule( shoot_position, ray_end, s.a, s.b, s.radius, out_fraction )
					: ray_vs_box( s, ray_end, out_fraction );
			};

		math::vector3 forward{}, left{}, up{};
		math::helpers::angle_vectors_left( aim_angle, &forward, &left, &up );

		auto cached_samples{ 0 };
		const auto* table = this->spread_table( inaccuracy, spread, samples, cached_samples );

		auto hits{ 0 };

		for ( auto i = 0; i < samples; ++i )
		{
			const auto calculated_spread = i < cached_samples
				? table[ i ]
				: this->calculate_spread( i, inaccuracy, spread, this->m_ctx.recoil_index, this->m_ctx.item_def_idx, this->m_ctx.num_bullets );
			const auto direction = forward + ( left * calculated_spread.x ) + ( up * calculated_spread.y );
			const auto unit_dir = direction.normalized( );
			const auto ray_end = unit_dir * 8192.0f;

			// 1o as aceitas (a maioria das amostras que erra para aqui), depois
			// as outras so precisam provar que entram ANTES.
			auto best_accepted{ 2.0f };
			for ( auto s = 0; s < shape_count; ++s )
			{
				auto fraction{ 1.0f };
				if ( shapes[ s ].accepted && shape_fraction( shapes[ s ], unit_dir, ray_end, fraction ) && fraction < best_accepted )
				{
					best_accepted = fraction;
				}
			}

			if ( best_accepted <= 1.0f )
			{
				auto blocked{ false };
				for ( auto s = 0; s < shape_count && !blocked; ++s )
				{
					auto fraction{ 1.0f };
					blocked = !shapes[ s ].accepted && shape_fraction( shapes[ s ], unit_dir, ray_end, fraction ) && fraction < best_accepted;
				}

				if ( !blocked )
				{
					++hits;
				}
			}

			// Saida antecipada (reverie): nem acertando todas as que faltam
			// chega no pedido -> devolve o teto. Quem passa continua exato
			// (o select_best pontua com o valor).
			if ( required > 0.0f )
			{
				const auto ceiling = hits + ( samples - i - 1 );
				if ( static_cast< float >( ceiling ) < required * static_cast< float >( samples ) )
				{
					return static_cast< float >( ceiling ) / static_cast< float >( samples );
				}
			}
		}

		return static_cast< float >( hits ) / static_cast< float >( samples );
	}

	bool shared::hitbox_accepts( int aimed, int index )
	{
		// Tronco = pescoco, pelvis, estomago e peito (hitboxes 1..6), mas stomach
		// leva x1.25 e chest/neck x1.0: escorregar do stomach para o peito perde
		// 20% do dano (log 10-22 22:19, 54 -> 43). Cabeca e membros exigem a
		// propria hitbox.
		if ( index < 0 )
		{
			return false;
		}

		if ( index == aimed )
		{
			return true;
		}

		const auto is_torso = [ ]( int i ) { return i >= 1 && i <= 6; };
		if ( !is_torso( aimed ) || !is_torso( index ) )
		{
			return false;
		}

		const auto scale = [ ]( int hitbox ) { return systems::g_hitboxes.hitgroup_from_hitbox( hitbox ) == 3 ? 1.25f : 1.0f; };
		return scale( index ) >= scale( aimed );
	}

	math::vector3 shared::get_shoot_position( ) const
	{
		math::vector3 out{};
		memory::call_vfunc<void>( this->m_ctx.weapon_services, 29, reinterpret_cast< std::uintptr_t >( &out ) );
		return out;
	}

	math::vector3 shared::get_interpolated_shoot_position( std::uintptr_t local_pawn, bool newest ) const
	{
		const auto ws = this->m_ctx.weapon_services;
		const auto head = memory::read<int>( ws + 872 );
		const auto count = memory::read<int>( ws + 876 );

		if ( count < 1 )
		{
			return this->get_shoot_position( );
		}

		if ( newest )
		{
			const auto newest_idx = ( head + count - 1 ) % 32;
			const auto newest_off = ws + 232 + 20ull * newest_idx;
			return memory::read<math::vector3>( newest_off + 8 );
		}

		if ( count < 2 )
		{
			return this->get_shoot_position( );
		}

		const auto interp = memory::call<float>(PATTERN (patterns::get_interp_amount), local_pawn );
		const auto newest_idx = ( head + count - 1 ) % 32;
		const auto newest_off = ws + 232 + 20ull * newest_idx;
		const auto newest_tick = memory::read<int>( newest_off );
		const auto newest_frac = memory::read<float>( newest_off + 4 );

		const auto target = cstypes::tick_fraction{ newest_tick, newest_frac }.subtract_value( interp * 64.0f );

		for ( auto i = 0; i < count - 1; ++i )
		{
			const auto idx_a = ( head + static_cast< std::size_t >( i ) ) % 32;
			const auto idx_b = ( head + static_cast< std::size_t >( i ) + 1 ) % 32;

			const auto a_off = ws + 232 + 20ull * idx_a;
			const auto b_off = ws + 232 + 20ull * idx_b;

			const auto a_tick = memory::read<int>( a_off );
			const auto a_frac = memory::read<float>( a_off + 4 );
			const auto b_tick = memory::read<int>( b_off );
			const auto b_frac = memory::read<float>( b_off + 4 );

			const auto a_before = a_tick < target.tick || ( a_tick == target.tick && a_frac <= target.frac );
			if ( !a_before )
			{
				break;
			}

			const auto b_after = b_tick > target.tick || ( b_tick == target.tick && b_frac >= target.frac );
			if ( !b_after )
			{
				continue;
			}

			const auto a_pos = memory::read<math::vector3>( a_off + 8 );
			const auto b_pos = memory::read<math::vector3>( b_off + 8 );

			const auto span = cstypes::tick_fraction{ b_tick, b_frac }.subtract( { a_tick, a_frac } );
			const auto partial = target.subtract( { a_tick, a_frac } );

			const auto total_f = static_cast< float >( span.tick ) + span.frac;
			const auto partial_f = static_cast< float >( partial.tick ) + partial.frac;

			const auto t = total_f > 0.0f ? partial_f / total_f : 0.0f;

			return a_pos + ( b_pos - a_pos ) * t;
		}

		return this->get_shoot_position( );
	}

	float shared::get_spread( ) const
	{
		// PATTERN caches internally; a local static here would be an unguarded
		// magic static on top of it (see utilities/lazy.hpp).
		const auto get_spread = PATTERN( patterns::get_spread );
		return memory::call<float>( get_spread, this->m_ctx.weapon );
	}

	float shared::get_inaccuracy( bool update_accuracy_penalty ) const
	{
		const auto accuracy_state_begin = SCHEMA( "C_CSWeaponBase", "m_flTurningInaccuracyDelta"_hash );
		const auto accuracy_state_end = SCHEMA( "C_CSWeaponBase", "m_flRecoilIndex"_hash );
		if ( !this->m_ctx.weapon || accuracy_state_begin <= 0 || accuracy_state_end < accuracy_state_begin )
		{
			return 0.0f;
		}

		const auto accuracy_state_size = static_cast< std::size_t >( accuracy_state_end - accuracy_state_begin ) + sizeof( float );
		if ( accuracy_state_size > 0x100 )
		{
			return 0.0f;
		}

		std::vector<std::uint8_t> backup( accuracy_state_size );
		std::memcpy( backup.data( ), reinterpret_cast< const void* >( this->m_ctx.weapon + accuracy_state_begin ), accuracy_state_size );

		if ( update_accuracy_penalty )
		{
			memory::call<void>(PATTERN (patterns::weapon_update_accuracy), this->m_ctx.weapon );
		}

		const auto get_inaccuracy = PATTERN( patterns::get_inaccuracy );
		const auto inaccuracy = memory::call<float>(
			get_inaccuracy, this->m_ctx.weapon,
			static_cast<float*>( nullptr ), static_cast<float*>( nullptr ) );

		std::memcpy( reinterpret_cast< void* >( this->m_ctx.weapon + accuracy_state_begin ), backup.data( ), accuracy_state_size );

		return inaccuracy;
	}

	float shared::get_inaccuracy_at_velocity( std::uintptr_t local_pawn, const math::vector3& velocity ) const
	{
		const auto accuracy_state_begin = SCHEMA( "C_CSWeaponBase", "m_flTurningInaccuracyDelta"_hash );
		const auto accuracy_state_end = SCHEMA( "C_CSWeaponBase", "m_flRecoilIndex"_hash );
		if ( !this->m_ctx.weapon || !local_pawn || accuracy_state_begin <= 0 || accuracy_state_end < accuracy_state_begin )
		{
			return 0.0f;
		}

		const auto accuracy_state_size = static_cast< std::size_t >( accuracy_state_end - accuracy_state_begin ) + sizeof( float );
		if ( accuracy_state_size > 0x100 )
		{
			return 0.0f;
		}

		std::vector<std::uint8_t> backup( accuracy_state_size );
		std::memcpy( backup.data( ), reinterpret_cast< const void* >( this->m_ctx.weapon + accuracy_state_begin ), accuracy_state_size );

		const auto old_velocity = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
		const auto old_eflags = memory::read<std::uint32_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_iEFlags"_hash ) );

		memory::write( local_pawn + SCHEMA( "C_BaseEntity", "m_iEFlags"_hash ), old_eflags & ~0x1000u );
		memory::write( local_pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ), velocity );

		memory::call<void>(PATTERN (patterns::weapon_update_accuracy), this->m_ctx.weapon );

		const auto get_inaccuracy = PATTERN( patterns::get_inaccuracy );
		const auto inaccuracy = memory::call<float>(
			get_inaccuracy, this->m_ctx.weapon,
			static_cast<float*>( nullptr ), static_cast<float*>( nullptr ) );

		memory::write( local_pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ), old_velocity );
		memory::write( local_pawn + SCHEMA( "C_BaseEntity", "m_iEFlags"_hash ), old_eflags );

		std::memcpy( reinterpret_cast< void* >( this->m_ctx.weapon + accuracy_state_begin ), backup.data( ), accuracy_state_size );

		return inaccuracy;
	}

	float shared::get_inaccuracy_at_state( std::uintptr_t local_pawn, const math::vector3& velocity, bool on_ground ) const
	{
		const auto ground_offset = SCHEMA( "C_BaseEntity", "m_hGroundEntity"_hash );
		if ( on_ground || !local_pawn || ground_offset <= 0 )
		{
			return this->get_inaccuracy_at_velocity( local_pawn, velocity );
		}

		// GetInaccuracy (client 0x18080C9B0) decide "no chao" pelo
		// m_hGroundEntity (pawn vfunc +0x5C8 -> 0x180BA9200 le +0x530) e o termo
		// de ar sai do |vz|. Solta o chao so durante a chamada.
		const auto old_ground = memory::read<std::uint32_t>( local_pawn + ground_offset );
		memory::write<std::uint32_t>( local_pawn + ground_offset, 0xFFFFFFFFu );
		const auto inaccuracy = this->get_inaccuracy_at_velocity( local_pawn, velocity );
		memory::write<std::uint32_t>( local_pawn + ground_offset, old_ground );
		return inaccuracy;
	}

	shared::shot_inaccuracy shared::predict_shot_inaccuracy( systems::input::usercmd* cmd, std::uintptr_t local_pawn ) const
	{
		shot_inaccuracy out{};
		out.pre = this->get_inaccuracy( true );
		out.value = out.pre;
		out.post = out.pre;

		if ( !cmd || !local_pawn || !this->m_ctx.weapon )
		{
			return out;
		}

		const auto& prestate = systems::g_prediction.pre( );
		const auto on_ground = ( prestate.flags & cstypes::entity_flags::on_ground ) != 0;
		const auto ducking = ( prestate.flags & cstypes::entity_flags::ducking ) != 0;
		auto velocity = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
		if ( !std::isfinite( velocity.x ) || !std::isfinite( velocity.y ) || !std::isfinite( velocity.z ) )
		{
			velocity = prestate.velocity;
		}

		// Pulo deste comando: no chao + jump apertado agora (ou segurado com o
		// bhop ligado, que re-aperta a cada pouso). O servidor roda o pulo no
		// DoMovement e SO DEPOIS atira (PostThink): a bala sai com a
		// inaccuracy do pulo (vz = sv_jump_impulse), nao com a de parado.
		const auto jump_held = ( cmd->buttons.value & cstypes::command_buttons::in_jump ) != 0;
		const auto jump_pressed = ( cmd->buttons.value_changed & cstypes::command_buttons::in_jump ) != 0;
		out.jump = on_ground && jump_held && ( jump_pressed || settings::g_movement.bhop.value );

		auto post_velocity = velocity;
		auto post_ground = on_ground;
		const auto max_speed = std::fmaxf( this->m_ctx.weapon_max_speed, 1.0f );

		if ( out.jump )
		{
			const auto impulse = CONVAR( "sv_jump_impulse" );
			post_velocity.z = impulse ? impulse->get<float>( ) : 301.993377f;
			post_ground = false;
		}
		else if ( on_ground )
		{
			// Um tick de chao: atrito + aceleracao para o wishdir do comando
			// (forward/left no yaw do pb, que ainda e o do produtor: o AA roda
			// por ultimo). Com quantize=1 o engine arredonda para +-1.
			post_velocity.z = 0.0f;
			const auto sv_friction = CONVAR( "sv_friction" )->get<float>( );
			const auto sv_stopspeed = CONVAR( "sv_stopspeed" )->get<float>( );
			const auto sv_accelerate = CONVAR( "sv_accelerate" )->get<float>( );
			const auto surface_friction = prestate.surface_friction > 0.0f ? prestate.surface_friction : 1.0f;

			const auto speed = post_velocity.length_2d( );
			if ( speed > 0.1f )
			{
				const auto control = std::fmaxf( speed, sv_stopspeed );
				const auto new_speed = std::fmaxf( speed - sv_friction * surface_friction * control * cstypes::tick_interval, 0.0f );
				post_velocity.x *= new_speed / speed;
				post_velocity.y *= new_speed / speed;
			}

			const auto base = cmd->csgo_user_cmd.base( );
			const auto fmove = base ? std::clamp( base->forwardmove( ), -1.0f, 1.0f ) : 0.0f;
			const auto lmove = base ? std::clamp( base->leftmove( ), -1.0f, 1.0f ) : 0.0f;
			auto move_yaw = 0.0f;
			if ( base && base->viewangles( ) )
			{
				move_yaw = base->viewangles( )->y( );
			}

			if ( std::fabsf( fmove ) > 0.01f || std::fabsf( lmove ) > 0.01f )
			{
				const auto yaw = math::helpers::deg_to_rad( move_yaw );
				const auto fwd = math::vector3{ std::cosf( yaw ), std::sinf( yaw ), 0.0f };
				const auto lft = math::vector3{ -std::sinf( yaw ), std::cosf( yaw ), 0.0f };
				auto wish = fwd * std::roundf( fmove ) + lft * std::roundf( lmove );
				const auto wish_len = wish.length_2d( );
				if ( wish_len > 0.001f )
				{
					wish = wish * ( 1.0f / wish_len );
					auto wish_speed = max_speed;
					if ( this->m_ctx.is_scoped )
					{
						wish_speed = std::fminf( wish_speed, 250.0f * std::fminf( 1.0f, max_speed / 250.0f ) * 0.52f );
					}
					if ( ducking )
					{
						wish_speed *= 0.34f;
					}

					const auto current = post_velocity.x * wish.x + post_velocity.y * wish.y;
					const auto add = wish_speed - current;
					if ( add > 0.0f )
					{
						const auto accel = std::fminf( sv_accelerate * cstypes::tick_interval * wish_speed * surface_friction, add );
						post_velocity.x += wish.x * accel;
						post_velocity.y += wish.y * accel;
					}
				}
			}
		}
		else
		{
			const auto gravity = CONVAR( "sv_gravity" );
			const auto g = gravity ? gravity->get<float>( ) : 800.0f;
			post_velocity.z -= g * cstypes::tick_interval;

			// Pouso: o DoMovement deste comando acha chao -> o servidor atira
			// (PostThink) ja no chao, com a inaccuracy de chao. Antes o ar era
			// sempre "continua no ar" e o tiro do tick do pouso saia com a
			// inaccuracy errada (log local 10-21: sdev 5-30 graus, so no ar).
			// Pouso no PROXIMO tick tambem conta como instavel: a borda do probe
			// (2 u) erra por 1 tick.
			if ( const auto probe = movement::detail::make_contact_probe( local_pawn ) )
			{
				if ( probe->landing( prestate ) )
				{
					post_ground = true;
					post_velocity.z = 0.0f;
					out.unstable = true;
				}
				else
				{
					auto next = prestate;
					next.networked_origin = next.networked_origin + next.networked_velocity * cstypes::tick_interval;
					next.networked_velocity.z -= g * cstypes::tick_interval;
					out.unstable = probe->landing( next );
				}
			}
			else
			{
				// Sem probe nao da para saber: no ar caindo = instavel.
				out.unstable = velocity.z <= 0.0f;
			}
		}

		out.on_ground_post = post_ground;
		out.post = this->get_inaccuracy_at_state( local_pawn, post_velocity, post_ground );
		if ( !std::isfinite( out.post ) || out.post < 0.0f )
		{
			out.post = out.pre;
		}

		out.value = std::fmaxf( out.pre, out.post );

		// Reproduzivel bit a bit so com o termo de movimento zerado (devagar,
		// no chao, sem pulo) e a penalidade parada. Obs (RE 10-09): o decaimento
		// da penalidade e 1/64 fixo por comando no cliente (0x1808283F0) E no
		// servidor (0x180A1FDD0), entao penalidade decaindo tambem bate; o
		// criterio "parada" e so conservador.
		const auto settled = this->get_inaccuracy( false );
		const auto slow = velocity.length_2d( ) < max_speed * 0.30f && post_velocity.length_2d( ) < max_speed * 0.30f;
		// sv_turning_inaccuracy_enabled / sv_strafing_inaccuracy_enabled (client
		// 0x1808295A0 / 0x18080DCD0, padrao 0): ligados, a inaccuracy depende da
		// virada do olho entre ticks (o AA mexe nisso) — nada de exato.
		const auto turning = CONVAR( "sv_turning_inaccuracy_enabled" );
		const auto strafing = CONVAR( "sv_strafing_inaccuracy_enabled" );
		const auto view_terms = ( turning && turning->get<bool>( ) ) || ( strafing && strafing->get<bool>( ) );
		out.deterministic = on_ground && post_ground && !out.jump && slow && !view_terms
			&& std::fabsf( out.pre - out.post ) < 1.0e-5f
			&& std::fabsf( out.pre - settled ) < 1.0e-5f;
		return out;
	}

	bool shared::can_shoot( systems::input::usercmd* cmd, std::uintptr_t local_controller, bool check_next_attack ) const
	{
		if ( this->m_ctx.weapon_type != cstypes::weapon_type::knife )
		{
			if ( memory::read<bool>( this->m_ctx.weapon + SCHEMA( "C_CSWeaponBase", "m_bInReload"_hash ) ) )
			{
				return false;
			}

			if ( memory::read<int>( this->m_ctx.weapon + SCHEMA( "C_BasePlayerWeapon", "m_iClip1"_hash ) ) <= 0 )
			{
				return false;
			}
		}

		if ( !check_next_attack )
		{
			return true;
		}

		const auto tick_base = memory::read<int>( local_controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );
		const auto base_cmd = cmd->csgo_user_cmd.base( );
		const auto client_tick = base_cmd ? base_cmd->client_tick( ) : tick_base;
		const auto next_primary = memory::read<int>( this->m_ctx.weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"_hash ) );

		// Relogio do comando (neverwin: tick de execucao + fracao do proximo
		// ataque). O client_tick anda atras do tick em que este comando roda
		// (nota legit 10-09) e perdia o 1o tick depois do ciclo (AWP/scout/
		// deagle). m_nTickBase e 1 tick conservador (o comando roda em tb+1);
		// no tick exato so com fracao 0, senao a bala sairia antes do ratio.
		const auto ratio_offset = SCHEMA( "C_BasePlayerWeapon", "m_flNextPrimaryAttackTickRatio"_hash );
		const auto ratio = ratio_offset > 0 ? memory::read<float>( this->m_ctx.weapon + ratio_offset ) : 1.0f;
		const auto ready_at = [ & ]( int next_tick, float next_ratio )
			{
				return client_tick >= next_tick || tick_base > next_tick || ( tick_base == next_tick && !( next_ratio > 0.0f ) );
			};

		if ( this->m_ctx.weapon_type == cstypes::weapon_type::knife )
		{
			const auto next_secondary = memory::read<int>( this->m_ctx.weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextSecondaryAttackTick"_hash ) );
			return tick_base >= this->m_last_shoot_tick + 2 && ( ready_at( next_primary, ratio ) || client_tick >= next_secondary || tick_base > next_secondary );
		}

		return tick_base >= this->m_last_shoot_tick + 2 && ready_at( next_primary, ratio );
	}

	bool shared::is_max_accuracy( float inaccuracy ) const
	{
		const auto& prestate = systems::g_prediction.pre( );
		const auto on_ground = ( prestate.flags & 1 ) != 0;
		const auto is_ducking = ( prestate.flags & cstypes::entity_flags::ducking ) != 0;
		const auto speed = prestate.networked_velocity.length_2d( );

		if ( on_ground )
		{
			if ( this->m_ctx.weapon_type == cstypes::weapon_type::sniper && !this->m_ctx.is_scoped )
			{
				return false;
			}

			// Porte neverwin: precisao maxima = inaccuracy atual ja decaiu ate a
			// de parado/agachado do modo de tiro (CFiringModeFloat [0]/[1]). So
			// velocidade deixava o force shot sair com a penalidade do spray.
			const auto stand_offset = SCHEMA( "CCSWeaponBaseVData", "m_flInaccuracyStand"_hash );
			const auto crouch_offset = SCHEMA( "CCSWeaponBaseVData", "m_flInaccuracyCrouch"_hash );
			const auto mode_offset = SCHEMA( "C_CSWeaponBase", "m_weaponMode"_hash );
			if ( this->m_ctx.weapon && this->m_ctx.weapon_vdata && stand_offset > 0 && crouch_offset > 0 && std::isfinite( inaccuracy ) )
			{
				const auto mode = mode_offset > 0 && memory::read<int>( this->m_ctx.weapon + mode_offset ) == 1 ? 1 : 0;
				const auto base = memory::read<float>( this->m_ctx.weapon_vdata + ( is_ducking ? crouch_offset : stand_offset ) + mode * sizeof( float ) );
				if ( std::isfinite( base ) && base >= 0.0f )
				{
					return inaccuracy <= base * 1.03f + 0.0005f;
				}
			}

			if ( this->m_ctx.weapon_type == cstypes::weapon_type::sniper )
			{
				if ( is_ducking )
				{
					const auto rounded = std::floorf( inaccuracy * 300.0f ) / 300.0f;
					return rounded < inaccuracy;
				}

				if ( speed <= 0.1f )
				{
					const auto rounded = std::floorf( inaccuracy * 170.0f ) / 170.0f;
					return rounded < inaccuracy;
				}

				return false;
			}

			return speed <= this->m_ctx.weapon_max_speed * 0.34f;
		}

		const auto inaccuracy_jump_apex = memory::read<float>( this->m_ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flInaccuracyJumpApex"_hash ) );
		const auto accuracy_penalty = memory::read<float>( this->m_ctx.weapon + SCHEMA( "C_CSWeaponBase", "m_fAccuracyPenalty"_hash ) );
		const auto min_air_inaccuracy = accuracy_penalty + inaccuracy_jump_apex;

		constexpr auto tolerance{ 0.001f };
		return inaccuracy <= min_air_inaccuracy + tolerance;
	}

	bool shared::ray_vs_capsule( const math::vector3& ray_origin, const math::vector3& ray_dir, const math::vector3& capsule_a, const math::vector3& capsule_b, float radius, float& out_fraction ) const
	{
		const auto ab = capsule_b - capsule_a;
		const auto ab_sq = ab.dot( ab );
		const auto oc = ray_origin - capsule_a;
		const auto dir_sq = ray_dir.dot( ray_dir );

		if ( dir_sq < 1e-8f )
		{
			return false;
		}

		auto best_t{ 1.0f };
		auto hit{ false };

		if ( ab_sq > 1e-8f )
		{
			const float m = ab.dot( ray_dir ) / ab_sq;
			const float n = ab.dot( oc ) / ab_sq;

			const auto d_perp = ray_dir - ab * m;
			const auto oc_perp = oc - ab * n;

			const auto a = d_perp.dot( d_perp );
			const auto half_b = d_perp.dot( oc_perp );
			const auto c = oc_perp.dot( oc_perp ) - radius * radius;

			if ( a > 1e-8f )
			{
				const auto disc = half_b * half_b - a * c;
				if ( disc >= 0.0f )
				{
					const auto sqrt_disc = std::sqrt( disc );

					for ( int r = 0; r < 2; r++ )
					{
						const auto t = ( -half_b + ( r == 0 ? -sqrt_disc : sqrt_disc ) ) / a;
						if ( t < 0.0f || t >= best_t )
						{
							continue;
						}

						const auto s = m * t + n;
						if ( s >= 0.0f && s <= 1.0f )
						{
							best_t = t;
							hit = true;
							break;
						}
					}
				}
			}
		}

		const math::vector3 caps[ ]{ capsule_a, capsule_b };

		for ( int i = 0; i < 2; i++ )
		{
			const auto co = ray_origin - caps[ i ];
			const auto half_b = co.dot( ray_dir );
			const auto c = co.dot( co ) - radius * radius;
			const auto disc = half_b * half_b - dir_sq * c;

			if ( disc < 0.0f )
			{
				continue;
			}

			const auto sqrt_disc = std::sqrt( disc );

			for ( int r = 0; r < 2; r++ )
			{
				const auto t = ( -half_b + ( r == 0 ? -sqrt_disc : sqrt_disc ) ) / dir_sq;
				if ( t < 0.0f || t >= best_t )
				{
					continue;
				}

				if ( ab_sq > 1e-8f )
				{
					const auto hit_point = ray_origin + ray_dir * t - caps[ i ];
					const auto sign = i == 0 ? -1.0f : 1.0f;

					if ( sign * ab.dot( hit_point ) < 0.0f )
					{
						continue;
					}
				}

				best_t = t;
				hit = true;
				break;
			}
		}

		if ( hit )
		{
			out_fraction = best_t;
		}

		return hit;
	}

} // namespace features::combat
