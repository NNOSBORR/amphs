#pragma once

// ─── Aura: chama/espirito/raio/arco-iris/vazio em volta da silhueta ───────────
//
// Pedido 2026-10-21 (ref. video "CS2 Shaders > Gun aura"): aura animada em
// espaco de tela em volta da arma/bracos do viewmodel e dos players.
//
//   1. Mascara (generate_primitives, workers do render): para cada alvo ligado
//      o modelo e' emitido de novo com o material do marcador 14x20
//      (systems::materials::find_aura, csgo_unlitgeneric translucido sem
//      z-write), draw-last. So a parte visivel passa no depth do motor.
//   2. Desvio (thread de render, immediate context): o hook de SRV do
//      sky_shader reconhece o marcador e chama on_marker_bound. No draw, o RT
//      do motor e' trocado pela mascara propria (mesmo tamanho/MSAA do DSV da
//      cena, DSV do motor mantido) e o PS pelo nosso (r = cobertura,
//      g = escala pela distancia). Sem como desviar = draw sem RT (nada vai pra
//      cena: o marcador laranja nunca aparece).
//   3. Composicao (Present, antes do postfx): mascara (resolve se MSAA) ->
//      1/4 de res (max) -> transformada de distancia separavel (max - dx^2,
//      depois - dy^2 => 1 - d^2/W^2, distancia euclidiana real ate a silhueta,
//      arma fina nao some) -> PS do estilo sobre o backbuffer. Pixel de HUD
//      (copia pre-HUD do postfx_depth) fica intacto.
//
// Sem excecao C++, sem thread_local. classify/append_pass rodam em varias
// worker threads ao mesmo tempo (so leitura de settings/memoria).

#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11Texture2D;

namespace features::esp::aura {

    // marcador: assets/shader_markers/aura_mask.vtex_c (tools/skyshader/make_aura_marker.py)
    inline constexpr unsigned k_marker_w{ 14 };
    inline constexpr unsigned k_marker_h{ 20 };

    // ordem = k_aura_styles do menu.player.cpp (indice salvo na config)
    inline constexpr int k_style_count{ 5 };   // fire, spirit, lightning, rainbow, void

    // RETIRADO 2026-10-21 a pedido (visual ruim em jogo, ver memoria amphs-aura).
    // Fora do menu e sem efeito mesmo com config antiga ligada; codigo guardado
    // pra retomar. true = classify/hooks/Present nao fazem nada.
    inline constexpr bool k_retired{ true };

    enum class target : std::uint8_t { none, enemy, team, local, gun, arms };

    // ── generate_primitives (workers do render) ──
    [[nodiscard]] target classify( std::uintptr_t owner_entity, std::uint32_t owner_hash );
    // Emite a malha de novo com o material do marcador (draw-last). Sem material
    // pronto ainda = nada (o pedido fica registrado pro load_deferred).
    void append_pass( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ),
                      std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view );

    // ── thread de render (immediate context) ──
    // PSSetShaderResources: registrador `reg` recebeu o marcador / foi reescrito.
    void on_marker_bound( unsigned reg );
    void on_ps_resources( unsigned start, unsigned count );
    // Draw*: antes/depois do original. before = ultimo hook antes do draw,
    // after = primeiro depois (aninha certo com os outros swaps).
    void on_before_draw( ID3D11DeviceContext* context );
    void on_after_draw( ID3D11DeviceContext* context );

    // Present: composicao (antes do postfx::apply). Chamar todo frame: vira o frame.
    void apply_present( ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back_buffer, ID3D11RenderTargetView* rtv );

    // aura ligada: os hooks de Draw* tem que existir (cheat.cpp instala uma vez)
    [[nodiscard]] bool wants_draw_hooks( );

    void on_resize( );
    void shutdown( );

} // namespace features::esp::aura
