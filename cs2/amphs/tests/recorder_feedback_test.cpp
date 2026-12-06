#include <array>
#include <chrono>
#include <mutex>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>
#include <thread>
#include <cassert>
#include <iostream>
#include <cstring>
#include <cstdint>
#include <core/features/movement/recorder_feedback.hpp>
namespace fixture {
std::chrono::steady_clock::time_point time{};
auto now(){return time;}
struct sound_call{const unsigned char* bytes;unsigned flags;};
std::vector<sound_call> sounds;
int resolved{};
}
using BOOL=int;using HMODULE=void*;using LPCWSTR=const wchar_t*;using DWORD=unsigned long;
#define WINAPI __stdcall
BOOL WINAPI mock_sound(LPCWSTR bytes,HMODULE,DWORD flags){fixture::sounds.push_back({reinterpret_cast<const unsigned char*>(bytes),static_cast<unsigned>(flags)});return 1;}
HMODULE GetModuleHandleW(LPCWSTR){++fixture::resolved;return reinterpret_cast<void*>(1);}
HMODULE LoadLibraryW(LPCWSTR){assert(false);return nullptr;}
void* GetProcAddress(HMODULE,const char*){return reinterpret_cast<void*>(&mock_sound);}
namespace xdraw {
int width=1280,height=720;
struct color{unsigned char r,g,b,a;};struct corner_radius{float value;};
std::pair<int,int> viewport_size(){return {width,height};}
std::pair<float,float> measure_text(std::string_view s){return {float(s.size()*7),14.f};}
struct draw_list {
public:
    std::vector<std::string> lines;
    std::vector<color> colors;
    std::vector<color> rects;
    void rect_filled(float x,float y,float w,float h,color tint,corner_radius){assert(x>=0&&y>=0&&x+w<=width&&y+h<=height);rects.push_back(tint);}
    // The status colour is the capsule mark, not the title text.
    bool accent(unsigned char r)const{return std::any_of(rects.begin(),rects.end(),[&](const color& c){return c.r==r;});}
    void rect_filled_blurred(float x,float y,float w,float h,corner_radius,color){assert(x>=0&&y>=0&&x+w<=width&&y+h<=height);}
    void text(float x,float y,std::string_view s,color tint){assert(x>=0&&y>=0&&x+measure_text(s).first<=width);lines.emplace_back(s);colors.push_back(tint);}
};
}
// HUD-widget boundaries the toast borrows: theme style, pill field, capsule mark.
namespace xui {
struct style_t{xdraw::color window_bg{0,0,0,200},accent{240,240,244,255},text_dim{108,112,122,170};};
struct ctx_t{style_t style;};
inline ctx_t& ctx(){static ctx_t c;return c;}
inline std::uintptr_t fnv1a(const char*){return 1;}
}
namespace rendering {
void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
// The status lives in the capsule colour, so record it with the rects.
void draw_capsule_icon(xdraw::draw_list& dl,float,float,float,float,xdraw::color col){dl.rects.push_back(col);}
}
#include "recorder_feedback_body.inc"
int main(){
    namespace f=features::movement::recorder::feedback;
    xdraw::draw_list draw;
    f::draw(draw);assert(draw.lines.empty()&&fixture::sounds.empty());
    f::emit(f::kind::started,"Recorded route");f::draw(draw);
    assert(fixture::sounds.size()==1&&draw.lines[0]=="recording"&&draw.lines[1]=="Recorded route");
    for(int i=0;i<100;++i)f::draw(draw);
    assert(fixture::sounds.size()==1);
    f::emit(f::kind::stopped);f::draw(draw);assert(fixture::sounds.size()==2);
    // The real save worker can publish after stop without replaying either cue.
    std::thread worker([]{f::emit(f::kind::saved,"Recorded route");});worker.join();
    f::draw(draw);assert(fixture::sounds.size()==2&&draw.lines[draw.lines.size()-2]=="saved"&&draw.lines.back()=="Recorded route");
    assert(fixture::resolved==1);
    const auto read=[](const unsigned char* p,unsigned offset,unsigned bytes){unsigned v{};for(unsigned i=0;i<bytes;++i)v|=unsigned(p[offset+i])<<(i*8);return v;};
    for(const auto& s:fixture::sounds){
        assert(s.flags==7&&std::memcmp(s.bytes,"RIFF",4)==0&&std::memcmp(s.bytes+8,"WAVE",4)==0);
        assert(read(s.bytes,20,2)==1&&read(s.bytes,22,2)==1&&read(s.bytes,24,4)==22050&&read(s.bytes,34,2)==16);
        assert(read(s.bytes,40,4)==7938); // 180 ms mono PCM16.
        assert(read(s.bytes,44,2)==0&&read(s.bytes,44+7936,2)==0); // Enveloped ends.
    }
    assert(std::memcmp(fixture::sounds[0].bytes+44,fixture::sounds[1].bytes+44,7938)!=0);
    fixture::time+=std::chrono::seconds(6);draw.lines.clear();f::draw(draw);assert(draw.lines.empty());
    // Reproduce the log: rejected attempt remains visible for five seconds;
    // accepting a replay must retire only that previous playback context.
    f::emit(f::kind::error,"Previous route diverged",f::context::playback);
    fixture::time+=std::chrono::seconds(1);draw.lines.clear();f::draw(draw);
    assert(draw.lines[0]=="error");
    f::emit(f::kind::error,"Cannot commit movement file");
    f::clear_playback();draw.lines.clear();f::draw(draw);
    assert(draw.lines.size()==2&&draw.lines.back()=="Cannot commit movement file");
    f::emit(f::kind::playback_complete,"New route",f::context::playback);
    draw.lines.clear();f::draw(draw);
    assert(draw.lines.size()==4&&draw.lines[2]=="done");
    assert(draw.lines[0]=="error"); // Save failure stays actionable.
    f::clear_playback();draw.lines.clear();f::draw(draw);assert(draw.lines.size()==2);
    fixture::time+=std::chrono::seconds(6);f::draw(draw);
    f::emit(f::kind::notice,"Playback stopped: menu opened",f::context::playback);
    f::emit(f::kind::notice,"Playback stopped: menu opened",f::context::playback);
    draw.lines.clear();draw.colors.clear();draw.rects.clear();f::draw(draw);
    assert(draw.lines.size()==2&&draw.lines[0]=="movement record"&&draw.accent(240));
    assert(fixture::sounds.size()==2); // Normal replay cancellation emits no recording cue.
    f::clear_playback();
    f::emit(f::kind::error,"Playback stopped: velocity diverged",f::context::playback);
    draw.lines.clear();draw.colors.clear();draw.rects.clear();f::draw(draw);
    assert(draw.lines[0]=="error"&&draw.accent(255));
    f::emit(f::kind::playback_complete,"New route",f::context::playback);
    draw.lines.clear();f::draw(draw);assert(draw.lines.size()==2&&draw.lines[0]=="done");
    fixture::time+=std::chrono::seconds(6);f::draw(draw);
    f::emit(f::kind::error,"Cannot commit movement file; recording retained - retry Save");
    f::draw(draw);assert(fixture::sounds.size()==2);
    assert(draw.lines.back().find("Cannot commit")!=std::string::npos);
    // Bounded concurrent publication, no allocation in emit; retain newest eight.
    std::thread producer1([]{for(int i=0;i<100;++i)f::emit(f::kind::saved);});
    std::thread producer2([]{for(int i=0;i<100;++i)f::emit(f::kind::error,"Failure");});
    producer1.join();producer2.join();draw.lines.clear();f::draw(draw);assert(draw.lines.size()==8);
    fixture::time+=std::chrono::seconds(6);f::draw(draw);
    std::string unicode;for(int i=0;i<100;++i)unicode+="\xc3\xa7";
    f::emit(f::kind::error,unicode);xdraw::width=180;draw.lines.clear();f::draw(draw);
    assert(draw.lines.back().size()%2==0); // Truncation never splits two-byte UTF-8.
    fixture::time+=std::chrono::milliseconds(4900);f::draw(draw);
    fixture::time+=std::chrono::milliseconds(101);draw.lines.clear();f::draw(draw);assert(draw.lines.empty());
    f::shutdown();assert(fixture::sounds.size()==3&&fixture::sounds.back().bytes==nullptr&&fixture::sounds.back().flags==0);
    f::emit(f::kind::started);draw.lines.clear();f::draw(draw);assert(draw.lines.empty()&&fixture::sounds.size()==3);
    std::cout<<"PASS recorder feedback: actual queue/draw lifecycle, concurrent bounds, UTF-8 clipping, fade, distinct PCM cues and unload cancellation; no OS audio\n";
}
