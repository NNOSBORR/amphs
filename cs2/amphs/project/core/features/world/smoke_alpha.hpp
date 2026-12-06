#pragma once

// ─── Smoke transparency: opacidade real da smoke do CS2 ─────────────────────
//
// A smoke do CS2 e' MBOIT (moment-based OIT): o raymarch (smoke_volume.vfx)
// escreve momentos/cor em baixa resolucao e a layer "MboitFinalPass" (client
// sub_1811DC2B0, material mboitfinal.vmat) compoe o resultado por cima da cena
// com UM draw fullscreen: rgb premultiplicado + alpha = 1 - exp(-b0). Mexer
// no material do volume (g_flDensity etc.) so encolhe/afina a nuvem; o que
// sobra continua opaco.
//
// Aqui a transparencia e' feita em volta desse draw, sem depender do shader:
//   antes do draw   -> copia o alvo (cena sem smoke)          = A
//   depois do draw  -> copia o alvo (cena com smoke)          = B
//                      alvo = lerp(A, B, opacidade)
// Como a composicao do motor e' alvo' = A*(1-a) + c*a, o lerp da exatamente
// A*(1-f*a) + c*f*a: a smoke inteira com opacidade f, forma e sombra intactas.
//
// Janela: scene_layers grava um callback de abertura na layer "MboitFinalPass"
// e um de fechamento em todas as outras da view "Player 0" (a janela nunca
// atravessa pra outro draw). Threads: callbacks, draws e Present rodam na
// thread de render (replay da display list); is_final_layer roda em THREAD
// DE JOB (sem SEH/alocacao/log).
//
// Limites: alvo com MSAA nao e' suportado (copia nao da pra amostrar com
// Load simples) — fica desligado com log 1x.

#include <cstring>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace features::world::smoke_alpha {

    // THREAD DE JOB: nome inline char[64] da CSceneLayer.
    inline bool is_final_layer( const char* n )
    {
        return std::memcmp( n, "MboitFinalPass", sizeof( "MboitFinalPass" ) ) == 0;
    }

    // Present: le settings, compila VS/PS, estado por frame.
    void on_present( ID3D11Device* device, ID3D11DeviceContext* context );

    [[nodiscard]] bool wants_layer_hooks( );
    [[nodiscard]] bool wants_draw_hooks( );

    // callbacks da display list (thread de render): abre na MboitFinalPass,
    // fecha em qualquer outra layer.
    void on_layer( bool final_pass );

    void on_before_draw( ID3D11DeviceContext* context );
    void on_after_draw( ID3D11DeviceContext* context );

    void on_resize( );
    void shutdown( );

} // namespace features::world::smoke_alpha
