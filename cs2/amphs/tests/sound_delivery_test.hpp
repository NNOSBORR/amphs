// Only engine services are simulated; delivery/filter/render bodies are extracted
// unchanged from production. A registered but idle hook reproduces the live log.
#include <utilities/memory/memory.hpp>
namespace sound_fixture {
    using point=features::esp::sound_detail::point;
    struct node { std::uintptr_t padding{}; point origin{20,30,0}; };
    struct pawn { std::uintptr_t padding{}, scene_node{}; int health{100}; std::uint8_t team{3}; std::uint32_t flags{1}; bool walking{}; };
    struct controller { std::uintptr_t padding{}; std::uint32_t handle{1}; };
    inline node contact;
    inline pawn enemy{0,reinterpret_cast<std::uintptr_t>(&contact),100,3};
    inline controller enemy_controller;
    inline std::uintptr_t event_pawn= reinterpret_cast<std::uintptr_t>(&enemy);
    inline std::uintptr_t __fastcall get_pawn(std::uintptr_t,const cstypes::event_hash*) { return event_pawn; }
    inline int schema(const char*,std::uint64_t name) {
        if(name=="m_pGameSceneNode"_hash) return offsetof(pawn,scene_node);
        if(name=="m_vecAbsOrigin"_hash) return offsetof(node,origin);
        if(name=="m_hPawn"_hash) return offsetof(controller,handle);
        if(name=="m_iHealth"_hash) return offsetof(pawn,health);
        if(name=="m_iTeamNum"_hash) return offsetof(pawn,team);
        if(name=="m_fFlags"_hash) return offsetof(pawn,flags);
        if(name=="m_bIsWalking"_hash) return offsetof(pawn,walking);
        return 0;
    }
}
namespace systems {
    struct local_state {
        std::uintptr_t pawn{10},controller{20};int view_team{2};bool valid{true};
        bool is_valid()const{return valid;}
        std::uintptr_t view_pawn()const{return pawn;}
        std::uintptr_t view_controller()const{return controller;}
        bool is_this_other_team(int team)const{return team!=view_team;}
    };
    inline struct { local_state state; local_state get()const{return state;} } g_local;
    struct entities { enum class type {player}; };
    inline struct {
        struct entry {std::uintptr_t ptr;};
        auto get_by_type(entities::type)const {return std::array{entry{reinterpret_cast<std::uintptr_t>(&sound_fixture::enemy_controller)}};}
        std::uintptr_t lookup(std::uint32_t handle)const{return handle==1?reinterpret_cast<std::uintptr_t>(&sound_fixture::enemy):0;}
    } g_entities;
    inline struct {
        struct result {math::vector3 end_pos{},normal{};float fraction{1};bool all_solid{};};
        result trace(math::vector3,math::vector3,std::uintptr_t)const{return {};}
    } g_tracing;
    inline struct {
        bool camera{true};
        bool has_camera()const{return camera;}
        auto matrix()const {return std::array<std::array<float,4>,4>{{{.006f,0,0,0},{0,.004f,.01f,0},{0,0,1,0},{0,0,0,1}}};}
    } g_view;
}
namespace player_list {
    inline bool hide_fixture_player{};
    bool hidden_pawn(std::uintptr_t pawn) {return hide_fixture_player && pawn==sound_fixture::event_pawn;}
}
namespace logging::console { template<class... T> void print(const char*,T...){} }
namespace features::esp::player {
    inline struct {bool enabled{true};bool is_enabled()const{return enabled;}} native_footstep;
}
#undef SCHEMA
#undef PATTERN
#define SCHEMA(c,n) sound_fixture::schema(c,n)
#define PATTERN(...) reinterpret_cast<std::uintptr_t>(&sound_fixture::get_pawn)
#include "sound_delivery_under_test.inc"
#undef SCHEMA
#undef PATTERN

static void run_sound_delivery_test() {
    using namespace features::esp;
    auto& cfg=settings::g_esp.m_player.m_sound;
    cfg.enabled.value=true;cfg.glow.value=false;cfg.trail.value=true;cfg.color.value={120,160,255,255};
    {
        player::test_sound sound;
        sound.update(); // No game event or native callback at all, as in Aim Botz log.
        require(sound.m_history.marks.empty(),"Initial presence alone is not a step");
        const auto advance=[&](float distance) {
            for(auto& [id,s]:sound.m_motion.entries) {
                s.sampled-=std::chrono::milliseconds(20);s.pulse-=std::chrono::milliseconds(20);
                s.heard-=std::chrono::milliseconds(20);s.moved-=std::chrono::milliseconds(20);
            }
            for(auto& m:sound.m_history.marks) m.born-=std::chrono::milliseconds(20);
            sound_fixture::contact.origin.x+=distance;sound.update();
        };
        for(int i=0;i<25;++i) advance(4);
        require(sound.m_history.marks.size()>=2,"Running enemies with zero sound callbacks must emit repeated movement fallback rings");
        xdraw::draw_list list;sound.on_render(list);
        require(!list.vertices.empty(),"Zero-event movement fallback must reach the production circle renderer");
        const auto before=sound.m_history.marks.size();
        for(int i=0;i<10;++i) advance(0);
        require(sound.m_history.marks.size()==before,"Stationary enemies must not create steps");
        sound_fixture::enemy.flags=0;
        for(int i=0;i<10;++i) advance(4);
        require(sound.m_history.marks.size()==before,"Airborne movement must not create steps");
        sound_fixture::enemy.flags=1;sound_fixture::enemy.walking=true;
        for(int i=0;i<10;++i) advance(4);
        require(sound.m_history.marks.size()==before,"Silent walking must not create estimated sounds");
        sound_fixture::enemy.walking=false;advance(1000);
        require(sound.m_history.marks.size()==before,"Teleporting must not create a step");
        sound.on_death(1);
        require(sound.m_motion.entries.empty() && sound.m_history.marks.empty(),"Death must clear motion fallback state and rings");
        sound_fixture::contact.origin={20,30,0};
    }
    for(bool hook_enabled:{true,false}) {
        player::test_sound sound;
        player::native_footstep.enabled=hook_enabled;
        sound.on_footstep(1);
        require(sound.m_pending.size()==1,"A registered but idle native hook must not discard actual game events");
        sound.update();
        require(sound.m_history.marks.size()==1,"Enemy event must survive identity/team filtering and missing-floor trace");
        xdraw::draw_list list;
        sound.on_render(list);
        require(!list.vertices.empty(),"Production event -> queue -> update -> render must produce a circle");
        player_list::hide_fixture_player=true;
        xdraw::draw_list hidden;sound.on_render(hidden);
        require(hidden.vertices.empty(),"Disable visuals suppresses existing sound marks immediately");
        player_list::hide_fixture_player=false;
        sound.on_native_step(sound_fixture::event_pawn,sound_fixture::contact.origin);
        sound.update();
        require(sound.m_history.marks.size()==1,"Event plus native callback must not double the same footstep");
        sound.m_history.marks.front().born-=std::chrono::milliseconds(400);
        sound_fixture::contact.origin.x+=10;
        sound.on_footstep(1);sound.update();
        require(sound.m_history.marks.size()==2,"Repeated running footsteps must keep producing trail marks");
        systems::g_view.camera=false;sound.on_render(list);
        require(sound.m_history.marks.size()==2,"Temporary missing camera must preserve captured steps");
        systems::g_view.camera=true;
        sound.on_death(1);require(sound.m_history.marks.empty(),"Death removes captured steps");
        sound_fixture::enemy.team=2;sound.on_footstep(1);sound.update();
        require(sound.m_history.marks.empty(),"Friendly footsteps must not produce enemy circles");
        sound_fixture::enemy.team=3;
        sound.on_footstep(1);sound.m_pending.front().born-=std::chrono::milliseconds(350);sound.update();
        require(sound.m_history.marks.size()==1,"A delayed frame must not discard an unexpired footstep");
        sound.clear();cfg.enabled.value=false;sound.on_footstep(1);sound.update();
        require(sound.m_pending.empty() && sound.m_history.marks.empty(),"Disabled Sound ESP must clear and ignore incoming steps");
        cfg.enabled.value=true;
    }
    std::cout<<"PASS: production event delivery with idle/absent native hook, native/event dedup, enemy filter, failed-floor retention, repeated steps, delayed frames, camera loss, death, disable and circle generation\n";
}
