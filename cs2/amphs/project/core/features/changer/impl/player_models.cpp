#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/features/changer/player_model.hpp>
#include <core/features/changer/synchronization.hpp>
#include <protection/game_addresses.hpp>

#include <unordered_set>

namespace features::changer {

	namespace detail {

		static std::string model_name( std::uintptr_t pawn )
		{
			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return {};
			const auto name = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash )
				+ SCHEMA( "CModelState", "m_ModelName"_hash ) ).value_or( 0 );
            char buffer[512]{};
            return name && memory::safe_string(reinterpret_cast<const char*>(name),buffer,sizeof(buffer)) ? std::string{buffer} : std::string{};
		}

		// Mesma receita do agents.cpp: sem precache o .vmdl solto vira o "ERROR"
		// gigante (SetModel so acha o que ja esta no cache de resources).
		static bool precache_model( const std::string& rel )
		{
			const auto init_path_buffer = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_resource = PATTERN( patterns::resource_system_precache );

			if ( !init_path_buffer || !precache_resource || !addresses::globals::resource_system )
			{
				return false;
			}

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

			memory::call<void>( init_path_buffer, &buffer, rel.c_str( ) );
			buffer.m_unknown4 = 'ldmv';
			memory::call<void>( precache_resource, addresses::globals::resource_system, &buffer, "" );
			return true;
		}

	} // namespace detail

	void player_models::on_frame_stage_notify( )
	{
		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) || systems::g_local.is_in_cinematic( ) )
		{
			return;
		}

		auto& p = settings::g_esp.m_player;

		const auto pick = [ & ]( bool is_enemy ) -> const std::string&
		{
			static const std::string k_empty{};
			const auto& cfg = is_enemy ? p.m_enemy_model : p.m_team_model;

			if ( !cfg.enabled.value || cfg.path.value.empty( ) || player_model::is_blacklisted( cfg.path.value ) )
			{
				return k_empty;
			}

			return cfg.path.value;
		};

		// Passou 5s desde o apply sem o CS2 morrer -> aquele modelo e confiavel
		if ( this->m_pending_confirm && ( GetTickCount64( ) - this->m_apply_tick ) > 5000 )
		{
			this->m_pending_confirm = false;
			player_model::confirm_apply_ok( );
		}

		std::unordered_set<std::uint32_t> seen{};

		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			const auto controller = player.ptr;
			if ( !controller || controller == local.controller )
			{
				continue;
			}

			if ( !memory::safe_read<bool>( controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
			{
				continue;
			}

			const auto pawn_handle = memory::safe_read<std::uint32_t>( controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
			if ( !pawn_handle || pawn_handle == 0xffffffff )
			{
				continue;
			}

			const auto pawn = systems::g_entities.lookup( pawn_handle );
			// observer_pawn fora: trocar o modelo de quem estamos espectando em
			// primeira pessoa mexe no dono do viewmodel
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}
			// Keep the baseline while dead or spectated; the same pawn can return.
			seen.insert( pawn_handle );
			if ( pawn == local.observer_pawn ) continue;

			if ( memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 ) <= 0 )
			{
				continue;
			}

			const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( team != 2 && team != 3 )
			{
				continue;
			}

			// Own the path for the duration of the engine calls below.
			auto desired = pick( local.is_this_other_team( team ) );
            bool native_agent=false;
            if(desired.empty()) {
                const auto sid=memory::safe_read<std::uint64_t>(controller+SCHEMA("CBasePlayerController","m_steamID"_hash)).value_or(0);
                desired=synchronization::agent_model(sid,team);
                native_agent=!desired.empty();
            }
			const auto current = detail::model_name( pawn );
			if ( current.empty( ) ) continue;

			auto it = this->m_states.find( pawn_handle );
			if ( it != this->m_states.end( ) && it->second.pawn != pawn )
			{
				// handle reciclado pra outro pawn: o estado antigo nao vale mais
				this->m_states.erase( it );
				it = this->m_states.end( );
			}

			// A server model update supersedes our baseline; A -> B alone must
			// never save A as the original. post_apply also owns an error fallback.
			if ( it != this->m_states.end( ) && current != it->second.applied
				&& current != it->second.post_apply )
			{
				this->m_states.erase( it );
				it = this->m_states.end( );
			}

			const auto restoring = desired.empty( );
			if ( restoring && it == this->m_states.end( ) ) continue;
			const auto target = restoring ? it->second.original : desired;
			if ( current == target )
			{
				if ( restoring ) this->m_states.erase( it );
				continue;
			}

			const auto now = GetTickCount64( );
			// Retry a failed load at most once per second. A new selection or OFF
			// bypasses this delay, and failure never discards the original model.
			if ( it != this->m_states.end( ) && it->second.applied == target
				&& now < it->second.retry_tick )
			{
				continue;
			}
			if ( !target.ends_with( ".vmdl" ) ) continue;
			const auto set_model = PATTERN( patterns::set_player_model );
			if ( !set_model ) continue;

			// FATAL ERROR "render with error material" e certo quando TODOS os .vmat
			// referenciados faltam no disco — nesse caso nem tenta, e poe em quarentena
			// (o pick() corta esse path ja no proximo frame).
			auto missing{ 0 };
			auto total{ 0 };

			if ( !restoring && !native_agent && player_model::validate( target, missing, total ) && total > 0 && missing == total )
			{
				player_model::add_to_blacklist( desired );
				continue;
			}

			// persistido ANTES do apply: se o CS2 morrer agora, a proxima injecao
			// encontra esse arquivo e manda o modelo pra quarentena permanente
			if ( !restoring && !native_agent )
			{
				player_model::mark_applying( target );
				this->m_apply_tick = now;
				this->m_pending_confirm = true;
			}

			// Resolve the resource for restores too, before invoking native SetModel.
			if ( !detail::precache_model( target ) ) continue;
			if ( systems::g_entities.lookup( pawn_handle ) != pawn
				|| detail::model_name( pawn ) != current ) continue;

			auto& st = this->m_states[ pawn_handle ];
			if ( st.pawn != pawn || st.original.empty( ) )
			{
				st.pawn = pawn;
				st.original = current;
			}

			memory::call<void>( set_model, pawn, target.c_str( ) );
			st.applied = target;
			st.retry_tick = now + 1000;
			// SetModel may replace the scene node. Never reuse its old model_state.
			st.post_apply = detail::model_name( pawn );
			if ( st.post_apply.empty( ) ) st.post_apply = current;
			if ( st.post_apply == target )
			{
				agents::cycle_weapon_owners( pawn );
				logging::console::print( xs( "[player-model] live {} completed; handle={}" ), restoring ? "restore" : "apply", pawn_handle );
				if ( restoring ) this->m_states.erase( pawn_handle );
			}
		}

		// pawns que sumiram/morreram: dropa o estado (no respawn o server
		// renetworka o modelo default e o loop reaplica do zero)
		std::erase_if( this->m_states, [ & ]( const auto& kv ) { return !seen.contains( kv.first ); } );
	}

	void player_models::on_level_shutdown( )
	{
		this->m_states.clear( );
	}

	// Roda TODO FSN (stage 7), sem gate de local/partida: o objetivo e carregar
	// os custom models configurados ainda no menu principal, logo apos injetar.
	// Um modelo por frame — o custo de cada precache fica diluido no menu, onde
	// um hitch nao incomoda, em vez de estourar de uma vez dentro da partida.
	void player_models::on_precache_tick( )
	{
		if ( this->m_precache_done )
		{
			// mesmo confirm de 5s do apply: CS2 vivo -> os modelos precacheados
			// sao confiaveis e saem da quarentena pendente
			if ( this->m_precache_confirm_tick && ( GetTickCount64( ) - this->m_precache_confirm_tick ) > 5000 )
			{
				this->m_precache_confirm_tick = 0;
				player_model::confirm_apply_ok( );
			}
			return;
		}

		const auto now = GetTickCount64( );
		if ( !this->m_first_tick )
		{
			this->m_first_tick = now;
			return;
		}

		// engine ainda subindo; e espera o warm de disco do preload terminar
		// (ate 10s) pro precache do engine ler RAM em vez de disco
		if ( now - this->m_first_tick < 2000 )
		{
			return;
		}

		if ( !player_model::g_warm_done.load( std::memory_order_acquire )
			&& ( now - this->m_first_tick ) < 10000 )
		{
			return;
		}

		if ( !this->m_precache_queue_built )
		{
			this->m_precache_queue_built = true;

			const auto add = [ & ]( bool enabled, const std::string& path )
			{
				if ( !enabled || path.empty( ) || player_model::is_blacklisted( path ) )
				{
					return;
				}

				if ( std::find( this->m_precache_queue.begin( ), this->m_precache_queue.end( ), path ) == this->m_precache_queue.end( ) )
				{
					this->m_precache_queue.push_back( path );
				}
			};

			add( settings::g_changer.player_model.enabled.value, settings::g_changer.player_model.path.value );
			add( settings::g_esp.m_player.m_team_model.enabled.value, settings::g_esp.m_player.m_team_model.path.value );
			add( settings::g_esp.m_player.m_enemy_model.enabled.value, settings::g_esp.m_player.m_enemy_model.path.value );

			if ( this->m_precache_queue.empty( ) )
			{
				this->m_precache_done = true;
				return;
			}
		}

		const auto rel = std::move( this->m_precache_queue.back( ) );
		this->m_precache_queue.pop_back( );

		if ( this->m_precache_queue.empty( ) )
		{
			this->m_precache_done = true;
		}

		// mesmo guard do apply: todos os .vmat faltando = FATAL ERROR garantido
		// (validate ja esta cacheado pelo preload — nao le disco aqui)
		auto missing{ 0 };
		auto total{ 0 };

		if ( player_model::validate( rel, missing, total ) && total > 0 && missing == total )
		{
			player_model::add_to_blacklist( rel );
			return;
		}

		// mesma quarentena do apply: se o CS2 morrer NESTE precache, a proxima
		// injecao encontra o arquivo e blacklista o modelo
		player_model::mark_applying( rel );
		detail::precache_model( rel );
		this->m_precache_confirm_tick = GetTickCount64( );
	}

} // namespace features::changer
