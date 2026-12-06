#pragma once
#include "weather_types.hpp"

namespace features::world {

    class weather
    {
    public:
        void on_frame_stage_notify( );
        void release( );

    private:
        static constexpr std::uint32_t invalid_effect_index{ static_cast<std::uint32_t>( -1 ) };

        struct particle_state {
            std::uint32_t effect_index{ invalid_effect_index };
            std::uintptr_t manager{};
            std::chrono::steady_clock::time_point next_attempt{};
            unsigned failures{};
            bool faulted{};
            bool selected{};
        };
        void create_particle(particle_state& state, const char* path, std::uintptr_t manager);
        void update_particles(particle_state& state, std::size_t index, std::uintptr_t manager, const math::vector3& origin);
        void update_lightning(std::uintptr_t manager, const math::vector3& origin);
        void release_particle(particle_state& state);

        std::array<particle_state, world_weather::effects.size()> m_particles{};
        particle_state m_lightning{};
        std::uint64_t m_lightning_event{~std::uint64_t{}};
        std::array<math::vector3, 8> m_lightning_points{};
        // estilo do raio vivo (fixado no nascimento) e o centro dele no ceu
        bool m_lightning_natural{};
        math::vector3 m_lightning_center{};
        float m_last_round_start_time{};
    };

    class scene
    {
    public:
        struct skybox_entry
        {
            std::string display_name;
            std::string resource_path;
        };

        // Flipbook de ceu animado: frames .vtex_c em materials/skybox/anim,
        // agrupados por `<set>_f<NN>` no nome do arquivo.
        struct anim_skybox_entry
        {
            std::string display_name;
            bool camera_follow{};
            std::vector<std::string> frame_paths;
            // Materiais ja criados, um por frame (0 = ainda nao carregado).
            // O steady state da animacao vira um indice de array: sem hash,
            // sem alocacao de std::string e sem load sincrono no meio do frame.
            std::vector<std::uintptr_t> frame_materials;
        };

        void discover_skyboxes( );
        void discover_anim_skyboxes( const std::filesystem::path& directory );
        void reset_skybox_state( );

        void on_frame_stage_notify( );
        // Precache do ceu selecionado, chamado do frame stage sem gate de local
        // (roda ja no menu principal). Ver definicao para a razao.
        void warm_skybox_cache( );
        void on_level_shutdown( );
        // World Chams: joga fora os vereditos cacheados (botao "rescan" do
        // menu). Com o debug log ligado, cada material volta a ser
        // classificado e logado no frame seguinte. Thread do menu.
        void request_material_rescan( );
        // Categoria de um material pintavel do World Chams. Decide, pelas
        // checkboxes do menu, se ele recebe o REPLACE (material trocado) ou so
        // o TINT (material original + cor da primitiva). Vem do nome E das
        // flags F_* da tabela de parametros do material: foliage = alpha-test
        // (trocar por cham opaco vira quad solido), glass = translucido/blend
        // (vidro, agua, janela), decal = decal/overlay (z-fight), blend =
        // vertex paint / duas camadas. Publico so pra os helpers do .cpp.
        enum class material_category : std::uint8_t { world, prop, foliage, glass, decal, blend };
        void on_draw_skybox_array_pre( std::uintptr_t mesh_array, int mesh_count );
        void on_draw_skybox_array_post( );
        struct sky_camera_state {
            std::uintptr_t descriptor{};
            std::array<float, 12> original{};
        };
        [[nodiscard]] sky_camera_state on_sky_camera_pre(std::uintptr_t mesh_array, int mesh_count, std::uintptr_t draw_target);
        void on_sky_camera_post(const sky_camera_state& state);
        [[nodiscard]] std::recursive_mutex& sky_draw_mutex() { return m_sky_draw_mutex; }
        void on_light_scene_object_pre( std::uintptr_t object ) const;
        void on_light_scene_object_post( std::uintptr_t object );
        void on_draw_scene_object_array( std::uintptr_t object_array ) const;
        // `layer` = CSceneLayer* do draw (a6 do DrawArray), so pro transparent props.
        void on_draw_scene_object( std::uintptr_t batch, int batch_count, std::uintptr_t layer = 0 ) const;
        // World chams overlay: copia (stride 0x70) as primitivas elegiveis do
        // batch PRISTINO para `out`, com material/cor do overlay. O hook redesenha
        // essa copia depois do draw normal. Devolve quantas; 0 = nada.
        [[nodiscard]] int build_world_overlay( std::uintptr_t batch, int batch_count, std::vector<std::byte>& out ) const;
        // Transparent props (thread do jogo, frame stage): resolve a vtable do
        // aggregate, restaura os flags de fragmento ao desligar, log de 10 s.
        void props_tick( );
        // Hook do slot 4 da CAggregateSceneObjectDesc (thread de job): ver nota privada.
        void on_aggregate_generate( std::uintptr_t object, std::uintptr_t ctx ) const;
        [[nodiscard]] bool on_setup_fog( __m128i* output, int* mode ) const;
        void on_set_shader_param( __m128i*& value, std::uint32_t hash ) const;

       [[nodiscard]] const std::vector<skybox_entry>& get_skyboxes( ) const { return this->m_skyboxes; }
       [[nodiscard]] const std::vector<anim_skybox_entry>& get_anim_skyboxes( ) const { return this->m_anim_skyboxes; }

        // Direcao do mundo pro sol da luz real do mapa (ja com sun direction /
        // time of day / live sky), gravada no light_scene_object. false = nenhum
        // sol visto nos ultimos ~2 s (menu, loading, mapa sem light_environment).
        [[nodiscard]] bool sun_world_dir( float out[ 3 ] ) const;

    private:
        // Devolve (criando/cacheando) o material de ceu para `path`, sem tocar
        // no material ativo. 0 = falhou. Chamado so da thread do frame stage.
        [[nodiscard]] std::uintptr_t get_skybox_material( const char* path );
        void load_skybox_material( const char* path );

        // Patterns + resource system ja resolvidos? Checado antes de qualquer
        // preload pra uma falha transiente nao ser cacheada como permanente.
        [[nodiscard]] static bool skybox_loader_ready( );
        // Quantos quadros pular no set animado (1 = nenhum). Clampado 1..8.
        [[nodiscard]] static int anim_stride( );
        // Carrega mais um naco do set animado dentro do orcamento de tempo do
        // tick. true = set inteiro ja esta em memoria.
        bool advance_anim_preload( int set_index );
        // Consulta pura do estado do preload — nao carrega nada.
        [[nodiscard]] bool anim_preload_complete( int set_index ) const;

        void patch_sun_light( std::uintptr_t object );
        void restore_sun_light( std::uintptr_t object );

        // World Chams/Tint: veredito por material (pintar, pular, sol, nuvem),
        // computado UMA vez por material e reusado pelos frames seguintes. A
        // classificacao por-frame via vfunc do material era a fonte de flicker
        // no vixy antigo (race no deref intermitente -> elem valido pintava so
        // em uns frames; check removido la em 2026-07-12). O cache tira as
        // chamadas virtuais do hot path e some com o race por construcao.
        enum class material_verdict : std::uint8_t { paint, skip, sun, cloud };
        struct material_info
        {
            material_verdict verdict{ material_verdict::paint };
            material_category category{ material_category::world };
            // Transparent props: prop "solto" pelo nome do material (caixa, barril,
            // porta, carro...). No CS2 quase toda parede tambem e' /models/, entao
            // categoria prop sozinha pegava o mapa inteiro.
            bool penetrable{};
        };
        [[nodiscard]] std::optional<material_info> classify_material( std::uintptr_t material ) const;
        // Transparent props em aggregate. O motor recomputa por frame, por
        // fragmento, uma entrada de 16 B (`group+0x28[fragIdx]`) cujo byte +12
        // bit 0 tem que ser igual ao bit 29 da layer pro fragmento entrar na
        // lista visivel dela (sub_180041A00, build 10-07): 1 = so as layers
        // "... Forward Fade" (blendam, sem depth prepass), 0 = prepass + opaco.
        // Escrever no DrawArray chega tarde (ja recalculado); o hook do slot 4
        // da desc (gerador de primitivas, chamado por layer ANTES do culling)
        // marca os fragmentos de prop do grupo na hora certa. Veredito por
        // fragmento cacheado por aggregate (material do descritor de draw).
        // Diagnostico por draw: conta em que layer os props estao sendo desenhados.
        void props_count_layer( std::uintptr_t mesh, std::uintptr_t layer ) const;
        [[nodiscard]] bool is_aggregate_prim( std::uintptr_t mesh ) const;
        std::atomic<std::uintptr_t> m_aggregate_vtable{};
        mutable std::mutex m_frag_mutex{};
        mutable std::unordered_map<std::uintptr_t, std::vector<std::int8_t>> m_frag_verdicts{};
        mutable std::atomic<unsigned> m_frag_flagged{};
        mutable std::atomic<unsigned> m_prop_draws_fade{};
        mutable std::atomic<unsigned> m_prop_draws_other{};
        mutable std::atomic<bool> m_frag_logged{};
        std::chrono::steady_clock::time_point m_props_next_log{};
        bool m_props_vtable_tried{};

        // Cor corrente do world chams (hue cycle aplicado). `seed` espalha o
        // hue por material quando "hue spread" > 0. So aritmetica, sem alocar.
        [[nodiscard]] xdraw::color world_chams_color_now( std::uintptr_t seed ) const;

        // Os draws das SceneObjectDescs rodam em worker threads do render.
        mutable std::shared_mutex m_material_verdict_mutex{};
        mutable std::unordered_map<std::uintptr_t, material_info> m_material_verdicts{};
        // Throttle do debug log ([wchams]): no maximo N linhas por janela.
        mutable std::atomic<std::int64_t> m_debug_window_ms{};
        mutable std::atomic<std::uint32_t> m_debug_window_lines{};
        // Geracao do cache de vereditos. Bump no level shutdown invalida os
        // caches thread-local do classify_material sem precisar visita-los.
        std::atomic<std::uint32_t> m_verdict_generation{ 1 };

        // The engine recreates scene light objects during a map, and a map has
        // several light_environment entities (world + 3d skybox), so the originals
        // are kept per object in a fixed table (no allocation on the render path).
        struct sun_light_state
        {
            std::uintptr_t object{};
            std::array<float, 9> original{};
            std::array<float, 9> patched{};
        };

        static constexpr std::size_t k_max_sun_lights{ 32 };
        // The scene system lights objects from worker threads, so the table needs
        // its own lock — there are only a handful of lights per frame.
        std::mutex m_sun_mutex{};
        std::array<sun_light_state, k_max_sun_lights> m_sun_lights{};
        std::size_t m_sun_light_count{};
        // sun_world_dir: escrito pelos workers do light pass, lido no Present
        std::atomic<float> m_sun_dir[ 3 ]{};
        std::atomic<long long> m_sun_dir_ms{};

        std::vector<skybox_entry> m_skyboxes{};
        std::vector<anim_skybox_entry> m_anim_skyboxes{};
        struct cached_skybox_material
        {
            std::uintptr_t texture_binding{};
            std::uintptr_t material{};
        };

        std::unordered_map<std::string, cached_skybox_material> m_skybox_materials{};
        // Escrito pela thread do frame stage, lido pelo hook de draw do ceu.
        // Atomico e escrito so com o valor final (nunca com 0 transiente),
        // senao o draw pega o buraco entre o clear e o store e o ceu do mapa
        // pisca por um frame a cada troca de frame da animacao.
        std::atomic<std::uintptr_t> m_custom_sky_material{};
        std::atomic<std::uintptr_t> m_animated_sky_material{};
        // Exact material identity, not the menu index; prevents a toggle/set
        // switch from rotating a frame belonging to a different sky.
        std::atomic<std::uintptr_t> m_camera_follow_material{};
        std::recursive_mutex m_sky_draw_mutex{};
        int m_loaded_skybox_index{ -1 };

        // Preload amortizado do set animado: quando animated_skybox e ligado ou
        // troca de set, carrega N frames por tick em background do frame_stage
        // ate cobrir todo o set. Amortiza os ~120-240 loads do primeiro loop
        // (que travava 1-2s em disco quente, ate 5s em disco frio).
        int m_anim_preload_set_index{ -1 };
        std::size_t m_anim_preload_next_frame{};
        // Stride com que o set corrente foi pre-carregado. Se o usuario muda o
        // stride, o conjunto de quadros residentes muda e o preload recomeca.
        int m_anim_preload_stride{ 1 };
        // Instrumentacao do preload: quantos frames e quanto tempo, logado uma
        // vez quando o set fica pronto.
        int m_anim_preload_loaded{};
        std::chrono::steady_clock::time_point m_anim_preload_start{};
        double m_anim_preload_work_ms{};
        double m_anim_preload_peak_ms{};
        int m_anim_preload_slow_calls{};
        int m_anim_preload_failed{};
        // Primeiro tick visto pelo warm; usado pro guard de "engine subindo".
        std::uint64_t m_warm_first_tick{};

        std::uintptr_t m_active_material_binding{};
        std::uintptr_t m_active_original_material{};
        std::uintptr_t m_active_skybox_descriptor{};
        std::array<float, 3> m_active_original_sky_color{};
        bool m_active_sky_tinted{};
    };

    // Sky chams. Trocar o material do proprio draw do ceu nao funciona (o mesh
    // do ceu so serve pro sky.vfx), entao o ceu ganha um domo: prop_dynamic
    // client-side com o skydome do nuke (faces pra dentro, UV de verdade), sem
    // sombra/colisao, seguindo a POSICAO da camera sem girar — e o
    // generate_primitives desenha so a camada do cham nele (draw_ghost).
    class sky_dome
    {
    public:
        static constexpr const char* k_model{ "models/props/de_nuke/hr_nuke/nuke_skydome_001/nuke_skydome_001.vmdl" };

        // Thread do jogo (frame stage 7): cria/move/escala/remove.
        void on_frame_stage( );
        void on_level_shutdown( );
        // Thread de render (generate_primitives): o owner e' o domo?
        [[nodiscard]] bool owns( std::uintptr_t entity ) const
        {
            return entity && entity == this->m_entity.load( std::memory_order_acquire );
        }

    private:
        void remove( );

        std::uint32_t m_handle{ 0xffffffffu };
        std::atomic<std::uintptr_t> m_entity{};
        // Bounds do modelo em escala 1, lidos depois do spawn (0 = ainda nao).
        float m_native_radius{};
        float m_native_center_z{};
        float m_native_min_z{};
        float m_native_max_z{};
        float m_applied_scale{};
        // Log do clamp pelo far plane so quando muda.
        float m_logged_far{};
        bool m_logged_clamped{};
        std::chrono::steady_clock::time_point m_next_attempt{};
        unsigned m_failures{};
    };

    // Kill shockwave: estado do efeito de kill no mundo. trigger/on_frame_stage
    // rodam na thread do jogo (evento player_hurt / frame stage 7); get() roda
    // na thread do Present (postfx) e devolve uma copia em coordenadas de mundo
    // — a projecao fica pro postfx, com a matriz do frame que vai pra tela.
    class kill_wave
    {
    public:
        static constexpr int k_segments{ 16 };
        struct segment
        {
            math::vector3 a{};
            math::vector3 b{};
            float radius{};
        };
        struct snapshot
        {
            bool active{};
            float progress{};          // 0..1 da duracao configurada
            bool center_valid{};
            math::vector3 center{};
            std::array<segment, k_segments> segments{};
            int segment_count{};
        };

        void trigger( std::uintptr_t victim_pawn );
        // Botao "test" do menu: onda na frente da camera, sem mascara.
        void preview( );
        void on_frame_stage( );
        void on_level_shutdown( );
        [[nodiscard]] snapshot get( ) const;

    private:
        [[nodiscard]] static bool read_bones( std::uintptr_t pawn, std::array<math::vector3, 27>& out );

        mutable std::mutex m_mutex{};
        std::uintptr_t m_pawn{};
        std::chrono::steady_clock::time_point m_start{};
        bool m_active{};
        bool m_has_bones{};
        bool m_center_valid{};
        math::vector3 m_center{};
        std::array<math::vector3, 27> m_bones{};
    };

    // Screen fx: animacoes de borda da tela (hit effect + eventos de
    // movimento), desenhadas no postfx. trigger/fire_* rodam na thread do jogo
    // (ou do menu); get() na do Present. Cada slot guarda os parametros do
    // momento do disparo — re-disparar reinicia a animacao.
    class screen_fx
    {
    public:
        enum slot : int { hit, pixel_surf, edge_bug, jump_bug, k_slots };
        // Mesma ordem do `style` em postfx_ps_screen.hlsl e do combo do menu.
        static constexpr int k_style_count{ 8 };
        struct params
        {
            int style{};
            std::array<float, 4> color{ 1.0f, 1.0f, 1.0f, 1.0f };
            bool rainbow{};
            float duration{ 0.75f };
            float strength{ 0.6f };   // 0..1
        };
        struct entry
        {
            params p{};
            float elapsed{};
            float progress{};
            float seed{};
        };
        struct snapshot
        {
            std::array<entry, k_slots> entries{};
            int count{};
        };

        void trigger( int slot, const params& p );
        // Monta os params a partir dos settings (hit effect / movement events).
        void fire_hit( );
        void fire_movement( int slot );
        void clear( );
        [[nodiscard]] snapshot get( ) const;

    private:
        struct state
        {
            bool active{};
            params p{};
            std::chrono::steady_clock::time_point start{};
            float seed{};
        };
        mutable std::mutex m_mutex{};
        std::array<state, k_slots> m_slots{};
        unsigned m_counter{};
    };

    class postfx
    {
    public:
        void apply( IDXGISwapChain* swap_chain, ID3D11Device* device,
                    ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv );
        void on_resize( );
        void shutdown( );
        // Rain droplets reativo: mede pulo/queda/pouso e giro de camera no FSN
        // stage 7 (thread do jogo) e publica em atomics; o Present suaviza/integra.
        void on_frame_stage( );

    private:
        bool ensure_shaders( ID3D11Device* device );
        bool ensure_textures( ID3D11Device* device, ID3D11Texture2D* back_buffer );
        void release_textures( );
        bool set_cb( ID3D11DeviceContext* context, float amount, float k );
        bool set_rain_cb( ID3D11DeviceContext* context );
        bool set_rays_cb( ID3D11DeviceContext* context );
        bool ensure_rays_texture( ID3D11Device* device );
        // Mascara "so mundo" do motion blur / aberracao (R8, ping-pong: a outra
        // e' a do frame guardado no history). nullptr = sem textura neste frame.
        bool ensure_world_mask( ID3D11Device* device );
        void release_world_mask( );
        ID3D11ShaderResourceView* build_world_mask( ID3D11Device* device, ID3D11DeviceContext* context,
                                                    ID3D11Texture2D* back_buffer );
        // Escreve `bytes` crus no cbuffer compartilhado (<= k_cb_bytes).
        bool write_cb( ID3D11DeviceContext* context, const void* data, std::size_t bytes );
        // Looks (nvg/thermal/crt/psychedelic/grade). Cada um copia o backbuffer
        // e desenha de volta no rtv. Ver ordem na apply().
        void apply_nvg( ID3D11Device* device, ID3D11DeviceContext* context,
                        ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        void apply_thermal( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        void apply_grade( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        void apply_psychedelic( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        void apply_crt( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        // Kill shockwave. false = nada a desenhar (sem kill ativo / camera).
        // Um passe por efeito de borda ativo (screen_fx).
        void apply_screen( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer,
                           const screen_fx::entry& fx );
        bool apply_kill( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer,
                         const kill_wave::snapshot& wave );
        void fullscreen_pass( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv,
                              ID3D11PixelShader* ps,
                              ID3D11ShaderResourceView* srv_current,
                              ID3D11ShaderResourceView* srv_history, UINT width = 0, UINT height = 0 );

        ID3D11VertexShader* m_vs{};
        ID3D11PixelShader* m_ps_motion{};
        ID3D11PixelShader* m_ps_chroma{};
        ID3D11PixelShader* m_ps_world_mask{};
        ID3D11PixelShader* m_ps_rain{};
        ID3D11PixelShader* m_ps_rays{};
        ID3D11PixelShader* m_ps_rays_source{};
        ID3D11PixelShader* m_ps_nvg{};
        ID3D11PixelShader* m_ps_thermal{};
        ID3D11PixelShader* m_ps_crt{};
        ID3D11PixelShader* m_ps_psychedelic{};
        ID3D11PixelShader* m_ps_grade{};
        ID3D11PixelShader* m_ps_kill{};
        ID3D11PixelShader* m_ps_screen{};
        // Um cbuffer dinamico pra todos os passes; cada um escreve so o seu
        // struct (WRITE_DISCARD), o resto fica indefinido e ninguem le.
        // 512 por causa do kill (16 capsulas + raios = 384 bytes).
        static constexpr std::size_t k_cb_bytes{ 512 };
        ID3D11Buffer* m_cb{};
        ID3D11SamplerState* m_sampler{};
        ID3D11BlendState* m_blend_opaque{};
        ID3D11RasterizerState* m_rasterizer{};

        ID3D11Texture2D* m_copy_tex{};
        ID3D11ShaderResourceView* m_copy_srv{};
        ID3D11Texture2D* m_hist_tex{};
        ID3D11ShaderResourceView* m_hist_srv{};
        ID3D11Texture2D* m_rays_source_tex{};
        ID3D11ShaderResourceView* m_rays_source_srv{};
        ID3D11RenderTargetView* m_rays_source_rtv{};
        ID3D11Texture2D* m_mask_tex[ 2 ]{};
        ID3D11ShaderResourceView* m_mask_srv[ 2 ]{};
        ID3D11RenderTargetView* m_mask_rtv[ 2 ]{};
        int m_mask_cur{};

        std::uint32_t m_width{};
        std::uint32_t m_height{};
        DXGI_FORMAT m_format{ DXGI_FORMAT_UNKNOWN };
        bool m_hist_valid{};
        std::chrono::steady_clock::time_point m_last_frame{};
        float m_rain_time{};
        float m_rain_flow{};
        // Reacao (so thread do Present): estado suavizado que vai pro cbuffer.
        float m_rain_drift{};   // deslocamento lateral integrado (tela, altura = 1)
        float m_rain_smear{};   // velocidade lateral atual (assinada)
        float m_rain_rush{};    // acelera o escorrimento (pulo/queda/olhar pra cima)
        float m_rain_jolt{};    // impulso do pouso, decai sozinho
        // Publicado pelo on_frame_stage (thread do jogo).
        std::atomic<float> m_react_rush{};
        std::atomic<float> m_react_swing{};
        std::atomic<float> m_react_jolt{};
        // Estado do sampler (so thread do jogo).
        std::chrono::steady_clock::time_point m_react_last{};
        float m_react_yaw{};
        float m_react_pitch{};
        float m_react_fall_peak{};
        bool m_react_has_last{};
        bool m_react_was_ground{ true };
        // Relogio dos looks animados (grao, hue, onda). Mesma regra do rain:
        // anda so com frame real, nunca uptime do processo.
        float m_fx_time{};
        bool m_shaders_ok{};
        bool m_shaders_tried{};

        // ── graphics enhancer ("modo grafico") ─────────────────────────────
        // Shaders criados sob demanda (so quem liga paga); meia resolucao em
        // RGBA16F (bloom sem banding, luma da clarity em alpha), solta no resize.
        bool ensure_gfx_shaders( ID3D11Device* device );
        bool ensure_gfx_textures( ID3D11Device* device );
        void release_gfx_textures( );
        void release_gfx( );
        void apply_gfx( ID3D11Device* device, ID3D11DeviceContext* context,
                        ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer );
        ID3D11PixelShader* m_ps_gfx_down{};
        ID3D11PixelShader* m_ps_gfx_blur{};
        ID3D11PixelShader* m_ps_gfx{};
        ID3D11Texture2D* m_gfx_half_tex[ 2 ]{};
        ID3D11ShaderResourceView* m_gfx_half_srv[ 2 ]{};
        ID3D11RenderTargetView* m_gfx_half_rtv[ 2 ]{};
        std::uint32_t m_gfx_half_w{};
        std::uint32_t m_gfx_half_h{};
        bool m_gfx_shaders_tried{};
        // SSAO (meia-res R16F, ping-pong do blur bilateral) e copia crua do
        // Present pra mascara de HUD (so com SSAO ligado).
        [[nodiscard]] bool gfx_wants_depth( ) const;
        bool ensure_gfx_ao( ID3D11Device* device );
        bool ensure_present_copy( ID3D11Device* device );
        ID3D11PixelShader* m_ps_gfx_ao{};
        ID3D11PixelShader* m_ps_gfx_ao_blur{};
        ID3D11Texture2D* m_gfx_ao_tex[ 2 ]{};
        ID3D11ShaderResourceView* m_gfx_ao_srv[ 2 ]{};
        ID3D11RenderTargetView* m_gfx_ao_rtv[ 2 ]{};
        ID3D11Texture2D* m_present_tex{};
        ID3D11ShaderResourceView* m_present_srv{};
        bool m_present_valid{};
    };

    class smoke
    {
    public:
        void on_render_smoke_pre( ) { this->m_active = true; }
        void on_render_smoke_post( ) { this->m_active = false; }

        void on_map( std::uintptr_t token, std::size_t size, std::uintptr_t buf_ptr );
        void on_unmap( std::uintptr_t token );

    private:
        static inline bool m_active{};
        static inline std::uintptr_t m_buf{};
        static inline std::uintptr_t m_token{};
    };

} // namespace features::world
