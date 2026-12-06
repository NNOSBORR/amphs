#include <pch/pch.hpp>
#include "../recorder.hpp"
#include "../recorder_ghost.hpp"
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/misc/client_props.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/diag.hpp>
#include <array>
#include <atomic>
#include <fstream>
#include <map>
#include <set>
#include <mutex>
#include <thread>

namespace features::movement::recorder::ghost_model {
namespace {
constexpr int max_bones=128;                    // Same cap as onshot/lagcomp poses.
constexpr std::size_t max_samples=2*max_frames;
constexpr float sample_spacing=1.f/64.f;        // Real-time capture rate.
constexpr float position_scale=32.f;            // int16 at 1/32 u: +-1024 u around the root bone.
constexpr std::uint32_t file_magic=0x47504d41;  // "AMPG"
constexpr std::uint32_t file_version=2;         // v2: real-time keys + absolute root.
constexpr std::size_t trail_slots=9;            // Ghost + up to eight trail copies.
constexpr std::size_t max_ghosts=6;             // "All routes" previews the six nearest.
constexpr std::size_t slots=trail_slots*max_ghosts;
constexpr std::size_t track_cache=16;

// 16 bytes per bone: root-relative position and a unit quaternion.
struct packed_bone {std::int16_t p[3];std::int16_t q[4];std::int16_t pad;};
static_assert(sizeof(packed_bone)==16);
struct root_position {float x,y,z;};
// Poses are keyed by route time measured on the real clock, and each keeps its
// root bone in world space. Replaying them reproduces exactly what was rendered:
// mixing the render origin with network ticks made walking feet slide.
struct track {
    std::string route_id,model;int bones{};
    std::vector<float> keys;                    // Route seconds, ascending.
    std::vector<root_position> roots;
    std::vector<packed_bone> data;              // keys.size()*bones
};
using bone_data=systems::bones::data;

std::int16_t pack(float v,float scale){return static_cast<std::int16_t>(std::clamp(std::lround(v*scale),-32767l,32767l));}

// Why the last skeleton read failed (diagnostics).
char skeleton_reason[128]{};
// Evaluated world-space skeleton of a pawn, as the onshot capture reads it.
bool read_skeleton(std::uintptr_t pawn,std::vector<bone_data>& out) {
    const auto node=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash));
    if(!node||!*node){std::snprintf(skeleton_reason,sizeof(skeleton_reason),"no scene node");return false;}
    const auto state=*node+SCHEMA("CSkeletonInstance","m_modelState"_hash);
    const auto buffer=memory::safe_read<std::uintptr_t>(state+0x80);
    const auto count=memory::safe_read<int>(state+0x8c);
    if(!buffer||!*buffer||!count||*count<=0||*count>4096) {
        std::snprintf(skeleton_reason,sizeof(skeleton_reason),"bone buffer=%p count=%d",buffer?reinterpret_cast<void*>(*buffer):nullptr,count?*count:-1);
        return false;
    }
    out.resize(static_cast<std::size_t>(std::min(*count,max_bones)));
    unsigned repaired{};
    for(std::size_t i=0;i<out.size();++i) {
        const auto bone=memory::safe_read<bone_data>(*buffer+i*sizeof(bone_data));
        if(!bone) {
            std::snprintf(skeleton_reason,sizeof(skeleton_reason),"bone %zu unreadable (count=%d)",i,*count);
            return false;
        }
        out[i]=*bone;
        const auto& p=out[i].position;const auto& q=out[i].rotation;
        // Some agents (tm_phoenix: 581 bones) leave helper/cloth bones non-finite
        // every frame. Failing the frame dropped EVERY pose of those recordings
        // (no ghost). Collapse the bad bone onto the root instead.
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)
           ||!std::isfinite(q.x)||!std::isfinite(q.y)||!std::isfinite(q.z)||!std::isfinite(q.w)) {
            if(!i){std::snprintf(skeleton_reason,sizeof(skeleton_reason),"root bone non-finite (count=%d)",*count);return false;}
            out[i].position=out[0].position;
            out[i].rotation.x=out[i].rotation.y=out[i].rotation.z=0.f;out[i].rotation.w=1.f;
            ++repaired;
        }
    }
    // More than a quarter broken is not a real pose (mid-spawn, ragdoll swap).
    if(repaired*4>out.size()) {
        std::snprintf(skeleton_reason,sizeof(skeleton_reason),"%u of %zu bones non-finite (count=%d)",repaired,out.size(),*count);
        return false;
    }
    return true;
}

std::optional<math::vector3> pawn_origin(std::uintptr_t pawn) {
    const auto node=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash));
    if(!node||!*node)return std::nullopt;
    return memory::safe_read<math::vector3>(*node+SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash));
}

std::filesystem::path pose_path(const std::string& id) {
    const auto dir=library_directory();return dir.empty()?dir:dir/(id+".pose.bin");
}
template<class T> bool write_span(std::ofstream& out,const std::vector<T>& v) {
    return static_cast<bool>(out.write(reinterpret_cast<const char*>(v.data()),static_cast<std::streamsize>(v.size()*sizeof(T))));
}
template<class T> bool read_span(std::ifstream& in,std::vector<T>& v) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(v.data()),static_cast<std::streamsize>(v.size()*sizeof(T))));
}
bool write_track(const track& t) {
    const auto path=pose_path(t.route_id);if(path.empty())return false;
    std::error_code ec;std::filesystem::create_directories(path.parent_path(),ec);
    auto temp=path;temp+=".tmp";
    {
        std::ofstream out(temp,std::ios::binary|std::ios::trunc);if(!out)return false;
        const std::uint32_t header[]{file_magic,file_version,static_cast<std::uint32_t>(t.bones),
            static_cast<std::uint32_t>(t.keys.size()),static_cast<std::uint32_t>(t.model.size())};
        out.write(reinterpret_cast<const char*>(header),sizeof(header));
        out.write(t.model.data(),static_cast<std::streamsize>(t.model.size()));
        if(!write_span(out,t.keys)||!write_span(out,t.roots)||!write_span(out,t.data)||!out.flush())return false;
    }
    return MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)!=0;
}
bool read_track(const std::string& id,track& t) {
    const auto path=pose_path(id);if(path.empty())return false;
    std::ifstream in(path,std::ios::binary);if(!in)return false;
    std::uint32_t header[5]{};
    // v1 files (frame-indexed, render-origin relative) are ignored: the route
    // shows no ghost until it is recorded again.
    if(!in.read(reinterpret_cast<char*>(header),sizeof(header))||header[0]!=file_magic||header[1]!=file_version
       ||!header[2]||header[2]>max_bones||!header[3]||header[3]>max_samples||!header[4]||header[4]>256)return false;
    t.route_id=id;t.bones=static_cast<int>(header[2]);t.model.resize(header[4]);
    t.keys.resize(header[3]);t.roots.resize(header[3]);t.data.resize(static_cast<std::size_t>(header[3])*header[2]);
    if(!in.read(t.model.data(),static_cast<std::streamsize>(t.model.size()))||!read_span(in,t.keys)||!read_span(in,t.roots)||!read_span(in,t.data))return false;
    return std::all_of(t.keys.begin(),t.keys.end(),[](float k){return std::isfinite(k);})
        &&std::is_sorted(t.keys.begin(),t.keys.end());
}

// Capture state (game thread only).
track capturing;bool was_recording{};
unsigned skeleton_failures{},model_failures{};
float capture_base{};std::chrono::steady_clock::time_point capture_start{};
std::vector<bone_data> scratch;

// Preview state. Tracks are loaded per route by background threads.
std::mutex track_mutex;
std::map<std::string,std::shared_ptr<const track>> tracks;
std::set<std::string> loading,missing;     // Missing: no v2 pose file; not retried.
std::array<features::esp::player::chams::backtrack::object,slots> ghosts{};
// Where each slot's scene object was created. Its culling bounds stay there, so
// a ghost that walks away is recreated at its new position (see on_frame_stage_notify).
std::array<math::vector3,slots> created_at{};
constexpr float recreate_distance=32.f;
std::array<std::atomic<std::uintptr_t>,slots> published{};
std::array<std::atomic<std::uint32_t>,slots> published_tint{};
std::atomic<std::int32_t> published_material{};
std::atomic<unsigned> draws{};              // generate_primitives hits, for diagnostics.
std::vector<bone_data> pose_bones;
std::vector<ghost_pose> poses;

void destroy_slot(std::size_t i){published[i].store(0,std::memory_order_release);ghosts[i].destroy();}
void destroy_all(){for(std::size_t i=0;i<slots;++i)destroy_slot(i);}

void capture(std::uintptr_t pawn) {
    std::string id;std::size_t frames{};float tick{};
    const bool recording=recording_progress(id,frames,tick);
    if(!recording) {
        if(was_recording)diag::writef(diag::level::info,"[movement ghost] capture end id=%s samples=%zu model=%s model_failures=%u skeleton_failures=%u",
            capturing.route_id.c_str(),capturing.keys.size(),capturing.model.c_str(),model_failures,skeleton_failures);
        if(was_recording&&!capturing.keys.empty()) {
            // Persist off the game thread; the route itself is saved by the recorder.
            auto finished=std::make_shared<track>(std::move(capturing));
            {std::scoped_lock lock(track_mutex);tracks[finished->route_id]=finished;missing.erase(finished->route_id);}
            try{std::thread([finished]{if(!write_track(*finished))diag::writef(diag::level::warning,"[movement ghost] pose file write failed id=%s",finished->route_id.c_str());}).detach();}catch(...){}
            diag::writef(diag::level::info,"[movement ghost] captured %zu poses bones=%d model=%s",finished->keys.size(),finished->bones,finished->model.c_str());
        }
        capturing={};was_recording=false;return;
    }
    const auto now=std::chrono::steady_clock::now();
    if(!was_recording||capturing.route_id!=id) {
        capturing={};capturing.route_id=id;capturing.model=features::misc::client_props::model_name(pawn);was_recording=true;
        skeleton_failures=model_failures=0;
        diag::writef(diag::level::info,"[movement ghost] capture start id=%s frames=%zu model=%s",id.c_str(),frames,capturing.model.c_str());
        // Frames recorded before the first capture (e.g. an included approach) precede it.
        capture_base=static_cast<float>(frames-1)*tick;capture_start=now;
    }
    const float key=capture_base+std::chrono::duration<float>(now-capture_start).count();
    if(!capturing.keys.empty()&&key-capturing.keys.back()<sample_spacing*.9f)return;
    if(capturing.keys.size()>=max_samples)return;
    // A transiently unreadable model name must not void the whole recording.
    if(capturing.model.empty()){capturing.model=features::misc::client_props::model_name(pawn);if(capturing.model.empty()){++model_failures;return;}}
    if(!read_skeleton(pawn,scratch)) {
        if(!skeleton_failures++)diag::writef(diag::level::warning,"[movement ghost] skeleton read failed: %s",skeleton_reason);
        return;
    }
    if(!capturing.bones)capturing.bones=static_cast<int>(scratch.size());
    if(static_cast<int>(scratch.size())!=capturing.bones)return; // Model changed mid-route.
    const auto root=scratch.front().position;
    capturing.keys.push_back(key);capturing.roots.push_back({root.x,root.y,root.z});
    for(const auto& b:scratch) {
        const auto len=std::sqrt(b.rotation.x*b.rotation.x+b.rotation.y*b.rotation.y+b.rotation.z*b.rotation.z+b.rotation.w*b.rotation.w);
        const float inv=len>1e-4f?1.f/len:0.f;
        capturing.data.push_back({{pack(b.position.x-root.x,position_scale),pack(b.position.y-root.y,position_scale),pack(b.position.z-root.z,position_scale)},
            {pack(b.rotation.x*inv,32767.f),pack(b.rotation.y*inv,32767.f),pack(b.rotation.z*inv,32767.f),pack(b.rotation.w*inv,32767.f)},0});
    }
}

std::shared_ptr<const track> track_for(const std::string& id) {
    std::scoped_lock lock(track_mutex);
    if(const auto it=tracks.find(id);it!=tracks.end())return it->second;
    if(missing.contains(id)||loading.contains(id)||loading.size()>=2)return nullptr;
    try {
        loading.insert(id);
        std::thread([id]{
            auto t=std::make_shared<track>();const bool ok=read_track(id,*t);
            std::scoped_lock lock(track_mutex);loading.erase(id);
            if(!ok){missing.insert(id);diag::writef(diag::level::info,"[movement ghost] no usable pose file id=%s",id.c_str());return;}
            // Bounded: a long session walking past many routes cannot grow unbounded.
            if(tracks.size()>=track_cache)tracks.clear();
            tracks[id]=std::move(t);
        }).detach();
    }catch(...){loading.erase(id);}
    return nullptr;
}

// World pose at route time `time`, interpolated between the two nearest samples.
void sample(const track& t,float time,std::vector<bone_data>& out) {
    const auto hi=std::lower_bound(t.keys.begin(),t.keys.end(),time);
    const std::size_t b=hi==t.keys.end()?t.keys.size()-1:static_cast<std::size_t>(hi-t.keys.begin());
    const std::size_t a=b?b-1:0;
    const float ka=t.keys[a],kb=t.keys[b];
    const float k=kb>ka?std::clamp((time-ka)/(kb-ka),0.f,1.f):0.f;
    const auto& ra=t.roots[a];const auto& rb=t.roots[b];
    const float root[3]{ra.x+(rb.x-ra.x)*k,ra.y+(rb.y-ra.y)*k,ra.z+(rb.z-ra.z)*k};
    out.resize(static_cast<std::size_t>(t.bones));
    const auto* pa=&t.data[a*t.bones];const auto* pb=&t.data[b*t.bones];
    for(int i=0;i<t.bones;++i) {
        const auto& x=pa[i];const auto& y=pb[i];auto& o=out[static_cast<std::size_t>(i)];
        const auto lerp=[&](std::int16_t u,std::int16_t v){return static_cast<float>(u)+(static_cast<float>(v)-static_cast<float>(u))*k;};
        o.position={root[0]+lerp(x.p[0],y.p[0])/position_scale,root[1]+lerp(x.p[1],y.p[1])/position_scale,root[2]+lerp(x.p[2],y.p[2])/position_scale};
        o.scale=1.f;
        // Shortest-arc nlerp between the two recorded rotations.
        const float dot=static_cast<float>(x.q[0])*y.q[0]+static_cast<float>(x.q[1])*y.q[1]+static_cast<float>(x.q[2])*y.q[2]+static_cast<float>(x.q[3])*y.q[3];
        const float s=dot<0.f?-1.f:1.f;
        float q[4];for(int n=0;n<4;++n)q[n]=static_cast<float>(x.q[n])+(static_cast<float>(y.q[n])*s-static_cast<float>(x.q[n]))*k;
        const float len=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
        if(len<1.f){o.rotation.x=o.rotation.y=o.rotation.z=0.f;o.rotation.w=1.f;continue;}
        o.rotation.x=q[0]/len;o.rotation.y=q[1]/len;o.rotation.z=q[2]/len;o.rotation.w=q[3]/len;
    }
}
// --- Cross-agent retarget -------------------------------------------------
// Every CS2 agent shares the core body bone order 0..23 (pelvis 1, spine 2-4,
// neck/head 6-7, arms 8-15, legs 17-22, spine_4 23: the fixed ids the ESP uses on
// any skin). Bones past that are agent specific (gear, cloth, fingers, face).
// A route recorded with agent A drives the core bones of agent B; each extra
// bone of B keeps its current offset from the nearest core bone of B's live pose.
constexpr std::size_t shared_bones=24;
struct quat {float x,y,z,w;};
quat q_of(const bone_data& b){return {b.rotation.x,b.rotation.y,b.rotation.z,b.rotation.w};}
quat q_mul(quat a,quat b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
quat q_conj(quat q){return {-q.x,-q.y,-q.z,q.w};}
math::vector3 q_rot(quat q,math::vector3 v) {
    // v' = v + 2w(u x v) + 2u x (u x v)
    const float cx=q.y*v.z-q.z*v.y,cy=q.z*v.x-q.x*v.z,cz=q.x*v.y-q.y*v.x;
    const float dx=q.y*cz-q.z*cy,dy=q.z*cx-q.x*cz,dz=q.x*cy-q.y*cx;
    return {v.x+2.f*(q.w*cx+dx),v.y+2.f*(q.w*cy+dy),v.z+2.f*(q.w*cz+dz)};
}
quat q_norm(quat q) {
    const float len=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return len>1e-6f?quat{q.x/len,q.y/len,q.z/len,q.w/len}:quat{0.f,0.f,0.f,1.f};
}
std::vector<bone_data> live_bones,retargeted;
// `recorded` (sampled route pose, other agent) -> pose for the live model.
bool retarget(const std::vector<bone_data>& recorded,const std::vector<bone_data>& live,std::vector<bone_data>& out) {
    if(recorded.size()<shared_bones||live.size()<shared_bones)return false;
    out.resize(live.size());
    for(std::size_t i=0;i<shared_bones;++i)out[i]=recorded[i];
    for(std::size_t j=shared_bones;j<live.size();++j) {
        const auto& lj=live[j];
        std::size_t parent=1;float best=1e30f;
        for(std::size_t p=1;p<shared_bones;++p) {
            const float dx=lj.position.x-live[p].position.x,dy=lj.position.y-live[p].position.y,dz=lj.position.z-live[p].position.z;
            const float d=dx*dx+dy*dy+dz*dz;if(d<best){best=d;parent=p;}
        }
        const auto live_parent=q_norm(q_of(live[parent]));const auto inverse=q_conj(live_parent);
        const math::vector3 delta{lj.position.x-live[parent].position.x,lj.position.y-live[parent].position.y,lj.position.z-live[parent].position.z};
        const auto local_pos=q_rot(inverse,delta);const auto local_rot=q_mul(inverse,q_norm(q_of(lj)));
        const auto ghost_parent=q_norm(q_of(out[parent]));
        const auto offset=q_rot(ghost_parent,local_pos);
        auto& o=out[j];
        o.position={out[parent].position.x+offset.x,out[parent].position.y+offset.y,out[parent].position.z+offset.z};
        o.scale=1.f;
        const auto r=q_norm(q_mul(ghost_parent,local_rot));
        o.rotation.x=r.x;o.rotation.y=r.y;o.rotation.z=r.z;o.rotation.w=r.w;
    }
    return true;
}
std::string slots_model; // Model the live scene objects were created from.

std::uint32_t pack_tint(std::uint8_t r,std::uint8_t g,std::uint8_t b,float alpha) {
    const auto a=static_cast<std::uint32_t>(std::clamp(alpha,0.f,255.f));
    return r|(static_cast<std::uint32_t>(g)<<8)|(static_cast<std::uint32_t>(b)<<16)|(a<<24);
}
}

void on_frame_stage_notify() {
    const auto& cfg=settings::g_movement.m_recorder;
    const auto local=systems::g_local.get();
    const auto pawn=local.is_alive?local.pawn:0;
    if(pawn)capture(pawn);
    else if(was_recording){capturing={};was_recording=false;}

    // Throttled preview diagnostics: which stage drops the ghost.
    static auto last_report=std::chrono::steady_clock::time_point{};
    const bool report=std::chrono::steady_clock::now()-last_report>std::chrono::seconds(2);
    if(report)last_report=std::chrono::steady_clock::now();
    const auto origin=pawn?pawn_origin(pawn):std::nullopt;
    if(!pawn||!origin||!systems::g_view.has_camera()||!ghost_now({origin->x,origin->y,origin->z},poses)) {
        if(report&&pawn&&cfg.ghost.value)diag::writef(diag::level::info,"[movement ghost] preview idle: origin=%d camera=%d routes=0",origin?1:0,systems::g_view.has_camera()?1:0);
        destroy_all();return;
    }
    const auto model=features::misc::client_props::model_name(pawn);
    // Scene objects clone the pawn's model: an agent swap needs fresh ones.
    if(model!=slots_model){destroy_all();slots_model=model;}
    // Live skeleton of the current agent, needed only to retarget other agents' routes.
    bool live_ok=false,live_read=false;
    const auto base=cfg.ghost_color.value;
    const auto material=cfg.ghost_walls.value?settings::esp::to_occluded_cham(cfg.ghost_material.value)
        :settings::esp::to_visible_cham(cfg.ghost_material.value);
    published_material.store(static_cast<std::int32_t>(material),std::memory_order_relaxed);
    const auto trail=static_cast<std::size_t>(std::clamp(cfg.ghost_trail.value,0,static_cast<int>(trail_slots)-1));
    const float gap=std::clamp(cfg.ghost_trail_gap.value,.03f,.3f);

    std::array<bool,slots> used{};
    std::size_t ghost_index=0;
    for(const auto& pose:poses) {
        if(ghost_index>=max_ghosts)break;
        const auto t=track_for(pose.route_id);
        if(report)diag::writef(diag::level::info,"[movement ghost] preview route=%s track=%d track_model=%s pawn_model=%s",
            pose.route_id.c_str(),t?1:0,t?t->model.c_str():"-",model.c_str());
        if(!t)continue;
        // Same agent: the recorded skeleton drives every bone. Other agent: retarget.
        const bool foreign=t->model!=model;
        if(foreign) {
            if(!cfg.ghost_any_agent.value||static_cast<std::size_t>(t->bones)<shared_bones)continue;
            if(!live_read){live_read=true;live_ok=read_skeleton(pawn,live_bones)&&live_bones.size()>=shared_bones;}
            if(!live_ok)continue;
        }
        const auto rgb=cfg.ghost_speed_color.value?speed_rgb(pose.speed):recorder::rgb{base.r,base.g,base.b};
        const float head_alpha=static_cast<float>(base.a)*(pose.finished?.5f:1.f);
        for(std::size_t i=0;i<=trail;++i) {
            const float at=pose.time-static_cast<float>(i)*gap;
            // Trail copies sit behind the ghost; they collapse into it at the start.
            if(i&&at<=0.f)continue;
            const auto slot=ghost_index*trail_slots+i;
            auto& ghost=ghosts[slot];
            sample(*t,at,pose_bones);
            if(foreign){if(!retarget(pose_bones,live_bones,retargeted))continue;pose_bones.swap(retargeted);}
            const auto& root=pose_bones.front().position;
            if(ghost.scene_object) {
                const float dx=root.x-created_at[slot].x,dy=root.y-created_at[slot].y,dz=root.z-created_at[slot].z;
                if(dx*dx+dy*dy+dz*dz>recreate_distance*recreate_distance)destroy_slot(slot);
            }
            if(!ghost.scene_object) {
                ghost.create(pawn,&root);created_at[slot]=root;
                if(!ghost.scene_object){if(report)diag::writef(diag::level::info,"[movement ghost] scene object create failed slot=%zu",slot);continue;}
                ghost.active=true;
            }
            ghost.setup_bones(pose_bones.data(),static_cast<int>(pose_bones.size()));
            const float fade=i?.65f*(1.f-static_cast<float>(i)/static_cast<float>(trail+1)):1.f;
            published_tint[slot].store(pack_tint(rgb.r,rgb.g,rgb.b,head_alpha*fade),std::memory_order_relaxed);
            published[slot].store(ghost.scene_object,std::memory_order_release);
            used[slot]=true;
        }
        ++ghost_index;
    }
    for(std::size_t i=0;i<slots;++i)if(!used[i]&&(ghosts[i].scene_object||published[i].load(std::memory_order_relaxed)))destroy_slot(i);
    if(report) {
        std::vector<bone_data> probe;
        const bool readable=read_skeleton(pawn,probe);
        diag::writef(diag::level::info,"[movement ghost] pawn skeleton %s",readable?"readable":skeleton_reason);
        std::size_t live{};for(const auto u:used)live+=u?1:0;
        diag::writef(diag::level::info,"[movement ghost] preview drawn objects=%zu draws_2s=%u material=%u",live,draws.exchange(0),static_cast<unsigned>(material));
    }
}

void on_level_shutdown() {
    destroy_all();capturing={};was_recording=false;
}

bool lookup(std::uintptr_t scene_object,style& out) {
    if(!scene_object)return false;
    for(std::size_t i=0;i<slots;++i)if(published[i].load(std::memory_order_acquire)==scene_object) {
        draws.fetch_add(1,std::memory_order_relaxed);
        const auto v=published_tint[i].load(std::memory_order_relaxed);
        out={static_cast<std::uint8_t>(v),static_cast<std::uint8_t>(v>>8),static_cast<std::uint8_t>(v>>16),static_cast<std::uint8_t>(v>>24),
            static_cast<settings::esp::cham_ids>(published_material.load(std::memory_order_relaxed))};
        return true;
    }
    return false;
}
}
