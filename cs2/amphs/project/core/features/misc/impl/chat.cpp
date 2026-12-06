#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::misc {

	void chat::send( std::string_view msg )
	{
		if ( msg.empty( ) )
		{
			return;
		}

		// mesmo idioma que o name_changer usa pra falar com o console do engine.
		// aspas em volta pra dar suporte a espaco na mensagem, igual PluginSense.
		char cmd[ 320 ]{};
		std::snprintf( cmd, sizeof( cmd ), "say \"%.*s\"", static_cast< int >( msg.size( ) ), msg.data( ) );

		memory::call<void>( PATTERN( patterns::engine_client_cmd ), addresses::globals::source2engine_to_client, 0, cmd, 0x7ffef001 );
	}

	void chat::on_player_death( std::uintptr_t event )
	{
		const auto& cfg = settings::g_misc.m_kill_say;
		if ( !cfg.enabled || !event )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) || !local.controller )
		{
			return;
		}

		const auto attacker_key = cstypes::make_event_hash( "attacker" );
		const auto userid_key = cstypes::make_event_hash( "userid" );

		const auto attacker = memory::call<std::uintptr_t>( PATTERN( patterns::game_event_get_controller ), event, &attacker_key );
		if ( attacker != local.controller )
		{
			return;
		}

		// suicidio / cair de altura: attacker == victim. nao spamar chat nesse caso.
		const auto victim = memory::call<std::uintptr_t>( PATTERN( patterns::game_event_get_controller ), event, &userid_key );
		if ( victim == local.controller )
		{
			return;
		}

		this->send( cfg.message.value );
	}

	namespace detail {

		// Radio commands do CS2. Todas checadas contra o client.dll instalado: ainda
		// existem como comando de console, entao sai a voz do personagem de verdade.
		constexpr std::array<const char*, 21> k_radio_lines{
			"coverme", "takepoint", "holdpos", "followme", "takingfire", "go",
			"fallback", "sticktog", "getinpos", "stormfront", "report", "roger",
			"enemyspot", "needbackup", "sectorclear", "inposition", "reportingin",
			"getout", "negative", "enemydown", "cheer"
		};

		// xorshift local: nao vale puxar <random> e uma engine global so pra isso.
		[[nodiscard]] int next_random( int bound )
		{
			static std::uint32_t state{ 0x9E3779B9u };
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			return bound > 0 ? static_cast< int >( state % static_cast< std::uint32_t >( bound ) ) : 0;
		}

	} // namespace detail

	namespace {

		// Nick cru primeiro: o sanitizado volta vazio pra nick todo em CJK/emoji.
		[[nodiscard]] std::string voter_name( std::uintptr_t controller )
		{
			if ( !controller )
			{
				return {};
			}

			char buffer[ 128 ]{};
			if ( memory::safe_string( reinterpret_cast< const char* >( controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
			{
				return buffer;
			}

			const auto name_ptr = memory::safe_read<std::uintptr_t>(
				controller + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) ).value_or( 0 );
			return memory::read_string( name_ptr, 127 );
		}

		[[nodiscard]] int controller_team( std::uintptr_t controller )
		{
			if ( !controller )
			{
				return 0;
			}

			const auto pawn_handle = memory::safe_read<std::uint32_t>(
				controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );

			if ( pawn_handle && pawn_handle != 0xffffffff )
			{
				if ( const auto pawn = systems::g_entities.lookup( pawn_handle ) )
				{
					if ( const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 ) )
					{
						return team;
					}
				}
			}

			return memory::safe_read<int>( controller + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
		}

		struct vote_controller_state
		{
			bool found{};
			int issue{ -1 };
			int yes{}, no{}, potential{};
		};

		[[nodiscard]] vote_controller_state read_vote_controller( )
		{
			vote_controller_state out{};

			const auto issue_off = SCHEMA( "C_VoteController", "m_iActiveIssueIndex"_hash );
			const auto count_off = SCHEMA( "C_VoteController", "m_nVoteOptionCount"_hash );
			const auto potential_off = SCHEMA( "C_VoteController", "m_nPotentialVotes"_hash );
			if ( !issue_off || !count_off )
			{
				return out;
			}

			for ( const auto& cached : systems::g_entities.get_by_type( systems::entities::type::vote_controller ) )
			{
				const auto issue = memory::safe_read<int>( cached.ptr + issue_off );
				if ( !issue )
				{
					continue;
				}

				out.found = true;
				out.issue = *issue;
				out.yes = memory::safe_read<int>( cached.ptr + count_off ).value_or( 0 );
				out.no = memory::safe_read<int>( cached.ptr + count_off + 4 ).value_or( 0 );
				out.potential = potential_off ? memory::safe_read<int>( cached.ptr + potential_off ).value_or( 0 ) : 0;
				break;
			}

			return out;
		}

	} // namespace

	void votes::on_vote_cast( std::uintptr_t event )
	{
		// overlay e chat sao independentes: qualquer um ligado ja consome o evento
		const auto want_overlay = settings::g_misc.reveal_votes.value;
		const auto want_chat = settings::g_misc.reveal_votes_chat.value;
		if ( ( !want_overlay && !want_chat ) || !event )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return;
		}

		// O CVoteController do CS2 nao networka mais o array de voto por jogador
		// (so sobrou o placar agregado em m_nVoteOptionCount), entao o evento na
		// hora que chega e a unica fonte de QUEM votou o que.
		const auto option = memory::call<int>( PATTERN( patterns::game_event_get_int ), event, xs( "vote_option" ), -1 );
		if ( option < 0 )
		{
			return;
		}

		// O votante vem em "userid" (playercontroller) — e o que o proprio HUD de
		// voto do client.dll le (C_VoteController / CSGOHudVote). O "entityid" do
		// CS:GO nao existe mais: lia -1 e todo voto saia como "someone".
		// A key PRECISA do hash de verdade: com hash 0 o lookup erra e o fallback
		// "userid_pawn" nao existe neste evento (so player_controller) — era o
		// segundo motivo do "someone" (2026-10-06).
		const auto userid_key = cstypes::make_event_hash( "userid" );
		const auto controller = memory::call<std::uintptr_t>( PATTERN( patterns::game_event_get_controller ), event, &userid_key );

		auto name = voter_name( controller );
		if ( name.empty( ) )
		{
			name = "someone";
		}

		// team vem do evento quando existe; com o cara morto o pawn some e a key
		// pode chegar zerada, dai cai pro controller.
		auto team = memory::call<int>( PATTERN( patterns::game_event_get_int ), event, xs( "team" ), 0 );
		if ( team != 2 && team != 3 )
		{
			team = controller_team( controller );
		}

		voter v{};
		v.name = name;
		v.controller = controller;
		v.steam_id = controller ? memory::safe_read<std::uint64_t>( controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) ).value_or( 0 ) : 0;
		v.option = option;
		v.team = team;
		v.local = controller && controller == local.controller;
		v.when = clock::now( );

		// diagnostico no console: se o painel nao abrir em jogo, isto diz se foi
		// o controller (issue/placar) ou o votante que nao veio
		{
			const auto ctrl = read_vote_controller( );
			logging::console::print( xs( "[votes] cast \"{}\" opt={} steam={} | controller found={} issue={} yes={} no={} potential={}\n" ),
				v.name, option, v.steam_id, ctrl.found, ctrl.issue, ctrl.yes, ctrl.no, ctrl.potential );
		}

		if ( want_overlay )
		{
			std::scoped_lock lock( this->m_mtx );
			this->m_last_cast = v.when;

			// O servidor nao deixa ninguem votar duas vezes na mesma votacao: se o
			// jogador ja esta na lista, isto e uma votacao NOVA. Antes a linha era
			// so trocada e os votos da votacao anterior ficavam (painel 9/5 com o
			// jogo mostrando 3/1).
			const auto repeat = controller && std::ranges::any_of( this->m_voters, [ & ]( const voter& o ) { return o.controller == controller; } );
			if ( repeat )
			{
				this->m_voters.clear( );
				this->m_session_start = v.when;
				this->m_ctrl_live = false;
				this->m_ctrl_total = 0;
				this->m_yes = this->m_no = this->m_potential = 0;
			}

			if ( this->m_voters.size( ) < 64 )
			{
				this->m_voters.push_back( v );
			}
		}

		if ( !want_chat )
		{
			return;
		}

		// option 0 = primeira opcao (yes num yes/no vote), 1 = segunda (no).
		const auto choice = option == 0 ? std::string{ "<font color='#84EBB7'>yes</font>" }
			: option == 1 ? std::string{ "<font color='#FF6464'>no</font>" }
			: std::format( "<font color='#CCCCCC'>option {}</font>", option + 1 );

		const auto line = std::format(
			"<font color='#FFFFFF'>{}</font><font color='#CCCCCC'> voted </font>{}", name, choice );

		// require_alive = false: kick vote quase sempre roda com o local morto.
		detail::chat_print_vixy( line.c_str( ), false );
	}

	void votes::reset( )
	{
		std::scoped_lock lock( this->m_mtx );
		this->m_voters.clear( );
		this->m_yes = this->m_no = this->m_potential = 0;
		this->m_active = false;
		this->m_ctrl_live = false;
		this->m_ctrl_total = 0;
		this->m_last_issue = 0;
		this->m_session_start = {};
		this->m_ended = {};
		this->m_last_cast = {};
	}

	votes::snapshot votes::poll( )
	{
		constexpr auto k_linger = std::chrono::milliseconds( 4000 );
		constexpr auto k_fade = std::chrono::milliseconds( 600 );
		// sv_vote_timer_duration do CS2 e 15 s: votacao nenhuma passa disto.
		// Teto duro pro painel nunca mais ficar preso na tela.
		constexpr auto k_max_session = std::chrono::seconds( 22 );
		// sem o controller acompanhando: fecha quando ninguem vota por este tempo
		constexpr auto k_idle_close = std::chrono::seconds( 16 );

		const auto now = clock::now( );

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			this->reset( );
			return {};
		}

		// estado do C_VoteController (fora do lock: leitura de memoria do jogo).
		// O m_iActiveIssueIndex NAO decide o fim: em jogo ele ficava >= 0 depois
		// da primeira votacao e o painel travava. So a SUBIDA dele (-1 -> >= 0)
		// abre o painel antes do primeiro voto; o fim vem do placar zerando.
		const auto ctrl = read_vote_controller( );
		const auto ctrl_total = ctrl.found ? ctrl.yes + ctrl.no : 0;

		std::scoped_lock lock( this->m_mtx );

		const auto issue_opened = ctrl.found && ctrl.issue >= 0 && ctrl.potential > 0 && this->m_last_issue < 0;
		this->m_last_issue = ctrl.found ? ctrl.issue : -1;

		// voto que chegou depois do fim da ultima votacao = votacao nova
		const auto fresh_cast = !this->m_voters.empty( ) && this->m_last_cast > this->m_ended;

		if ( !this->m_active )
		{
			if ( fresh_cast || issue_opened )
			{
				// votacao nova: o que sobrou da anterior sai
				std::erase_if( this->m_voters, [ & ]( const voter& v ) { return v.when < this->m_ended; } );
				this->m_active = true;
				this->m_session_start = fresh_cast && !issue_opened && !this->m_voters.empty( ) ? std::min( now, this->m_voters.front( ).when ) : now;
				this->m_ctrl_live = false;
				this->m_ctrl_total = 0;
				this->m_yes = this->m_no = this->m_potential = 0;
			}
		}

		if ( this->m_active )
		{
			int list_total{};
			for ( const auto& v : this->m_voters )
			{
				list_total += v.option == 0 || v.option == 1;
			}

			auto end{ false };
			if ( ctrl.found && ctrl_total > 0 )
			{
				// placar do controller voltou menor = reset do servidor / outra votacao
				if ( this->m_ctrl_live && ctrl_total < this->m_ctrl_total )
				{
					end = true;
				}
				this->m_ctrl_live = true;
				this->m_ctrl_total = ctrl_total;
				this->m_yes = ctrl.yes;
				this->m_no = ctrl.no;
				this->m_potential = ctrl.potential;
			}
			else if ( this->m_ctrl_live )
			{
				// o controller acompanhou esta votacao e zerou: acabou
				end = true;
			}

			// todo mundo que podia votar ja votou: resultado decidido
			const auto total = std::max( ctrl_total, list_total );
			if ( this->m_potential > 0 && total >= this->m_potential )
			{
				end = true;
			}

			if ( now - this->m_session_start > k_max_session )
			{
				end = true;
			}

			const auto last_activity = this->m_voters.empty( ) ? this->m_session_start : std::max( this->m_session_start, this->m_last_cast );
			if ( !this->m_ctrl_live && now - last_activity > k_idle_close )
			{
				end = true;
			}

			if ( end )
			{
				// acabou agora: segura o placar final um pouco antes de sumir
				this->m_active = false;
				this->m_ctrl_live = false;
				this->m_ended = now;
			}
		}

		// steamid que nao veio no evento (controller ainda sem o campo): tenta de
		// novo, senao a linha fica com a inicial no lugar da foto
		for ( auto& v : this->m_voters )
		{
			if ( !v.steam_id && v.controller )
			{
				v.steam_id = memory::safe_read<std::uint64_t>( v.controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) ).value_or( 0 );
			}
		}

		// placar do evento quando o controller nao responde (ou atrasou um tick)
		int list_yes{}, list_no{};
		for ( const auto& v : this->m_voters )
		{
			list_yes += v.option == 0;
			list_no += v.option == 1;
		}

		snapshot out{};
		out.yes = std::max( this->m_yes, list_yes );
		out.no = std::max( this->m_no, list_no );
		out.potential = this->m_potential;

		if ( this->m_active )
		{
			out.alpha = 1.0f;
		}
		else if ( this->m_ended != clock::time_point{} && now - this->m_ended < k_linger + k_fade )
		{
			const auto left = std::chrono::duration<float>( k_linger + k_fade - ( now - this->m_ended ) ).count( );
			out.alpha = std::clamp( left / std::chrono::duration<float>( k_fade ).count( ), 0.0f, 1.0f );
		}
		else
		{
			// votacao encerrada e painel ja sumiu: limpa pra proxima
			if ( !this->m_voters.empty( ) && this->m_ended != clock::time_point{} )
			{
				std::erase_if( this->m_voters, [ & ]( const voter& v ) { return v.when < this->m_ended; } );
			}
			this->m_yes = this->m_no = this->m_potential = 0;
			return out;
		}

		out.voters = this->m_voters;
		return out;
	}

	void chat::exec( const char* command ) const
	{
		if ( !command || !*command )
		{
			return;
		}

		memory::call<void>( PATTERN( patterns::engine_client_cmd ), addresses::globals::source2engine_to_client, 0, command, 0x7ffef001 );
	}

	void chat::on_frame_stage_notify( )
	{
		this->do_chat_spam( );
		this->do_voice_spam( );
	}

	void chat::do_chat_spam( )
	{
		const auto& cfg = settings::g_misc.m_chat_spammer;
		if ( !cfg.enabled )
		{
			return;
		}

		// so faz sentido spammar se estamos in-game com identidade valida.
		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto elapsed = std::chrono::duration<float>( now - this->m_last_spam ).count( );
		const auto delay = std::max( 0.5f, cfg.delay.value );

		if ( elapsed < delay )
		{
			return;
		}

		this->m_last_spam = now;
		this->send( cfg.message.value );
	}

	void chat::do_voice_spam( )
	{
		const auto& cfg = settings::g_misc.m_voice_spammer;
		if ( !cfg.enabled )
		{
			return;
		}

		// radio so sai vivo e com time; morto/spec o comando e engolido pelo server.
		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) || !local.is_alive )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto elapsed = std::chrono::duration<float>( now - this->m_last_voice_spam ).count( );

		// o server tem anti-spam proprio de radio; abaixo de ~1s ele so descarta.
		const auto delay = std::max( 1.0f, cfg.delay.value );
		if ( elapsed < delay )
		{
			return;
		}

		this->m_last_voice_spam = now;

		const auto count = static_cast< int >( detail::k_radio_lines.size( ) );
		auto index = cfg.line.value - 1;

		if ( index < 0 || index >= count )
		{
			// random, evitando repetir a fala anterior.
			index = detail::next_random( count );
			if ( count > 1 && index == this->m_last_voice_line )
			{
				index = ( index + 1 ) % count;
			}
		}

		this->m_last_voice_line = index;
		this->exec( detail::k_radio_lines[ index ] );
	}

	void chat::on_round_start( )
	{
		// reseta o cooldown pra primeira msg do round sair imediato.
		this->m_last_spam = {};
		this->m_last_voice_spam = {};
	}

} // namespace features::misc
