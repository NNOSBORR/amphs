#include <pch/pch.hpp>
#include <core/rendering/rendering.hpp>
#include <core/player_list.hpp>
#include <core/settings.hpp>
#include <core/player_reputation.hpp>
#include <core/player_vote.hpp>
#include <utilities/steam/avatar_cache.hpp>
#include <utilities/steam/overlay.hpp>
#include "island_ui.hpp"

namespace rendering {
namespace list_ui {
std::string search, alias, feedback;
std::uint64_t selected{}, editing{};
bool confirm_reset{}, auto_check{true};
bool custom_editor{};
std::string custom_name;
xdraw::color whitelist_color{135,221,155,255};
steam::avatar_cache avatars;
#ifdef AMPHS_PLAYER_LIST_TEST
std::unordered_map<std::string,xui::rect> control_bounds;
void record(std::string_view label,const xui::rect& r){control_bounds[std::string(label)]=r;}
#else
void record(std::string_view,const xui::rect&){}
#endif
bool mouse_in_clip() {
    const auto& clips=xui::draw::current().clip_stack;
    const auto& input=xui::ctx().input;
    return clips.empty() || (input.mouse_x>=clips.back().left && input.mouse_x<clips.back().right &&
        input.mouse_y>=clips.back().top && input.mouse_y<clips.back().bottom);
}
bool button(std::string_view label,float width,float height) {
    const bool clicked=xui::button(label,width,height) && mouse_in_clip();
    if(const auto* win=xui::layout::current_window()) {
        auto r=win->last_item;r.x+=win->bounds.x;r.y+=win->bounds.y;record(label,r);
    }
    return clicked;
}

// Destructive action: pink chip, stronger while waiting for the confirming click.
bool danger_button(std::string_view label,float width,float height,bool armed=false) {
    xui::push_style_color(xui::style_col::button_bg,xdraw::color{233,120,140,static_cast<std::uint8_t>(armed?74:34)});
    xui::push_style_color(xui::style_col::button_hovered,xdraw::color{233,120,140,88});
    xui::push_style_color(xui::style_col::text_dim,xdraw::color{244,164,178,255});
    xui::push_style_color(xui::style_col::text,xdraw::color{255,198,208,255});
    const bool clicked=button(label,width,height);
    xui::pop_style_color(4);
    return clicked;
}

std::string lower(std::string s) {
    for(auto& c:s) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
void line(std::string_view text, xdraw::color color=tokens::col_text_dim) {
    xui::text(xui::truncate(text,xui::layout::avail().first),color);
}
// No keybind registration for per-player booleans: these belong to an identity.
bool toggle(std::string_view label,bool& value) {
    const auto row=xui::layout::item(xui::layout::avail().first,22);
    record(label,row);
    auto& c=xui::ctx();auto& dl=xui::draw::current();
    const bool clicked=!c.overlay_blocking() && mouse_in_clip() && c.input.in_rect(row) && c.input.mouse_clicked;
    if(clicked) value=!value;
    const auto lh=xdraw::measure_text(label).second;
    dl.text(row.x,std::floor(row.y+(row.h-lh)*.5f),xui::truncate(label,row.w-42),tokens::col_text);
    // Island: a switch like the rest of the menu (no keybind, so it is drawn here).
    const float t=xui::anim::lerp(xui::make_id(label)^0x51de,value?1.f:0.f,14.f,value?1.f:0.f);
    const xui::rect track{row.right()-34,std::floor(row.y+(row.h-20)*.5f),34,20};
    dl.rect_filled(track.x,track.y,track.w,track.h,xui::lerp(tokens::col_text.alpha(40),c.style.control_on,t),xdraw::corner_radius{10});
    dl.circle_filled(track.x+10+t*(track.w-20),track.y+10,7.5f,xdraw::color{255,255,255,static_cast<std::uint8_t>(205+50*t)});
    return clicked;
}
void avatar(const xui::rect& r,std::uint64_t id) {
    auto& dl=xui::draw::current();
    auto* texture=avatars.get(id);
    if(texture) dl.image(r.x,r.y,r.w,r.h,texture,xdraw::corner_radius{8},xdraw::color{255,255,255,255});
    else {
        dl.rect_filled(r.x,r.y,r.w,r.h,tokens::col_text.alpha(22),xdraw::corner_radius{8});
        dl.circle_filled(r.x+r.w*.5f,r.y+r.h*.34f,r.w*.15f,tokens::col_text_dim);
        dl.rect_filled(r.x+r.w*.23f,r.y+r.h*.57f,r.w*.54f,r.h*.24f,tokens::col_text_dim,xdraw::corner_radius{3});
    }
}
bool copy(std::string_view value) {
    // EmptyClipboard(NULL owner) makes SetClipboardData fail. Use the HWND
    // already owned by the renderer, and preserve UTF-8 text as Unicode.
    const auto owner=g_context.get_window();
    if(!owner || value.empty() || value.size()>static_cast<std::size_t>(INT_MAX)) return false;
    const auto length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if(!length) return false;
    std::wstring text(length,L'\0');
    if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),text.data(),length)!=length) return false;
    const auto handle=GlobalAlloc(GMEM_MOVEABLE,(text.size()+1)*sizeof(wchar_t));
    if(!handle) return false;
    auto* data=GlobalLock(handle);
    if(!data){GlobalFree(handle);return false;}
    memcpy(data,text.c_str(),(text.size()+1)*sizeof(wchar_t));GlobalUnlock(handle);
    if(!OpenClipboard(owner)){GlobalFree(handle);return false;}
    const bool ok=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,handle);
    CloseClipboard();if(!ok) GlobalFree(handle);return ok;
}
void copy_row(const std::string& text,const char* id) {
    const auto row=xui::layout::item(xui::layout::avail().first,22);
    auto& dl=xui::draw::current();auto& c=xui::ctx();
    dl.text(row.x,row.y+3,xui::truncate(text,row.w-57),tokens::col_text_dim);
    const xui::rect button{row.x+row.w-52,row.y,52,22};
    record(std::string("copy_")+id,button);
    dl.text(button.x+3,button.y+3,feedback==std::string(id)+" copied"?"copied":"copy",tokens::col_accent);
    if(!c.overlay_blocking() && mouse_in_clip() && c.input.in_rect(button) && c.input.mouse_clicked)
        feedback=copy(text)?std::string(id)+" copied":"Clipboard unavailable";
}
bool open(menu& owner,std::uint64_t id,bool csrep) {
    const auto url=player_list::profile_url(id,csrep);
    if(url.empty()) return false;
    const bool requested=owner.open_profile_overlay(url.c_str());
    feedback=requested?
        "Opening in Steam overlay":"Steam overlay unavailable; enable it in Steam.";
    return requested;
}
void reputation(std::uint64_t id) {
    line("reputation",tokens::col_text);xui::layout::separator();
    toggle("Auto check selected player",auto_check);
    if(auto_check) player_reputation::request(id);
    const auto rep=player_reputation::get(id);
    if(rep.status==player_reputation::state::ready) {
        if(rep.score>=0) line("TrustNetwork: "+std::to_string(rep.score)+"/100 - "+rep.level,
            rep.level=="risky" || rep.level=="caution"?xdraw::color{238,173,90,255}:tokens::col_text);
        else line(std::string("CSREP v2: ")+(rep.autoflag?"automatic flag":"no automatic flag reported"));
        line(rep.provisional?"Provisional reputation; not a cheat verdict":"Reputation; not a cheat verdict");
        if(rep.csrep_score>=0) line("CSREP trust: "+std::to_string(rep.csrep_score)+"/100");
        if(rep.hours>=0) line("CS2 hours: "+std::to_string(rep.hours));
        if(rep.faceit_elo>=0) line("FACEIT ELO: "+std::to_string(rep.faceit_elo));
        if(rep.premier_elo>=0) line("Premier: "+std::to_string(rep.premier_elo));
        for(const auto& rank:rep.ranks) line(rank);
        if(rep.source=="TrustNetwork") line("Communities responding: "+std::to_string(rep.communities));
        for(const auto& factor:rep.factors) line(factor);
        line("Data: "+(rep.fetched_at.empty()?std::string{"date unavailable"}:rep.fetched_at));
        if(rep.source=="TrustNetwork") line("Mutes/reports can also lower this score.");
    } else if(rep.status==player_reputation::state::loading) line("Checking reputation...");
    else if(!rep.message.empty()) line(rep.message);
    else line("No reputation requested");
    if(list_ui::button("Check reputation",xui::layout::avail().first,24)) player_reputation::request(id);
    line("Source: "+rep.source+" (cached)");
}
std::string premier_text(const player_list::entry& p,const player_reputation::result& rep) {
    const bool cached=p.premier_rating<0 && rep.status==player_reputation::state::ready && rep.premier_elo>=0;
    const auto rating=cached?rep.premier_elo:p.premier_rating;
    return "Premier rating: "+(rating<0?std::string{"unavailable"}:rating==0?std::string{"unranked"}:std::to_string(rating))+(cached?" (CSREP)":"");
}
void custom_vote(const player_list::entry& target,const std::vector<player_list::entry>& roster) {
    if(button("Back to player details",xui::layout::avail().first,22)) {player_vote::cancel_preview();custom_editor=false;return;}
    line("Custom vote kick",tokens::col_text);
    line("Target: "+target.name);
    line("SteamID: "+std::to_string(target.id));
    line("Your temporary name");
    if(xui::text_input("##custom_vote_name",custom_name,127,"Type or choose a match name",xui::layout::avail().first)) {
        if(player_vote::stage_name(target.id,custom_name,std::chrono::milliseconds(350)))feedback.clear();
        else {player_vote::pause_preview();feedback="Enter a valid name, or wait for the current operation.";}
    }
    if(const auto* win=xui::layout::current_window()) {
        auto r=win->last_item;r.x+=win->bounds.x;r.y+=win->bounds.y;record("temporary_name",r);
    }
    line("Applies automatically; restores after the vote.");
    if(button("Start custom vote",xui::layout::avail().first,24)) {
        if(!player_vote::valid_name(custom_name))feedback="Enter a valid name (up to 127 UTF-8 bytes).";
        else feedback=player_vote::request_custom(target.id,custom_name)?"Vote queued for the selected player.":"Wait for the current name/vote operation.";
    }
    if(button("Restore original name",xui::layout::avail().first,22))
        feedback=player_vote::restore_previous()?"Restoration requested.":"No temporary name to restore.";
    const auto status=player_vote::feedback(target.id);if(!status.empty())line(status,tokens::col_accent);
    line("Match names - click a name to use it",tokens::col_text);
    if(xui::begin_child("##custom_vote_names",xui::layout::avail().first,120,true)) {
        for(const auto& p:roster) {
            const auto row=xui::layout::item(xui::layout::avail().first,25);
            const xui::rect use{row.x,row.y,row.w-55,row.h},copy_button{row.x+row.w-52,row.y,52,row.h};
            record("use_name_"+std::to_string(p.key),use);record("copy_name_"+std::to_string(p.key),copy_button);
            auto& c=xui::ctx();auto& dl=xui::draw::current();
            const bool interactive=!c.overlay_blocking() && mouse_in_clip();
            if(interactive && c.input.in_rect(use))dl.rect_filled(use.x,use.y,use.w,use.h,tokens::col_text.alpha(18),xdraw::corner_radius{8});
            dl.text(use.x+3,use.y+5,xui::truncate(p.name,use.w-6),tokens::col_text);
            dl.text(copy_button.x+3,copy_button.y+5,"copy",tokens::col_accent);
            if(interactive && c.input.mouse_clicked) {
                if(c.input.in_rect(use) || c.input.in_rect(copy_button)) {
                    custom_name=p.name;c.active_text_input=0;
                    const bool staged=player_vote::stage_name(target.id,custom_name);
                    if(c.input.in_rect(copy_button))copy(p.name);
                    feedback=staged?"Selected name; applying in game...":"Name selected; wait for the current operation.";
                }
            }
        }
        xui::end_child();
    }
}
}

void menu::draw_list(float) {
    using namespace list_ui;
    struct list_style_scope {
        float previous{xui::ctx().style.item_spacing_y};
        list_style_scope(){ xui::ctx().style.item_spacing_y=5; }
        ~list_style_scope(){ xui::ctx().style.item_spacing_y=previous; }
    } compact;
    // Island: two floating glass cards; fields and buttons are chips (10% white,
    // radius 10) instead of outlined boxes.
    const island::chip_style chips{24.f};
    const auto roster=player_list::snapshot();
    const auto found=std::find_if(roster.begin(),roster.end(),[](const auto& p){return p.key==selected;});
    if(found==roster.end()) selected=roster.empty()?0:roster.front().key;
    const auto body_w=island::body_width(m_body_x,m_body_w,m_x,m_w);
    const auto left_w=std::floor((body_w-tokens::gap)*.40f);
    const auto right_w=body_w-tokens::gap-left_w;
    xui::layout::set_cursor(m_body_x-m_x,m_body_y-m_y);
    if(xui::begin_child("players",left_w,m_body_h,true)) {
        xui::text_input("##player_search",search,96,"Search players...",xui::layout::avail().first);
        const auto needle=lower(search);
        std::size_t shown=0;
        for(int group=0;group<3;++group) {
            const auto in_group=[&](const player_list::entry& p){return group==0?p.enemy:group==1?!p.enemy && p.team>=2:p.team<2;};
            const auto count=std::count_if(roster.begin(),roster.end(),in_group);
            if(!count) continue;
            line(std::string(group==0?"Enemies":group==1?"Team":"Spectators")+" ("+std::to_string(count)+")",tokens::col_text_dim);
            for(const auto& p:roster) {
                if(!in_group(p)) continue;
                const auto pref=player_list::get(p.id);
                const auto name=pref.alias.empty()?p.name:pref.alias;
                if(!needle.empty() && lower(p.name+" "+name+" "+std::to_string(p.id)).find(needle)==std::string::npos) continue;
                ++shown;
                const auto row=xui::layout::item(xui::layout::avail().first,42);
                record("player_"+std::to_string(p.key),row);
                auto& c=xui::ctx();auto& dl=xui::draw::current();
                const bool hover=!c.overlay_blocking() && mouse_in_clip() && c.input.in_rect(row);
                if(hover && c.input.mouse_clicked && selected!=p.key) {
                    player_vote::cancel_preview();selected=p.key;editing=0;feedback.clear();confirm_reset=false;c.active_text_input=0;
                }
                // row: subtle fill; the selected player gets the accent tint and a marker
                dl.rect_filled(row.x,row.y,row.w,row.h,selected==p.key?tokens::col_accent.alpha(34):tokens::col_text.alpha(hover?20:10),xdraw::corner_radius{10});
                if(selected==p.key) dl.rect_filled(row.x+3,row.y+11,3,row.h-22,tokens::col_accent,xdraw::corner_radius{1.5f});
                avatar({row.x+10,row.y+6,30,30},p.id);
                const auto col=pref.whitelist?xdraw::color{static_cast<std::uint8_t>(pref.color),static_cast<std::uint8_t>(pref.color>>8),static_cast<std::uint8_t>(pref.color>>16),255}:tokens::col_text;
                dl.text(row.x+48,row.y+6,xui::truncate(name,row.w-54),col);
                const auto tags=std::string(p.local?"YOU  ":"")+(pref.cheater?"CHEATER  ":"")+(pref.whitelist?"WHITELIST":p.alive?"Alive":"Dead");
                dl.text(row.x+48,row.y+23,xui::truncate(tags,row.w-54),pref.cheater?xdraw::color{236,113,100,255}:tokens::col_text_dim);
            }
        }
        if(!shown) line(roster.empty()?"Join a match to see players":"No matching players");
        xui::layout::spacing(8);
        if(list_ui::danger_button(confirm_reset?"Confirm reset all":"Reset all adjustments",xui::layout::avail().first,24,confirm_reset)) {
            if(confirm_reset) {feedback=player_list::reset_all()?"All adjustments reset":"Could not save adjustments";editing=0;confirm_reset=false;}
            else confirm_reset=true;
        }
        if(confirm_reset && xui::button("Cancel reset",xui::layout::avail().first,22)) confirm_reset=false;
        xui::end_child();
    }
    xui::layout::set_cursor(m_body_x+left_w+tokens::gap-m_x,m_body_y-m_y);
    if(xui::begin_child(custom_editor?"custom vote##information_custom":"information",right_w,m_body_h,true)) {
        const auto it=std::find_if(roster.begin(),roster.end(),[](const auto& p){return p.key==selected;});
        if(it==roster.end()) {player_vote::cancel_preview();line("Select a player in the current match");}
        else {
            const auto& p=*it;
            auto pref=player_list::get(p.id);
            if(editing!=p.key) {
                player_vote::cancel_preview();
                editing=p.key;alias=pref.alias;custom_editor=false;
                whitelist_color={static_cast<std::uint8_t>(pref.color),static_cast<std::uint8_t>(pref.color>>8),static_cast<std::uint8_t>(pref.color>>16),255};
                xui::overlays::close_all();xui::ctx().active_text_input=0;
            }
            const auto head=xui::layout::item(xui::layout::avail().first,49);
            avatar({head.x,head.y,42,42},p.id);
            auto& dl=xui::draw::current();
            dl.text(head.x+52,head.y+3,xui::truncate(p.name,head.w-54),tokens::col_text);
            dl.text(head.x+52,head.y+24,std::string(p.alive?"Alive":"Dead")+" - "+(p.ping<0?"ping unknown":std::to_string(p.ping)+" ms"),tokens::col_text_dim);
            if(p.id && custom_editor)custom_vote(p,roster);
            else if(p.id) {
                copy_row(std::to_string(p.id),"SteamID64");
                line(premier_text(p,player_reputation::get(p.id)),tokens::col_text);
                copy_row(player_list::steam3(p.id),"SteamID3");
                line("Adjustments",tokens::col_text);xui::layout::separator();
                bool changed=list_ui::toggle("Whitelist (ignore targeting)",pref.whitelist);
                changed|=xui::color_picker("Whitelist color",whitelist_color,0,false);
                line("Override player name (local)");
                xui::text_input("##player_alias",alias,96,"Custom player name",xui::layout::avail().first-60);
                xui::layout::same_line();
                if(list_ui::button("Apply",52,24)){pref.alias=alias;changed=true;}
                xui::layout::new_line();
                const bool cheater_changed=list_ui::toggle("Mark as cheater (manual)",pref.cheater);
                changed|=cheater_changed;
                changed|=list_ui::toggle("Disable visuals",pref.disable_visuals);
                if(changed) {
                    pref.color=whitelist_color.r|(whitelist_color.g<<8)|(whitelist_color.b<<16)|0xff000000u;
                    const bool saved=player_list::set(p.id,pref);
                    feedback=saved?"Saved locally":"Could not save adjustments";
                    if(saved && cheater_changed && pref.cheater) {
                        auto& warning=settings::g_esp.m_player.m_overlay[p.enemy?0:1].m_cheater_warning;
                        warning.value=warning.armed=true;
                        feedback="Marked manually; ESP warning enabled.";
                    }
                }
                line("Actions",tokens::col_text);xui::layout::separator();
                // Release menu mouse capture so the overlay browser receives input.
                if(list_ui::button("Open Steam profile",xui::layout::avail().first,24)) open(*this,p.id,false);
                if(list_ui::button("Open CSREP",xui::layout::avail().first,24)) open(*this,p.id,true);
                if(list_ui::button("Custom vote kick",xui::layout::avail().first,24)) {
                    custom_editor=true;feedback.clear();
                    const auto local=std::find_if(roster.begin(),roster.end(),[](const auto& entry){return entry.local;});
                    custom_name=local!=roster.end()?local->name:std::string{};
                    xui::ctx().active_text_input=0;
                }
                // destructive: kept last and apart from the other actions
                xui::layout::spacing(4);
                if(list_ui::danger_button("Reset this player",xui::layout::avail().first,24)) {
                    feedback=player_list::set(p.id,{})?"Player reset":"Could not save adjustments";editing=0;
                }
                const auto vote_message=player_vote::feedback(p.id);if(!vote_message.empty())line(vote_message,tokens::col_accent);
                reputation(p.id);
            } else {
                line("No public Steam account (bot/TV).");
                line("Profiles and saved adjustments unavailable.");
            }
        }
        if(!feedback.empty()) line(feedback,tokens::col_accent);
        const auto error=player_list::storage_status();if(!error.empty()) line(error,xdraw::color{236,113,100,255});
        xui::end_child();
    }
}
}
