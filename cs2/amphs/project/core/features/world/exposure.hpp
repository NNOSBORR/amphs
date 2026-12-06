#pragma once

// Exposure lock (world > scene, "exposure"). O CS2 tem auto-exposicao: quando
// o mundo escurece (time of day night, preset "real night"), o tonemap sobe a
// exposicao sozinho e a cena volta clara e lavada. Aqui o C_PostProcessingVolume
// da camera ganha m_bExposureControl com min = max = base * fator, entao a
// exposicao fica travada e escurecer o mundo escurece de verdade (players,
// arma, ceu, tudo junto; luzes do mapa seguem estourando no bloom).
//
// base = m_flMinExposure original do volume (a exposicao de cena clara) ou 1
// quando o mapa nao controla exposicao. Mapa sem post processing volume: nada
// a travar (log uma vez por mapa).
//
// Thread do jogo (frame stage, via scene). Originais por volume numa tabela
// fixa; desligar restaura, level shutdown descarta (entidade morre com o mapa).
namespace features::world::exposure {

    void on_frame_stage( );
    void on_level_shutdown( );

} // namespace features::world::exposure
