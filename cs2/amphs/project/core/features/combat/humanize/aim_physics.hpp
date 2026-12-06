#pragma once

// Fisica da mira: substitui o smooth gaussiano por um modelo com overshoot,
// correcao e tremor. Pensado pra ser plugavel - cada aim mantem o proprio
// `state` e chama step() a cada create_move.
//
// - Flick (distancia >= flick_threshold_deg): perfil minimum-jerk de 5a ordem,
//   duracao sqrt(distancia) (lei de Fitts), overshoot ~1.08 +- 0.04.
// - Tracking (<flick_threshold_deg): P-controller com Kp ruidoso, saida
//   limitada por aceleracao maxima humana.
// - Settle tremor: senoide 2-8Hz com envelope AR(1).

namespace features::combat::humanize::aim {

	struct state
	{
		float velocity_x{ 0.0f };     // graus/s (eixo X do yaw)
		float velocity_y{ 0.0f };     // graus/s (eixo Y do pitch)
		float tremor_phase{ 0.0f };
		float tremor_env{ 0.0f };     // envelope AR(1) do tremor
		float flick_t{ 0.0f };        // progresso 0..1 do flick atual
		float flick_duration_s{ 0.0f };
		float flick_start_dist{ 0.0f };
		float flick_start_x{ 0.0f };  // posicao inicial no momento do flick
		float flick_start_y{ 0.0f };
		bool  in_flick{ false };
		float last_dt_s{ 0.015625f };
	};

	struct step_result
	{
		float next_yaw;              // view angle Y absoluto
		float next_pitch;            // view angle X absoluto
		bool  overshot;              // trajetoria passou do alvo (gating opcional)
		bool  settled;               // dentro de 0.05 graus do alvo
	};

	// configuracoes do modelo. carregadas do settings uma vez.
	struct config
	{
		float flick_threshold_deg{ 8.0f };
		float overshoot_mul{ 1.0f };
		float tremor_mul{ 1.0f };
		float max_accel_deg_s2{ 8000.0f };
		float tracking_kp{ 35.0f };          // mais alto = chega no alvo mais rapido
		// multiplica a duracao do flick (controle de "velocidade do aim")
		float flick_duration_mul{ 1.0f };
		// `config.smooth` do legit (1..100) / 10 vira multiplicador aqui. Divide
		// o Kp do tracking e (raiz) alonga o flick. Preenchido por set_user_smooth.
		float user_smooth_mul{ 1.0f };
	};

	void set_config( const config& cfg );
	[[nodiscard]] const config& get_config( );

	// Atalho: ajusta so o user_smooth_mul (smooth/10, 0.3..10) sem reescrever o resto.
	// Chamado por apply_aimbot a cada tick com o smooth do config efetivo.
	void set_user_smooth( int legit_smooth_1_100 );

	// Um passo. `current` = view angles atuais (pitch, yaw). `target` = alvo.
	// `distance_deg` = distancia angular ao alvo (pre-calculada pelo chamador
	// pra evitar wrap duplo). `dt_s` = tempo desde o ultimo step.
	step_result step( state& st,
	                  float current_pitch, float current_yaw,
	                  float target_pitch,  float target_yaw,
	                  float distance_deg,  float dt_s );

	// Util: perfil minimum-jerk de 5a ordem (0..1).
	[[nodiscard]] float min_jerk_profile( float t );

	// Util: duracao estimada do flick em segundos pela lei de Fitts.
	[[nodiscard]] float estimate_flick_duration( float distance_deg );

} // namespace features::combat::humanize::aim
