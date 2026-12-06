#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::misc {

	namespace {

		[[nodiscard]] float current_time( )
		{
			const auto global_vars = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
			return global_vars ? memory::safe_read<float>( global_vars + 0x30 ).value_or( 0.0f ) : 0.0f;
		}

		[[nodiscard]] std::uintptr_t game_rules( )
		{
			return memory::safe_read<std::uintptr_t>( addresses::globals::game_rules ).value_or( 0 );
		}

		[[nodiscard]] int controller_team( std::uintptr_t controller )
		{
			return controller ? memory::safe_read<int>( controller + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 ) : 0;
		}

		// nick cru (m_iszPlayerName): o sanitized volta vazio pra nick em CJK/emoji
		[[nodiscard]] std::string controller_name( std::uintptr_t controller )
		{
			char buffer[ 128 ]{};
			if ( controller && memory::safe_string( reinterpret_cast< const char* >( controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
			{
				return buffer;
			}
			return "teammate";
		}

		[[nodiscard]] int convar_int( c_convar* cvar, int fallback )
		{
			if ( !cvar )
			{
				return fallback;
			}
			const auto v = cvar->get<int>( );
			return v > 0 ? v : fallback;
		}

		// attacker == local e vitima do MESMO time (e nao o proprio local). Com
		// mp_teammates_are_enemies (DM) nao ha dano em equipe.
		[[nodiscard]] bool is_team_hit( std::uintptr_t event, std::uintptr_t& victim_out )
		{
			const auto local = systems::g_local.get( );
			if ( !local.controller || !local.is_team_mode )
			{
				return false;
			}

			const auto attacker_key = cstypes::make_event_hash( "attacker" );
			const auto userid_key = cstypes::make_event_hash( "userid" );

			const auto attacker = memory::call<std::uintptr_t>( PATTERN( patterns::game_event_get_controller ), event, &attacker_key );
			if ( attacker != local.controller )
			{
				return false;
			}

			const auto victim = memory::call<std::uintptr_t>( PATTERN( patterns::game_event_get_controller ), event, &userid_key );
			if ( !victim || victim == local.controller )
			{
				return false;
			}

			const auto local_team = controller_team( local.controller );
			if ( local_team < 2 || controller_team( victim ) != local_team )
			{
				return false;
			}

			victim_out = victim;
			return true;
		}

	} // namespace

	void team_damage::refresh_limits( )
	{
		// So existem no server.dll: acha em listen server local, em servidor
		// oficial devolve nullptr e ficam os defaults (os valores da Valve).
		this->m_state.kick_limit = convar_int( CONVAR( "mp_td_dmgtokick" ), k_default_kick );
		this->m_state.warn_limit = convar_int( CONVAR( "mp_td_dmgtowarn" ), k_default_warn );
		this->m_state.spawn_threshold = convar_int( CONVAR( "mp_td_spawndmgthreshold" ), k_default_spawn_threshold );
		this->m_state.spawn_window = static_cast< float >( convar_int( CONVAR( "mp_spawnprotectiontime" ), static_cast< int >( k_default_spawn_window ) ) );
	}

	team_damage::victim& team_damage::find_victim( const std::string& name )
	{
		for ( auto& v : this->m_state.victims )
		{
			if ( v.name == name )
			{
				return v;
			}
		}

		this->m_state.victims.push_back( { name, 0, 0 } );
		return this->m_state.victims.back( );
	}

	void team_damage::on_player_hurt( std::uintptr_t event )
	{
		if ( !event )
		{
			return;
		}

		std::uintptr_t victim{};
		if ( !is_team_hit( event, victim ) )
		{
			return;
		}

		// dmg_health do CS2 NAO e cortado pela vida que o aliado tinha: um HS de
		// AWP num aliado com 10 hp chega aqui como ~400. E exatamente o que o
		// servidor soma (m_flDamageDealt), entao nao clampar.
		const auto damage = memory::call<int>( PATTERN( patterns::game_event_get_int ), event, "dmg_health", false );
		if ( damage <= 0 )
		{
			return;
		}

		const auto name = controller_name( victim );
		const auto now = current_time( );
		const auto rules = game_rules( );
		const auto round_start = rules ? memory::safe_read<float>( rules + SCHEMA( "C_CSGameRules", "m_fRoundStartTime"_hash ) ).value_or( -1.0f ) : -1.0f;

		int total{}, warn{}, kick{}, round_damage{}, spawn_threshold{};
		float spawn_window{};
		bool spawn_danger{};

		{
			std::scoped_lock lock( this->m_mtx );
			this->refresh_limits( );

			if ( round_start != this->m_state.round_start )
			{
				this->m_state.round_start = round_start;
				this->m_state.round_damage = 0;
				this->m_spawn_warned = false;
			}

			auto& v = this->find_victim( name );
			v.damage += damage;

			this->m_state.total += damage;
			this->m_state.round_damage += damage;
			this->m_state.last_hit_time = now;
			this->m_state.last_hit_damage = damage;

			total = this->m_state.total;
			warn = this->m_state.warn_limit;
			kick = this->m_state.kick_limit;
			round_damage = this->m_state.round_damage;
			spawn_threshold = this->m_state.spawn_threshold;
			spawn_window = this->m_state.spawn_window;
			spawn_danger = round_start > 0.0f && now - round_start < spawn_window && !this->m_spawn_warned;
			if ( spawn_danger )
			{
				this->m_spawn_warned = true;
			}
		}

		if ( !settings::g_esp.m_other.team_damage.value || !settings::g_esp.m_other.team_damage_chat.value )
		{
			return;
		}

		// print LOCAL no chat (ninguem mais ve), um por degrau, pra nao spammar
		char msg[ 192 ]{};
		if ( spawn_danger )
		{
			std::snprintf( msg, sizeof( msg ), "team damage at round start: %d/%d in the first %.0fs = kick", round_damage, spawn_threshold, spawn_window );
			detail::chat_print_vixy( msg, false );
		}

		const auto stage = total > warn ? 2 : ( total * 2 > kick ? 1 : 0 );
		auto print_stage = false;
		{
			std::scoped_lock lock( this->m_mtx );
			if ( stage > this->m_chat_stage )
			{
				this->m_chat_stage = stage;
				print_stage = true;
			}
		}

		if ( print_stage )
		{
			std::snprintf( msg, sizeof( msg ), stage == 2
				? "STOP team damage: %d/%d, %d left before kick"
				: "careful with team damage: %d/%d, %d left before kick", total, kick, std::max( kick - total, 0 ) );
			detail::chat_print_vixy( msg, false );
		}
	}

	void team_damage::on_player_death( std::uintptr_t event )
	{
		if ( !event )
		{
			return;
		}

		std::uintptr_t victim{};
		if ( !is_team_hit( event, victim ) )
		{
			return;
		}

		const auto name = controller_name( victim );

		std::scoped_lock lock( this->m_mtx );
		this->find_victim( name ).kills++;
		this->m_state.kills++;
	}

	void team_damage::on_round_start( )
	{
		// warmup nao conta: a partida de verdade comeca zerada
		const auto rules = game_rules( );
		const auto warmup = rules && memory::safe_read<bool>( rules + SCHEMA( "C_CSGameRules", "m_bWarmupPeriod"_hash ) ).value_or( false );
		if ( warmup )
		{
			this->reset( );
			return;
		}

		std::scoped_lock lock( this->m_mtx );
		this->m_state.round_damage = 0;
		this->m_state.round_start = -1.0f;
		this->m_spawn_warned = false;
	}

	void team_damage::reset( )
	{
		std::scoped_lock lock( this->m_mtx );
		this->m_state = {};
		this->m_chat_stage = 0;
		this->m_spawn_warned = false;
	}

} // namespace features::misc
