#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/memory/memory.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

namespace features::esp::player {
    void footprints::clear() {
        const std::scoped_lock lock(m_mutex);
        m_tracker.clear();
    }
    void footprints::on_death(std::uintptr_t event) {
        const auto getter=PATTERN(patterns::game_event_get_pawn);
        if(!event || !getter) return;
        const cstypes::event_hash key{0,"userid"};
        const auto pawn=memory::call<std::uintptr_t>(getter,event,&key);
        const std::scoped_lock lock(m_mutex);
        // o rastro ate o corpo fica; so para de gerar pegada nova
        m_tracker.walkers.erase(pawn);
    }
    // Game thread (stage 6, junto do sound esp): amostra a posicao de cada
    // inimigo vivo e solta uma pegada a cada "spacing" unidades andadas.
    void footprints::update() {
        const auto& cfg=settings::g_esp.m_player.m_footprints;
        const auto local=systems::g_local.get();
        if(!cfg.enabled.value || !local.is_valid()) {clear();return;}
        const auto now=footprint_detail::clock::now();
        {
            const std::scoped_lock lock(m_mutex);
            m_tracker.sync(local.view_pawn(),local.view_team);
            m_tracker.prune(now,cfg.lifetime.value);
        }
        const int pawn_offset=SCHEMA("CBasePlayerController","m_hPawn"_hash);
        const int team_offset=SCHEMA("C_BaseEntity","m_iTeamNum"_hash);
        const int health_offset=SCHEMA("C_BaseEntity","m_iHealth"_hash);
        const int node_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
        const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
        const int flags_offset=SCHEMA("C_BaseEntity","m_fFlags"_hash);
        if(pawn_offset<=0 || team_offset<=0 || health_offset<=0 || node_offset<=0 || origin_offset<=0 || flags_offset<=0) return;

        std::vector<std::uintptr_t> enemies;
        std::size_t checked=0;
        for(const auto& player:systems::g_entities.get_by_type(systems::entities::type::player)) {
            if(checked++>=64) break;
            if(!player.ptr || player.ptr==local.controller || player.ptr==local.view_controller()) continue;
            const auto handle=memory::safe_read<std::uint32_t>(player.ptr+pawn_offset).value_or(0xffffffff);
            const auto pawn=systems::g_entities.lookup(handle);
            if(!pawn || pawn==local.pawn || pawn==local.view_pawn()) continue;
            const auto team=memory::safe_read<std::uint8_t>(pawn+team_offset).value_or(0);
            if(team<2 || !local.is_this_other_team(team)) continue;
            if(memory::safe_read<int>(pawn+health_offset).value_or(0)<=0) continue;
            enemies.push_back(pawn);
        }

        const float spacing=std::clamp(cfg.spacing.value,12.0f,80.0f);
        for(const auto pawn:enemies) {
            const auto node=memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0);
            const auto position=node?memory::safe_read<footprint_detail::point>(node+origin_offset):std::nullopt;
            const auto flags=memory::safe_read<std::uint32_t>(pawn+flags_offset);
            if(!position || !flags) continue;
            footprint_detail::print p{};
            bool emit=false;
            {
                const std::scoped_lock lock(m_mutex);
                emit=m_tracker.sample(pawn,*position,(*flags&1)!=0,spacing,now,p);
            }
            if(!emit) continue;
            // cola no chao de verdade (rampa/escada) — igual ao sound esp
            const math::vector3 origin{position->x,position->y,position->z};
            const auto floor=systems::g_tracing.trace(origin+math::vector3{0,0,8},origin-math::vector3{0,0,48},pawn);
            if(!floor.all_solid && std::isfinite(floor.fraction) && floor.fraction>=0 && floor.fraction<1 && floor.normal.z>=0.25f) {
                p.origin={floor.end_pos.x+floor.normal.x*0.5f,floor.end_pos.y+floor.normal.y*0.5f,floor.end_pos.z+floor.normal.z*0.5f};
                p.normal={floor.normal.x,floor.normal.y,floor.normal.z};
            } else {
                p.origin.z+=0.5f;
            }
            const std::scoped_lock lock(m_mutex);
            m_tracker.push(p);
        }
        const std::scoped_lock lock(m_mutex);
        std::erase_if(m_tracker.walkers,[&](const auto& e){return std::find(enemies.begin(),enemies.end(),e.first)==enemies.end();});
    }
    void footprints::on_render(xdraw::draw_list& list) {
        const auto& cfg=settings::g_esp.m_player.m_footprints;
        const auto local=systems::g_local.get();
        if(!cfg.enabled.value || !local.is_valid()) {clear();return;}
        if(!systems::g_view.has_camera()) return;
        const auto now=footprint_detail::clock::now();
        std::vector<footprint_detail::print> prints;
        {
            const std::scoped_lock lock(m_mutex);
            m_tracker.sync(local.view_pawn(),local.view_team);
            m_tracker.prune(now,cfg.lifetime.value);
            prints=m_tracker.prints;
        }
        const auto matrix=systems::g_view.matrix();
        const auto [width,height]=xdraw::viewport_size();
        auto* glow=cfg.glow.value?&xdraw::get_glow(xdraw::layer::bottom):nullptr;
        for(const auto& p:prints) {
            if(player_list::hidden_pawn(p.source)) continue;
            footprint_detail::draw_print(list,glow,p,matrix,width,height,cfg.size.value,cfg.lifetime.value,cfg.color.value,now);
        }
    }
}
