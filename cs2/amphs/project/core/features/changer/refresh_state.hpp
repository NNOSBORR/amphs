#pragma once

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace features::changer {

	// Quem abriu a janela de espera do preview 3D (mark_update_pending). Contado
	// por fonte no relatorio do preview: marcar todo frame = spinner eterno.
	enum class update_source : std::uint8_t { guns, knives, gloves, count };

	// ─── equip no loadout = material das armas regenerado ────────────────────
	// O equip nativo (Add item, troca no inventario do jogo, restauracao) notifica
	// a mudanca de loadout (manager vfunc 78, client+0x83a770 no build 10-14) e o
	// jogo regenera o composite das armas do jogador. Nas carimbadas com faux id
	// isso devolve a pintura default SEM mexer em campo nenhum — a skin "some"
	// e nenhuma guarda percebe. guns/knives/gloves remontam uma vez depois.
	inline std::atomic<std::uint32_t> g_loadout_epoch{};
	inline std::atomic<std::chrono::steady_clock::rep> g_loadout_changed_at{};

	inline void note_loadout_change( )
	{
		g_loadout_changed_at.store( std::chrono::steady_clock::now( ).time_since_epoch( ).count( ) );
		g_loadout_epoch.fetch_add( 1 );
	}

	// Rajada de equips (Add item = SOCreated + equip CT + equip T, ~12 ms) vira
	// 1 refresh. Faca/luva remontam na hora E no refresh: 400 ms entre os dois
	// (rebuild encadeado com o anterior montando = cinza). Armas adiam o rebuild
	// imediato enquanto ha mudanca pendente e usam a espera curta: a skin
	// aparecia ~1 s depois do clique (10-21).
	inline constexpr auto k_loadout_debounce = std::chrono::milliseconds( 400 );
	inline constexpr auto k_loadout_debounce_guns = std::chrono::milliseconds( 150 );

	// Mudanca de loadout ainda nao consumida por esse dono.
	inline bool loadout_change_pending( std::uint32_t seen )
	{
		return g_loadout_epoch.load( ) != seen;
	}

	// true uma vez por rajada de equips, `debounce` depois do ultimo.
	inline bool loadout_refresh_due( std::uint32_t& seen, std::chrono::milliseconds debounce = k_loadout_debounce )
	{
		const auto epoch = g_loadout_epoch.load( );
		if ( epoch == seen )
		{
			return false;
		}

		const std::chrono::steady_clock::time_point at{ std::chrono::steady_clock::duration{ g_loadout_changed_at.load( ) } };
		if ( std::chrono::steady_clock::now( ) - at < debounce )
		{
			return false;
		}

		seen = epoch;
		return true;
	}

	// A pawn address can survive respawn and team changes. A failed spawn read
	// must not create a new life every frame or cancel a pending application.
	class life_state
	{
	public:
		bool observe( std::uintptr_t pawn, int team, std::optional<float> spawn )
		{
			if ( spawn && !std::isfinite( *spawn ) ) spawn.reset( );
			const bool identity_changed = pawn != m_pawn || team != m_team;
			const bool changed = identity_changed || ( spawn && m_spawn && *spawn != *m_spawn );
			if ( identity_changed ) m_spawn.reset( );
			m_pawn = pawn;
			m_team = team;
			if ( spawn ) m_spawn = spawn;
			m_pending |= changed;
			return changed;
		}

		bool pending( ) const { return m_pending; }
		void acknowledge( ) { m_pending = false; }
		void reset( ) { *this = {}; }

	private:
		std::uintptr_t m_pawn{};
		int m_team{};
		std::optional<float> m_spawn{};
		bool m_pending{};
	};

	struct material_refresh
	{
		using clock = std::chrono::steady_clock;
		clock::time_point last{};
		bool applied{};
		bool pending{};

		bool request( clock::time_point now, bool material_changed, bool fields_changed, std::chrono::milliseconds repair_interval = std::chrono::milliseconds( 300 ) )
		{
			pending |= material_changed || fields_changed;
			return pending && ( material_changed || !applied || now - last >= repair_interval );
		}

		void complete( clock::time_point now )
		{
			last = now;
			applied = true;
			pending = false;
		}
	};

} // namespace features::changer
