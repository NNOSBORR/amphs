#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace xdraw { struct draw_list; }

// Performance mode (misc > other > performance). Duas metades:
//  A) custo do proprio amphs: medidor por hook (cost_scope) + desligar o que
//     e caro e so cosmetico (postfx, weather/sky objects);
//  B) custo do jogo: convars de cliente (checadas em runtime: nao-cheat,
//     nao-replicada, tipo numerico) com save/restore, + prioridade/timer.
// Preset 0 (off) = nada muda: nenhum convar e sequer procurado.
namespace features::misc::performance {

	// Onde o tempo do amphs foi gasto. "world" e "chams" rodam nas worker
	// threads do render, entao a soma pode passar do tempo de parede.
	enum class bucket : std::uint8_t { overlay, game, world, chams, count };

	namespace detail {

		inline std::atomic<bool> g_measuring{ false };
		inline std::array<std::atomic<std::uint64_t>, static_cast< std::size_t >( bucket::count )> g_cost_ns{};

		[[nodiscard]] inline std::int64_t now_ns( ) noexcept
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		}

	} // namespace detail

	// Mede o tempo gasto no NOSSO codigo de um hook. pause( ) antes de chamar
	// o original (o tempo do jogo nao e nosso), resume( ) depois. Desligado
	// ("show amphs cost" off) custa um load relaxed e nada mais.
	class cost_scope
	{
	public:
		explicit cost_scope( bucket b ) noexcept
			: m_bucket{ b }, m_on{ detail::g_measuring.load( std::memory_order_relaxed ) }
		{
			if ( m_on ) m_start = detail::now_ns( );
		}

		cost_scope( const cost_scope& ) = delete;
		cost_scope& operator=( const cost_scope& ) = delete;

		~cost_scope( ) { pause( ); }

		void pause( ) noexcept
		{
			if ( !m_on || !m_start ) return;
			const auto elapsed = detail::now_ns( ) - m_start;
			m_start = 0;
			if ( elapsed > 0 )
				detail::g_cost_ns[ static_cast< std::size_t >( m_bucket ) ].fetch_add(
					static_cast< std::uint64_t >( elapsed ), std::memory_order_relaxed );
		}

		void resume( ) noexcept
		{
			if ( m_on && !m_start ) m_start = detail::now_ns( );
		}

	private:
		std::int64_t m_start{};
		bucket m_bucket;
		bool m_on;
	};

	enum preset : int { off = 0, balanced = 1, max_fps = 2, custom = 3 };

	// Consultas baratas (um load atomico) para os pontos de hook.
	[[nodiscard]] bool postfx_disabled( ) noexcept;
	[[nodiscard]] bool world_fx_paused( ) noexcept;
	[[nodiscard]] bool decals_disabled( ) noexcept;

	// Thread do Present: amostra de frametime, colhe os custos, recalcula stats.
	void on_present_begin( );
	// Thread do jogo (FSN stage 7, sem gate de local): convars + windows.
	void on_frame_stage( );
	// Overlay opcional na tela (camada de baixo, junto do ESP).
	void on_render( xdraw::draw_list& draw_list );
	// Unload: devolve todo convar/prioridade/timer que tocamos.
	void shutdown( );

	struct readout
	{
		bool valid{};
		float fps{};
		float avg_ms{};
		float low1_fps{};
		float worst_ms{};
		// ms por frame gastos no amphs (so com "show amphs cost")
		bool cost_valid{};
		std::array<float, static_cast< std::size_t >( bucket::count )> cost_ms{};
		// estado dos convars do lado B
		int convars_applied{};
		int convars_blocked{};
		int convars_missing{};
	};

	// Thread do Present (o menu desenha dentro do Present).
	[[nodiscard]] readout get_readout( );

	// Menu: escreve nos toggles do custom o que o preset liga (custom parte
	// do preset escolhido). Nao mexe em prioridade/timer (sempre opt-in).
	void seed_toggles_from_preset( int preset_index );
	// true se os toggles do custom ja batem com o preset.
	[[nodiscard]] bool toggles_match_preset( int preset_index );

} // namespace features::misc::performance
