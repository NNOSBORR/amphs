#pragma once

// ─── Flash color: tela cega da flashbang na cor escolhida ────────────────────
//
// O branco da flash e' a layer "FlashbangOverlay" da view "Player 0", montada
// pelo client sub_1811D98B0 (hook draw_flash_effect, build 2026-10-14): UM draw
// fullscreen com o material materials/effects/flashbang_overlay/
// csgo_flashbang_overlay.vmat (shader csgo_flashbang_overlay.vfx). O PS so le
// g_tColor (textura 4x4 DXT1 default, cinza), g_tFlashbangFrame (screenshot
// congelado = afterimage) e dois atributos dinamicos da layer:
//   FlashbangAlpha           (0x47dc283c) = k * pawn.m_flFlashOverlayAlpha
//   FlashbangScreenshotAlpha (0xf0372cc4) = k * pawn.m_flFlashScreenshotAlpha
// (k = 1 jogando; 0.6/0.2 espectando). Nao ha parametro de cor no shader.
//
// Aqui o PS do motor e' trocado so nesse draw pelo nosso, com blend proprio
// (premultiplicado ONE / INV_SRC_ALPHA):
//   alvo' = lerp( lerp( alvo, frame, sa ), tinta, oa )
// oa/sa vem do pawn (lidos no hook draw_flash_effect), o frame e' o SRV ligado
// no draw que nao e' a textura 4x4. Guarda contra janela vazada: so o 1o draw
// depois da layer e so se a 4x4 do g_tColor estiver ligada no PS.
//
// Threads: callbacks, draws e Present na thread de render (replay da display
// list); is_overlay_layer roda em THREAD DE JOB (sem SEH/alocacao/log);
// set_alphas vem do hook draw_flash_effect.

#include <cstring>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace features::world::flash_color {

    // THREAD DE JOB: nome inline char[64] da CSceneLayer.
    inline bool is_overlay_layer( const char* n )
    {
        return std::memcmp( n, "FlashbangOverlay", sizeof( "FlashbangOverlay" ) ) == 0;
    }

    // hook draw_flash_effect: valores crus do pawn (escala decidida aqui)
    void set_alphas( float overlay, float screenshot );

    // THREAD DE JOB: a FlashbangOverlay foi gravada (main = view "Player 0").
    void note_layer_view( bool main );
    // Present: cego ha 2 s sem layer gravada -> scene_layers despeja a lista (1x).
    [[nodiscard]] bool wants_layer_dump( );

    // Present: le settings, compila o PS, estado por frame.
    void on_present( ID3D11Device* device, ID3D11DeviceContext* context );

    [[nodiscard]] bool wants_layer_hooks( );
    [[nodiscard]] bool wants_draw_hooks( );

    // callbacks da display list: abre na FlashbangOverlay, fecha nas outras.
    void on_layer( bool overlay );

    void on_before_draw( ID3D11DeviceContext* context );
    void on_after_draw( ID3D11DeviceContext* context );

    void shutdown( );

} // namespace features::world::flash_color
