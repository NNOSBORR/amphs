#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/features/world/sky_camera.hpp>
#include <core/features/world/sky_lightning.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/addresses/addresses.hpp>
#include <iostream>
#include <utilities/tls.hpp>
#define private public
#include <core/features/world/world.hpp>
#undef private
namespace features::world {
    inline scene g_scene{};
    namespace {
        // Only the engine material-name boundary is replaced in this fixture.
        bool safe_material_name(std::uintptr_t p,char* out,std::size_t size) {
            if(!p || !size) return false;
            const auto name=reinterpret_cast<const char*>(p);
            if(std::strlen(name)>=size) return false;
            std::strcpy(out,name);return true;
        }
    }
}

void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
namespace systems {
    struct materials { inline static std::uintptr_t selected{}; template<class T> static std::uintptr_t find(T) { return selected; } };
    struct local_stub { struct state { std::uintptr_t pawn{1}; }; state get() { return {}; } } g_local;
    struct view_stub { bool has_camera() { return false; } } g_view;
}
static std::array<std::uint8_t,256> draw_code{};
#include "sky_native.inc"
namespace patterns {
    inline const protection::addresses::address_t sky_draw_test_entry{
        protection::addresses::address_type::pattern,"scenesystem.dll:4585C90F8E????????4C8BDC"};
    const protection::addresses::address_t& draw_skybox_array=sky_draw_test_entry;
}
namespace memory {
    static unsigned scans{};
    std::uintptr_t resolve_pattern(std::string_view) {
        ++scans;
        for(std::size_t p=0;p+12<=draw_code.size();++p) {
            bool match=true;
            for(std::size_t i=0;i<12;++i)
                if((i<5 || i>=9) && draw_code[p+i]!=native_sky_draw[i]) match=false;
            if(match) return reinterpret_cast<std::uintptr_t>(draw_code.data()+p);
        }
        return 0;
    }
    template<class T> std::optional<T> safe_read(std::uintptr_t p) {
        if (!p) return {}; T value; std::memcpy(&value,reinterpret_cast<void*>(p),sizeof(T)); return value;
    }
    template<class T> bool safe_write(std::uintptr_t p,const T& value) {
        if (!p) return false; std::memcpy(reinterpret_cast<void*>(p),&value,sizeof(T)); return true;
    }
}
#include <core/features/world/primitive_scope.hpp>
#include <core/features/world/time_of_day.hpp>
// Time of day fica inativo neste fixture (g_active = false): so precisa linkar.
namespace features::world::time_of_day { state current() { return {}; } }
static double lightning_test_seconds{};
#include "sky_scene.inc"
static void require(bool ok,const char* message) { if(!ok) {std::cerr<<message<<'\n';std::exit(1);} }
static void runtime_checks() {
    namespace cam=features::world::sky_camera;
    auto& s=features::world::g_scene;
    auto& cfg=settings::g_world.m_scene.skybox;
    std::array<std::uint8_t,0x110> descriptor{};
    std::array<std::uint8_t,0x70> mesh{};
    const auto d=reinterpret_cast<std::uintptr_t>(descriptor.data());
    const auto m=reinterpret_cast<std::uintptr_t>(mesh.data());
    draw_code=native_sky_draw;
    const auto target=PATTERN(patterns::draw_skybox_array);
    require(target==reinterpret_cast<std::uintptr_t>(draw_code.data()),"Resolve native entry before hook installation");
    // An installed jump replaces the entry signature. A new PATTERN call site
    // must now fail; it cannot share the successful cache from initialization.
    draw_code[0]=0xE9;std::fill(draw_code.begin()+1,draw_code.begin()+5,0);
    require(PATTERN(patterns::draw_skybox_array)==0,"Reproduce post-hook pattern lookup failure with actual PATTERN macro");
    const cam::frame original{1,0,0,17,0,1,0,23,0,0,1,-5};
    const std::array<float,3> original_color{.3f,.7f,.2f};
    std::uintptr_t binding=0x123;
    memory::safe_write(m+0x18,d);
    memory::safe_write(d+0x30,original);
    memory::safe_write(d+0xD0,reinterpret_cast<std::uintptr_t>(&binding));
    memory::safe_write(d+0xE8,original_color);
    cfg.animated_skybox.value=true;
    cfg.custom_color.value=false;
    cfg.anim_skybox_primary_color.value={128,64,255,255};
    cfg.anim_skybox_scale.value=2;
    cfg.anim_skybox_rotation_x.value=35;
    cfg.anim_skybox_rotation_y.value=-70;
    cfg.anim_skybox_rotation_z.value=25;
    cfg.anim_skybox_intensity.value=2;
    cfg.anim_skybox_stride.value=8;
    require(s.anim_stride()==1,"Legacy hidden memory value must not skip frames");
    s.m_custom_sky_material=0x456;s.m_animated_sky_material=0x456;
    for(int i=0;i<100;++i) {
        const auto state=s.on_sky_camera_pre(m,1,target);
        require(state.descriptor==d,"Active animated material must receive transform");
        require(memory::safe_read<cam::frame>(d+0x30)==cam::adjust_frame(original,2,35,-70,25),"Production transform wiring");
        s.on_draw_skybox_array_pre(m,1);
        require(binding==0x456,"Animated material bound");
        auto color=*memory::safe_read<std::array<float,3>>(d+0xE8);
        require(std::fabs(color[0]-256.f/255)<1e-6f && std::fabs(color[1]-128.f/255)<1e-6f && color[2]==2,"Primary tint applied without global color toggle");
        s.on_draw_skybox_array_post();s.on_sky_camera_post(state);
        require(binding==0x123 && memory::safe_read<cam::frame>(d+0x30)==original
            && memory::safe_read<std::array<float,3>>(d+0xE8)==original_color,"Every draw restores borrowed state without accumulation");
    }
    s.m_animated_sky_material=0x999;
    require(!s.on_sky_camera_pre(m,1,target).descriptor,"Stale material identity must not transform a different sky");
    cfg.animated_skybox.value=false;cfg.custom_skybox.value=true;
    s.on_draw_skybox_array_pre(m,1);
    require(memory::safe_read<std::array<float,3>>(d+0xE8)==std::array<float,3>{1,1,1},"Primary color must not tint static skies");
    s.on_draw_skybox_array_post();
    cfg.animated_skybox.value=true;s.m_animated_sky_material=0x456;
    draw_code[cam::descriptor_frame_load]=0;
    require(!s.on_sky_camera_pre(m,1,target).descriptor,"Native layout guard must fail closed");
    require(!s.on_sky_camera_pre(0,1,target).descriptor && !s.on_sky_camera_pre(m,4097,target).descriptor,"Invalid draw bounds rejected");
    require(!s.on_sky_camera_pre(m,1,0).descriptor,"Missing hook target rejected");
    require(memory::scans==2,"Render path must never rescan its own installed hook");
    s.reset_skybox_state();
    require(!s.m_custom_sky_material && !s.m_animated_sky_material && !s.m_camera_follow_material,"Lifecycle reset clears identities");
    const auto saved=config::to_json();
    cfg.anim_skybox_scale=1;cfg.anim_skybox_rotation_x=0;cfg.anim_skybox_rotation_y=0;
    cfg.anim_skybox_primary_color.value={255,255,255,255};
    require(config::from_json(saved),"Config reload");
    require(cfg.anim_skybox_scale.value==2 && cfg.anim_skybox_rotation_x.value==35 && cfg.anim_skybox_rotation_y.value==-70
        && cfg.anim_skybox_primary_color.value.r==128 && cfg.anim_skybox_rotation_z.value==25 && cfg.anim_skybox_intensity.value==2,"New controls persist in real profiles");
    // Find an event through real timing; test default and custom skies at its peak.
    namespace lightning=features::world::sky_lightning;
    auto& weather=settings::g_world.m_weather;
    weather.lightning.value=true;weather.lightning_interval.value=15;weather.lightning_intensity.value=1;
    float peak{};
    for(double t=0;t<15;t+=.001) {
        const auto flash=lightning::intensity_at(t,true,4,1);
        if(flash>peak) {peak=flash;lightning_test_seconds=t;}
    }
    require(peak>.4f,"Occasional lightning must produce a visible flash");
    cfg.animated_skybox.value=false;cfg.custom_skybox.value=false;cfg.custom_color.value=false;
    for(int i=0;i<50;++i) {
        s.on_draw_skybox_array_pre(m,1);
        require(memory::safe_read<std::array<float,3>>(d+0xE8)==lightning::tint(original_color,peak),"Lightning works with map sky alone");
        require(binding==0x123,"Lightning never replaces the sky material");
        s.on_draw_skybox_array_post();
        require(memory::safe_read<std::array<float,3>>(d+0xE8)==original_color,"Flash restores sky tint on every draw");
    }
    weather.lightning.value=false;s.on_draw_skybox_array_pre(m,1);
    require(memory::safe_read<std::array<float,3>>(d+0xE8)==original_color,"Disabling lightning removes its entire effect");
    s.on_draw_skybox_array_post();
    require(lightning::intensity_at(lightning_test_seconds,true,4,0)==0,"Zero intensity is neutral");
    require(std::fabs(lightning::intensity_at(lightning_test_seconds,true,4,2)-2*peak)<1e-6f,"Intensity scales the event");
    for(float frequency : {1.f,4.f,12.f,20.f,60.f}) {
        int events{};bool active=false;
        // Count primary flashes only; the second pulse is below 0.4 at intensity 1.
        for(int ms=0;ms<60000;++ms) {
            const bool next=lightning::intensity_at(ms/1000.0,true,frequency,1)>.4f;
            if(next && !active) ++events;
            active=next;
        }
        require(events==static_cast<int>(frequency),"Frequency matches events per minute");
    }
    require(lightning::intensity_at(NAN,true,4,1)==0,"Invalid time fails closed");
    require(std::isfinite(lightning::intensity_at(lightning_test_seconds,true,NAN,NAN)),"Malformed settings stay finite");
}

static void sun_color_checks() {
    auto& s=features::world::g_scene;
    auto& cfg=settings::g_world.m_scene.skybox;
    cfg.custom_color.value=true;cfg.animated_skybox.value=false;cfg.custom_skybox.value=false;
    cfg.sun_color.value={255,80,30,0}; // reproduce the old profile's invisible default
    cfg.cloud_color.value={60,90,180,45};
    constexpr const char* names[]{"materials/effects/glows/sun_disc_glow_001.vmat",
        "materials/effects/glows/sun_disc_glow_002.vmat","materials/effects/glows/sun_001.vmat",
        "MATERIALS\\EFFECTS\\GLOWS\\SUN_DISC_GLOW_004.VMAT_C",
        "materials/de_train/hr_train_s2/effects/sun_disc_glow_01_clouded.vmat",
        "materials/effects/clouds_001.vmat","materials/props/sunflower.vmat"};
    std::array<std::uint8_t,0x70*std::size(names)> meshes{};
    const auto base=reinterpret_cast<std::uintptr_t>(meshes.data());
    const xdraw::color original{200,210,220,137};
    for(std::size_t i=0;i<std::size(names);++i) {
        memory::safe_write(base+i*0x70+0x20,reinterpret_cast<std::uintptr_t>(names[i]));
        memory::safe_write(base+i*0x70+0x50,original);
    }
    s.on_draw_scene_object(base,static_cast<int>(std::size(names)));
    for(int i=0;i<5;++i) {
        const auto c=*memory::safe_read<xdraw::color>(base+i*0x70+0x50);
        require(c.r==255 && c.g==80 && c.b==30 && c.a==137,"Sun RGB must apply without hiding native opacity, including legacy alpha zero and current materials");
    }
    const auto cloud=*memory::safe_read<xdraw::color>(base+5*0x70+0x50);
    require(cloud.r==60 && cloud.a==45,"Cloud opacity remains independent");
    require(memory::safe_read<std::uint32_t>(base+6*0x70+0x50)==static_cast<std::uint32_t>(original),"Unrelated materials are not classified by a sun substring");
    cfg.sun_color.value={20,240,100,255};
    s.on_draw_scene_object(base,1);
    auto current=*memory::safe_read<xdraw::color>(base+0x50);
    require(current.r==20 && current.g==240 && current.a==137,"Cached material still uses live RGB settings");
    cfg.custom_color.value=false;
    memory::safe_write(base+0x50,original);s.on_draw_scene_object(base,1);
    require(memory::safe_read<std::uint32_t>(base+0x50)==static_cast<std::uint32_t>(original),"Disabled sky tint preserves the scene");
    cfg.animated_skybox.value=true;s.on_draw_scene_object(base,1);
    require(memory::safe_read<std::uint32_t>(base+0x50)==0,"Animated-sky suppression still applies when tint is off");
    cfg.animated_skybox.value=false;
}

static void world_render_checks() {
    auto& s=features::world::g_scene;
    auto& cfg=settings::g_world.m_scene;
    cfg.skybox.custom_color.value=false;
    cfg.skybox.custom_skybox.value=false;
    cfg.skybox.animated_skybox.value=false;
    cfg.world_setting.value=true;
    cfg.world_color.value={20,60,90,17};
    cfg.world_chams.value=false;
    std::array<std::uint8_t,0x40> object_data{};
    std::array<std::uint8_t,0x10> object_array{};
    std::array<std::uint8_t,0x20> queue{};
    std::array<std::uint8_t,0x20*5> records{};
    records.fill(0xA5);
    const auto original_records=records;
    const auto data=reinterpret_cast<std::uintptr_t>(object_data.data());
    const auto objects=reinterpret_cast<std::uintptr_t>(object_array.data());
    const auto buffer=reinterpret_cast<std::uintptr_t>(records.data());
    auto queue_pointer=reinterpret_cast<std::uintptr_t>(queue.data());
    addresses::globals::light_data_queue=reinterpret_cast<std::uintptr_t>(&queue_pointer);
    memory::safe_write(objects+8,data);
    memory::safe_write(data+4,2);
    memory::safe_write(data+0x30,std::uintptr_t{0x12340000}); // pointer, NOT a range index
    memory::safe_write(data+0x38,2);
    memory::safe_write(queue_pointer+0x18,buffer);
    memory::safe_write(queue_pointer+8,buffer+records.size());
    s.on_draw_scene_object_array(objects);
    auto expected=original_records;
    for(int i:{2,3}) { expected[i*0x20]=20;expected[i*0x20+1]=60;expected[i*0x20+2]=90; }
    require(records==expected,"World color reaches the native +0x38 aggregate range, preserves alpha and adjacent records");
    cfg.world_chams.value=true;cfg.world_chams_color.value={220,30,70,50};
    s.on_draw_scene_object_array(objects);
    for(int i:{2,3}) { expected[i*0x20]=220;expected[i*0x20+1]=30;expected[i*0x20+2]=70;expected[i*0x20+3]=255; }
    require(records==expected,"Aggregate chams color takes precedence over world tint");
    for(int index:{-1,4,0x7fffffff}) {
        memory::safe_write(data+0x38,index);
        s.on_draw_scene_object_array(objects);
        require(records==expected,"Invalid/uncommitted aggregate ranges never write neighboring memory");
    }
    memory::safe_write(data+0x38,2);
    cfg.world_setting.value=false;cfg.world_chams.value=false;
    s.on_draw_scene_object_array(objects);
    require(records==expected,"Disabled aggregate tint makes no writes");

    constexpr const char* names[]{"materials/world/test_wall.vmat","materials/props/test_glass.vmat"};
    constexpr const char* replacements[]{"amphs_flat_test","amphs_glow_test"};
    std::array<std::uint8_t,0x70*2> meshes{};
    const auto batch=reinterpret_cast<std::uintptr_t>(meshes.data());
    for(int i=0;i<2;++i) {
        memory::safe_write(batch+i*0x70+0x20,reinterpret_cast<std::uintptr_t>(names[i]));
        memory::safe_write(batch+i*0x70+0x28,std::uintptr_t{0x7777});
        memory::safe_write(batch+i*0x70+0x50,std::uint32_t{0xEEDDCCBB});
    }
    const auto original_meshes=meshes;
    cfg.world_chams.value=true;
    for(int frame=0;frame<500;++frame) {
        systems::materials::selected=reinterpret_cast<std::uintptr_t>(replacements[frame%2]);
        {
            features::world::primitive_scope restore(batch,2,true);
            require(restore.ready(),"Complete primitive snapshot");
            s.on_draw_scene_object(batch,2);
            require(memory::safe_read<std::uintptr_t>(batch+0x20)==systems::materials::selected
                && memory::safe_read<std::uintptr_t>(batch+0x28)==systems::materials::selected,
                "Both primitive material references switch consistently on every frame");
            require(memory::safe_read<std::uintptr_t>(batch+0x70+0x20)==reinterpret_cast<std::uintptr_t>(names[1]),
                "Glass is excluded from world material substitution");
            const auto outer=meshes;
            { features::world::primitive_scope nested(batch,2,true); memory::safe_write(batch+0x50,std::uint32_t{42}); }
            require(meshes==outer,"Nested draw restores its caller's state");
        }
        require(meshes==original_meshes,"No material or tint leaks into the next draw/frame");
    }
    { features::world::primitive_scope disabled(batch,2,false); require(!disabled.ready(),"Disabled effects skip snapshot work"); }
    cfg.world_chams.value=false;systems::materials::selected=0;
    addresses::globals::light_data_queue=0;
    std::cout<<"PASS: aggregate coverage, bounds, chams precedence and 500 repeated/nested material draws\n";
}

static xui::rect opener{};
static std::uintptr_t popup_id{};
static std::unordered_map<std::string,xui::rect> control_bounds;
static bool weather_menu{};
static void capture_opener(const char* name="##animsky_popup") {
    const auto& c=xui::ctx();const auto& w=c.windows.back();
    opener={std::floor(w.bounds.x+w.bounds.w-c.style.window_pad_x-22),
            std::floor(w.bounds.y+w.last_item.y+(w.last_item.h-22)*.5f),22,22};
    popup_id=xui::make_id(name);
}
static void capture_control(const char* label) {
    const auto& w=xui::ctx().windows.back();auto rect=w.last_item;
    rect.x+=w.bounds.x;rect.y+=w.bounds.y;control_bounds[label]=rect;
}
static void draw_menu() {
    if(weather_menu) {
        auto& weather=settings::g_world.m_weather;
#include "weather_menu.inc"
        return;
    }
    auto& scene=settings::g_world.m_scene;
#include "sky_menu.inc"
}
int main() {
    runtime_checks();
    sun_color_checks();
    world_render_checks();
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=600;desc.Height=520;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,600,520,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init");xdraw::set_viewport_size(600,520);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);
    require(font!=nullptr,"Font");
    features::world::g_scene.m_anim_skyboxes.push_back({"Abstract Vortex"});
    settings::g_world.m_scene.skybox.selected_anim_skybox.value=0;
    auto& c=xui::ctx();
    const auto frame=[&](float mx=0,float my=0,bool down=false,bool clicked=false,bool released=false) {
        const float clear[]{.035f,.04f,.05f,1};context->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame(true);xdraw::push_font(font);c.input={};
        c.input.mouse_x=mx;c.input.mouse_y=my;c.input.mouse_down=down;c.input.mouse_clicked=clicked;c.input.mouse_released=released;
        xui::begin();float x=20,y=20,w=300,h=470;
        if(xui::begin_window("Sky & light",x,y,w,h)) {draw_menu();xui::end_window();}
        xui::end();xdraw::pop_font();xdraw::end_frame();Sleep(16);
    };
    for(int i=0;i<20;++i)frame();
    frame(opener.x+11,opener.y+11,true,true);frame(opener.x+11,opener.y+11,false,false,true);
    for(int i=0;i<20;++i)frame();
    require(xui::overlays::is_open(popup_id),"Production popup opens");
    auto& cfg=settings::g_world.m_scene.skybox;
    const char* labels[]{"scale##animsky","rotation x##animsky","rotation y##animsky"};
    float* values[]{&cfg.anim_skybox_scale.value,&cfg.anim_skybox_rotation_x.value,&cfg.anim_skybox_rotation_y.value};
    for(int i=0;i<3;++i) {
        const auto r=control_bounds[labels[i]];
        require(r.w>100 && r.x>=0 && r.x+r.w<=600 && r.y>=0 && r.y+r.h<520,"Slider remains visible inside popup");
        float before=*values[i];frame(r.x+r.w*.7f,r.y+r.h-6,true,true);frame(0,0,false,false,true);
        require(*values[i]!=before,"Production slider responds to input");
    }
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback");
    context->CopyResource(readback.Get(),target.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map");
    std::ofstream raw("sky_controls.rgba",std::ios::binary);
    for(int y=0;y<520;++y)raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,600*4);
    context->Unmap(readback.Get(),0);
    raw.close();
    xui::overlays::close_all();for(int i=0;i<20;++i)frame();
    weather_menu=true;control_bounds.clear();
    auto& weather=settings::g_world.m_weather;
    weather.migrate_controls();weather.migrate_selection();
    weather.enabled.value=true;for(auto& flag:weather.effects.values)flag=false;
    weather.effects[7]=weather.effects[8]=true;weather.editing_effect=8;
    weather.per_effect[8].quantity=280;weather.per_effect[8].speed=.3f;weather.per_effect[8].size=1.8f;
    for(int i=0;i<20;++i)frame();
    frame(opener.x+11,opener.y+11,true,true);frame(opener.x+11,opener.y+11,false,false,true);
    for(int i=0;i<20;++i)frame();
    require(xui::overlays::is_open(popup_id),"Per-effect popup opens");
    for(const auto* label : {"quantity","speed","size##weather"}) {
        const auto r=control_bounds[label];
        require(r.w>100 && r.x+r.w<=600 && r.y+r.h<520,"All per-effect sliders remain visible");
    }
    weather.editing_effect=7;frame();
    const auto size_bounds=control_bounds["size##weather"];
    frame(size_bounds.x+size_bounds.w*.6f,size_bounds.y+size_bounds.h-6,true,true);frame(0,0,false,false,true);
    require(weather.per_effect[7].size.value!=1 && weather.per_effect[8].size.value==1.8f,"Editing a second effect leaves the first untouched");
    weather.per_effect[7].quantity=15;weather.per_effect[7].speed=.8f;frame();
    context->CopyResource(readback.Get(),target.Get());
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Weather readback");
    std::ofstream weather_raw("weather_controls.rgba",std::ios::binary);
    for(int y=0;y<520;++y)weather_raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,600*4);
    context->Unmap(readback.Get(),0);
    std::cout<<"PASS: native sky layout, transforms/restoration, lightning frequency/intensity/isolation, profile roundtrip and independent effect popup input/render\n";
}
