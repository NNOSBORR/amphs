#pragma once

// ─── postfx_depth: profundidade da cena 3D para passes de tela ─────────────────
//
// O postfx roda no Present (backbuffer ja com HUD). Este modulo entrega a
// profundidade do MUNDO 3D desse mesmo frame, capturada no meio do frame, antes
// do HUD/Panorama ser composto:
//
//   captura (thread de render, hooks do immediate context):
//     * OMSetRenderTargets/...AndUAVs: rastreia os DSV do tamanho/aspecto do
//       backbuffer (>= 45% da largura, ArraySize 1, sem mip). Conta binds por
//       "segmento" (entre clears).
//     * Primeiro bind do BACKBUFFER como RTV depois que o melhor DSV teve >= 2
//       binds = fim do 3D (tonemap/final). Ali o DSV e copiado (CopyResource
//       pra uma textura TYPELESS nossa com SRV; MSAA vira Texture2DMS e o
//       resolve le a amostra 0).
//     * ClearDepthStencilView: guarda o valor do clear (0 = reversed-Z, 1 =
//       padrao) e, se o DSV for limpo no meio do frame, copia ANTES do clear o
//       segmento com mais binds (mundo). O segmento menor depois do clear
//       (viewmodel desenhado com clear proprio) vira a camada "foreground":
//       pixels dele saem com z = 1 (marcados como perto => passes pulam).
//     * Copia "pre-HUD" (referencia da mascara de HUD e fonte do reflexo):
//       "alvo" = textura onde a imagem final e' montada — o backbuffer, ou a
//       textura que o frame anterior copiou/resolveu NO backbuffer depois de
//       receber draws (a HUD e' desenhada nela; aprendido sozinho). A cena
//       chega no alvo e a copia sai logo depois: apos Copy/ResolveSubresource
//       no alvo, ou apos o PRIMEIRO draw no alvo depois do 3D (tonemap). Hooks
//       de Draw*/Copy*/Resolve so sao instalados quando a captura liga.
//       No CS2 (dump de 10-06): cena e HUD vao numa RT MSAA 4x
//       R8G8B8A8_TYPELESS propria, resolvida no backbuffer no fim => essa RT
//       vira o alvo. Copias depois da 1a, 2a e 3a escrita no alvo; uma grade
//       lida de forma assincrona mede quanto o quadro final difere de cada
//       uma e escolhe a ultima que ainda nao tem HUD (a seguinte so ganha se
//       a diferenca cair > 30% da tela = passe de tela inteira, nao HUD).
//       No Present, |cor - pre_hud| > ~1.5/255 = pixel de HUD (hud_mask, DURA,
//       dilatada 2 px nos passes nossos): pixel de UI sai bit-identico, e os
//       efeitos NUNCA somem com placar/console/pause abertos.
//       Sem copia confiavel no frame (has_hud_reference() == false) neve e
//       pocas nao desenham. Copia/resolve DENTRO do backbuffer sem draw depois
//       = composicao final (com HUD) => nao confiavel.
//     * Dump de diagnostico: 1 frame da sequencia OM/clear/copy/resolve com
//       contagem de draws e tabela de RTs vai pro log (~5 s depois de ligar e
//       de novo ~1 min depois). Procurar "[depth] dump" no amphs_init.log.
//   fallback: sem fim do 3D detectado, copia o DSV no Present e nao ha
//   mascara de HUD (has_hud_reference() == false); o reflexo das pocas vira
//   so tom de ceu (nunca amostra o backbuffer com HUD).
//   faixa do viewport: RSSetViewports e' hookado e a faixa Min/MaxDepth mais
//   usada enquanto o DSV da cena esta ligado entra no modelo:
//   d = Min + (Max-Min)*(A + B/w). Vale desde o 1o frame (log "[depth] scene
//   viewport depth range"). Sem essa informacao, o A e' corrigido por uma
//   sonda (grade de amostras, normais alinhadas a chao/parede, so olhando pra
//   baixo; log "[depth] calibrated"); com ela a sonda so confere (log "sanity").
//
//   resolve (Present, dentro do postfx::apply): converte a profundidade crua em
//   distancia LINEAR ao longo do forward da camera (unidades do jogo) numa
//   R32_FLOAT do tamanho do backbuffer. Ceu/sem geometria = k_sky_depth.
//   Linearizacao: d = A + B / w_clip  =>  w_clip = B / (d - A), z = w_clip / L.
//   A, B vem da linha 2 da g_view.matrix( ); se a convencao (reversed ou nao)
//   da matriz nao bater com o valor do clear, A/B sao refeitos a partir do
//   near/far da matriz na convencao do clear.
//
// ─── Como usar num pass novo (SSAO, HD, toon...) ───────────────────────────────
//   1. Todo frame que precisar: postfx_depth::request( ) (mantem a captura
//      ligada; a profundidade aparece a partir do frame seguinte).
//   2. Dentro do postfx::apply (state ja salvo):
//        if ( postfx_depth::prepare( device, context, back_buffer ) && postfx_depth::bind( context ) )
//        {
//            ... fullscreen pass com o seu PS (t0..t3, s0, b0 livres) ...
//            postfx_depth::unbind( context );   // restaura t4/t5/s1/b1 anteriores
//        }
//   3. No HLSL: #include "postfx_depth.hlsli" e use linear_depth(uv),
//      is_sky(uv), rel_pos(uv), world_pos(uv), view_pos(uv), world_normal(uv),
//      view_normal(uv), world_up_factor(uv), project_rel(...), hud_mask(...).
//   Slots fixos: t4 = profundidade linear, t5 = copia pre-HUD, s1 = point
//   clamp, b1 = depth_constants (b2 = corpo do jogador, uso interno). Nao use
//   esses slots no seu pass; bind/unbind salvam e restauram todos.
//
// Regras: so a thread do Present/render chama isto (o immediate context ja e'
// serializado pelo motor). Sem excecao C++, sem thread_local.

namespace features::world::postfx_depth {

    inline constexpr UINT k_depth_slot{ 4 };      // t4: Texture2D<float> linear (unidades)
    inline constexpr UINT k_hud_ref_slot{ 5 };    // t5: Texture2D cor pre-HUD
    inline constexpr UINT k_sampler_slot{ 1 };    // s1: point clamp
    inline constexpr UINT k_cb_slot{ 1 };         // b1: depth_constants
    // Valor escrito na textura linear para ceu / sem geometria.
    inline constexpr float k_sky_depth{ 1.0e8f };

    // Espelho exato do cbuffer DepthCB de postfx_depth.hlsli (float4 cada).
    struct depth_constants
    {
        float eye[ 4 ];      // xyz = olho no mundo; w = L (clip w por unidade de distancia)
        float ray_x[ 4 ];    // deslocamento no mundo por unidade de ndc x, em clip w = 1
        float ray_y[ 4 ];    // idem ndc y (y pra cima)
        float ray_c[ 4 ];    // raio no centro (ndc 0,0), clip w = 1
        float row0[ 4 ];     // clip x = dot(row0.xyz, p - eye)
        float row1[ 4 ];     // clip y
        float row3[ 4 ];     // clip w
        float right[ 4 ];    // base ortonormal da camera no mundo (Z-up)
        float up[ 4 ];
        float forward[ 4 ];
        float state[ 4 ];    // x has_depth, y reversed_z, z sky_z (unidades), w has_hud_reference
        float screen[ 4 ];   // xy 1/tamanho, zw tamanho (backbuffer)
        float linear[ 4 ];   // x A, y B (d = A + B/w), z near, w far (0 = infinito)
        float misc[ 4 ];     // x tempo (s, volta em 3600), y corte do viewmodel (unidades)
    };
    static_assert( sizeof( depth_constants ) == 14 * 16 );

    // ── hooks (thread de render; chamados por hooks::cheat) ──
    // begin_present no INICIO do hook de Present (antes de qualquer desenho do
    // cheat: tudo ate end_present e' ignorado pelos hooks de OM/clear).
    void begin_present( IDXGISwapChain* swap_chain );
    // end_present logo antes de chamar o Present original: vira o frame.
    void end_present( );
    void on_set_render_targets( ID3D11DeviceContext* context, UINT num_views,
                                ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv );
    void on_clear_depth( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv, UINT flags, float depth );
    // Depois do Draw*/DrawIndexed* original.
    void on_draw( ID3D11DeviceContext* context );

    // ── object snow (neve no topo de props, NO MEIO do frame) ──
    // Roda no RT HDR da cena do jogo depois do opaco e antes dos translucidos
    // (particulas/fumaca/molotov desenham por cima; Panorama vem depois). Sem
    // ponto encontrado no frame = sem pass naquele frame (nunca no Present).
    // Gatilho (a): o motor chama object_snow_point( ) na fronteira opaco ->
    // translucido da view principal (hook de RE; set_object_snow_engine_trigger
    // (true) desliga o (b)). Gatilho (b): heuristica de estado D3D em
    // on_before_draw: 1o draw no RT da cena com DSV da cena, blend ligado e
    // escrita de depth desligada, depois de >= 16 draws opacos.
    // ANTES do Draw*/DrawIndexed* original.
    void on_before_draw( ID3D11DeviceContext* context );
    // OMSetBlendState (vtable 35) / OMSetDepthStencilState (36): estado do motor.
    void on_set_blend_state( ID3D11DeviceContext* context, ID3D11BlendState* state );
    void on_set_depth_stencil_state( ID3D11DeviceContext* context, ID3D11DepthStencilState* state );
    void set_object_snow_engine_trigger( bool available );
    // Gatilho do motor de verdade (scene_layers.cpp): callback gravado na display
    // list da view "Player 0" logo depois da layer ancora; roda no render thread.
    // Usa o par RT/DSV da cena rastreado no OM. Enquanto ele disparar (ultimos 30
    // frames), a heuristica (b) fica desligada.
    bool object_snow_engine_point( );
    bool object_snow_wanted( );
    // Texto curto pro log de 1 s ("ok", "deferred contexts", "layout invalid"...).
    void set_engine_trigger_status( const char* status );
    // true = pass rodou agora (RT/DSV da cena ligados no immediate context).
    bool object_snow_point( ID3D11DeviceContext* context );
    // RSSetViewports (vtable 44): faixa Min/MaxDepth usada pelo 3D (o CS2 desenha
    // o mundo com MaxDepth 0.95). Entra direto na linearizacao.
    void on_set_viewports( ID3D11DeviceContext* context, UINT count, const D3D11_VIEWPORT* viewports );
    // Depois do CopyResource (kind 0) / CopySubresourceRegion (1) / ResolveSubresource (2) original.
    // format = formato do resolve (DXGI_FORMAT_UNKNOWN nas copias).
    void on_copy( ID3D11DeviceContext* context, ID3D11Resource* dst, ID3D11Resource* src, int kind, DXGI_FORMAT format );
    // true quando a captura esta ligada: hora de instalar os hooks de draw/copia.
    [[nodiscard]] bool wants_extra_hooks( );
    // Binds/draws proprios NO MEIO do frame (aura desvia o RT de um draw do motor)
    // passam pelos hooks de OM: enquanto vivo, os hooks os tratam como internos.
    struct internal_scope
    {
        internal_scope( );
        ~internal_scope( );
        internal_scope( const internal_scope& ) = delete;
        internal_scope& operator=( const internal_scope& ) = delete;
    private:
        bool m_previous{};
    };

    // ── consumidores (Present, dentro do postfx::apply) ──
    // Mantem a captura ligada no proximo frame (chamar todo frame).
    void request( );
    // snow cover / puddles / debug ligados (settings) ou request( ) recente.
    [[nodiscard]] bool wanted( );
    // Idempotente por frame: fallback de captura + resolve + constantes.
    // false = sem profundidade valida neste frame (passes devem pular).
    bool prepare( ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back_buffer );
    [[nodiscard]] bool has_depth( );
    [[nodiscard]] bool has_hud_reference( );
    [[nodiscard]] ID3D11ShaderResourceView* depth_srv( );
    [[nodiscard]] ID3D11ShaderResourceView* hud_reference_srv( );
    [[nodiscard]] const depth_constants& constants( );
    // Liga t4/t5/s1/b1 (salvando o que estava). false se !has_depth( ).
    bool bind( ID3D11DeviceContext* context );
    void unbind( ID3D11DeviceContext* context );

    // Passes proprios (puddles -> snow -> debug). Chamado pelo postfx::apply
    // logo no inicio da cadeia (a mascara de HUD compara com a cor do Present
    // antes de qualquer outro pass mexer no backbuffer).
    void apply_scene_passes( ID3D11Device* device, ID3D11DeviceContext* context,
                             ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );

    void on_resize( );
    void shutdown( );

} // namespace features::world::postfx_depth
