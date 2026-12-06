#pragma once

// ─── Glow outline: linha nitida no lugar do blur do glow do motor ─────────────
//
// O glow do CS2 (client.dll sub_1811F4B90, build 2026-10-12) e' uma sequencia
// de layers da view "Player 0":
//   "Glows: Render Objects Solid Color"   silhueta colorida (glowColorHalf; res.
//                                         cheia com r_csgo_outline_glow_scaledenom <= 1)
//   "Glows: DownsampleToQuarter"          -> 1/4 de resolucao
//   "Glows: Blur X" / "Glows: Blur Y"     blur 13 taps em 1/4 (o "vazamento")
//   "Glows: Render Objects into Stencil"  marca o boneco no stencil
//   "Glows: Stencil To Screen"            compoe o blur fora do boneco
//
// Modo outline: scene_layers grava callbacks nessas layers. Na Solid Color o
// alvo do 1o draw (a silhueta) e' capturado; na Blur Y, o alvo (o blur que a
// composicao le); no draw da Stencil To Screen o PS do motor e' trocado pelo
// nosso, que mede a distancia ate a silhueta full-res e pinta so ate N pixels
// (borda com 1 px de AA). O stencil e o depth do motor continuam valendo. O
// blur so serve de pre-teste barato (pixel longe de tudo descarta em 9 loads).
//
// Guarda contra janela vazada: a troca so acontece se um SRV ligado no draw for
// o alvo da Blur Y deste frame (ou do mesmo tamanho, caso o MSAA resolva pra
// outra textura), e so no 1o draw da janela.
//
// Threads: callbacks, draws e Present rodam na thread de render (replay da
// display list). classify_layer roda em THREAD DE JOB (sem SEH/alocacao/log).

#include <cstdint>
#include <cstring>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace features::esp::glow_outline {

    enum class layer_kind : std::uint8_t
    {
        none,
        solid,      // Glows: Render Objects Solid Color
        blur_y,     // Glows: Blur Y
        compose,    // Glows: Stencil To Screen
        other       // demais layers do glow (fecham janelas)
    };

    // THREAD DE JOB: nome inline char[64] da CSceneLayer.
    inline layer_kind classify_layer( const char* n )
    {
        constexpr char k_prefix[ ]{ "Glows: " };
        if ( std::memcmp( n, k_prefix, sizeof( k_prefix ) - 1 ) != 0 )
            return std::memcmp( n, "PlayerHealthGlow", sizeof( "PlayerHealthGlow" ) ) == 0 ? layer_kind::other : layer_kind::none;
        const char* s = n + sizeof( k_prefix ) - 1;
        const auto eq = [ s ]( const char* lit ) { return std::memcmp( s, lit, std::strlen( lit ) + 1 ) == 0; };
        if ( eq( "Render Objects Solid Color" ) ) return layer_kind::solid;
        if ( eq( "Blur Y" ) ) return layer_kind::blur_y;
        if ( eq( "Stencil To Screen" ) ) return layer_kind::compose;
        return layer_kind::other;
    }

    // Present: le settings, compila o PS, cuida do r_csgo_outline_glow_scaledenom.
    void on_present( ID3D11Device* device, ID3D11DeviceContext* context );

    [[nodiscard]] bool wants_layer_hooks( );
    [[nodiscard]] bool wants_draw_hooks( );

    // callbacks da display list (thread de render)
    void on_layer( layer_kind kind );

    void on_before_draw( ID3D11DeviceContext* context );
    void on_after_draw( ID3D11DeviceContext* context );

    void on_resize( );
    void shutdown( );

} // namespace features::esp::glow_outline
