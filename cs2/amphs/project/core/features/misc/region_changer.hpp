#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Region changer: o matchmaking do CS2 escolhe o datacenter pelo ping que o
// cliente mede ate os relays SDR da Valve. Bloqueando no firewall do Windows
// os relays das regioes indesejadas, elas ficam "inalcancaveis" e o MM so
// acha partida nas que sobraram.
//
// - lista de relays: api.steampowered.com ISteamApps/GetSDRConfig (appid 730)
// - estado: lido do registro do firewall (legivel sem admin) — as regras
//   sobrevivem ao jogo, o firewall e a fonte da verdade
// - escrita: netsh via cmd elevado (runas => um prompt UAC por apply)
// - ping: ISteamNetworkingUtils (steamnetworkingsockets.dll) do proprio jogo
//
// Tudo roda numa thread propria; o menu so le snapshots.
namespace features::misc::region_changer {

	enum class state { idle, loading, ready, applying, failed };

	struct region
	{
		std::string key{};                 // slug do nome da regra (amphs_region_<key>)
		std::string label{};               // "Frankfurt (Germany)"
		std::vector<std::string> codes{};  // pops SDR agrupados (fra, dfra, ...)
		std::vector<std::string> ips{};
		int ping{ -1 };                    // ms, -1 = desconhecido
		bool blocked{};
	};

	struct snapshot
	{
		state status{ state::idle };
		std::string message{};
		std::vector<region> regions{};
		std::uint64_t list_version{};      // muda quando a lista/bloqueios mudam
		std::uint64_t ping_version{};      // muda quando so os pings mudam
		bool ping_available{};
	};

	// Busca a config SDR (se ainda nao tem) e rele as regras do firewall.
	void request_refresh( bool refetch = false );
	// Bloqueia toda regiao cujo allowed[i] == false (indices do snapshot atual).
	void apply( const std::vector<bool>& allowed );
	void unblock_all( );

	[[nodiscard]] snapshot get( );
	[[nodiscard]] std::uint64_t version( );   // list_version + ping_version, barato

	void shutdown( );
}
