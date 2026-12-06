#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../movement_wish_keys.hpp"
#include "../mesh_spots.hpp"
#include "../texture_bug_strafe.hpp"

// Texture Bug - wall strafe (texture_bug_strafe.hpp). Runs right after pixel
// surf and yields to anything that drove the command first (pixel surf,
// edge bug, jump bug, mesh climb) and to attacks (the push turns the yaw).
namespace features::movement {
    namespace {
        struct tb_stats {
            unsigned cmds{}, airborne{}, yielded{}, drove{}, ring{}, fan{}, lower{}, held{}, none{};
            unsigned glide_ticks{}, glides{};
            float gap_sum{}, speed_sum{}, turn_sum{};
            unsigned traces{};
            float us_sum{}, us_peak{};
            std::chrono::steady_clock::time_point next{};
        };

        void flush(tb_stats& s) {
            const auto now=std::chrono::steady_clock::now();
            if(now<s.next) return;
            const auto next=now+std::chrono::seconds(5);
            if(!s.drove && !s.yielded) {s={};s.next=next;return;}
            const float n=static_cast<float>(std::max(1u,s.drove));
            diag::writef(diag::level::info,
                "[tb wall] cmds=%u airborne=%u yielded=%u drove=%u found=(ring=%u,fan=%u,lower=%u,held=%u,none=%u)"
                " gap_avg=%.2f speed_avg=%.1f turn_avg=%.2f glide_ticks=%u glides=%u traces=%u us_avg=%.1f us_peak=%.1f",
                s.cmds,s.airborne,s.yielded,s.drove,s.ring,s.fan,s.lower,s.held,s.none,
                s.gap_sum/n,s.speed_sum/n,s.turn_sum/n,s.glide_ticks,s.glides,s.traces,
                s.us_sum/static_cast<float>(std::max(1u,s.airborne)),s.us_peak);
            s={};
            s.next=next;
        }

        struct tb_wall {
            float normal_yaw{}, gap{};
            math::vector3 normal{};
            bool valid{};
        };
    }

    void texture_bug::on_create_move(systems::input::usercmd* cmd)
    {
        static tb_stats stats{};
        // Buttons this feature sent (edges against what the server saw, hand
        // back on the first command it does not drive) - see movement_wish_keys.hpp.
        static detail::sent_buttons sent{};
        struct flush_guard { ~flush_guard() { flush(stats); } } flusher{};
        m_active_this_tick=false;
        bool keep_sent=false;
        struct sent_guard {
            detail::sent_buttons& s; systems::input::usercmd* cmd; const bool& keep;
            ~sent_guard() {
                if(keep) return;
                if(cmd) s.hand_back(cmd->buttons.value,cmd->buttons.value_changed,cmd->command_number);
                else s={};
            }
        } hand_back{sent,cmd,keep_sent};
        if(!cmd || !settings::g_movement.texture_bug.value || features::movement_safe_blocked()) {m_state={};return;}
        ++stats.cmds;
        const auto local=systems::g_local.get();
        if(!local.pawn || !local.is_alive) {m_state={};return;}
        const auto& state=systems::g_prediction.pre();
        if(state.flags & cstypes::entity_flags::on_ground) {m_state={};return;}
        const auto move_type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        if(!move_type || *move_type==cstypes::move_type::ladder || *move_type==cstypes::move_type::noclip
            || *move_type==cstypes::move_type::observer) {m_state={};return;}
        const auto origin=state.networked_origin;
        const auto velocity=state.networked_velocity;
        if(!detail::finite_vector(origin) || !detail::finite_vector(velocity) || !detail::finite_vector(state.last_movement_impulses)) return;
        auto& st=m_state;
        if(st.pawn!=local.pawn || cmd->command_number-st.command!=1) st={};
        st.pawn=local.pawn;st.command=cmd->command_number;
        ++stats.airborne;
        const auto t0=std::chrono::steady_clock::now();
        struct time_guard {
            tb_stats& s; std::chrono::steady_clock::time_point start;
            ~time_guard() {
                const float us=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-start).count();
                s.us_sum+=us;s.us_peak=std::max(s.us_peak,us);
            }
        } timer{stats,t0};

        // Glide detector of the reference (chat once per glide, re-armed by a
        // real fall). Counted only on commands this feature drove last tick, so
        // a jump apex or a pixel surf hang is not announced as a texture bug.
        const float speed=std::hypot(velocity.x,velocity.y);
        const bool glide=st.drove_last && speed>=detail::tb_min_speed && detail::tb_glide_vz(velocity.z,st.last_vz);
        const bool impact=st.drove_last && st.last_vz<-7.f && speed>=detail::tb_min_speed
            && (std::fabs(velocity.z)<=.5f || (velocity.z>=-7.5f && velocity.z<=-5.5f));
        st.glide_ticks=glide ? st.glide_ticks+1 : 0;
        if(glide) ++stats.glide_ticks;
        if(!glide && velocity.z<-20.f) st.notified=false;
        if((impact || st.glide_ticks>=2) && !st.notified) {
            st.notified=true;++stats.glides;
            m_announce.store(std::max(1,static_cast<int>(speed+.5f)));
        }
        st.last_vz=velocity.z;
        st.drove_last=false;

        // Other owners of this command.
        if(g_pixel_surf.active_this_tick() || g_edgebug.active_this_tick() || g_jumpbug.active_this_tick()
            || mesh_spots::climb_active_this_tick()
            || (cmd->buttons.value & (cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack))) {
            ++stats.yielded;return;
        }
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if(!base || !base->viewangles() || !std::isfinite(base->viewangles()->x()) || !std::isfinite(base->viewangles()->y())) return;
        const int count=base->subtick_moves_size();
        if(count<0 || count>=28) return;
        for(int i=0;i<count;++i) if(!base->mutable_subtick_moves(i)) return;
        const auto probe=detail::make_contact_probe(local.pawn);
        if(!probe) return;

        const float view_yaw=detail::tb_yaw(base->viewangles()->y());
        const float ref_yaw=speed>=detail::tb_min_speed
            ? std::atan2(velocity.y,velocity.x)*(180.f/std::numbers::pi_v<float>) : view_yaw;
        float magic=settings::g_movement.texture_bug_magic.value;
        {
            // The magic only works under the air cap (the add is cap - v.wish).
            const auto cap_var=CONVAR("sv_air_max_wishspeed");
            const float cap=cap_var ? cap_var->get<float>() : 30.f;
            if(!std::isfinite(magic) || magic<=0.f) magic=detail::tb_magic_default;
            if(std::isfinite(cap) && cap>1.f) magic=std::min(magic,cap-.01f);
        }
        const float turn=detail::tb_turn_angle(speed,magic);
        const float max_gap=std::clamp(settings::g_movement.texture_bug_distance.value,detail::tb_min_gap,detail::tb_max_gap);

        const auto& box=probe->bbox;
        const float ext_x=std::max(-box.mins.x,box.maxs.x),ext_y=std::max(-box.mins.y,box.maxs.y);
        auto thin=*probe;
        thin.bbox={{-detail::tb_thin_half,-detail::tb_thin_half,detail::tb_thin_bottom},
            {detail::tb_thin_half,detail::tb_thin_half,detail::tb_thin_top}};
        // One ray from the centre: hit -> wall normal and the gap from the hull
        // side to the face (the thin box stops tb_thin_half short of it).
        const auto cast=[&](const math::vector3& from,float yaw,float reach,tb_wall& out) {
            const float a=yaw*(std::numbers::pi_v<float>/180.f);
            const math::vector3 d{std::cos(a),std::sin(a),0.f};
            const float extent=std::fabs(d.x)*ext_x+std::fabs(d.y)*ext_y;
            const float length=extent+reach;
            ++stats.traces;
            const auto r=thin.trace(from,from+d*length);
            if(r.all_solid || !std::isfinite(r.fraction) || r.fraction<=0.f || r.fraction>=1.f || !detail::finite_vector(r.normal)) return false;
            if(std::fabs(r.normal.z)>detail::tb_wall_flat) return false;
            const float flat=std::hypot(r.normal.x,r.normal.y);
            if(!(flat>.5f)) return false;
            const math::vector3 n{r.normal.x/flat,r.normal.y/flat,0.f};
            // Centre to the face along the normal, minus the hull's extent on it.
            const float centre=r.fraction*length*-(d.x*n.x+d.y*n.y)+detail::tb_thin_half*(std::fabs(n.x)+std::fabs(n.y));
            const float gap=centre-(std::fabs(n.x)*ext_x+std::fabs(n.y)*ext_y);
            if(!std::isfinite(gap) || gap>max_gap) return false;
            out={std::atan2(n.y,n.x)*(180.f/std::numbers::pi_v<float>),gap,n,true};
            return true;
        };
        // Ring all around, then a longer fan ahead of the motion (it sees the
        // wall a tick earlier at speed). Nearest face wins in each pass.
        const auto scan=[&](const math::vector3& from,int& source) {
            tb_wall best{};
            for(int i=0;i<detail::tb_ring_rays;++i) {
                tb_wall w{};
                if(cast(from,static_cast<float>(i)*(360.f/detail::tb_ring_rays),max_gap,w) && (!best.valid || w.gap<best.gap)) best=w;
            }
            if(best.valid) {source=0;return best;}
            const float reach=std::clamp(speed/64.f+max_gap,max_gap,max_gap*3.f);
            for(int i=0;i<=detail::tb_fan_rays;++i) {
                tb_wall w{};
                const float yaw=ref_yaw-90.f+(180.f/detail::tb_fan_rays)*static_cast<float>(i);
                if(cast(from,yaw,reach,w) && (!best.valid || w.gap<best.gap)) best=w;
            }
            if(best.valid) source=1;
            return best;
        };
        int source=-1;
        auto wall=scan(origin,source);
        bool lower=false;
        if(!wall.valid) {wall=scan(origin-math::vector3{0.f,0.f,detail::tb_scan_lower},source);lower=wall.valid;}

        float parallel{};
        bool left{};
        if(wall.valid) {
            parallel=detail::tb_pick_parallel(wall.normal_yaw,ref_yaw,st.locked_parallel,st.locked);
            left=detail::tb_wall_left(parallel,wall.normal.x,wall.normal.y);
            st.locked=true;st.locked_parallel=parallel;st.locked_left=left;st.lost_ticks=0;
            ++(lower ? stats.lower : source==0 ? stats.ring : stats.fan);
            stats.gap_sum+=wall.gap;
        } else if(st.locked && ++st.lost_ticks<=detail::tb_lock_keep) {
            parallel=st.locked_parallel;left=st.locked_left;
            ++stats.held;stats.gap_sum+=max_gap;
        } else {
            st.locked=false;++stats.none;
            return;
        }

        const float wish_yaw=detail::tb_wish_yaw(parallel,left,turn);
        const auto key=detail::encode_world_wish(wish_yaw,view_yaw,st.key);
        if(key.index<0) return;
        const auto angles=base->mutable_viewangles();
        if(!angles) return;
        const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
        if(!step) return;
        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        // The whole tick is this push: the user's key presses/releases inside
        // the tick would bend it (sv_quantize_movement_input honours full keys).
        for(int i=0;i<count;++i) {
            const auto old=base->mutable_subtick_moves(i);
            old->set_analog_forward_delta(0.f);old->set_analog_left_delta(0.f);
            old->set_yaw_delta(0.f);old->set_button(old->button() & ~movement_buttons);
        }
        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
        angles->set_y(detail::tb_yaw(view_yaw+key.yaw_delta));
        angles->set_z(0.f);
        step->set_when(0.f);step->set_button(0);step->set_pressed(false);step->set_yaw_delta(0.f);
        step->set_analog_forward_delta(key.forward-state.last_movement_impulses.x);
        step->set_analog_left_delta(key.left-state.last_movement_impulses.y);
        base->set_forwardmove(key.forward);base->set_leftmove(key.left);
        sent.send(cmd->buttons.value,cmd->buttons.value_changed,movement_buttons,
            (key.forward>0.f ? cstypes::command_buttons::in_forward : 0)
            | (key.forward<0.f ? cstypes::command_buttons::in_back : 0)
            | (key.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
            | (key.left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn,cmd->command_number);
        keep_sent=true;
        st.key=key.index;
        st.drove_last=true;
        m_active_this_tick=true;
        ++stats.drove;stats.speed_sum+=speed;stats.turn_sum+=turn;
    }
}
