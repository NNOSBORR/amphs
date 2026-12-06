#pragma once
#include <cstdint>

namespace math { class vector3; }

// Som de chuva de verdade: os loops do proprio CS2 (sounds/ambient/common/water/
// rain_exterior + rain_interior) lidos do pak01 em runtime, MP3 decodificado pelo
// Media Foundation do Windows e tocado num XAudio2 proprio (volume por voz, sem
// mexer no volume do jogo). Debaixo de teto cruza pro "interior" (chuva no telhado).
// Trovao = playvol do motor (thunder_close / thunder_distant), atrasado como som de
// verdade depois do clarao.
//
// Tudo que e pesado (ler vpk, decodificar, criar o XAudio2) roda numa thread propria;
// a thread do jogo so publica alvos (atomics) e faz 5 traces a cada 200 ms.
namespace features::world::rain_audio {
    // Thread do jogo, todo frame (stage 7). `active` = chuva ligada E som pedido.
    void update( bool active, float volume_percent, const math::vector3& feet, std::uintptr_t pawn );
    // Sem jogo / desligado: some em fade (a thread solta o dispositivo de audio sozinha).
    void stop( );
    // Raio novo nasceu (seed do evento): agenda o trovao. Thread do jogo.
    void on_lightning( std::uint64_t seed, float volume_percent, float intensity );
    // Dispara trovoes agendados. Thread do jogo, todo frame.
    void tick_thunder( );
    // Unload da DLL: para a thread e solta XAudio2/MF antes do codigo sumir.
    void shutdown( );
}
