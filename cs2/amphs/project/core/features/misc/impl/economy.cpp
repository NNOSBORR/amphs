#include <pch/pch.hpp>
#include <bit>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/misc/economy.hpp>
#include <protection/game_addresses.hpp>

// Coleta do painel de economia (so DLL; o AmphsPreview usa o exemplo de
// economy.overlay.cpp). Roda na thread do Present, junto do resto do HUD.
//
// De onde vem cada dado (schema do client.dll, conferido no dump de 2026-07-20):
//  CCSPlayerController            m_pInGameMoneyServices, m_hPlayerPawn, m_bPawnIsAlive,
//                                 m_iPawnArmor, m_bPawnHasHelmet, m_bPawnHasDefuser
//  CBasePlayerController          m_iszPlayerName (cru: o sanitizado volta vazio em CJK/emoji)
//  CCSPlayerController_InGameMoneyServices  m_iAccount
//  C_CSPlayerPawn                 m_unCurrentEquipmentValue (uint16)
//  CPlayer_WeaponServices         m_hMyWeapons (CUtlVector<handle>, teto 64)
//  CCSWeaponBaseVData             m_szName, m_WeaponType, m_nPrice
//  C_CSGameRules                  m_bFreezePeriod, m_bWarmupPeriod, m_fRoundStartTime,
//                                 m_totalRoundsPlayed, m_gamePhase, m_iRoundWinStatus,
//                                 m_bBombPlanted, m_bMapHasBombTarget,
//                                 m_iNumConsecutiveCTLoses, m_iNumConsecutiveTerroristLoses
// Convars: lidos quando existem no cliente (em servidor oficial os cash_* so
// existem no server.dll); senao valem os padroes do gamemode_competitive.cfg.

namespace features::misc::economy {

	namespace {

		// ── convars ────────────────────────────────────────────────────────
		enum cv : int
		{
			cv_startmoney,
			cv_maxmoney,
			cv_buytime,
			cv_maxrounds,
			cv_ot_startmoney,
			cv_ot_maxrounds,
			cv_loser_bonus,
			cv_loser_step,
			cv_elim_bomb,
			cv_elim_hostage_t,
			cv_elim_hostage_ct,
			cv_t_win_bomb,
			cv_ct_win_defuse,
			cv_time_bomb,
			cv_rescue,
			cv_planted_defused,
			cv_count
		};

		struct convar_def
		{
			std::uint32_t hash{};
			int fallback{};
			int lo{};
			int hi{};
		};

		// fallbacks = gamemode_competitive.cfg do CS2 (2026-10-07) + padroes do motor
		// pros que nao aparecem la (overtime)
		constexpr convar_def k_convars[ cv_count ]{
			{ ::protection::addresses::hash( "mp_startmoney" ), 800, 0, 65535 },
			{ ::protection::addresses::hash( "mp_maxmoney" ), 16000, 0, 65535 },
			{ ::protection::addresses::hash( "mp_buytime" ), 20, 0, 3600 },
			{ ::protection::addresses::hash( "mp_maxrounds" ), 24, 0, 1000 },
			{ ::protection::addresses::hash( "mp_overtime_startmoney" ), 12500, 0, 65535 },
			{ ::protection::addresses::hash( "mp_overtime_maxrounds" ), 6, 0, 100 },
			{ ::protection::addresses::hash( "cash_team_loser_bonus" ), 1400, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_loser_bonus_consecutive_rounds" ), 500, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_elimination_bomb_map" ), 3250, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_elimination_hostage_map_t" ), 3000, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_elimination_hostage_map_ct" ), 3000, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_terrorist_win_bomb" ), 3500, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_win_by_defusing_bomb" ), 3500, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_win_by_time_running_out_bomb" ), 3250, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_win_by_hostage_rescue" ), 2900, 0, 65535 },
			{ ::protection::addresses::hash( "cash_team_planted_bomb_but_defused" ), 600, 0, 65535 },
		};

		// Ponteiros de convar NAO sao cacheados pra sempre (o CONVAR( ) cacheia
		// nullptr na primeira falha e um convar do server.dll de listen server
		// morre quando o servidor descarrega): re-resolve a cada 15 s e sempre
		// que o game rules muda (troca de mapa).
		struct convar_cache
		{
			c_convar* ptr[ cv_count ]{};
			std::uintptr_t rules{};
			std::chrono::steady_clock::time_point resolved{};
			bool ever{};
		};

		convar_cache g_cvars{};

		// EConVarType: 0 bool, 1 i16, 2 u16, 3 i32, 4 u32, 5 i64, 6 u64, 7 f32, 8 f64
		[[nodiscard]] int read_convar( int id )
		{
			const auto& def = k_convars[ id ];
			const auto cvar = g_cvars.ptr[ id ];
			if ( !cvar )
			{
				return def.fallback;
			}

			const auto base = reinterpret_cast< std::uintptr_t >( cvar );
			const auto type = memory::safe_read<std::int16_t>( base + offsetof( c_convar, m_type ) ).value_or( -1 );
			const auto raw = memory::safe_read<std::uint64_t>( base + offsetof( c_convar, m_value ) );
			if ( !raw )
			{
				return def.fallback;
			}

			const auto bits = *raw;
			double v{};
			switch ( type )
			{
			case 1: v = static_cast< std::int16_t >( bits & 0xFFFF ); break;
			case 2: v = static_cast< std::uint16_t >( bits & 0xFFFF ); break;
			case 3: v = static_cast< std::int32_t >( bits & 0xFFFFFFFF ); break;
			case 4: v = static_cast< std::uint32_t >( bits & 0xFFFFFFFF ); break;
			case 5: v = static_cast< double >( static_cast< std::int64_t >( bits ) ); break;
			case 6: v = static_cast< double >( bits ); break;
			case 7: v = std::bit_cast< float >( static_cast< std::uint32_t >( bits & 0xFFFFFFFF ) ); break;
			case 8: v = std::bit_cast< double >( bits ); break;
			default: return def.fallback;
			}

			if ( !std::isfinite( v ) || v < def.lo || v > def.hi )
			{
				return def.fallback;
			}
			return static_cast< int >( std::lround( v ) );
		}

		void refresh_convars( std::uintptr_t rules )
		{
			const auto now = std::chrono::steady_clock::now( );
			if ( g_cvars.ever && g_cvars.rules == rules && now - g_cvars.resolved < std::chrono::seconds( 15 ) )
			{
				return;
			}

			g_cvars.ever = true;
			g_cvars.rules = rules;
			g_cvars.resolved = now;

			auto* cvar = addresses::globals::cvar;
			for ( int i = 0; i < cv_count; ++i )
			{
				g_cvars.ptr[ i ] = cvar ? cvar->find( k_convars[ i ].hash ) : nullptr;
			}
		}

		// ── leitura de entidades ───────────────────────────────────────────
		template <typename T>
		[[nodiscard]] T field( std::uintptr_t base, int offset, T fallback = {} )
		{
			if ( !base || offset <= 0 )
			{
				return fallback;
			}
			return memory::safe_read<T>( base + static_cast< std::uintptr_t >( offset ) ).value_or( fallback );
		}

		[[nodiscard]] std::string controller_name( std::uintptr_t controller )
		{
			const auto offset = SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash );
			char buffer[ 128 ]{};
			if ( controller && offset > 0
				&& memory::safe_string( reinterpret_cast< const char* >( controller + offset ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
			{
				return buffer;
			}
			return "player";
		}

		struct weapon_info
		{
			std::string name{};
			int type{ -1 };
			int price{};
		};

		[[nodiscard]] bool read_weapon( std::uintptr_t weapon, weapon_info& out )
		{
			const auto subclass = SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash );
			const auto vdata = field<std::uintptr_t>( weapon, subclass > 0 ? subclass + 0x8 : 0 );
			if ( !vdata )
			{
				return false;
			}

			const auto name_ptr = field<std::uintptr_t>( vdata, SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) );
			char buffer[ 64 ]{};
			if ( !name_ptr || !memory::safe_string( reinterpret_cast< const char* >( name_ptr ), buffer, sizeof( buffer ) ) )
			{
				return false;
			}

			std::string_view name{ buffer };
			if ( !name.starts_with( "weapon_" ) )
			{
				return false;
			}
			name.remove_prefix( 7 );

			out.name.assign( name );
			out.type = static_cast< int >( field<std::uint32_t>( vdata, SCHEMA( "CCSWeaponBaseVData", "m_WeaponType"_hash ), 0xFFFFFFFF ) );
			out.price = std::clamp( field<int>( vdata, SCHEMA( "CCSWeaponBaseVData", "m_nPrice"_hash ) ), 0, 10000 );
			return true;
		}

		[[nodiscard]] bool is_primary( int type ) { return type >= 2 && type <= 6; }

		// arma mostrada (primaria mais cara > pistola mais cara) + soma do arsenal
		void read_loadout( std::uintptr_t pawn, player& p, int& weapons_value )
		{
			weapons_value = 0;
			const auto services = field<std::uintptr_t>( pawn, SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
			const auto list_offset = SCHEMA( "CPlayer_WeaponServices", "m_hMyWeapons"_hash );
			if ( !services || list_offset <= 0 )
			{
				return;
			}

			const auto list = services + static_cast< std::uintptr_t >( list_offset );
			const auto size = memory::safe_read<int>( list ).value_or( 0 );
			const auto data = memory::safe_read<std::uintptr_t>( list + 0x8 ).value_or( 0 );
			if ( !data || size <= 0 || size > 64 )
			{
				return;
			}

			weapon_info best{};
			for ( int i = 0; i < size; ++i )
			{
				const auto handle = memory::safe_read<std::uint32_t>( data + static_cast< std::uintptr_t >( i ) * sizeof( std::uint32_t ) ).value_or( 0 );
				const auto weapon = handle ? systems::g_entities.lookup( handle ) : 0;
				weapon_info w{};
				if ( !weapon || !read_weapon( weapon, w ) )
				{
					continue;
				}

				// faca (0) e C4 (7) nao entram no valor nem na arma mostrada
				if ( w.type == 0 || w.type == 7 )
				{
					continue;
				}
				weapons_value += w.price;

				const auto rank = [ ]( const weapon_info& x ) { return is_primary( x.type ) ? 2 : ( x.type == 1 ? 1 : 0 ); };
				if ( rank( w ) > rank( best ) || ( rank( w ) == rank( best ) && rank( w ) > 0 && w.price > best.price ) )
				{
					best = w;
				}
			}

			if ( best.type == 1 || is_primary( best.type ) )
			{
				p.weapon = std::move( best.name );
				p.weapon_type = best.type;
			}
		}

		// premio minimo garantido de vitoria (o motivo da vitoria ainda nao existe)
		[[nodiscard]] int win_reward( int side, bool bomb_map )
		{
			if ( bomb_map )
			{
				return side == 2
					? std::min( read_convar( cv_elim_bomb ), read_convar( cv_t_win_bomb ) )
					: std::min( { read_convar( cv_elim_bomb ), read_convar( cv_ct_win_defuse ), read_convar( cv_time_bomb ) } );
			}
			return side == 2
				? read_convar( cv_elim_hostage_t )
				: std::min( read_convar( cv_elim_hostage_ct ), read_convar( cv_rescue ) );
		}

		// L = contador ANTES do resultado; 1400 + 500 * min(L, 4) (pistol com
		// mp_starting_losses 1 => 1900). Ver economy.hpp.
		[[nodiscard]] int loss_bonus( int counter )
		{
			return read_convar( cv_loser_bonus ) + read_convar( cv_loser_step ) * std::clamp( counter, 0, 4 );
		}

		struct cache
		{
			snapshot data{};
			std::chrono::steady_clock::time_point at{};
			int logged_round{ -1 };
		};

		cache g_cache{};

	} // namespace

	void reset( )
	{
		g_cache = {};
		g_cvars = {};
	}

	snapshot gather( )
	{
		const auto now_clock = std::chrono::steady_clock::now( );
		if ( g_cache.at.time_since_epoch( ).count( ) && now_clock - g_cache.at < std::chrono::milliseconds( 100 ) )
		{
			return g_cache.data;
		}
		g_cache.at = now_clock;
		g_cache.data = {};

		snapshot out{};

		const auto local = systems::g_local.get( );
		if ( !local.controller || !local.is_team_mode || systems::g_local.is_in_deathmatch( ) )
		{
			return out;
		}

		const auto rules = memory::safe_read<std::uintptr_t>( addresses::globals::game_rules ).value_or( 0 );
		if ( !rules || field<bool>( rules, SCHEMA( "C_CSGameRules", "m_bWarmupPeriod"_hash ) ) )
		{
			return out;
		}

		refresh_convars( rules );

		const auto global_vars = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
		const auto curtime = global_vars ? memory::safe_read<float>( global_vars + 0x30 ).value_or( 0.0f ) : 0.0f;

		const auto freeze = field<bool>( rules, SCHEMA( "C_CSGameRules", "m_bFreezePeriod"_hash ) );
		const auto round_start = field<float>( rules, SCHEMA( "C_CSGameRules", "m_fRoundStartTime"_hash ), -1.0f );
		const auto win_status = field<int>( rules, SCHEMA( "C_CSGameRules", "m_iRoundWinStatus"_hash ) );
		const auto game_phase = field<int>( rules, SCHEMA( "C_CSGameRules", "m_gamePhase"_hash ) );
		const auto rounds_played = std::clamp( field<int>( rules, SCHEMA( "C_CSGameRules", "m_totalRoundsPlayed"_hash ) ), 0, 1000 );
		const auto bomb_planted = field<bool>( rules, SCHEMA( "C_CSGameRules", "m_bBombPlanted"_hash ) );
		const auto bomb_target_offset = SCHEMA( "C_CSGameRules", "m_bMapHasBombTarget"_hash );
		const auto bomb_map = bomb_target_offset > 0 ? field<bool>( rules, bomb_target_offset ) : true;

		const auto ct_loss_offset = SCHEMA( "C_CSGameRules", "m_iNumConsecutiveCTLoses"_hash );
		const auto t_loss_offset = SCHEMA( "C_CSGameRules", "m_iNumConsecutiveTerroristLoses"_hash );
		// sem o campo no schema: mp_starting_losses (1) vale como chute
		const auto ct_losses = ct_loss_offset > 0 ? std::clamp( field<int>( rules, ct_loss_offset ), 0, 10 ) : 1;
		const auto t_losses = t_loss_offset > 0 ? std::clamp( field<int>( rules, t_loss_offset ), 0, 10 ) : 1;

		const auto buy_window = static_cast< float >( read_convar( cv_buytime ) );
		const auto since_start = curtime - round_start;
		const auto round_over = !freeze && ( win_status == 2 || win_status == 3 || win_status == 1 || game_phase == 4 );

		out.buy_time = freeze || ( round_start > 0.0f && since_start >= 0.0f && since_start < buy_window );
		out.stage = round_over ? phase::over : ( out.buy_time ? phase::buy : phase::live );
		out.round = round_over ? rounds_played : rounds_played + 1;

		// a proxima rodada zera o caixa? (fim do 1o tempo / troca de lado na OT)
		{
			const auto max_rounds = read_convar( cv_maxrounds );
			const auto completed_after = round_over ? rounds_played : rounds_played + 1;
			const auto half = max_rounds / 2;
			if ( out.stage != phase::buy && half > 0 )
			{
				if ( game_phase == 4 || completed_after == half )
				{
					out.next_reset = true;
					out.reset_money = read_convar( cv_startmoney );
				}
				else if ( completed_after >= max_rounds )
				{
					const auto ot_half = std::max( read_convar( cv_ot_maxrounds ) / 2, 1 );
					if ( ( completed_after - max_rounds ) % ot_half == 0 )
					{
						out.next_reset = true;
						out.reset_money = read_convar( cv_ot_startmoney );
					}
				}
			}
		}

		const auto max_money = read_convar( cv_maxmoney );
		auto local_side = field<int>( local.controller, SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		if ( local_side != 2 && local_side != 3 )
		{
			local_side = local.view_team == 2 || local.view_team == 3 ? local.view_team : 3;
		}

		out.ally.side = local_side;
		out.enemy.side = local_side == 2 ? 3 : 2;

		for ( auto* t : { &out.ally, &out.enemy } )
		{
			t->loss_counter = t->side == 2 ? t_losses : ct_losses;
			t->loss_bonus = loss_bonus( t->loss_counter );
		}

		// ── jogadores ──────────────────────────────────────────────────────
		const auto money_services_offset = SCHEMA( "CCSPlayerController", "m_pInGameMoneyServices"_hash );
		const auto account_offset = SCHEMA( "CCSPlayerController_InGameMoneyServices", "m_iAccount"_hash );
		const auto pawn_handle_offset = SCHEMA( "CCSPlayerController", "m_hPlayerPawn"_hash );
		const auto alive_offset = SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash );
		const auto armor_offset = SCHEMA( "CCSPlayerController", "m_iPawnArmor"_hash );
		const auto helmet_offset = SCHEMA( "CCSPlayerController", "m_bPawnHasHelmet"_hash );
		const auto defuser_offset = SCHEMA( "CCSPlayerController", "m_bPawnHasDefuser"_hash );
		const auto team_offset = SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash );
		const auto equip_offset = SCHEMA( "C_CSPlayerPawn", "m_unCurrentEquipmentValue"_hash );

		if ( money_services_offset <= 0 || account_offset <= 0 )
		{
			return out;
		}

		const auto controllers = systems::g_entities.get_by_type( systems::entities::type::player );
		std::size_t seen{};
		for ( const auto& entry : controllers )
		{
			if ( ++seen > 64 )
			{
				break;
			}

			const auto controller = entry.ptr;
			if ( !controller )
			{
				continue;
			}

			const auto side = field<int>( controller, team_offset );
			auto* t = side == out.enemy.side ? &out.enemy : ( side == out.ally.side ? &out.ally : nullptr );
			if ( !t || t->players.size( ) >= 10 )
			{
				continue;
			}

			const auto services = field<std::uintptr_t>( controller, money_services_offset );
			if ( !services )
			{
				continue;
			}

			player p{};
			p.money = std::clamp( field<int>( services, account_offset ), 0, 65535 );
			p.alive = field<bool>( controller, alive_offset );
			p.local = controller == local.controller;
			p.name = controller_name( controller );

			const auto pawn_handle = field<std::uint32_t>( controller, pawn_handle_offset );
			const auto pawn = pawn_handle ? systems::g_entities.lookup( pawn_handle ) : 0;

			int weapons_value{};
			if ( pawn && p.alive )
			{
				read_loadout( pawn, p, weapons_value );
			}

			// valor do equipamento: o do pawn quando o servidor manda; senao a soma
			// dos precos + colete/capacete/kit (o controller sempre chega, mesmo
			// com o pawn fora do PVS)
			auto gear = 0;
			if ( field<int>( controller, armor_offset ) > 0 )
			{
				gear += field<bool>( controller, helmet_offset ) ? 1000 : 650;
			}
			if ( field<bool>( controller, defuser_offset ) )
			{
				gear += 400;
			}

			const auto pawn_equip = p.alive ? static_cast< int >( field<std::uint16_t>( pawn, equip_offset ) ) : 0;
			p.equipment = p.alive ? ( pawn_equip > 0 ? pawn_equip : weapons_value + gear ) : 0;

			t->players.push_back( std::move( p ) );
		}

		// ── previsao por time ──────────────────────────────────────────────
		const auto full_threshold = settings::g_misc.m_economy.full_buy.value;
		const auto eco_threshold = settings::g_misc.m_economy.eco_below.value;

		for ( auto* t : { &out.ally, &out.enemy } )
		{
			if ( t->players.empty( ) )
			{
				continue;
			}

			const auto win_cash = win_reward( t->side, bomb_map );
			const auto lose_cash = t->loss_bonus + ( t->side == 2 && bomb_planted ? read_convar( cv_planted_defused ) : 0 );

			std::vector<int> now_power{}, win_power{}, lose_power{};
			for ( auto& p : t->players )
			{
				// vivo no fim da rodada guarda o que carrega; morto perde tudo
				const auto kept = p.alive ? p.equipment : 0;
				t->total += p.money;

				switch ( out.stage )
				{
				case phase::live:
					p.next_win = std::min( p.money + win_cash, max_money );
					p.next_lose = std::min( p.money + lose_cash, max_money );
					break;
				case phase::over:
				case phase::buy:
				default:
					// no fim da rodada o premio ja caiu na conta; no buy o "proximo"
					// e a rodada atual
					p.next_win = p.next_lose = p.money;
					break;
				}

				if ( out.next_reset )
				{
					p.next_win = p.next_lose = out.reset_money;
				}

				now_power.push_back( p.money + kept );
				win_power.push_back( p.next_win + ( out.next_reset ? 0 : kept ) );
				lose_power.push_back( p.next_lose + ( out.next_reset ? 0 : kept ) );
			}

			const auto n = static_cast< int >( t->players.size( ) );
			const auto avg = [ n ]( const std::vector<int>& v ) { return std::accumulate( v.begin( ), v.end( ), 0 ) / std::max( n, 1 ); };
			t->average = t->total / n;
			t->power_now = avg( now_power );
			t->power_win = avg( win_power );
			t->power_lose = avg( lose_power );
			t->now = classify( now_power, t->side, full_threshold, eco_threshold );
			t->win = classify( win_power, t->side, full_threshold, eco_threshold );
			t->lose = classify( lose_power, t->side, full_threshold, eco_threshold );

			if ( out.next_reset && out.reset_money <= 1000 )
			{
				t->win = t->lose = buy_class::pistol;
			}

			std::ranges::sort( t->players, [ ]( const player& a, const player& b ) { return a.money > b.money; } );
		}

		out.valid = !out.enemy.players.empty( );

		// uma linha por rodada no console: confere em jogo o contador de derrotas
		// (pistol tem que dar 1 com mp_starting_losses 1) e se os convars existem
		if ( out.valid && g_cache.logged_round != out.round )
		{
			g_cache.logged_round = out.round;
			logging::console::print( xs( "[economy] round {} stage {} T losses {} CT losses {} | loser bonus cvar {} | enemy avg {} -> win {} lose {}\n" ),
				out.round, static_cast< int >( out.stage ), t_losses, ct_losses,
				g_cvars.ptr[ cv_loser_bonus ] ? "found" : "fallback",
				out.enemy.average, out.enemy.power_win, out.enemy.power_lose );
		}

		g_cache.data = out;
		return out;
	}

} // namespace features::misc::economy
