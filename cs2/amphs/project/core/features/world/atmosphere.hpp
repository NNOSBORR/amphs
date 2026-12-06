#pragma once
#include <array>

// Atmosphere presets (world > scene, combo "atmosphere"). Nao tem render
// proprio: escreve de uma vez os settings que ja existem (skybox, cor do ceu e
// do mundo, lighting, sol, time of day, exposure, fog, particulas de clima,
// chao molhado/neve, bloom e postfx) — o usuario ajusta o que quiser depois.
//
// Antes de cada preset, tudo que algum preset mexe volta pra uma base neutra
// (toggles off), entao trocar de preset nunca herda sobra do anterior. O
// estado de antes do PRIMEIRO preset da sessao fica num snapshot em memoria:
// "off" restaura ele. Depois de reiniciar (config salva com preset), "off"
// so aplica a base neutra = mapa vanilla.
//
// Thread do menu (mesmo lugar do preset do sky objects).
namespace features::world::atmosphere {

    // Mesma ordem do combo e do valor salvo em "scene.atmosphere". So APPEND.
    enum id : int { off, silent_hill, real_night, storm, halloween, christmas, neon, apocalypse,
                    golden_hour, sandstorm, toxic, blood_moon, blizzard, noir, spring, underwater, summer_night, k_count };

    inline constexpr std::array<const char*, k_count> names{
        "off", "silent hill", "real night", "storm", "halloween", "christmas", "neon", "apocalypse",
        "golden hour", "sandstorm", "toxic", "blood moon", "blizzard", "noir", "spring", "underwater", "summer night",
    };

    // Aplica `preset` (off = desfaz). Idempotente: mesmo preset de novo nao
    // reescreve nada (o combo devolve true por varios frames ao fechar).
    void apply( int preset );

} // namespace features::world::atmosphere
