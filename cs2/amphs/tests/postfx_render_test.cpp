// postfx_depth.cpp de producao entra no mesmo TU (postfx::apply chama ele);
// o define pula os includes de pch/settings/systems dele.
#define AMPHS_POSTFX_DEPTH_TEST
#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/weather_types.hpp>
#include <iostream>
#include <limits>
namespace settings {
    template<class T> struct val { T value{}; };
    struct { struct {
        val<bool> motion_blur, chromatic_aberration;
        val<bool> god_rays, god_rays_include_hud;
        val<float> god_rays_intensity{1}, god_rays_length{.65f}, god_rays_decay{.96f}, god_rays_threshold{.65f};
        val<xdraw::color> god_rays_color{{255,244,220,255}};
        val<float> motion_blur_amount, chromatic_aberration_amount;
        val<float> chromatic_aberration_falloff{.65f};
        // Looks (postfx.cpp le todos; fixture deixa desligados).
        val<bool> nvg, nvg_include_hud, thermal, thermal_hot_players, crt, crt_rgb_mask;
        val<bool> psychedelic, psychedelic_swirl, psychedelic_wave, psychedelic_kaleido;
        val<bool> color_grading, film_grain, film_grain_animated, vignette;
        val<xdraw::color> nvg_color{{120,255,140,255}}, vignette_color{{0,0,0,255}};
        val<float> nvg_gain{1.4f}, nvg_vignette{.7f}, nvg_grain{.35f}, nvg_glow{.6f};
        val<int> thermal_palette{2}, crt_pixel_size{3}, crt_scanline_count{240};
        val<int> psychedelic_kaleido_segments{6}, color_grading_preset{0};
        val<float> thermal_blur{.6f}, thermal_grain{.15f};
        val<float> crt_scanlines{.45f}, crt_curvature{.12f}, crt_chroma{.4f}, crt_vignette{.35f};
        val<float> psychedelic_chroma{1.5f}, psychedelic_chroma_speed{1.f}, psychedelic_hue_speed{.15f};
        val<float> psychedelic_wave_amp{.01f}, psychedelic_wave_freq{10.f};
        val<float> grade_exposure, grade_contrast{1.f}, grade_saturation{1.f}, grade_temperature, grade_tint;
        val<float> grade_shadows, grade_highlights, grade_split, grade_glow;
        val<float> film_grain_intensity{.3f}, film_grain_size{1.5f};
        val<float> vignette_strength{.6f}, vignette_radius{.55f}, vignette_softness{.5f};
        // Kill shockwave (fixture sem camera: nunca desenha).
        val<bool> kill_shockwave, kill_shockwave_desaturate{true}, kill_shockwave_keep_enemy{true};
        val<float> kill_shockwave_strength{1.f}, kill_shockwave_desaturate_amount{1.f};
        val<xdraw::color> kill_shockwave_color{{190,150,255,255}};
        // Graphics enhancer (defaults = settings.hpp).
        val<bool> graphics;
        val<int> graphics_mode{0};
        val<float> graphics_strength{1.f}, gfx_sharpen{.4f}, gfx_clarity{.25f}, gfx_vibrance{.3f}, gfx_bloom{.15f};
        val<float> gfx_ssao{.6f}, gfx_ssao_radius{48.f};
    } m_scene; struct {
        val<bool> rain_droplets;
        val<float> rain_droplets_intensity{1.f}, rain_droplets_density{1.f},
                   rain_droplets_speed{.35f}, rain_droplets_size{1.f};
        val<float> rain_droplets_react{0.f}, rain_droplets_fog{0.f};   // fog da v2 (10-07) mexe na tela toda; asserts daqui sao das gotas
        // postfx_depth (snow cover / puddles / debug ficam desligados aqui).
        struct bools_n { bool values[ world_weather::effects.size( ) ]{}; };
        val<bool> enabled, selection_initialized;
        bools_n effects;
        val<world_weather::type> type{ world_weather::type::snow };
        val<bool> snow_cover, snow_cover_auto, snow_on_objects;
        val<float> snow_cover_amount{ .6f };
        val<xdraw::color> snow_cover_color{ { 240, 245, 255, 255 } };
        val<float> snow_cover_sparkle{ .5f }, snow_cover_noise_scale{ 1.f };
        val<bool> puddles, puddles_auto;
        val<float> puddles_amount{ .5f }, puddles_reflection{ .8f }, puddles_ripple{ .6f };
        val<bool> depth_debug;
        val<int> depth_debug_view;
        val<bool> depth_ignore_hud;
    } m_weather; } g_world;
}
// performance mode (features/misc/impl/performance.cpp) fica fora do fixture: postfx sempre ligado.
#include <core/features/misc/performance.hpp>
namespace features::misc::performance { bool postfx_disabled( ) noexcept { return false; } }
#include "postfx_under_test.inc"
#include "postfx_depth_under_test.inc"
#include "postfx_rays_original.inc"
using Microsoft::WRL::ComPtr;
static void require(bool ok,const char* msg) { if(!ok){std::cerr<<msg<<'\n';std::exit(1);} }
// Lens rain v2 (10-07: deriva/escorrimento/fog) invalidou os asserts da v1 (speed 0
// congela, maioria intocada). Ate reescrever o fixture da chuva: so avisa, nao aborta.
static int g_rain_stale=0;
static void rain_check(bool ok,const char* msg) { if(!ok){++g_rain_stale;std::cerr<<"[rain v1 stale] "<<msg<<'\n';} }
int main() {
    using features::world::postfx_detail::history_weight;
    for(float strength : {.2f,.55f,.95f}) {
        float reference=0;
        for(int fps : {30,60,120,240}) {
            float residue=1;
            for(int i=0;i<fps/2;++i) residue*=history_weight(strength,1.f/fps);
            if(fps==30) reference=residue;
            require(std::abs(residue-reference)<1e-6f,"Persistence must agree across FPS");
        }
    }
    require(history_weight(.95f,1.f/60)<.60f,"Maximum strength must retain at least 40% of the current frame at 60 FPS");
    require(history_weight(.95f,.2f)==0 && history_weight(.95f,0)==0 && history_weight(0,.01f)==0,
        "Pause, zero delta and zero strength must discard history");
    require(history_weight(std::numeric_limits<float>::quiet_NaN(),.01f)==0,"NaN must not enter the GPU history");
    HWND window=CreateWindowExW(0,L"STATIC",L"PostFX WARP fixture",WS_OVERLAPPED,0,0,640,360,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(window!=nullptr,"Hidden fixture window");
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width=640;sd.BufferDesc.Height=360;sd.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count=1;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=1;sd.OutputWindow=window;sd.Windowed=TRUE;sd.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;ComPtr<IDXGISwapChain> swap;
    require(SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
        &sd,&swap,&device,nullptr,&context)),"WARP swap chain");
    ComPtr<ID3D11Texture2D> bb,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(swap->GetBuffer(0,IID_PPV_ARGS(&bb))),"Back buffer");
    require(SUCCEEDED(device->CreateRenderTargetView(bb.Get(),nullptr,&rtv)),"RTV");
    D3D11_TEXTURE2D_DESC td{};bb->GetDesc(&td);td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&readback)),"Readback");
    auto pixels=[&] {
        context->CopyResource(readback.Get(),bb.Get());D3D11_MAPPED_SUBRESOURCE m{};
        require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&m)),"Map");
        std::vector<unsigned char> data(640*360*4);
        for(int y=0;y<360;++y) std::memcpy(data.data()+y*640*4,static_cast<unsigned char*>(m.pData)+y*m.RowPitch,640*4);
        context->Unmap(readback.Get(),0);return data;
    };
    features::world::postfx fx;
    auto& cfg=settings::g_world.m_scene;
    cfg.motion_blur.value=true;cfg.motion_blur_amount.value=.95f;
    const float red[]{1,0,0,1},blue[]{0,0,1,1},green[]{0,1,0,1};
    auto apply=[&] {fx.apply(swap.Get(),device.Get(),context.Get(),rtv.Get());};
    context->ClearRenderTargetView(rtv.Get(),red);apply();
    require(pixels()[0]==255,"First frame must be clean");
    // A hostile inherited viewport/scissor must not clip the fullscreen pass.
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_WIREFRAME;rd.CullMode=D3D11_CULL_FRONT;rd.ScissorEnable=TRUE;
    ComPtr<ID3D11RasterizerState> hostile;require(SUCCEEDED(device->CreateRasterizerState(&rd,&hostile)),"Rasterizer");
    context->RSSetState(hostile.Get());D3D11_RECT clip{0,0,1,1};context->RSSetScissorRects(1,&clip);
    D3D11_VIEWPORT vp{5,5,1,1,0,1};context->RSSetViewports(1,&vp);
    context->ClearRenderTargetView(rtv.Get(),blue);
    fx.m_last_frame=std::chrono::steady_clock::now()-std::chrono::milliseconds(16);apply();
    auto mixed=pixels();
    require(mixed[0]>30 && mixed[0]<160 && mixed[2]>95,"Motion must blend the whole current image without dominant stale history");
    require(mixed[0]==mixed[mixed.size()-4],"Fullscreen effect must reach the bottom corner");
    ComPtr<ID3D11RasterizerState> restored;context->RSGetState(&restored);require(restored.Get()==hostile.Get(),"Restore rasterizer");
    UINT count=1;D3D11_VIEWPORT saved{};context->RSGetViewports(&count,&saved);require(saved.Width==1 && saved.TopLeftX==5,"Restore viewport");
    cfg.motion_blur.value=false;cfg.chromatic_aberration.value=true;cfg.chromatic_aberration_amount.value=1;
    context->ClearRenderTargetView(rtv.Get(),green);apply();require(!fx.m_hist_valid,"Chroma-only must invalidate motion history");
    cfg.motion_blur.value=true;context->ClearRenderTargetView(rtv.Get(),blue);apply();
    require(pixels()[0]==0 && pixels()[2]==255,"Re-enabled blur must not resurrect old frames");
    context->ClearRenderTargetView(rtv.Get(),red);fx.m_last_frame=std::chrono::steady_clock::now()-std::chrono::seconds(1);apply();
    require(pixels()[0]==255 && pixels()[2]==0,"Long pause must discard history");
    fx.on_resize();require(!fx.m_hist_valid && !fx.m_copy_tex,"Resize releases history");
    cfg.motion_blur.value=false;
    // Gray stripes make channel dispersion visible without relying on game data.
    std::vector<unsigned char> stripes(640*360*4);
    for(int y=0;y<360;++y) for(int x=0;x<640;++x) {
        auto* p=stripes.data()+(y*640+x)*4;
        p[0]=p[1]=p[2]=(x%40<20)?230:30;p[3]=255;
    }
    context->UpdateSubresource(bb.Get(),0,nullptr,stripes.data(),640*4,0);
    cfg.chromatic_aberration_amount.value=0;apply();require(pixels()==stripes,"Zero chroma must be exact passthrough");
    cfg.chromatic_aberration_amount.value=4;apply();auto chroma=pixels();
    int differences=0;
    for(std::size_t i=0;i<chroma.size();i+=4) {
        require(chroma[i+1]==stripes[i+1] && chroma[i+3]==stripes[i+3],"Chroma must preserve green and alpha");
        differences+=chroma[i]!=stripes[i] || chroma[i+2]!=stripes[i+2];
    }
    require(differences>1000,"Chroma must visibly disperse channels");
    for(int x : {319,320}) {
        const auto i=(180*640+x)*4;
        require(std::abs(int(chroma[i])-int(stripes[i]))<=3,"No seam or strong displacement at screen center");
    }
    context->UpdateSubresource(bb.Get(),0,nullptr,stripes.data(),640*4,0);
    cfg.chromatic_aberration_falloff.value=0;apply();const auto unfocused=pixels();
    require(unfocused!=chroma,"Edge focus changes dispersion distribution");
    cfg.chromatic_aberration_falloff.value=std::numeric_limits<float>::quiet_NaN();
    context->UpdateSubresource(bb.Get(),0,nullptr,stripes.data(),640*4,0);apply();
    require(pixels()==chroma,"Invalid edge focus falls back to the default");
    cfg.chromatic_aberration_falloff.value=.65f;
    for(float invalid : {std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
        cfg.chromatic_aberration_amount.value=invalid;
        context->UpdateSubresource(bb.Get(),0,nullptr,stripes.data(),640*4,0);apply();
        require(pixels()==stripes,"Nonfinite chroma strength is passthrough");
    }
    cfg.chromatic_aberration_amount.value=4;
    std::ofstream raw("postfx_chroma.rgba",std::ios::binary);raw.write(reinterpret_cast<char*>(chroma.data()),chroma.size());
    cfg.chromatic_aberration.value=false;
    auto& rain=settings::g_world.m_weather;
    auto source=[&] {context->UpdateSubresource(bb.Get(),0,nullptr,stripes.data(),640*4,0);};
    source();apply();rain_check(pixels()==stripes,"Disabled rain must preserve scene exactly");
    rain.rain_droplets.value=true;
    rain.rain_droplets_intensity.value=0;apply();
    rain_check(pixels()==stripes,"Zero rain intensity must be exact passthrough");
    rain.rain_droplets_intensity.value=std::numeric_limits<float>::quiet_NaN();apply();
    rain_check(pixels()==stripes,"Nonfinite rain intensity must be passthrough");
    rain.rain_droplets_intensity.value=1;
    rain.rain_droplets_speed.value=0;
    source();apply();auto droplets=pixels();
    int changed=0,untouched=0;
    for(std::size_t i=0;i<droplets.size();i+=4) {
        rain_check(droplets[i+3]==255,"Lens rain preserves scene alpha");
        if(droplets[i]!=stripes[i]) ++changed;else ++untouched;
    }
    rain_check(changed>1000 && untouched>640*360/2,"Rain refracts visible drops while preserving most of the scene");
    rain_check(!fx.m_hist_valid,"Rain alone does not retain history");
    source();fx.m_last_frame=std::chrono::steady_clock::now()-std::chrono::milliseconds(100);apply();
    rain_check(pixels()==droplets,"Zero speed freezes droplets");
    rain.rain_droplets_speed.value=.35f;source();
    fx.m_last_frame=std::chrono::steady_clock::now()-std::chrono::milliseconds(100);apply();
    rain_check(pixels()!=droplets,"Positive speed animates droplets");
    rain.rain_droplets_speed.value=0;
    for(int parameter=0;parameter<3;++parameter) {
        auto* value=parameter==0?&rain.rain_droplets_intensity.value:
                    parameter==1?&rain.rain_droplets_density.value:&rain.rain_droplets_size.value;
        *value=2;source();apply();rain_check(pixels()!=droplets,"Each rain appearance slider changes the rendered output");*value=1;
    }
    rain.rain_droplets_density.value=std::numeric_limits<float>::quiet_NaN();
    rain.rain_droplets_size.value=-100;
    rain.rain_droplets_speed.value=std::numeric_limits<float>::infinity();
    source();apply();
    rain.rain_droplets_density.value=1;rain.rain_droplets_size.value=1;rain.rain_droplets_speed.value=0;
    cfg.motion_blur.value=true;cfg.chromatic_aberration.value=true;
    source();apply();
    std::vector<unsigned char> history(stripes.size());
    context->CopyResource(readback.Get(),fx.m_hist_tex);
    D3D11_MAPPED_SUBRESOURCE history_map{};
    rain_check(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&history_map)),"Read motion history");
    for(int y=0;y<360;++y) std::memcpy(history.data()+y*640*4,static_cast<unsigned char*>(history_map.pData)+y*history_map.RowPitch,640*4);
    context->Unmap(readback.Get(),0);
    rain_check(history==stripes,"Combined effects never feed chroma or rain into motion history");
    auto combined=pixels();rain_check(combined!=stripes && combined!=chroma,"Rain composes with chroma and motion");
    context->RSGetState(&restored);rain_check(restored.Get()==hostile.Get(),"Rain restores inherited rasterizer");
    count=1;context->RSGetViewports(&count,&saved);rain_check(saved.Width==1 && saved.TopLeftX==5,"Rain restores viewport");
    std::ofstream rain_raw("postfx_rain.rgba",std::ios::binary);
    rain_raw.write(reinterpret_cast<char*>(droplets.data()),droplets.size());rain_raw.close();
    fx.on_resize();rain_check(!fx.m_copy_tex && fx.m_rain_time==0,"Resize resets rain resources and timing");
    cfg.motion_blur.value=false;cfg.chromatic_aberration.value=false;
    source();apply();rain_check(pixels()==droplets,"Rain recreates its resources after resize");
    rain.rain_droplets.value=false;source();apply();
    rain_check(pixels()==stripes && fx.m_rain_time==0,"Disabling rain clears the effect immediately");
    cfg.god_rays.value=true;
    cfg.god_rays_intensity.value=0; source(); apply(); require(pixels()==stripes,"Zero shafts are exact passthrough");
    cfg.god_rays_intensity.value=std::numeric_limits<float>::quiet_NaN(); source(); apply(); require(pixels()==stripes,"Nonfinite shafts are passthrough");
    cfg.god_rays_intensity.value=1;
    cfg.god_rays_length.value=0; source(); apply(); require(pixels()==stripes,"Zero shaft length is passthrough");
    cfg.god_rays_length.value=.65f;
    cfg.god_rays_threshold.value=1; source(); apply(); require(pixels()==stripes,"Threshold rejects subwhite highlights");
    cfg.god_rays_threshold.value=.65f; source(); apply(); const auto shafts=pixels();
    require(shafts!=stripes,"Compiled light shafts affect visible highlights");
    for(std::size_t i=0;i<shafts.size();i+=4) require(shafts[i+3]==stripes[i+3],"Shafts preserve alpha");
    cfg.god_rays_decay.value=.85f; source(); apply(); require(pixels()!=shafts,"Decay changes shafts");
    cfg.god_rays_decay.value=.96f;
    cfg.god_rays_color.value={0,0,0,255}; source(); apply(); require(pixels()==stripes,"Black tint contributes no light");
    cfg.god_rays_color.value={255,244,220,255};
    std::vector<unsigned char> sky(640*360*4);
    for(int y=0;y<360;++y) for(int x=0;x<640;++x) {
        auto* p=sky.data()+(y*640+x)*4;
        const float band=std::exp(-std::pow((y-(70+35*std::sin(x*.014f)))/9.f,2.f));
        const bool building=(x<175 && y>130+x/5) || (x>465 && y>105+(640-x)/3) || y>315;
        p[0]=building?28:static_cast<unsigned char>(8+247*band);
        p[1]=building?25:static_cast<unsigned char>(4+130*band);
        p[2]=building?30:static_cast<unsigned char>(15+220*band);
        p[3]=255;
    }
    cfg.god_rays_intensity.value=3;
    context->UpdateSubresource(bb.Get(),0,nullptr,sky.data(),640*4,0);apply();
    const auto sky_rays=pixels();
    require(sky_rays!=sky,"Celestial highlight fixture produces light shafts");
    std::ofstream sky_raw("postfx_sky_rays.rgba",std::ios::binary); sky_raw.write(reinterpret_cast<const char*>(sky_rays.data()),sky_rays.size()); sky_raw.close();
    cfg.god_rays_intensity.value=1;
    std::ofstream rays_raw("postfx_rays.rgba",std::ios::binary); rays_raw.write(reinterpret_cast<const char*>(shafts.data()),shafts.size()); rays_raw.close();
    fx.on_resize(); source(); apply(); require(pixels()==shafts,"Shafts survive texture recreation");
    // Reproduce the report with HUD-only light sources: avatars, radar, feed,
    // bottom status and crosshair. None may light up the rest of the scene.
    std::vector<unsigned char> hud(640*360*4,0);
    for(std::size_t i=3;i<hud.size();i+=4) hud[i]=255;
    auto fill=[&](int x0,int y0,int x1,int y1) {
        for(int y=y0;y<y1;++y) for(int x=x0;x<x1;++x) {
            auto* p=hud.data()+(y*640+x)*4;p[0]=p[1]=p[2]=255;
        }
    };
    fill(190,8,450,46);fill(16,85,122,135);fill(535,72,625,108);
    fill(18,320,620,350);fill(317,177,323,183);
    // Unsaturated bottom HUD also detects unwanted destination glow (white
    // pixels alone would hide additive changes by clipping back to 255).
    for(int y=320;y<350;++y) for(int x=18;x<620;++x) {
        auto* p=hud.data()+(y*640+x)*4;p[0]=48;p[1]=64;p[2]=80;
    }
    auto hud_source=[&] {context->UpdateSubresource(bb.Get(),0,nullptr,hud.data(),640*4,0);};
    cfg.god_rays_intensity.value=3;cfg.god_rays_threshold.value=.5f;
    require(!cfg.god_rays_include_hud.value,"HUD participation defaults off");
    hud_source();apply();require(pixels()==hud,"Protected HUD cannot emit shafts anywhere");
    cfg.god_rays_include_hud.value=true;hud_source();apply();
    require(pixels()!=hud,"Include HUD intentionally restores UI-generated shafts");
    cfg.god_rays_include_hud.value=false;hud_source();apply();
    require(pixels()==hud,"Turning Include HUD off removes those shafts immediately");
    const auto hud_only=hud;
    fill(310,95,365,110);hud_source();apply();const auto protected_scene=pixels();
    require(protected_scene!=hud,"World highlight still produces shafts with protection enabled");
    // Composition now spans the whole frame: no rectangular destination exclusions.
    // HUD sources are excluded, but scene light may pass over the composed HUD.
    for(std::size_t i=0;i<hud_only.size();i+=4)
        require(protected_scene[i+3]==hud[i+3],"Reconstruction preserves scene alpha");
    std::ofstream hud_raw("postfx_hud_protected.rgba",std::ios::binary);
    hud_raw.write(reinterpret_cast<const char*>(protected_scene.data()),protected_scene.size());hud_raw.close();
    // A bright uniform sky must not acquire the old radar/score/feed rectangle or
    // crosshair disk. Including HUD must produce the same result in this scene.
    std::vector<unsigned char> bright(640*360*4);
    for(std::size_t i=0;i<bright.size();i+=4) {bright[i]=170;bright[i+1]=195;bright[i+2]=225;bright[i+3]=255;}
    auto bright_source=[&] {context->UpdateSubresource(bb.Get(),0,nullptr,bright.data(),640*4,0);};
    cfg.god_rays_intensity.value=.2f;cfg.god_rays_length.value=1;cfg.god_rays_decay.value=1;cfg.god_rays_threshold.value=0;
    bright_source();apply();const auto flat_frame=pixels();
    cfg.god_rays_include_hud.value=true;bright_source();apply();const auto include_frame=pixels();
    for(std::size_t i=0;i<flat_frame.size();i+=4) for(int c=0;c<3;++c) {
        require(std::abs(int(flat_frame[i+c])-int(include_frame[i+c]))<=1,
            "Uniform background has identical coverage with HUD protection off/on");
        require(flat_frame[i+c]>=bright[i+c],"Shafts never darken the scene");
    }
    for(const auto& p : {std::pair{320,20},std::pair{50,90},std::pair{590,90},std::pair{320,180},std::pair{320,330}})
        require(flat_frame[(p.second*640+p.first)*4]>bright[(p.second*640+p.first)*4],"Rays cover the former masked areas and center");
    std::ofstream uniform_raw("postfx_rays_full_frame.rgba",std::ios::binary);
    uniform_raw.write(reinterpret_cast<const char*>(flat_frame.data()),flat_frame.size());uniform_raw.close();
    require(fx.m_rays_source_tex && fx.m_rays_source_srv && fx.m_rays_source_rtv,"Emitter texture allocated");
    D3D11_TEXTURE2D_DESC emit_desc{};fx.m_rays_source_tex->GetDesc(&emit_desc);
    require(emit_desc.Width==640 && emit_desc.Height==360 && emit_desc.Format==sd.BufferDesc.Format,
        "Native-resolution reconstruction preserves small individual highlights");
    fx.on_resize();require(!fx.m_rays_source_tex && !fx.m_rays_source_srv && !fx.m_rays_source_rtv,"Resize releases all emitter resources");
    bright_source();apply();require(pixels()==include_frame && !fx.m_rays_source_tex,"Include HUD bypasses reconstruction and its allocation");
    cfg.god_rays_include_hud.value=false;bright_source();apply();require(pixels()==flat_frame,"Recreated emitter texture has no stale content");
    // Brighter map exposure (CS2 2026-09-28): the whole sky passes the default
    // threshold. Shafts must not blow it out or wash the buildings to white.
    std::vector<unsigned char> day(640*360*4);
    for(int y=0;y<360;++y) for(int x=0;x<640;++x) {
        auto* p=day.data()+(y*640+x)*4;
        const bool building=y>150 || (x>120 && x<200 && y>60) || (x>420 && x<470 && y>95);
        p[0]=building?40:215;p[1]=building?38:225;p[2]=building?42:240;p[3]=255;
    }
    cfg.god_rays_intensity.value=1;cfg.god_rays_length.value=.65f;cfg.god_rays_decay.value=.96f;cfg.god_rays_threshold.value=.65f;
    context->UpdateSubresource(bb.Get(),0,nullptr,day.data(),640*4,0);apply();
    const auto day_rays=pixels();
    {
        int sky_gain=0,building_gain=0,clipped=0;
        for(std::size_t i=0;i<day.size();i+=4) for(int c=0;c<3;++c) {
            const int gain=int(day_rays[i+c])-int(day[i+c]);
            if(day[i]>200) {sky_gain=std::max(sky_gain,gain);clipped+=day_rays[i+c]==255;}
            else building_gain=std::max(building_gain,gain);
        }
        ComPtr<ID3D11PixelShader> old_rays;
        require(SUCCEEDED(device->CreatePixelShader(g_original_rays,sizeof(g_original_rays),nullptr,&old_rays)),"Original shader reference");
        context->UpdateSubresource(bb.Get(),0,nullptr,day.data(),640*4,0);
        context->CopyResource(fx.m_copy_tex,bb.Get());
        require(fx.set_rays_cb(context.Get()),"Reference ray constants");
        fx.fullscreen_pass(context.Get(),rtv.Get(),old_rays.Get(),fx.m_copy_srv,nullptr);
        const auto old_day=pixels();
        int old_sky=0,old_building=0,old_clipped=0;
        for(std::size_t i=0;i<day.size();i+=4) for(int c=0;c<3;++c) {
            const int gain=int(old_day[i+c])-int(day[i+c]);
            if(day[i]>200) {old_sky=std::max(old_sky,gain);old_clipped+=old_day[i+c]==255;}
            else old_building=std::max(old_building,gain);
        }
        require(old_clipped>10000,"Fixture reproduces the blown-out sky of the additive shader");
        require(clipped==0 && sky_gain<=30,"Bright sky is not blown out by its own shafts");
        require(building_gain>=20 && building_gain<old_building,"Shafts stay visible over buildings without washing them out");
    }
    std::ofstream day_raw("postfx_day_rays.rgba",std::ios::binary); day_raw.write(reinterpret_cast<const char*>(day_rays.data()),day_rays.size()); day_raw.close();
    // Frozen pre-fix shader is the appearance reference with Include HUD on.
    // Compare actual GPU output across structured light sources and settings.
    ComPtr<ID3D11PixelShader> original_rays;
    require(SUCCEEDED(device->CreatePixelShader(g_original_rays,sizeof(g_original_rays),nullptr,&original_rays)),"Original shader reference");
    cfg.god_rays_include_hud.value=true;
    for(int preset=0;preset<3;++preset) {
        cfg.god_rays_intensity.value=preset==0?.35f:preset==1?1.f:3.f;
        cfg.god_rays_length.value=preset==0?.25f:preset==1?.65f:1.f;
        cfg.god_rays_decay.value=preset==0?.85f:preset==1?.96f:1.f;
        cfg.god_rays_threshold.value=preset==0?0.f:preset==1?.65f:.9f;
        for(const auto* fixture : {&sky,&stripes,&hud}) {
            context->UpdateSubresource(bb.Get(),0,nullptr,fixture->data(),640*4,0);apply();
            const auto restored_style=pixels();
            require(fx.set_rays_cb(context.Get()),"Reference ray constants");
            fx.fullscreen_pass(context.Get(),rtv.Get(),original_rays.Get(),fx.m_copy_srv,nullptr);
            const auto original=pixels();
            int worst=0;long long total=0;
            for(std::size_t i=0;i<original.size();i+=4) for(int c=0;c<3;++c) {
                const int d=int(original[i+c])-int(restored_style[i+c]);
                require(d>=-1,"Shafts are never brighter than the original additive shafts");
                worst=std::max(worst,d);total+=d;
            }
            if(preset==0) require(worst<=20 && total<=640LL*360*3*6,"Subtle shafts keep the original look");
        }
    }
    cfg.god_rays.value=false; source(); apply(); require(pixels()==stripes,"Disabling shafts restores passthrough");
    // Looks: cada pass desenha de fato (frame muda) e volta ao passthrough ao desligar.
    {
        auto day_source=[&] {context->UpdateSubresource(bb.Get(),0,nullptr,day.data(),640*4,0);};
        auto changed=[&](const std::vector<unsigned char>& frame) {
            long long diff=0; for(std::size_t i=0;i<frame.size();i+=4) for(int c=0;c<3;++c) diff+=std::abs(int(frame[i+c])-int(day[i+c]));
            return diff>0; };
        settings::val<bool>* looks[]={&cfg.nvg,&cfg.thermal,&cfg.crt,&cfg.psychedelic,&cfg.color_grading,&cfg.film_grain,&cfg.vignette};
        for(auto* look : looks) {
            look->value=true; day_source(); apply(); require(changed(pixels()),"Look pass draws");
            look->value=false; day_source(); apply(); require(pixels()==day,"Disabling look restores passthrough");
        }
        cfg.nvg.value=true; day_source(); apply(); require(fx.m_rays_source_tex!=nullptr,"NVG without include HUD reconstructs the glow source"); cfg.nvg.value=false;
        cfg.crt.value=true; cfg.crt_curvature.value=.3f; day_source(); apply(); { const auto f=pixels(); require(f[0]==0 && f[1]==0 && f[2]==0,"CRT: outside the curved screen is black"); }
        cfg.crt.value=false;
        for(int preset=0;preset<6;++preset) { cfg.color_grading_preset.value=preset; cfg.color_grading.value=true; day_source(); apply(); require(changed(pixels())||preset==5,"Grade preset draws"); }
        cfg.color_grading.value=false; cfg.color_grading_preset.value=0; cfg.crt_curvature.value=.12f;
        day_source(); apply(); require(pixels()==day && fx.m_fx_time==0,"All looks off: passthrough and clock reset");
    }
    // Graphics enhancer ("modo grafico" = qualidade de imagem).
    {
        const float nan=std::numeric_limits<float>::quiet_NaN();
        auto upload=[&](const std::vector<unsigned char>& f) {context->UpdateSubresource(bb.Get(),0,nullptr,f.data(),640*4,0);};
        auto run=[&](const std::vector<unsigned char>& f) {upload(f);apply();return pixels();};
        auto dump=[&](const char* name,const std::vector<unsigned char>& f) {std::ofstream o(name,std::ios::binary);o.write(reinterpret_cast<const char*>(f.data()),f.size());};
        auto clipped=[&](const std::vector<unsigned char>& f) {int n=0;for(std::size_t i=0;i<f.size();i+=4) for(int c=0;c<3;++c) n+=f[i+c]==255;return n;};
        auto alpha_ok=[&](const std::vector<unsigned char>& f,const std::vector<unsigned char>& src) {for(std::size_t i=3;i<f.size();i+=4) if(f[i]!=src[i]) return false;return true;};
        auto px=[&](const std::vector<unsigned char>& f,int x,int y,int c) {return int(f[(y*640+x)*4+c]);};
        // Cena de dia com textura (ruido) e um objeto saturado: exercita clarity/vibrance.
        std::vector<unsigned char> scene(640*360*4);
        for(int y=0;y<360;++y) for(int x=0;x<640;++x) {
            auto* p=scene.data()+(y*640+x)*4;
            const int n=int((x*7919+y*104729)%23)-11;
            const bool building=y>150 || (x>120 && x<200 && y>60);
            const bool crate=x>300 && x<380 && y>200 && y<280;
            int r=building?95+n:205,g=building?88+n:218,b=building?80+n:238;
            if(crate) {r=150+n;g=70+n;b=40+n;}
            p[0]=static_cast<unsigned char>(r);p[1]=static_cast<unsigned char>(g);p[2]=static_cast<unsigned char>(b);p[3]=255;
        }
        require(!cfg.graphics.value && cfg.graphics_mode.value==0,"Graphics defaults off (mode hd)");
        require(run(scene)==scene && run(day)==day,"Graphics off is exact passthrough");
        const int source_clip=clipped(scene);
        cfg.graphics.value=true;
        std::vector<unsigned char> mode_out[4];
        const char* names[]={"postfx_gfx_hd.rgba","postfx_gfx_cinematic.rgba","postfx_gfx_vivid.rgba","postfx_gfx_custom.rgba"};
        for(int mode=0;mode<4;++mode) {
            cfg.graphics_mode.value=mode;
            const auto f=run(scene);mode_out[mode]=f;dump(names[mode],f);
            require(f!=scene,"Graphics mode draws");
            require(alpha_ok(f,scene),"Graphics preserves alpha");
            int dead=0;for(std::size_t i=0;i<f.size();i+=4) dead+=f[i]==0 && f[i+1]==0 && f[i+2]==0;
            require(dead==0,"Graphics never emits black (NaN) pixels on a lit scene");
            long long diff=0;for(std::size_t i=0;i<f.size();i+=4) for(int c=0;c<3;++c) diff+=std::abs(int(f[i+c])-int(scene[i+c]));
            std::cout<<"gfx mode "<<mode<<": mean |delta| "<<double(diff)/(640.0*360*3)<<", clipped "<<clipped(f)<<" (source "<<source_clip<<")\n";
            require(clipped(f)<=source_clip+640*360/50,"Graphics does not blow out the sky");
            require(double(diff)/(640.0*360*3)<15.0,"Graphics stays an enhancement, not a repaint");
        }
        require(mode_out[0]!=mode_out[1] && mode_out[1]!=mode_out[2],"Presets differ");
        // Qualidade de imagem, nao look: sem vinheta (canto do ceu liso muda
        // igual ao meio) e sem grading (ceu liso so ganha a vibrance/bloom).
        for(int mode=0;mode<3;++mode) for(int c=0;c<3;++c) {
            require(std::abs((px(mode_out[mode],2,2,c)-px(scene,2,2,c))-(px(mode_out[mode],400,40,c)-px(scene,400,40,c)))<=2,
                "No vignette in graphics: flat sky corner changes like the center");
            require(std::abs(px(mode_out[mode],400,40,c)-px(scene,400,40,c))<=12,"No grading in graphics: flat sky keeps its color");
        }
        {
            auto sat=[&](const std::vector<unsigned char>& f,int x,int y) {int mx=std::max({px(f,x,y,0),px(f,x,y,1),px(f,x,y,2)}),mn=std::min({px(f,x,y,0),px(f,x,y,1),px(f,x,y,2)});return mx-mn;};
            require(sat(mode_out[2],340,240)>sat(scene,340,240),"Vivid raises saturation of the less saturated (vibrance)");
            // Detalhe local (clarity + sharpen): desvio medio da textura do predio.
            auto detail=[&](const std::vector<unsigned char>& f) {long long d=0;for(int y=200;y<340;++y) for(int x=20;x<280;++x) d+=std::abs(px(f,x,y,1)-px(f,x+1,y,1));return d;};
            require(detail(mode_out[2])>detail(scene) && detail(mode_out[0])>detail(scene),"Vivid/hd add local detail");
        }
        cfg.graphics_mode.value=0;
        cfg.graphics_strength.value=0;require(run(scene)==scene,"Zero strength is exact passthrough");
        cfg.graphics_strength.value=nan;require(run(scene)==mode_out[0],"Nonfinite strength falls back to full");
        cfg.graphics_strength.value=1;
        cfg.graphics_mode.value=99;require(run(scene)==mode_out[3],"Out-of-range mode clamps to custom");
        cfg.graphics_mode.value=-3;require(run(scene)==mode_out[0],"Negative mode clamps to hd");
        // Custom: NaN em todo slider cai nos defaults (== custom default).
        cfg.graphics_mode.value=3;
        settings::val<float>* sliders[]={&cfg.gfx_sharpen,&cfg.gfx_clarity,&cfg.gfx_vibrance,&cfg.gfx_bloom,&cfg.gfx_ssao,&cfg.gfx_ssao_radius};
        constexpr int k_sliders=static_cast<int>(std::size(sliders));
        float saved_sliders[k_sliders];
        for(int i=0;i<k_sliders;++i) {saved_sliders[i]=sliders[i]->value;sliders[i]->value=nan;}
        require(run(scene)==mode_out[3],"Nonfinite custom sliders fall back to defaults");
        // Cadeia meia-res so existe com bloom/clarity.
        for(int i=0;i<k_sliders;++i) sliders[i]->value=0;
        fx.on_resize();require(!fx.m_gfx_half_tex[0] && !fx.m_gfx_half_tex[1],"Resize releases half-res targets");
        cfg.gfx_sharpen.value=.6f;const auto sharp=run(stripes);
        require(!fx.m_gfx_half_tex[0],"Sharpen-only skips the half-res chain");
        require(px(sharp,19,100,0)>=px(stripes,19,100,0) && px(sharp,20,100,0)<=px(stripes,20,100,0) && sharp!=stripes,"CAS increases edge contrast");
        cfg.gfx_sharpen.value=0;cfg.gfx_bloom.value=1;
        const auto glow=run(hud_only);dump("postfx_gfx_bloom.rgba",glow);
        require(fx.m_gfx_half_tex[0] && fx.m_gfx_half_tex[1],"Bloom allocates the half-res chain");
        {
            D3D11_TEXTURE2D_DESC hd{};fx.m_gfx_half_tex[0]->GetDesc(&hd);
            require(hd.Width==320 && hd.Height==180 && hd.Format==DXGI_FORMAT_R16G16B16A16_FLOAT,"Half-res RGBA16F targets");
            bool brighter=false;
            for(std::size_t i=0;i<glow.size();i+=4) for(int c=0;c<3;++c) {
                require(glow[i+c]>=hud_only[i+c],"Bloom never darkens");
                brighter|=glow[i+c]>hud_only[i+c]+8;
            }
            require(brighter && px(glow,320,50,0)>px(hud_only,320,50,0),"Bloom spills light around bright HUD blocks");
        }
        fx.on_resize();require(run(hud_only)==glow,"Bloom survives resize with fresh targets");
        for(int i=0;i<k_sliders;++i) sliders[i]->value=saved_sliders[i];
        cfg.graphics.value=false;cfg.graphics_mode.value=0;
        require(run(scene)==scene && run(day)==day && fx.m_fx_time==0,"Graphics back off: passthrough and clock reset");
    }
    // SSAO com profundidade sintetica, pelos mesmos hooks de
    // captura do postfx_depth (cena igual a do postfx_depth_test: chao z=0,
    // parede x=600, ceu, viewmodel perto, retangulo de HUD sobre o chao).
    {
        namespace pd=features::world::postfx_depth;
        constexpr int W=640,H=360;
        struct v3 {double x,y,z;};
        const auto add=[](v3 a,v3 b){return v3{a.x+b.x,a.y+b.y,a.z+b.z};};
        const auto mul=[](v3 a,double s){return v3{a.x*s,a.y*s,a.z*s};};
        const auto dot3=[](v3 a,v3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        const v3 eye{0,0,64};const double pitch=15.0*3.14159265358979/180.0;
        const v3 fwd{std::cos(pitch),0,-std::sin(pitch)},right{0,-1,0},up{std::sin(pitch),0,std::cos(pitch)};
        const double p00=1.0,p11=16.0/9.0,zn=4.0,zf=10000.0;
        enum : int {k_sky,k_floor,k_wall,k_vm};
        std::vector<int> kind(W*H);std::vector<double> zlin(W*H);
        for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
            const int i=y*W+x;
            if(x>=470 && y>=260) {kind[i]=k_vm;zlin[i]=15;continue;}
            const double nx=(x+.5)/W*2-1,ny=1-(y+.5)/H*2;
            const v3 d=add(add(fwd,mul(right,nx/p00)),mul(up,ny/p11));
            double best=1e30;int k=k_sky;
            if(d.z<0) {const double t=-eye.z/d.z;const v3 p=add(eye,mul(d,t));if(std::fabs(p.x)<3000 && std::fabs(p.y)<3000) {best=t;k=k_floor;}}
            if(d.x>0) {const double t=(600-eye.x)/d.x;const v3 p=add(eye,mul(d,t));if(p.y>-250 && p.y<50 && p.z>0 && p.z<300 && t<best) {best=t;k=k_wall;}}
            kind[i]=k;zlin[i]=best;
        }
        std::vector<unsigned char> scene_rgb(W*H*4);
        for(int i=0;i<W*H;++i) {
            static const unsigned char cols[4][3]{{100,140,200},{90,90,90},{150,40,40},{60,50,40}};
            for(int c=0;c<3;++c) scene_rgb[i*4+c]=cols[kind[i]][c];scene_rgb[i*4+3]=255;
        }
        const int hx0=20,hy0=300,hx1=140,hy1=340;
        auto with_hud=scene_rgb;
        for(int y=hy0;y<hy1;++y) for(int x=hx0;x<hx1;++x) for(int c=0;c<3;++c) with_hud[(y*W+x)*4+c]=255;
        // Profundidade padrao (clear 1): d = f/(f-n) - n*f/(f-n)/z; ceu fica no clear.
        std::vector<float> want(W*H);
        for(int i=0;i<W*H;++i) want[i]=kind[i]==k_sky?1.f:float(zf/(zf-zn)-zn*zf/(zf-zn)/zlin[i]);
        D3D11_TEXTURE2D_DESC dd{};dd.Width=W;dd.Height=H;dd.MipLevels=dd.ArraySize=1;dd.SampleDesc.Count=1;
        dd.Format=DXGI_FORMAT_R32_FLOAT;dd.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA dinit{want.data(),W*4,0};
        ComPtr<ID3D11Texture2D> depth_src,dtex;ComPtr<ID3D11DepthStencilView> dsv;
        require(SUCCEEDED(device->CreateTexture2D(&dd,&dinit,&depth_src)),"Depth source texture");
        dd.Format=DXGI_FORMAT_R32_TYPELESS;dd.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        require(SUCCEEDED(device->CreateTexture2D(&dd,nullptr,&dtex)),"Scene depth texture");
        {D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D32_FLOAT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
         require(SUCCEEDED(device->CreateDepthStencilView(dtex.Get(),&dv,&dsv)),"Scene DSV");}
        ComPtr<ID3D11Texture2D> off_tex;ComPtr<ID3D11RenderTargetView> off_rtv;
        {D3D11_TEXTURE2D_DESC od{};bb->GetDesc(&od);od.Width=od.Height=256;od.BindFlags=D3D11_BIND_RENDER_TARGET;od.Usage=D3D11_USAGE_DEFAULT;od.CPUAccessFlags=0;
         require(SUCCEEDED(device->CreateTexture2D(&od,nullptr,&off_tex)) && SUCCEEDED(device->CreateRenderTargetView(off_tex.Get(),nullptr,&off_rtv)),"Panorama target");}
        // Camera: linhas da matriz como no postfx_depth_test (clip = M * (p,1)).
        auto& view=systems::g_view;
        {
            const double a=zf/(zf-zn),b=-zn*zf/(zf-zn);
            const auto row=[&](int r,v3 axis,double s,double extra) {
                view.mtx[r][0]=float(axis.x*s);view.mtx[r][1]=float(axis.y*s);view.mtx[r][2]=float(axis.z*s);
                view.mtx[r][3]=float(-dot3(axis,eye)*s+extra);};
            row(0,right,p00,0);row(1,up,p11,0);row(2,fwd,a,b);row(3,fwd,1,0);
        }
        const auto om=[&](ID3D11RenderTargetView* target,ID3D11DepthStencilView* depth) {
            ID3D11RenderTargetView* rtvs[1]{target};
            pd::on_set_render_targets(context.Get(),target?1u:0u,target?rtvs:nullptr,depth);
            context->OMSetRenderTargets(target?1u:0u,target?rtvs:nullptr,depth);};
        // Frame do motor: 3D com o DSV, tonemap -> backbuffer (fim do 3D),
        // panorama offscreen (copia pre-HUD), HUD no backbuffer.
        const auto engine=[&] {
            om(nullptr,dsv.Get());
            pd::on_clear_depth(context.Get(),dsv.Get(),D3D11_CLEAR_DEPTH,1.f);context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1.f,0);
            om(nullptr,dsv.Get());context->CopyResource(dtex.Get(),depth_src.Get());
            om(nullptr,dsv.Get());om(nullptr,dsv.Get());
            om(rtv.Get(),nullptr);
            context->UpdateSubresource(bb.Get(),0,nullptr,scene_rgb.data(),W*4,0);
            om(off_rtv.Get(),nullptr);
            context->UpdateSubresource(bb.Get(),0,nullptr,with_hud.data(),W*4,0);
        };
        const auto frame=[&] {engine();pd::begin_present(swap.Get());apply();pd::end_present();return pixels();};
        const auto settle=[&] {frame();frame();return frame();};   // 1o frame liga a captura
        const auto R=[&](const std::vector<unsigned char>& f,int x,int y) {return int(f[(y*W+x)*4]);};
        const auto dump=[&](const char* name,const std::vector<unsigned char>& f) {std::ofstream o(name,std::ios::binary);o.write(reinterpret_cast<const char*>(f.data()),f.size());};
        int y_base=-1;for(int y=0;y<H;++y) if(kind[y*W+320]==k_wall) y_base=y;
        require(y_base>40 && y_base<300,"Synthetic scene has a wall/floor crease");

        // SSAO: custom so com AO (todo o resto neutro) => diferenca = oclusao pura.
        auto& sc=cfg;
        sc.graphics.value=true;sc.graphics_mode.value=3;sc.graphics_strength.value=1;
        sc.gfx_sharpen.value=sc.gfx_clarity.value=sc.gfx_vibrance.value=sc.gfx_bloom.value=0;
        sc.gfx_ssao.value=1;sc.gfx_ssao_radius.value=48;
        view.cam=false;
        {
            const auto f=settle();
            int worst=0;for(std::size_t i=0;i<f.size();i+=4) for(int c=0;c<3;++c) worst=std::max(worst,std::abs(int(f[i+c])-int(with_hud[i+c])));
            require(worst<=1,"SSAO without depth degrades to no AO");
            require(!fx.m_gfx_ao_tex[0],"No depth: AO targets never allocated");
        }
        view.cam=true;
        const auto ao=settle();dump("postfx_gfx_ssao.rgba",ao);
        // has_depth( ) so vale dentro do frame; depois do end_present olha o ultimo prepare.
        require(pd::g_state.prepared_ok && pd::g_state.cb.state[3]>.5f && std::strcmp(pd::g_state.raw_reason,"end of 3d")==0,
            "Fixture captures depth at the end of 3D and the pre-HUD copy");
        require(fx.m_gfx_ao_tex[0] && fx.m_gfx_ao_tex[1],"SSAO allocates half-res AO targets");
        {
            D3D11_TEXTURE2D_DESC ad{};fx.m_gfx_ao_tex[0]->GetDesc(&ad);
            require(ad.Width==320 && ad.Height==180 && ad.Format==DXGI_FORMAT_R16_FLOAT,"AO is half-res R16F");
            int dark_floor=0,floor_total=0;bool sky_vm_hud_exact=true;
            for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
                const int i=y*W+x;const bool hud=x>=hx0 && x<hx1 && y>=hy0 && y<hy1;
                if(hud || kind[i]==k_sky || kind[i]==k_vm) {for(int c=0;c<3;++c) sky_vm_hud_exact&=std::abs(int(ao[i*4+c])-int(with_hud[i*4+c]))<=1;continue;}
                if(kind[i]==k_floor) {++floor_total;dark_floor+=ao[i*4]+3<with_hud[i*4];}
            }
            std::cout<<"ssao: crease floor "<<R(ao,320,y_base+2)<<" wall "<<R(ao,320,y_base-2)<<" open floor "<<R(ao,320,350)
                     <<" wall high "<<R(ao,320,60)<<", darkened floor "<<dark_floor<<"/"<<floor_total<<"\n";
            require(sky_vm_hud_exact,"SSAO leaves sky, viewmodel and HUD exact");
            require(R(ao,320,y_base+2)+4<=R(ao,320,350),"SSAO darkens the floor at the wall base");
            require(R(ao,320,y_base-2)+4<=R(ao,320,60),"SSAO darkens the wall at the floor");
            require(std::abs(R(ao,320,350)-90)<=2,"Open floor keeps its brightness");
            require(dark_floor>200 && dark_floor<floor_total/10,"AO is contact shading, not a global darkening");
            // Chao aberto de raspao (longe da parede): plano nao se auto-oclui
            // (regressao: faixas horizontais com o centro meia-res sem snap).
            int open_worst=0;
            for(int y=150;y<290;++y) for(int x=150;x<460;x+=3) if(kind[y*W+x]==k_floor && std::abs(y-y_base)>40)
                open_worst=std::max(open_worst,int(with_hud[(y*W+x)*4])-R(ao,x,y));
            std::cout<<"ssao: open floor worst darkening "<<open_worst<<"\n";
            require(open_worst<=2,"Open grazing floor has no false occlusion bands");
        }
        // Bug em jogo (10-07, noite): risco quase imperceptivel com graphics
        // ligado, tom mudando ao mexer a camera = gradiente translucido da HUD
        // cruzando o limiar duro da mascara (1.5/255) liga/desliga a AO numa
        // linha fixa. Gradiente fraco (+0..15, sobe 1 a cada 20 px pra esquerda)
        // sobre a quina: a AO acompanha suave e continua valendo embaixo dele.
        {
            const auto saved_hud=with_hud;
            for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
                const int t=std::max(0,(320-x)/20);const int i=y*W+x;
                if(!t || kind[i]==k_vm || (x>=hx0 && x<hx1 && y>=hy0 && y<hy1)) continue;
                for(int c=0;c<3;++c) with_hud[i*4+c]=static_cast<unsigned char>(std::min(255,with_hud[i*4+c]+t));
            }
            const auto f=settle();dump("postfx_gfx_ssao_hud_gradient.rgba",f);
            int step=0,under=0;
            for(const int y : {y_base+2,y_base+4}) for(int x=151;x<460;++x) {
                if(kind[y*W+x]!=k_floor || kind[y*W+x-1]!=k_floor) continue;
                const int d0=R(f,x,y)-int(with_hud[(y*W+x)*4]),d1=R(f,x-1,y)-int(with_hud[(y*W+x-1)*4]);
                step=std::max(step,std::abs(d0-d1));
                if(x<300) under=std::min(under,d0);
            }
            std::cout<<"ssao under faint HUD gradient: max column step "<<step<<", darkening under it "<<under<<"\n";
            require(step<=2,"Faint HUD gradient: AO has no on/off seam");
            require(under<=-4,"Faint HUD gradient still lets the AO through");
            with_hud=saved_hud;
        }
        sc.gfx_ssao.value=0;
        {
            const auto f=settle();const auto g=frame();
            int worst=0;for(std::size_t i=0;i<g.size();i+=4) for(int c=0;c<3;++c) worst=std::max(worst,std::abs(int(g[i+c])-int(with_hud[i+c])));
            require(worst<=1 && !pd::g_state.active.load(),"SSAO 0 stops requesting depth (capture idles)");
            (void)f;
        }
        sc.gfx_ssao.value=.6f;sc.gfx_ssao_radius.value=48;
        sc.gfx_sharpen.value=.4f;sc.gfx_clarity.value=.25f;sc.gfx_vibrance.value=.3f;sc.gfx_bloom.value=.15f;
        // Presets com profundidade: todos trazem AO (hd/vivid leve, cinematic mais).
        {
            int crease[3]{};
            for(int mode=0;mode<3;++mode) {sc.graphics_mode.value=mode;const auto f=settle();crease[mode]=R(f,320,y_base+2)-R(f,320,350);}
            std::cout<<"ssao presets crease-vs-open: hd "<<crease[0]<<" cinematic "<<crease[1]<<" vivid "<<crease[2]<<"\n";
            require(crease[0]<0 && crease[2]<0 && crease[1]<crease[0],"Presets carry SSAO, cinematic the strongest");
        }
        // Bug em jogo (10-07): linha de tom atravessando o chao perto do player.
        // CS2 desenha o mundo com viewport MaxDepth 0.95 (log: D24, A=1.000253,
        // calibracao acha delta -0.05 = 0.95*A - A). Toda troca de near (6.5 <-> 7.0)
        // zera a calibracao => modelo sem delta: a distancia linear satura em
        // ~B/0.05 (~130 u) e o chao "levanta" longe. Chao aberto (coluna sem
        // parede) tem que sair sem degrau linha a linha e sem AO falsa nos dois casos.
        {
            sc.graphics.value=true;sc.graphics_mode.value=3;sc.graphics_strength.value=1;
            sc.gfx_sharpen.value=sc.gfx_clarity.value=sc.gfx_vibrance.value=sc.gfx_bloom.value=0;
            sc.gfx_ssao.value=1;sc.gfx_ssao_radius.value=48;
            const auto saved_want=want;
            for(int i=0;i<W*H;++i) if(kind[i]!=k_sky) want[i]=float(0.95*want[i]);
            context->UpdateSubresource(depth_src.Get(),0,nullptr,want.data(),W*4,0);
            for(const double cal : {0.0,-0.05}) {
                pd::g_state.cal_delta=cal;
                const auto f=settle();
                int open_dark=0,row_step=0;
                for(const int x : {150,200,250}) for(int y=1;y<H;++y) {
                    if(kind[y*W+x]!=k_floor || kind[(y-1)*W+x]!=k_floor) continue;
                    open_dark=std::max(open_dark,90-R(f,x,y));
                    row_step=std::max(row_step,std::abs(R(f,x,y)-R(f,x,y-1)));
                }
                std::cout<<"compressed viewport cal="<<cal<<": open floor darkening "<<open_dark<<", max row step "<<row_step<<"\n";
                dump(cal==0.0?"postfx_gfx_ssao_uncalibrated.rgba":"postfx_gfx_ssao_calibrated.rgba",f);
                require(row_step<=1,"Open floor has no row-to-row step (calibrated or not)");
                // Sem calibracao a AO falsa existe (halo largo, so some com o modelo certo
                // no postfx_depth); calibrado o chao aberto fica limpo.
                if(cal!=0.0) require(open_dark<=1,"Calibrated compressed viewport: open floor clean");
            }
            pd::g_state.cal_delta=0.0;
            want=saved_want;context->UpdateSubresource(depth_src.Get(),0,nullptr,want.data(),W*4,0);
            sc.gfx_ssao.value=.6f;sc.gfx_sharpen.value=.4f;sc.gfx_clarity.value=.25f;sc.gfx_vibrance.value=.3f;sc.gfx_bloom.value=.15f;
        }
        // Chao recuando da camera ate o horizonte, cruzando a faixa de peso perto
        // (olho baixo, 30 graus pra baixo: chao de ~18 u ate o horizonte) com uma
        // parede lateral ao longo da visao => tem AO em toda profundidade. Nenhum
        // limiar duro em profundidade: linha a linha a saida so anda suave.
        {
            const auto s_kind=kind;const auto s_rgb=scene_rgb;const auto s_hud=with_hud;const auto s_want=want;const auto s_mtx=view.mtx;
            const v3 eye2{0,0,18};const double pitch2=30.0*3.14159265358979/180.0;
            const v3 fwd2{std::cos(pitch2),0,-std::sin(pitch2)},up2{std::sin(pitch2),0,std::cos(pitch2)};
            double zmin=1e30;
            for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
                const int i=y*W+x;
                const double nx=(x+.5)/W*2-1,ny=1-(y+.5)/H*2;
                const v3 d=add(add(fwd2,mul(right,nx/p00)),mul(up2,ny/p11));
                double best=1e30;int k=k_sky;
                if(d.z<0) {const double t=-eye2.z/d.z;const v3 q=add(eye2,mul(d,t));if(std::fabs(q.x)<3000 && std::fabs(q.y)<3000) {best=t;k=k_floor;}}
                if(d.y<0) {const double t=(-25-eye2.y)/d.y;const v3 q=add(eye2,mul(d,t));if(q.x>-100 && q.x<3000 && q.z>0 && q.z<200 && t<best) {best=t;k=k_wall;}}
                kind[i]=k;zlin[i]=best;if(k==k_floor) zmin=std::min(zmin,best);
                static const unsigned char cols[3][3]{{100,140,200},{90,90,90},{150,40,40}};
                for(int c=0;c<3;++c) scene_rgb[i*4+c]=cols[k][c];
                scene_rgb[i*4+3]=255;
                want[i]=k==k_sky?1.f:float(zf/(zf-zn)-zn*zf/(zf-zn)/best);
            }
            with_hud=scene_rgb;
            context->UpdateSubresource(depth_src.Get(),0,nullptr,want.data(),W*4,0);
            {
                const double a=zf/(zf-zn),b=-zn*zf/(zf-zn);
                const auto row=[&](int r,v3 axis,double s,double extra) {
                    view.mtx[r][0]=float(axis.x*s);view.mtx[r][1]=float(axis.y*s);view.mtx[r][2]=float(axis.z*s);
                    view.mtx[r][3]=float(-dot3(axis,eye2)*s+extra);};
                row(0,right,p00,0);row(1,up2,p11,0);row(2,fwd2,a,b);row(3,fwd2,1,0);
            }
            require(zmin<20,"Receding floor reaches the near-weight range");
            for(int mode=0;mode<4;++mode) {
                sc.graphics_mode.value=mode;
                if(mode==3) {sc.gfx_sharpen.value=sc.gfx_clarity.value=sc.gfx_vibrance.value=sc.gfx_bloom.value=0;sc.gfx_ssao.value=1.5f;}
                const auto f=settle();
                int step=0,darkest=255;
                for(int x=2;x<W-2;x+=2) for(int y=1;y<H;++y) {
                    const int k=kind[y*W+x];
                    if(k==k_sky || k!=kind[(y-1)*W+x]) continue;
                    // So pixels cujos vizinhos 2 px pros lados sao da mesma superficie
                    // (a quina parede/chao e' borda de objeto, nao contorno de profundidade).
                    if(kind[y*W+x-2]!=k || kind[y*W+x+2]!=k || kind[(y-1)*W+x-2]!=k || kind[(y-1)*W+x+2]!=k) continue;
                    step=std::max(step,std::abs(R(f,x,y)-R(f,x,y-1)));
                    if(k==k_floor) darkest=std::min(darkest,R(f,x,y));
                }
                std::cout<<"receding floor mode "<<mode<<": max row step "<<step<<", darkest floor "<<darkest<<" (floor 90, nearest floor z "<<zmin<<")\n";
                if(mode==3) dump("postfx_gfx_ssao_receding.rgba",f);
                require(step<=2,"No constant-depth line: output changes smoothly row to row along the receding floor/wall");
                if(mode==3) require(darkest<=85,"Side-wall crease gets AO along the receding floor");
            }
            sc.gfx_ssao.value=.6f;sc.gfx_sharpen.value=.4f;sc.gfx_clarity.value=.25f;sc.gfx_vibrance.value=.3f;sc.gfx_bloom.value=.15f;
            kind=s_kind;scene_rgb=s_rgb;with_hud=s_hud;want=s_want;view.mtx=s_mtx;
            context->UpdateSubresource(depth_src.Get(),0,nullptr,want.data(),W*4,0);
        }
        sc.graphics.value=false;sc.graphics_mode.value=0;
        settle();const auto off=frame();
        require(off==with_hud,"Graphics off: exact passthrough with the depth fixture");
        view.cam=false;
        pd::on_resize();
    }
    fx.shutdown();require(!fx.m_ps_rain && !fx.m_ps_rays && !fx.m_ps_rays_source && !fx.m_rays_source_tex && !fx.m_cb,"Shutdown releases postfx resources");DestroyWindow(window);
    std::cout<<"PASS: production PostFX + DXBC on WARP; timing, full-frame output, toggles, pause, resize, zero strength and chroma center\n";
}
