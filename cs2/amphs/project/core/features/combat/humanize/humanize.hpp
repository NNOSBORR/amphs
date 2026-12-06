#pragma once

// Camada de humanizacao do combat. Objetivo: tirar as assinaturas estaticas
// que a VACNet (ML comportamental) marca:
//   - RT fixo e constante     -> session_state entrega mean/sigma por fase
//   - "reage ao dado, nao ao pixel" -> perception_gate atrasa estimulos ate
//                                     o cheat ter o que um humano teria visto
//   - curva de aim perfeitamente retinua ou com ruido gaussiano trivial
//                             -> aim_physics faz oscilador amortecido com
//                                overshoot, tremor e perfil minimum-jerk
//
// Tudo e OPT-IN: com os toggles do menu desligados, o pipeline cai pros
// caminhos antigos (zero mudanca de feel pra quem nao migrou).

#include "session_state.hpp"
#include "perception_gate.hpp"
#include "aim_physics.hpp"

namespace features::combat::humanize {

	// chamado uma unica vez no attach (features/features.cpp ou similar).
	void initialize( );

	// chamado 1x no inicio de cada create_move do legit (antes do aim/trigger).
	// atualiza o session_state e expira estimulos velhos do perception_gate.
	// O smooth do aim_physics vem do apply_aimbot (aim::set_user_smooth).
	void begin_cmd( int current_tick, float current_time_s );

	// chamado 1x no fim do create_move. hoje serve so pra telemetria interna.
	void end_cmd( );

	// handle de leitura "um numero". Features usam isto em vez de ler
	// session_state::current_params() direto, pra permitir override por settings.
	struct resolved_params
	{
		float rt_mean_ms;
		float rt_sigma;
		float aim_variance_mul;
		float overshoot_mul;
		float miss_bias;
	};

	[[nodiscard]] resolved_params resolve_params( );

} // namespace features::combat::humanize
