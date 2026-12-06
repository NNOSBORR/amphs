#include <core/features/movement/recorder_pose_share.hpp>
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/movement/recorder.hpp>
#include <utilities/movement_cloud/movement_cloud.hpp>
#include "../../rendering.hpp"
#include "island_ui.hpp"

namespace rendering {
namespace record_ui {
namespace rec = features::movement::recorder;
std::string search, name{"Untitled route"}, feedback, local_delete;
int source{}, pending_cloud_id{};
std::uint64_t pending_download{}, pending_upload{};
std::string pending_cloud_name;
std::string selected_id;
std::optional<movement_cloud::entry> public_selection;
int public_delete{};
std::unordered_map<int,std::string> added_routes;
bool initialized{};

#ifdef AMPHS_RECORD_UI_TEST
std::unordered_map<std::string,xui::rect> bounds;
void probe(std::string_view name,const xui::rect& r) { bounds[std::string(name)]=r; }
#else
void probe(std::string_view,const xui::rect&) {}
#endif
// Island: fields and buttons are chips (radius 10, 10% white fill, no hard outline).
// Scoped to this page; popups opened from it keep the menu theme.
struct chip_controls {
    chip_controls() {
        const auto fill=tokens::col_text.alpha(26),none=tokens::col_text.alpha(0);
        xui::push_style_color(xui::style_col::button_bg,fill);
        xui::push_style_color(xui::style_col::button_hovered,tokens::col_text.alpha(44));
        xui::push_style_color(xui::style_col::button_border,none);
        xui::push_style_color(xui::style_col::text_input_bg,fill);
        xui::push_style_color(xui::style_col::text_input_border,none);
        xui::push_style_var(xui::style_var::button_rounding,10.f);
        xui::push_style_var(xui::style_var::text_input_rounding,10.f);
        xui::push_style_var(xui::style_var::text_input_h,26.f);
    }
    ~chip_controls() { xui::pop_style_var(3);xui::pop_style_color(5); }
};
constexpr float k_chip_h{26.f};
void normalize_name() {
    if(name.find_first_not_of(" \t\r\n")==std::string::npos)name="Untitled route";
}
bool interactive(const xui::rect& r) {
    const auto& c=xui::ctx(); const auto& clips=xui::draw::current().clip_stack;
    return !xui::search::crawling() && !c.overlay_blocking() && c.input.in_rect(r)
        && (clips.empty() || (c.input.mouse_x>=clips.back().left && c.input.mouse_x<clips.back().right
            && c.input.mouse_y>=clips.back().top && c.input.mouse_y<clips.back().bottom));
}
bool button(std::string_view label,float width,float height=k_chip_h,bool enabled=true) {
    if(!enabled) {
        xui::push_style_color(xui::style_col::text,tokens::col_text.alpha(85));
        xui::push_style_color(xui::style_col::text_dim,tokens::col_text_dim.alpha(85));
        xui::push_style_color(xui::style_col::button_bg,tokens::col_text.alpha(13));
        xui::push_style_color(xui::style_col::button_hovered,tokens::col_text.alpha(13));
    }
    const bool hit=xui::button(label,width,height);
    if(!enabled)xui::pop_style_color(4);
    const auto* w=xui::layout::current_window();
    if(!w) return false;
    auto r=w->last_item;r.x+=w->bounds.x;r.y+=w->bounds.y;probe(label,r);
    return enabled && hit && interactive(r);
}
// Destructive action: pink chip, stronger while waiting for the confirming click.
bool danger_button(std::string_view label,float width,bool enabled,bool armed) {
    xui::push_style_color(xui::style_col::button_bg,xdraw::color{233,120,140,static_cast<std::uint8_t>(armed?74:34)});
    xui::push_style_color(xui::style_col::button_hovered,xdraw::color{233,120,140,88});
    xui::push_style_color(xui::style_col::text_dim,xdraw::color{244,164,178,255});
    xui::push_style_color(xui::style_col::text,xdraw::color{255,198,208,255});
    const bool hit=button(label,width,k_chip_h,enabled);
    xui::pop_style_color(4);
    return hit;
}
bool action_button(std::string_view label,std::string_view popup_id,xui::setting& setting,float width,bool enabled=true) {
    // The bind chip names its key ("bind" while unset) instead of an anonymous "...".
    const std::string key_label=setting.bind.key?xui::vk_name(setting.bind.key):"bind";
    const float key_w=std::clamp(std::floor(xdraw::measure_text(xui::display_label(key_label)).first+18.f),40.f,std::max(40.f,width*.42f));
    const bool pressed=button(label,width-key_w-4.f,k_chip_h,enabled);
    if(const auto* w=xui::layout::current_window()) {
        auto r=w->last_item;r.x+=w->bounds.x;r.y+=w->bounds.y;
        const auto title=label=="Recording..."?std::string_view{"Record"}:label=="Playing..."?std::string_view{"Run route"}:label;
        xui::layout::same_line(4);
        xui::push_style_color(xui::style_col::button_bg,tokens::col_text.alpha(setting.bind.key?44:16));
        const bool edit=button(key_label+std::string{popup_id},key_w);
        xui::pop_style_color();
        if(const auto* owner=xui::layout::current_window()) {
            auto dots=owner->last_item;dots.x+=owner->bounds.x;dots.y+=owner->bounds.y;
            probe(std::string{title}+" bind",dots);
        }
        xui::action_bind_popup(popup_id,setting,r,title,edit);
    }
    return pressed;
}
void playback_options() {
    auto& options=settings::g_movement.m_recorder;
    xui::binds::register_setting(&options.camera);
    static int rotation{};
    static const char* modes[]{"Silent","Camera"};
    // The combo overlay retains this address; resync only after it closes.
    if(!xui::overlays::find(xui::make_id("Rotation")))rotation=options.camera.value?1:0;
    if(xui::combo("Rotation",rotation,modes,2)) {
        options.camera.value=options.camera.armed=options.camera.bind.active=rotation==1;
    }
    xui::checkbox("Only nearby",options.only_nearby);
    xui::slider_float("Distance##mr_nearby",options.nearby_radius,64.f,4096.f,"%.0f u");
    xui::slider_float("Start area",options.start_radius,16.f,128.f,"%.0f u");
}
// Animated route ghost: chams material, color and a backtrack-style trail.
void ghost_style(settings::movement::recorder& options) {
    using ids=settings::esp::cham_ids;
    static constexpr const char* names[]{"wireframe","flat","glow","bloom","outlines","hologram","glass","fresnel glow",
        "crystal","chrome","flow","dark matter","data","purple glow","iridescent","electric","prism vortex","ghost"};
    static constexpr ids materials[]{ids::wireframe,ids::flat,ids::glow,ids::bloom,ids::outlines,ids::hologram,ids::glass,ids::fresnel_glow,
        ids::crystal,ids::chrome,ids::flow,ids::dark_matter,ids::data,ids::purple_glow,ids::iridescent,ids::electric,ids::prism_vortex,ids::ghost};
    static_assert(std::size(names)==std::size(materials));
    static int selected{};
    // The combo overlay retains this address; resync only after it closes.
    if(!xui::overlays::find(xui::make_id("Ghost material"))) {
        selected=0;
        for(int i=0;i<static_cast<int>(std::size(materials));++i)if(materials[i]==options.ghost_material.value)selected=i;
    }
    if(xui::combo("Ghost material",selected,names,static_cast<int>(std::size(names)))&&selected>=0&&selected<static_cast<int>(std::size(materials)))
        options.ghost_material.value=materials[selected];
    xui::checkbox("Ghost on all routes",options.ghost_all);
    xui::checkbox("Color by speed",options.ghost_speed_color);
    xui::color_picker("Ghost color",options.ghost_color.value);
    xui::checkbox("Ghost through walls",options.ghost_walls);
    xui::checkbox("Ghost on any agent",options.ghost_any_agent);
    xui::slider_int("Ghost trail",options.ghost_trail.value,0,8,"%d");
    if(options.ghost_trail.value>0)xui::slider_float("Trail spacing",options.ghost_trail_gap.value,.03f,.3f,"%.2f s");
}
void text_field(std::string_view id,std::string& value,std::string_view placeholder,float width) {
    xui::text_input(id,value,60,placeholder,width);
    const auto* w=xui::layout::current_window();
    if(w) {auto r=w->last_item;r.x+=w->bounds.x;r.y+=w->bounds.y;probe(placeholder,r);}
}
void line(std::string_view text,xdraw::color color=tokens::col_text_dim) {
    xui::text(xui::truncate(text,xui::layout::avail().first),color);
}
void message(std::string_view text) {
    const float width=xui::layout::avail().first;
    while(!text.empty()) {
        auto end=text.size();
        while(end>1 && xdraw::measure_text(text.substr(0,end)).first>width)--end;
        if(end<text.size()) {
            const auto space=text.substr(0,end).find_last_of(' ');
            if(space!=std::string_view::npos && space>0)end=space;
        }
        xui::text(text.substr(0,end),tokens::col_text_dim);text.remove_prefix(end);
        while(!text.empty() && text.front()==' ')text.remove_prefix(1);
    }
}
std::string seconds(float t) { char out[32]{};std::snprintf(out,sizeof(out),"%.2fs",t);return out; }
void status_banner(const rec::snapshot& state) {
    auto color=tokens::col_text_dim;
    std::string title="Ready to record", detail=state.status, probe_name="Status idle";
    switch(state.stage) {
    case rec::activity::pending:
        title="Waiting to start";color={239,195,111,255};probe_name="Status pending";break;
    case rec::activity::recording:
        title="Recording - "+std::to_string(state.captured_count)+" frames / "+seconds(state.elapsed_seconds);
        detail=(state.map.empty()?std::string{}:state.map+" / ")+"Stop to save locally";
        color={243,101,110,255};probe_name="Status recording";break;
    case rec::activity::playing:
        title="Playing route";color={130,193,245,255};probe_name="Status playing";break;
    case rec::activity::saving:
        title="Saving recording...";color={239,195,111,255};probe_name="Status saving";break;
    case rec::activity::saved:
        title="Recording saved";color={119,220,173,255};probe_name="Status saved";break;
    case rec::activity::error:
        title="Action failed";color={243,101,110,255};probe_name="Status error";break;
    default: break;
    }
    const auto area=xui::layout::item(xui::layout::avail().first,36);
    probe("Status banner",area);probe(probe_name,area);
    auto& dl=xui::draw::current();
    const float cx=area.x+5,cy=area.y+7;
    if(state.stage==rec::activity::saved) {
        dl.line(cx-4,cy,cx-1,cy+3,color,1.6f);
        dl.line(cx-1,cy+3,cx+5,cy-4,color,1.6f);
    } else if(state.stage==rec::activity::error) {
        dl.circle(cx,cy,5,color,1.f);dl.line(cx,cy-2,cx,cy+1,color,1.4f);dl.circle_filled(cx,cy+3,.8f,color);
    } else dl.circle_filled(cx,cy,state.stage==rec::activity::recording?4.f:3.f,color);
    dl.text(area.x+17,area.y,xui::truncate(title,area.w-17),tokens::col_text);
    dl.text(area.x+17,area.y+19,xui::truncate(detail,area.w-17),state.stage==rec::activity::error?color:tokens::col_text_dim);
}
std::string lower(std::string value) {
    for(auto& c:value)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
void refresh() {
    if(source==0) rec::refresh_library();
    else movement_cloud::refresh(movement_cloud::scope::public_routes,search);
}
bool row(std::string_view id,std::string_view title,std::string_view subtitle,bool selected) {
    const auto r=xui::layout::item(xui::layout::avail().first,47);
    auto& dl=xui::draw::current();const bool hover=interactive(r);probe(id,r);
    if(selected || hover) dl.rect_filled(r.x,r.y,r.w,r.h,selected?tokens::col_accent.alpha(34):tokens::col_text.alpha(16),xdraw::corner_radius{10});
    if(selected)dl.rect_filled(r.x+4,r.y+12,3,r.h-24,tokens::col_accent,xdraw::corner_radius{1.5f});
    dl.text(r.x+14,r.y+7,xui::truncate(title,r.w-24),tokens::col_text);
    dl.text(r.x+14,r.y+26,xui::truncate(subtitle,r.w-24),tokens::col_text_dim);
    return hover && xui::ctx().input.mouse_clicked;
}
// Compact route summary. The world ghost (3D, animated) is the route preview.
void player(const std::shared_ptr<const rec::route>& route,bool recording=false) {
    if(recording || !route || route->frames.empty()) {
        const auto box=xui::layout::item(xui::layout::avail().first,18);
        probe(recording?"Recording placeholder":"Empty placeholder",box);
        line(recording?"Recording your route - stop to save it":"Record in game or select a movement");
        return;
    }
    unsigned edge{},jump{},pixel{};
    for(const auto& f:route->frames){edge+=(f.events&rec::edge_success)?1:0;jump+=(f.events&rec::jump_success)?1:0;pixel+=(f.events&rec::pixel_start)?1:0;}
    std::string events;
    if(edge)events+="  EB "+std::to_string(edge);
    if(jump)events+="  JB "+std::to_string(jump);
    if(pixel)events+="  PX "+std::to_string(pixel);
    line(seconds(route->frames.size()*route->tick_interval)+"  -  "+std::to_string(route->frames.size())+" frames"+events);
}
}

void menu::draw_movement_record(float) {
    using namespace record_ui;
    const chip_controls chips;
    const bool crawl=xui::search::crawling();
    if(!crawl && !initialized) {rec::refresh_library();initialized=true;}
    auto state=rec::inspect();const auto cloud=movement_cloud::get_snapshot();
    if(!crawl && pending_upload && !cloud.busy) {
        feedback=cloud.last_operation.request_id==pending_upload?cloud.last_operation.message:"Publication cancelled; try again";
        pending_upload=0;
    }
    if(!crawl && pending_download && !cloud.busy) {
        const auto& result=cloud.last_operation;
        const bool ready=state.state==rec::mode::idle && state.stage!=rec::activity::pending && state.stage!=rec::activity::saving;
        if(result.request_id!=pending_download || !result.success) {
            feedback=result.request_id==pending_download?result.message:"Add cancelled; try again";
            pending_download=0;
        } else if(ready) {
            std::string data,pose;int remote_id{};
            if(movement_cloud::take_pending(data,remote_id,pose) && remote_id==pending_cloud_id && rec::import_route(std::move(data),pending_cloud_name)) {
                state=rec::inspect();
                if(state.selected)added_routes[pending_cloud_id]=state.selected->id;
                // Imports get a new local id: store the ghost skeleton under it.
                const bool ghost=state.selected&&!pose.empty()&&rec::pose_share::import_pose(state.selected->id,pose);
                source=0;feedback=ghost?"Added to Local (with ghost)":"Added to Local";
            } else feedback="Could not add movement; your local route was kept";
            pending_download=0;
        } else feedback="Download ready - stop recording to add it to Local";
    }
    const auto sync_selection=[&] {
        const auto id=state.selected?state.selected->id:std::string{};
        if(crawl || id==selected_id)return;
        selected_id=id;
        if(state.selected)name=state.selected->name;
        local_delete.clear();
    };
    sync_selection();
    auto& options=settings::g_movement.m_recorder;
    // Island: two floating glass cards (Library / Movement Record). The body ends with
    // the island; m_body_w also carries the scroll gutter of the card pages.
    const float body_w=island::body_width(m_body_x,m_body_w,m_x,m_w);
    // 40% (era 35%): com 35% os rotulos dos sliders viravam "Displ..." / "Start ..."
    const float left_w=std::floor((body_w-tokens::gap)*.40f),right_w=body_w-left_w-tokens::gap;
    xui::layout::set_cursor(m_body_x-m_x,m_body_y-m_y);
    if(xui::begin_child("Library##movement_library",left_w,m_body_h,true)) {
        static const char* sources[]{"Local","Public"};
        const auto old_source=source;
        // two options: a segmented pill instead of a combo repeating the card title
        if(xui::segmented("##library_source",source,sources,2,k_chip_h) && !crawl) {
            if(cloud.busy)source=old_source;
            else {feedback.clear();refresh();}
        }
        text_field("##route_search",search,"Search movements",xui::layout::avail().first);
        if(button(source==0?"Refresh":"Search / refresh",xui::layout::avail().first) && !cloud.busy)refresh();
        xui::layout::separator();
        playback_options();
        xui::layout::separator();
        std::size_t count{};
        if(source==0) {
            for(const auto& item:state.library) {
                if(!search.empty() && lower(item.name+" "+item.map).find(lower(search))==std::string::npos)continue;
                ++count;
                if(row("local_"+item.id,item.name,item.map+" / "+seconds(item.duration),state.selected && state.selected->id==item.id)) {
                    if(state.state==rec::mode::idle && state.stage!=rec::activity::pending && state.stage!=rec::activity::saving && rec::select(item.id))
                        {name=item.name;feedback.clear();local_delete.clear();}
                }
            }
        } else {
            for(const auto& item:cloud.entries) {
                ++count;
                const auto label=item.author+" / "+item.map;
                if(row("cloud_"+std::to_string(item.id),item.name,label,public_selection && public_selection->id==item.id))
                    public_selection=item;
            }
        }
        if(!count) {line(cloud.busy?"Loading movements...":"No movements yet");line(source==0?"Record your first route":"Refresh to connect");}
        if(source!=0) {
            message(cloud.status);
            if(cloud.pages>1) {
                line("Page "+std::to_string(cloud.page)+" / "+std::to_string(cloud.pages));
                if(cloud.page>1 && button("Previous",xui::layout::avail().first) && !cloud.busy)
                    movement_cloud::refresh(movement_cloud::scope::public_routes,search,cloud.page-1);
                if(cloud.page<cloud.pages && button("Next",xui::layout::avail().first) && !cloud.busy)
                    movement_cloud::refresh(movement_cloud::scope::public_routes,search,cloud.page+1);
            }
        }
        xui::end_child();
    }
    state=rec::inspect();sync_selection();
    xui::layout::set_cursor(m_body_x+left_w+tokens::gap-m_x,m_body_y-m_y);
    if(xui::begin_child("Movement Record##route_player",right_w,m_body_h,false)) {
        status_banner(state);
        const bool transport_ready=!cloud.busy && !pending_download && state.state==rec::mode::idle
            && state.stage!=rec::activity::pending && state.stage!=rec::activity::saving;
        if(source==1 && !crawl) {
            if(public_selection) {
                const auto& item=*public_selection;
                line(item.name,tokens::col_text);line(item.author);line(item.map+" / "+seconds(item.duration));
                message("Add this movement to Local to preview and run it.");
                const auto added=added_routes.find(item.id);
                const bool available=added!=added_routes.end() && std::any_of(state.library.begin(),state.library.end(),[&](const auto& entry){return entry.id==added->second;});
                if(button(available?"Added to Local":pending_download && pending_cloud_id==item.id?"Adding...":"Add",xui::layout::avail().first,k_chip_h,transport_ready&&!available)) {
                    const auto request=movement_cloud::load(item.id);
                    if(request){pending_download=request;pending_cloud_id=item.id;pending_cloud_name=item.name;feedback="Downloading "+item.name+"...";}
                }
                // The publisher can take their movement down from Public.
                if(item.owned) {
                    const bool confirm=public_delete==item.id;
                    if(danger_button(confirm?"Confirm: delete from cloud":"Delete from Public",xui::layout::avail().first,!cloud.busy,confirm)) {
                        if(confirm){movement_cloud::remove(item.id);public_delete=0;public_selection.reset();feedback="Deleting from cloud...";}
                        else public_delete=item.id;
                    }
                }
            } else message("Select a public movement, then choose Add to keep it in Local.");
            if(state.state!=rec::mode::idle || state.stage==rec::activity::pending)
                if(action_button("Stop","##stop_action_bind",options.stop,xui::layout::avail().first))rec::request_stop();
            if(state.state==rec::mode::playing || state.stage==rec::activity::pending)
                if(action_button("Cancel movement","##cancel_action_bind",options.cancel,xui::layout::avail().first))rec::request_cancel();
            if(!feedback.empty())message(feedback);
            xui::end_child();return;
        }
        xui::checkbox("Movement recorder",options.enabled);
        if(const auto* w=xui::layout::current_window())
            probe("Recorder options",{w->bounds.right()-xui::ctx().style.window_pad_x-22.f,w->bounds.y+w->last_item.y+(w->last_item.h-22.f)*.5f,22.f,22.f});
        if(xui::begin_popup("##recorder_options",250)) {
            xui::checkbox("Start marker in world",options.world);
            xui::checkbox("Route in world",options.path);
            if(options.path.value) {
                static const char* styles[]{"By speed","Custom color","Rainbow"};
                static int path_style{};
                // The combo overlay retains this address; resync only after it closes.
                if(!xui::overlays::find(xui::make_id("Route color")))path_style=std::clamp(options.path_style.value,0,2);
                if(xui::combo("Route color",path_style,styles,3))options.path_style.value=path_style;
                if(options.path_style.value==1)xui::color_picker("Route line color",options.path_color.value);
                xui::slider_float("Route width",options.path_width.value,.5f,6.f,"%.1f px");
                xui::checkbox("Route glow",options.path_glow);
                xui::checkbox("Route flow animation",options.path_flow);
            }
            xui::checkbox("Ghost preview",options.ghost);
            if(options.ghost.value)ghost_style(options);
            xui::checkbox("Hide route while playing",options.hide_playing);
            xui::color_picker("Marker color",options.marker_color.value);
            xui::checkbox("Marker rainbow",options.marker_rainbow);
            xui::checkbox("Marker glow",options.marker_glow);
            if(options.marker_glow.value&&!options.marker_rainbow.value)xui::color_picker("Marker glow color",options.marker_glow_color.value);
            xui::checkbox("Ready alert",options.ready_alert);
            xui::checkbox("Stop on attack",options.stop_on_attack);
            xui::end_popup();
        }
        const auto width=xui::layout::avail().first;
        xui::text("Movement name",tokens::col_text_dim);
        text_field("Movement name##movement_name",name,"Untitled route",width);
        // larguras 33/27/40 (era 1/3 cada): "Run route" cortava com a coluna direita mais estreita
        if(action_button(state.state==rec::mode::recording?"Recording...":"Record","##record_action_bind",options.record,(width-12)*.33f,transport_ready)) {
            normalize_name();rec::request_record(name);feedback.clear();
        }
        xui::layout::same_line(6);
        if(action_button("Stop","##stop_action_bind",options.stop,(width-12)*.27f))rec::request_stop();
        xui::layout::same_line(6);
        if(action_button(state.state==rec::mode::playing?"Playing...":"Run route","##play_action_bind",options.play,(width-12)*.40f,transport_ready))rec::request_play();
        xui::layout::new_line();
        if(action_button("Cancel movement","##cancel_action_bind",options.cancel,width,
            state.state==rec::mode::playing || state.stage==rec::activity::pending))rec::request_cancel();
        xui::layout::new_line();
        // Status, name and transport remain visible while the route details scroll.
        const auto details_height=xui::layout::avail().second;
        if(xui::begin_child("##movement_record_details",width,details_height,true)) {
        probe("Details viewport",xui::layout::current_window()->bounds);
        player(state.selected,state.state==rec::mode::recording);
        if(state.stage==rec::activity::error || state.stage==rec::activity::pending)message(state.status);
        const auto width=xui::layout::avail().first;
        if(state.selected && !state.selected->frames.empty()) {
            if(button("Save locally",(width-6)*.5f,k_chip_h,transport_ready)) {normalize_name();feedback=rec::save_selected(name)?"Saved on this computer":"Could not save movement";}
            xui::layout::same_line(6);
            const bool published=std::any_of(cloud.publications.begin(),cloud.publications.end(),[&](const auto& entry){return entry.local_id==state.selected->id && entry.is_public;});
            if(button(published?"Published":pending_upload?"Publishing...":"Publish",(width-6)*.5f,k_chip_h,transport_ready&&!published&&!pending_upload)) {
                normalize_name();
                pending_upload=movement_cloud::upload(name,state.selected->map,state.selected->frames.size()*state.selected->tick_interval,
                    rec::serialize(*state.selected),true,0,rec::pose_share::export_pose(state.selected->id));
                if(pending_upload)feedback="Publishing movement...";
            }
            xui::layout::new_line();
            xui::layout::spacing(6);
            if(danger_button(local_delete==state.selected->id?"Confirm local deletion":"Delete local movement",width,transport_ready,local_delete==state.selected->id)) {
                if(local_delete==state.selected->id){feedback=rec::delete_local(local_delete)?"Local movement deleted":"Could not delete movement";local_delete.clear();}
                else local_delete=state.selected->id;
            }
        }
        if(!feedback.empty())message(feedback);
        if(!cloud.status.empty() && source==0)message(cloud.status);
        xui::end_child();
        }
        xui::end_child();
    }
}
}
