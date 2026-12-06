#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/movement/recorder_format.hpp>
#include "../footstep_native.hpp"

namespace features::esp::player {
    namespace {
        hooking::mid native_footstep;
        void __fastcall footstep_emitted(hooking::mid_context& context) {

            if(!settings::g_esp.m_player.m_sound.enabled.value) return;
            const auto point=memory::safe_read<sound_detail::point>(context.rsp+sound_detail::native::point_stack_offset);
            if(point) g_sound.on_native_step(context.rbx,*point);
        }
    }
    void sound::install_hook() {
        if(native_footstep.is_enabled()) return;
        const auto entry=memory::resolve_pattern(sound_detail::native::pattern);
        const auto bytes=entry?memory::safe_read<std::array<std::uint8_t,0x650>>(entry):std::nullopt;
        if(!bytes || !sound_detail::native::compatible(*bytes)) {
            logging::console::print(xs("[sound esp v2] native footstep layout unavailable; event fallback only\n"));
            return;
        }
        if(!native_footstep.create(reinterpret_cast<void*>(entry+sound_detail::native::hook_offset),&footstep_emitted) || !native_footstep.enable()) {
            native_footstep.reset();
            logging::console::print(xs("[sound esp v2] native footstep hook failed; event fallback only\n"));
            return;
        }
        logging::console::print(xs("[sound esp v2] native audio submission hook ready\n"));
    }
    void sound::shutdown_hook() { native_footstep.reset(); clear(); }
    void sound::clear() {
        const std::scoped_lock lock(m_mutex);
        m_history.clear();m_pending.clear();m_motion.clear();m_jumps.clear();
    }
    void sound::on_native_step(std::uintptr_t pawn,sound_detail::point position) {
        if(!pawn || !sound_detail::finite(position) || !settings::g_esp.m_player.m_sound.enabled.value) return;
        ++m_native_steps;
        const std::scoped_lock lock(m_mutex);
        if(m_pending.size()>=sound_detail::capacity) m_pending.erase(m_pending.begin());
        m_pending.push_back({pawn,position,{0,0,1},sound_detail::clock::now()});
    }
    void sound::on_footstep(std::uintptr_t event) {
        if(!settings::g_esp.m_player.m_sound.enabled.value || !event) return;
        ++m_event_steps;
        // Installed != delivering: some player paths never reach the native
        // hook. Always accept game events; history deduplicates the two sources.
        const auto getter=PATTERN(patterns::game_event_get_pawn);
        if(!getter) {++m_invalid_events;return;}
        const cstypes::event_hash key{0,"userid"};
        const auto pawn=memory::call<std::uintptr_t>(getter,event,&key);
        const int node_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
        const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
        if(!pawn || node_offset<=0 || origin_offset<=0) {++m_invalid_events;return;}
        const auto node=memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0);
        const auto position=node?memory::safe_read<sound_detail::point>(node+origin_offset):std::nullopt;
        if(!position || !sound_detail::finite(*position)) {++m_invalid_events;return;}
        const std::scoped_lock lock(m_mutex);
        if(m_pending.size()>=sound_detail::capacity) m_pending.erase(m_pending.begin());
        m_pending.push_back({pawn,*position,{0,0,1},sound_detail::clock::now()});
        ++m_queued_events;
    }
    void sound::update() {
        const auto& cfg=settings::g_esp.m_player.m_sound;
        const auto local=systems::g_local.get();
        if(!cfg.enabled.value || !local.is_valid()) {clear();m_preview.store(false,std::memory_order_relaxed);return;}
        const auto now=sound_detail::clock::now();
        const float life=sound_detail::duration(cfg.duration.value);
        const bool jump_land=cfg.jump_land.value;
        std::vector<sound_detail::mark> pending;
        {
            const std::scoped_lock lock(m_mutex);
            pending.swap(m_pending);
            m_history.sync(local.view_pawn(),local.view_team);
            m_motion.sync(local.view_pawn(),local.view_team);
            m_motion.prune(now);
            if(!jump_land) m_jumps.clear();
        }
        const int velocity_offset=SCHEMA("C_BaseEntity","m_vecVelocity"_hash);
        // Horizontal speed (color by speed) and a fixed particle seed per mark.
        const auto stamp=[&](sound_detail::mark& mark) {
            if(velocity_offset>0 && mark.type==sound_detail::kind::step) {
                const auto velocity=memory::safe_read<sound_detail::point>(mark.source+velocity_offset);
                if(velocity && sound_detail::finite(*velocity)) mark.speed=std::clamp(std::hypot(velocity->x,velocity->y),0.0f,3500.0f);
            }
            mark.seed=static_cast<float>((++m_seed*2654435761u)&0xffffu)/65535.0f;
        };
        // Native audio can run on animation workers. Resolve live identity and
        // team only here on the game thread; no engine pointer follows into Present.
        const int pawn_offset=SCHEMA("CBasePlayerController","m_hPawn"_hash);
        const int team_offset=SCHEMA("C_BaseEntity","m_iTeamNum"_hash);
        const int health_offset=SCHEMA("C_BaseEntity","m_iHealth"_hash);
        if(pawn_offset>0 && team_offset>0 && health_offset>0) {
            std::unordered_set<std::uintptr_t> enemies;
            std::size_t checked=0;
            for(const auto& player:systems::g_entities.get_by_type(systems::entities::type::player)) {
                if(checked++>=64) break;
                if(!player.ptr || player.ptr==local.controller || player.ptr==local.view_controller()) continue;
                const auto handle=memory::safe_read<std::uint32_t>(player.ptr+pawn_offset).value_or(0xffffffff);
                const auto pawn=systems::g_entities.lookup(handle);
                if(!pawn || pawn==local.pawn || pawn==local.view_pawn()) continue;
                const auto team=memory::safe_read<std::uint8_t>(pawn+team_offset).value_or(0);
                if(team>=2 && local.is_this_other_team(team) && memory::safe_read<int>(pawn+health_offset).value_or(0)>0) enemies.insert(pawn);
            }
            for(auto mark:pending) {
                if(!enemies.contains(mark.source)) {++m_filtered_steps;continue;}
                if(sound_detail::age(mark,now)>=life) {++m_expired_steps;continue;}
                const math::vector3 position{mark.origin.x,mark.origin.y,mark.origin.z};
                const auto floor=systems::g_tracing.trace(position+math::vector3{0,0,8},position-math::vector3{0,0,48},mark.source);
                mark=sound_detail::ground_mark(mark,{floor.end_pos.x,floor.end_pos.y,floor.end_pos.z},
                    {floor.normal.x,floor.normal.y,floor.normal.z},floor.fraction,floor.all_solid);
                if(mark.normal.x==0 && mark.normal.y==0 && mark.normal.z==1 && (floor.all_solid || floor.fraction>=1)) ++m_floor_fallbacks;
                stamp(mark);
                const std::scoped_lock lock(m_mutex);
                m_history.push(mark,cfg.trail.value,life);++m_accepted_steps;
            }
            const int node_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
            const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
            const int flags_offset=SCHEMA("C_BaseEntity","m_fFlags"_hash);
            const int walking_offset=SCHEMA("C_CSPlayerPawn","m_bIsWalking"_hash);
            if(node_offset>0 && origin_offset>0 && flags_offset>0 && walking_offset>0) for(const auto pawn:enemies) {
                const auto node=memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0);
                const auto position=node?memory::safe_read<sound_detail::point>(node+origin_offset):std::nullopt;
                const auto flags=memory::safe_read<std::uint32_t>(pawn+flags_offset);
                const auto walking=memory::safe_read<bool>(pawn+walking_offset);
                if(!position || !flags || !walking) continue;
                ++m_enemy_samples;
                bool emit=false;
                {
                    const std::scoped_lock lock(m_mutex);
                    emit=m_motion.sample(pawn,*position,(*flags&1)!=0,*walking || (*flags&2)!=0,now);
                    // An actual event wins over the estimate, including the first
                    // frame where the movement tracker learns this player's origin.
                    for(const auto& mark:m_history.marks) if(!mark.estimated && mark.source==pawn && sound_detail::age(mark,now)<.35f) {
                        m_motion.heard(pawn,now);emit=false;break;
                    }
                }
                if(!emit) continue;
                const math::vector3 origin{position->x,position->y,position->z};
                const auto floor=systems::g_tracing.trace(origin+math::vector3{0,0,8},origin-math::vector3{0,0,48},pawn);
                auto mark=sound_detail::ground_mark({pawn,*position,{0,0,1},now},
                    {floor.end_pos.x,floor.end_pos.y,floor.end_pos.z},{floor.normal.x,floor.normal.y,floor.normal.z},floor.fraction,floor.all_solid);
                mark.estimated=true;
                stamp(mark);
                const std::scoped_lock lock(m_mutex);
                m_history.push(mark,cfg.trail.value,life);++m_motion_steps;
            }
            // Jump / land (ex "jump / land effects"): FL_ONGROUND transitions of
            // the same enemies become sound marks in the configured style.
            if(jump_land && node_offset>0 && origin_offset>0 && flags_offset>0) {
                {const std::scoped_lock lock(m_mutex);m_jumps.begin();}
                for(const auto pawn:enemies) {
                    const auto node=memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0);
                    const auto position=node?memory::safe_read<sound_detail::point>(node+origin_offset):std::nullopt;
                    const auto flags=memory::safe_read<std::uint32_t>(pawn+flags_offset);
                    if(!position || !flags || !sound_detail::finite(*position)) continue;
                    const auto velocity=velocity_offset>0?memory::safe_read<sound_detail::point>(pawn+velocity_offset):std::nullopt;
                    std::array<sound_detail::jump_event,2> events{};
                    int count=0;
                    {
                        const std::scoped_lock lock(m_mutex);
                        count=m_jumps.sample(pawn,*position,(*flags&1)!=0,velocity?&*velocity:nullptr,now,events);
                    }
                    for(int i=0;i<count;++i) {
                        const auto& e=events[i];
                        const math::vector3 origin{e.at.x,e.at.y,e.at.z};
                        const auto floor=systems::g_tracing.trace(origin+math::vector3{0,0,8},origin-math::vector3{0,0,72},pawn);
                        auto mark=sound_detail::ground_mark({pawn,e.at,{0,0,1},now},
                            {floor.end_pos.x,floor.end_pos.y,floor.end_pos.z},{floor.normal.x,floor.normal.y,floor.normal.z},floor.fraction,floor.all_solid);
                        mark.type=e.type;mark.scale=e.scale;mark.speed=e.speed;
                        stamp(mark);
                        const std::scoped_lock lock(m_mutex);
                        m_history.push(mark,cfg.trail.value,life);
                    }
                }
                const std::scoped_lock lock(m_mutex);
                m_jumps.end();
            }
            const std::scoped_lock lock(m_mutex);
            std::erase_if(m_motion.entries,[&](const auto& entry){return !enemies.contains(entry.first);});
        }
        // "test" button: a strong landing under whoever the camera follows.
        if(m_preview.exchange(false,std::memory_order_acq_rel)) {
            const int node_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
            const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
            const auto pawn=local.view_pawn();
            const auto node=pawn && node_offset>0?memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0):0;
            const auto position=node && origin_offset>0?memory::safe_read<sound_detail::point>(node+origin_offset):std::nullopt;
            if(position && sound_detail::finite(*position)) {
                const math::vector3 origin{position->x,position->y,position->z};
                const auto floor=systems::g_tracing.trace(origin+math::vector3{0,0,8},origin-math::vector3{0,0,72},pawn);
                auto mark=sound_detail::ground_mark({pawn,*position,{0,0,1},now},
                    {floor.end_pos.x,floor.end_pos.y,floor.end_pos.z},{floor.normal.x,floor.normal.y,floor.normal.z},floor.fraction,floor.all_solid);
                mark.type=sound_detail::kind::land;mark.scale=sound_detail::jump_tracker::land_scale(550.0f);
                stamp(mark);
                const std::scoped_lock lock(m_mutex);
                m_history.push(mark,true,life);
            }
        }
        if(now-m_log_time>=std::chrono::seconds(5)) {
            m_log_time=now;
            // Contadores so no amphs_init.log (antes spammava o console do jogo a cada 5 s).
            diag::writef(diag::level::debug,"%s",std::format("[sound esp v4] native={} events={} queued_events={} invalid_events={} filtered={} expired={} accepted={} floor_fallback={} rendered={} hook={} enemy_samples={} motion={}",
                m_native_steps.exchange(0),m_event_steps.exchange(0),m_queued_events.exchange(0),m_invalid_events.exchange(0),
                m_filtered_steps.exchange(0),m_expired_steps.exchange(0),m_accepted_steps.exchange(0),m_floor_fallbacks.exchange(0),m_rendered_steps.exchange(0),native_footstep.is_enabled(),m_enemy_samples.exchange(0),m_motion_steps.exchange(0)).c_str());
        }
    }
    void sound::on_death(std::uintptr_t event) {
        const auto getter=PATTERN(patterns::game_event_get_pawn);
        if(!event || !getter) return;
        const cstypes::event_hash key{0,"userid"};
        const auto pawn=memory::call<std::uintptr_t>(getter,event,&key);
        const std::scoped_lock lock(m_mutex);
        m_history.erase(pawn);
        m_motion.entries.erase(pawn);
        m_jumps.walkers.erase(pawn);
        std::erase_if(m_pending,[&](const auto& mark){return mark.source==pawn;});
    }
    void sound::on_render(xdraw::draw_list& list) {
        const auto& cfg=settings::g_esp.m_player.m_sound;
        const auto local=systems::g_local.get();
        if(!cfg.enabled.value || !local.is_valid()) {clear();return;}
        // A transient missing camera skips drawing, not the collected footsteps.
        if(!systems::g_view.has_camera()) return;
        const auto now=sound_detail::clock::now();
        const float life=sound_detail::duration(cfg.duration.value);
        std::vector<sound_detail::mark> marks;
        {
            const std::scoped_lock lock(m_mutex);
            m_history.sync(local.view_pawn(),local.view_team);
            m_history.prune(now,cfg.trail.value,life);
            marks=m_history.marks;
        }
        const auto matrix=systems::g_view.matrix();
        const auto [width,height]=xdraw::viewport_size();
        auto* glow=cfg.glow.value?&xdraw::get_glow(xdraw::layer::bottom):nullptr;
        const int style=std::clamp(cfg.style.value,0,static_cast<int>(settings::esp::player::sound_esp::k_style_count)-1);
        for(const auto& mark:marks) {
            if(player_list::hidden_pawn(mark.source)) continue;
            auto color=cfg.color.value;
            if(cfg.speed_color.value) {
                const auto rgb=features::movement::recorder::speed_rgb(mark.speed);
                color=xdraw::color{rgb.r,rgb.g,rgb.b,color.a};
            }
            const auto before=list.vertices.size();
            sound_detail::draw_mark(list,glow,mark,matrix,width,height,style,cfg.radius.value,color,now,life);
            if(list.vertices.size()>before) ++m_rendered_steps;
        }
    }
}
