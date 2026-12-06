#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <external/nlohmann/json.hpp>

namespace features::movement::recorder {
inline constexpr std::size_t max_frames=8192, max_subticks=32, max_bytes=8*1024*1024;
inline constexpr std::uint64_t movement_mask=(1ull<<1)|(1ull<<2)|(1ull<<3)|(1ull<<4)
    |(1ull<<7)|(1ull<<8)|(1ull<<9)|(1ull<<10)|(1ull<<16)|(1ull<<17);
enum event : std::uint32_t { edge_attempt=1,edge_success=2,pixel_contact=4,pixel_start=8,
    pixel_end=16,jump_attempt=32,jump_success=64,
    // Pixel surf (v32 ledge solver / hold) drove this command. Replay hands
    // these stretches to the live solver: the catch window is 0.027 u wide and
    // a blind replay of the keys drifts out of it (2026-10-15).
    pixel_drive=128 };
struct vec3 { float x{},y{},z{}; };
struct subtick { float when{}; std::uint64_t button{}; bool pressed{};
    float forward{},left{},pitch{},yaw{}; std::uint32_t fields{127}; };
struct frame {
    vec3 position{},velocity{},impulses{};
    float pitch{},yaw{},forward{},left{},up{};
    std::uint64_t buttons{},changed{},scroll{};
    std::uint32_t flags{},events{};
    float duck_amount{-1.f}; // -1: legacy route or native pose unavailable.
    std::vector<subtick> subticks;
};
struct route {
    std::string id,name,map;
    float tick_interval{1.f/64.f},gravity{800.f};
    std::vector<frame> frames;
    [[nodiscard]] float duration() const {return static_cast<float>(frames.size())*tick_interval;}
};
// Horizontal speed ramp: walk (blue) -> run (green) -> strafe gain (amber).
struct rgb {std::uint8_t r{},g{},b{};};
inline rgb speed_rgb(float speed) {
    const auto mix=[](float a,float b,float t){return static_cast<std::uint8_t>(a+(b-a)*t);};
    if(!(speed>250.f)){const float t=std::isfinite(speed)?std::clamp(speed/250.f,0.f,1.f):0.f;return {mix(145,132,t),mix(158,235,t),mix(244,183,t)};}
    const float t=std::clamp((speed-250.f)/200.f,0.f,1.f);return {mix(132,246,t),mix(235,176,t),mix(183,110,t)};
}
inline bool finite(float x,float limit) {return std::isfinite(x)&&std::fabs(x)<=limit;}
inline bool finite(vec3 v,float limit) {return finite(v.x,limit)&&finite(v.y,limit)&&finite(v.z,limit);}
inline float distance(vec3 a,vec3 b) {return std::hypot(std::hypot(a.x-b.x,a.y-b.y),a.z-b.z);}
inline bool safe_id(const std::string& id) {
    return !id.empty()&&id.size()<=80&&std::all_of(id.begin(),id.end(),[](unsigned char c){
        return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_';});
}
inline bool text_valid(const std::string& text,std::size_t max) {
    return !text.empty()&&text.size()<=max&&std::none_of(text.begin(),text.end(),[](unsigned char c){return c<32||c==127;});
}
inline bool valid_frame(const frame& f) {
    if(!finite(f.position,1000000.f)||!finite(f.velocity,20000.f)||!finite(f.impulses,4.f)
       ||!finite(f.pitch,89.01f)||!finite(f.yaw,360.f)||!finite(f.forward,1.01f)
       ||!finite(f.left,1.01f)||!finite(f.up,1.01f)||(f.buttons|f.changed|f.scroll)&~movement_mask
       ||f.events>255||f.subticks.size()>max_subticks
       ||!std::isfinite(f.duck_amount)||(f.duck_amount!=-1.f&&(f.duck_amount<0.f||f.duck_amount>1.f))) return false;
    float last=-1.f;
    for(const auto& s:f.subticks) {
        if(!std::isfinite(s.when)||s.when<0.f||s.when>=1.f||s.when<last
           ||(s.button&~movement_mask)||!finite(s.forward,4.f)||!finite(s.left,4.f)
           ||!finite(s.pitch,180.f)||!finite(s.yaw,360.f)||s.fields>127) return false;
        last=s.when;
    }
    return true;
}
inline bool validate(const route& r,std::string& error) {
    const auto utf8=[](const std::string& text){
        for(std::size_t i=0;i<text.size();) {
            const auto first=static_cast<unsigned char>(text[i++]);if(first<0x80)continue;
            unsigned need{},code{},minimum{};
            if(first>=0xc2&&first<=0xdf){need=1;code=first&0x1f;minimum=0x80;}
            else if(first>=0xe0&&first<=0xef){need=2;code=first&0xf;minimum=0x800;}
            else if(first>=0xf0&&first<=0xf4){need=3;code=first&7;minimum=0x10000;}
            else return false;
            if(i+need>text.size())return false;
            for(unsigned n=0;n<need;++n){const auto c=static_cast<unsigned char>(text[i++]);if((c&0xc0)!=0x80)return false;code=(code<<6)|(c&0x3f);}
            if(code<minimum||code>0x10ffff||(code>=0xd800&&code<=0xdfff))return false;
        }
        return true;
    };
    if(!safe_id(r.id)||!text_valid(r.name,96)||!text_valid(r.map,128)||!utf8(r.name)||!utf8(r.map)) {error="Invalid route identity";return false;}
    if(!finite(r.tick_interval,1.f)||r.tick_interval<.001f||r.tick_interval>.1f
       ||!finite(r.gravity,10000.f)||r.gravity<=0.f) {error="Invalid movement timing or gravity";return false;}
    if(r.frames.empty()||r.frames.size()>max_frames||r.duration()>128.001f) {error="Route must contain 1-8192 frames, up to 128 seconds";return false;}
    for(const auto& f:r.frames) if(!valid_frame(f)){error="Invalid movement frame or subtick";return false;}
    return true;
}
inline nlohmann::json vec_json(vec3 v) {return nlohmann::json::array({v.x,v.y,v.z});}
inline std::string serialize(const route& r) {
    std::string error;if(!validate(r,error)) return {};
    nlohmann::json j={{"version",1},{"id",r.id},{"name",r.name},{"map",r.map},
        {"tick_interval",r.tick_interval},{"gravity",r.gravity},{"frames",nlohmann::json::array()}};
    for(const auto& f:r.frames) {
        nlohmann::json steps=nlohmann::json::array();
        for(const auto& s:f.subticks)steps.push_back(nlohmann::json::array({s.when,s.button,s.pressed,s.forward,s.left,s.pitch,s.yaw,s.fields}));
        j["frames"].push_back({{"p",vec_json(f.position)},{"v",vec_json(f.velocity)},
            {"impulses",vec_json(f.impulses)},{"angles",{f.pitch,f.yaw}},{"move",{f.forward,f.left,f.up}},
            {"buttons",{f.buttons,f.changed,f.scroll}},{"flags",f.flags},{"events",f.events},{"subticks",std::move(steps)}});
        if(f.duck_amount>=0.f)j["frames"].back()["duck_amount"]=f.duck_amount;
    }
    auto out=j.dump();return out.size()<=max_bytes?out:std::string{};
}
inline bool deserialize(const std::string& bytes,route& output,std::string& error) {
    using json=nlohmann::json;
    const auto fail=[&](const char* reason){error=reason;return false;};
    if(bytes.empty()||bytes.size()>max_bytes)return fail("Route exceeds the 8 MiB limit");
    // Preflight nesting before the parser recurses. Expected invalid input must
    // not throw: MSVC's throw-image lookup cannot resolve a manually mapped DLL.
    unsigned depth{};bool quoted{},escaped{};
    for(const unsigned char c:bytes) {
        if(quoted){if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')quoted=false;continue;}
        if(c=='"')quoted=true;
        else if(c=='{'||c=='['){if(++depth>24)return fail("Route JSON nesting exceeds limit");}
        else if(c=='}'||c==']'){if(!depth)return fail("Malformed route data");--depth;}
    }
    if(depth||quoted)return fail("Malformed route data");
    const auto j=json::parse(bytes,nullptr,false);
    if(!j.is_object()||!j.contains("version")||!j["version"].is_number_integer()||j["version"]!=1)
        return fail("Unsupported route version");
    for(const auto* key:{"id","name","map"})if(!j.contains(key)||!j[key].is_string())return fail("Invalid route identity");
    if(!j.contains("tick_interval")||!j["tick_interval"].is_number()||!j.contains("gravity")||!j["gravity"].is_number())
        return fail("Invalid movement timing or gravity");
    if(!j.contains("frames")||!j["frames"].is_array()||j["frames"].empty()||j["frames"].size()>max_frames)
        return fail("Invalid frame count");
    route r;r.id=j["id"].get<std::string>();r.name=j["name"].get<std::string>();r.map=j["map"].get<std::string>();
    r.tick_interval=j["tick_interval"].get<float>();r.gravity=j["gravity"].get<float>();
    const auto numeric=[](const json& a,std::size_t n){
        return a.is_array()&&a.size()==n&&std::all_of(a.begin(),a.end(),[](const json& x){return x.is_number();});};
    const auto uint=[](const json& a,std::uint64_t& value){
        if(!a.is_number_integer()||(!a.is_number_unsigned()&&a.get<std::int64_t>()<0))return false;
        value=a.get<std::uint64_t>();return true;};
    const auto vec=[](const json& a){return vec3{a[0].get<float>(),a[1].get<float>(),a[2].get<float>()};};
    r.frames.reserve(j["frames"].size());
    for(const auto& v:j["frames"]) {
        if(!v.is_object())return fail("Invalid movement frame");
        for(const auto* key:{"p","v","impulses","move"})
            if(!v.contains(key)||!numeric(v[key],3))return fail("Invalid movement vector");
        if(!v.contains("angles")||!numeric(v["angles"],2)||!v.contains("buttons")||
           !v["buttons"].is_array()||v["buttons"].size()!=3||!v.contains("flags")||!v.contains("events"))
            return fail("Invalid movement frame");
        if(!v.contains("subticks")||!v["subticks"].is_array()||v["subticks"].size()>max_subticks)
            return fail("Invalid movement subticks");
        frame f;
        if(v.contains("duck_amount")){if(!v["duck_amount"].is_number())return fail("Invalid crouch pose");f.duck_amount=v["duck_amount"].get<float>();}
        f.position=vec(v["p"]);f.velocity=vec(v["v"]);f.impulses=vec(v["impulses"]);
        f.pitch=v["angles"][0].get<float>();f.yaw=v["angles"][1].get<float>();
        f.forward=v["move"][0].get<float>();f.left=v["move"][1].get<float>();f.up=v["move"][2].get<float>();
        std::uint64_t flags{},events{};
        if(!uint(v["buttons"][0],f.buttons)||!uint(v["buttons"][1],f.changed)||!uint(v["buttons"][2],f.scroll)||
           !uint(v["flags"],flags)||!uint(v["events"],events)||flags>0xffffffffull||events>255)
            return fail("Invalid movement buttons or flags");
        f.flags=static_cast<std::uint32_t>(flags);f.events=static_cast<std::uint32_t>(events);
        for(const auto& step:v["subticks"]) {
            if(!step.is_array()||step.size()!=8||!step[0].is_number()||!step[2].is_boolean())
                return fail("Invalid movement subtick");
            for(unsigned index=3;index<=6;++index)if(!step[index].is_number())return fail("Invalid movement subtick");
            std::uint64_t button{},fields{};
            if(!uint(step[1],button)||!uint(step[7],fields)||fields>127)return fail("Invalid subtick button or presence mask");
            f.subticks.push_back({step[0].get<float>(),button,step[2].get<bool>(),step[3].get<float>(),
                step[4].get<float>(),step[5].get<float>(),step[6].get<float>(),static_cast<std::uint32_t>(fields)});
        }
        if(!valid_frame(f))return fail("Invalid movement frame or subtick");
        r.frames.push_back(std::move(f));
    }
    if(!validate(r,error))return false;
    error.clear();output=std::move(r);return true;
}
// Frames the live pixel surf solver should drive on replay: commands it drove
// when recording (pixel_drive), plus - for routes recorded before that bit -
// hangs (two airborne frames in a row at the hang speed, vz -6.2) and the
// airborne approach before them (up to pixel_assist_approach frames).
inline constexpr std::size_t pixel_assist_approach=48;
inline std::vector<std::uint8_t> pixel_assist_mask(const route& r) {
    const auto n=r.frames.size();
    std::vector<std::uint8_t> m(n,0);
    const auto air=[&](std::size_t i){return (r.frames[i].flags&1u)==0;};
    const auto hang_vz=[&](std::size_t i){const float vz=r.frames[i].velocity.z;return air(i)&&vz>=-6.6f&&vz<=-5.8f;};
    for(std::size_t i=0;i<n;++i) {
        const auto& f=r.frames[i];
        if(f.events&(edge_attempt|edge_success))continue;
        const bool hang=hang_vz(i)&&((i+1<n&&hang_vz(i+1))||(i>0&&hang_vz(i-1)));
        if(!(f.events&pixel_drive)&&!hang)continue;
        m[i]=1;
        for(std::size_t k=1;k<=pixel_assist_approach&&k<=i&&air(i-k);++k)m[i-k]=1;
    }
    return m;
}
struct replay_command {std::uint64_t buttons{},changed{},scroll{};std::vector<subtick> subticks;};
// Preserve live nonmovement actions, but replay only the recorded movement stream.
// Rebase the analog accumulator at t=0 against the actual native prestate. Without
// this, the same deltas can create a different wish direction at the route start.
inline bool compose_replay(const frame& f,const replay_command& live,vec3 impulses,replay_command& out) {
    if(!valid_frame(f)||!finite(impulses,4.f))return false;
    replay_command next{(live.buttons&~movement_mask)|f.buttons,
        (live.changed&~movement_mask)|f.changed,(live.scroll&~movement_mask)|f.scroll,f.subticks};
    const bool canonical_moves=std::any_of(f.subticks.begin(),f.subticks.end(),[](const subtick& s){return (s.fields&0x19)!=0;});
    const float forward=(canonical_moves?f.impulses.x:f.forward)-impulses.x;
    const float left=(canonical_moves?f.impulses.y:f.left)-impulses.y;
    if(std::fabs(forward)>.00001f||std::fabs(left)>.00001f) {
        // Native movement treats button steps and analog steps as exclusive:
        // analog fields attached to a nonzero button are ignored.
        if(!next.subticks.empty()&&next.subticks.front().when==0.f&&next.subticks.front().button==0) {
            auto& s=next.subticks.front();s.forward+=forward;s.left+=left;s.fields|=0x18;
        } else next.subticks.insert(next.subticks.begin(),{0.f,0,false,forward,left,0.f,0.f,0x1f});
    }
    // input::apply adds compensation unless a move/button field is present.
    // Explicit zeroes retain a canonical zero-input tick without double applying.
    if(std::none_of(next.subticks.begin(),next.subticks.end(),[](const subtick& s){return (s.fields&0x19)!=0;}))
        next.subticks.insert(next.subticks.begin(),{0.f,0,false,f.forward-impulses.x,f.left-impulses.y,0.f,0.f,0x1f});
    for(const auto& s:live.subticks)if((s.fields&1)&&(s.button&~movement_mask))
        next.subticks.push_back({s.when,s.button&~movement_mask,s.pressed,0.f,0.f,0.f,0.f,s.fields&7u});
    if(next.subticks.size()>max_subticks)return false;
    std::stable_sort(next.subticks.begin(),next.subticks.end(),[](const auto& a,const auto& b){return a.when<b.when;});
    out=std::move(next);return true;
}
// The same gates are used by the game adapter and standalone regression tests.
struct playback_sample {vec3 position,velocity;std::uint32_t flags{};std::string map;
    float tick_interval{1.f/64.f},gravity{800.f};bool alive{};float duck_amount{-1.f};};
inline std::string playback_gate(const route& r,const playback_sample& s,std::size_t index) {
    if(!s.alive)return "Playback stopped: player unavailable";
    if(s.map.empty()||s.map!=r.map)return "Playback stopped: map differs";
    if(!finite(s.gravity,10000.f)||std::fabs(s.gravity-r.gravity)>.1f
       ||!std::isfinite(s.tick_interval)||std::fabs(s.tick_interval-r.tick_interval)>.00001f)
        return "Playback stopped: movement timing or gravity differs";
    if(index>=r.frames.size())return "Playback complete";
    const auto& f=r.frames[index];
    if(!finite(s.position,1000000.f)||!finite(s.velocity,20000.f))return "Playback stopped: invalid player state";
    if(index==0&&f.duck_amount>=0.f) {
        if(!std::isfinite(s.duck_amount)||s.duck_amount<0.f||s.duck_amount>1.f)return "Playback stopped: crouch state unavailable";
        if(std::fabs(s.duck_amount-f.duck_amount)>.05f)return "Match the recorded starting crouch";
    }
    if(distance(s.position,f.position)>(index?12.f:2.f))return index?"Playback stopped: route diverged":"Move to the start marker (within 2 units)";
    if(distance(s.velocity,f.velocity)>(index?100.f:8.f))return index?"Playback stopped: velocity diverged":"Match the recorded starting velocity";
    if((s.flags&1)!=(f.flags&1))return "Playback stopped: ground state differs";
    return {};
}
// Replay gate used while a route runs. The strict per-frame gate aborted on a
// single tick of noise seen in live logs: landing one tick early/late (ground
// flag), a one-tick velocity reading of zero while the position still matched,
// and ~12 u of open-loop drift. Environment errors stay fatal; state mismatches
// are tolerated for a short streak and position drift up to 24 u is accepted.
inline constexpr unsigned replay_soft_limit=24; // ticks (~0.375 s at 64 tick)
inline std::string replay_gate(const route& r,const playback_sample& s,std::size_t index,unsigned& soft) {
    if(index==0||index>=r.frames.size())return playback_gate(r,s,index);
    const auto& f=r.frames[index];
    auto positioned=s;positioned.position=f.position;positioned.velocity=f.velocity;positioned.flags=f.flags;
    if(auto error=playback_gate(r,positioned,index);!error.empty())return error;
    if(!finite(s.position,1000000.f)||!finite(s.velocity,20000.f))return "Playback stopped: invalid player state";
    const float drift=distance(s.position,f.position);
    if(drift>64.f)return "Playback stopped: route diverged";
    const bool position_ok=drift<=24.f;
    const bool velocity_ok=distance(s.velocity,f.velocity)<=100.f;
    const bool ground_ok=(s.flags&1)==(f.flags&1);
    if(position_ok&&velocity_ok&&ground_ok){soft=0;return {};}
    if(++soft<=replay_soft_limit)return {};
    return !position_ok?"Playback stopped: route diverged":!velocity_ok?"Playback stopped: velocity diverged":"Playback stopped: ground state differs";
}
// Acquisition is deliberately separate from the strict replay gate. A stationary,
// grounded route can be approached using normal inputs; moving/airborne starts
// still require the original position and velocity.
inline std::string acquisition_gate(const route& r,const playback_sample& s,float radius=64.f) {
    radius=std::isfinite(radius)?std::clamp(radius,16.f,128.f):64.f;
    if(r.frames.empty())return "Route has no movement frames";
    const auto& f=r.frames.front();
    // Check the environment independently of position/velocity so the first
    // failed positional check cannot hide the actual prerequisite.
    auto positioned=s;positioned.position=f.position;positioned.velocity=f.velocity;positioned.flags=f.flags;positioned.duck_amount=f.duck_amount;
    if(const auto error=playback_gate(r,positioned,0);!error.empty())return error;
    if(!finite(s.position,1000000.f)||!finite(s.velocity,20000.f))return "Player movement state unavailable";
    if(playback_gate(r,s,0).empty())return {};
    if(f.duck_amount>=0.f&&s.duck_amount<0.f)return "Crouch state unavailable: cannot prepare the recorded start";
    if(f.duck_amount>.05f&&f.duck_amount<.95f)return "Recorded start is mid-crouch: match its crouch transition at the exact start";
    if(!(f.flags&1))return "Recorded start is airborne: match its height, position and velocity";
    if(distance(f.velocity,{})>1.f)return "Recorded start is moving ("+std::to_string(static_cast<int>(std::lround(distance(f.velocity,{}))))+" u/s): match velocity at the exact start";
    if(!(s.flags&1))return "Land on the same surface as the start marker";
    if(std::fabs(s.position.z-f.position.z)>2.f)return "Start marker is on a different height: move to its surface";
    if(std::hypot(s.position.x-f.position.x,s.position.y-f.position.y)>radius)
        return "Move inside the start area ("+std::to_string(static_cast<int>(radius))+" units)";
    // Walking into the acquisition area is normal. The alignment controller
    // brakes and centers the player before the strict replay gate is entered.
    if(distance(s.velocity,{})>400.f)return "Slow down before starting alignment";
    return {};
}
}
