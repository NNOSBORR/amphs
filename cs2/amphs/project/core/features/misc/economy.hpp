#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace xdraw { struct draw_list; }

// Enemy economy (misc > hud > economy): widget de HUD com o dinheiro do time
// inimigo (e opcionalmente do seu) e a previsao da compra da proxima rodada.
//
//  - economy.cpp          coleta (so na DLL): controllers, pawns, game rules, convars
//  - economy.overlay.cpp  desenho (DLL + AmphsPreview, que usa um snapshot falso)
//
// Regras de dinheiro (CS2 competitivo/premier, gamemode_competitive.cfg):
//  loss bonus = cash_team_loser_bonus + cash_team_loser_bonus_consecutive_rounds
//  * clamp(L, 0, 4), com L = m_iNumConsecutive*Loses ANTES do resultado da
//  rodada. mp_starting_losses 1 => perder a pistol paga 1900. Vitoria baixa o
//  contador em 1 (nao zera); derrota sobe 1. Teto 1400 + 4*500 = 3400.
namespace features::misc::economy {

	// leitura da rodada em que os numeros valem
	enum class phase : std::uint8_t
	{
		buy,     // freeze/buy time: o que eles TEM agora (dinheiro + equipamento)
		live,    // rodada rolando: dois cenarios (ganhou / perdeu)
		over,    // rodada acabou: premio ja caiu na conta, mostra a proxima
	};

	enum class buy_class : std::uint8_t
	{
		eco,
		force,
		half,     // metade do time compra cheio, o resto salva
		full,
		pistol,   // proxima rodada abre o tempo (meio-tempo / prorrogacao zera o caixa)
	};

	struct player
	{
		std::string name{};
		std::string weapon{};       // "ak47", "awp"... (nome do svg em icons/equipment); vazio = so faca
		int weapon_type{ -1 };      // CSWeaponType: 1 pistola, 2 smg, 3 rifle, 4 shotgun, 5 sniper, 6 mg
		int money{};                // m_iAccount
		int equipment{};            // valor do que carrega (pawn ou soma de m_nPrice)
		int next_win{};             // caixa minimo garantido na proxima rodada se o time ganhar
		int next_lose{};            // ... se o time perder
		bool alive{};
		bool local{};
	};

	struct team
	{
		int side{};                 // 2 = T, 3 = CT
		int loss_counter{};         // m_iNumConsecutive*Loses
		int loss_bonus{};           // quanto cada um ganha se perder esta rodada
		int total{};                // soma do caixa
		int average{};              // media do caixa
		int power_now{};            // media de (caixa + equipamento de quem esta vivo)
		int power_win{};            // media prevista se ganhar (caixa + arma salva)
		int power_lose{};           // ... se perder
		buy_class now{};
		buy_class win{};
		buy_class lose{};
		std::vector<player> players{};
	};

	struct snapshot
	{
		bool valid{};
		bool sample{};              // dados falsos (menu aberto fora de partida / preview)
		phase stage{ phase::buy };
		bool buy_time{};
		bool next_reset{};          // a proxima rodada zera o caixa (meio-tempo / OT)
		int reset_money{};          // caixa da proxima rodada quando next_reset
		int round{};                // rodada atual (1-based)
		team enemy{};
		team ally{};
	};

	// coleta (economy.cpp, so DLL). Barata: refaz no maximo a cada 100 ms.
	[[nodiscard]] snapshot gather( );
	void reset( );

	// classificacao pura (usada pela coleta e pelo exemplo do preview)
	[[nodiscard]] buy_class classify( const std::vector<int>& power, int side, int full_threshold, int eco_threshold );
	[[nodiscard]] const char* class_name( buy_class c );

	void on_render( xdraw::draw_list& draw_list );

} // namespace features::misc::economy
