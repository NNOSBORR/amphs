#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/features/movement/recorder.hpp>
#include <utilities/movement_cloud/movement_cloud.hpp>
#include <fstream>
#include <iostream>
#define private public
#include <core/rendering/rendering.hpp>
#undef private
#include "record_theme.inc"
#define AMPHS_RECORD_UI_TEST
#include "../project/core/rendering/impl/menu/menu.movement_record.cpp"
// Compile the production toast draw path; AMPHS_PREVIEW disables sound output.
#include "../project/core/features/movement/impl/recorder_feedback.cpp"
namespace rendering { void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){} void draw_capsule_icon(xdraw::draw_list&,float,float,float,float,xdraw::color,float){} }
static void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
namespace fixture {
namespace rec=features::movement::recorder;
std::uintptr_t popup_id{};
rec::snapshot state;
movement_cloud::snapshot cloud;
std::shared_ptr<rec::route> sample;
int local_refresh{},remote_refresh{},loads{},uploads{},publications{},local_saves{},records{},plays{},stops{},cancels{};
int last_load{},last_visibility{};bool uploaded_public{},visibility_public{},import_ok=true;
std::uint64_t next_request{},last_request{};int pending_remote{};
std::string uploaded_route,uploaded_local_id;
movement_cloud::scope last_scope{};
std::string pending, recorded_name;
}
namespace features::movement::recorder {
snapshot inspect(){return fixture::state;}
void request_record(std::string value){++fixture::records;fixture::recorded_name=std::move(value);fixture::state.stage=activity::pending;fixture::state.status="Waiting for movement command";fixture::state.captured_count=0;fixture::state.elapsed_seconds=0;}
void request_play(){++fixture::plays;}
void request_cancel(){++fixture::cancels;if(fixture::state.state==mode::playing){fixture::state.state=mode::idle;fixture::state.stage=activity::idle;fixture::state.status="Movement cancelled";}}
void request_stop(){++fixture::stops;fixture::state.stage=fixture::state.state==mode::recording?activity::saving:activity::idle;fixture::state.state=mode::idle;fixture::state.status=fixture::state.stage==activity::saving?"Writing recording to local library":"Stopped";}
bool select(const std::string& id){if(id!=fixture::sample->id)return false;fixture::state.selected=fixture::sample;fixture::state.stage=activity::idle;fixture::state.status="Route loaded";return true;}
bool save_selected(const std::string&){++fixture::local_saves;return true;}
bool delete_local(const std::string&){return true;}
bool import_route(const std::string&,const std::string& name){if(fixture::import_ok){auto imported=std::make_shared<route>(*fixture::sample);imported->id="imported-"+std::to_string(fixture::last_load);imported->name=name;fixture::state.selected=imported;fixture::state.library.push_back({imported->id,name,imported->map,2,128});}return fixture::import_ok;}
std::string export_selected(){return "fixture-recording";}
namespace pose_share {std::string export_pose(const std::string&){return {};}bool import_pose(const std::string&,const std::string&){return false;}}
void refresh_library(){++fixture::local_refresh;}
}
namespace movement_cloud {
snapshot get_snapshot(){return fixture::cloud;}
void refresh(scope which,std::string,int){++fixture::remote_refresh;fixture::last_scope=which;}
std::uint64_t load(int id){if(fixture::cloud.busy)return 0;++fixture::loads;fixture::last_load=id;fixture::cloud.busy=true;return fixture::last_request=++fixture::next_request;}
bool take_pending(std::string& value){if(fixture::pending.empty())return false;value=std::move(fixture::pending);fixture::pending.clear();return true;}
bool take_pending(std::string& value,int& remote){remote=fixture::pending_remote;return take_pending(value);}
bool take_pending(std::string& value,int& remote,std::string& pose){pose.clear();return take_pending(value,remote);}
std::uint64_t upload(std::string,std::string,float,std::string payload,bool is_public,int,std::string){if(fixture::cloud.busy)return 0;++fixture::uploads;fixture::uploaded_public=is_public;fixture::uploaded_route=std::move(payload);fixture::uploaded_local_id=nlohmann::json::parse(fixture::uploaded_route)["id"].get<std::string>();fixture::cloud.busy=true;return fixture::last_request=++fixture::next_request;}
void visibility(int id,bool is_public){++fixture::publications;fixture::last_visibility=id;fixture::visibility_public=is_public;}
void remove(int){}
}
int main(int argc,char** argv){
    using Microsoft::WRL::ComPtr;namespace ui=rendering::record_ui;namespace rec=features::movement::recorder;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP initialization");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=620;desc.Height=500;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,620,500,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw");xdraw::set_viewport_size(620,500);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font!=nullptr,"Font");
    auto& c=xui::ctx();rendering::menu menu;menu.m_x=menu.m_y=10;menu.m_body_x=menu.m_body_y=30;menu.m_body_w=560;menu.m_body_h=420;
    config::initialize();
    settings::g_movement.m_recorder.enabled.value=settings::g_movement.m_recorder.enabled.armed=true;
    menu.apply_theme_preset(0);menu.sync_theme_style();
    xui::search::set_probe([](const xui::search::probe_item& item){if(const auto* w=xui::layout::current_window();w && w->is_popup){rendering::record_ui::bounds[std::string(item.label)]=item.r;fixture::popup_id=xui::ctx().id_stack.back();}if(item.k==xui::search::kind::combo){if(item.label=="Library")rendering::record_ui::bounds["Library selector"]=item.r;else if(item.label=="Rotation")rendering::record_ui::bounds["Rotation selector"]=item.r;}else if(item.label=="Only nearby" || item.label=="Display distance" || item.label=="Start area")rendering::record_ui::bounds[std::string(item.label)]=item.r;});
    fixture::state.status="Ready to record";
    const float clear[]{.03f,.035f,.047f,1};
    const auto frame=[&](float mx=0,float my=0,bool clicked=false,bool released=false,int scroll=0,bool menu_visible=true){
        context->ClearRenderTargetView(rtv.Get(),clear);xdraw::begin_frame(true);xdraw::push_font(font);c.input={};
        const auto pointer=MAKELPARAM(static_cast<short>(mx),static_cast<short>(my));
        xui::wndproc(WM_MOUSEMOVE,clicked?MK_LBUTTON:0,pointer);
        if(clicked)xui::wndproc(WM_LBUTTONDOWN,MK_LBUTTON,pointer);
        if(released)xui::wndproc(WM_LBUTTONUP,0,pointer);
        if(scroll)xui::wndproc(WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<short>(scroll*WHEEL_DELTA)),pointer);
        xui::begin();c.input.prev_mouse_x=mx;c.input.prev_mouse_y=my;ui::bounds.clear();
        if(menu_visible) {
            float x=10,y=10,w=600,h=480;if(xui::begin_window("Movement Record",x,y,w,h)){menu.draw_movement_record(0);xui::end_window();}
        } else {
            auto& scene=xdraw::get();scene.rect_filled_gradient(0,0,620,500,{118,145,164,255},{118,145,164,255},{48,57,67,255},{48,57,67,255});
            scene.text(20,24,"Menu closed / simulated background",{245,245,245,255});
        }
        xui::end();rec::feedback::draw(xdraw::get(xdraw::layer::top));xdraw::pop_font();xdraw::end_frame();Sleep(16);
    };
    const auto settle=[&](){for(int i=0;i<20;++i)frame();};
    const auto save_image=[&](const char* name){
        auto staging=desc;staging.BindFlags=0;staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        require(SUCCEEDED(device->CreateTexture2D(&staging,nullptr,&readback)),"Readback");context->CopyResource(readback.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Readback map");
        std::ofstream file(name,std::ios::binary);for(int y=0;y<500;++y)file.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,620*4);
        context->Unmap(readback.Get(),0);readback.Reset();
    };
    const auto render_feedback=[&](){
        rec::feedback::emit(rec::feedback::kind::started,"Window pixel surf");
        rec::feedback::emit(rec::feedback::kind::stopped,"Saving route to local library");
        rec::feedback::emit(rec::feedback::kind::saved,"Window pixel surf");
        rec::feedback::emit(rec::feedback::kind::error,"A long recording error is clipped safely inside the popup without overflowing the screen or covering neighboring notices with extra text");
        frame();save_image("movement_record_feedback_menu.rgba");
        frame(0,0,false,false,0,false);save_image("movement_record_feedback_no_menu.rgba");
        xdraw::push_font(font);xdraw::draw_list toast_geometry;rec::feedback::draw(toast_geometry);xdraw::pop_font();
        require(!toast_geometry.vertices.empty(),"Production feedback renders independently of the menu");
        for(const auto& vertex:toast_geometry.vertices)
            require(vertex.pos[0]>=0 && vertex.pos[1]>=0 && vertex.pos[0]<=620 && vertex.pos[1]<=500,"Feedback including long errors stays inside the viewport");
        // Advance only fixture timestamps; do not sleep through toast lifetimes.
        const auto expire_feedback=[&](){
            for(auto& toast:rec::feedback::notices)toast.created-=std::chrono::seconds(6);
            frame(0,0,false,false,0,false);
        };
        expire_feedback();
        rec::feedback::emit(rec::feedback::kind::error,"Old failed playback attempt",rec::feedback::context::playback);
        rec::feedback::clear_playback();
        rec::feedback::emit(rec::feedback::kind::playback_complete,"Window pixel surf",rec::feedback::context::playback);
        frame(0,0,false,false,0,false);save_image("movement_record_feedback_replay_complete.rgba");
        require(rec::feedback::count==1 && rec::feedback::notices[0].event==rec::feedback::kind::playback_complete,
            "Successful replay shows completion without a stale playback error");
        expire_feedback();
        rec::feedback::emit(rec::feedback::kind::error,"Could not save recording to disk");
        rec::feedback::emit(rec::feedback::kind::error,"Old failed playback attempt",rec::feedback::context::playback);
        rec::feedback::clear_playback();
        rec::feedback::emit(rec::feedback::kind::notice,"Playback stopped because the menu opened",rec::feedback::context::playback);
        frame(0,0,false,false,0,false);save_image("movement_record_feedback_notice.rgba");
        require(rec::feedback::count==2 && rec::feedback::notices[0].subject==rec::feedback::context::general,
            "Playback notice preserves unrelated recording save errors");
        rec::feedback::shutdown();
        std::cout<<"PASS: production feedback WARP render with menu open/closed, four event types and long error clipped to viewport; AMPHS_PREVIEW suppresses audio\n";
    };
    if(argc>1 && std::string_view(argv[1])=="--feedback-only"){render_feedback();return 0;}
    const auto click=[&](const char* label){
        const auto fixed=std::string_view(label)=="Cancel movement" || std::string_view(label)=="Recorder options" || std::string_view(label)=="Record" || std::string_view(label)=="Recording..." || std::string_view(label)=="Stop" || std::string_view(label)=="Run route";
        for(int i=0;i<30;++i){
            require(ui::bounds.contains(label),(std::string("Control missing: ")+label).c_str());const auto r=ui::bounds.at(label);
            const auto details=ui::bounds.contains("Details viewport")?ui::bounds.at("Details viewport"):xui::rect{230,30,360,420};
            const bool in_details=ui::bounds.contains("Details viewport") && r.x>=details.x && !fixed;
            const float top=in_details?details.y:35,bottom=in_details?details.bottom():448;
            if(r.y>=top && r.bottom()<=bottom){frame(r.center_x(),r.center_y(),true);frame(r.center_x(),r.center_y(),false,true);return;}
            frame(r.center_x(),in_details?details.center_y():220,false,false,r.y<top?1:-1);settle();
        }
        require(false,(std::string("Cannot scroll to control: ")+label).c_str());
    };
    const auto choose_library=[&](int source){
        const auto selector=ui::bounds.at("Library selector");
        frame(selector.center_x(),selector.bottom()-c.style.combo_h*.5f,true);
        frame(selector.center_x(),selector.bottom()-c.style.combo_h*.5f,false,true);settle();
        const float y=selector.bottom()+4+c.style.window_pad_y*.5f+(source+.5f)*c.style.combo_item_h;
        frame(selector.center_x(),y,true);frame(selector.center_x(),y,false,true);settle();
        require(ui::source==source,"Library combo selection");
    };
    settle();require(fixture::local_refresh==1,"Local library refresh initializes once");save_image("movement_record_empty.rgba");
    {
        std::ifstream input("movement_record_empty.rgba",std::ios::binary);
        std::vector<unsigned char> pixels(620*500*4);input.read(reinterpret_cast<char*>(pixels.data()),pixels.size());
        const auto light=[&](int x,int y){const auto off=(y*620+x)*4;return (pixels[off]+pixels[off+1]+pixels[off+2])/3;};
        const auto bordered=[&](xui::rect r){
            const int x=static_cast<int>(r.center_x()),y=static_cast<int>(r.y);
            const int edge=std::max({light(x,y-1),light(x,y),light(x,y+1)}),inside=light(x,y+3);
            require(edge>inside+20,"Interactive control has a visible thin border");
            require(light(x,y+3)<edge-15,"Control border does not become a thick band");
        };
        bordered(ui::bounds.at("Record"));bordered(ui::bounds.at("Untitled route"));bordered(ui::bounds.at("Search movements"));
        auto combo=ui::bounds.at("Library selector");combo.y=combo.bottom()-c.style.combo_h;combo.h=c.style.combo_h;bordered(combo);
        require(c.style.button_border.a==0 && c.style.text_input_border.a==0 && c.style.combo_border.a==0,
            "Control borders are scoped and do not alter the global menu theme");
    }
    auto& options=settings::g_movement.m_recorder;
    if(argc>1 && std::string_view(argv[1])=="--popup-scroll-only") {
        options.path.value=options.path.armed=true;
        options.ghost.value=options.ghost.armed=true;
        options.ghost_trail.value=8;
        click("Recorder options");settle();settle();
        const auto popup=[&](){
            auto* ov=dynamic_cast<xui::popup_overlay*>(xui::overlays::find(fixture::popup_id));
            require(ov!=nullptr,"Recorder popup has stable identity");return ov->get_popup();
        };
        auto r=popup();
        require(r.x>=0 && r.y>=0 && r.right()<=620 && r.bottom()<=500,"Popup fits small viewport");
        require(ui::bounds.at("Stop on attack").bottom()>r.bottom(),"Expanded recorder options overflow the viewport");
        save_image("movement_record_popup_top.rgba");
        frame(r.center_x(),r.center_y(),false,false,-30);settle();settle();
        auto last=ui::bounds.at("Stop on attack");
        require(last.y>=r.y && last.bottom()<=r.bottom(),"Mouse wheel reaches final popup option");
        require(ui::bounds.at("Trail spacing").y>=r.y,"Options below Ghost trail become visible");
        const bool before=options.stop_on_attack.value;
        frame(last.center_x(),last.center_y(),true);frame(last.center_x(),last.center_y(),false,true);
        require(options.stop_on_attack.value!=before,"Final option can be clicked after scrolling");
        save_image("movement_record_popup_bottom.rgba");
        const auto bottom_scroll=c.child_scroll_cache.at(fixture::popup_id).scroll;
        frame(1,1,false,false,10);settle();
        require(std::abs(c.child_scroll_cache.at(fixture::popup_id).scroll-bottom_scroll)<1,"Wheel outside popup leaves it in place");
        // Drag the visible thumb from bottom to top, then top to bottom.
        const float sx=r.right()-11;
        frame(sx,r.bottom()-12,true);frame(sx,r.y+8);frame(sx,r.y+8,false,true);settle();
        require(c.child_scroll_cache.at(fixture::popup_id).scroll<1,"Scrollbar drag reaches top");
        auto first=ui::bounds.at("Start marker in world");
        require(first.y>=r.y && first.bottom()<=r.bottom(),"First option remains reachable");
        // A nested material selector must own its wheel input.
        auto material=ui::bounds.at("Ghost material");
        const float my=material.bottom()-c.style.combo_h*.5f;
        frame(material.center_x(),my,true);frame(material.center_x(),my,false,true);settle();settle();
        require(xui::overlays::has_any_except(fixture::popup_id),"Material selector opens inside popup");
        frame(material.center_x(),material.bottom()+40,false,false,-2);settle();
        require(c.child_scroll_cache.at(fixture::popup_id).scroll<1,"Nested selector does not scroll parent");
        frame(r.x+15,r.y+15,true);frame(r.x+15,r.y+15,false,true);settle();settle();
        require(!xui::overlays::has_any_except(fixture::popup_id),"Nested selector closes without losing parent");
        frame(sx,r.y+12,true);frame(sx,r.bottom()-8);frame(sx,r.bottom()-8,false,true);settle();
        last=ui::bounds.at("Stop on attack");
        require(last.y>=r.y && last.bottom()<=r.bottom(),"Scrollbar drag reaches bottom");
        // Resize and collapse optional sections while scrolled; no blank stale offset.
        options.path.value=options.path.armed=false;
        options.ghost.value=options.ghost.armed=false;
        settle();settle();
        require(c.child_scroll_cache.at(fixture::popup_id).scroll<1,"Shorter popup resets stale scroll");
        require(ui::bounds.at("Stop on attack").bottom()<=popup().bottom(),"Collapsed popup keeps last control visible");
        xui::overlays::close_all();settle();settle();
        require(!xui::overlays::has_any(),"Popup closes cleanly after scrolling");
        options.path.value=options.path.armed=true;options.ghost.value=options.ghost.armed=true;
        desc.Height=300;rtv.Reset();target.Reset();
        require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Small target");
        require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"Small RTV");
        context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        vp.Height=300;context->RSSetViewports(1,&vp);
        xdraw::set_viewport_size(620,300);
        click("Recorder options");settle();settle();r=popup();
        require(r.y>=8 && r.bottom()<=292,"Popup follows reduced viewport height");
        frame(r.center_x(),r.center_y(),false,false,-30);settle();settle();
        last=ui::bounds.at("Stop on attack");
        require(last.y>=r.y && last.bottom()<=r.bottom(),"Final option reachable in reduced viewport");
        std::cout<<"PASS: recorder popup wheel, scrollbar drag, final control click, nested selector ownership, dynamic content, reopen and small viewport\n";
        return 0;
    }

    require(std::find(xui::binds::all().begin(),xui::binds::all().end(),&options.play)!=xui::binds::all().end(),"Nearest-route binding remains registered");
    require(std::find(xui::binds::all().begin(),xui::binds::all().end(),&options.camera)!=xui::binds::all().end(),"Rotation setting remains registered for persistence");
    const auto open_action_bind=[&](const char* label,bool right_click=false){
        const auto button=ui::bounds.at(std::string(label)+(right_click?"":" bind"));
        const auto pointer=MAKELPARAM(static_cast<short>(button.center_x()),static_cast<short>(button.center_y()));
        if(right_click) {
            xui::wndproc(WM_RBUTTONDOWN,MK_RBUTTON,pointer);frame(button.center_x(),button.center_y());
            xui::wndproc(WM_RBUTTONUP,0,pointer);frame(button.center_x(),button.center_y());
        } else {frame(button.center_x(),button.center_y(),true);frame(button.center_x(),button.center_y(),false,true);}
        settle();settle();
        require(xui::overlays::has_any(),"Visible dots button or right-click opens a bind popup");
        require(fixture::records==0 && fixture::plays==0 && fixture::stops==0 && fixture::cancels==0,"Editing a bind never executes a transport action");
        return xui::rect{std::clamp(button.center_x(),8.f,352.f),std::clamp(button.center_y(),8.f,378.f),260.f,114.f};
    };
    const auto assign_action_key=[&](const xui::rect& popup,xui::setting& setting,int key){
        frame(popup.center_x(),popup.y+54,true);frame(popup.center_x(),popup.y+54,false,true);
        require(xui::binds::listening_id()==reinterpret_cast<std::uintptr_t>(&setting),"Popup listens to the original action setting");
        xui::wndproc(WM_KEYDOWN,key,0);frame();xui::wndproc(WM_KEYUP,key,0);frame();
        require(setting.bind.key==(key==VK_ESCAPE?0:key) && xui::binds::listening_id()==xui::null_id,"Queued keyboard assigns or clears only the intended action");
        require(!setting.value && !setting.armed && setting.bind.mode==xui::bind_mode::hold_on,"Action binding stays unarmed and cannot become a toggle");
    };
    const auto close_action_bind=[&](){frame(5,5,true);frame(5,5,false,true);settle();require(!xui::overlays::has_any(),"Click outside closes bind editor");};
    auto popup=open_action_bind("Record");assign_action_key(popup,options.record,VK_F4);save_image("movement_record_record_bind.rgba");close_action_bind();
    popup=open_action_bind("Stop");assign_action_key(popup,options.stop,VK_F5);close_action_bind();
    popup=open_action_bind("Run route");assign_action_key(popup,options.play,VK_F9);
    assign_action_key(popup,options.play,VK_ESCAPE);assign_action_key(popup,options.play,VK_F9);save_image("movement_record_play_bind.rgba");close_action_bind();
    popup=open_action_bind("Run route",true);assign_action_key(popup,options.play,VK_F9);close_action_bind();
    popup=open_action_bind("Cancel movement");assign_action_key(popup,options.cancel,VK_F10);close_action_bind();
    require(options.record.bind.key==VK_F4 && options.stop.bind.key==VK_F5 && options.play.bind.key==VK_F9 && options.cancel.bind.key==VK_F10,"Record/Stop/Run/Cancel bindings remain independent");
    require(!xui::overlays::has_any() && ui::bounds.contains("Only nearby") && ui::bounds.contains("Display distance"),"Main Library shows nearby filter and display distance without opening a popup");
    auto nearby=ui::bounds.at("Only nearby");frame(nearby.x+15,nearby.center_y(),true);frame(nearby.x+15,nearby.center_y(),false,true);settle();
    require(options.only_nearby.value && ui::bounds.contains("Display distance"),"Only nearby is editable in the main Library");
    const auto radius=ui::bounds.at("Display distance");frame(radius.x+radius.w*.4f,radius.bottom()-3,true);frame(radius.x+radius.w*.4f,radius.bottom()-3,false,true);settle();
    require(static_cast<float>(options.nearby_radius)>1000.f && static_cast<float>(options.nearby_radius)<2200.f,"Queued pointer changes nearby radius");
    const float saved_radius=options.nearby_radius;
    require(ui::bounds.contains("Start area"),"Start area is a separate visible control");
    const auto start_area=ui::bounds.at("Start area");frame(start_area.x+start_area.w*.75f,start_area.bottom()-3,true);frame(start_area.x+start_area.w*.75f,start_area.bottom()-3,false,true);settle();
    const float saved_start_radius=options.start_radius;
    require(saved_start_radius>90.f && saved_start_radius<110.f && static_cast<float>(options.nearby_radius)==saved_radius,
        "Start area changes independently from display distance");
    save_image("movement_record_nearby.rgba");
    const auto choose_rotation=[&](int rotation){
        const auto selector=ui::bounds.at("Rotation selector");
        frame(selector.center_x(),selector.bottom()-c.style.combo_h*.5f,true);frame(selector.center_x(),selector.bottom()-c.style.combo_h*.5f,false,true);settle();
        const float y=selector.bottom()+4+c.style.window_pad_y*.5f+(rotation+.5f)*c.style.combo_item_h;
        frame(selector.center_x(),y,true);frame(selector.center_x(),y,false,true);settle();
    };
    require(!options.camera.value,"Silent is the default rotation mode");choose_rotation(1);
    require(options.camera.value && options.camera.armed,"Camera rotation selected via real combo click");
    const auto saved_controls=config::to_json();options.play.bind.key=VK_F11;options.record.bind.key=options.stop.bind.key=options.cancel.bind.key=0;options.camera.value=options.camera.armed=false;
    options.only_nearby.value=options.only_nearby.armed=false;options.nearby_radius=64.f;options.start_radius=16.f;
    require(config::from_json(saved_controls) && options.record.bind.key==VK_F4 && options.stop.bind.key==VK_F5 && options.play.bind.key==VK_F9 && options.cancel.bind.key==VK_F10 && options.camera.value && options.camera.armed
        && options.only_nearby.value && static_cast<float>(options.nearby_radius)==saved_radius && static_cast<float>(options.start_radius)==saved_start_radius,
        "Three action bindings, rotation, display distance and start area survive config roundtrip");
    char legacy_range_key[12]{},legacy_nearby_key[12]{};
    std::snprintf(legacy_range_key,sizeof(legacy_range_key),"%08x",config::detail::make_key("movement recorder","nearby radius"));
    std::snprintf(legacy_nearby_key,sizeof(legacy_nearby_key),"%08x",config::detail::make_key("movement recorder","only nearby"));
    require(saved_controls["fields"].contains(legacy_range_key) && saved_controls["fields"].contains(legacy_nearby_key),"Display label changes preserve legacy config keys");
    auto legacy=saved_controls;char new_start_key[12]{};std::snprintf(new_start_key,sizeof(new_start_key),"%08x",config::detail::make_key("movement recorder","start radius"));
    legacy["fields"].erase(new_start_key);options.start_radius=64.f;
    require(config::from_json(legacy) && static_cast<float>(options.start_radius)==64.f && static_cast<float>(options.nearby_radius)==saved_radius,
        "Legacy profile without Start area preserves its display distance and new default64");
    choose_rotation(0);require(!options.camera.value && !options.camera.armed,"Silent rotation selected via real combo click");
    click("Refresh");require(fixture::local_refresh==2,"Local refresh button");
    fixture::sample=std::make_shared<rec::route>();auto& route=*fixture::sample;route.id="mirage-roof";route.name="Mirage rooftop";route.map="de_mirage";
    for(int i=0;i<128;++i){rec::frame f;float t=i/127.f;f.position={t*270,std::sin(t*5)*70,std::sin(t*3.14159265f)*90};f.velocity={210,40,0};f.events=i==54?rec::pixel_start:0;route.frames.push_back(f);}
    ui::name.clear();click("Record");settle();
    require(fixture::recorded_name=="Untitled route" && ui::name=="Untitled route","Empty name is normalized before Record");
    require(ui::bounds.contains("Status pending"),"Pending recording is visible immediately after queued click");
    save_image("movement_record_pending.rgba");
    fixture::state.state=rec::mode::recording;fixture::state.stage=rec::activity::recording;
    fixture::state.captured_count=96;fixture::state.elapsed_seconds=1.5f;fixture::state.map="de_mirage";
    fixture::state.status="Recording";settle();
    require(ui::bounds.contains("Status recording"),"Recording status banner is visible");
    require(ui::bounds.contains("Recording placeholder") && !ui::bounds.contains("Play preview"),"Recording placeholder never displays an older route as the active recording");
    click("Run route");click("Recording...");require(fixture::plays==0 && fixture::records==1 && fixture::state.stage==rec::activity::recording,"Busy transport cannot override a recording");
    click("Cancel movement");require(fixture::cancels==0 && fixture::state.state==rec::mode::recording,"Cancel is distinct from Stop and cannot discard a recording");
    const auto pinned_banner=ui::bounds.at("Status banner"),pinned_stop=ui::bounds.at("Stop");
    save_image("movement_record_recording.rgba");click("Stop");settle();
    require(ui::bounds.contains("Status saving"),"Stop shows saving instead of claiming success early");
    fixture::state.stage=rec::activity::saved;fixture::state.status="96 frames saved in your local library";
    fixture::state.selected=fixture::sample;fixture::state.library.push_back({route.id,route.name,route.map,2,128});settle();
    require(ui::bounds.contains("Status saved"),"Successful Stop shows saved check state");save_image("movement_record_saved.rgba");
    click("Save locally");require(ui::bounds.at("Status banner").y==pinned_banner.y && ui::bounds.at("Stop").y==pinned_stop.y,
        "Status and Stop stay pinned when player details scroll");fixture::local_saves=0;
    click("Record");fixture::state.state=rec::mode::recording;fixture::state.stage=rec::activity::recording;settle();
    click("local_mirage-roof");require(fixture::state.stage==rec::activity::recording,"Selecting Local cannot interrupt an active recording");
    const auto prior_saves=fixture::local_saves,prior_uploads=fixture::uploads;
    click("Save locally");click("Publish");
    require(fixture::local_saves==prior_saves && fixture::uploads==prior_uploads,"A new recording cannot save or upload the old selection");
    click("Stop");settle();click("local_mirage-roof");require(fixture::state.stage==rec::activity::saving,"Selecting Local cannot interrupt an in-flight save");click("Save locally");click("Publish");
    require(fixture::local_saves==prior_saves && fixture::uploads==prior_uploads,"Saving capture cannot save or upload the old selection");
    fixture::state.stage=rec::activity::error;fixture::state.status="Cannot write recording; route remains available to retry";settle();
    require(ui::bounds.contains("Status error") && fixture::state.selected,"Save failure remains distinct and keeps the route");save_image("movement_record_error.rgba");
    fixture::state.stage=rec::activity::idle;fixture::state.status="Ready to record";
    for(auto& [id,scroll]:c.child_scroll_cache){scroll.scroll=scroll.scroll_target=0;}
    settle();click("local_mirage-roof");settle();
    require(ui::bounds.contains("Status idle") && !ui::bounds.contains("Status saved"),"Loading a route cannot display recording saved status");
    require(fixture::state.selected && ui::name==route.name,"Local selection populates player and name");save_image("movement_record_local.rgba");
    require(!ui::bounds.contains("Play preview") && !ui::bounds.contains("Timeline"),"The in-menu route preview is replaced by the world ghost");
    click("Save locally");require(fixture::local_saves==1,"Save local action");
    require(!ui::bounds.contains("Save private") && !ui::bounds.contains("Delete cloud movement"),"Local exposes no private-upload or cloud-deletion controls");
    click("Publish");const auto publish_request=fixture::last_request;
    require(fixture::uploads==1 && fixture::uploaded_public && fixture::uploaded_local_id==route.id && ui::pending_upload==publish_request,"Publish sends the selected immutable route as public");
    require(!ui::bounds.contains("Published"),"Publication is not claimed before confirmation");
    auto nearest=std::make_shared<rec::route>(*fixture::sample);nearest->id="nearest-local-b";nearest->name="Nearest local route";
    fixture::state.selected=nearest;settle();
    require(ui::name==nearest->name,"External selection updates the route name");
    fixture::cloud.busy=false;fixture::cloud.publications.push_back({route.id,91,true});
    fixture::cloud.last_operation={publish_request,movement_cloud::operation::upload,91,route.id,true,"Published Mirage rooftop"};settle();
    require(!ui::bounds.contains("Published") && ui::bounds.contains("Publish"),"Async publication of A cannot mark newly selected B as published");
    click("Publish");const auto failed_publish=fixture::last_request;fixture::cloud.busy=false;
    fixture::cloud.last_operation={failed_publish,movement_cloud::operation::upload,0,nearest->id,false,"Publication failed"};settle();
    require(ui::feedback=="Publication failed" && !ui::bounds.contains("Published"),"Failed publication remains retryable and honest");
    fixture::state.selected=fixture::sample;settle();require(ui::bounds.contains("Published"),"Confirmed publication follows its original local identity");
    click("Published");require(fixture::uploads==2,"Repeated click on confirmed publication cannot upload twice");
    choose_library(1);fixture::cloud.entries={{44,"Public surf","Community","de_mirage",2,true,false},{45,"Other public route","Friend","de_nuke",3,true,false}};settle();click("Search / refresh");
    require(fixture::last_scope==movement_cloud::scope::public_routes,"Public is the only remote library scope");click("cloud_44");settle();
    require(fixture::loads==0 && fixture::state.selected->id==route.id,"Selecting Public metadata never downloads or changes Local selection");
    require(!ui::bounds.contains("Play preview") && !ui::bounds.contains("Record") && !ui::bounds.contains("Publish") && ui::bounds.contains("Add"),"Public selection shows Add and metadata instead of stale Local actions or preview");
    save_image("movement_record_public.rgba");
    fixture::state.state=rec::mode::recording;fixture::state.stage=rec::activity::recording;settle();click("Add");
    require(fixture::loads==0 && ui::bounds.contains("Stop"),"Public Add is blocked while recording and global Stop remains available");
    fixture::state.state=rec::mode::idle;fixture::state.stage=rec::activity::saving;settle();click("Add");
    require(fixture::loads==0,"Public Add is blocked while a recording is saving");
    fixture::state.stage=rec::activity::idle;settle();
    click("Add");settle();click("Adding...");require(fixture::loads==1 && fixture::last_load==44,"Add enqueues exactly one download while busy");
    fixture::cloud.busy=false;fixture::cloud.last_operation={fixture::last_request,movement_cloud::operation::download,44,{},false,"Download failed"};settle();
    require(ui::feedback=="Download failed" && fixture::state.selected->id==route.id && ui::source==1,"Failed Add preserves Local selection and Public metadata");
    click("Add");const auto add_request=fixture::last_request;click("cloud_45");
    require(ui::bounds.contains("Add") && !ui::bounds.contains("Adding...") && ui::feedback.find("Public surf")!=std::string::npos,
        "Highlighting another Public row does not mislabel it as the download in progress");
    fixture::cloud.busy=false;fixture::pending="valid-route";fixture::pending_remote=44;
    fixture::cloud.last_operation={add_request,movement_cloud::operation::download,44,{},true,"Download ready"};
    fixture::state.state=rec::mode::recording;fixture::state.stage=rec::activity::recording;settle();
    require(!fixture::pending.empty() && fixture::state.selected->id==route.id && ui::pending_download==add_request,
        "Download completion waits safely when a recording starts through its bind");
    fixture::state.state=rec::mode::idle;fixture::state.stage=rec::activity::idle;settle();
    require(ui::source==0 && fixture::state.selected->id=="imported-44" && fixture::state.selected->name=="Public surf" && ui::name=="Public surf",
        "Confirmed Add imports its requested route atomically and opens Local despite a different highlighted Public row");
    require(std::any_of(fixture::state.library.begin(),fixture::state.library.end(),[](const auto& e){return e.id=="imported-44";}),"Added recording appears in Local library");
    choose_library(1);click("cloud_44");settle();require(ui::bounds.contains("Added to Local"),"Previously added public route is marked available locally");
    click("Added to Local");require(fixture::loads==2,"Already-added route cannot be downloaded twice in the session");
    choose_library(0);
    // Reset only viewport scroll for the evidence frame, not application state.
    for(auto& [id,scroll]:c.child_scroll_cache){scroll.scroll=scroll.scroll_target=0;}
    settle();save_image("movement_record_added.rgba");
    const auto refreshed=fixture::local_refresh+fixture::remote_refresh;
    fixture::pending="must remain pending during search";
    ui::pending_download=777;ui::pending_cloud_id=44;fixture::pending_remote=44;
    fixture::cloud.last_operation={777,movement_cloud::operation::download,44,{},true,"Download ready"};
    xui::search::set_crawl(true);frame();xui::search::set_crawl(false);
    require(!fixture::pending.empty() && fixture::local_refresh+fixture::remote_refresh==refreshed,
        "Global search crawl does not consume downloads or refresh cloud");
    fixture::pending.clear();ui::pending_download=0;settle();
    click("Record");click("Stop");click("Run route");
    require(fixture::records==3 && fixture::stops==3 && fixture::plays==1,"Recorder transport requests are wired");
    fixture::state.state=rec::mode::playing;fixture::state.stage=rec::activity::playing;settle();click("Cancel movement");
    require(fixture::cancels==1 && fixture::state.state==rec::mode::idle && fixture::stops==3,"Dedicated cancel invokes only the playback cancellation action");
    render_feedback();
    std::cout<<"PASS: Record/Stop/Run/Cancel visible bind buttons, independent queued key capture and config roundtrip; Only nearby/Display distance/Start area with legacy config; recording lifecycle, pinned transport and route summary; Local/Public metadata-only selection, explicit Add exactly once and atomic local import, failure isolation, confirmed public publication tied to original selected identity, busy capture/save gates, search crawl and cancellation\n";
}
