#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/misc/performance.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/cstypes.hpp>

#include "../world.hpp"
// Profundidade da cena + snow cover / puddles (postfx_depth.cpp).
#include "postfx/postfx_depth.hpp"
// Shader sky: caminho de tela (fallback quando a layer de ceu do motor falta).
#include <core/features/world/sky_shader.hpp>

// PostFX runs before the menu. Motion history contains only the short temporal
// exposure, never chromatic aberration, lens rain or overlay pixels. Timing is measured at
// presentation and reset when disabled, resized, or interrupted by a long gap.
#include "postfx/motion_timing.hpp"

#include "postfx/postfx_vs.inc"
#include "postfx/postfx_ps_motion.inc"
#include "postfx/postfx_ps_chroma.inc"
#include "postfx/postfx_ps_world_mask.inc"
#include "postfx/postfx_ps_rain.inc"
#include "postfx/postfx_ps_rays.inc"
#include "postfx/postfx_ps_rays_source.inc"
#include "postfx/postfx_ps_nvg.inc"
#include "postfx/postfx_ps_thermal.inc"
#include "postfx/postfx_ps_crt.inc"
#include "postfx/postfx_ps_psychedelic.inc"
#include "postfx/postfx_ps_grade.inc"
#include "postfx/postfx_ps_kill.inc"
#include "postfx/postfx_ps_screen.inc"
#include "postfx/postfx_ps_gfx_down.inc"
#include "postfx/postfx_ps_gfx_blur.inc"
#include "postfx/postfx_ps_gfx.inc"
#include "postfx/postfx_ps_gfx_ao.inc"
#include "postfx/postfx_ps_gfx_ao_blur.inc"

namespace features::world {

    namespace {

        struct post_cb
        {
            float amount;
            float k;
            float texel_x;
            float texel_y;
        };

        // Layouts dos looks — espelham os cbuffers dos .hlsl (float4 alinhado).
        struct nvg_cb
        {
            float tint_r, tint_g, tint_b, vignette;
            float grain, glow, gain, time;
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( nvg_cb ) == 48 );

        struct thermal_cb
        {
            float palette, blur, grain, time;
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( thermal_cb ) == 32 );

        struct crt_cb
        {
            float pixel_size, scanlines, scanline_count, curvature;
            float rgb_mask, chroma, vignette, width;
            float height, time, pad0, pad1;
        };
        static_assert( sizeof( crt_cb ) == 48 );

        struct psychedelic_cb
        {
            float chroma_strength, chroma_speed, swirl, hue_speed;
            float wave_amp, wave_freq, kaleido_segments, time;
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( psychedelic_cb ) == 48 );

        struct grade_cb
        {
            float exposure, contrast, saturation, temperature;
            float tint, shadows, highlights, split;
            float glow, preset_grain, grade_on, pad_grade;
            float grain_amount, grain_size, grain_time, grain_on;
            float vig_strength, vig_radius, vig_softness, vig_on;
            float vig_r, vig_g, vig_b, time;
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( grade_cb ) == 112 );

        // Presets do color grading (indice = color_grading_preset). O ultimo
        // ("custom") le os sliders. Campos: exposure, contrast, saturation,
        // temperature, tint, shadows, highlights, split, glow, grain.
        struct grade_preset
        {
            float exposure, contrast, saturation, temperature, tint,
                  shadows, highlights, split, glow, grain;
        };
        constexpr grade_preset k_grade_presets[] = {
            { 0.00f, 1.15f, 0.90f,  0.10f,  0.00f,  0.08f, -0.10f, 0.55f, 0.10f, 0.00f }, // cinematic
            { 0.00f, 1.50f, 0.00f,  0.00f,  0.00f, -0.05f,  0.00f, 0.00f, 0.00f, 0.22f }, // noir
            { 0.10f, 1.05f, 1.50f,  0.00f,  0.00f,  0.03f, -0.30f, 0.00f, 0.35f, 0.00f }, // anime
            { -0.05f, 0.90f, 0.75f, 0.35f,  0.05f,  0.15f, -0.15f, 0.20f, 0.05f, 0.10f }, // vintage
            { 0.00f, 1.10f, 0.85f, -0.45f, -0.05f,  0.00f,  0.00f, 0.00f, 0.00f, 0.00f }, // cold
        };
        constexpr int k_grade_custom = static_cast< int >( std::size( k_grade_presets ) );

        // Espelha o KillCB do postfx_ps_kill.hlsl.
        struct kill_cb
        {
            float center_x, center_y, progress, wave_strength;
            float wave_on, desat, aspect, segment_count;
            float keep_enemy, wave_radius, pad0, pad1;
            float tint[ 4 ];
            float segs[ kill_wave::k_segments ][ 4 ];
            float radii[ kill_wave::k_segments ];
        };
        static_assert( sizeof( kill_cb ) == 384 );

        // Espelha o ScreenCB do postfx_ps_screen.hlsl.
        struct screen_cb
        {
            float style, progress, strength, aspect;
            float elapsed, seed, rainbow, duration;
            float color[ 4 ];
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( screen_cb ) == 64 );

        float smooth01( float edge0, float edge1, float x )
        {
            const float t = std::clamp( ( x - edge0 ) / ( edge1 - edge0 ), 0.0f, 1.0f );
            return t * t * ( 3.0f - 2.0f * t );
        }

        struct rain_cb
        {
            float resolution_x;
            float resolution_y;
            float time;
            float intensity;
            float density;
            float flow;          // tempo ja escalado pela velocidade
            float droplet_size;
            float fog;
            float drift;         // deslocamento lateral integrado (gotas grandes)
            float smear;         // velocidade lateral atual, assinada (-1.5..1.5)
            float rush;          // 0..1: escorrendo acelerado (estica as gotas)
            float jolt;          // 0..1: tranco do pouso
        };
        static_assert( sizeof( rain_cb ) == 48 );

        float rain_parameter( float value, float fallback, float low, float high )
        {
            return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
        }

        struct state_backup
        {
            ID3D11RenderTargetView* rtv{};
            ID3D11DepthStencilView* dsv{};
            D3D11_VIEWPORT viewports[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT viewport_count{ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE };
            ID3D11RasterizerState* rasterizer{};
            ID3D11GeometryShader* gs{};
            ID3D11HullShader* hs{};
            ID3D11DomainShader* ds{};
            ID3D11PixelShader* ps{};
            ID3D11VertexShader* vs{};
            ID3D11ShaderResourceView* srv_0{};
            ID3D11ShaderResourceView* srv_1{};
            ID3D11SamplerState* sampler{};
            ID3D11Buffer* cb{};
            ID3D11InputLayout* input_layout{};
            D3D11_PRIMITIVE_TOPOLOGY topology{ D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED };
            ID3D11BlendState* blend{};
            FLOAT blend_factor[ 4 ]{};
            UINT sample_mask{ 0xffffffff };
        };

        void save_state( ID3D11DeviceContext* context, state_backup& b )
        {
            context->OMGetRenderTargets( 1, &b.rtv, &b.dsv );
            context->RSGetViewports( &b.viewport_count, b.viewports );
            context->RSGetState( &b.rasterizer );
            context->GSGetShader( &b.gs, nullptr, nullptr );
            context->HSGetShader( &b.hs, nullptr, nullptr );
            context->DSGetShader( &b.ds, nullptr, nullptr );
            context->PSGetShader( &b.ps, nullptr, nullptr );
            context->VSGetShader( &b.vs, nullptr, nullptr );
            context->PSGetShaderResources( 0, 1, &b.srv_0 );
            context->PSGetShaderResources( 1, 1, &b.srv_1 );
            context->PSGetSamplers( 0, 1, &b.sampler );
            context->PSGetConstantBuffers( 0, 1, &b.cb );
            context->IAGetInputLayout( &b.input_layout );
            context->IAGetPrimitiveTopology( &b.topology );
            context->OMGetBlendState( &b.blend, b.blend_factor, &b.sample_mask );
        }

        void restore_state( ID3D11DeviceContext* context, state_backup& b )
        {
            context->OMSetRenderTargets( 1, &b.rtv, b.dsv );
            if ( b.viewport_count )
            {
                context->RSSetViewports( b.viewport_count, b.viewports );
            }
            context->RSSetState( b.rasterizer );
            context->GSSetShader( b.gs, nullptr, 0 );
            context->HSSetShader( b.hs, nullptr, 0 );
            context->DSSetShader( b.ds, nullptr, 0 );
            context->PSSetShader( b.ps, nullptr, 0 );
            context->VSSetShader( b.vs, nullptr, 0 );
            ID3D11ShaderResourceView* srv_0 = b.srv_0;
            ID3D11ShaderResourceView* srv_1 = b.srv_1;
            context->PSSetShaderResources( 0, 1, &srv_0 );
            context->PSSetShaderResources( 1, 1, &srv_1 );
            context->PSSetSamplers( 0, 1, &b.sampler );
            context->PSSetConstantBuffers( 0, 1, &b.cb );
            context->IASetInputLayout( b.input_layout );
            context->IASetPrimitiveTopology( b.topology );
            context->OMSetBlendState( b.blend, b.blend_factor, b.sample_mask );

            if ( b.rtv ) b.rtv->Release( );
            if ( b.dsv ) b.dsv->Release( );
            if ( b.ps ) b.ps->Release( );
            if ( b.vs ) b.vs->Release( );
            if ( b.srv_0 ) b.srv_0->Release( );
            if ( b.srv_1 ) b.srv_1->Release( );
            if ( b.sampler ) b.sampler->Release( );
            if ( b.cb ) b.cb->Release( );
            if ( b.input_layout ) b.input_layout->Release( );
            if ( b.blend ) b.blend->Release( );
            if ( b.rasterizer ) b.rasterizer->Release( );
            if ( b.gs ) b.gs->Release( );
            if ( b.hs ) b.hs->Release( );
            if ( b.ds ) b.ds->Release( );
        }

    } // namespace

    bool postfx::ensure_shaders( ID3D11Device* device )
    {
        if ( this->m_shaders_ok ) return true;
        if ( this->m_shaders_tried ) return false;
        this->m_shaders_tried = true;

        if ( FAILED( device->CreateVertexShader(
                 g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ),
                 nullptr, &this->m_vs ) ) )
        {
            return false;
        }

        if ( FAILED( device->CreatePixelShader(
                 g_postfx_ps_motion_bytecode, sizeof( g_postfx_ps_motion_bytecode ),
                 nullptr, &this->m_ps_motion ) ) )
        {
            return false;
        }

        if ( FAILED( device->CreatePixelShader(
                 g_postfx_ps_chroma_bytecode, sizeof( g_postfx_ps_chroma_bytecode ),
                 nullptr, &this->m_ps_chroma ) ) )
        {
            return false;
        }

        if ( FAILED( device->CreatePixelShader( g_postfx_ps_world_mask_bytecode,
                sizeof( g_postfx_ps_world_mask_bytecode ), nullptr, &this->m_ps_world_mask ) ) ) return false;

        if ( FAILED( device->CreatePixelShader(
                 g_postfx_ps_rain_bytecode, sizeof( g_postfx_ps_rain_bytecode ),
                 nullptr, &this->m_ps_rain ) ) )
        {
            return false;
        }

        if ( FAILED( device->CreatePixelShader( g_postfx_ps_rays_bytecode,
                sizeof( g_postfx_ps_rays_bytecode ), nullptr, &this->m_ps_rays ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_rays_source_bytecode,
                sizeof( g_postfx_ps_rays_source_bytecode ), nullptr, &this->m_ps_rays_source ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_nvg_bytecode,
                sizeof( g_postfx_ps_nvg_bytecode ), nullptr, &this->m_ps_nvg ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_thermal_bytecode,
                sizeof( g_postfx_ps_thermal_bytecode ), nullptr, &this->m_ps_thermal ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_crt_bytecode,
                sizeof( g_postfx_ps_crt_bytecode ), nullptr, &this->m_ps_crt ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_psychedelic_bytecode,
                sizeof( g_postfx_ps_psychedelic_bytecode ), nullptr, &this->m_ps_psychedelic ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_grade_bytecode,
                sizeof( g_postfx_ps_grade_bytecode ), nullptr, &this->m_ps_grade ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_kill_bytecode,
                sizeof( g_postfx_ps_kill_bytecode ), nullptr, &this->m_ps_kill ) ) ) return false;
        if ( FAILED( device->CreatePixelShader( g_postfx_ps_screen_bytecode,
                sizeof( g_postfx_ps_screen_bytecode ), nullptr, &this->m_ps_screen ) ) ) return false;

        static_assert( sizeof( rain_cb ) <= k_cb_bytes && sizeof( grade_cb ) <= k_cb_bytes && sizeof( kill_cb ) <= k_cb_bytes );
        D3D11_BUFFER_DESC cb_desc{};
        cb_desc.ByteWidth = static_cast< UINT >( k_cb_bytes );
        cb_desc.Usage = D3D11_USAGE_DYNAMIC;
        cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if ( FAILED( device->CreateBuffer( &cb_desc, nullptr, &this->m_cb ) ) ) return false;

        D3D11_SAMPLER_DESC samp_desc{};
        samp_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp_desc.AddressU = samp_desc.AddressV = samp_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samp_desc.MaxLOD = D3D11_FLOAT32_MAX;
        if ( FAILED( device->CreateSamplerState( &samp_desc, &this->m_sampler ) ) ) return false;

        D3D11_BLEND_DESC blend_desc{};
        blend_desc.RenderTarget[ 0 ].BlendEnable = FALSE;
        blend_desc.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if ( FAILED( device->CreateBlendState( &blend_desc, &this->m_blend_opaque ) ) ) return false;

        D3D11_RASTERIZER_DESC raster_desc{};
        raster_desc.FillMode = D3D11_FILL_SOLID;
        raster_desc.CullMode = D3D11_CULL_NONE;
        raster_desc.DepthClipEnable = TRUE;
        if ( FAILED( device->CreateRasterizerState( &raster_desc, &this->m_rasterizer ) ) ) return false;

        this->m_shaders_ok = true;
        return true;
    }

    void postfx::release_textures( )
    {
        if ( this->m_rays_source_rtv ) { this->m_rays_source_rtv->Release(); this->m_rays_source_rtv = nullptr; }
        if ( this->m_rays_source_srv ) { this->m_rays_source_srv->Release(); this->m_rays_source_srv = nullptr; }
        if ( this->m_rays_source_tex ) { this->m_rays_source_tex->Release(); this->m_rays_source_tex = nullptr; }
        if ( this->m_copy_srv ) { this->m_copy_srv->Release( ); this->m_copy_srv = nullptr; }
        if ( this->m_copy_tex ) { this->m_copy_tex->Release( ); this->m_copy_tex = nullptr; }
        if ( this->m_hist_srv ) { this->m_hist_srv->Release( ); this->m_hist_srv = nullptr; }
        if ( this->m_hist_tex ) { this->m_hist_tex->Release( ); this->m_hist_tex = nullptr; }
        this->release_world_mask( );
        this->m_width = this->m_height = 0;
        this->m_format = DXGI_FORMAT_UNKNOWN;
        this->m_hist_valid = false;
        this->m_last_frame = {};
        this->m_rain_time = 0.0f;
        this->m_rain_flow = 0.0f;
        this->m_rain_drift = this->m_rain_smear = this->m_rain_rush = this->m_rain_jolt = 0.0f;
        this->m_fx_time = 0.0f;
        this->release_gfx_textures( );
    }

    bool postfx::ensure_textures( ID3D11Device* device, ID3D11Texture2D* back_buffer )
    {
        D3D11_TEXTURE2D_DESC bb_desc{};
        back_buffer->GetDesc( &bb_desc );
        if ( this->m_copy_tex &&
             bb_desc.Width == this->m_width &&
             bb_desc.Height == this->m_height &&
             bb_desc.Format == this->m_format )
        {
            return true;
        }

        this->release_textures( );

        D3D11_TEXTURE2D_DESC td{};
        td.Width = bb_desc.Width;
        td.Height = bb_desc.Height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = bb_desc.Format;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_copy_tex ) ) ) return false;
        if ( FAILED( device->CreateShaderResourceView( this->m_copy_tex, nullptr, &this->m_copy_srv ) ) ) { this->release_textures( ); return false; }
        if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_hist_tex ) ) ) { this->release_textures( ); return false; }
        if ( FAILED( device->CreateShaderResourceView( this->m_hist_tex, nullptr, &this->m_hist_srv ) ) ) { this->release_textures( ); return false; }

        this->m_width = bb_desc.Width;
        this->m_height = bb_desc.Height;
        this->m_format = bb_desc.Format;
        this->m_hist_valid = false;
        return true;
    }

    bool postfx::ensure_rays_texture( ID3D11Device* device )
    {
        if (m_rays_source_rtv && m_rays_source_srv) return true;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = m_width;
        td.Height = m_height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = m_format;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D* texture{};
        ID3D11ShaderResourceView* srv{};
        ID3D11RenderTargetView* rtv{};
        const bool ok = SUCCEEDED(device->CreateTexture2D(&td, nullptr, &texture))
            && SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &srv))
            && SUCCEEDED(device->CreateRenderTargetView(texture, nullptr, &rtv));
        if (!ok) {
            if (rtv) rtv->Release();
            if (srv) srv->Release();
            if (texture) texture->Release();
            return false;
        }
        m_rays_source_tex = texture; m_rays_source_srv = srv; m_rays_source_rtv = rtv;
        return true;
    }

    void postfx::release_world_mask( )
    {
        for ( int i = 0; i < 2; ++i )
        {
            if ( this->m_mask_rtv[ i ] ) { this->m_mask_rtv[ i ]->Release( ); this->m_mask_rtv[ i ] = nullptr; }
            if ( this->m_mask_srv[ i ] ) { this->m_mask_srv[ i ]->Release( ); this->m_mask_srv[ i ] = nullptr; }
            if ( this->m_mask_tex[ i ] ) { this->m_mask_tex[ i ]->Release( ); this->m_mask_tex[ i ] = nullptr; }
        }
        this->m_mask_cur = 0;
    }

    bool postfx::ensure_world_mask( ID3D11Device* device )
    {
        if ( this->m_mask_rtv[ 0 ] && this->m_mask_rtv[ 1 ] ) return true;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = this->m_width;
        td.Height = this->m_height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if ( !td.Width || !td.Height ) return false;
        for ( int i = 0; i < 2; ++i )
        {
            if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_mask_tex[ i ] ) )
                 || FAILED( device->CreateShaderResourceView( this->m_mask_tex[ i ], nullptr, &this->m_mask_srv[ i ] ) )
                 || FAILED( device->CreateRenderTargetView( this->m_mask_tex[ i ], nullptr, &this->m_mask_rtv[ i ] ) ) )
            {
                this->release_world_mask( );
                return false;
            }
        }
        // A "do frame anterior" comeca toda mundo (o history ainda nao vale mesmo).
        const FLOAT one[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
        ID3D11DeviceContext* context{};
        device->GetImmediateContext( &context );
        if ( context )
        {
            for ( int i = 0; i < 2; ++i ) context->ClearRenderTargetView( this->m_mask_rtv[ i ], one );
            context->Release( );
        }
        return true;
    }

    ID3D11ShaderResourceView* postfx::build_world_mask( ID3D11Device* device, ID3D11DeviceContext* context,
                                                        ID3D11Texture2D* back_buffer )
    {
        if ( !this->ensure_world_mask( device ) ) return nullptr;
        // Ping-pong: a outra fica como "mundo do frame do history" do motion.
        this->m_mask_cur ^= 1;
        ID3D11RenderTargetView* target = this->m_mask_rtv[ this->m_mask_cur ];
        // Sem profundidade (1o frame, sem camera, menu principal): tudo mundo,
        // igual ao comportamento antigo.
        if ( this->m_present_valid && postfx_depth::prepare( device, context, back_buffer )
             && postfx_depth::bind( context ) )
        {
            this->fullscreen_pass( context, target, this->m_ps_world_mask, this->m_present_srv, nullptr );
            postfx_depth::unbind( context );
        }
        else
        {
            const FLOAT one[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
            context->ClearRenderTargetView( target, one );
        }
        // Solta o RTV: com ele ligado o runtime anula o SRV da mesma textura.
        context->OMSetRenderTargets( 0, nullptr, nullptr );
        return this->m_mask_srv[ this->m_mask_cur ];
    }

    void postfx::on_frame_stage( )
    {
        auto idle = [ this ]( )
        {
            this->m_react_rush.store( 0.0f, std::memory_order_relaxed );
            this->m_react_swing.store( 0.0f, std::memory_order_relaxed );
            this->m_react_has_last = false;
            this->m_react_was_ground = true;
            this->m_react_fall_peak = 0.0f;
        };
        const auto& weather = settings::g_world.m_weather;
        if ( !weather.rain_droplets.value || !( weather.rain_droplets_react.value > 0.0f )
             || misc::performance::postfx_disabled( ) || !systems::g_view.has_camera( ) )
        {
            idle( );
            return;
        }
        const auto local = systems::g_local.get( );
        const auto pawn = local.view_pawn( );
        if ( !pawn )
        {
            idle( );
            return;
        }
        const auto velocity = memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
        const auto flags = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
        const auto angles = systems::g_view.angles( );
        if ( !velocity || !flags || !std::isfinite( velocity->z ) || !std::isfinite( angles.x ) || !std::isfinite( angles.y ) )
        {
            idle( );
            return;
        }

        const auto now = std::chrono::steady_clock::now( );
        const float dt = std::chrono::duration<float>( now - this->m_react_last ).count( );
        const bool had_last = this->m_react_has_last;
        const float last_yaw = this->m_react_yaw;
        const float last_pitch = this->m_react_pitch;
        this->m_react_last = now;
        this->m_react_yaw = angles.y;
        this->m_react_pitch = angles.x;
        this->m_react_has_last = true;
        // Primeiro frame / travada: sem taxa confiavel.
        if ( !had_last || dt < 0.001f || dt > 0.25f ) return;

        // Camera em graus/s. Yaw cresce virando pra esquerda -> a cena e as gotas
        // (inercia) vao pra direita. Pitch cresce olhando pra baixo.
        const float yaw_rate = std::remainder( angles.y - last_yaw, 360.0f ) / dt;
        const float pitch_rate = std::remainder( angles.x - last_pitch, 360.0f ) / dt;
        // Atrito estatico: mira normal nao mexe nada, so flick.
        auto past = []( float rate, float stick, float full )
        {
            const float over = std::max( std::fabs( rate ) - stick, 0.0f ) / full;
            return std::copysign( std::min( over, 1.5f ), rate );
        };
        const float swing = past( yaw_rate, 140.0f, 450.0f );
        const float tilt = past( pitch_rate, 100.0f, 350.0f );   // > 0 = olhou pra baixo

        // Corpo: no ar escorre mais rapido (mais ainda caindo); pouso = tranco.
        const bool on_ground = ( *flags & cstypes::entity_flags::on_ground ) != 0;
        float rush = 0.0f;
        if ( !on_ground )
        {
            rush += 0.9f + std::min( std::fabs( velocity->z ) / 320.0f, 1.6f );
            this->m_react_fall_peak = std::max( this->m_react_fall_peak, -velocity->z );
        }
        else if ( !this->m_react_was_ground )
        {
            const float impact = std::clamp( this->m_react_fall_peak / 550.0f, 0.25f, 1.0f );
            if ( impact > this->m_react_jolt.load( std::memory_order_relaxed ) )
                this->m_react_jolt.store( impact, std::memory_order_relaxed );
            this->m_react_fall_peak = 0.0f;
        }
        this->m_react_was_ground = on_ground;
        // olhar pra cima rapido = lente sobe e a agua escorre; pra baixo segura
        rush += -tilt * ( tilt < 0.0f ? 1.4f : 0.7f );
        rush += std::fabs( swing ) * 0.6f;

        this->m_react_rush.store( std::clamp( rush, -0.9f, 4.0f ), std::memory_order_relaxed );
        this->m_react_swing.store( swing, std::memory_order_relaxed );
    }

    bool postfx::set_cb( ID3D11DeviceContext* context, float amount, float k )
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if ( SUCCEEDED( context->Map( this->m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
        {
            auto* cb = static_cast< post_cb* >( mapped.pData );
            cb->amount = amount;
            cb->k = k;
            cb->texel_x = this->m_width ? 1.0f / static_cast< float >( this->m_width ) : 0.0f;
            cb->texel_y = this->m_height ? 1.0f / static_cast< float >( this->m_height ) : 0.0f;
            context->Unmap( this->m_cb, 0 );
            return true;
        }
        return false;
    }

    bool postfx::set_rain_cb( ID3D11DeviceContext* context )
    {
        const auto& rain = settings::g_world.m_weather;
        const float intensity = rain_parameter( rain.rain_droplets_intensity.value, 0.0f, 0.0f, 2.0f );
        if ( intensity <= 0.0f ) return false;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if ( FAILED( context->Map( this->m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) return false;
        *static_cast< rain_cb* >( mapped.pData ) = {
            static_cast< float >( this->m_width ), static_cast< float >( this->m_height ),
            this->m_rain_time, intensity,
            rain_parameter( rain.rain_droplets_density.value, 1.0f, 0.25f, 3.0f ),
            this->m_rain_flow,
            rain_parameter( rain.rain_droplets_size.value, 1.0f, 0.25f, 2.0f ),
            rain_parameter( rain.rain_droplets_fog.value, 0.35f, 0.0f, 1.0f ),
            this->m_rain_drift,
            std::clamp( this->m_rain_smear, -1.5f, 1.5f ),
            std::clamp( this->m_rain_rush * 0.5f, 0.0f, 1.0f ),
            std::clamp( this->m_rain_jolt, 0.0f, 1.0f )
        };
        context->Unmap( this->m_cb, 0 );
        return true;
    }

    bool postfx::set_rays_cb( ID3D11DeviceContext* context )
    {
        const auto& cfg = settings::g_world.m_scene;
        const float intensity = rain_parameter(cfg.god_rays_intensity.value, 0, 0, 3);
        const float length = rain_parameter(cfg.god_rays_length.value, 0, 0, 1);
        if (intensity <= 0 || length <= 0) return false;
        const auto color = cfg.god_rays_color.value.to_float();
        const std::array<float, 8> values{ intensity, length,
            rain_parameter(cfg.god_rays_decay.value, .96f, .85f, 1),
            rain_parameter(cfg.god_rays_threshold.value, .65f, 0, 1),
            color[0], color[1], color[2], cfg.god_rays_include_hud.value ? 1.0f : 0.0f };
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(this->m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, values.data(), sizeof(values));
        context->Unmap(this->m_cb, 0);
        return true;
    }

    bool postfx::write_cb( ID3D11DeviceContext* context, const void* data, std::size_t bytes )
    {
        if ( bytes > k_cb_bytes ) return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if ( FAILED( context->Map( this->m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) return false;
        std::memcpy( mapped.pData, data, bytes );
        context->Unmap( this->m_cb, 0 );
        return true;
    }

    // ── looks ──────────────────────────────────────────────────────────────
    // Todos seguem o mesmo esquema do chroma: copia o backbuffer pro m_copy_tex
    // (a fonte nunca e' o proprio rtv) e desenha o pass de volta no rtv.

    void postfx::apply_nvg( ID3D11Device* device, ID3D11DeviceContext* context,
                            ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const auto& cfg = settings::g_world.m_scene;
        const auto tint = cfg.nvg_color.value.to_float( );
        const nvg_cb cb{
            tint[ 0 ], tint[ 1 ], tint[ 2 ], rain_parameter( cfg.nvg_vignette.value, 0.7f, 0.0f, 1.0f ),
            rain_parameter( cfg.nvg_grain.value, 0.35f, 0.0f, 1.0f ),
            rain_parameter( cfg.nvg_glow.value, 0.6f, 0.0f, 2.0f ),
            rain_parameter( cfg.nvg_gain.value, 1.4f, 0.25f, 4.0f ), this->m_fx_time,
            1.0f / static_cast< float >( this->m_width ), 1.0f / static_cast< float >( this->m_height ), 0.0f, 0.0f
        };
        context->CopyResource( this->m_copy_tex, back_buffer );

        // "include HUD" igual ao god rays: sem ele, o glow nasce da cena
        // reconstruida sem HUD (mesmo shader/textura do rays_source).
        ID3D11ShaderResourceView* glow_source = this->m_copy_srv;
        if ( !cfg.nvg_include_hud.value && this->ensure_rays_texture( device ) )
        {
            const std::array<float, 8> source_cb{}; // [7] = include_hud = 0
            if ( this->write_cb( context, source_cb.data( ), sizeof( source_cb ) ) )
            {
                this->fullscreen_pass( context, this->m_rays_source_rtv, this->m_ps_rays_source,
                                       this->m_copy_srv, nullptr );
                glow_source = this->m_rays_source_srv;
            }
        }
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_nvg, this->m_copy_srv, glow_source );
    }

    void postfx::apply_thermal( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const auto& cfg = settings::g_world.m_scene;
        const thermal_cb cb{
            static_cast< float >( std::clamp( cfg.thermal_palette.value, 0, 2 ) ),
            rain_parameter( cfg.thermal_blur.value, 0.6f, 0.0f, 3.0f ),
            rain_parameter( cfg.thermal_grain.value, 0.15f, 0.0f, 1.0f ), this->m_fx_time,
            1.0f / static_cast< float >( this->m_width ), 1.0f / static_cast< float >( this->m_height ), 0.0f, 0.0f
        };
        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_thermal, this->m_copy_srv, nullptr );
    }

    void postfx::apply_grade( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const auto& cfg = settings::g_world.m_scene;
        grade_cb cb{};
        if ( cfg.color_grading.value )
        {
            const int preset = std::clamp( cfg.color_grading_preset.value, 0, k_grade_custom );
            const grade_preset p = preset < k_grade_custom ? k_grade_presets[ preset ] : grade_preset{
                rain_parameter( cfg.grade_exposure.value, 0.0f, -2.0f, 2.0f ),
                rain_parameter( cfg.grade_contrast.value, 1.0f, 0.5f, 2.0f ),
                rain_parameter( cfg.grade_saturation.value, 1.0f, 0.0f, 2.0f ),
                rain_parameter( cfg.grade_temperature.value, 0.0f, -1.0f, 1.0f ),
                rain_parameter( cfg.grade_tint.value, 0.0f, -1.0f, 1.0f ),
                rain_parameter( cfg.grade_shadows.value, 0.0f, -1.0f, 1.0f ),
                rain_parameter( cfg.grade_highlights.value, 0.0f, -1.0f, 1.0f ),
                rain_parameter( cfg.grade_split.value, 0.0f, 0.0f, 1.0f ),
                rain_parameter( cfg.grade_glow.value, 0.0f, 0.0f, 1.0f ), 0.0f };
            cb.exposure = p.exposure; cb.contrast = p.contrast; cb.saturation = p.saturation;
            cb.temperature = p.temperature; cb.tint = p.tint; cb.shadows = p.shadows;
            cb.highlights = p.highlights; cb.split = p.split; cb.glow = p.glow;
            cb.preset_grain = p.grain; cb.grade_on = 1.0f;
        }
        if ( cfg.film_grain.value )
        {
            cb.grain_on = 1.0f;
            cb.grain_amount = rain_parameter( cfg.film_grain_intensity.value, 0.3f, 0.0f, 1.0f );
            cb.grain_size = rain_parameter( cfg.film_grain_size.value, 1.5f, 1.0f, 6.0f );
            cb.grain_time = cfg.film_grain_animated.value ? this->m_fx_time : 0.0f;
        }
        if ( cfg.vignette.value )
        {
            const auto col = cfg.vignette_color.value.to_float( );
            cb.vig_on = 1.0f;
            cb.vig_strength = rain_parameter( cfg.vignette_strength.value, 0.6f, 0.0f, 1.0f );
            cb.vig_radius = rain_parameter( cfg.vignette_radius.value, 0.55f, 0.0f, 1.0f );
            cb.vig_softness = rain_parameter( cfg.vignette_softness.value, 0.5f, 0.02f, 1.0f );
            cb.vig_r = col[ 0 ]; cb.vig_g = col[ 1 ]; cb.vig_b = col[ 2 ];
        }
        cb.time = this->m_fx_time;
        cb.texel_x = 1.0f / static_cast< float >( this->m_width );
        cb.texel_y = 1.0f / static_cast< float >( this->m_height );

        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_grade, this->m_copy_srv, nullptr );
    }

    void postfx::apply_psychedelic( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const auto& cfg = settings::g_world.m_scene;
        const psychedelic_cb cb{
            rain_parameter( cfg.psychedelic_chroma.value, 1.5f, 0.0f, 4.0f ),
            rain_parameter( cfg.psychedelic_chroma_speed.value, 1.0f, 0.0f, 5.0f ),
            cfg.psychedelic_swirl.value ? 1.0f : 0.0f,
            rain_parameter( cfg.psychedelic_hue_speed.value, 0.15f, 0.0f, 2.0f ),
            cfg.psychedelic_wave.value ? rain_parameter( cfg.psychedelic_wave_amp.value, 0.01f, 0.0f, 0.05f ) : 0.0f,
            rain_parameter( cfg.psychedelic_wave_freq.value, 10.0f, 1.0f, 40.0f ),
            cfg.psychedelic_kaleido.value ? static_cast< float >( std::clamp( cfg.psychedelic_kaleido_segments.value, 2, 16 ) ) : 0.0f,
            this->m_fx_time,
            1.0f / static_cast< float >( this->m_width ), 1.0f / static_cast< float >( this->m_height ), 0.0f, 0.0f
        };
        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_psychedelic, this->m_copy_srv, nullptr );
    }

    void postfx::apply_crt( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const auto& cfg = settings::g_world.m_scene;
        const crt_cb cb{
            static_cast< float >( std::clamp( cfg.crt_pixel_size.value, 1, 16 ) ),
            rain_parameter( cfg.crt_scanlines.value, 0.45f, 0.0f, 1.0f ),
            static_cast< float >( std::clamp( cfg.crt_scanline_count.value, 60, 1080 ) ),
            rain_parameter( cfg.crt_curvature.value, 0.12f, 0.0f, 0.5f ),
            cfg.crt_rgb_mask.value ? 1.0f : 0.0f,
            rain_parameter( cfg.crt_chroma.value, 0.4f, 0.0f, 2.0f ),
            rain_parameter( cfg.crt_vignette.value, 0.35f, 0.0f, 1.0f ),
            static_cast< float >( this->m_width ), static_cast< float >( this->m_height ),
            this->m_fx_time, 0.0f, 0.0f
        };
        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_crt, this->m_copy_srv, nullptr );
    }

    bool postfx::apply_kill( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer,
                             const kill_wave::snapshot& wave )
    {
        if ( !wave.active || !systems::g_view.has_camera( ) || !this->m_width || !this->m_height ) return false;
        const auto& cfg = settings::g_world.m_scene;

        // Projecao com a matriz do frame (mesma conta do view::project_full),
        // mas direto em uv do backbuffer — independe do tamanho do viewport do xdraw.
        const auto m = systems::g_view.matrix( );
        struct uv_point { float x, y, w; };
        const auto to_uv = [ &m ]( const math::vector3& p, uv_point& out ) -> bool
            {
                const float w = m[ 3 ][ 0 ] * p.x + m[ 3 ][ 1 ] * p.y + m[ 3 ][ 2 ] * p.z + m[ 3 ][ 3 ];
                if ( !( w > 0.01f ) ) return false;
                const float x = ( m[ 0 ][ 0 ] * p.x + m[ 0 ][ 1 ] * p.y + m[ 0 ][ 2 ] * p.z + m[ 0 ][ 3 ] ) / w;
                const float y = ( m[ 1 ][ 0 ] * p.x + m[ 1 ][ 1 ] * p.y + m[ 1 ][ 2 ] * p.z + m[ 1 ][ 3 ] ) / w;
                out = { 0.5f * ( 1.0f + x ), 0.5f * ( 1.0f - y ), w };
                return std::isfinite( out.x ) && std::isfinite( out.y );
            };
        // Raio no mundo -> altura em uv: a linha 1 da matriz e' a escala do eixo
        // vertical da tela; dividir por w da a perspectiva.
        const float y_scale = std::sqrt( m[ 1 ][ 0 ] * m[ 1 ][ 0 ] + m[ 1 ][ 1 ] * m[ 1 ][ 1 ] + m[ 1 ][ 2 ] * m[ 1 ][ 2 ] );

        kill_cb cb{};
        const float t = std::clamp( wave.progress, 0.0f, 1.0f );
        cb.progress = t;
        cb.wave_strength = rain_parameter( cfg.kill_shockwave_strength.value, 1.0f, 0.0f, 3.0f );
        cb.wave_radius = 1.25f;
        cb.aspect = static_cast< float >( this->m_width ) / static_cast< float >( this->m_height );

        uv_point center{};
        if ( wave.center_valid && to_uv( wave.center, center ) )
        {
            cb.center_x = center.x;
            cb.center_y = center.y;
            cb.wave_on = cb.wave_strength > 0.0f ? 1.0f : 0.0f;
        }

        // Envelope: entra rapido (8%), segura, solta nos ultimos 35%.
        if ( cfg.kill_shockwave_desaturate.value )
            cb.desat = rain_parameter( cfg.kill_shockwave_desaturate_amount.value, 1.0f, 0.0f, 1.0f )
                     * smooth01( 0.0f, 0.08f, t ) * ( 1.0f - smooth01( 0.65f, 1.0f, t ) );

        if ( cfg.kill_shockwave_keep_enemy.value )
        {
            int count{};
            for ( int i = 0; i < wave.segment_count && i < kill_wave::k_segments; ++i )
            {
                const auto& seg = wave.segments[ i ];
                uv_point a{}, b{};
                if ( !to_uv( seg.a, a ) || !to_uv( seg.b, b ) ) continue;
                cb.segs[ count ][ 0 ] = a.x; cb.segs[ count ][ 1 ] = a.y;
                cb.segs[ count ][ 2 ] = b.x; cb.segs[ count ][ 3 ] = b.y;
                cb.radii[ count ] = 0.5f * seg.radius * y_scale / ( 0.5f * ( a.w + b.w ) );
                ++count;
            }
            cb.segment_count = static_cast< float >( count );
            cb.keep_enemy = count ? 1.0f : 0.0f;
        }

        const auto tint = cfg.kill_shockwave_color.value.to_float( );
        cb.tint[ 0 ] = tint[ 0 ]; cb.tint[ 1 ] = tint[ 1 ]; cb.tint[ 2 ] = tint[ 2 ];
        cb.tint[ 3 ] = tint[ 3 ];

        if ( cb.wave_on <= 0.0f && cb.desat <= 0.001f ) return false;

        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( !this->write_cb( context, &cb, sizeof( cb ) ) ) return false;
        this->fullscreen_pass( context, rtv, this->m_ps_kill, this->m_copy_srv, nullptr );
        return true;
    }

    void postfx::apply_screen( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer,
                               const screen_fx::entry& fx )
    {
        if ( !this->m_width || !this->m_height ) return;
        screen_cb cb{};
        cb.style = static_cast< float >( fx.p.style );
        cb.progress = std::clamp( fx.progress, 0.0f, 1.0f );
        cb.strength = fx.p.strength;
        cb.aspect = static_cast< float >( this->m_width ) / static_cast< float >( this->m_height );
        cb.elapsed = fx.elapsed;
        cb.seed = fx.seed;
        cb.rainbow = fx.p.rainbow ? 1.0f : 0.0f;
        cb.duration = fx.p.duration;
        for ( int i = 0; i < 4; ++i ) cb.color[ i ] = fx.p.color[ i ];
        cb.texel_x = 1.0f / static_cast< float >( this->m_width );
        cb.texel_y = 1.0f / static_cast< float >( this->m_height );

        context->CopyResource( this->m_copy_tex, back_buffer );
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_screen, this->m_copy_srv, nullptr );
    }

    void postfx::fullscreen_pass( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv,
                                  ID3D11PixelShader* ps,
                                  ID3D11ShaderResourceView* srv_current,
                                  ID3D11ShaderResourceView* srv_history, UINT width, UINT height )
    {
        D3D11_VIEWPORT vp{};
        vp.Width = static_cast< float >( width ? width : this->m_width );
        vp.Height = static_cast< float >( height ? height : this->m_height );
        vp.MaxDepth = 1.0f;

        ID3D11ShaderResourceView* srvs[ 2 ] = { srv_current, srv_history };
        context->OMSetRenderTargets( 1, &rtv, nullptr );
        context->RSSetViewports( 1, &vp );
        context->RSSetState( this->m_rasterizer );
        context->GSSetShader( nullptr, nullptr, 0 );
        context->HSSetShader( nullptr, nullptr, 0 );
        context->DSSetShader( nullptr, nullptr, 0 );
        context->VSSetShader( this->m_vs, nullptr, 0 );
        context->PSSetShader( ps, nullptr, 0 );
        context->PSSetShaderResources( 0, 2, srvs );
        context->PSSetSamplers( 0, 1, &this->m_sampler );
        context->PSSetConstantBuffers( 0, 1, &this->m_cb );
        const FLOAT blend_factor[ 4 ]{};
        context->OMSetBlendState( this->m_blend_opaque, blend_factor, 0xffffffff );
        context->IASetInputLayout( nullptr );
        context->IASetVertexBuffers( 0, 0, nullptr, nullptr, nullptr );
        context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
        context->Draw( 3, 0 );

        ID3D11ShaderResourceView* nulls[ 2 ]{};
        context->PSSetShaderResources( 0, 2, nulls );
    }

    void postfx::apply( IDXGISwapChain* swap_chain, ID3D11Device* device,
                        ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv )
    {
        // performance mode: pula a cadeia inteira (cada passe = copia full-res
        // do backbuffer + draw fullscreen). Mesmo reset do "nada ligado".
        if ( misc::performance::postfx_disabled( ) )
        {
            this->m_hist_valid = false;
            this->m_last_frame = {};
            return;
        }
        const bool want_motion = settings::g_world.m_scene.motion_blur.value;
        const bool want_chroma = settings::g_world.m_scene.chromatic_aberration.value;
        const bool want_rain = settings::g_world.m_weather.rain_droplets.value;
        const bool want_rays = settings::g_world.m_scene.god_rays.value;
        const auto& look = settings::g_world.m_scene;
        const bool want_nvg = look.nvg.value;
        const bool want_thermal = look.thermal.value;
        const bool want_grade = look.color_grading.value || look.film_grain.value
                             || look.vignette.value;
        const bool want_psychedelic = look.psychedelic.value;
        const bool want_crt = look.crt.value;
        const bool want_gfx = look.graphics.value;
        const bool want_looks = want_nvg || want_thermal || want_grade || want_psychedelic || want_crt
                             || want_gfx;
        // Copia pequena (~600 B) tirada uma vez por frame; o lock e' so o do kill_wave.
        const auto kill = look.kill_shockwave.value ? g_kill_wave.get( ) : kill_wave::snapshot{};
        const bool want_kill = kill.active;
        // Hit effect / movement events: so existe enquanto algum slot anima.
        const auto screen = g_screen_fx.get( );
        const bool want_screen = screen.count > 0;
        if ( !want_rain )
        {
            this->m_rain_time = this->m_rain_flow = 0.0f;
            this->m_rain_drift = this->m_rain_smear = this->m_rain_rush = this->m_rain_jolt = 0.0f;
        }
        if ( !want_looks ) this->m_fx_time = 0.0f;
        // Motion blur / aberracao so no mundo: a mascara usa a profundidade
        // (viewmodel) e a copia pre-HUD, entao mantem a captura ligada.
        if ( want_motion || want_chroma ) postfx_depth::request( );
        // Passes com profundidade (snow cover / puddles / debug / request( ) de outro pass).
        const bool want_depth = postfx_depth::wanted( );
        const bool want_sky = sky_shader::wants_present_pass( );
        if ( !want_motion && !want_chroma && !want_rain && !want_rays && !want_looks && !want_kill && !want_screen && !want_depth && !want_sky )
        {
            this->m_hist_valid = false;
            this->m_last_frame = {};
            return;
        }
        if ( !swap_chain || !device || !context || !rtv ) return;
        if ( !this->ensure_shaders( device ) ) return;

        ID3D11Texture2D* back_buffer{};
        if ( FAILED( swap_chain->GetBuffer( 0, __uuidof( ID3D11Texture2D ),
                                            reinterpret_cast< void** >( &back_buffer ) ) ) || !back_buffer )
        {
            return;
        }
        if ( !this->ensure_textures( device, back_buffer ) )
        {
            back_buffer->Release( );
            return;
        }

        state_backup backup{};
        save_state( context, backup );

        const auto now = std::chrono::steady_clock::now( );
        const float elapsed = std::chrono::duration<float>( now - this->m_last_frame ).count( );
        this->m_last_frame = now;
        // Pause animation during stalls; never feed process uptime into the shader.
        if ( want_rain && elapsed > 0.0f && elapsed < 0.25f )
        {
            this->m_rain_time += elapsed;
            const auto& weather = settings::g_world.m_weather;
            const float react = rain_parameter( weather.rain_droplets_react.value, 1.0f, 0.0f, 2.0f );
            // Reacao: alvos do FSN, suavizados aqui (sobe rapido, assenta devagar).
            auto approach = [ elapsed ]( float& value, float target, float up, float down )
            {
                const float rate = std::fabs( target ) > std::fabs( value ) ? up : down;
                value += ( target - value ) * ( 1.0f - std::exp( -elapsed * rate ) );
            };
            approach( this->m_rain_rush, this->m_react_rush.load( std::memory_order_relaxed ) * react, 7.0f, 2.2f );
            approach( this->m_rain_smear, this->m_react_swing.load( std::memory_order_relaxed ) * react, 12.0f, 3.0f );
            const float impact = this->m_react_jolt.exchange( 0.0f, std::memory_order_relaxed ) * react;
            this->m_rain_jolt = std::max( this->m_rain_jolt, std::min( impact, 1.0f ) ) * std::exp( -elapsed * 3.2f );
            // Escorrimento integra a velocidade: mexer no slider muda o ritmo sem
            // teleportar as gotas (o shader nao multiplica tempo * speed).
            // rush < 0 = olhando pra baixo rapido, a inercia segura as gotas.
            const float base = rain_parameter( weather.rain_droplets_speed.value, 0.35f, 0.0f, 2.0f );
            const float boost = this->m_rain_rush + 3.0f * this->m_rain_jolt;
            const float speed = base * std::max( 1.0f + boost, 0.08f ) + 0.18f * std::max( boost, 0.0f );
            this->m_rain_flow += elapsed * speed;
            // Gotas grandes arrastam de lado no flick. Zerar da um salto, mas so
            // depois de quilometros de flick (mantem precisao do float).
            this->m_rain_drift += elapsed * this->m_rain_smear * 0.3f;
            if ( std::fabs( this->m_rain_drift ) > 4000.0f ) this->m_rain_drift = 0.0f;
        }
        if ( want_looks && elapsed > 0.0f && elapsed < 0.25f )
        {
            this->m_fx_time += elapsed;
            // Mantem precisao do float nos sin()/hash do shader em sessao longa.
            if ( this->m_fx_time > 3600.0f ) this->m_fx_time -= 3600.0f;
        }
        // Primeiro da cadeia: a mascara de HUD compara com a cor crua do Present,
        // e o resto (motion, rays, looks) ja ve o mundo com neve/pocas.
        // Mascara de HUD do SSAO compara com a cor CRUA do Present; snow/puddles,
        // motion e nvg/thermal mexem no frame antes dele, entao guarda ela agora.
        this->m_present_valid = false;
        if ( ( ( want_gfx && this->gfx_wants_depth( ) ) || want_motion || want_chroma ) && this->ensure_present_copy( device ) )
        {
            context->CopyResource( this->m_present_tex, back_buffer );
            this->m_present_valid = true;
        }
        // Ceu antes de tudo: a mascara de HUD dele compara com a cor crua do Present.
        if ( want_sky ) sky_shader::apply_present_pass( device, context, rtv, back_buffer );
        if ( want_depth ) postfx_depth::apply_scene_passes( device, context, rtv, back_buffer );
        // Mascara "so mundo" (1 cena, 0 HUD/viewmodel) dos dois efeitos de lente.
        ID3D11ShaderResourceView* world_mask = ( want_motion || want_chroma )
            ? this->build_world_mask( device, context, back_buffer ) : nullptr;
        if ( want_motion && world_mask )
        {
            const float k = postfx_detail::history_weight(
                settings::g_world.m_scene.motion_blur_amount.value, elapsed );
            context->CopyResource( this->m_copy_tex, back_buffer );

            // Never reuse a frame from before a toggle, resize, pause or stall.
            // O history guarda HUD/mao como estavam; a mascara do frame dele
            // (a outra do ping-pong) tira esses pixels da mistura.
            if ( this->m_hist_valid && k > 0.001f && this->set_cb( context, 0.0f, k ) )
            {
                ID3D11ShaderResourceView* masks[ 2 ]{ world_mask, this->m_mask_srv[ this->m_mask_cur ^ 1 ] };
                context->PSSetShaderResources( 2, 2, masks );
                this->fullscreen_pass( context, rtv, this->m_ps_motion,
                                       this->m_copy_srv, this->m_hist_srv );
                ID3D11ShaderResourceView* nulls[ 2 ]{};
                context->PSSetShaderResources( 2, 2, nulls );
            }
            context->CopyResource( this->m_hist_tex, back_buffer );
            this->m_hist_valid = true;
        }
        else
        {
            // Chroma or rain may remain enabled while motion is switched off.
            this->m_hist_valid = false;
        }

        // Ordem dos looks: nvg/thermal logo depois do motion (fora do history,
        // e ANTES do god rays/glow, que entao brilham na cor do look); grade
        // (grade/grain/vinheta) e psychedelic depois dos efeitos de
        // lente; crt por ultimo (pixeliza tudo, inclusive HUD e grao).
        // A HUD ja esta no backbuffer no Present, entao estes passes a cobrem
        // inteira — so o glow do nvg tem "include HUD" (fonte reconstruida).
        if ( want_nvg ) this->apply_nvg( device, context, rtv, back_buffer );
        if ( want_thermal ) this->apply_thermal( context, rtv, back_buffer );
        // Graphics enhancer: melhora a CENA, entao entra antes das lentes
        // (rays/chroma/rain) — CAS/clarity em franja de chroma ou gota de chuva
        // so amplificam artefato. Fora do history do motion.
        if ( want_gfx ) this->apply_gfx( device, context, rtv, back_buffer );

        // Light shafts are excluded from temporal history, avoiding accumulated glow.
        const bool protect_hud = !settings::g_world.m_scene.god_rays_include_hud.value;
        if ( want_rays && this->set_rays_cb( context )
            && (!protect_hud || this->ensure_rays_texture(device)) )
        {
            context->CopyResource( this->m_copy_tex, back_buffer );
            if (protect_hud)
                this->fullscreen_pass( context, this->m_rays_source_rtv, this->m_ps_rays_source,
                    this->m_copy_srv, nullptr );
            this->fullscreen_pass( context, rtv, this->m_ps_rays, this->m_copy_srv,
                protect_hud ? this->m_rays_source_srv : this->m_copy_srv );
        }

        if ( want_chroma )
        {
            const float amt = rain_parameter(
                settings::g_world.m_scene.chromatic_aberration_amount.value, 0.0f, 0.0f, 4.0f );
            const float focus = rain_parameter(
                settings::g_world.m_scene.chromatic_aberration_falloff.value, 0.65f, 0.0f, 1.0f );

            context->CopyResource( this->m_copy_tex, back_buffer );
            if ( world_mask && std::isfinite( amt ) && amt > 0.0f && this->set_cb( context, amt, focus ) )
                this->fullscreen_pass( context, rtv, this->m_ps_chroma,
                                       this->m_copy_srv, world_mask );
        }

        // Lens refraction is never copied into motion history. Reuse the scene
        // copy after chroma, with the source unbound before each fullscreen pass.
        if ( want_rain && this->set_rain_cb( context ) )
        {
            context->CopyResource( this->m_copy_tex, back_buffer );
            this->fullscreen_pass( context, rtv, this->m_ps_rain, this->m_copy_srv, nullptr );
        }

        // Kill shockwave depois das lentes e antes do grade/crt: o look do
        // usuario continua por cima do mundo cinza.
        if ( want_kill ) (void) this->apply_kill( context, rtv, back_buffer, kill );

        if ( want_grade ) this->apply_grade( context, rtv, back_buffer );
        if ( want_psychedelic ) this->apply_psychedelic( context, rtv, back_buffer );
        if ( want_crt ) this->apply_crt( context, rtv, back_buffer );

        // Efeitos de borda por ultimo: ficam na cor escolhida, sem grade/crt por cima.
        for ( int i = 0; i < screen.count; ++i )
            this->apply_screen( context, rtv, back_buffer, screen.entries[ i ] );

        restore_state( context, backup );
        back_buffer->Release( );
    }

    // ── graphics enhancer ("modo grafico" = qualidade de imagem) ─────────────
    // So ssao, sharpen (CAS), clarity, bloom e vibrance; cor/contraste/vinheta
    // ficam no color grading / vignette (postfx_ps_grade).
    // Custo estimado em 1080p (GPU media, ~GTX 1660):
    //   copia do backbuffer ~0.05 ms; cadeia meia-res (down 4 taps + blur H/V
    //   5 taps, 960x540 RGBA16F) ~0.05 ms, so com bloom ou clarity > 0; combine
    //   full-res (1 + 4 CAS + 1 half [+ AO + present + 1 depth]) ~0.10 ms.
    //   SSAO: AO meia-res (centro + 4 taps de normal + 10 amostras) ~0.15-0.25
    //   ms + blur bilateral H/V (9 AO + 9 depth) ~0.08 ms + captura/resolve do
    //   postfx_depth ~0.1 ms + copia crua do Present (mascara de HUD) ~0.05 ms,
    //   tudo so com ssao > 0 => ~0.4-0.5 ms.
    // VRAM: 2 x 960x540 x 8 B (~8 MB) + AO 2 x 960x540 x 2 B (~2 MB) + present
    // (1 backbuffer), tudo alocado so na primeira vez que precisa.

    namespace {

        // Espelha o GfxCB do postfx_ps_gfx.hlsl.
        struct gfx_cb
        {
            float sharpen, clarity, vibrance, bloom;
            // ssao = intensidade (0 = sem AO neste frame: desligado ou sem
            // profundidade); hud_on = t3 tem a cor crua do Present.
            float strength, blur_ready, ssao, hud_on;
            float texel_x, texel_y, pad0, pad1;
        };
        static_assert( sizeof( gfx_cb ) == 48 && sizeof( gfx_cb ) <= 512 );

        struct gfx_down_cb { float texel_x, texel_y, threshold, knee; };
        struct gfx_blur_cb { float dir_x, dir_y, pad0, pad1; };
        struct gfx_ao_cb { float radius, far_fade, pad0, pad1; };

        // graphics_mode: 0 hd, 1 cinematic, 2 vivid, 3 custom (sliders gfx_*).
        struct gfx_preset
        {
            float sharpen, clarity, vibrance, bloom, ssao, ssao_radius;
        };
        constexpr gfx_preset k_gfx_presets[] = {
            //  sharp  clar   vibr   bloom  ssao   radius
            { 0.50f, 0.20f, 0.15f, 0.00f, 0.40f, 40.0f }, // hd: nitido, AO leve
            { 0.20f, 0.10f, 0.10f, 0.30f, 0.85f, 56.0f }, // cinematic: mais AO + bloom, sharpen suave
            { 0.35f, 0.50f, 0.60f, 0.10f, 0.40f, 40.0f }, // vivid: clarity + vibrance
        };
        constexpr int k_gfx_custom = static_cast< int >( std::size( k_gfx_presets ) );
        // AO some a partir daqui (unidades): longe so vira ruido de 1 px.
        constexpr float k_ssao_far_fade{ 6000.0f };

        // Valores efetivos do modo atual (custom = sliders saneados).
        gfx_preset resolve_gfx_preset( )
        {
            const auto& cfg = settings::g_world.m_scene;
            const int mode = std::clamp( cfg.graphics_mode.value, 0, k_gfx_custom );
            if ( mode < k_gfx_custom ) return k_gfx_presets[ mode ];
            return gfx_preset{
                rain_parameter( cfg.gfx_sharpen.value, 0.4f, 0.0f, 1.0f ),
                rain_parameter( cfg.gfx_clarity.value, 0.25f, 0.0f, 1.0f ),
                rain_parameter( cfg.gfx_vibrance.value, 0.3f, 0.0f, 1.0f ),
                rain_parameter( cfg.gfx_bloom.value, 0.15f, 0.0f, 1.0f ),
                rain_parameter( cfg.gfx_ssao.value, 0.6f, 0.0f, 1.5f ),
                rain_parameter( cfg.gfx_ssao_radius.value, 48.0f, 8.0f, 128.0f ) };
        }

        float gfx_strength( ) { return rain_parameter( settings::g_world.m_scene.graphics_strength.value, 1.0f, 0.0f, 1.0f ); }

    } // namespace

    bool postfx::gfx_wants_depth( ) const
    {
        return settings::g_world.m_scene.graphics.value && gfx_strength( ) > 0.0f && resolve_gfx_preset( ).ssao > 0.0f;
    }

    bool postfx::ensure_gfx_shaders( ID3D11Device* device )
    {
        if ( this->m_ps_gfx_down && this->m_ps_gfx_blur && this->m_ps_gfx
             && this->m_ps_gfx_ao && this->m_ps_gfx_ao_blur ) return true;
        if ( this->m_gfx_shaders_tried ) return false;
        this->m_gfx_shaders_tried = true;
        // Parcial em falha fica pro release_gfx (shutdown) soltar.
        return SUCCEEDED( device->CreatePixelShader( g_postfx_ps_gfx_down_bytecode,
                   sizeof( g_postfx_ps_gfx_down_bytecode ), nullptr, &this->m_ps_gfx_down ) )
            && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_gfx_blur_bytecode,
                   sizeof( g_postfx_ps_gfx_blur_bytecode ), nullptr, &this->m_ps_gfx_blur ) )
            && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_gfx_bytecode,
                   sizeof( g_postfx_ps_gfx_bytecode ), nullptr, &this->m_ps_gfx ) )
            && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_gfx_ao_bytecode,
                   sizeof( g_postfx_ps_gfx_ao_bytecode ), nullptr, &this->m_ps_gfx_ao ) )
            && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_gfx_ao_blur_bytecode,
                   sizeof( g_postfx_ps_gfx_ao_blur_bytecode ), nullptr, &this->m_ps_gfx_ao_blur ) );
    }

    bool postfx::ensure_gfx_textures( ID3D11Device* device )
    {
        const std::uint32_t hw = std::max< std::uint32_t >( 1u, ( this->m_width + 1u ) / 2u );
        const std::uint32_t hh = std::max< std::uint32_t >( 1u, ( this->m_height + 1u ) / 2u );
        if ( this->m_gfx_half_rtv[ 0 ] && this->m_gfx_half_rtv[ 1 ] && hw == this->m_gfx_half_w && hh == this->m_gfx_half_h )
            return true;
        // Tamanho mudou: solta tudo de meia-res (AO junto) e recria o bloom.
        this->release_gfx_textures( );

        D3D11_TEXTURE2D_DESC td{};
        td.Width = hw;
        td.Height = hh;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        for ( int i = 0; i < 2; ++i )
        {
            if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_gfx_half_tex[ i ] ) )
                 || FAILED( device->CreateShaderResourceView( this->m_gfx_half_tex[ i ], nullptr, &this->m_gfx_half_srv[ i ] ) )
                 || FAILED( device->CreateRenderTargetView( this->m_gfx_half_tex[ i ], nullptr, &this->m_gfx_half_rtv[ i ] ) ) )
            {
                this->release_gfx_textures( );
                return false;
            }
        }
        this->m_gfx_half_w = hw;
        this->m_gfx_half_h = hh;
        return true;
    }

    bool postfx::ensure_gfx_ao( ID3D11Device* device )
    {
        // Mesmo tamanho da meia-res do bloom (ensure_gfx_textures mantem w/h).
        if ( !this->ensure_gfx_textures( device ) ) return false;
        if ( this->m_gfx_ao_rtv[ 0 ] && this->m_gfx_ao_rtv[ 1 ] ) return true;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = this->m_gfx_half_w;
        td.Height = this->m_gfx_half_h;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        for ( int i = 0; i < 2; ++i )
        {
            if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_gfx_ao_tex[ i ] ) )
                 || FAILED( device->CreateShaderResourceView( this->m_gfx_ao_tex[ i ], nullptr, &this->m_gfx_ao_srv[ i ] ) )
                 || FAILED( device->CreateRenderTargetView( this->m_gfx_ao_tex[ i ], nullptr, &this->m_gfx_ao_rtv[ i ] ) ) )
            {
                this->release_gfx_textures( );
                return false;
            }
        }
        return true;
    }

    bool postfx::ensure_present_copy( ID3D11Device* device )
    {
        if ( this->m_present_tex && this->m_present_srv ) return true;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = this->m_width;
        td.Height = this->m_height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = this->m_format;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if ( !td.Width || !td.Height ) return false;
        if ( FAILED( device->CreateTexture2D( &td, nullptr, &this->m_present_tex ) )
             || FAILED( device->CreateShaderResourceView( this->m_present_tex, nullptr, &this->m_present_srv ) ) )
        {
            this->release_gfx_textures( );
            return false;
        }
        return true;
    }

    void postfx::release_gfx_textures( )
    {
        for ( int i = 0; i < 2; ++i )
        {
            if ( this->m_gfx_half_rtv[ i ] ) { this->m_gfx_half_rtv[ i ]->Release( ); this->m_gfx_half_rtv[ i ] = nullptr; }
            if ( this->m_gfx_half_srv[ i ] ) { this->m_gfx_half_srv[ i ]->Release( ); this->m_gfx_half_srv[ i ] = nullptr; }
            if ( this->m_gfx_half_tex[ i ] ) { this->m_gfx_half_tex[ i ]->Release( ); this->m_gfx_half_tex[ i ] = nullptr; }
            if ( this->m_gfx_ao_rtv[ i ] ) { this->m_gfx_ao_rtv[ i ]->Release( ); this->m_gfx_ao_rtv[ i ] = nullptr; }
            if ( this->m_gfx_ao_srv[ i ] ) { this->m_gfx_ao_srv[ i ]->Release( ); this->m_gfx_ao_srv[ i ] = nullptr; }
            if ( this->m_gfx_ao_tex[ i ] ) { this->m_gfx_ao_tex[ i ]->Release( ); this->m_gfx_ao_tex[ i ] = nullptr; }
        }
        if ( this->m_present_srv ) { this->m_present_srv->Release( ); this->m_present_srv = nullptr; }
        if ( this->m_present_tex ) { this->m_present_tex->Release( ); this->m_present_tex = nullptr; }
        this->m_present_valid = false;
        this->m_gfx_half_w = this->m_gfx_half_h = 0;
    }

    void postfx::release_gfx( )
    {
        this->release_gfx_textures( );
        if ( this->m_ps_gfx_down ) { this->m_ps_gfx_down->Release( ); this->m_ps_gfx_down = nullptr; }
        if ( this->m_ps_gfx_blur ) { this->m_ps_gfx_blur->Release( ); this->m_ps_gfx_blur = nullptr; }
        if ( this->m_ps_gfx ) { this->m_ps_gfx->Release( ); this->m_ps_gfx = nullptr; }
        if ( this->m_ps_gfx_ao ) { this->m_ps_gfx_ao->Release( ); this->m_ps_gfx_ao = nullptr; }
        if ( this->m_ps_gfx_ao_blur ) { this->m_ps_gfx_ao_blur->Release( ); this->m_ps_gfx_ao_blur = nullptr; }
        this->m_gfx_shaders_tried = false;
    }

    void postfx::apply_gfx( ID3D11Device* device, ID3D11DeviceContext* context,
                            ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        const float strength = gfx_strength( );
        if ( !settings::g_world.m_scene.graphics.value || strength <= 0.0f || !this->m_width || !this->m_height ) return;
        if ( !this->ensure_gfx_shaders( device ) ) return;
        const gfx_preset p = resolve_gfx_preset( );

        gfx_cb cb{};
        cb.sharpen = p.sharpen; cb.clarity = p.clarity; cb.vibrance = p.vibrance; cb.bloom = p.bloom;
        cb.strength = strength;
        cb.texel_x = 1.0f / static_cast< float >( this->m_width );
        cb.texel_y = 1.0f / static_cast< float >( this->m_height );

        context->CopyResource( this->m_copy_tex, back_buffer );

        // Cadeia meia-res so quando alguem le: bloom (rgb) ou clarity (a).
        ID3D11ShaderResourceView* blurred{};
        if ( ( p.bloom > 0.0f || p.clarity > 0.0f ) && this->ensure_gfx_textures( device ) )
        {
            const UINT hw = this->m_gfx_half_w, hh = this->m_gfx_half_h;
            const gfx_down_cb down{ cb.texel_x, cb.texel_y, 0.72f, 0.2f };
            // Raio ~ fixo em pixels de 1080p, independe da resolucao.
            const float spread = 1.5f * std::clamp( static_cast< float >( this->m_height ) / 720.0f, 1.0f, 3.0f );
            const gfx_blur_cb blur_h{ spread / static_cast< float >( hw ), 0.0f, 0.0f, 0.0f };
            const gfx_blur_cb blur_v{ 0.0f, spread / static_cast< float >( hh ), 0.0f, 0.0f };
            if ( this->write_cb( context, &down, sizeof( down ) ) )
            {
                this->fullscreen_pass( context, this->m_gfx_half_rtv[ 0 ], this->m_ps_gfx_down, this->m_copy_srv, nullptr, hw, hh );
                if ( this->write_cb( context, &blur_h, sizeof( blur_h ) ) )
                {
                    this->fullscreen_pass( context, this->m_gfx_half_rtv[ 1 ], this->m_ps_gfx_blur, this->m_gfx_half_srv[ 0 ], nullptr, hw, hh );
                    if ( this->write_cb( context, &blur_v, sizeof( blur_v ) ) )
                    {
                        this->fullscreen_pass( context, this->m_gfx_half_rtv[ 0 ], this->m_ps_gfx_blur, this->m_gfx_half_srv[ 1 ], nullptr, hw, hh );
                        blurred = this->m_gfx_half_srv[ 0 ];
                    }
                }
            }
        }
        cb.blur_ready = blurred ? 1.0f : 0.0f;

        // SSAO: so pede captura com ssao > 0; sem profundidade valida neste
        // frame (1o frame, sem camera, menu...) o combine roda sem AO.
        bool depth_bound = false;
        ID3D11ShaderResourceView* ao{};
        if ( p.ssao > 0.0f )
        {
            postfx_depth::request( );
            if ( postfx_depth::prepare( device, context, back_buffer ) && this->ensure_gfx_ao( device )
                 && postfx_depth::bind( context ) )
            {
                depth_bound = true;
                const UINT hw = this->m_gfx_half_w, hh = this->m_gfx_half_h;
                const gfx_ao_cb ao_cb{ p.ssao_radius, k_ssao_far_fade, 0.0f, 0.0f };
                const gfx_blur_cb ao_h{ 1.0f / static_cast< float >( hw ), 0.0f, 0.0f, 0.0f };
                const gfx_blur_cb ao_v{ 0.0f, 1.0f / static_cast< float >( hh ), 0.0f, 0.0f };
                if ( this->write_cb( context, &ao_cb, sizeof( ao_cb ) ) )
                {
                    this->fullscreen_pass( context, this->m_gfx_ao_rtv[ 0 ], this->m_ps_gfx_ao, nullptr, nullptr, hw, hh );
                    if ( this->write_cb( context, &ao_h, sizeof( ao_h ) ) )
                    {
                        this->fullscreen_pass( context, this->m_gfx_ao_rtv[ 1 ], this->m_ps_gfx_ao_blur, this->m_gfx_ao_srv[ 0 ], nullptr, hw, hh );
                        if ( this->write_cb( context, &ao_v, sizeof( ao_v ) ) )
                        {
                            this->fullscreen_pass( context, this->m_gfx_ao_rtv[ 0 ], this->m_ps_gfx_ao_blur, this->m_gfx_ao_srv[ 1 ], nullptr, hw, hh );
                            ao = this->m_gfx_ao_srv[ 0 ];
                        }
                    }
                }
            }
        }
        if ( ao )
        {
            cb.ssao = p.ssao;
            // Mascara de HUD: t3 = cor crua do Present (copia propria se um pass
            // antes mexeu no frame; senao a copia de agora ja e' ela).
            cb.hud_on = postfx_depth::has_hud_reference( ) ? 1.0f : 0.0f;
            ID3D11ShaderResourceView* extra[ 2 ]{ ao, this->m_present_valid ? this->m_present_srv : this->m_copy_srv };
            // Solta o RTV do ultimo blur antes de ligar a AO como SRV.
            context->OMSetRenderTargets( 0, nullptr, nullptr );
            context->PSSetShaderResources( 2, 2, extra );
        }
        if ( this->write_cb( context, &cb, sizeof( cb ) ) )
            this->fullscreen_pass( context, rtv, this->m_ps_gfx, this->m_copy_srv, blurred );
        // unbind restaura t2..t5/s1/b1 de antes do bind (limpa a AO/present de t2/t3).
        if ( depth_bound ) postfx_depth::unbind( context );
    }

    void postfx::on_resize( )
    {
        this->release_textures( );
        postfx_depth::on_resize( );
    }

    void postfx::shutdown( )
    {
        this->release_textures( );
        postfx_depth::shutdown( );
        if ( this->m_vs ) { this->m_vs->Release( ); this->m_vs = nullptr; }
        if ( this->m_ps_motion ) { this->m_ps_motion->Release( ); this->m_ps_motion = nullptr; }
        if ( this->m_ps_chroma ) { this->m_ps_chroma->Release( ); this->m_ps_chroma = nullptr; }
        if ( this->m_ps_world_mask ) { this->m_ps_world_mask->Release( ); this->m_ps_world_mask = nullptr; }
        if ( this->m_ps_rain ) { this->m_ps_rain->Release( ); this->m_ps_rain = nullptr; }
        if ( this->m_ps_rays ) { this->m_ps_rays->Release( ); this->m_ps_rays = nullptr; }
        if ( this->m_ps_rays_source ) { this->m_ps_rays_source->Release(); this->m_ps_rays_source = nullptr; }
        if ( this->m_ps_nvg ) { this->m_ps_nvg->Release( ); this->m_ps_nvg = nullptr; }
        if ( this->m_ps_thermal ) { this->m_ps_thermal->Release( ); this->m_ps_thermal = nullptr; }
        if ( this->m_ps_crt ) { this->m_ps_crt->Release( ); this->m_ps_crt = nullptr; }
        if ( this->m_ps_psychedelic ) { this->m_ps_psychedelic->Release( ); this->m_ps_psychedelic = nullptr; }
        if ( this->m_ps_grade ) { this->m_ps_grade->Release( ); this->m_ps_grade = nullptr; }
        if ( this->m_ps_kill ) { this->m_ps_kill->Release( ); this->m_ps_kill = nullptr; }
        if ( this->m_ps_screen ) { this->m_ps_screen->Release( ); this->m_ps_screen = nullptr; }
        this->release_gfx( );
        if ( this->m_cb ) { this->m_cb->Release( ); this->m_cb = nullptr; }
        if ( this->m_sampler ) { this->m_sampler->Release( ); this->m_sampler = nullptr; }
        if ( this->m_blend_opaque ) { this->m_blend_opaque->Release( ); this->m_blend_opaque = nullptr; }
        if ( this->m_rasterizer ) { this->m_rasterizer->Release( ); this->m_rasterizer = nullptr; }
        this->m_shaders_ok = false;
        this->m_shaders_tried = false;
    }

} // namespace features::world
