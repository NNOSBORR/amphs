#pragma once

// Humanizer (2026-11-10): popup "Humanizer" do card AIMBOT (menu.humanizer.cpp).
// Cada alvo vira um MOVIMENTO PLANEJADO em vez de um passo fixo por tick:
//   - Curve: progresso x tempo e uma cubic-bezier (x1,y1,x2,y2) editavel; o
//     tempo do movimento sai da lei de Fitts (ou da calibracao do usuario).
//   - Trajectory: arco lateral (desvio da reta), ponto de chegada (passa ou
//     falta do alvo) e uma correcao curta depois de chegar fora.
//   - Noise: tremor da mao (senoide com envelope AR(1)) e trancos esporadicos.
//   - Calibration: 24 flicks do usuario na janela de calibracao -> curva media,
//     tempo por distancia (Fitts), overshoot, arco, tremor e sub-movimentos.
// Matematica pura (sem jogo): linka no AmphsPreview pra desenhar os graficos.
// O passo usa "fracao do que falta" (igual o aim_physics): mouse do usuario e
// alvo andando entram no restante e o movimento continua convergindo.

#include <core/settings.hpp>

namespace features::combat::humanize::humanizer {

	struct bezier
	{
		float x1{}, y1{}, x2{ 1.0f }, y2{ 1.0f };
	};

	// ponto da curva no parametro u (0..1); P0 = (0,0), P3 = (1,1)
	void bezier_point( const bezier& b, float u, float& x, float& y );
	// progresso no tempo t (0..1): resolve x(u) = t e devolve y(u)
	[[nodiscard]] float bezier_eval( const bezier& b, float t );

	struct preset
	{
		const char* name;
		bezier curve;
	};
	inline constexpr int k_preset_count = 7;
	// 0 = custom (usa a curva salva no grupo)
	extern const preset k_presets[ k_preset_count ];
	extern const char* const k_preset_names[ k_preset_count ];
	extern const char* const k_side_names[ 3 ];

	[[nodiscard]] bezier group_curve( const settings::combat::legitbot::weapon_group& g );
	[[nodiscard]] bezier calibrated_curve( const settings::combat::legitbot::weapon_group& g );

	// Valores resolvidos (grupo + calibracao + smooth + escopo).
	struct params
	{
		bezier curve{};
		float duration_mul{ 1.0f };
		float curve_threshold{ 2.0f };   // graus
		float switch_threshold{ 4.0f };  // graus (0 = nunca replaneja)
		float arc{ 0.1f };               // fracao da distancia
		float arc_sd{ 0.04f };
		int arc_side{};                  // 0 random, 1 left, 2 right
		float land{ 0.04f };             // fracao (+ passa, - falta)
		float land_sd{ 0.03f };
		float correction_s{ 0.11f };
		float shake_deg{ 0.02f };
		float shake_hz{ 8.0f };
		float jerks_per_s{ 0.6f };
		float jerk_deg{ 0.2f };
		float speed_sd{ 0.12f };
		float track_tau_s{ 0.05f };
		float scope_mul{ 1.0f };         // m_flFOVSensitivityAdjust (1 sem zoom)
		bool calibrated{};
		float cal_a_ms{}, cal_b_ms{};
		float deg_per_px{ 0.022f };      // graus por pixel do cursor (sens * 0.022 * zoom / ponteiro)
	};

	// smooth = slider do card (0..100). deg_per_px ja com o zoom do escopo.
	[[nodiscard]] params resolve( const settings::combat::legitbot::weapon_group& g, int smooth, float deg_per_px, float scope_mul );

	// tempo (s) de um movimento de distance_deg graus
	[[nodiscard]] float move_duration( const params& p, float distance_deg );
	// so a calibracao: tempo (ms) de um flick de distance_deg graus no deg_per_px dado
	[[nodiscard]] float calibrated_ms( float a_ms, float b_ms, float distance_deg, float deg_per_px );

	enum class phase : std::uint8_t { idle, move, correct, track };

	struct state
	{
		phase ph{ phase::idle };
		bool pending_correct{};
		float t{}, dur{}, prev_p{};
		float dir_x{}, dir_y{};      // direcao unitaria (pitch, yaw) do movimento
		float dist0{};
		float arc_amp{};             // graus, com sinal
		float lat_prev{};
		float land{};                // fracao
		float last_tx{}, last_ty{};
		bool has_last{};
		float tvx{}, tvy{};          // velocidade do alvo (graus/s)
		float shake_phase{}, shake_env{ 0.5f }, shake_ox{}, shake_oy{};
		float jerk_t{ -1.0f }, jerk_dur{}, jerk_x{}, jerk_y{}, jerk_prev{};
		std::uint32_t rng{ 0x9E3779B9u };
	};

	void reset( state& st );

	struct step_out
	{
		float pitch{};
		float yaw{};
		phase ph{};
	};
	// view/target em graus (pitch, yaw). dt em segundos.
	[[nodiscard]] step_out step( state& st, const params& p, float view_pitch, float view_yaw, float target_pitch, float target_yaw, float dt );

	// ---- calibracao ----

	struct sample
	{
		float t{};   // s desde o alvo aparecer
		float x{};   // px de tela
		float y{};
	};

	struct move_rec
	{
		float sx{}, sy{};   // cursor quando o alvo apareceu (px de tela)
		float tx{}, ty{};   // centro do alvo
		float click_t{};
		std::vector<sample> samples{};
	};

	struct calibration
	{
		int moves{};
		float a_ms{}, b_ms{};
		bezier curve{};
		float land{}, land_sd{};
		float arc{}, arc_sd{};
		float shake_px{};
		float jerks{};
		float speed_sd{};
	};

	// false = menos de 8 movimentos aproveitaveis
	[[nodiscard]] bool analyze( std::span<const move_rec> moves, calibration& out );
	void store( settings::combat::legitbot::weapon_group& g, const calibration& c );

	// graus por pixel do cursor SEM zoom (legit publica a cada tick; no preview
	// fica o default sens 1.0 / ponteiro 1:1). Usado nas estatisticas do menu.
	void set_deg_per_px_hint( float v );
	[[nodiscard]] float deg_per_px_hint( );
	// velocidade do ponteiro do Windows (SPI_GETMOUSESPEED) em px por count
	[[nodiscard]] float pointer_speed_mul( );

} // namespace features::combat::humanize::humanizer
