#pragma once
#include <functional>
#include <vector>

#include <core/features/esp/fire_contour.hpp>

// Fogo previsto do molotov/incendiary: replica aproximada do espalhamento do
// CInferno do servidor (o neverwin faz o mesmo em sub_18023C710/sub_18023CCF0).
// O servidor sorteia a direcao de cada chama, entao isto e a AREA PROVAVEL:
// raiz no ponto de queda, filhos em leque com vies na direcao da velocidade,
// cada chama assentada no chao por trace, ate inferno_max_flames / max_range /
// inferno_child_spawn_max_depth. Chama em smoke aberta apaga.
namespace features::esp::inferno_predict {

	struct impact
	{
		math::vector3 position{};
		math::vector3 velocity{};   // da granada na hora da queda (vies do leque)
		bool on_surface{};          // false = estourou no ar (procura chao embaixo)
		bool incendiary{};          // inferno_max_range_ct
	};

	// in_smoke: ponto dentro de smoke aberta (fogo apaga ali)
	[[nodiscard]] std::vector<fire_contour::cell> simulate( const impact& in, std::uintptr_t ignore,
		const std::function<bool( const math::vector3& )>& in_smoke );

} // namespace features::esp::inferno_predict
