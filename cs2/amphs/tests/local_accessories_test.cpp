#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/misc/local_accessories.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>
#include <limits>

static void require(bool ok, const char* message) { if (!ok) { std::cerr << message << '\n'; std::exit(1); } }
namespace systems {
struct snapshot { std::uintptr_t pawn{0x10000}; bool is_alive{true}; int team{3}; };
struct { snapshot value; bool cinematic{}; snapshot get()const{return value;} bool is_in_cinematic()const{return cinematic;} } g_local;
struct { bool camera{true}; bool has_camera()const{return camera;} } g_view;
}
namespace boundary {
struct prop {std::uintptr_t owner; std::string model; features::misc::client_props::transform xf;};
std::unordered_map<std::uint32_t, prop> props;
std::uint32_t parent=0x8001, next=0xc000;
int spawns{}, removes{};
bool fail_spawn{}, fail_place{};
std::string model="agents/models/ctm_sas/ctm_sas.vmdl";
}
namespace features::misc::client_props {
std::uint32_t full_handle(std::uintptr_t p){return p==systems::g_local.value.pawn ? boundary::parent : invalid_handle;}
std::uintptr_t resolve(std::uint32_t h){if(h==boundary::parent)return systems::g_local.value.pawn;return boundary::props.contains(h)?h:0;}
std::string model_name(std::uintptr_t){return boundary::model;}
void remove(std::uint32_t& h){boundary::removes+=int(boundary::props.erase(h));h=invalid_handle;}
std::uint32_t spawn(std::uintptr_t p,const char* m,const char* a){
    require(std::string(a)=="clip_limit","native head attachment required");++boundary::spawns;
    if(boundary::fail_spawn)return invalid_handle;
    auto h=++boundary::next;boundary::props[h]={p,m,{}};return h;
}
bool place(std::uintptr_t p,std::uintptr_t owner,const char*,const transform& t){
    require(boundary::props.contains(static_cast<std::uint32_t>(p)),"cannot touch retired/recycled entity");
    if(boundary::fail_place)return false;
    auto& prop=boundary::props.at(static_cast<std::uint32_t>(p));require(prop.owner==owner,"must follow local pawn");prop.xf=t;return true;
}
}
#include "local_accessories_impl.inc"

static std::unordered_map<std::string,xui::rect> rows,gears;
static std::unordered_map<std::string,std::uintptr_t> ids;
static void capture(const char* label){
    const auto& c=xui::ctx();const auto& w=c.windows.back();auto r=w.last_item;r.x+=w.bounds.x;r.y+=w.bounds.y;rows[label]=r;
    gears[label]={std::floor(w.bounds.x+w.bounds.w-c.style.window_pad_x-22),std::floor(r.y+(r.h-22)*.5f),22,22};
    if(std::string(label)=="hat"){ids["hat_fit"]=xui::make_id("##local_hat_fit");ids["hat_combo"]=xui::make_id("hat##local_accessories");}
    if(std::string(label)=="eyewear")ids["eyewear_fit"]=xui::make_id("##local_eyewear_fit");
}
static void draw_card(){auto& esp=settings::g_esp;
#include "local_accessories_ui.inc"
}

int main(){
    using namespace features::misc;
    auto& cfg=settings::g_esp.m_local_accessories;
    require(!cfg.enabled.value && cfg.hat.value==0 && cfg.hat_fit.height.value==5.f && cfg.eyewear_fit.height.value==1.5f,"safe defaults");
    cfg.enabled.value=cfg.enabled.armed=true;cfg.hat=2;cfg.eyewear=1;settings::g_misc.m_camera.thirdperson.value=true;
    local_accessories feature;feature.on_frame_stage_notify();require(boundary::props.size()==2,"create both accessories");
    for(int i=0;i<100;++i)feature.on_frame_stage_notify();require(boundary::spawns==2,"steady frames must reuse props");
    cfg.hat_fit.height=8;cfg.hat_fit.scale=1.4f;feature.on_frame_stage_notify();require(boundary::spawns==2,"live fit must not respawn");
    for(const auto& [id,p]:boundary::props)if(p.model.find("top_hat")!=std::string::npos)require(std::abs(p.xf.pos[0]-1.f)<1e-5f && p.xf.scale==1.4f,"native attachment offset and scale");
    auto xf=local_accessory_detail::placement(cfg.hat_fit);
    // q_head * q_correction = -identity; neutral hats are upright, not sideways.
    const auto x=.5f*xf.quat[3]-.5f*xf.quat[0]+.5f*xf.quat[2]-.5f*xf.quat[1];
    require(std::abs(x)<1e-5f && xf.quat[0]==.5f && xf.quat[1]==.5f && xf.quat[2]==.5f && xf.quat[3]==.5f,"neutral orientation correction");
    cfg.hat_fit.scale=std::numeric_limits<float>::quiet_NaN();cfg.hat_fit.yaw=std::numeric_limits<float>::infinity();
    xf=local_accessory_detail::placement(cfg.hat_fit);require(xf.scale==1.f && std::isfinite(xf.quat[0]),"invalid config cannot reach engine");cfg.hat_fit.scale=1.4f;cfg.hat_fit.yaw=0;
    cfg.hat=3;feature.on_frame_stage_notify();require(boundary::props.size()==2 && boundary::spawns==3,"replace only selected accessory");
    cfg.eyewear=0;feature.on_frame_stage_notify();require(boundary::props.size()==1,"none removes eyewear");
    settings::g_misc.m_camera.thirdperson.value=false;feature.on_frame_stage_notify();require(boundary::props.empty(),"first person removes props");
    settings::g_misc.m_camera.thirdperson.value=true;feature.on_frame_stage_notify();require(boundary::props.size()==1,"third person restores selection");
    ++boundary::parent;feature.on_frame_stage_notify();require(boundary::props.size()==1,"respawn serial change removes old props");
    boundary::model="agents/models/tm_phoenix/tm_phoenix.vmdl";int old=boundary::spawns;feature.on_frame_stage_notify();require(boundary::spawns==old+1 && boundary::props.size()==1,"model change reattaches");
    boundary::props.clear();feature.on_frame_stage_notify();require(boundary::props.empty(),"missing prop respects retry interval");
    feature.on_level_shutdown();boundary::fail_spawn=true;old=boundary::spawns;
    for(int i=0;i<100;++i)feature.on_frame_stage_notify();require(boundary::spawns==old+1 && boundary::props.empty(),"failed spawns are bounded");
    feature.on_level_shutdown();boundary::fail_spawn=false;boundary::fail_place=true;feature.on_frame_stage_notify();require(boundary::props.empty(),"failed attachment cannot leave floating prop");
    old=boundary::spawns;feature.on_frame_stage_notify();require(boundary::spawns==old,"failed attachment retry bounded");
    feature.on_level_shutdown();boundary::fail_place=false;feature.on_frame_stage_notify();
    systems::g_local.value.is_alive=false;feature.on_frame_stage_notify();require(boundary::props.empty(),"death removes props");systems::g_local.value.is_alive=true;
    feature.on_frame_stage_notify();systems::g_view.camera=false;feature.on_frame_stage_notify();require(boundary::props.empty(),"camera loss removes props");systems::g_view.camera=true;
    feature.on_frame_stage_notify();systems::g_local.cinematic=true;feature.on_frame_stage_notify();require(boundary::props.empty(),"cinematic removes props");systems::g_local.cinematic=false;
    feature.on_frame_stage_notify();feature.on_level_shutdown();require(boundary::props.empty(),"map shutdown releases props");
    cfg.hat=4;cfg.eyewear=2;cfg.hat_fit.forward=3.5f;cfg.eyewear_fit.scale=.75f;
    const auto saved=config::to_json();cfg.hat=0;cfg.hat_fit.forward=0;cfg.eyewear_fit.scale=2;
    require(config::from_json(saved) && cfg.hat.value==4 && cfg.eyewear.value==2 && cfg.hat_fit.forward.value==3.5f && cfg.eyewear_fit.scale.value==.75f,"real config roundtrip");
    require(settings::g_misc.m_chicken.hat.value==0,"player settings must not change chicken");

    using Microsoft::WRL::ComPtr;CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=700;desc.Height=560;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"target");require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"rtv");context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,700,560,0,1};context->RSSetViewports(1,&vp);require(xdraw::initialize(device.Get(),context.Get()),"xdraw");xdraw::set_viewport_size(700,560);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font!=nullptr,"font");auto& c=xui::ctx();
    auto frame=[&](float mx=0,float my=0,bool click=false){
        float clear[]{.035f,.04f,.055f,1};context->ClearRenderTargetView(rtv.Get(),clear);xdraw::begin_frame(true);xdraw::push_font(font);c.input={};
        const auto position=MAKELPARAM(static_cast<int>(mx),static_cast<int>(my));
        xui::wndproc(WM_MOUSEMOVE,0,position);xui::wndproc(click?WM_LBUTTONDOWN:WM_LBUTTONUP,click?MK_LBUTTON:0,position);
        xui::begin();float wx=20,wy=20,ww=310,wh=480;if(xui::begin_window("Visuals / Local",wx,wy,ww,wh)){draw_card();xui::end_window();}xui::end();xdraw::pop_font();xdraw::end_frame();
    };
    for(int i=0;i<30;++i){frame();Sleep(16);}
    require(rows["eyewear"].y+rows["eyewear"].h<500,"card fits window");
    cfg.enabled.value=cfg.enabled.armed=false;frame();auto r=rows["enabled"];
    frame(r.x+6,r.y+r.h*.5f,true);require(cfg.enabled.value,"actual enable click");frame();
    auto g=gears["hat"];require(rows["hat"].x+rows["hat"].w<g.x,"combo leaves room for fit capsule");
    frame(g.x+11,g.y+11,true);require(xui::overlays::is_open(ids["hat_fit"]),"hat fit capsule opens independently");
    require(!xui::overlays::is_open(ids["hat_combo"]),"fit capsule cannot open combo");
    for(int i=0;i<80;++i){frame();Sleep(16);}
    r=rows["size"];const auto old_eye_scale=cfg.eyewear_fit.scale.value;
    frame(r.x+r.w*.9f,r.y+r.h-3,true);frame();
    require(cfg.hat_fit.scale.value>2.f && cfg.eyewear_fit.scale.value==old_eye_scale,"hat size drag changes only hat");
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"readback");context->CopyResource(readback.Get(),target.Get());D3D11_MAPPED_SUBRESOURCE pixels{};require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&pixels)),"map");
    std::ofstream rgba("local_accessories.rgba",std::ios::binary);for(int y=0;y<560;++y)rgba.write(static_cast<const char*>(pixels.pData)+y*pixels.RowPitch,700*4);context->Unmap(readback.Get(),0);
    std::cout<<"PASS: production lifecycle, attachment transform, bounded failures, real config roundtrip, chicken isolation, actual menu capsule interaction and WARP render\n";
}
