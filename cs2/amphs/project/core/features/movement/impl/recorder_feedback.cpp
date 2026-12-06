#include <pch/pch.hpp>
#include "../recorder_feedback.hpp"
#include <core/rendering/rendering.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <array>
#include <chrono>
#include <mutex>
#include <algorithm>

namespace features::movement::recorder::feedback {
namespace {
using clock_type = std::chrono::steady_clock;
struct toast {
    kind event{};
    context subject{};
    std::array<char,192> message{};
    clock_type::time_point created{};
    bool sound_pending{};
};
std::mutex mutex;
std::array<toast,8> notices{};
std::size_t count{};
bool closed{};
constexpr float lifetime=5.f;
const char* default_message(kind event) {
    switch(event) {
    case kind::started:return "capturing your inputs";
    case kind::stopped:return "saving it locally";
    case kind::saved:return "it's in your movement library";
    case kind::notice:return "check the route start before playing";
    case kind::playback_complete:return "the route has finished";
    case kind::ready:return "you're on a route start";
    default:return "the recording could not be completed";
    }
}
const char* title(kind event) {
    switch(event) {
    case kind::started:return "recording";
    case kind::stopped:return "stopped";
    case kind::saved:return "saved";
    case kind::notice:return "movement record";
    case kind::playback_complete:return "done";
    case kind::ready:return "ready";
    default:return "error";
    }
}
// Two short, softly enveloped PCM chimes. Static storage remains valid while
// PlaySound consumes SND_MEMORY asynchronously; shutdown stops it before unload.
consteval auto chime(unsigned low,unsigned high) {
    constexpr unsigned samples=3969,rate=22050;
    std::array<unsigned char,44+samples*2> bytes{};
    const auto put=[&](unsigned pos,unsigned value,unsigned size){
        for(unsigned i=0;i<size;++i)bytes[pos+i]=static_cast<unsigned char>(value>>(i*8));
    };
    bytes[0]='R';bytes[1]='I';bytes[2]='F';bytes[3]='F';put(4,bytes.size()-8,4);
    bytes[8]='W';bytes[9]='A';bytes[10]='V';bytes[11]='E';
    bytes[12]='f';bytes[13]='m';bytes[14]='t';bytes[15]=' ';put(16,16,4);
    put(20,1,2);put(22,1,2);put(24,rate,4);put(28,rate*2,4);put(32,2,2);put(34,16,2);
    bytes[36]='d';bytes[37]='a';bytes[38]='t';bytes[39]='a';put(40,samples*2,4);
    unsigned phase{};
    for(unsigned i=0;i<samples;++i) {
        const unsigned frequency=i<samples/2?low:high;
        phase=(phase+frequency)%rate;
        const int triangle=phase<rate/2?static_cast<int>(phase)*4-static_cast<int>(rate):
            3*static_cast<int>(rate)-static_cast<int>(phase)*4;
        const unsigned envelope=std::min({i,samples-1-i,220u});
        const int value=triangle*2500/static_cast<int>(rate)*static_cast<int>(envelope)/220;
        put(44+i*2,static_cast<unsigned short>(value),2);
    }
    return bytes;
}
constexpr auto start_chime=chime(660,990),stop_chime=chime(660,440),ready_chime=chime(990,1320);
#ifndef AMPHS_PREVIEW
using play_sound_fn=BOOL(WINAPI*)(LPCWSTR,HMODULE,DWORD);
play_sound_fn play_sound{};
bool sound_resolved{};
void sound(kind event) {
    if(!sound_resolved) {
        sound_resolved=true;
        const auto module=manual_resolver::ensure_loaded(L"winmm.dll");
        if(module)play_sound=reinterpret_cast<play_sound_fn>(manual_resolver::get_proc(module,"PlaySoundW"));
    }
    if(play_sound) {
        const auto& bytes=event==kind::started?start_chime:event==kind::ready?ready_chime:stop_chime;
        play_sound(reinterpret_cast<LPCWSTR>(bytes.data()),nullptr,0x00000007u); // MEMORY | ASYNC | NODEFAULT
    }
}
#else
void sound(kind) {}
#endif
void clear_playback_locked() {
    std::size_t kept{};
    for(std::size_t i=0;i<count;++i)if(notices[i].subject!=context::playback)notices[kept++]=notices[i];
    count=kept;
}
}
void clear_playback() {
    std::scoped_lock lock(mutex);clear_playback_locked();
}
void emit(kind event,std::string_view message,context subject) {
    std::scoped_lock lock(mutex);
    if(closed)return;
    if(event==kind::playback_complete){clear_playback_locked();subject=context::playback;}
    if(message.empty())message=default_message(event);
    // A held/repeated play action should refresh one instruction, not stack it.
    if((event==kind::notice||event==kind::ready)&&subject==context::playback) {
        for(std::size_t i=0;i<count;++i)if(notices[i].event==event&&notices[i].subject==subject
            &&message==std::string_view(notices[i].message.data())) {
            notices[i].created=clock_type::now();return;
        }
    }
    if(count==notices.size()){std::move(notices.begin()+1,notices.end(),notices.begin());--count;}
    auto& item=notices[count++];item={};item.event=event;item.subject=subject;item.created=clock_type::now();
    item.sound_pending=event==kind::started||event==kind::stopped||event==kind::ready;
    auto length=std::min(message.size(),item.message.size()-1);
    // Do not cut a UTF-8 sequence when shortening an error supplied by the worker.
    while(length<message.size()&&length&&(static_cast<unsigned char>(message[length])&0xc0)==0x80)--length;
    for(std::size_t i=0;i<length;++i)item.message[i]=static_cast<unsigned char>(message[i])<32?' ':message[i];
}
void draw(xdraw::draw_list& draw_list) {
    std::array<toast,8> visible{};std::size_t size{};
    const auto now=clock_type::now();
    {
        std::scoped_lock lock(mutex);
        if(closed)return;
        for(std::size_t i=0;i<count;++i) {
            if(std::chrono::duration<float>(now-notices[i].created).count()>=lifetime)continue;
            if(notices[i].sound_pending){sound(notices[i].event);notices[i].sound_pending=false;}
            visible[size++]=notices[i];
        }
        notices=visible;count=size;
    }
    const auto [screen_width,screen_height]=xdraw::viewport_size();
    if(screen_width<=0||screen_height<=0)return;
    // Same voice as the HUD widgets (keybinds, hit log): theme glass with the
    // falling-pill field, the capsule mark, and one line of text where the
    // word that matters is lit and the rest is dim. Cards size to their text,
    // ease in from the right and fade out; no timer bar.
    const auto& st=xui::ctx().style;
    constexpr float card_h=24.f,spacing=4.f,slide=12.f,pad_x=8.f,cap_w=12.f,cap_h=7.f,cap_gap=5.f;
    const float max_w=std::min(420.f,static_cast<float>(screen_width)-32.f);
    if(max_w<120.f)return;
    const auto clipped=[&](std::string_view line,float room) {
        while(!line.empty()&&xdraw::measure_text(line).first>room) {
            auto end=line.size()-1;
            while(end&&(static_cast<unsigned char>(line[end])&0xc0)==0x80)--end;
            line=line.substr(0,end);
        }
        return line;
    };
    float y=76.f;
    const std::size_t first=size>4?size-4:0;
    for(std::size_t i=first;i<size;++i) {
        if(y+card_h>screen_height)break;
        const auto& item=visible[i];
        const float age=std::chrono::duration<float>(now-item.created).count();
        const float remaining=lifetime-age;
        const float appear=std::clamp(age/.22f,0.f,1.f);
        const float ease=1.f-(1.f-appear)*(1.f-appear)*(1.f-appear);
        const float fade=std::clamp(remaining/.4f,0.f,1.f)*(.35f+.65f*ease);
        const auto faded=[&](xdraw::color c){c.a=static_cast<std::uint8_t>(std::clamp(c.a*fade,0.f,255.f));return c;};
        // red only when something went wrong, green when it worked; the rest
        // stays in the theme accent like every other HUD element.
        const xdraw::color mark=item.event==kind::error?xdraw::color{255,100,100,255}:
            item.event==kind::ready||item.event==kind::saved?xdraw::color{132,235,183,255}:st.accent;
        const std::string_view head=title(item.event);
        const std::string_view sep="  ";
        const float head_w=xdraw::measure_text(head).first,sep_w=xdraw::measure_text(sep).first;
        const float room=max_w-pad_x*2.f-cap_w-cap_gap-head_w-sep_w;
        const auto body=clipped(item.message.data(),std::max(room,0.f));
        const auto [body_w,text_h]=xdraw::measure_text(body.empty()?std::string_view{"A"}:body);
        const float width=std::floor(pad_x+cap_w+cap_gap+head_w+(body.empty()?0.f:sep_w+body_w)+pad_x);
        const float x=static_cast<float>(screen_width)-width-16.f+slide*(1.f-ease);
        draw_list.rect_filled_blurred(x,y,width,card_h,xdraw::corner_radius{8.f},xdraw::color{255,255,255,static_cast<std::uint8_t>(255.f*fade)});
        auto tint=st.window_bg;tint.a=static_cast<std::uint8_t>(tint.a*.7f*fade);
        draw_list.rect_filled(x,y,width,card_h,tint,xdraw::corner_radius{8.f});
        rendering::amphs_box_bg(draw_list,xui::fnv1a("recorder_toast")+i,x,y,width,card_h,fade);
        rendering::draw_capsule_icon(draw_list,std::floor(x+pad_x),std::floor(y+(card_h-cap_h)*.5f),cap_w,cap_h,faded(mark));
        auto tx=x+pad_x+cap_w+cap_gap;
        const float ty=std::floor(y+(card_h-text_h)*.5f+.5f);
        draw_list.text(tx,ty,head,faded(item.event==kind::error?mark:st.accent));
        if(!body.empty())draw_list.text(tx+head_w+sep_w,ty,body,faded(item.event==kind::error?xdraw::color{255,100,100,150}:st.text_dim));
        y+=card_h+spacing;
    }
}
void shutdown() {
    std::scoped_lock lock(mutex);closed=true;count=0;notices={};
#ifndef AMPHS_PREVIEW
    if(play_sound)play_sound(nullptr,nullptr,0);
#endif
}
}
