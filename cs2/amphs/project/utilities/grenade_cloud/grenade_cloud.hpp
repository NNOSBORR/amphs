#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Biblioteca de lineups do grenade helper em amphs.club/api/grenades.php
// (misc > grenades, aba "public"). Mesmo molde do movement_cloud: toda chamada
// enfileira trabalho numa thread, o menu le um snapshot copiado sob lock.
// Lineup e dado (posicao/angulo), nao codigo: publico entra sem revisao.
namespace grenade_cloud {

	struct item
	{
		int id{};                 // remoto
		std::string local_id{};   // lineup::id do dono (liga a copia local com a publicada)
		std::string name{};
		std::string desc{};
		std::string author{};
		std::string map{};
		int type{};               // grenade_helper::nade
		float stand[ 3 ]{};
		float land[ 3 ]{};
		float pitch{};
		float yaw{};
		bool has_land{};
		bool jump{};
		int jump_delay_ticks{};
		bool crouch{};
		bool manual{};
		int strength{};           // grenade_helper::strength
		float power_fraction{ -1.0f }; // carga exata (0..1); -1 = usa strength
		int run_ticks{};
		int strafe{};             // -1/0/1, so quando run_ticks > 0
		bool is_public{};
		bool owned{};
		int downloads{};
	};

	struct snapshot
	{
		std::string map{};
		std::vector<item> public_items{};
		std::vector<item> mine{};
		std::string status{};
		bool busy{};
		bool signed_in{};
	};

	[[nodiscard]] snapshot get( );

	// lista os publicos do mapa (+ os seus, se houver token do loader)
	void refresh( std::string map, std::string search = {} );
	// cria ou atualiza (pela local_id) e define a visibilidade
	void publish( item lineup, bool is_public );
	void set_public( int id, bool is_public );
	void remove( int id );
	// conta um download (botao "add" da aba public)
	void count_download( int id );

} // namespace grenade_cloud
