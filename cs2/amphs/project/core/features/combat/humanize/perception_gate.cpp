#include <pch/pch.hpp>
#include <utilities/random/random.hpp>
#include <utilities/cstypes.hpp>
#include "perception_gate.hpp"
#include "session_state.hpp"

namespace features::combat::humanize::perception {

	namespace {

		struct slot
		{
			event   ev{};
			bool    occupied{};
			bool    perceived{};   // ja migrou de "em espera" pra "disponivel"
		};

		struct state_t
		{
			std::array<slot, k_queue_capacity> pool{};
			// buffer de retorno para drain_ready (reutilizado por chamada)
			std::array<event, 32> ready_scratch{};
			int   ready_count{};
			int   last_drain_tick{ -1 };
		};

		state_t& s( )
		{
			static state_t v{};
			return v;
		}

		// Max latencia que um estimulo pode ficar na fila antes de ser descartado.
		// 2s = humano "esqueceu". Alvo que apareceu e sumiu nao vira acao futura.
		constexpr float k_max_latency_s = 2.0f;

		// Converte um RT em ms (vindo do log-normal) em ticks.
		int ms_to_ticks( float ms )
		{
			const auto s_val = ms * 0.001f;
			return static_cast< int >( std::ceil( s_val / cstypes::tick_interval ) );
		}

		float sample_lognormal_ms( float mean_ms, float sigma )
		{
			// Media da LogN( mu, sigma ) = exp( mu + sigma^2 / 2 ).
			// Pra entregar media == mean_ms, mu = ln(mean) - sigma^2/2.
			const auto m = std::max( mean_ms, 20.0f );
			const auto sg = std::clamp( sigma, 0.1f, 1.2f );
			const auto mu = std::log( m ) - 0.5f * sg * sg;
			const auto z  = random::normal( 0.0f, 1.0f );
			const auto x  = std::exp( mu + sg * z );
			// clamp absurdos (p99 ~ 4x media)
			return std::clamp( x, m * 0.25f, m * 4.5f );
		}

		int find_slot( stimulus_kind kind, int entity_index )
		{
			auto& st = s( );
			for ( auto i = 0; i < k_queue_capacity; ++i )
			{
				const auto& sl = st.pool[ i ];
				if ( sl.occupied && sl.ev.kind == kind && sl.ev.entity_index == entity_index )
					return i;
			}
			return -1;
		}

		int alloc_slot( )
		{
			auto& st = s( );
			for ( auto i = 0; i < k_queue_capacity; ++i )
			{
				if ( !st.pool[ i ].occupied )
					return i;
			}
			// Pool cheio: sobrescreve o mais velho perceivido (ja consumido ou
			// esperando ha mais tempo). Evita derrubar algo que ainda esta
			// aguardando release.
			auto oldest_idx = -1;
			auto oldest_tick = INT_MAX;
			for ( auto i = 0; i < k_queue_capacity; ++i )
			{
				const auto& sl = st.pool[ i ];
				if ( sl.perceived && sl.ev.source_tick < oldest_tick )
				{
					oldest_idx = i;
					oldest_tick = sl.ev.source_tick;
				}
			}
			return oldest_idx; // -1 se nao achou (caminho raro)
		}

	} // namespace

	void submit( stimulus_kind kind, int entity_index, int current_tick, float fov_angle_deg,
	             float flash_amount_0_1, bool holding_angle )
	{
		if ( kind >= stimulus_kind::kind_count )
			return;

		// Dedup: ja existe o mesmo (entity, kind) na fila -> ignora. Nao
		// resetamos o relogio: humano nao "reseta a atencao" ao ver o mesmo
		// cara em dois ticks seguidos.
		if ( find_slot( kind, entity_index ) >= 0 )
			return;

		const auto& sp = session::current_params( );

		const auto fov_penalty     = 1.0f + 0.012f * std::clamp( fov_angle_deg, 0.0f, 90.0f );
		const auto flash_penalty   = 1.0f + 2.5f * std::clamp( flash_amount_0_1, 0.0f, 1.0f );
		const auto context_penalty = holding_angle ? 0.70f : 1.0f;

		const auto mean_ms = sp.rt_mean_ms * fov_penalty * flash_penalty * context_penalty;
		const auto delay_ms = sample_lognormal_ms( mean_ms, sp.rt_sigma );
		const auto delay_ticks = ms_to_ticks( delay_ms );

		const auto idx = alloc_slot( );
		if ( idx < 0 )
			return;

		auto& sl = s( ).pool[ idx ];
		sl.ev.kind = kind;
		sl.ev.entity_index = entity_index;
		sl.ev.source_tick = current_tick;
		sl.ev.release_tick = current_tick + delay_ticks;
		sl.ev.fov_angle_deg = fov_angle_deg;
		sl.occupied = true;
		sl.perceived = false;
	}

	void expire_and_promote( int current_tick )
	{
		auto& st = s( );
		const auto max_age_ticks = static_cast< int >( k_max_latency_s / cstypes::tick_interval );

		for ( auto& sl : st.pool )
		{
			if ( !sl.occupied )
				continue;

			// expira estimulo que passou do limite sem ser consumido
			if ( current_tick - sl.ev.source_tick > max_age_ticks )
			{
				sl = {};
				continue;
			}

			// promove: estava esperando, chegou a hora
			if ( !sl.perceived && current_tick >= sl.ev.release_tick )
			{
				sl.perceived = true;
			}
		}
	}

	std::span< const event > drain_ready( int current_tick )
	{
		auto& st = s( );

		// um drain por tick: chamadas repetidas no mesmo tick devolvem [] (nao
		// re-entregar o mesmo evento pra duas features)
		if ( current_tick == st.last_drain_tick )
		{
			return std::span< const event >{ st.ready_scratch.data( ), 0 };
		}
		st.last_drain_tick = current_tick;

		st.ready_count = 0;

		for ( auto& sl : st.pool )
		{
			if ( !sl.occupied || !sl.perceived )
				continue;

			if ( st.ready_count >= static_cast< int >( st.ready_scratch.size( ) ) )
				break;

			st.ready_scratch[ st.ready_count++ ] = sl.ev;
			// mantem o slot ocupado + perceived = true: is_perceived() continua
			// devolvendo true pros proximos ticks ate o estimulo expirar.
		}

		return std::span< const event >{ st.ready_scratch.data( ), static_cast< size_t >( st.ready_count ) };
	}

	bool is_perceived( stimulus_kind kind, int entity_index )
	{
		const auto idx = find_slot( kind, entity_index );
		if ( idx < 0 )
			return false;
		return s( ).pool[ idx ].perceived;
	}

	void flush( )
	{
		s( ) = {};
	}

} // namespace features::combat::humanize::perception
