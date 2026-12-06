#pragma once

// ─── Shader sky: ceu procedural por shader HLSL no lugar do ceu do mapa ────────
//
// Packs no formato Starline (.json + .hlsl com EvaluateSky(direction, time)),
// embutidos (assets/sky_shaders) + pastas do usuario: %APPDATA%\amphs.club\sky
// e Documentos\Starline\shaders\sky (so leitura). API dos packs (Param, Palette,
// Primary/Secondary, Frame, Hash3/Noise3/Fbm3, SkyStars/SkyStarsFine) e'
// implementacao propria em impl/postfx/sky_prelude.hlsli.
//
// Compilacao em runtime (D3DCompile do d3dcompiler_47 do Windows) numa thread
// propria, com cache em disco (%APPDATA%\amphs.club\sky\cache) e erro no
// compile.log da mesma pasta + status no menu.
//
// Caminhos de desenho:
//   * motor (padrao): scene_layers grava callbacks na display list nas layers
//     "Sky"/"Skybox" (view principal e Csgo3DSkyboxView). Entre o callback de
//     inicio e o de fim, todo draw tem o pixel shader trocado pelo nosso (o VS e
//     o depth test continuam os do jogo): o ceu sai no RT HDR da cena, atras do
//     3D skybox, com MSAA certo, antes de fumaca/particulas/HUD, e passa pela
//     exposicao/tonemap do proprio jogo.
//   * tela (fallback): sem draw de ceu do motor visto nos ultimos 30 frames,
//     o Present desenha o ceu onde a profundidade (postfx_depth) e' ceu e nao ha
//     HUD, com tonemap proprio. Pinta por cima de particula no ceu.
//   Qualidade: realtime (EvaluateSky por pixel, todo frame) ou cached (cubemap
//   na resolucao escolhida, atualizado N vezes/s, 2 faces por frame).
//
// Threads: menu/packs/settings e render no Present (mesma thread do replay da
// display list no CS2); so a compilacao roda fora. Sem excecao C++, sem
// thread_local.

namespace features::world::sky_shader {

    inline constexpr int k_max_params{ 8 };

    // "animated skybox" (flipbook de vtex_c, ~480 MB) aposentado em 2026-10-09:
    // os mesmos ceus viraram o pack embutido "amphs skies". Menu escondido;
    // config antiga com ele ligado migra sozinha pro shader sky (on_present).
    inline constexpr bool k_animated_skybox_retired{ true };

    struct param_info
    {
        std::string id;
        std::string label;
        float min{ 0.0f };
        float max{ 1.0f };
        float def{ 0.0f };
    };

    struct pack_info
    {
        std::string key;            // "id" do json (unico na lista; repetido = o primeiro ganha)
        std::string name;           // exibicao
        std::string origin;         // "builtin" ou caminho do .json
        std::string source;         // .hlsl do pack (sem prelude)
        int builtin{ -1 };          // indice em sky_embedded::k_packs (bytecode pronto), -1 = compila
        int resolution{ 2048 };     // px por face (Frame.y)
        bool animated{ true };
        std::vector<param_info> params;
        // Pack combinado (varios ceus num slot, slider "sky"): nomes dos ceus
        // ("// [N] Nome") e, por ceu, rotulo de cada "Setting N" (comentario do
        // PackSlider). Vazio em pack comum.
        std::vector<std::string> sky_names;
        std::vector<std::array<std::string, k_max_params>> sky_labels;
    };

    // ── packs e sliders (thread do Present/menu; sem D3D, entra no preview) ──
    void ensure_packs( );
    void rescan( );                                   // relê as pastas (botao reload)
    [[nodiscard]] const std::vector<pack_info>& packs( );
    [[nodiscard]] int selected_index( );              // -1 = lista vazia
    [[nodiscard]] const pack_info* selected( );
    void select( int index );
    // Valores dos sliders do pack selecionado (enderecos estaveis pro xui).
    [[nodiscard]] float* param_values( );
    // Settings <-> sliders (config carregada, troca de pack, slider mexido).
    void sync_params( );
    void reset_params( );
    // Muda quando a lista/fonte dos packs muda (render recompila).
    [[nodiscard]] std::uint64_t packs_revision( );
    [[nodiscard]] std::wstring user_folder( );        // cria se faltar
    void open_user_folder( );
    // Linha de status do menu (render escreve: compilando / erro / caminho).
    void set_status( std::string text, bool error );
    [[nodiscard]] const std::string& status( );
    [[nodiscard]] bool status_is_error( );

    // ── render (DLL) ──
    // Present, antes do postfx: settings, compilacao, cubemap, decisao de caminho.
    void on_present( ID3D11Device* device, ID3D11DeviceContext* context );
    // postfx::apply (estado ja salvo, antes de qualquer pass): caminho de tela.
    [[nodiscard]] bool wants_present_pass( );
    void apply_present_pass( ID3D11Device* device, ID3D11DeviceContext* context,
                             ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
    // scene_layers (Present): gravar callbacks nas layers de ceu.
    [[nodiscard]] bool wants_layer_hooks( );
    // Callbacks da display list (render thread, immediate context).
    void on_sky_layer_begin( );
    void on_sky_layer_end( );
    // Hooks de Draw* (cheat.cpp): troca/restaura o PS dentro da janela do ceu.
    [[nodiscard]] bool wants_draw_hooks( );
    void on_before_draw( ID3D11DeviceContext* context );
    void on_after_draw( ID3D11DeviceContext* context );
    void on_resize( );
    void shutdown( );

    // ── shader materials: ceus como textura de material animada ──────────────
    // O preset do editor de materiais aponta g_tColor pra um marcador minusculo
    // (materials/chams/shader/sky_NN.vtex, dimensao unica por slot; tabela em
    // shader_materials_table.hpp). Hook de PSSetShaderResources reconhece o SRV
    // do marcador pelo tamanho e entrega a textura do slot, renderizada no
    // Present (512x256 com mips, ~30 Hz, so slot usado nos ultimos 2 s).
    // Iluminacao, UV e tipo de material continuam os do jogo.
    void enable_shader_materials( );                  // thread do jogo (precache do preset)
    [[nodiscard]] bool wants_srv_hook( );
    // Render thread. true = `out` (count entradas) e' a lista com os marcadores trocados.
    bool remap_shader_resources( ID3D11DeviceContext* context, UINT start, UINT count,
                                 ID3D11ShaderResourceView* const* in, ID3D11ShaderResourceView** out );
    void on_level_shutdown( );
    // Fill (draw com marcador troca de PS e cobre o modelo inteiro): desliga por ~0,5 s pro
    // slot. skin_glow chama no modo "so lamina" (o PS do fill nao conhece a mascara).
    void block_fill( int slot );

    // Menu (Present, mesma thread do render): textura AO VIVO do shader material `slot`
    // (view UNORM, conteudo sRGB). Marca o slot como usado -> o render mantem ~30 Hz
    // enquanto o menu pedir. nullptr antes do 1o render e no AmphsPreview (sem D3D do jogo).
#ifdef AMPHS_PREVIEW
    [[nodiscard]] inline ID3D11ShaderResourceView* live_texture( int ) { return nullptr; }
#else
    [[nodiscard]] ID3D11ShaderResourceView* live_texture( int slot );
#endif

} // namespace features::world::sky_shader
