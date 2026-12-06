#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

// Readiness bar do ESP de jogador: quanto falta pra arma ATIVA poder atirar
// (deploy na troca de arma, reload, ferrolho da awp/scout...). Sugestao do
// Discord "More weapon tags in esp: Readiness Bar, Bomb, Defuse, Taser" (2026-10-07).
//
// Logica pura (sem engine/xdraw) pra dar pra testar fora do jogo
// (tests/run_readiness_tests.bat). A thread do jogo le os campos e chama
// tracker::update uma vez por snapshot.
//
// Fontes, da mais confiavel pra menos:
//   1. m_nNextPrimaryAttackTick + m_flNextPrimaryAttackTickRatio (C_BasePlayerWeapon).
//      Pode ser "LocalWeaponExclusive" (so networkado pro dono) — pra inimigo o
//      valor fica velho/zero e cai fora pelo filtro de faixa.
//   2. deploy: m_nDeployTick (C_CSWeaponBase) + VData m_flDeployDuration; se o tick
//      nao vier, a troca do m_hActiveWeapon vista por nos marca o inicio.
//   3. tiro: m_fLastShotTime (C_CSWeaponBase) + VData m_flCycleTime[0]; se nao vier,
//      queda do m_iClip1 marca o tiro.
//   4. reload: m_bInReload; a duracao e aprendida por item def (1o reload usa 2.5 s).
// O restante final e o MAIOR entre as fontes; a barra normaliza pelo maior
// restante visto desde que ficou ocupada (pico), entao vai de 0 a 1 sem saber
// a duracao exata do evento.
namespace features::esp::readiness {

	// Leituras de um frame. Tempos absolutos no relogio do global vars (curtime);
	// valor < 0 = campo ausente / nao networkado.
	struct input
	{
		float now{ -1.0f };
		std::uintptr_t weapon{};
		std::uint16_t def_index{};
		float next_attack{ -1.0f };
		float deploy_start{ -1.0f };
		float deploy_duration{};
		float last_shot{ -1.0f };
		float cycle_time{};
		int clip{ -1 };
		bool in_reload{};
	};

	struct output
	{
		bool busy{};			// ainda nao pode atirar
		float ready{ 1.0f };	// 0 = acabou de ocupar, 1 = pronta
		float remaining{};		// segundos
	};

	inline constexpr float k_min_event{ 0.25f };	// cadencia de rifle automatico nao vira barra
	inline constexpr float k_max_event{ 6.0f };		// nada legitimo passa disso (filtra lixo/velho)
	inline constexpr float k_default_reload{ 2.5f };
	inline constexpr float k_default_deploy{ 1.0f };
	inline constexpr float k_reload_floor{ 0.05f };	// estimativa venceu mas o flag segue true

	// Duracao de reload aprendida por item def. Compartilhada entre jogadores.
	using reload_table = std::unordered_map<std::uint16_t, float>;

	class tracker
	{
		std::uintptr_t weapon_{};
		int clip_{ -1 };
		float switch_time_{ -1.0f };
		float shot_time_{ -1.0f };
		float seen_shot_{ -1.0f };
		float reload_start_{ -1.0f };
		float peak_{};
		bool reloading_{};
		bool busy_{};
		bool net_shot_{};	// m_fLastShotTime ja mudou alguma vez: e networkado, ignora o clip

		static bool finite( float v ) { return std::isfinite( v ); }

	public:
		void reset( )
		{
			*this = tracker{};
		}

		output update( const input& in, reload_table& reloads )
		{
			if ( !finite( in.now ) || in.now <= 0.0f || !in.weapon )
			{
				reset( );
				return {};
			}
			const auto now = in.now;

			if ( in.weapon != weapon_ )
			{
				// 1a vez que vemos o jogador nao e troca de arma.
				switch_time_ = weapon_ ? now : -1.0f;
				weapon_ = in.weapon;
				clip_ = in.clip;
				shot_time_ = -1.0f;
				seen_shot_ = in.last_shot;
				reloading_ = false;
				reload_start_ = -1.0f;
			}

			auto remaining = 0.0f;
			const auto consider = [ &remaining ]( float r )
				{
					if ( finite( r ) && r > 0.0f && r <= k_max_event )
						remaining = std::max( remaining, r );
				};

			// 1. proximo ataque networkado
			if ( in.next_attack > 0.0f )
				consider( in.next_attack - now );

			// 2. deploy
			const auto deploy = ( in.deploy_duration > 0.05f && in.deploy_duration < k_max_event ) ? in.deploy_duration : k_default_deploy;
			const auto since_deploy = now - in.deploy_start;
			if ( in.deploy_start > 0.0f && since_deploy >= -0.25f && since_deploy < k_max_event )
				consider( in.deploy_start + deploy - now );
			else if ( switch_time_ >= 0.0f )
				consider( switch_time_ + deploy - now );

			// 3. tiro
			if ( in.last_shot > 0.0f && in.last_shot != seen_shot_ )
			{
				if ( seen_shot_ >= 0.0f )
					net_shot_ = true;
				seen_shot_ = in.last_shot;
				if ( now - in.last_shot >= -0.25f && now - in.last_shot < k_max_event )
					shot_time_ = in.last_shot;
			}
			else if ( !net_shot_ && !in.in_reload && in.clip >= 0 && clip_ >= 0 && in.clip < clip_ )
			{
				shot_time_ = now;
			}
			if ( shot_time_ >= 0.0f && in.cycle_time >= k_min_event && in.cycle_time < k_max_event )
				consider( shot_time_ + in.cycle_time - now );

			// 4. reload
			if ( in.in_reload && !reloading_ )
			{
				reloading_ = true;
				reload_start_ = now;
			}
			else if ( !in.in_reload && reloading_ )
			{
				const auto took = now - reload_start_;
				if ( in.def_index && took >= 0.3f && took <= k_max_event )
					reloads[ in.def_index ] = took;
				reloading_ = false;
			}
			if ( reloading_ )
			{
				if ( now - reload_start_ > k_max_event )
					reloading_ = false;	// flag preso: desiste
				else
				{
					const auto it = reloads.find( in.def_index );
					const auto expected = it != reloads.end( ) ? it->second : k_default_reload;
					consider( std::max( reload_start_ + expected - now, k_reload_floor ) );
				}
			}

			clip_ = in.clip;

			// Normaliza pelo pico. Evento curto (cadencia de automatica) nao acende.
			if ( remaining > 0.0f && ( busy_ || remaining >= k_min_event ) )
			{
				peak_ = busy_ ? std::max( peak_, remaining ) : remaining;
				busy_ = true;
				return { true, std::clamp( 1.0f - remaining / peak_, 0.0f, 1.0f ), remaining };
			}

			busy_ = false;
			peak_ = 0.0f;
			return {};
		}
	};

	// Fade da barra (thread de render). Some com fade quando fica pronta.
	struct fade
	{
		float alpha{};
		float shown{ 1.0f };

		void step( bool busy, float ready, float dt )
		{
			dt = std::clamp( dt, 0.0f, 0.1f );
			const auto was_hidden = alpha <= 0.0f;
			alpha = busy ? std::min( 1.0f, alpha + dt / 0.12f ) : std::max( 0.0f, alpha - dt / 0.35f );
			// Ao terminar a barra completa antes de sumir.
			const auto target = busy ? ready : 1.0f;
			if ( busy && was_hidden )
				shown = target;	// acabou de aparecer: sem animar de 1 pra 0
			else
				shown += ( target - shown ) * ( 1.0f - std::exp( -20.0f * dt ) );
			shown = std::clamp( shown, 0.0f, 1.0f );
		}
	};

} // namespace features::esp::readiness
