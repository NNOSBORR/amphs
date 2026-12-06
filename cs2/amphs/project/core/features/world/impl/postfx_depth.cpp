// Profundidade da cena 3D (captura no meio do frame) + passes que dependem
// dela (puddles, snow cover). Visao geral e contrato em
// postfx/postfx_depth.hpp; HLSL em postfx/postfx_depth.hlsli.
#ifndef AMPHS_POSTFX_DEPTH_TEST
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/deep_snow.hpp>
#include <core/features/world/night_lights.hpp>
#include <core/features/world/flashlight.hpp>
#endif
#include <core/features/world/weather_types.hpp>
#include "postfx/postfx_depth.hpp"

#include "postfx/postfx_vs.inc"
#include "postfx/postfx_ps_depth_resolve.inc"
#include "postfx/postfx_ps_depth_resolve_ms.inc"
#include "postfx/postfx_ps_depth_probe.inc"
#include "postfx/postfx_ps_depth_probe_ms.inc"
#include "postfx/postfx_ps_puddles.inc"
#include "postfx/postfx_ps_snow.inc"
#include "postfx/postfx_ps_depth_debug.inc"
#include "postfx/postfx_ps_hud_stats.inc"
#include "postfx/postfx_ps_snow_objects.inc"
#include "postfx/postfx_ps_exposure.inc"
#include "postfx/postfx_ps_puddles_mid.inc"

// Vista de debug interna (fora do menu): -1 desligado, 0 depth, 1 normals,
// 2 up factor, 3 hud mask. So pra nos — recompilar pra usar.
#ifndef AMPHS_DEPTH_DEBUG_VIEW
#define AMPHS_DEPTH_DEBUG_VIEW -1
#endif

namespace features::world::postfx_depth {

    namespace {

        // Binds minimos do DSV antes do alvo contar como "fim do 3D".
        constexpr UINT k_min_binds{ 2 };
        constexpr int k_max_tracked{ 4 };
        constexpr int k_dsv_cache{ 24 };
        // Abaixo disto (unidades) = viewmodel/mao: passes pulam.
        constexpr float k_viewmodel_cut{ 30.0f };
        // Copia de ate 2 frames atras ainda vale (frame sem captura nao pisca).
        constexpr std::uint64_t k_max_stale_frames{ 2 };
        constexpr std::size_t k_pass_cb_bytes{ 64 };
        // Calibracao do modelo de profundidade (grade de amostras cruas).
        constexpr int k_grid_w{ 32 };
        constexpr int k_grid_h{ 18 };
        constexpr int k_probe_step{ 4 };
        constexpr int k_body_max{ 16 };
        constexpr int k_debug_view{ AMPHS_DEPTH_DEBUG_VIEW };
        // Estatistica da HUD (escolha da copia pre-HUD).
        constexpr int k_stats_w{ 64 };
        constexpr int k_stats_h{ 36 };

        template<class T>
        void safe_release( T*& p )
        {
            if ( p ) { p->Release( ); p = nullptr; }
        }

        enum class family : std::uint8_t { none, d24s8, d32, d32s8, d16 };

        family family_of( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
                return family::d24s8;
            case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT:
                return family::d32;
            case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
                return family::d32s8;
            case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM:
                return family::d16;
            default:
                return family::none;
            }
        }

        DXGI_FORMAT typeless_of( family f )
        {
            switch ( f )
            {
            case family::d24s8: return DXGI_FORMAT_R24G8_TYPELESS;
            case family::d32: return DXGI_FORMAT_R32_TYPELESS;
            case family::d32s8: return DXGI_FORMAT_R32G8X24_TYPELESS;
            case family::d16: return DXGI_FORMAT_R16_TYPELESS;
            default: return DXGI_FORMAT_UNKNOWN;
            }
        }

        DXGI_FORMAT srv_format_of( family f )
        {
            switch ( f )
            {
            case family::d24s8: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            case family::d32: return DXGI_FORMAT_R32_FLOAT;
            case family::d32s8: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            case family::d16: return DXGI_FORMAT_R16_UNORM;
            default: return DXGI_FORMAT_UNKNOWN;
            }
        }

        // Grupo typeless de um formato de cor (copia/resolve so entre o mesmo grupo).
        DXGI_FORMAT color_group( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_R8G8B8A8_UINT: case DXGI_FORMAT_R8G8B8A8_SNORM: case DXGI_FORMAT_R8G8B8A8_SINT:
                return DXGI_FORMAT_R8G8B8A8_TYPELESS;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                return DXGI_FORMAT_B8G8R8A8_TYPELESS;
            case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
                return DXGI_FORMAT_B8G8R8X8_TYPELESS;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_UINT:
                return DXGI_FORMAT_R10G10B10A2_TYPELESS;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM:
            case DXGI_FORMAT_R16G16B16A16_UINT: case DXGI_FORMAT_R16G16B16A16_SNORM: case DXGI_FORMAT_R16G16B16A16_SINT:
                return DXGI_FORMAT_R16G16B16A16_TYPELESS;
            default:
                return f;
            }
        }

        // Copia de profundidade (mesmo tamanho/amostras/formato typeless do DSV).
        struct depth_copy
        {
            ID3D11Texture2D* tex{};
            ID3D11ShaderResourceView* srv{};
            D3D11_TEXTURE2D_DESC desc{};
            family fam{ family::none };

            void release( )
            {
                safe_release( this->srv );
                safe_release( this->tex );
                this->desc = {};
                this->fam = family::none;
            }

            bool ensure( ID3D11Device* device, const D3D11_TEXTURE2D_DESC& src, family f )
            {
                if ( this->tex && this->fam == f && this->desc.Width == src.Width && this->desc.Height == src.Height
                     && this->desc.MipLevels == src.MipLevels && this->desc.SampleDesc.Count == src.SampleDesc.Count
                     && this->desc.SampleDesc.Quality == src.SampleDesc.Quality )
                    return true;
                this->release( );
                D3D11_TEXTURE2D_DESC td{};
                td.Width = src.Width;
                td.Height = src.Height;
                td.MipLevels = src.MipLevels ? src.MipLevels : 1;
                td.ArraySize = 1;
                td.Format = typeless_of( f );
                td.SampleDesc = src.SampleDesc;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->tex ) ) || !this->tex ) { this->release( ); return false; }
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                sd.Format = srv_format_of( f );
                if ( td.SampleDesc.Count > 1 )
                {
                    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                }
                else
                {
                    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    sd.Texture2D.MipLevels = 1;
                }
                if ( FAILED( device->CreateShaderResourceView( this->tex, &sd, &this->srv ) ) ) { this->release( ); return false; }
                this->desc = td;
                this->fam = f;
                return true;
            }
        };

        // Copia de cor do tamanho do backbuffer (SRV so).
        struct color_copy
        {
            ID3D11Texture2D* tex{};
            ID3D11ShaderResourceView* srv{};
            UINT width{}, height{};
            DXGI_FORMAT format{ DXGI_FORMAT_UNKNOWN };

            void release( )
            {
                safe_release( this->srv );
                safe_release( this->tex );
                this->width = this->height = 0;
                this->format = DXGI_FORMAT_UNKNOWN;
            }

            bool ensure( ID3D11Device* device, const D3D11_TEXTURE2D_DESC& bb )
            {
                if ( this->tex && this->width == bb.Width && this->height == bb.Height && this->format == bb.Format ) return true;
                this->release( );
                D3D11_TEXTURE2D_DESC td{};
                td.Width = bb.Width;
                td.Height = bb.Height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = bb.Format;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->tex ) ) || !this->tex ) { this->release( ); return false; }
                if ( FAILED( device->CreateShaderResourceView( this->tex, nullptr, &this->srv ) ) ) { this->release( ); return false; }
                this->width = bb.Width;
                this->height = bb.Height;
                this->format = bb.Format;
                return true;
            }
        };

        struct tracked_dsv
        {
            ID3D11Texture2D* tex{};          // ref nossa, solta no fim do frame
            D3D11_TEXTURE2D_DESC desc{};
            UINT binds{};                    // total no frame
            UINT segment_binds{};            // desde o ultimo clear
            float clear_value{ -1.0f };      // valor do clear que abriu o segmento atual
        };

        struct dsv_slot
        {
            ID3D11DepthStencilView* dsv{};   // so identidade
            int index{ -1 };                 // -1 = rejeitado (shadow map etc.)
        };

        struct resolve_cb
        {
            float lin_a, lin_b, inv_l, clear_value;
            float src_w, src_h, has_fg, sky_value;
            float reversed, pad0, pad1, pad2;
        };
        static_assert( sizeof( resolve_cb ) == 48 );

        struct probe_cb
        {
            float src_w, src_h, step_px, pad0;
            float grid_w, grid_h, pad1, pad2;
        };

        struct snow_cb
        {
            float amount, sparkle, noise_scale, hud_protect;
            float color[ 4 ];
            float time, fade_near, fade_far, pad0;
        };
        static_assert( sizeof( snow_cb ) == 48 );

        struct puddle_cb
        {
            float amount, reflection, ripple, raining;
            float wet, noise_scale, hud_protect, time;
            float sky_tint[ 4 ];
            float has_scene_ref, pad0, pad1, pad2;   // 0 = sem copia pre-HUD: reflexo so do ceu/ambiente
        };
        static_assert( sizeof( puddle_cb ) == 64 );

        // Puddles v2 (11-13): pocas no MEIO do frame (postfx_ps_puddles_mid.hlsl).
        struct puddle_mid_cb
        {
            float amount, reflection, patches, raining;
            float time, has_sky_map, has_exposure, outdoor_only;
            float sky_tint[ 4 ];   // rgb = ceu em multiplos da exposicao (reserva do reflexo)
            float ripple, pad0, pad1, pad2;
        };
        static_assert( sizeof( puddle_mid_cb ) == 64 );

        struct debug_cb
        {
            float mode, pad0, pad1, pad2;
        };

        // Espelha BodyCB de postfx_surface.hlsli.
        struct body_cb
        {
            float info[ 4 ];
            float seg[ k_body_max ][ 4 ];
            float rng[ k_body_max ][ 4 ];
        };
        static_assert( sizeof( body_cb ) == 16 * ( 1 + 2 * k_body_max ) );

        struct body_segment
        {
            float a[ 3 ];
            float b[ 3 ];
            float radius;
        };

        // Calibracao: amostras cruas (centro, +x, +y) com o raio de cada uma.
        struct calib_cell
        {
            double ray[ 3 ][ 3 ];
            float d[ 3 ];
        };

        struct probe_slot
        {
            ID3D11Texture2D* staging{};
            bool pending{};
            std::uint64_t frame{};
            double m[ 4 ][ 4 ]{};
            double a{}, b{};
            float clear{};
            float src_w{}, src_h{};
        };

        struct module_state
        {
            // ── captura (thread de render) ──
            std::atomic<bool> active{};
            std::atomic<unsigned> om_other_contexts{};
            bool in_present{};
            IDXGISwapChain* swap_chain{};          // identidade
            ID3D11DeviceContext* immediate{};      // identidade (vive com o device)
            ID3D11Texture2D* back_buffer{};        // identidade, renovada a cada Present
            D3D11_TEXTURE2D_DESC bb_desc{};

            std::array<tracked_dsv, k_max_tracked> dsvs{};
            int dsv_count{};
            std::array<dsv_slot, k_dsv_cache> cache{};
            int cache_count{};
            bool bb_bound{};                       // fim do 3D detectado neste frame
            unsigned om_immediate{};
            unsigned bb_binds{};

            // ── referencia pre-HUD ──
            // Alvo = textura onde a imagem final e' montada: o backbuffer, ou a
            // fonte aprendida (o frame anterior copiou/resolveu ela no backbuffer
            // depois de receber draws => a HUD e' desenhada nela).
            ID3D11Resource* rt0{};                 // RT0 ligado agora (identidade)
            bool rt0_is_bb{};
            bool rt0_is_target{};
            bool hud_armed{};                      // alvo ligado depois do 3D (fallback sem hooks de draw)
            struct rt_stat { ID3D11Resource* res; UINT draws; };
            std::array<rt_stat, 16> rts{};         // RTs candidatas (tamanho/grupo do backbuffer) com draws depois do 3D
            int rt_count{};
            int rt0_index{ -1 };
            int last_bb_write{};                   // 0 nada, 1 draw, 2 copy, 3 resolve
            ID3D11Resource* last_bb_src{};         // ref nossa (fonte da ultima copia pro backbuffer)
            ID3D11Resource* learned_src{};         // ref nossa (alvo aprendido)
            bool internal{};                       // nossas copias no meio do frame (reentrada)
            bool draw_hooks{};                     // hooks de draw/copia ja chamaram

            depth_copy raw{};
            depth_copy fg{};
            ID3D11Texture2D* raw_source{};         // identidade do DSV copiado neste frame
            UINT raw_segment_binds{};
            std::uint64_t raw_frame{};
            bool fg_valid{};
            float raw_clear{ -1.0f };              // persiste entre frames
            const char* raw_reason{ "none" };
            // Copias pre-HUD: depois da 1a/2a/3a escrita no alvo apos o 3D (o CS2
            // desenha a cena e um passe de tela no alvo antes da HUD). A estatistica
            // da HUD escolhe qual usar: a ultima que ainda nao tem HUD.
            std::array<color_copy, 3> refs{};
            std::array<bool, 3> ref_ok{};
            std::array<const char*, 3> ref_reason{};
            std::array<bool, 3> ref_from_bb_copy{};      // copia/resolve DENTRO do backbuffer
            int ref_count{};                       // escritas capturadas neste frame
            int ref_sel{};                         // copia escolhida
            int ref_used{ -1 };                    // copia ligada neste frame (-1 = nenhuma)
            int ref_vote{};
            int ref_votes{};
            DXGI_FORMAT final_resolve_fmt{ DXGI_FORMAT_UNKNOWN };

            // Estatistica da HUD (grade lida de forma assincrona).
            struct stats_slot { ID3D11Texture2D* staging; bool pending; std::uint64_t frame; int valid; };
            ID3D11Texture2D* stats_tex{};
            ID3D11RenderTargetView* stats_rtv{};
            std::array<stats_slot, 2> stats{};
            std::uint64_t last_stats_frame{};
            std::array<float, 3> coverage{};          // escrita 2 mudou / escrita 3 mudou / UI na tela

            // ── object snow: neve no topo de props NO MEIO do frame ──
            // Gatilho plugavel: (a) ponto do motor (fronteira opaco -> translucido
            // da view principal, hook de engenharia reversa) chama
            // object_snow_point( ); (b) sem ele, heuristica de estado D3D: primeiro
            // draw no RT da cena com o DSV da cena ligado, blend ligado e escrita de
            // depth desligada, depois de >= N draws opacos (escrita de depth ligada).
            bool obj_wanted{};                     // decidido no Present anterior
            bool obj_done{};                       // ja tentou neste frame
            bool obj_engine_trigger{};             // (a) disponivel: heuristica desliga
            bool blend_on{};                       // estado atual do motor (OMSetBlendState)
            bool depth_write{ true };              // estado atual do motor (OMSetDepthStencilState)
            ID3D11BlendState* last_blend{};        // cache de identidade
            bool last_blend_on{};
            ID3D11DepthStencilState* last_ds{};
            bool last_ds_write{ true };
            bool rt0_is_scene{};                   // RT0 ligado junto com o DSV da cena (mesmas amostras)
            int scene_dsv_index{ -1 };
            UINT opaque_draws{};                   // draws com escrita de depth no DSV da cena, neste frame
            UINT late_opaque{};                    // ... depois do 1o pass (cobertos pelos incrementais)
            int obj_runs_frame{};                  // passes neste frame (1o + incrementais, max 3)
            UINT opaque_at_last_run{};
            ID3D11Texture2D* lin_prev{};           // profundidade linear do pass anterior (incremental)
            ID3D11ShaderResourceView* lin_prev_srv{};
            // Pixels escritos (occlusion query no draw da neve, lida 2+ frames depois).
            struct px_query { ID3D11Query* q; bool pending; std::uint64_t frame; };
            std::array<px_query, 4> px_queries{};
            // Diagnostico 1 Hz.
            std::chrono::steady_clock::time_point obj_next_log{};
            unsigned obj_sec_frames{}, obj_sec_runs{}, obj_sec_incr{}, obj_sec_no_trigger{}, obj_sec_trigger_frames{};
            unsigned obj_sec_engine{};
            // Gatilho do motor (scene_layers): par RT/DSV da cena rastreado no OM
            // (o OM dentro do callback nao e' confiavel) e ultimo frame que disparou.
            ID3D11RenderTargetView* scene_rtv{};   // ref nossa, solta no fim do frame
            std::uint64_t engine_fire_frame{};
            const char* engine_status{ "not installed" };
            unsigned long long obj_sec_pixels{}, obj_sec_opaque{}, obj_sec_late{};
            struct reason_count { const char* name; unsigned count; };
            std::array<reason_count, 12> obj_sec_reasons{};
            // Faixa do viewport: candidata precisa vencer 20 frames seguidos pra trocar.
            float vp_cand_min{}, vp_cand_max{};
            int vp_cand_frames{};
            depth_copy obj_raw{};                  // copia do DSV da cena no ponto do pass
            ID3D11Texture2D* obj_color{};          // cor da cena resolvida no ponto do pass
            ID3D11ShaderResourceView* obj_color_srv{};
            D3D11_TEXTURE2D_DESC obj_color_desc{};
            ID3D11PixelShader* ps_obj_snow{};
            // Deep snow: DSV NOSSO na textura de depth da cena (identidade
            // conferida a cada pass; a view segura uma ref da textura).
            ID3D11DepthStencilView* deep_dsv{};
            ID3D11Texture2D* deep_dsv_tex{};
            // Exposicao suavizada (log, RT 1x1 R16F, mistura por BLEND_FACTOR).
            ID3D11PixelShader* ps_exposure{};
            ID3D11Texture2D* exp_tex{};
            ID3D11RenderTargetView* exp_rtv{};
            ID3D11ShaderResourceView* exp_srv{};
            ID3D11BlendState* blend_factor{};
            // 2o pass da exposicao: max(antigo, novo) = sobe na hora, desce devagar.
            ID3D11BlendState* blend_max{};
            // Pocas no meio do frame (postfx_ps_puddles_mid.hlsl).
            ID3D11PixelShader* ps_puddles_mid{};
            bool exp_valid{};
            float exp_last_time{};
            ID3D11BlendState* blend_alpha{};
            float ground_z{};                      // pe do jogador local (Present anterior)
            bool ground_valid{};
            const char* obj_status{ "idle" };
            unsigned obj_runs{};
            unsigned obj_skips{};
            unsigned puddle_runs{};                // passes de poca desenhados (log 1x)
            float ui_coverage{};

            // ── dump de diagnostico (1 frame) ──
            struct dump_res { const void* ptr; UINT w, h, samples, bind; DXGI_FORMAT fmt; };
            struct dump_event { char kind; UINT draws; int a; int b; UINT n; float v; };
            bool dumping{};
            int dumps_left{ 2 };
            std::uint64_t active_since{};
            std::uint64_t next_dump_frame{};
            std::array<dump_event, 384> dump_ev{};
            int dump_count{};
            std::array<dump_res, 64> dump_tab{};
            int dump_tab_count{};
            UINT draws_since_event{};

            // ── Present ──
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps_resolve{};
            ID3D11PixelShader* ps_resolve_ms{};
            ID3D11PixelShader* ps_probe{};
            ID3D11PixelShader* ps_probe_ms{};
            ID3D11PixelShader* ps_puddles{};
            ID3D11PixelShader* ps_snow{};
            ID3D11PixelShader* ps_debug{};
            ID3D11PixelShader* ps_stats{};
            ID3D11Buffer* pass_cb{};
            ID3D11Buffer* depth_cb{};
            ID3D11Buffer* body_buf{};
            ID3D11SamplerState* sampler_linear{};
            ID3D11SamplerState* sampler_point{};
            ID3D11BlendState* blend{};
            ID3D11RasterizerState* raster{};
            bool shaders_ok{};
            bool shaders_tried{};

            ID3D11Texture2D* lin_tex{};
            ID3D11ShaderResourceView* lin_srv{};
            ID3D11RenderTargetView* lin_rtv{};
            color_copy orig{};                     // cor do Present antes dos nossos passes
            color_copy work{};                     // cor atual entre passes
            UINT width{}, height{};

            // ── calibracao do modelo de profundidade ──
            ID3D11Texture2D* probe_tex{};
            ID3D11RenderTargetView* probe_rtv{};
            std::array<probe_slot, 2> probes{};
            std::uint64_t last_probe_frame{};
            std::array<calib_cell, k_grid_w * k_grid_h> cells{};
            int cell_count{};
            bool job{};
            int job_stage{};                       // 0 grosso, 1 fino
            int job_next{};
            double job_a{}, job_b{};
            double job_best{}, job_best_score{ 1e9 }, job_current_score{ 1e9 }, job_center{};
            double cal_delta{};                    // somado ao A do modelo
            double cal_pending{ 1e9 };             // aguardando confirmacao
            std::uint64_t cal_key{};               // 0 = sem modelo base ainda
            double cal_sanity{};                   // ultimo delta sugerido pela sonda com o viewport valido

            // ── faixa de profundidade do viewport do 3D (RSSetViewports) ──
            // O CS2 desenha o mundo com MaxDepth 0.95: d_buffer = Min + (Max-Min)*d_ndc.
            // Lida direto do estado do contexto, nao precisa de busca.
            float vp_min{ 0.0f }, vp_max{ 1.0f };  // viewport atual do contexto
            bool vp_known{};                       // algum RSSetViewports ja passou pelo hook
            bool scene_dsv_bound{};                // DSV da cena ligado agora
            struct vp_bucket { float min, max; UINT votes; };
            std::array<vp_bucket, 4> vp_buckets{}; // faixas usadas com o DSV da cena neste frame
            int vp_bucket_count{};
            float scene_vp_min{ 0.0f }, scene_vp_max{ 1.0f };
            bool scene_vp_valid{};                 // persiste entre frames
            bool cal_reversed{};
            double cal_near{}, cal_far{};
            float cal_score_logged{};

            body_cb body{};

            std::uint64_t frame{ 1 };
            std::uint64_t prepared_frame{};
            bool prepared_ok{};
            depth_constants cb{};
            double model_a{}, model_b{};           // modelo em uso (com calibracao)
            double model_m[ 4 ][ 4 ]{};
            float time{};
            std::chrono::steady_clock::time_point last_time{};
            bool requested{};
            bool requested_last{};

            bool bound{};
            ID3D11ShaderResourceView* saved_srv[ 4 ]{};   // t2..t5
            ID3D11SamplerState* saved_sampler{};
            ID3D11Buffer* saved_cb[ 2 ]{};                // b1..b2

            // diag
            std::chrono::steady_clock::time_point next_log{};
            char last_status[ 192 ]{};
            bool log_matrix_ok{ true };
            bool log_reversed_m{};
            bool log_reversed_d{};
            float log_near{};
            float log_far{};
        };

        module_state g_state{};

        // ── settings ──

        bool weather_effect_on( world_weather::type t )
        {
            const auto& w = settings::g_world.m_weather;
            if ( !w.enabled.value ) return false;
            const int i = world_weather::index( t );
            if ( i < 0 ) return false;
            return w.selection_initialized.value ? static_cast< bool >( w.effects.values[ i ] ) : w.type.value == t;
        }

        bool raining( )
        {
            return weather_effect_on( world_weather::type::rain ) || settings::g_world.m_weather.rain_droplets.value;
        }

        // 2026-10-06 noite: snow cover / puddles sairam da tela e viraram
        // material de verdade no chao (world/impl/surface_weather.cpp). Os
        // passes de tela pintavam por cima de smoke/molotov (sem depth),
        // sumiam perto da camera e brigavam com a HUD. Ficam desligados aqui;
        // a captura de depth continua servindo o SSAO (request( )).
        constexpr bool k_screen_space_surface = false;

        bool snow_on( )
        {
            if constexpr ( !k_screen_space_surface ) return false;
            const auto& w = settings::g_world.m_weather;
            return w.snow_cover.value || ( w.snow_cover_auto.value && weather_effect_on( world_weather::type::snow ) );
        }

        bool puddles_on( )
        {
            if constexpr ( !k_screen_space_surface ) return false;
            const auto& w = settings::g_world.m_weather;
            return w.puddles.value || ( w.puddles_auto.value && raining( ) );
        }

        int debug_view( ) { return k_debug_view; }

        // "snow on objects": neve de verdade no chao (surface_weather) + topo de
        // props por este pass no meio do frame.
        bool objects_paint_on( )
        {
            const auto& w = settings::g_world.m_weather;
            const bool snow = w.snow_cover.value || ( w.snow_cover_auto.value && weather_effect_on( world_weather::type::snow ) );
            return snow && w.snow_on_objects.value;
        }

        // Deep snow (malha 3D, deep_snow.cpp) desenha no MESMO ponto do frame.
        bool deep_snow_on( )
        {
#ifndef AMPHS_POSTFX_DEPTH_TEST
            return deep_snow::enabled( );
#else
            return false;
#endif
        }

        // Night lights: lampadas alem das 32 dlights do motor (night_lights.cpp).
        bool night_lights_on( )
        {
#ifndef AMPHS_POSTFX_DEPTH_TEST
            return night_lights::gpu_wanted( );
#else
            return false;
#endif
        }

        // Flashlight: cone de luz da camera (flashlight.cpp), mesmo pass das night lights.
        bool flashlight_on( )
        {
#ifndef AMPHS_POSTFX_DEPTH_TEST
            return flashlight::gpu_wanted( );
#else
            return false;
#endif
        }

        // Puddles v2 (11-13): as POCAS (manchas d'agua com reflexo) no meio do
        // frame, por cima do chao molhado do surface_weather. Mesma regra de liga
        // do material (wet_wanted): checkbox, ou "auto" enquanto chove.
        bool puddles_mid_on( )
        {
            const auto& w = settings::g_world.m_weather;
            return w.puddles.value || ( w.puddles_auto.value && raining( ) );
        }

        // Pass do meio do frame: pintura do topo dos props, neve funda, pocas, night lights e/ou flashlight.
        bool object_snow_on( ) { return objects_paint_on( ) || deep_snow_on( ) || puddles_mid_on( ) || night_lights_on( ) || flashlight_on( ); }

        bool settings_want( ) { return snow_on( ) || puddles_on( ) || debug_view( ) >= 0 || object_snow_on( ); }

        float param( float v, float fallback, float lo, float hi )
        {
            return std::isfinite( v ) ? std::clamp( v, lo, hi ) : fallback;
        }

        // ── rastreio de DSV (thread de render) ──

        bool matches_scene( const D3D11_TEXTURE2D_DESC& td )
        {
            const auto& bb = g_state.bb_desc;
            if ( !bb.Width || !bb.Height || td.ArraySize != 1 || family_of( td.Format ) == family::none ) return false;
            if ( td.Width * 100ull < bb.Width * 45ull || td.Height * 100ull < bb.Height * 45ull ) return false;
            if ( td.Width > bb.Width * 2u + 2u || td.Height > bb.Height * 2u + 2u ) return false;
            // Mesmo aspecto (+-2%): shadow atlas/cubemaps sao quadrados.
            const double lhs = static_cast< double >( td.Width ) * bb.Height;
            const double rhs = static_cast< double >( td.Height ) * bb.Width;
            return std::fabs( lhs - rhs ) <= 0.02 * rhs;
        }

        int classify_dsv( ID3D11DepthStencilView* dsv )
        {
            for ( int i = 0; i < g_state.cache_count; ++i )
                if ( g_state.cache[ i ].dsv == dsv ) return g_state.cache[ i ].index;

            int index = -1;
            D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
            dsv->GetDesc( &vd );
            const bool view_ok = ( vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D && vd.Texture2D.MipSlice == 0 )
                              || vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DMS;
            if ( view_ok )
            {
                ID3D11Resource* resource{};
                dsv->GetResource( &resource );
                ID3D11Texture2D* tex{};
                if ( resource && SUCCEEDED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &tex ) ) ) && tex )
                {
                    for ( int i = 0; i < g_state.dsv_count; ++i )
                        if ( g_state.dsvs[ i ].tex == tex ) index = i;
                    if ( index < 0 && g_state.dsv_count < k_max_tracked )
                    {
                        D3D11_TEXTURE2D_DESC td{};
                        tex->GetDesc( &td );
                        if ( matches_scene( td ) )
                        {
                            index = g_state.dsv_count++;
                            g_state.dsvs[ index ] = tracked_dsv{ tex, td, 0, 0, -1.0f };
                            tex = nullptr; // a ref do QueryInterface fica com o rastreio
                        }
                    }
                    safe_release( tex );
                }
                safe_release( resource );
            }
            if ( g_state.cache_count < k_dsv_cache )
                g_state.cache[ g_state.cache_count++ ] = { dsv, index };
            return index;
        }

        int best_candidate( )
        {
            int best = -1;
            for ( int i = 0; i < g_state.dsv_count; ++i )
                if ( best < 0 || g_state.dsvs[ i ].binds >= g_state.dsvs[ best ].binds ) best = i;
            return best;
        }

        bool scene_seen( )
        {
            const int best = best_candidate( );
            return best >= 0 && g_state.dsvs[ best ].binds >= k_min_binds;
        }

        bool copy_depth( depth_copy& dst, const tracked_dsv& src )
        {
            if ( !g_state.immediate || !src.tex ) return false;
            ID3D11Device* device{};
            g_state.immediate->GetDevice( &device );
            if ( !device ) return false;
            const bool ok = dst.ensure( device, src.desc, family_of( src.desc.Format ) );
            device->Release( );
            if ( !ok ) return false;
            g_state.internal = true;
            g_state.immediate->CopyResource( dst.tex, src.tex );
            g_state.internal = false;
            return true;
        }

        void capture_world( int index, const char* reason )
        {
            auto& t = g_state.dsvs[ index ];
            if ( !copy_depth( g_state.raw, t ) ) return;
            if ( t.clear_value >= 0.0f ) g_state.raw_clear = t.clear_value;
            g_state.raw_source = t.tex;
            g_state.raw_segment_binds = t.segment_binds;
            g_state.raw_frame = g_state.frame;
            g_state.fg_valid = false;
            g_state.raw_reason = reason;
        }

        // Fim do 3D (primeira escrita no alvo sem o DSV da cena).
        void end_of_3d( )
        {
            const int best = best_candidate( );
            if ( best < 0 ) return;
            g_state.bb_bound = true;
            auto& t = g_state.dsvs[ best ];
            const bool world_saved = g_state.raw_frame == g_state.frame && g_state.raw_source == t.tex
                                  && t.segment_binds < g_state.raw_segment_binds;
            if ( world_saved )
            {
                // Mundo copiado antes de um clear; o que veio depois (viewmodel) e' a camada da frente.
                if ( t.segment_binds > 0 && copy_depth( g_state.fg, t ) ) g_state.fg_valid = true;
                return;
            }
            capture_world( best, "end of 3d" );
        }

        bool texture_desc( ID3D11Resource* r, D3D11_TEXTURE2D_DESC& out )
        {
            if ( !r ) return false;
            D3D11_RESOURCE_DIMENSION dim{};
            r->GetType( &dim );
            if ( dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D ) return false;
            static_cast< ID3D11Texture2D* >( r )->GetDesc( &out );
            return true;
        }

        ID3D11Resource* back_buffer_res( ) { return static_cast< ID3D11Resource* >( g_state.back_buffer ); }
        ID3D11Resource* target( ) { return g_state.learned_src ? g_state.learned_src : back_buffer_res( ); }

        // Copia a cena sem HUD de `src` (alvo: backbuffer, ou a RT final aprendida,
        // que no CS2 e' MSAA 4x R8G8B8A8_TYPELESS). Mesmo grupo de formato do
        // backbuffer: a mascara compara bits com o Present. MSAA = resolve com o
        // mesmo formato que o motor usa no resolve final pro backbuffer.
        void capture_ref( ID3D11Resource* src, const char* reason )
        {
            if ( g_state.ref_count >= 3 ) return;
            const int slot = g_state.ref_count++;
            g_state.ref_ok[ slot ] = false;
            g_state.ref_from_bb_copy[ slot ] = false;
            g_state.ref_reason[ slot ] = reason;
            const auto& bb = g_state.bb_desc;
            D3D11_TEXTURE2D_DESC sd{};
            if ( !src || !texture_desc( src, sd ) || sd.Width != bb.Width || sd.Height != bb.Height || sd.ArraySize != 1
                 || sd.MipLevels != 1 || bb.SampleDesc.Count != 1 )
            {
                g_state.ref_reason[ slot ] = "ref size mismatch";
                return;
            }
            if ( color_group( sd.Format ) != color_group( bb.Format ) )
            {
                g_state.ref_reason[ slot ] = "ref format mismatch";
                return;
            }
            ID3D11Device* device{};
            g_state.immediate->GetDevice( &device );
            if ( !device ) return;
            const bool ok = g_state.refs[ slot ].ensure( device, bb );
            device->Release( );
            if ( !ok ) return;
            g_state.internal = true;
            if ( sd.SampleDesc.Count > 1 )
            {
                const DXGI_FORMAT f = g_state.final_resolve_fmt;
                const DXGI_FORMAT fmt = color_group( f ) == color_group( bb.Format ) && f != color_group( bb.Format ) ? f : bb.Format;
                g_state.immediate->ResolveSubresource( g_state.refs[ slot ].tex, 0, src, 0, fmt );
            }
            else
            {
                g_state.immediate->CopyResource( g_state.refs[ slot ].tex, src );
            }
            g_state.internal = false;
            g_state.ref_ok[ slot ] = true;
        }

        const char* draw_reason( int slot )
        {
            constexpr const char* k_names[ 3 ]{ "draw 1", "draw 2", "draw 3" };
            return k_names[ std::clamp( slot, 0, 2 ) ];
        }

        ID3D11Resource* rtv_resource( ID3D11RenderTargetView* rtv )
        {
            if ( !rtv ) return nullptr;
            ID3D11Resource* resource{};
            rtv->GetResource( &resource );
            // So identidade: o RTV ligado mantem o recurso vivo durante o uso.
            if ( resource ) resource->Release( );
            return resource;
        }

        int rt_stat_index( ID3D11Resource* res, bool add )
        {
            for ( int i = 0; i < g_state.rt_count; ++i )
                if ( g_state.rts[ i ].res == res ) return i;
            if ( !add || g_state.rt_count >= static_cast< int >( g_state.rts.size( ) ) ) return -1;
            g_state.rts[ g_state.rt_count ] = { res, 0 };
            return g_state.rt_count++;
        }

        // ── dump ──

        int dump_id( ID3D11Resource* r )
        {
            if ( !r ) return -1;
            for ( int i = 0; i < g_state.dump_tab_count; ++i )
                if ( g_state.dump_tab[ i ].ptr == r ) return i;
            if ( g_state.dump_tab_count >= static_cast< int >( g_state.dump_tab.size( ) ) ) return 99;
            module_state::dump_res info{ r, 0, 0, 0, 0, DXGI_FORMAT_UNKNOWN };
            D3D11_TEXTURE2D_DESC td{};
            if ( texture_desc( r, td ) )
            {
                info.w = td.Width; info.h = td.Height; info.samples = td.SampleDesc.Count;
                info.bind = td.BindFlags; info.fmt = td.Format;
            }
            g_state.dump_tab[ g_state.dump_tab_count ] = info;
            return g_state.dump_tab_count++;
        }

        int dump_dsv_id( ID3D11DepthStencilView* dsv )
        {
            if ( !dsv ) return -1;
            ID3D11Resource* r{};
            dsv->GetResource( &r );
            const int id = dump_id( r );
            safe_release( r );
            return id;
        }

        void dump_push( char kind, int a, int b, UINT n, float v )
        {
            if ( !g_state.dumping || g_state.dump_count >= static_cast< int >( g_state.dump_ev.size( ) ) ) return;
            g_state.dump_ev[ g_state.dump_count++ ] = { kind, g_state.draws_since_event, a, b, n, v };
            g_state.draws_since_event = 0;
        }

        void dump_write( )
        {
            const int bb_id = dump_id( back_buffer_res( ) );
            const int target_id = dump_id( target( ) );
            diag::writef( diag::level::info,
                          "[depth] dump frame=%llu bb=#%d target=#%d learned=%d draw_hooks=%d scene_done=%d depth=%s fg=%d refs=%d sel=%d cov=%.2f/%.2f/%.2f ui=%.2f trusted=%d last_bb_write=%d events=%d",
                          static_cast< unsigned long long >( g_state.frame ), bb_id, target_id, g_state.learned_src ? 1 : 0,
                          g_state.draw_hooks ? 1 : 0, g_state.bb_bound ? 1 : 0, g_state.raw_reason, g_state.fg_valid ? 1 : 0,
                          g_state.ref_count, g_state.ref_sel, g_state.coverage[ 0 ], g_state.coverage[ 1 ], g_state.coverage[ 2 ],
                          g_state.ui_coverage, g_state.ref_used >= 0 ? 1 : 0, g_state.last_bb_write, g_state.dump_count );
            for ( int i = 0; i < g_state.dump_count; ++i )
            {
                const auto& e = g_state.dump_ev[ i ];
                switch ( e.kind )
                {
                case 'O':
                    diag::writef( diag::level::info, "[depth]  %3d OM   draws_before=%u rtvs=%u rt0=#%d dsv=#%d", i, e.draws, e.n, e.a, e.b );
                    break;
                case 'C':
                    diag::writef( diag::level::info, "[depth]  %3d CLR  draws_before=%u dsv=#%d depth=%.3f", i, e.draws, e.a, e.v );
                    break;
                default:
                    diag::writef( diag::level::info, "[depth]  %3d %s draws_before=%u dst=#%d src=#%d", i,
                                  e.kind == 'Y' ? "COPY" : e.kind == 'R' ? "CPRG" : "RSLV", e.draws, e.a, e.b );
                    break;
                }
            }
            diag::writef( diag::level::info, "[depth]  end  draws_after_last=%u", g_state.draws_since_event );
            for ( int i = 0; i < g_state.dump_tab_count; ++i )
            {
                const auto& r = g_state.dump_tab[ i ];
                diag::writef( diag::level::info, "[depth]  res #%d %ux%u fmt=%u ms=%u bind=0x%x%s%s", i, r.w, r.h,
                              static_cast< unsigned >( r.fmt ), r.samples, r.bind,
                              r.ptr == back_buffer_res( ) ? " BACKBUFFER" : "", r.ptr == g_state.learned_src ? " LEARNED" : "" );
            }
        }

        void reset_frame_tracking( )
        {
            for ( int i = 0; i < g_state.dsv_count; ++i ) safe_release( g_state.dsvs[ i ].tex );
            g_state.dsvs = {};
            g_state.dsv_count = 0;
            g_state.cache_count = 0;
            g_state.bb_bound = false;
            g_state.hud_armed = false;
            g_state.ref_count = 0;
            g_state.om_immediate = 0;
            g_state.bb_binds = 0;
            g_state.raw_source = nullptr;
            g_state.vp_bucket_count = 0;
            g_state.rt0_is_scene = false;
            g_state.scene_dsv_index = -1;
            safe_release( g_state.scene_rtv );
            g_state.scene_dsv_bound = false;
            g_state.rt0 = nullptr;
            g_state.rt0_is_bb = g_state.rt0_is_target = false;
            g_state.rt_count = 0;
            g_state.rt0_index = -1;
            g_state.last_bb_write = 0;
            safe_release( g_state.last_bb_src );
            g_state.dump_count = 0;
            g_state.dump_tab_count = 0;
            g_state.draws_since_event = 0;
        }

        // ── Present ──

        bool ensure_shaders( ID3D11Device* device )
        {
            if ( g_state.shaders_ok ) return true;
            if ( g_state.shaders_tried ) return false;
            g_state.shaders_tried = true;

            const auto ps = [ device ]( const BYTE* code, std::size_t size, ID3D11PixelShader** out )
                { return SUCCEEDED( device->CreatePixelShader( code, size, nullptr, out ) ); };
            if ( FAILED( device->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g_state.vs ) ) ) return false;
            if ( !ps( g_postfx_ps_depth_resolve_bytecode, sizeof( g_postfx_ps_depth_resolve_bytecode ), &g_state.ps_resolve ) ) return false;
            if ( !ps( g_postfx_ps_depth_resolve_ms_bytecode, sizeof( g_postfx_ps_depth_resolve_ms_bytecode ), &g_state.ps_resolve_ms ) ) return false;
            if ( !ps( g_postfx_ps_depth_probe_bytecode, sizeof( g_postfx_ps_depth_probe_bytecode ), &g_state.ps_probe ) ) return false;
            if ( !ps( g_postfx_ps_depth_probe_ms_bytecode, sizeof( g_postfx_ps_depth_probe_ms_bytecode ), &g_state.ps_probe_ms ) ) return false;
            if ( !ps( g_postfx_ps_puddles_bytecode, sizeof( g_postfx_ps_puddles_bytecode ), &g_state.ps_puddles ) ) return false;
            if ( !ps( g_postfx_ps_snow_bytecode, sizeof( g_postfx_ps_snow_bytecode ), &g_state.ps_snow ) ) return false;
            if ( !ps( g_postfx_ps_depth_debug_bytecode, sizeof( g_postfx_ps_depth_debug_bytecode ), &g_state.ps_debug ) ) return false;
            if ( !ps( g_postfx_ps_hud_stats_bytecode, sizeof( g_postfx_ps_hud_stats_bytecode ), &g_state.ps_stats ) ) return false;
            if ( !ps( g_postfx_ps_snow_objects_bytecode, sizeof( g_postfx_ps_snow_objects_bytecode ), &g_state.ps_obj_snow ) ) return false;
            if ( !ps( g_postfx_ps_exposure_bytecode, sizeof( g_postfx_ps_exposure_bytecode ), &g_state.ps_exposure ) ) return false;
            if ( !ps( g_postfx_ps_puddles_mid_bytecode, sizeof( g_postfx_ps_puddles_mid_bytecode ), &g_state.ps_puddles_mid ) ) return false;

            D3D11_BUFFER_DESC bd{};
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            bd.ByteWidth = static_cast< UINT >( k_pass_cb_bytes );
            if ( FAILED( device->CreateBuffer( &bd, nullptr, &g_state.pass_cb ) ) ) return false;
            bd.ByteWidth = sizeof( depth_constants );
            if ( FAILED( device->CreateBuffer( &bd, nullptr, &g_state.depth_cb ) ) ) return false;
            bd.ByteWidth = sizeof( body_cb );
            if ( FAILED( device->CreateBuffer( &bd, nullptr, &g_state.body_buf ) ) ) return false;

            D3D11_SAMPLER_DESC sd{};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            if ( FAILED( device->CreateSamplerState( &sd, &g_state.sampler_linear ) ) ) return false;
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            if ( FAILED( device->CreateSamplerState( &sd, &g_state.sampler_point ) ) ) return false;

            D3D11_BLEND_DESC bl{};
            bl.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if ( FAILED( device->CreateBlendState( &bl, &g_state.blend ) ) ) return false;
            // Object snow: mistura alfa so na cor (alfa do RT da cena intacto).
            auto& rt = bl.RenderTarget[ 0 ];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = D3D11_BLEND_SRC_ALPHA; rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D11_BLEND_ZERO; rt.DestBlendAlpha = D3D11_BLEND_ONE; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            if ( FAILED( device->CreateBlendState( &bl, &g_state.blend_alpha ) ) ) return false;
            // Exposicao suavizada: novo * k + antigo * (1 - k), k no blend factor.
            rt.SrcBlend = D3D11_BLEND_BLEND_FACTOR; rt.DestBlend = D3D11_BLEND_INV_BLEND_FACTOR; rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE; rt.DestBlendAlpha = D3D11_BLEND_ZERO; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
            if ( FAILED( device->CreateBlendState( &bl, &g_state.blend_factor ) ) ) return false;
            // Exposicao, 2o pass: max(antigo, novo) (BLEND_OP_MAX ignora os fatores).
            rt.SrcBlend = D3D11_BLEND_ONE; rt.DestBlend = D3D11_BLEND_ONE; rt.BlendOp = D3D11_BLEND_OP_MAX;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE; rt.DestBlendAlpha = D3D11_BLEND_ZERO; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            if ( FAILED( device->CreateBlendState( &bl, &g_state.blend_max ) ) ) return false;

            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            rd.DepthClipEnable = TRUE;
            if ( FAILED( device->CreateRasterizerState( &rd, &g_state.raster ) ) ) return false;

            // Grade da calibracao + 2 staging (leitura assincrona, sem travar a GPU).
            D3D11_TEXTURE2D_DESC td{};
            td.Width = k_grid_w;
            td.Height = k_grid_h;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_state.probe_tex ) ) ) return false;
            if ( FAILED( device->CreateRenderTargetView( g_state.probe_tex, nullptr, &g_state.probe_rtv ) ) ) return false;
            td.BindFlags = 0;
            td.Usage = D3D11_USAGE_STAGING;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for ( auto& slot : g_state.probes )
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &slot.staging ) ) ) return false;
            // Grade da estatistica da HUD (mesmo tamanho/formato da calibracao).
            td.Usage = D3D11_USAGE_DEFAULT;
            td.CPUAccessFlags = 0;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            td.Width = k_stats_w;
            td.Height = k_stats_h;
            if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_state.stats_tex ) ) ) return false;
            if ( FAILED( device->CreateRenderTargetView( g_state.stats_tex, nullptr, &g_state.stats_rtv ) ) ) return false;
            td.BindFlags = 0;
            td.Usage = D3D11_USAGE_STAGING;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for ( auto& slot : g_state.stats )
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &slot.staging ) ) ) return false;

            g_state.shaders_ok = true;
            return true;
        }

        void release_targets( )
        {
            safe_release( g_state.lin_rtv );
            safe_release( g_state.lin_srv );
            safe_release( g_state.lin_tex );
            g_state.orig.release( );
            g_state.work.release( );
            safe_release( g_state.lin_prev_srv );
            safe_release( g_state.lin_prev );
            for ( auto& q : g_state.px_queries ) { safe_release( q.q ); q.pending = false; }
            g_state.width = g_state.height = 0;
        }

        bool ensure_targets( ID3D11Device* device, ID3D11Texture2D* back_buffer )
        {
            D3D11_TEXTURE2D_DESC bb{};
            back_buffer->GetDesc( &bb );
            if ( bb.SampleDesc.Count != 1 || !bb.Width || !bb.Height ) return false;
            if ( g_state.lin_tex && ( g_state.width != bb.Width || g_state.height != bb.Height ) ) release_targets( );
            if ( !g_state.lin_tex )
            {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = bb.Width;
                td.Height = bb.Height;
                td.MipLevels = td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R32_FLOAT;
                td.SampleDesc.Count = 1;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                const bool ok = SUCCEEDED( device->CreateTexture2D( &td, nullptr, &g_state.lin_tex ) )
                             && SUCCEEDED( device->CreateShaderResourceView( g_state.lin_tex, nullptr, &g_state.lin_srv ) )
                             && SUCCEEDED( device->CreateRenderTargetView( g_state.lin_tex, nullptr, &g_state.lin_rtv ) );
                if ( !ok ) { release_targets( ); return false; }
                g_state.width = bb.Width;
                g_state.height = bb.Height;
            }
            if ( !g_state.lin_prev )
            {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = bb.Width; td.Height = bb.Height; td.MipLevels = td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_state.lin_prev ) )
                     || FAILED( device->CreateShaderResourceView( g_state.lin_prev, nullptr, &g_state.lin_prev_srv ) ) )
                { safe_release( g_state.lin_prev_srv ); safe_release( g_state.lin_prev ); }
            }
            for ( auto& q : g_state.px_queries )
                if ( !q.q )
                {
                    D3D11_QUERY_DESC qd{ D3D11_QUERY_OCCLUSION, 0 };
                    (void) device->CreateQuery( &qd, &q.q );
                    q.pending = false;
                }
            return g_state.orig.ensure( device, bb );
        }

        bool write_buffer( ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, std::size_t bytes )
        {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if ( !buffer || FAILED( context->Map( buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) return false;
            std::memcpy( mapped.pData, data, bytes );
            context->Unmap( buffer, 0 );
            return true;
        }

        void draw( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11PixelShader* ps,
                   ID3D11ShaderResourceView* const* srvs, UINT srv_count, UINT width = 0, UINT height = 0, bool point_sampler = false )
        {
            D3D11_VIEWPORT vp{};
            vp.Width = static_cast< float >( width ? width : g_state.width );
            vp.Height = static_cast< float >( height ? height : g_state.height );
            vp.MaxDepth = 1.0f;
            context->OMSetRenderTargets( 1, &rtv, nullptr );
            context->RSSetViewports( 1, &vp );
            context->RSSetState( g_state.raster );
            context->GSSetShader( nullptr, nullptr, 0 );
            context->HSSetShader( nullptr, nullptr, 0 );
            context->DSSetShader( nullptr, nullptr, 0 );
            context->VSSetShader( g_state.vs, nullptr, 0 );
            context->PSSetShader( ps, nullptr, 0 );
            context->PSSetShaderResources( 0, srv_count, srvs );
            context->PSSetSamplers( 0, 1, point_sampler ? &g_state.sampler_point : &g_state.sampler_linear );
            context->PSSetConstantBuffers( 0, 1, &g_state.pass_cb );
            const FLOAT factor[ 4 ]{};
            context->OMSetBlendState( g_state.blend, factor, 0xffffffff );
            context->IASetInputLayout( nullptr );
            context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
            context->Draw( 3, 0 );
            ID3D11ShaderResourceView* nulls[ 4 ]{};
            context->PSSetShaderResources( 0, srv_count, nulls );
        }

        // Inversa das linhas 0,1,3 (xyz): olho e raios exatos, mesmo off-center.
        bool camera_basis( const double r[ 4 ][ 4 ], double inv[ 3 ][ 3 ], double eye[ 3 ] )
        {
            const double q[ 3 ][ 3 ]{
                { r[ 0 ][ 0 ], r[ 0 ][ 1 ], r[ 0 ][ 2 ] },
                { r[ 1 ][ 0 ], r[ 1 ][ 1 ], r[ 1 ][ 2 ] },
                { r[ 3 ][ 0 ], r[ 3 ][ 1 ], r[ 3 ][ 2 ] } };
            const double det = q[ 0 ][ 0 ] * ( q[ 1 ][ 1 ] * q[ 2 ][ 2 ] - q[ 1 ][ 2 ] * q[ 2 ][ 1 ] )
                             - q[ 0 ][ 1 ] * ( q[ 1 ][ 0 ] * q[ 2 ][ 2 ] - q[ 1 ][ 2 ] * q[ 2 ][ 0 ] )
                             + q[ 0 ][ 2 ] * ( q[ 1 ][ 0 ] * q[ 2 ][ 1 ] - q[ 1 ][ 1 ] * q[ 2 ][ 0 ] );
            if ( !( std::fabs( det ) > 1e-12 ) ) return false;
            inv[ 0 ][ 0 ] = ( q[ 1 ][ 1 ] * q[ 2 ][ 2 ] - q[ 1 ][ 2 ] * q[ 2 ][ 1 ] ) / det;
            inv[ 0 ][ 1 ] = ( q[ 0 ][ 2 ] * q[ 2 ][ 1 ] - q[ 0 ][ 1 ] * q[ 2 ][ 2 ] ) / det;
            inv[ 0 ][ 2 ] = ( q[ 0 ][ 1 ] * q[ 1 ][ 2 ] - q[ 0 ][ 2 ] * q[ 1 ][ 1 ] ) / det;
            inv[ 1 ][ 0 ] = ( q[ 1 ][ 2 ] * q[ 2 ][ 0 ] - q[ 1 ][ 0 ] * q[ 2 ][ 2 ] ) / det;
            inv[ 1 ][ 1 ] = ( q[ 0 ][ 0 ] * q[ 2 ][ 2 ] - q[ 0 ][ 2 ] * q[ 2 ][ 0 ] ) / det;
            inv[ 1 ][ 2 ] = ( q[ 0 ][ 2 ] * q[ 1 ][ 0 ] - q[ 0 ][ 0 ] * q[ 1 ][ 2 ] ) / det;
            inv[ 2 ][ 0 ] = ( q[ 1 ][ 0 ] * q[ 2 ][ 1 ] - q[ 1 ][ 1 ] * q[ 2 ][ 0 ] ) / det;
            inv[ 2 ][ 1 ] = ( q[ 0 ][ 1 ] * q[ 2 ][ 0 ] - q[ 0 ][ 0 ] * q[ 2 ][ 1 ] ) / det;
            inv[ 2 ][ 2 ] = ( q[ 0 ][ 0 ] * q[ 1 ][ 1 ] - q[ 0 ][ 1 ] * q[ 1 ][ 0 ] ) / det;
            const double rhs[ 3 ]{ r[ 0 ][ 3 ], r[ 1 ][ 3 ], r[ 3 ][ 3 ] };
            for ( int i = 0; i < 3; ++i ) eye[ i ] = -( inv[ i ][ 0 ] * rhs[ 0 ] + inv[ i ][ 1 ] * rhs[ 1 ] + inv[ i ][ 2 ] * rhs[ 2 ] );
            return true;
        }

        // Constantes de camera a partir da matriz mundo->clip (linhas 0,1,3 dao
        // olho e raios; linha 2 da o modelo de depth, corrigido pela calibracao).
        template<class matrix_t>
        bool build_constants( const matrix_t& m, float raw_clear, resolve_cb& rc )
        {
            double r[ 4 ][ 4 ]{};
            for ( int i = 0; i < 4; ++i )
                for ( int j = 0; j < 4; ++j )
                {
                    r[ i ][ j ] = m[ i ][ j ];
                    if ( !std::isfinite( r[ i ][ j ] ) ) return false;
                }
            double inv[ 3 ][ 3 ]{}, eye[ 3 ]{};
            if ( !camera_basis( r, inv, eye ) ) return false;
            const double q2[ 3 ]{ r[ 3 ][ 0 ], r[ 3 ][ 1 ], r[ 3 ][ 2 ] };
            const double l = std::sqrt( q2[ 0 ] * q2[ 0 ] + q2[ 1 ] * q2[ 1 ] + q2[ 2 ] * q2[ 2 ] );
            if ( !( l > 1e-9 ) ) return false;
            const auto normalized = [ ]( double x, double y, double z, float* out )
                {
                    const double n = std::sqrt( x * x + y * y + z * z );
                    if ( !( n > 1e-12 ) ) return false;
                    out[ 0 ] = static_cast< float >( x / n );
                    out[ 1 ] = static_cast< float >( y / n );
                    out[ 2 ] = static_cast< float >( z / n );
                    out[ 3 ] = 0.0f;
                    return true;
                };

            // Modelo de profundidade: linha 2 = A * linha 3 + (0,0,0,B).
            const double a_m = ( r[ 2 ][ 0 ] * q2[ 0 ] + r[ 2 ][ 1 ] * q2[ 1 ] + r[ 2 ][ 2 ] * q2[ 2 ] ) / ( l * l );
            const double b_m = r[ 2 ][ 3 ] - a_m * r[ 3 ][ 3 ];
            const double r2_len = std::sqrt( r[ 2 ][ 0 ] * r[ 2 ][ 0 ] + r[ 2 ][ 1 ] * r[ 2 ][ 1 ] + r[ 2 ][ 2 ] * r[ 2 ][ 2 ] );
            const double rx = r[ 2 ][ 0 ] - a_m * q2[ 0 ], ry = r[ 2 ][ 1 ] - a_m * q2[ 1 ], rz = r[ 2 ][ 2 ] - a_m * q2[ 2 ];
            const double resid = std::sqrt( rx * rx + ry * ry + rz * rz ) / std::max( r2_len, 1e-9 );
            bool matrix_ok = std::isfinite( a_m ) && std::isfinite( b_m ) && resid < 1e-2 && std::fabs( b_m ) > 1e-6;
            const bool reversed_m = matrix_ok && b_m > 0.0;
            double near_w = 4.0, far_w = 0.0;
            if ( matrix_ok )
            {
                if ( reversed_m )
                {
                    near_w = b_m / ( 1.0 - a_m );
                    far_w = a_m < -1e-12 ? -b_m / a_m : 0.0;
                }
                else
                {
                    near_w = a_m != 0.0 ? -b_m / a_m : 0.0;
                    far_w = a_m > 1.0 + 1e-12 ? b_m / ( 1.0 - a_m ) : 0.0;
                }
                if ( !( near_w > 0.01 && near_w < 1000.0 ) ) { matrix_ok = false; near_w = 4.0; far_w = 0.0; }
                if ( !( far_w > near_w && far_w < 1.0e7 ) ) far_w = 0.0;
            }
            // Convencao do buffer: o valor do clear manda (0 = reversed-Z).
            const bool reversed_d = raw_clear >= 0.0f ? raw_clear < 0.5f : ( matrix_ok ? reversed_m : true );
            double a = a_m, b = b_m;
            if ( !matrix_ok || reversed_d != reversed_m )
            {
                const double n = near_w, f = far_w;
                if ( reversed_d ) { a = f > 0.0 ? -n / ( f - n ) : 0.0; b = f > 0.0 ? n * f / ( f - n ) : n; }
                else { a = f > 0.0 ? f / ( f - n ) : 1.0; b = f > 0.0 ? -n * f / ( f - n ) : -n; }
            }

            // Calibracao vale so pro mesmo modelo base (mudou mapa/far = recomeca).
            // Tolerancia relativa: near/far tirados da matriz em float oscilam um
            // pouco com a orientacao da camera.
            const auto moved = [ ]( double now, double was, double tol ) { return std::fabs( now - was ) > tol * std::max( std::fabs( was ), 1e-6 ); };
            // O near NAO entra: ele oscila 6.5 <-> 7.0 no CS2 e a correcao vem da
            // faixa do viewport (MaxDepth), nao do near (10-07 00:49).
            const bool changed = g_state.cal_key == 0 || g_state.cal_reversed != reversed_d
                              || ( far_w > 0.0 ) != ( g_state.cal_far > 0.0 )
                              || ( far_w > 0.0 && moved( far_w, g_state.cal_far, 0.05 ) );
            if ( changed )
            {
                if ( g_state.cal_delta != 0.0 )
                    diag::writef( diag::level::info, "[depth] calibration reset (model changed)" );
                g_state.cal_key = 1;
                g_state.cal_reversed = reversed_d;
                g_state.cal_near = near_w;
                g_state.cal_far = far_w;
                g_state.cal_delta = 0.0;
                g_state.cal_pending = 1e9;
                g_state.job = false;
            }
            // Faixa de profundidade do viewport do 3D: d = Min + (Max-Min)*(A + B/w).
            if ( g_state.scene_vp_valid )
            {
                const double vmin = g_state.scene_vp_min, range = g_state.scene_vp_max - g_state.scene_vp_min;
                a = vmin + range * a;
                b = range * b;
            }
            g_state.job_a = a;   // base sem calibracao (a sonda procura o delta)
            g_state.job_b = b;
            // Sonda so corrige sem viewport conhecido; com ele e' so conferencia.
            if ( !g_state.scene_vp_valid ) a += g_state.cal_delta;
            g_state.model_a = a;
            g_state.model_b = b;
            std::memcpy( g_state.model_m, r, sizeof( r ) );

            auto& cb = g_state.cb;
            cb.eye[ 0 ] = static_cast< float >( eye[ 0 ] );
            cb.eye[ 1 ] = static_cast< float >( eye[ 1 ] );
            cb.eye[ 2 ] = static_cast< float >( eye[ 2 ] );
            cb.eye[ 3 ] = static_cast< float >( l );
            for ( int i = 0; i < 3; ++i )
            {
                cb.ray_x[ i ] = static_cast< float >( inv[ i ][ 0 ] );
                cb.ray_y[ i ] = static_cast< float >( inv[ i ][ 1 ] );
                cb.ray_c[ i ] = static_cast< float >( inv[ i ][ 2 ] );
                cb.row0[ i ] = static_cast< float >( r[ 0 ][ i ] );
                cb.row1[ i ] = static_cast< float >( r[ 1 ][ i ] );
                cb.row3[ i ] = static_cast< float >( r[ 3 ][ i ] );
            }
            cb.ray_x[ 3 ] = cb.ray_y[ 3 ] = cb.ray_c[ 3 ] = cb.row0[ 3 ] = cb.row1[ 3 ] = cb.row3[ 3 ] = 0.0f;
            if ( !normalized( q2[ 0 ], q2[ 1 ], q2[ 2 ], cb.forward )
                 || !normalized( inv[ 0 ][ 0 ], inv[ 1 ][ 0 ], inv[ 2 ][ 0 ], cb.right )
                 || !normalized( inv[ 0 ][ 1 ], inv[ 1 ][ 1 ], inv[ 2 ][ 1 ], cb.up ) )
                return false;

            const double far_z = far_w > 0.0 ? far_w / l : 0.0;
            const float sky_z = far_z > 0.0 ? static_cast< float >( std::min( far_z * 0.995, 1.0e7 ) ) : 1.0e7f;
            cb.state[ 1 ] = reversed_d ? 1.0f : 0.0f;
            cb.state[ 2 ] = sky_z;
            cb.linear[ 0 ] = static_cast< float >( a );
            cb.linear[ 1 ] = static_cast< float >( b );
            cb.linear[ 2 ] = static_cast< float >( near_w / l );
            cb.linear[ 3 ] = static_cast< float >( far_z );

            rc.lin_a = static_cast< float >( a );
            rc.lin_b = static_cast< float >( b );
            rc.inv_l = static_cast< float >( 1.0 / l );
            rc.clear_value = raw_clear >= 0.0f ? raw_clear : ( reversed_d ? 0.0f : 1.0f );
            rc.sky_value = k_sky_depth;
            rc.reversed = reversed_d ? 1.0f : 0.0f;

            if ( matrix_ok != g_state.log_matrix_ok || reversed_m != g_state.log_reversed_m || reversed_d != g_state.log_reversed_d
                 || std::fabs( static_cast< float >( near_w ) - g_state.log_near ) > 0.05f * g_state.log_near + 0.01f
                 || std::fabs( static_cast< float >( far_w ) - g_state.log_far ) > 0.05f * g_state.log_far + 1.0f )
            {
                g_state.log_matrix_ok = matrix_ok;
                g_state.log_reversed_m = reversed_m;
                g_state.log_reversed_d = reversed_d;
                g_state.log_near = static_cast< float >( near_w );
                g_state.log_far = static_cast< float >( far_w );
                diag::writef( diag::level::info, "[depth] model matrix_ok=%d reversed(matrix=%d buffer=%d) clear=%.1f near=%.3f far=%.0f A=%.6f B=%.4f",
                              matrix_ok ? 1 : 0, reversed_m ? 1 : 0, reversed_d ? 1 : 0, raw_clear, near_w, far_w, a, b );
            }
            return std::isfinite( rc.lin_a ) && std::isfinite( rc.lin_b ) && rc.lin_b != 0.0f;
        }

        // ── calibracao do modelo de profundidade ──
        // A linha 2 da matriz do jogo nem sempre e' a projecao que escreveu o
        // depth (far diferente => a distancia linear estica/comprime longe da
        // camera; parede de frente continua plana com a camera nivelada, mas
        // inclina pra "cima" quando a camera olha pra baixo => neve na parede).
        // O termo B so escala (nao mexe nas normais); o A entorta. Mapas de CS
        // sao chao horizontal + parede vertical: procuramos o delta de A que
        // deixa as normais de uma grade de amostras mais alinhadas a esses dois
        // eixos. So com a camera inclinada (nivelada o criterio nao distingue).

        double score_delta( double delta )
        {
            const double a = g_state.job_a + delta, b = g_state.job_b;
            double sum = 0.0;
            for ( int i = 0; i < g_state.cell_count; ++i )
            {
                const auto& c = g_state.cells[ i ];
                double p[ 3 ][ 3 ]{};
                bool ok = true;
                for ( int k = 0; k < 3 && ok; ++k )
                {
                    const double w = b / ( static_cast< double >( c.d[ k ] ) - a );
                    ok = w > 1.0 && w < 1.0e6;
                    for ( int j = 0; j < 3; ++j ) p[ k ][ j ] = c.ray[ k ][ j ] * w;
                }
                constexpr double cap = 0.35;
                if ( !ok ) { sum += cap; continue; }
                const double u[ 3 ]{ p[ 1 ][ 0 ] - p[ 0 ][ 0 ], p[ 1 ][ 1 ] - p[ 0 ][ 1 ], p[ 1 ][ 2 ] - p[ 0 ][ 2 ] };
                const double v[ 3 ]{ p[ 2 ][ 0 ] - p[ 0 ][ 0 ], p[ 2 ][ 1 ] - p[ 0 ][ 1 ], p[ 2 ][ 2 ] - p[ 0 ][ 2 ] };
                const double n[ 3 ]{ u[ 1 ] * v[ 2 ] - u[ 2 ] * v[ 1 ], u[ 2 ] * v[ 0 ] - u[ 0 ] * v[ 2 ], u[ 0 ] * v[ 1 ] - u[ 1 ] * v[ 0 ] };
                const double len = std::sqrt( n[ 0 ] * n[ 0 ] + n[ 1 ] * n[ 1 ] + n[ 2 ] * n[ 2 ] );
                if ( !( len > 1e-12 ) ) { sum += cap; continue; }
                const double nz = std::fabs( n[ 2 ] ) / len;
                sum += std::min( cap, std::min( nz, std::sqrt( std::max( 0.0, 1.0 - nz * nz ) ) ) );
            }
            return g_state.cell_count ? sum / g_state.cell_count : 1.0;
        }

        // Recebe a grade lida da GPU e monta as celulas validas.
        void start_job( const probe_slot& slot, const float* texels, UINT row_pitch_floats )
        {
            double r[ 4 ][ 4 ]{};
            std::memcpy( r, slot.m, sizeof( r ) );
            double inv[ 3 ][ 3 ]{}, eye[ 3 ]{};
            if ( !camera_basis( r, inv, eye ) ) return;
            // Inclinacao da camera no momento da amostra.
            const double l = std::sqrt( r[ 3 ][ 0 ] * r[ 3 ][ 0 ] + r[ 3 ][ 1 ] * r[ 3 ][ 1 ] + r[ 3 ][ 2 ] * r[ 3 ][ 2 ] );
            if ( !( l > 1e-9 ) || r[ 3 ][ 2 ] / l > -0.3 ) return;   // so olhando pra baixo (chao na tela)
            g_state.job_a = slot.a;
            g_state.job_b = slot.b;
            const auto ray = [ & ]( double px, double py, double* out )
                {
                    const double nx = px / slot.src_w * 2.0 - 1.0, ny = 1.0 - py / slot.src_h * 2.0;
                    for ( int i = 0; i < 3; ++i ) out[ i ] = inv[ i ][ 2 ] + inv[ i ][ 0 ] * nx + inv[ i ][ 1 ] * ny;
                };
            const double a0 = slot.a + ( g_state.scene_vp_valid ? 0.0 : g_state.cal_delta );
            int count = 0;
            for ( int gy = 0; gy < k_grid_h; ++gy )
                for ( int gx = 0; gx < k_grid_w; ++gx )
                {
                    const float* t = texels + gy * row_pitch_floats + gx * 4;
                    // Mesma conta do probe shader: pixel do centro da celula.
                    double px = std::floor( ( gx + 0.5 ) / k_grid_w * slot.src_w );
                    double py = std::floor( ( gy + 0.5 ) / k_grid_h * slot.src_h );
                    px = std::clamp( px, 0.0, slot.src_w - 1.0 - k_probe_step );
                    py = std::clamp( py, 0.0, slot.src_h - 1.0 - k_probe_step );
                    bool ok = true;
                    double w[ 3 ]{};
                    for ( int k = 0; k < 3 && ok; ++k )
                    {
                        ok = std::isfinite( t[ k ] ) && std::fabs( t[ k ] - slot.clear ) > 1e-6f;
                        w[ k ] = slot.b / ( static_cast< double >( t[ k ] ) - a0 );
                        ok = ok && w[ k ] > 10.0 * l && w[ k ] < 2.0e4 * l;   // modelo errado pode comprimir tudo perto
                    }
                    // Mesma superficie nos 3 pontos (sem quina/silhueta no meio).
                    ok = ok && std::fabs( w[ 1 ] - w[ 0 ] ) < 0.25 * w[ 0 ] && std::fabs( w[ 2 ] - w[ 0 ] ) < 0.25 * w[ 0 ];
                    if ( !ok || count >= static_cast< int >( g_state.cells.size( ) ) ) continue;
                    auto& c = g_state.cells[ count++ ];
                    ray( px + 0.5, py + 0.5, c.ray[ 0 ] );
                    ray( px + 0.5 + k_probe_step, py + 0.5, c.ray[ 1 ] );
                    ray( px + 0.5, py + 0.5 + k_probe_step, c.ray[ 2 ] );
                    for ( int k = 0; k < 3; ++k ) c.d[ k ] = t[ k ];
                }
            g_state.cell_count = count;
            if ( count < 60 ) return;
            g_state.job = true;
            g_state.job_stage = 0;
            g_state.job_next = 0;
            g_state.job_best = g_state.cal_delta;
            g_state.job_current_score = score_delta( g_state.cal_delta );
            g_state.job_best_score = g_state.job_current_score;
        }

        // Um pedaco da busca por frame (nunca trava o render).
        void step_job( int budget )
        {
            if ( !g_state.job ) return;
            // 3 estagios: -0.2..+0.05 passo 0.005 (faixa de profundidade do viewport
            // comprimida cai aqui), +-0.005 passo 0.0005, +-0.0005 passo 0.00002 (far).
            constexpr int k_counts[ 3 ]{ 51, 21, 51 };
            while ( budget-- > 0 && g_state.job )
            {
                double delta{};
                if ( g_state.job_stage == 0 ) delta = -0.2 + 0.005 * g_state.job_next;
                else if ( g_state.job_stage == 1 ) delta = g_state.job_center - 0.005 + 0.0005 * g_state.job_next;
                else delta = g_state.job_center - 0.0005 + 0.00002 * g_state.job_next;
                const double s = score_delta( delta );
                if ( s < g_state.job_best_score ) { g_state.job_best_score = s; g_state.job_best = delta; }
                ++g_state.job_next;
                if ( g_state.job_stage < 2 && g_state.job_next >= k_counts[ g_state.job_stage ] )
                {
                    ++g_state.job_stage;
                    g_state.job_next = 0;
                    g_state.job_center = g_state.job_best;
                }
                else if ( g_state.job_stage == 2 && g_state.job_next >= k_counts[ 2 ] )
                {
                    g_state.job = false;
                    const double cur = g_state.job_current_score, best = g_state.job_best_score;
                    // Ja calibrado: so troca com ganho bem maior (cenas diferentes
                    // puxavam -0.05 <-> -0.022 no jogo, 10-06 22:15).
                    const double need = g_state.cal_delta != 0.0 ? 0.30 : 0.12;
                    const bool better = cur - best > 0.01 && ( cur - best ) / std::max( cur, 1e-6 ) > need;
                    if ( !better ) { g_state.cal_pending = 1e9; continue; }
                    // Confirmacao: duas buscas seguidas concordando (cena de 1 frame engana).
                    if ( std::fabs( g_state.job_best - g_state.cal_pending ) < std::max( 0.0015, 0.05 * std::fabs( g_state.job_best ) ) )
                    {
                        if ( g_state.scene_vp_valid )
                        {
                            if ( std::fabs( g_state.job_best - g_state.cal_sanity ) > 0.002 )
                                diag::writef( diag::level::info, "[depth] viewport model sanity: probe suggests extra A delta %.6f (score %.3f -> %.3f) - not applied",
                                              g_state.job_best, cur, best );
                            g_state.cal_sanity = g_state.job_best;
                        }
                        else
                        {
                            diag::writef( diag::level::info, "[depth] calibrated A delta %.6f -> %.6f (score %.3f -> %.3f, cells %d)",
                                          g_state.cal_delta, g_state.job_best, cur, best, g_state.cell_count );
                            g_state.cal_delta = g_state.job_best;
                        }
                        g_state.cal_pending = 1e9;
                    }
                    else
                    {
                        g_state.cal_pending = g_state.job_best;
                    }
                }
            }
        }

        void run_probe( ID3D11DeviceContext* context )
        {
            // Le uma grade pendente (2+ frames depois, sem esperar a GPU).
            for ( auto& slot : g_state.probes )
            {
                if ( !slot.pending || g_state.frame < slot.frame + 2 ) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = context->Map( slot.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped );
                if ( hr == DXGI_ERROR_WAS_STILL_DRAWING )
                {
                    if ( g_state.frame > slot.frame + 30 ) slot.pending = false;
                    continue;
                }
                slot.pending = false;
                if ( FAILED( hr ) ) continue;
                if ( !g_state.job ) start_job( slot, static_cast< const float* >( mapped.pData ), mapped.RowPitch / sizeof( float ) );
                context->Unmap( slot.staging, 0 );
            }
            step_job( 16 );

            // Nova grade: a cada ~20 frames, so com a camera inclinada.
            if ( g_state.job || g_state.frame < g_state.last_probe_frame + 20 || g_state.cb.forward[ 2 ] > -0.3f ) return;
            probe_slot* free_slot{};
            for ( auto& slot : g_state.probes ) if ( !slot.pending ) { free_slot = &slot; break; }
            if ( !free_slot ) return;
            const probe_cb pc{ static_cast< float >( g_state.raw.desc.Width ), static_cast< float >( g_state.raw.desc.Height ),
                               static_cast< float >( k_probe_step ), 0.0f, static_cast< float >( k_grid_w ), static_cast< float >( k_grid_h ), 0.0f, 0.0f };
            if ( !write_buffer( context, g_state.pass_cb, &pc, sizeof( pc ) ) ) return;
            ID3D11ShaderResourceView* srv = g_state.raw.srv;
            draw( context, g_state.probe_rtv, g_state.raw.desc.SampleDesc.Count > 1 ? g_state.ps_probe_ms : g_state.ps_probe, &srv, 1, k_grid_w, k_grid_h );
            context->OMSetRenderTargets( 0, nullptr, nullptr );
            context->CopyResource( free_slot->staging, g_state.probe_tex );
            free_slot->pending = true;
            free_slot->frame = g_state.frame;
            std::memcpy( free_slot->m, g_state.model_m, sizeof( free_slot->m ) );
            free_slot->a = g_state.job_a;
            free_slot->b = g_state.job_b;
            free_slot->clear = g_state.raw_clear >= 0.0f ? g_state.raw_clear : ( g_state.cb.state[ 1 ] > 0.5f ? 0.0f : 1.0f );
            free_slot->src_w = static_cast< float >( g_state.raw.desc.Width );
            free_slot->src_h = static_cast< float >( g_state.raw.desc.Height );
            g_state.last_probe_frame = g_state.frame;
        }

        // ── corpo do jogador local ──

#ifndef AMPHS_POSTFX_DEPTH_TEST
        // Mesma leitura do kill_wave (safe_read: o pawn pode sumir no meio).
        int gather_body( std::array<body_segment, k_body_max>& out )
        {
            const auto local = systems::g_local.get( );
            if ( !local.is_alive || !local.pawn ) return 0;
            const auto pawn = local.pawn;
            const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
            if ( !node || !*node ) return 0;
            const auto model_state = *node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
            const auto cache = memory::safe_read<std::uintptr_t>( model_state + 0x80 );
            const auto count = memory::safe_read<int>( model_state + 0x8c );
            if ( !cache || !*cache || !count || *count <= 0 || *count > 512 ) return 0;
            const auto bone = [ & ]( std::uint32_t id, float* p ) -> bool
                {
                    if ( static_cast< int >( id ) >= *count ) return false;
                    const auto v = memory::safe_read<math::vector3>( *cache + id * 32 );
                    if ( !v || !std::isfinite( v->x ) || !std::isfinite( v->y ) || !std::isfinite( v->z ) ) return false;
                    if ( v->x == 0.0f && v->y == 0.0f && v->z == 0.0f ) return false;
                    p[ 0 ] = v->x; p[ 1 ] = v->y; p[ 2 ] = v->z;
                    return true;
                };
            namespace b = cstypes::bone_ids;
            // Sem cabeca/pescoco (a camera esta dentro deles).
            struct pair_r { std::uint32_t a, c; float r; };
            constexpr pair_r k_caps[ ]{
                { b::spine_4, b::spine_2, 10.0f }, { b::spine_2, b::pelvis, 10.0f },
                { b::spine_4, b::left_shoulder, 6.0f }, { b::left_shoulder, b::left_elbow, 5.0f }, { b::left_elbow, b::left_hand, 4.5f },
                { b::spine_4, b::right_shoulder, 6.0f }, { b::right_shoulder, b::right_elbow, 5.0f }, { b::right_elbow, b::right_hand, 4.5f },
                { b::pelvis, b::left_hip, 7.0f }, { b::left_hip, b::left_knee, 6.5f }, { b::left_knee, b::left_foot, 5.5f },
                { b::pelvis, b::right_hip, 7.0f }, { b::right_hip, b::right_knee, 6.5f }, { b::right_knee, b::right_foot, 5.5f },
            };
            int n = 0;
            for ( const auto& c : k_caps )
            {
                body_segment s{};
                if ( !bone( c.a, s.a ) || !bone( c.c, s.b ) ) continue;
                s.radius = c.r;
                out[ n++ ] = s;
                if ( n >= k_body_max ) break;
            }
            return n;
        }
        bool gather_ground( float& out )
        {
            const auto local = systems::g_local.get( );
            const auto pawn = local.view_pawn( );
            if ( !pawn ) return false;
            const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
            if ( !node || !*node ) return false;
            const auto origin = memory::safe_read<math::vector3>( *node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
            if ( !origin || !std::isfinite( origin->z ) ) return false;
            out = origin->z;
            return true;
        }
#else
        float g_test_ground{ 0.0f };
        bool gather_ground( float& out ) { out = g_test_ground; return true; }
        std::array<body_segment, k_body_max> g_test_body{};
        int g_test_body_count{};
        int gather_body( std::array<body_segment, k_body_max>& out )
        {
            out = g_test_body;
            return g_test_body_count;
        }
#endif

        // Capsulas do corpo em pixels + faixa de profundidade (BodyCB).
        void build_body( )
        {
            g_state.body = {};
            std::array<body_segment, k_body_max> segs{};
            const int n = gather_body( segs );
            const auto& cb = g_state.cb;
            const double eye[ 3 ]{ cb.eye[ 0 ], cb.eye[ 1 ], cb.eye[ 2 ] };
            const double l = cb.eye[ 3 ];
            const double row1_len = std::sqrt( double( cb.row1[ 0 ] ) * cb.row1[ 0 ] + double( cb.row1[ 1 ] ) * cb.row1[ 1 ] + double( cb.row1[ 2 ] ) * cb.row1[ 2 ] );
            int out = 0;
            for ( int i = 0; i < n && out < k_body_max; ++i )
            {
                double pa[ 3 ], pb[ 3 ];
                for ( int k = 0; k < 3; ++k ) { pa[ k ] = segs[ i ].a[ k ] - eye[ k ]; pb[ k ] = segs[ i ].b[ k ] - eye[ k ]; }
                const auto wof = [ & ]( const double* p ) { return cb.row3[ 0 ] * p[ 0 ] + cb.row3[ 1 ] * p[ 1 ] + cb.row3[ 2 ] * p[ 2 ]; };
                double wa = wof( pa ), wb = wof( pb );
                constexpr double k_min_w = 2.0;
                if ( wa < k_min_w && wb < k_min_w ) continue;
                // Corta a parte atras da camera.
                if ( wa < k_min_w || wb < k_min_w )
                {
                    const double t = ( k_min_w - wa ) / ( wb - wa );
                    double* fix = wa < k_min_w ? pa : pb;
                    for ( int k = 0; k < 3; ++k ) fix[ k ] = pa[ k ] + ( pb[ k ] - pa[ k ] ) * t;
                    ( wa < k_min_w ? wa : wb ) = k_min_w;
                }
                const auto px = [ & ]( const double* p, double w, float* o )
                    {
                        const double x = ( cb.row0[ 0 ] * p[ 0 ] + cb.row0[ 1 ] * p[ 1 ] + cb.row0[ 2 ] * p[ 2 ] ) / w;
                        const double y = ( cb.row1[ 0 ] * p[ 0 ] + cb.row1[ 1 ] * p[ 1 ] + cb.row1[ 2 ] * p[ 2 ] ) / w;
                        o[ 0 ] = static_cast< float >( ( x * 0.5 + 0.5 ) * g_state.width );
                        o[ 1 ] = static_cast< float >( ( 0.5 - y * 0.5 ) * g_state.height );
                    };
                auto& seg = g_state.body.seg[ out ];
                px( pa, wa, &seg[ 0 ] );
                px( pb, wb, &seg[ 2 ] );
                const double r = segs[ i ].radius;
                auto& rng = g_state.body.rng[ out ];
                rng[ 0 ] = static_cast< float >( 1.25 * r * 0.5 * g_state.height * row1_len / std::min( wa, wb ) + 2.0 );
                rng[ 1 ] = static_cast< float >( std::min( wa, wb ) / l - r - 10.0 );
                rng[ 2 ] = static_cast< float >( std::max( wa, wb ) / l + r + 10.0 );
                ++out;
            }
            g_state.body.info[ 0 ] = static_cast< float >( out );
        }

        // Le a estatistica (2+ frames depois) e escolhe a copia pre-HUD.
        // Regra: a escrita j que mudou > 85% da tela foi um passe de cena
        // (tonemap/pos de tela inteira), nao HUD => a copia depois dela vira a
        // referencia (so em sequencia: 0 -> 1 -> 2). Painel de UI grande vem
        // depois da copia escolhida e nao entra nessa conta.
        void run_stats( ID3D11DeviceContext* context )
        {
            for ( auto& slot : g_state.stats )
            {
                if ( !slot.pending || g_state.frame < slot.frame + 2 ) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = context->Map( slot.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped );
                if ( hr == DXGI_ERROR_WAS_STILL_DRAWING )
                {
                    if ( g_state.frame > slot.frame + 30 ) slot.pending = false;
                    continue;
                }
                slot.pending = false;
                if ( FAILED( hr ) ) continue;
                double sum[ 3 ]{};
                for ( int y = 0; y < k_stats_h; ++y )
                {
                    const float* row = reinterpret_cast< const float* >( static_cast< const char* >( mapped.pData ) + y * mapped.RowPitch );
                    for ( int x = 0; x < k_stats_w; ++x )
                        for ( int c = 0; c < 3; ++c ) sum[ c ] += row[ x * 4 + c ];
                }
                context->Unmap( slot.staging, 0 );
                for ( int c = 0; c < 3; ++c ) g_state.coverage[ c ] = static_cast< float >( sum[ c ] / ( k_stats_w * k_stats_h ) );
                // coverage[0] = escrita 2 mudou, [1] = escrita 3 mudou, [2] = UI na tela.
                int k = 0;
                if ( ( slot.valid & 2 ) && g_state.coverage[ 0 ] > 0.85f )
                {
                    k = 1;
                    if ( ( slot.valid & 4 ) && g_state.coverage[ 1 ] > 0.85f ) k = 2;
                }
                if ( k == g_state.ref_sel ) g_state.ref_votes = 0;
                else if ( k == g_state.ref_vote && ++g_state.ref_votes >= 4 )
                {
                    diag::writef( diag::level::info, "[depth] pre-HUD copy %d -> %d (coverage %.2f/%.2f/%.2f)",
                                  g_state.ref_sel, k, g_state.coverage[ 0 ], g_state.coverage[ 1 ], g_state.coverage[ 2 ] );
                    g_state.ref_sel = k;
                    g_state.ref_votes = 0;
                }
                else if ( k != g_state.ref_vote ) { g_state.ref_vote = k; g_state.ref_votes = 1; }
                g_state.ui_coverage = g_state.coverage[ 2 ];
            }

            // Nova grade a cada 4 frames, com as copias deste frame.
            if ( g_state.ref_count <= 0 || !g_state.ref_ok[ 0 ] || g_state.frame < g_state.last_stats_frame + 4 ) return;
            module_state::stats_slot* free_slot{};
            for ( auto& slot : g_state.stats ) if ( !slot.pending ) { free_slot = &slot; break; }
            if ( !free_slot ) return;
            int valid = 0;
            for ( int j = 0; j < g_state.ref_count; ++j ) if ( g_state.ref_ok[ j ] ) valid |= 1 << j;
            const float sc[ 8 ]{ static_cast< float >( k_stats_w ), static_cast< float >( k_stats_h ),
                                 ( valid & 2 ) ? 1.0f : 0.0f, ( valid & 4 ) ? 1.0f : 0.0f,
                                 static_cast< float >( std::max( g_state.ref_used, 0 ) ), 0.0f, 0.0f, 0.0f };
            if ( !write_buffer( context, g_state.pass_cb, sc, sizeof( sc ) ) ) return;
            ID3D11ShaderResourceView* srvs[ 4 ]{ g_state.orig.srv, g_state.refs[ 0 ].srv,
                                                 ( valid & 2 ) ? g_state.refs[ 1 ].srv : g_state.refs[ 0 ].srv,
                                                 ( valid & 4 ) ? g_state.refs[ 2 ].srv : g_state.refs[ 0 ].srv };
            // t2/t3 nao sao salvos pelo postfx (so t0/t1): guarda e devolve.
            ID3D11ShaderResourceView* saved[ 2 ]{};
            context->PSGetShaderResources( 2, 2, saved );
            draw( context, g_state.stats_rtv, g_state.ps_stats, srvs, 4, k_stats_w, k_stats_h, true );
            context->PSSetShaderResources( 2, 2, saved );
            for ( auto*& srv : saved ) safe_release( srv );
            context->OMSetRenderTargets( 0, nullptr, nullptr );
            context->CopyResource( free_slot->staging, g_state.stats_tex );
            free_slot->pending = true;
            free_slot->frame = g_state.frame;
            free_slot->valid = valid;
            g_state.last_stats_frame = g_state.frame;
        }

        void log_status( bool ok )
        {
            const auto now = std::chrono::steady_clock::now( );
            char status[ 192 ]{};
            if ( ok )
                _snprintf_s( status, sizeof( status ), _TRUNCATE, "ok src=%s %ux%u fmt=%u msaa=%u fg=%d hud=%s target=%s",
                             g_state.raw_reason, g_state.raw.desc.Width, g_state.raw.desc.Height,
                             static_cast< unsigned >( g_state.raw.desc.Format ), g_state.raw.desc.SampleDesc.Count,
                             g_state.fg_valid ? 1 : 0, g_state.ref_used >= 0 ? g_state.ref_reason[ g_state.ref_used ] : "none",
                             g_state.learned_src ? "learned" : "backbuffer" );
            else
                _snprintf_s( status, sizeof( status ), _TRUNCATE, "none tracked=%d bb_seen=%d camera=%d",
                             g_state.dsv_count, g_state.bb_binds ? 1 : 0, systems::g_view.has_camera( ) ? 1 : 0 );
            // Estado novo sai na hora; o mesmo estado so repete a cada 30 s.
            if ( std::strcmp( status, g_state.last_status ) == 0 && now < g_state.next_log ) return;
            std::memcpy( g_state.last_status, status, sizeof( status ) );
            g_state.next_log = now + std::chrono::seconds( 30 );
            if ( ok )
                diag::writef( diag::level::info, "[depth] %s vp=%s[%.3f,%.3f] cal=%.6f", status, g_state.scene_vp_valid ? "" : "unknown", g_state.scene_vp_min, g_state.scene_vp_max, g_state.cal_delta );
            else
                diag::writef( diag::level::info, "[depth] %s om_immediate=%u om_other=%u bb_binds=%u", status,
                              g_state.om_immediate, g_state.om_other_contexts.load( std::memory_order_relaxed ), g_state.bb_binds );
        }

        void bind_extras( ID3D11DeviceContext* context )
        {
            if ( g_state.bound ) return;
            context->PSGetShaderResources( 2, 4, g_state.saved_srv );
            context->PSGetSamplers( k_sampler_slot, 1, &g_state.saved_sampler );
            context->PSGetConstantBuffers( k_cb_slot, 2, g_state.saved_cb );
            ID3D11ShaderResourceView* srvs[ 2 ]{
                g_state.prepared_ok ? g_state.lin_srv : nullptr,
                g_state.cb.state[ 3 ] > 0.5f && g_state.ref_used >= 0 ? g_state.refs[ g_state.ref_used ].srv : nullptr };
            context->PSSetShaderResources( k_depth_slot, 2, srvs );
            context->PSSetSamplers( k_sampler_slot, 1, &g_state.sampler_point );
            ID3D11Buffer* cbs[ 2 ]{ g_state.depth_cb, g_state.body_buf };
            context->PSSetConstantBuffers( k_cb_slot, 2, cbs );
            g_state.bound = true;
        }

        void unbind_extras( ID3D11DeviceContext* context )
        {
            if ( !g_state.bound ) return;
            context->PSSetShaderResources( 2, 4, g_state.saved_srv );
            context->PSSetSamplers( k_sampler_slot, 1, &g_state.saved_sampler );
            context->PSSetConstantBuffers( k_cb_slot, 2, g_state.saved_cb );
            for ( auto*& srv : g_state.saved_srv ) safe_release( srv );
            safe_release( g_state.saved_sampler );
            for ( auto*& cbuf : g_state.saved_cb ) safe_release( cbuf );
            g_state.bound = false;
        }

        void vote_viewport( UINT weight )
        {
            if ( !g_state.vp_known || !g_state.scene_dsv_bound ) return;
            for ( int i = 0; i < g_state.vp_bucket_count; ++i )
            {
                auto& bk = g_state.vp_buckets[ i ];
                if ( std::fabs( bk.min - g_state.vp_min ) < 1e-5f && std::fabs( bk.max - g_state.vp_max ) < 1e-5f ) { bk.votes += weight; return; }
            }
            if ( g_state.vp_bucket_count < static_cast< int >( g_state.vp_buckets.size( ) ) )
                g_state.vp_buckets[ g_state.vp_bucket_count++ ] = { g_state.vp_min, g_state.vp_max, weight };
        }

        // Faixa com mais votos neste frame vira a do 3D (fica valendo nos
        // frames sem votos). Viewmodel/decals com faixa propria perdem pros
        // draws do mundo.
        // Faixa do MUNDO: o 3D skybox tambem desenha no DSV da cena com a faixa
        // de tras ([0.95, 1] no CS2) e ganhava nos votos frame sim frame nao
        // (log 10-07 01:46). O mundo e' a faixa da ponta PERTO da camera
        // (padrao: menor MinDepth; reversed: maior MaxDepth). Troca so depois de
        // 20 frames seguidos com a mesma candidata; log so na troca aceita.
        void update_scene_viewport( )
        {
            const bool reversed = g_state.raw_clear >= 0.0f && g_state.raw_clear < 0.5f;
            int best = -1;
            for ( int i = 0; i < g_state.vp_bucket_count; ++i )
            {
                const auto& bk = g_state.vp_buckets[ i ];
                if ( bk.votes < 3 || !( bk.max > bk.min + 0.01f ) || bk.min < 0.0f || bk.max > 1.0f ) continue;
                if ( best < 0 ) { best = i; continue; }
                const auto& cur = g_state.vp_buckets[ best ];
                const bool nearer = reversed ? bk.max > cur.max + 1e-4f : bk.min < cur.min - 1e-4f;
                const bool same_end = reversed ? std::fabs( bk.max - cur.max ) <= 1e-4f : std::fabs( bk.min - cur.min ) <= 1e-4f;
                if ( nearer || ( same_end && bk.votes > cur.votes ) ) best = i;
            }
            if ( best < 0 ) return;
            const auto& bk = g_state.vp_buckets[ best ];
            const bool is_current = g_state.scene_vp_valid && std::fabs( bk.min - g_state.scene_vp_min ) <= 1e-4f && std::fabs( bk.max - g_state.scene_vp_max ) <= 1e-4f;
            if ( is_current ) { g_state.vp_cand_frames = 0; return; }
            const bool same_cand = std::fabs( bk.min - g_state.vp_cand_min ) <= 1e-4f && std::fabs( bk.max - g_state.vp_cand_max ) <= 1e-4f;
            g_state.vp_cand_frames = same_cand ? g_state.vp_cand_frames + 1 : 1;
            g_state.vp_cand_min = bk.min;
            g_state.vp_cand_max = bk.max;
            if ( g_state.scene_vp_valid && g_state.vp_cand_frames < 20 ) return;
            diag::writef( diag::level::info, "[depth] scene viewport depth range [%.4f, %.4f] (votes %u, %d ranges seen)",
                          bk.min, bk.max, bk.votes, g_state.vp_bucket_count );
            g_state.scene_vp_min = bk.min;
            g_state.scene_vp_max = bk.max;
            g_state.scene_vp_valid = true;
            g_state.vp_cand_frames = 0;
        }

        void count_obj_reason( const char* reason )
        {
            for ( auto& r : g_state.obj_sec_reasons )
            {
                if ( r.name == reason ) { ++r.count; return; }
                if ( !r.name ) { r = { reason, 1 }; return; }
            }
        }

        // Estado D3D completo do motor no meio do frame (o que o pass toca).
        struct mid_state
        {
            ID3D11RenderTargetView* rtv[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{};
            ID3D11DepthStencilView* dsv{};
            ID3D11BlendState* blend{};
            FLOAT blend_factor[ 4 ]{};
            UINT sample_mask{};
            ID3D11DepthStencilState* ds{};
            UINT stencil_ref{};
            ID3D11RasterizerState* rs{};
            D3D11_VIEWPORT vp[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT vp_count{};
            D3D11_RECT sc[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT sc_count{};
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps{};
            ID3D11GeometryShader* gs{};
            ID3D11HullShader* hs{};
            ID3D11DomainShader* dsh{};
            ID3D11ShaderResourceView* ps_srv[ 6 ]{};
            ID3D11SamplerState* ps_smp[ 2 ]{};
            ID3D11Buffer* ps_cb[ 3 ]{};
            ID3D11InputLayout* il{};
            D3D11_PRIMITIVE_TOPOLOGY topo{};
        };

        void mid_save( ID3D11DeviceContext* c, mid_state& s )
        {
            c->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.rtv, &s.dsv );
            c->OMGetBlendState( &s.blend, s.blend_factor, &s.sample_mask );
            c->OMGetDepthStencilState( &s.ds, &s.stencil_ref );
            c->RSGetState( &s.rs );
            s.vp_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            c->RSGetViewports( &s.vp_count, s.vp );
            s.sc_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            c->RSGetScissorRects( &s.sc_count, s.sc );
            c->VSGetShader( &s.vs, nullptr, nullptr );
            c->PSGetShader( &s.ps, nullptr, nullptr );
            c->GSGetShader( &s.gs, nullptr, nullptr );
            c->HSGetShader( &s.hs, nullptr, nullptr );
            c->DSGetShader( &s.dsh, nullptr, nullptr );
            c->PSGetShaderResources( 0, 6, s.ps_srv );
            c->PSGetSamplers( 0, 2, s.ps_smp );
            c->PSGetConstantBuffers( 0, 3, s.ps_cb );
            c->IAGetInputLayout( &s.il );
            c->IAGetPrimitiveTopology( &s.topo );
        }

        void mid_restore( ID3D11DeviceContext* c, mid_state& s )
        {
            c->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.rtv, s.dsv );
            c->OMSetBlendState( s.blend, s.blend_factor, s.sample_mask );
            c->OMSetDepthStencilState( s.ds, s.stencil_ref );
            c->RSSetState( s.rs );
            c->RSSetViewports( s.vp_count, s.vp_count ? s.vp : nullptr );
            c->RSSetScissorRects( s.sc_count, s.sc_count ? s.sc : nullptr );
            c->VSSetShader( s.vs, nullptr, 0 );
            c->PSSetShader( s.ps, nullptr, 0 );
            c->GSSetShader( s.gs, nullptr, 0 );
            c->HSSetShader( s.hs, nullptr, 0 );
            c->DSSetShader( s.dsh, nullptr, 0 );
            c->PSSetShaderResources( 0, 6, s.ps_srv );
            c->PSSetSamplers( 0, 2, s.ps_smp );
            c->PSSetConstantBuffers( 0, 3, s.ps_cb );
            c->IASetInputLayout( s.il );
            c->IASetPrimitiveTopology( s.topo );
            for ( auto*& r : s.rtv ) safe_release( r );
            safe_release( s.dsv ); safe_release( s.blend ); safe_release( s.ds ); safe_release( s.rs );
            safe_release( s.vs ); safe_release( s.ps ); safe_release( s.gs ); safe_release( s.hs ); safe_release( s.dsh );
            for ( auto*& r : s.ps_srv ) safe_release( r );
            for ( auto*& r : s.ps_smp ) safe_release( r );
            for ( auto*& r : s.ps_cb ) safe_release( r );
            safe_release( s.il );
        }

        // Formato tipado pra resolver/copiar o RT da cena (o motor usa TYPELESS).
        DXGI_FORMAT typed_color( DXGI_FORMAT f )
        {
            switch ( color_group( f ) )
            {
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
            case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
            default: return f;   // R11G11B10_FLOAT etc. ja sao tipados
            }
        }

        struct obj_snow_cb
        {
            float amount, sparkle, noise_scale, ground_z;
            float color[ 4 ];
            float time, hdr_gain, max_gain, outdoor_only;
            float incremental, lip, has_sky_map, has_exposure;
        };
        static_assert( sizeof( obj_snow_cb ) == 64 );

        // O pass em si. Chamado com o RT da cena + DSV da cena ligados pelo motor,
        // antes do 1o draw translucido. Tudo que mexe e' salvo e devolvido; nossas
        // chamadas passam pelos hooks com internal = true (ignoradas).
        void run_object_snow( ID3D11DeviceContext* context, bool incremental, ID3D11RenderTargetView* explicit_rtv = nullptr )
        {
            ++g_state.obj_skips;   // vira run no fim
            if ( g_state.scene_dsv_index < 0 || g_state.scene_dsv_index >= g_state.dsv_count ) { g_state.obj_status = "no scene dsv"; return; }
            if ( !g_state.lin_tex || !g_state.lin_rtv || !g_state.shaders_ok || !g_state.ps_obj_snow ) { g_state.obj_status = "not ready"; return; }
            if ( !systems::g_view.has_camera( ) ) { g_state.obj_status = "no camera"; return; }
            const auto& scene_dsv = g_state.dsvs[ g_state.scene_dsv_index ];
            ID3D11Device* device{};
            context->GetDevice( &device );
            if ( !device ) return;

            mid_state saved{};
            mid_save( context, saved );
            g_state.internal = true;
            const auto done = [ & ]( const char* status )
                {
                    mid_restore( context, saved );
                    g_state.internal = false;
                    g_state.obj_status = status;
                    count_obj_reason( status );
                    device->Release( );
                };
            // UAVs no OM (pixel shader escrevendo) = estado que nao salvamos: pula.
            ID3D11UnorderedAccessView* uavs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{};
            context->OMGetRenderTargetsAndUnorderedAccessViews( 0, nullptr, nullptr, 0, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, uavs );
            bool has_uav = false;
            for ( auto*& u : uavs ) { has_uav |= u != nullptr; safe_release( u ); }
            if ( has_uav ) return done( "om uav bound" );
            // Heuristica: o RT ligado agora. Motor: o par rastreado (OM nao confiavel no callback).
            ID3D11RenderTargetView* scene_rtv = explicit_rtv ? explicit_rtv : saved.rtv[ 0 ];
            ID3D11Resource* scene_res{};
            if ( scene_rtv ) scene_rtv->GetResource( &scene_res );
            D3D11_TEXTURE2D_DESC sd{};
            const bool tex_ok = scene_res && texture_desc( scene_res, sd ) && sd.ArraySize == 1;
            if ( !tex_ok ) { safe_release( scene_res ); return done( "scene rt not 2d" ); }

            // 1) profundidade do opaco (copia do DSV ligado) e cor da cena ate aqui.
            if ( !g_state.obj_raw.ensure( device, scene_dsv.desc, family_of( scene_dsv.desc.Format ) ) ) { safe_release( scene_res ); return done( "depth copy" ); }
            context->CopyResource( g_state.obj_raw.tex, scene_dsv.tex );
            const DXGI_FORMAT cf = typed_color( sd.Format );
            const bool color_differs = !g_state.obj_color || g_state.obj_color_desc.Width != sd.Width || g_state.obj_color_desc.Height != sd.Height || g_state.obj_color_desc.Format != cf;
            // Incremental num RT diferente do 1o pass (log 10-11: metade dos
            // passes = "color copy" todo frame) nao e' a cena: pula sem recriar.
            if ( incremental && color_differs ) { safe_release( scene_res ); return done( "incr rt differs" ); }
            if ( color_differs )
            {
                safe_release( g_state.obj_color_srv );
                safe_release( g_state.obj_color );
                D3D11_TEXTURE2D_DESC td{};
                td.Width = sd.Width; td.Height = sd.Height; td.MipLevels = td.ArraySize = 1; td.Format = cf;
                td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_state.obj_color ) )
                     || FAILED( device->CreateShaderResourceView( g_state.obj_color, nullptr, &g_state.obj_color_srv ) ) )
                {
                    static bool logged{};
                    if ( !logged )
                    {
                        logged = true;
                        diag::writef( diag::level::warning, "[depth] object snow color copy failed: rt %ux%u fmt %d samples %u -> typed %d",
                                      sd.Width, sd.Height, static_cast< int >( sd.Format ), sd.SampleDesc.Count, static_cast< int >( cf ) );
                    }
                    safe_release( g_state.obj_color_srv ); safe_release( g_state.obj_color );
                    safe_release( scene_res );
                    return done( "color copy" );
                }
                g_state.obj_color_desc = td;
            }
            if ( sd.SampleDesc.Count > 1 ) context->ResolveSubresource( g_state.obj_color, 0, scene_res, 0, cf );
            else if ( sd.MipLevels == 1 && sd.Format == cf ) context->CopyResource( g_state.obj_color, scene_res );
            else if ( sd.MipLevels == 1 ) context->CopySubresourceRegion( g_state.obj_color, 0, 0, 0, 0, scene_res, 0, nullptr );
            safe_release( scene_res );

            // 2) profundidade linear com o modelo deste frame (faixa do viewport).
            update_scene_viewport( );
            resolve_cb rc{};
            const float clear = scene_dsv.clear_value >= 0.0f ? scene_dsv.clear_value : g_state.raw_clear;
            if ( !build_constants( systems::g_view.matrix( ), clear, rc ) ) return done( "model" );
            rc.src_w = static_cast< float >( g_state.obj_raw.desc.Width );
            rc.src_h = static_cast< float >( g_state.obj_raw.desc.Height );
            rc.has_fg = 0.0f;
            if ( !write_buffer( context, g_state.pass_cb, &rc, sizeof( rc ) ) ) return done( "cb" );
            ID3D11ShaderResourceView* rs[ 2 ]{ g_state.obj_raw.srv, g_state.obj_raw.srv };
            draw( context, g_state.lin_rtv, g_state.obj_raw.desc.SampleDesc.Count > 1 ? g_state.ps_resolve_ms : g_state.ps_resolve, rs, 2 );
            context->OMSetRenderTargets( 0, nullptr, nullptr );
            auto& cb = g_state.cb;
            cb.state[ 0 ] = 1.0f;
            cb.state[ 3 ] = 0.0f;
            cb.screen[ 0 ] = 1.0f / static_cast< float >( g_state.width );
            cb.screen[ 1 ] = 1.0f / static_cast< float >( g_state.height );
            cb.screen[ 2 ] = static_cast< float >( g_state.width );
            cb.screen[ 3 ] = static_cast< float >( g_state.height );
            cb.misc[ 0 ] = g_state.time;
            // Meio do frame: viewmodel ainda nao foi desenhado; o corte de 30 u
            // so abria um buraco na neve logo embaixo do jogador (10-11).
            // Incremental pode cair depois do viewmodel: mantem o corte la.
            cb.misc[ 1 ] = incremental ? k_viewmodel_cut : 2.0f;
            cb.misc[ 2 ] = 1.0f;
            if ( !write_buffer( context, g_state.depth_cb, &cb, sizeof( cb ) ) ) return done( "cb" );
            if ( !write_buffer( context, g_state.body_buf, &g_state.body, sizeof( g_state.body ) ) ) return done( "cb" );

            // 2b) Exposicao suavizada (1o pass do frame): log da media geometrica
            // da cena misturado com o valor anterior. 11-13: DESCE devagar (tau
            // 4 s) e SOBE na hora (2o draw, BLEND_OP_MAX) — o piso de brilho da
            // neve vem daqui; com subida lenta, sair do escuro pro claro deixava
            // a neve cinza ate a media alcancar.
            if ( !incremental && g_state.ps_exposure && g_state.blend_factor )
            {
                if ( !g_state.exp_tex )
                {
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1;
                    td.Format = DXGI_FORMAT_R16_FLOAT; td.SampleDesc.Count = 1;
                    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                    if ( FAILED( device->CreateTexture2D( &td, nullptr, &g_state.exp_tex ) )
                         || FAILED( device->CreateRenderTargetView( g_state.exp_tex, nullptr, &g_state.exp_rtv ) )
                         || FAILED( device->CreateShaderResourceView( g_state.exp_tex, nullptr, &g_state.exp_srv ) ) )
                    {
                        safe_release( g_state.exp_srv ); safe_release( g_state.exp_rtv ); safe_release( g_state.exp_tex );
                    }
                    // Valor inicial bem baixo (log): se o 1o frame descartar (so
                    // ceu na tela), o max do 2o draw nao fica preso em lixo alto.
                    if ( g_state.exp_rtv )
                    {
                        const FLOAT low[ 4 ]{ -20.0f, 0.0f, 0.0f, 1.0f };
                        context->ClearRenderTargetView( g_state.exp_rtv, low );
                    }
                    g_state.exp_valid = false;
                }
                if ( g_state.exp_rtv )
                {
                    const float dt = std::clamp( g_state.time - g_state.exp_last_time, 0.0f, 1.0f );
                    g_state.exp_last_time = g_state.time;
                    const float k = g_state.exp_valid ? 1.0f - std::exp( -dt / 4.0f ) : 1.0f;
                    D3D11_VIEWPORT ev{};
                    ev.Width = ev.Height = 1.0f;
                    ev.MaxDepth = 1.0f;
                    context->OMSetRenderTargets( 1, &g_state.exp_rtv, nullptr );
                    context->RSSetViewports( 1, &ev );
                    context->RSSetState( g_state.raster );
                    context->GSSetShader( nullptr, nullptr, 0 );
                    context->HSSetShader( nullptr, nullptr, 0 );
                    context->DSSetShader( nullptr, nullptr, 0 );
                    context->VSSetShader( g_state.vs, nullptr, 0 );
                    context->PSSetShader( g_state.ps_exposure, nullptr, 0 );
                    ID3D11ShaderResourceView* es[ 5 ]{ g_state.obj_color_srv, nullptr, nullptr, nullptr, g_state.lin_srv };
                    context->PSSetShaderResources( 0, 5, es );
                    ID3D11SamplerState* esm[ 2 ]{ g_state.sampler_linear, g_state.sampler_point };
                    context->PSSetSamplers( 0, 2, esm );
                    ID3D11Buffer* ecb[ 2 ]{ g_state.pass_cb, g_state.depth_cb };
                    context->PSSetConstantBuffers( 0, 2, ecb );
                    const FLOAT bf[ 4 ]{ k, k, k, k };
                    context->OMSetBlendState( g_state.blend_factor, bf, 0xffffffff );
                    context->OMSetDepthStencilState( nullptr, 0 );
                    context->IASetInputLayout( nullptr );
                    context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
                    context->Draw( 3, 0 );
                    // Sobe na hora: max(amortecido, deste frame).
                    if ( g_state.blend_max )
                    {
                        context->OMSetBlendState( g_state.blend_max, bf, 0xffffffff );
                        context->Draw( 3, 0 );
                    }
                    ID3D11ShaderResourceView* en[ 5 ]{};
                    context->PSSetShaderResources( 0, 5, en );
                    context->OMSetRenderTargets( 0, nullptr, nullptr );
                    g_state.exp_valid = true;
                }
            }
            ID3D11ShaderResourceView* exposure_srv = g_state.exp_valid ? g_state.exp_srv : nullptr;
            ID3D11ShaderResourceView* sky_srv{};
#ifndef AMPHS_POSTFX_DEPTH_TEST
            sky_srv = deep_snow::sky_map( device, context );
#endif

            const auto& w = settings::g_world.m_weather;
            D3D11_TEXTURE2D_DESC scene_desc = sd;   // tamanho do RT da cena (viewport dos passes)

            // 2c) Pocas (11-13): manchas d'agua com reflexo da cena, ANTES da neve
            // (a neve cobre a poca). So no 1o pass do frame. Mesma mistura alfa.
            if ( !incremental && puddles_mid_on( ) && g_state.ps_puddles_mid )
            {
                puddle_mid_cb pc{};
                const float coverage = param( w.puddles_amount.value, 0.3f, 0.0f, 1.0f );
                pc.amount = coverage;
                pc.reflection = param( w.puddles_reflection.value, 0.5f, 0.0f, 1.0f );
                pc.patches = param( w.puddles_ripple.value, 0.6f, 0.0f, 1.0f );
                pc.raining = raining( ) ? 1.0f : 0.0f;
                pc.time = g_state.time;
                pc.has_sky_map = sky_srv ? 1.0f : 0.0f;
                pc.has_exposure = exposure_srv ? 1.0f : 0.0f;
                // Mesmos niveis do material molhado: "+ every flat surface" (>= .5)
                // empoca tambem debaixo de teto; abaixo disso so ao ar livre.
                pc.outdoor_only = coverage < 0.5f ? 1.0f : 0.0f;
                // Reserva (sem ceu na tela): ceu nublado ~2.3x a exposicao, levemente azulado.
                pc.sky_tint[ 0 ] = 1.9f; pc.sky_tint[ 1 ] = 2.25f; pc.sky_tint[ 2 ] = 2.8f; pc.sky_tint[ 3 ] = 0.0f;
                pc.ripple = param( w.rain_ripples.value, 1.0f, 0.0f, 2.0f );
                if ( write_buffer( context, g_state.pass_cb, &pc, sizeof( pc ) ) )
                {
                    D3D11_VIEWPORT pv{};
                    pv.Width = static_cast< float >( scene_desc.Width );
                    pv.Height = static_cast< float >( scene_desc.Height );
                    pv.MaxDepth = 1.0f;
                    context->OMSetRenderTargets( 1, &scene_rtv, nullptr );
                    context->RSSetViewports( 1, &pv );
                    context->RSSetState( g_state.raster );
                    context->GSSetShader( nullptr, nullptr, 0 );
                    context->HSSetShader( nullptr, nullptr, 0 );
                    context->DSSetShader( nullptr, nullptr, 0 );
                    context->VSSetShader( g_state.vs, nullptr, 0 );
                    context->PSSetShader( g_state.ps_puddles_mid, nullptr, 0 );
                    ID3D11ShaderResourceView* ps_srvs[ 6 ]{ g_state.obj_color_srv, nullptr, exposure_srv, sky_srv, g_state.lin_srv, nullptr };
                    context->PSSetShaderResources( 0, 6, ps_srvs );
                    ID3D11SamplerState* ps_smps[ 2 ]{ g_state.sampler_linear, g_state.sampler_point };
                    context->PSSetSamplers( 0, 2, ps_smps );
                    ID3D11Buffer* ps_cbs[ 3 ]{ g_state.pass_cb, g_state.depth_cb, g_state.body_buf };
                    context->PSSetConstantBuffers( 0, 3, ps_cbs );
                    const FLOAT pf[ 4 ]{};
                    context->OMSetBlendState( g_state.blend_alpha, pf, 0xffffffff );
                    context->OMSetDepthStencilState( nullptr, 0 );
                    context->IASetInputLayout( nullptr );
                    context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
                    context->Draw( 3, 0 );
                    ID3D11ShaderResourceView* ps_nulls[ 6 ]{};
                    context->PSSetShaderResources( 0, 6, ps_nulls );
                    context->OMSetRenderTargets( 0, nullptr, nullptr );
                    if ( g_state.puddle_runs++ == 0 )
                        diag::writef( diag::level::info, "[depth] puddles mid-frame pass on: coverage=%.2f reflection=%.2f patches=%.2f outdoor_only=%d sky_map=%d exposure=%d rain=%d",
                                      pc.amount, pc.reflection, pc.patches, pc.outdoor_only > 0.5f ? 1 : 0,
                                      sky_srv ? 1 : 0, exposure_srv ? 1 : 0, pc.raining > 0.5f ? 1 : 0 );
                }
            }

            // 3) neve no RT da cena (mistura alfa; MSAA: cada amostra mistura com a sua cor).
            const bool paint = objects_paint_on( );
            obj_snow_cb oc{};
            oc.amount = param( w.snow_cover_amount.value, 0.6f, 0.0f, 1.0f ) * 0.5f + 0.4f;
            oc.sparkle = param( w.snow_cover_sparkle.value, 0.5f, 0.0f, 1.0f );
            oc.noise_scale = param( w.snow_cover_noise_scale.value, 1.0f, 0.1f, 8.0f );
            oc.ground_z = g_state.ground_valid ? g_state.ground_z : cb.eye[ 2 ] - 64.0f;
            const auto col = w.snow_cover_color.value.to_float( );
            for ( int i = 0; i < 4; ++i ) oc.color[ i ] = col[ i ];
            oc.time = g_state.time;
            const bool hdr = cf == DXGI_FORMAT_R16G16B16A16_FLOAT || cf == DXGI_FORMAT_R11G11B10_FLOAT || cf == DXGI_FORMAT_R32G32B32A32_FLOAT;
            // Ganho sobre a luz LOCAL (maximo da superficie, nao a luma do pixel):
            // neve ~0.9 de albedo contra o texel mais claro ~0.5.
            oc.hdr_gain = 3.2f;   // escala HDR: ver postfx_ps_snow_objects.hlsl (10-11)
            oc.max_gain = hdr ? 3.0f : 2.6f;
            oc.lip = 4.0f;   // capa que desce pela face lateral abaixo da quina (u)
            oc.outdoor_only = 1.0f;
            oc.incremental = incremental && g_state.lin_prev_srv ? 1.0f : 0.0f;
            oc.has_sky_map = sky_srv ? 1.0f : 0.0f;
            oc.has_exposure = exposure_srv ? 1.0f : 0.0f;
            if ( !write_buffer( context, g_state.pass_cb, &oc, sizeof( oc ) ) ) return done( "cb" );
            D3D11_VIEWPORT vp{};
            vp.Width = static_cast< float >( sd.Width );
            vp.Height = static_cast< float >( sd.Height );
            vp.MaxDepth = 1.0f;
            context->OMSetRenderTargets( 1, &scene_rtv, nullptr );
            context->RSSetViewports( 1, &vp );
            context->RSSetState( g_state.raster );
            context->GSSetShader( nullptr, nullptr, 0 );
            context->HSSetShader( nullptr, nullptr, 0 );
            context->DSSetShader( nullptr, nullptr, 0 );
            context->VSSetShader( g_state.vs, nullptr, 0 );
            context->PSSetShader( g_state.ps_obj_snow, nullptr, 0 );
            ID3D11ShaderResourceView* srvs[ 6 ]{ g_state.obj_color_srv, incremental ? g_state.lin_prev_srv : nullptr, exposure_srv, sky_srv, g_state.lin_srv, nullptr };
            context->PSSetShaderResources( 0, 6, srvs );
            ID3D11SamplerState* smps[ 2 ]{ g_state.sampler_linear, g_state.sampler_point };
            context->PSSetSamplers( 0, 2, smps );
            ID3D11Buffer* cbs[ 3 ]{ g_state.pass_cb, g_state.depth_cb, g_state.body_buf };
            context->PSSetConstantBuffers( 0, 3, cbs );
            const FLOAT factor[ 4 ]{};
            context->OMSetBlendState( g_state.blend_alpha, factor, 0xffffffff );
            context->OMSetDepthStencilState( nullptr, 0 );
            context->IASetInputLayout( nullptr );
            context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
            if ( paint )
            {
                // Pixels escritos (a neve descarta onde nao cobre): query livre do anel.
                module_state::px_query* pq{};
                for ( auto& q : g_state.px_queries ) if ( q.q && !q.pending ) { pq = &q; break; }
                if ( pq ) context->Begin( pq->q );
                context->Draw( 3, 0 );
                if ( pq ) { context->End( pq->q ); pq->pending = true; pq->frame = g_state.frame; }
            }
            ID3D11ShaderResourceView* nulls[ 6 ]{};
            context->PSSetShaderResources( 0, 6, nulls );
#ifndef AMPHS_POSTFX_DEPTH_TEST
            // 4) Neve funda (malha 3D) com depth de verdade: DSV nosso na textura
            // de depth da cena. So no 1o pass do frame (incremental = so pintura).
            if ( deep_snow_on( ) && !incremental )
            {
                if ( g_state.deep_dsv_tex != scene_dsv.tex )
                {
                    safe_release( g_state.deep_dsv );
                    g_state.deep_dsv_tex = nullptr;
                    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
                    switch ( family_of( scene_dsv.desc.Format ) )
                    {
                    case family::d24s8: dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; break;
                    case family::d32: dd.Format = DXGI_FORMAT_D32_FLOAT; break;
                    case family::d32s8: dd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; break;
                    case family::d16: dd.Format = DXGI_FORMAT_D16_UNORM; break;
                    default: dd.Format = DXGI_FORMAT_UNKNOWN; break;
                    }
                    dd.ViewDimension = scene_dsv.desc.SampleDesc.Count > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                    if ( dd.Format != DXGI_FORMAT_UNKNOWN && ( scene_dsv.desc.BindFlags & D3D11_BIND_DEPTH_STENCIL )
                         && SUCCEEDED( device->CreateDepthStencilView( scene_dsv.tex, &dd, &g_state.deep_dsv ) ) )
                        g_state.deep_dsv_tex = scene_dsv.tex;
                    else
                        diag::writef( diag::level::warning, "[deep snow] scene DSV view failed (format %d, samples %u)",
                                      static_cast< int >( scene_dsv.desc.Format ), scene_dsv.desc.SampleDesc.Count );
                }
                if ( g_state.deep_dsv )
                {
                    deep_snow::draw_ctx dc{};
                    dc.context = context;
                    dc.device = device;
                    dc.rtv = scene_rtv;
                    dc.dsv = g_state.deep_dsv;
                    dc.width = sd.Width;
                    dc.height = sd.Height;
                    std::memcpy( dc.m, g_state.model_m, sizeof( dc.m ) );
                    dc.depth_a = g_state.model_a;
                    dc.depth_b = g_state.model_b;
                    dc.reversed = cb.state[ 1 ] > 0.5f;
                    dc.eye[ 0 ] = cb.eye[ 0 ]; dc.eye[ 1 ] = cb.eye[ 1 ]; dc.eye[ 2 ] = cb.eye[ 2 ];
                    dc.scene_srv = g_state.obj_color_srv;
                    dc.lin_srv = g_state.lin_srv;
                    dc.exposure_srv = exposure_srv;
                    dc.depth_cb = g_state.depth_cb;
                    dc.smp_linear = g_state.sampler_linear;
                    dc.smp_point = g_state.sampler_point;
                    dc.time = g_state.time;
                    (void) deep_snow::draw( dc );
                }
            }
            // 5) Night lights de shader e flashlight: aditivos no RT da cena (sem DSV), so no 1o pass.
            if ( ( night_lights_on( ) || flashlight_on( ) ) && !incremental )
            {
                deep_snow::draw_ctx nc{};
                nc.context = context;
                nc.device = device;
                nc.rtv = scene_rtv;
                nc.width = sd.Width;
                nc.height = sd.Height;
                std::memcpy( nc.m, g_state.model_m, sizeof( nc.m ) );
                nc.depth_a = g_state.model_a;
                nc.depth_b = g_state.model_b;
                nc.reversed = cb.state[ 1 ] > 0.5f;
                nc.eye[ 0 ] = cb.eye[ 0 ]; nc.eye[ 1 ] = cb.eye[ 1 ]; nc.eye[ 2 ] = cb.eye[ 2 ];
                nc.scene_srv = g_state.obj_color_srv;
                nc.lin_srv = g_state.lin_srv;
                nc.exposure_srv = exposure_srv;
                nc.depth_cb = g_state.depth_cb;
                nc.smp_linear = g_state.sampler_linear;
                nc.smp_point = g_state.sampler_point;
                nc.time = g_state.time;
                if ( night_lights_on( ) ) (void) night_lights::draw_gpu( nc );
                if ( flashlight_on( ) ) (void) flashlight::draw_gpu( nc );
            }
#endif
            // Profundidade deste pass vira a referencia do proximo incremental.
            if ( g_state.lin_prev ) context->CopyResource( g_state.lin_prev, g_state.lin_tex );
            --g_state.obj_skips;
            ++g_state.obj_runs;
            ++g_state.obj_sec_runs;
            if ( incremental ) ++g_state.obj_sec_incr;
            done( "ok" );
        }

        bool engine_call( ID3D11DeviceContext* context )
        {
            if ( !g_state.active.load( std::memory_order_relaxed ) ) return false;
            if ( context != g_state.immediate )
            {
                g_state.om_other_contexts.fetch_add( 1, std::memory_order_relaxed );
                return false;
            }
            return !g_state.in_present && !g_state.internal;
        }

    } // namespace

    // ── hooks ──

    void begin_present( IDXGISwapChain* swap_chain )
    {
        g_state.in_present = true;
        if ( !swap_chain ) return;
        if ( swap_chain != g_state.swap_chain )
        {
            // Swapchain nova (device recriado): nada do anterior vale.
            on_resize( );
            g_state.swap_chain = swap_chain;
            g_state.immediate = nullptr;
        }
        if ( !g_state.immediate )
        {
            ID3D11Device* device{};
            if ( SUCCEEDED( swap_chain->GetDevice( __uuidof( ID3D11Device ), reinterpret_cast< void** >( &device ) ) ) && device )
            {
                ID3D11DeviceContext* context{};
                device->GetImmediateContext( &context );
                g_state.immediate = context;   // identidade; vive tanto quanto o device
                safe_release( context );
                device->Release( );
            }
        }
        // Ponteiro sem ref: segurar ref no backbuffer faria o ResizeBuffers do
        // jogo falhar. So e' usado depois de um RTV vivo provar que e' ele.
        ID3D11Texture2D* bb{};
        if ( SUCCEEDED( swap_chain->GetBuffer( 0, __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &bb ) ) ) && bb )
        {
            g_state.back_buffer = bb;
            bb->GetDesc( &g_state.bb_desc );
            bb->Release( );
        }
    }

    void end_present( )
    {
#ifndef AMPHS_POSTFX_DEPTH_TEST
        deep_snow::trim( );
        // Object snow e as pocas decidem "ao ar livre" pelo mapa de teto dos traces.
        deep_snow::set_sky_map_wanted( objects_paint_on( ) || puddles_mid_on( ) );
#endif
        if ( g_state.dumping )
        {
            dump_write( );
            if ( g_state.obj_wanted )
                diag::writef( diag::level::info, "[depth] object snow frame: status=%s passes=%d opaque=%u late=%u ground=%.1f(%d) eye_z=%.1f vp=[%.3f,%.3f] engine_trigger=%d",
                              g_state.obj_status, g_state.obj_runs_frame, g_state.opaque_draws, g_state.late_opaque,
                              g_state.ground_z, g_state.ground_valid ? 1 : 0, g_state.cb.eye[ 2 ], g_state.scene_vp_min, g_state.scene_vp_max,
                              g_state.obj_engine_trigger ? 1 : 0 );
            g_state.dumping = false;
        }
        // Aprende o alvo: a ultima escrita no backbuffer foi copia/resolve de uma
        // textura que recebeu draws depois do 3D => a imagem final (com HUD) e'
        // montada nela; o pre-HUD passa a ser o primeiro draw nela.
        if ( ( g_state.last_bb_write == 2 || g_state.last_bb_write == 3 ) && g_state.last_bb_src )
        {
            const int i = rt_stat_index( g_state.last_bb_src, false );
            D3D11_TEXTURE2D_DESC td{};
            // Mesmo tamanho e grupo de formato (no CS2: MSAA 4x R8G8B8A8_TYPELESS resolvida no backbuffer).
            const bool fits = texture_desc( g_state.last_bb_src, td ) && td.Width == g_state.bb_desc.Width
                           && td.Height == g_state.bb_desc.Height && color_group( td.Format ) == color_group( g_state.bb_desc.Format );
            if ( i >= 0 && g_state.rts[ i ].draws > 0 && fits && g_state.last_bb_src != g_state.learned_src )
            {
                safe_release( g_state.learned_src );
                g_state.learned_src = g_state.last_bb_src;
                g_state.learned_src->AddRef( );
                diag::writef( diag::level::info, "[depth] pre-HUD target learned: %ux%u ms=%u (copied/resolved into back buffer)",
                              td.Width, td.Height, td.SampleDesc.Count );
            }
        }
        else if ( g_state.last_bb_write == 1 && g_state.learned_src )
        {
            safe_release( g_state.learned_src );
            diag::writef( diag::level::info, "[depth] pre-HUD target back to the back buffer" );
        }

        // So captura se alguem consumiu neste frame (prepare chamado): com o
        // postfx pulado (performance mode...) os hooks ficam ociosos.
        const bool consumed = g_state.prepared_frame == g_state.frame;
        const bool was_active = g_state.active.load( std::memory_order_relaxed );
        // Object snow: diagnostico 1 Hz (so enquanto ligado).
        if ( g_state.obj_wanted )
        {
            ++g_state.obj_sec_frames;
            if ( g_state.obj_runs_frame > 0 ) ++g_state.obj_sec_trigger_frames; else ++g_state.obj_sec_no_trigger;
            g_state.obj_sec_opaque += g_state.opaque_draws;
            g_state.obj_sec_late += g_state.late_opaque;
            // Pixels escritos (queries prontas, sem esperar a GPU).
            if ( g_state.immediate )
                for ( auto& q : g_state.px_queries )
                {
                    if ( !q.pending || g_state.frame < q.frame + 2 ) continue;
                    UINT64 samples{};
                    const HRESULT hr = g_state.immediate->GetData( q.q, &samples, sizeof( samples ), D3D11_ASYNC_GETDATA_DONOTFLUSH );
                    if ( hr == S_OK ) { g_state.obj_sec_pixels += samples; q.pending = false; }
                    else if ( g_state.frame > q.frame + 30 ) q.pending = false;
                }
            const auto now = std::chrono::steady_clock::now( );
            if ( now >= g_state.obj_next_log )
            {
                char reasons[ 160 ]{};
                std::size_t used = 0;
                for ( const auto& r : g_state.obj_sec_reasons )
                    if ( r.name && used + 1 < sizeof( reasons ) )
                        used += static_cast< std::size_t >( _snprintf_s( reasons + used, sizeof( reasons ) - used, _TRUNCATE, "%s%s=%u", used ? "," : "", r.name, r.count ) );
                const unsigned f = std::max( 1u, g_state.obj_sec_frames );
                diag::writef( diag::level::info, "[depth] object snow 1s: trigger=%s(engine passes %u, engine %s) frames=%u with_pass=%u no_point=%u passes=%u(incr %u) opaque/frame=%llu late/frame=%llu px_written=%llu results={%s} ground=%.1f(%d) vp=[%.3f,%.3f]",
                              g_state.obj_sec_engine ? "engine" : "d3d state", g_state.obj_sec_engine, g_state.engine_status, g_state.obj_sec_frames, g_state.obj_sec_trigger_frames,
                              g_state.obj_sec_no_trigger, g_state.obj_sec_runs, g_state.obj_sec_incr, g_state.obj_sec_opaque / f, g_state.obj_sec_late / f,
                              g_state.obj_sec_pixels, reasons, g_state.ground_z, g_state.ground_valid ? 1 : 0, g_state.scene_vp_min, g_state.scene_vp_max );
                g_state.obj_next_log = now + std::chrono::seconds( 1 );
                g_state.obj_sec_frames = g_state.obj_sec_runs = g_state.obj_sec_incr = g_state.obj_sec_no_trigger = g_state.obj_sec_trigger_frames = 0;
                g_state.obj_sec_engine = 0;
                g_state.obj_sec_pixels = g_state.obj_sec_opaque = g_state.obj_sec_late = 0;
                g_state.obj_sec_reasons = {};
            }
        }
        g_state.opaque_draws = 0;
        g_state.late_opaque = 0;
        g_state.obj_done = false;
        g_state.obj_runs_frame = 0;
        g_state.opaque_at_last_run = 0;
        reset_frame_tracking( );
        ++g_state.frame;
        g_state.requested_last = g_state.requested;
        const bool want = ( settings_want( ) || g_state.requested ) && consumed;
        g_state.requested = false;
        const bool active = want && g_state.immediate && g_state.back_buffer;
        if ( active && !was_active ) { g_state.active_since = g_state.frame; g_state.next_dump_frame = g_state.frame + 300; }
        // Dump de 1 frame: ~5 s depois de ligar e de novo ~1 min depois (2 por sessao).
        g_state.dumping = active && g_state.dumps_left > 0 && g_state.frame >= g_state.next_dump_frame && systems::g_view.has_camera( );
        if ( g_state.dumping ) { --g_state.dumps_left; g_state.next_dump_frame = g_state.frame + 3600; }
        g_state.obj_wanted = active && object_snow_on( ) && g_state.lin_tex != nullptr;
        g_state.active.store( active, std::memory_order_relaxed );
        g_state.in_present = false;
    }

    void on_set_render_targets( ID3D11DeviceContext* context, UINT num_views,
                                ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv )
    {
        if ( !engine_call( context ) ) return;
        ++g_state.om_immediate;

        ID3D11Resource* rt = num_views > 0 && num_views <= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT && rtvs ? rtv_resource( rtvs[ 0 ] ) : nullptr;
        const bool was_target = g_state.rt0_is_target;
        g_state.rt0 = rt;
        g_state.rt0_is_bb = rt && rt == back_buffer_res( );
        g_state.rt0_is_target = rt && rt == target( );
        if ( g_state.dumping ) dump_push( 'O', dump_id( rt ), dump_dsv_id( dsv ), num_views, 0.0f );

        // Backbuffer/alvo junto com o DSV da cena = o 3D desenhando direto nele,
        // nao o fim do 3D: conta como bind normal do DSV.
        const int dsv_index = dsv && !g_state.bb_bound ? classify_dsv( dsv ) : -1;
        const bool seen = scene_seen( );
        g_state.scene_dsv_bound = dsv_index >= 0;
        g_state.rt0_is_scene = false;
        if ( dsv_index >= 0 && rt )
        {
            D3D11_TEXTURE2D_DESC td{};
            const auto& dd = g_state.dsvs[ dsv_index ].desc;
            g_state.rt0_is_scene = texture_desc( rt, td ) && td.SampleDesc.Count == dd.SampleDesc.Count
                                && td.Width == dd.Width && td.Height == dd.Height;
            g_state.scene_dsv_index = dsv_index;
            // Ultimo RTV da cena ligado junto com o DSV da cena (gatilho do motor).
            if ( g_state.rt0_is_scene && rtvs[ 0 ] != g_state.scene_rtv )
            {
                safe_release( g_state.scene_rtv );
                g_state.scene_rtv = rtvs[ 0 ];
                g_state.scene_rtv->AddRef( );
            }
        }
        vote_viewport( 1 );

        // Sem hooks de draw (falharam): fallback antigo, captura ao sair do alvo.
        if ( was_target && !g_state.rt0_is_target && !g_state.rt0_is_bb && g_state.hud_armed && !g_state.draw_hooks && g_state.ref_count == 0 )
            capture_ref( target( ), "unbind" );

        if ( ( g_state.rt0_is_target || g_state.rt0_is_bb ) && dsv_index < 0 )
        {
            ++g_state.bb_binds;
            if ( !g_state.bb_bound && seen ) end_of_3d( );
        }
        // Arma no alvo aprendido OU no backbuffer: se o motor trocou de caminho
        // (desenhou a cena direto no backbuffer), a copia sai desse frame mesmo.
        if ( ( g_state.rt0_is_target || g_state.rt0_is_bb ) && g_state.bb_bound ) g_state.hud_armed = true;

        // So RTs que podem ser a imagem final (tamanho e grupo de formato do
        // backbuffer): o CS2 liga 30+ RTs de bloom/Panorama depois do 3D e a
        // tabela pequena enchia antes da RT final (dump 10-06 22:14, learned=0).
        g_state.rt0_index = -1;
        if ( rt && seen && dsv_index < 0 )
        {
            D3D11_TEXTURE2D_DESC td{};
            if ( texture_desc( rt, td ) && td.Width == g_state.bb_desc.Width && td.Height == g_state.bb_desc.Height
                 && color_group( td.Format ) == color_group( g_state.bb_desc.Format ) )
                g_state.rt0_index = rt_stat_index( rt, true );
        }

        if ( dsv_index >= 0 && !g_state.bb_bound )
        {
            ++g_state.dsvs[ dsv_index ].binds;
            ++g_state.dsvs[ dsv_index ].segment_binds;
        }
    }

    void on_clear_depth( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv, UINT flags, float depth )
    {
        if ( !engine_call( context ) ) return;
        if ( g_state.dumping ) dump_push( 'C', dump_dsv_id( dsv ), -1, flags, depth );
        if ( g_state.bb_bound || !dsv || !( flags & D3D11_CLEAR_DEPTH ) ) return;
        const int index = classify_dsv( dsv );
        if ( index < 0 ) return;
        auto& t = g_state.dsvs[ index ];
        // Clear no meio do frame: guarda o segmento maior (mundo) antes de apagar.
        // O valor do clear que vale pra esta copia e' o que ABRIU o segmento.
        const UINT held = g_state.raw_frame == g_state.frame ? g_state.raw_segment_binds : 0u;
        if ( t.segment_binds >= k_min_binds && t.segment_binds > held )
            capture_world( index, "before clear" );
        if ( std::isfinite( depth ) ) t.clear_value = std::clamp( depth, 0.0f, 1.0f );
        t.segment_binds = 0;
    }

    void on_draw( ID3D11DeviceContext* context )
    {
        if ( !engine_call( context ) ) return;
        g_state.draw_hooks = true;
        ++g_state.draws_since_event;
        if ( g_state.scene_dsv_bound ) vote_viewport( 4 );
        if ( g_state.rt0_index >= 0 ) ++g_state.rts[ g_state.rt0_index ].draws;
        if ( g_state.rt0_is_bb ) g_state.last_bb_write = 1;
        // Primeiro draw no alvo depois do 3D = a cena (tonemap/final) chegou nele.
        // Escritas no alvo depois do 3D: copia apos cada uma das 3 primeiras.
        if ( g_state.bb_bound && g_state.ref_count < 3 && ( g_state.rt0_is_target || g_state.rt0_is_bb ) )
            capture_ref( g_state.rt0_is_target ? target( ) : back_buffer_res( ), draw_reason( g_state.ref_count ) );
    }

    void on_copy( ID3D11DeviceContext* context, ID3D11Resource* dst, ID3D11Resource* src, int kind, DXGI_FORMAT format )
    {
        if ( !engine_call( context ) || !dst ) return;
        g_state.draw_hooks = true;
        if ( g_state.dumping ) dump_push( kind == 2 ? 'S' : kind == 1 ? 'R' : 'Y', dump_id( dst ), dump_id( src ), 0, 0.0f );
        const bool to_bb = dst == back_buffer_res( );
        const bool to_target = dst == target( );
        if ( !to_bb && !to_target ) return;
        if ( to_bb )
        {
            g_state.last_bb_write = kind == 2 ? 3 : 2;
            if ( kind == 2 ) g_state.final_resolve_fmt = format;
            safe_release( g_state.last_bb_src );
            g_state.last_bb_src = src;
            if ( src ) src->AddRef( );
        }
        if ( !g_state.bb_bound && scene_seen( ) ) end_of_3d( );
        // Cena copiada/resolvida no alvo: o que vier depois e' HUD.
        // Copia/resolve de uma RT que recebeu draws depois do 3D direto no
        // backbuffer = composicao final (a HUD ja esta dentro): nunca vira
        // referencia. O alvo e' aprendido no fim deste frame.
        const int src_stat = src ? rt_stat_index( src, false ) : -1;
        const bool final_composite = to_bb && src_stat >= 0 && g_state.rts[ src_stat ].draws > 0;
        if ( to_target && g_state.bb_bound && g_state.ref_count < 3 && !final_composite )
        {
            const int slot = g_state.ref_count;
            capture_ref( dst, kind == 2 ? "resolve" : "copy" );
            g_state.ref_from_bb_copy[ slot ] = to_bb;
        }
    }

    bool wants_extra_hooks( ) { return g_state.active.load( std::memory_order_relaxed ); }

    internal_scope::internal_scope( ) : m_previous{ g_state.internal } { g_state.internal = true; }
    internal_scope::~internal_scope( ) { g_state.internal = m_previous; }

    void on_set_blend_state( ID3D11DeviceContext* context, ID3D11BlendState* state )
    {
        if ( context != g_state.immediate || g_state.in_present || g_state.internal ) return;
        bool on = false;
        if ( state )
        {
            if ( state == g_state.last_blend ) on = g_state.last_blend_on;
            else
            {
                D3D11_BLEND_DESC d{};
                state->GetDesc( &d );
                on = d.RenderTarget[ 0 ].BlendEnable != FALSE;
                g_state.last_blend = state;
                g_state.last_blend_on = on;
            }
        }
        g_state.blend_on = on;
    }

    void on_set_depth_stencil_state( ID3D11DeviceContext* context, ID3D11DepthStencilState* state )
    {
        if ( context != g_state.immediate || g_state.in_present || g_state.internal ) return;
        bool write = true;   // nulo = padrao do D3D (depth ligado, escrita ligada)
        if ( state )
        {
            if ( state == g_state.last_ds ) write = g_state.last_ds_write;
            else
            {
                D3D11_DEPTH_STENCIL_DESC d{};
                state->GetDesc( &d );
                write = d.DepthEnable && d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
                g_state.last_ds = state;
                g_state.last_ds_write = write;
            }
        }
        g_state.depth_write = write;
    }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        if ( !g_state.obj_wanted || !engine_call( context ) || !g_state.scene_dsv_bound ) return;
        if ( g_state.depth_write )
        {
            ++g_state.opaque_draws;
            if ( g_state.obj_done ) ++g_state.late_opaque;
            return;
        }
        // (b) heuristica: so sem o ponto do motor. O CS2 intercala opacos e
        // translucidos (~105 draws; log 10-07 01:46: 31 opacos depois do 1o
        // translucido). Entao: 1o pass no 1o translucido depois de >= 16 opacos;
        // se vierem >= 8 opacos novos, pass INCREMENTAL antes do proximo
        // translucido, so nos pixels cuja profundidade mudou (max 3 por frame).
        const bool engine_recent = g_state.engine_fire_frame && g_state.frame - g_state.engine_fire_frame <= 30;
        if ( g_state.obj_engine_trigger || engine_recent || !g_state.blend_on || !g_state.rt0_is_scene ) return;
        if ( g_state.obj_runs_frame >= 3 ) return;
        const bool first = g_state.obj_runs_frame == 0;
        if ( first ? g_state.opaque_draws < 16 : g_state.opaque_draws < g_state.opaque_at_last_run + 8 ) return;
        g_state.obj_done = true;
        ++g_state.obj_runs_frame;
        g_state.opaque_at_last_run = g_state.opaque_draws;
        run_object_snow( context, !first );
    }

    void set_object_snow_engine_trigger( bool available ) { g_state.obj_engine_trigger = available; }

    void set_engine_trigger_status( const char* status ) { if ( status ) g_state.engine_status = status; }

    bool object_snow_wanted( ) { return g_state.obj_wanted; }

    bool object_snow_engine_point( )
    {
        // Callback do motor (display list, render thread, depois da layer ancora
        // da view "Player 0"). Liga o par RT/DSV da cena rastreado e roda o pass;
        // 1x por frame. Sem par ou fora de hora: nada (heuristica segue valendo).
        ID3D11DeviceContext* context = g_state.immediate;
        if ( !context || !g_state.obj_wanted || g_state.obj_done || g_state.in_present || g_state.internal ) return false;
        if ( !g_state.active.load( std::memory_order_relaxed ) ) return false;
        if ( !g_state.scene_rtv || g_state.scene_dsv_index < 0 ) { count_obj_reason( "engine: no scene pair" ); return false; }
        g_state.obj_done = true;
        ++g_state.obj_runs_frame;
        g_state.engine_fire_frame = g_state.frame;
        ++g_state.obj_sec_engine;
        g_state.opaque_at_last_run = g_state.opaque_draws;
        run_object_snow( context, false, g_state.scene_rtv );
        return std::strcmp( g_state.obj_status, "ok" ) == 0;
    }

    bool object_snow_point( ID3D11DeviceContext* context )
    {
        // (a) ponto do motor: fronteira opaco -> translucido da view principal.
        // Exige o RT/DSV da cena ligados agora (senao nao e' a view principal).
        if ( !g_state.obj_wanted || !engine_call( context ) || g_state.obj_done ) return false;
        if ( !g_state.scene_dsv_bound || !g_state.rt0_is_scene ) return false;
        g_state.obj_done = true;
        ++g_state.obj_runs_frame;
        run_object_snow( context, false );
        return std::strcmp( g_state.obj_status, "ok" ) == 0;
    }

    void on_set_viewports( ID3D11DeviceContext* context, UINT count, const D3D11_VIEWPORT* viewports )
    {
        // Estado do contexto: anota mesmo com a captura desligada (o 1o frame
        // capturado ja sabe a faixa). Nossos desenhos no Present nao contam.
        if ( context != g_state.immediate || g_state.in_present || g_state.internal || !count || !viewports ) return;
        const float mn = viewports[ 0 ].MinDepth, mx = viewports[ 0 ].MaxDepth;
        if ( !std::isfinite( mn ) || !std::isfinite( mx ) ) return;
        g_state.vp_min = mn;
        g_state.vp_max = mx;
        g_state.vp_known = true;
        if ( g_state.active.load( std::memory_order_relaxed ) ) vote_viewport( 1 );
    }


    // ── consumidores ──

    void request( ) { g_state.requested = true; }

    bool wanted( ) { return settings_want( ) || g_state.requested || g_state.requested_last; }

    bool prepare( ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back_buffer )
    {
        if ( g_state.prepared_frame == g_state.frame ) return g_state.prepared_ok;
        g_state.prepared_frame = g_state.frame;
        g_state.prepared_ok = false;
        g_state.cb.state[ 0 ] = g_state.cb.state[ 3 ] = 0.0f;
        if ( !device || !context || !back_buffer ) return false;

        const auto now = std::chrono::steady_clock::now( );
        const float elapsed = std::chrono::duration<float>( now - g_state.last_time ).count( );
        g_state.last_time = now;
        if ( elapsed > 0.0f && elapsed < 0.25f )
        {
            g_state.time += elapsed;
            if ( g_state.time > 3600.0f ) g_state.time -= 3600.0f;
        }

        if ( !ensure_shaders( device ) || !ensure_targets( device, back_buffer ) ) return false;
        // Cor do Present ANTES de qualquer pass nosso: base da mascara de HUD.
        context->CopyResource( g_state.orig.tex, back_buffer );
        auto& cb = g_state.cb;
        cb.screen[ 0 ] = 1.0f / static_cast< float >( g_state.width );
        cb.screen[ 1 ] = 1.0f / static_cast< float >( g_state.height );
        cb.screen[ 2 ] = static_cast< float >( g_state.width );
        cb.screen[ 3 ] = static_cast< float >( g_state.height );
        cb.misc[ 0 ] = g_state.time;
        cb.misc[ 1 ] = k_viewmodel_cut;
        // Efeitos nunca somem com UI aberta (so os pixels de UI ficam intactos).
        cb.misc[ 2 ] = 1.0f;

        const auto finish = [ & ]( bool ok )
            {
                (void) write_buffer( context, g_state.depth_cb, &cb, sizeof( cb ) );
                log_status( ok );
                g_state.prepared_ok = ok;
                return ok;
            };

        // Fallback: o motor nunca escreveu no alvo depois do 3D neste frame.
        if ( g_state.raw_frame != g_state.frame && !g_state.bb_bound && g_state.immediate == context )
        {
            const int best = best_candidate( );
            if ( best >= 0 && g_state.dsvs[ best ].binds > 0 ) capture_world( best, "present" );
        }
        // Viewmodel com clear proprio e sem fim de 3D detectado: camada da frente agora.
        if ( g_state.raw_frame == g_state.frame && !g_state.fg_valid && !g_state.bb_bound && g_state.raw_source
             && g_state.immediate == context )
        {
            for ( int i = 0; i < g_state.dsv_count; ++i )
            {
                const auto& t = g_state.dsvs[ i ];
                if ( t.tex == g_state.raw_source && t.segment_binds > 0 && t.segment_binds < g_state.raw_segment_binds
                     && copy_depth( g_state.fg, t ) )
                    g_state.fg_valid = true;
            }
        }
        if ( !g_state.raw.srv || g_state.frame - g_state.raw_frame > k_max_stale_frames ) return finish( false );
        if ( !systems::g_view.has_camera( ) ) return finish( false );

        resolve_cb rc{};
        update_scene_viewport( );
        if ( !build_constants( systems::g_view.matrix( ), g_state.raw_clear, rc ) ) return finish( false );
        rc.src_w = static_cast< float >( g_state.raw.desc.Width );
        rc.src_h = static_cast< float >( g_state.raw.desc.Height );
        const bool fg = g_state.fg_valid && g_state.raw_frame == g_state.frame && g_state.fg.srv
                     && g_state.fg.desc.SampleDesc.Count == g_state.raw.desc.SampleDesc.Count;
        rc.has_fg = fg ? 1.0f : 0.0f;
        if ( !write_buffer( context, g_state.pass_cb, &rc, sizeof( rc ) ) ) return finish( false );
        ID3D11ShaderResourceView* srvs[ 2 ]{ g_state.raw.srv, fg ? g_state.fg.srv : g_state.raw.srv };
        draw( context, g_state.lin_rtv, g_state.raw.desc.SampleDesc.Count > 1 ? g_state.ps_resolve_ms : g_state.ps_resolve, srvs, 2 );
        // Solta o RTV: com ele ligado o runtime anula o SRV da mesma textura em t4.
        context->OMSetRenderTargets( 0, nullptr, nullptr );

        run_probe( context );
        build_body( );
        // Pe do jogador pro object snow do proximo frame (leitura de memoria so
        // aqui no Present: nada de SEH no meio do frame do motor).
        g_state.ground_valid = gather_ground( g_state.ground_z );

        // Copia pre-HUD deste frame: a escolhida, ou a mais recente valida antes dela.
        // Copia/resolve DENTRO do backbuffer sem nenhum draw depois = foi a
        // composicao final (HUD dentro): nao e' confiavel.
        g_state.ref_used = -1;
        for ( int j = std::min( g_state.ref_sel, g_state.ref_count - 1 ); j >= 0; --j )
            if ( g_state.ref_ok[ j ] && g_state.refs[ j ].srv && g_state.refs[ j ].width == g_state.width && g_state.refs[ j ].height == g_state.height
                 && !( g_state.ref_from_bb_copy[ j ] && g_state.last_bb_write != 1 ) )
            { g_state.ref_used = j; break; }
        run_stats( context );

        cb.state[ 0 ] = 1.0f;
        cb.state[ 3 ] = g_state.ref_used >= 0 ? 1.0f : 0.0f;
        return finish( true );
    }

    bool has_depth( ) { return g_state.prepared_frame == g_state.frame && g_state.prepared_ok; }
    bool has_hud_reference( ) { return has_depth( ) && g_state.cb.state[ 3 ] > 0.5f; }
    ID3D11ShaderResourceView* depth_srv( ) { return has_depth( ) ? g_state.lin_srv : nullptr; }
    ID3D11ShaderResourceView* hud_reference_srv( ) { return has_hud_reference( ) ? g_state.refs[ g_state.ref_used ].srv : nullptr; }
    const depth_constants& constants( ) { return g_state.cb; }

    bool bind( ID3D11DeviceContext* context )
    {
        if ( !context || !has_depth( ) ) return false;
        bind_extras( context );
        return true;
    }

    void unbind( ID3D11DeviceContext* context )
    {
        if ( context ) unbind_extras( context );
    }

    void apply_scene_passes( ID3D11Device* device, ID3D11DeviceContext* context,
                             ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const bool want_snow = snow_on( );
        const bool want_puddles = puddles_on( );
        const int dbg = debug_view( );
        if ( !rtv ) return;
        // Sempre no inicio da cadeia (mesmo so com SSAO pedindo): a copia
        // original e a estatistica da HUD tem que ver o Present cru.
        const bool ok = prepare( device, context, back_buffer );
        if ( !want_snow && !want_puddles && dbg < 0 ) return;
        if ( !ok && dbg < 0 ) return;
        // Sem copia pre-HUD confiavel neste frame: nao existe como saber onde
        // esta a UI => nem neve nem poca (o reflexo leria a HUD).
        if ( g_state.ref_used < 0 && dbg < 0 ) return;
        if ( !g_state.shaders_ok || !g_state.lin_tex || !g_state.orig.tex ) return;

        const auto& w = settings::g_world.m_weather;
        const bool rain = raining( );
        const bool hud_ref = g_state.cb.state[ 3 ] > 0.5f;
        D3D11_TEXTURE2D_DESC bb_desc{};
        back_buffer->GetDesc( &bb_desc );
        (void) write_buffer( context, g_state.body_buf, &g_state.body, sizeof( g_state.body ) );
        bind_extras( context );
        bool first = true;
        // t0 = cor atual; t2 = cor original do Present (mascara de HUD). O
        // primeiro pass le a propria copia original; os seguintes, uma copia nova.
        const auto current = [ & ]( ) -> ID3D11ShaderResourceView*
            {
                if ( first ) { first = false; return g_state.orig.srv; }
                if ( !g_state.work.ensure( device, bb_desc ) ) return g_state.orig.srv;
                context->CopyResource( g_state.work.tex, back_buffer );
                return g_state.work.srv;
            };

        if ( ok && want_puddles )
        {
            puddle_cb pc{};
            pc.amount = param( w.puddles_amount.value, 0.3f, 0.0f, 1.0f );
            pc.reflection = param( w.puddles_reflection.value, 0.5f, 0.0f, 1.0f );
            pc.ripple = param( w.puddles_ripple.value, 0.6f, 0.0f, 1.0f );
            pc.raining = rain ? 1.0f : 0.0f;
            pc.wet = rain ? 0.1f + 0.6f * pc.amount : 0.4f * pc.amount;
            pc.noise_scale = 1.0f;
            pc.hud_protect = 1.0f;
            pc.time = g_state.time;
            pc.sky_tint[ 0 ] = 0.52f; pc.sky_tint[ 1 ] = 0.58f; pc.sky_tint[ 2 ] = 0.66f; pc.sky_tint[ 3 ] = 1.0f;
            // Sem copia pre-HUD o reflexo NUNCA le a cena (refletiria a HUD).
            pc.has_scene_ref = hud_ref ? 1.0f : 0.0f;
            if ( write_buffer( context, g_state.pass_cb, &pc, sizeof( pc ) ) )
            {
                ID3D11ShaderResourceView* src = current( );
                ID3D11ShaderResourceView* srvs[ 3 ]{ src, hud_ref ? g_state.refs[ g_state.ref_used ].srv : nullptr, g_state.orig.srv };
                draw( context, rtv, g_state.ps_puddles, srvs, 3 );
            }
        }

        if ( ok && want_snow )
        {
            snow_cb sc{};
            sc.amount = param( w.snow_cover_amount.value, 0.6f, 0.0f, 1.0f );
            sc.sparkle = param( w.snow_cover_sparkle.value, 0.5f, 0.0f, 1.0f );
            sc.noise_scale = param( w.snow_cover_noise_scale.value, 1.0f, 0.1f, 8.0f );
            sc.hud_protect = 1.0f;
            const auto col = w.snow_cover_color.value.to_float( );
            sc.color[ 0 ] = col[ 0 ]; sc.color[ 1 ] = col[ 1 ]; sc.color[ 2 ] = col[ 2 ]; sc.color[ 3 ] = col[ 3 ];
            sc.time = g_state.time;
            sc.fade_near = 1500.0f;
            sc.fade_far = 7000.0f;
            if ( write_buffer( context, g_state.pass_cb, &sc, sizeof( sc ) ) )
            {
                ID3D11ShaderResourceView* srvs[ 3 ]{ current( ), nullptr, g_state.orig.srv };
                draw( context, rtv, g_state.ps_snow, srvs, 3 );
            }
        }

        if ( dbg >= 0 )
        {
            const debug_cb dc{ static_cast< float >( std::clamp( dbg, 0, 3 ) ), 0.0f, 0.0f, 0.0f };
            if ( write_buffer( context, g_state.pass_cb, &dc, sizeof( dc ) ) )
            {
                ID3D11ShaderResourceView* srvs[ 3 ]{ current( ), nullptr, g_state.orig.srv };
                draw( context, rtv, g_state.ps_debug, srvs, 3 );
            }
        }
        unbind_extras( context );
    }

    void on_resize( )
    {
        reset_frame_tracking( );
        g_state.raw.release( );
        g_state.fg.release( );
        for ( auto& r : g_state.refs ) r.release( );
        g_state.ref_ok = {};
        g_state.ref_used = -1;
        for ( auto& slot : g_state.stats ) slot.pending = false;
        safe_release( g_state.learned_src );
        g_state.fg_valid = false;
        g_state.raw_frame = 0;
        g_state.prepared_frame = 0;
        g_state.prepared_ok = false;
        g_state.back_buffer = nullptr;
        g_state.bb_desc = {};
        for ( auto& slot : g_state.probes ) slot.pending = false;
        g_state.job = false;
        g_state.active.store( false, std::memory_order_relaxed );
        release_targets( );
        safe_release( g_state.deep_dsv );
        g_state.deep_dsv_tex = nullptr;
    }

    void shutdown( )
    {
        on_resize( );
        safe_release( g_state.vs );
        safe_release( g_state.ps_resolve );
        safe_release( g_state.ps_resolve_ms );
        safe_release( g_state.ps_probe );
        safe_release( g_state.ps_probe_ms );
        safe_release( g_state.ps_puddles );
        safe_release( g_state.ps_snow );
        safe_release( g_state.ps_debug );
        safe_release( g_state.pass_cb );
        safe_release( g_state.depth_cb );
        safe_release( g_state.body_buf );
        safe_release( g_state.sampler_linear );
        safe_release( g_state.sampler_point );
        safe_release( g_state.blend );
        safe_release( g_state.raster );
        safe_release( g_state.probe_rtv );
        safe_release( g_state.probe_tex );
        for ( auto& slot : g_state.probes ) safe_release( slot.staging );
        safe_release( g_state.ps_stats );
        safe_release( g_state.ps_obj_snow );
        safe_release( g_state.blend_alpha );
        safe_release( g_state.ps_exposure );
        safe_release( g_state.blend_factor );
        safe_release( g_state.blend_max );
        safe_release( g_state.ps_puddles_mid );
        safe_release( g_state.exp_srv );
        safe_release( g_state.exp_rtv );
        safe_release( g_state.exp_tex );
        g_state.exp_valid = false;
        safe_release( g_state.obj_color_srv );
        safe_release( g_state.obj_color );
        g_state.obj_raw.release( );
        safe_release( g_state.stats_rtv );
        safe_release( g_state.stats_tex );
        for ( auto& slot : g_state.stats ) safe_release( slot.staging );
        g_state.shaders_ok = g_state.shaders_tried = false;
        g_state.immediate = nullptr;
        g_state.swap_chain = nullptr;
        g_state.time = 0.0f;
#ifndef AMPHS_POSTFX_DEPTH_TEST
        deep_snow::release_gpu( );
#endif
    }

} // namespace features::world::postfx_depth
