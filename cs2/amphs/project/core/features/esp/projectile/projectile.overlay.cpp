#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "../world_geometry.hpp"
#include "../projectile_state.hpp"
#include "../indicator_layout.hpp"
#include "../smoke_volume.hpp"
#include "../inferno_predict.hpp"
#include <protection/game_addresses.hpp>

namespace features::esp::projectile {

	namespace detail {


		constexpr auto fade_speed{ 3.0f };
		constexpr auto anchor_world_offset_z{ 80.0f };


		static world_geometry::clip_point clip_position( const math::vector3& p )
		{
			const auto m = systems::g_view.matrix( );
			return { m[0][0]*p.x+m[0][1]*p.y+m[0][2]*p.z+m[0][3],
				m[1][0]*p.x+m[1][1]*p.y+m[1][2]*p.z+m[1][3],
				m[3][0]*p.x+m[3][1]*p.y+m[3][2]*p.z+m[3][3] };
		}
		static std::vector<float> project_polygon( std::span<const math::vector3> world )
		{
			std::vector<world_geometry::clip_point> input;
			for (const auto& p : world) input.push_back(clip_position(p));
			const auto clipped = world_geometry::clip_near(input);
			const auto [w,h] = xdraw::viewport_size();
			std::vector<float> result;
			for (auto p : clipped) {
				result.push_back(w*0.5f*(1.0f+p.x/p.w));
				result.push_back(h*0.5f*(1.0f-p.y/p.w));
			}
			return result;
		}
		static void world_line( xdraw::draw_list& list, math::vector3 a, math::vector3 b, xdraw::color color, float thickness )
		{
			auto p=clip_position(a), q=clip_position(b);
			if (!world_geometry::finite(p) || !world_geometry::finite(q) || (p.w<0.1f && q.w<0.1f)) return;
			if (p.w<0.1f) p=world_geometry::mix(p,q,(0.1f-p.w)/(q.w-p.w));
			if (q.w<0.1f) q=world_geometry::mix(q,p,(0.1f-q.w)/(p.w-q.w));
			const auto [w,h]=xdraw::viewport_size();
			const std::array<float,4> points{ w*0.5f*(1+p.x/p.w),h*0.5f*(1-p.y/p.w),w*0.5f*(1+q.x/q.w),h*0.5f*(1-q.y/q.w) };
			list.polyline(points,color,false,thickness);
		}
		static xdraw::color opacity( xdraw::color c, float scale )
		{
			c.a=static_cast<std::uint8_t>(std::clamp(c.a*scale,0.0f,255.0f)); return c;
		}
		static float pulse( bool animated )
		{
			const auto time=std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
			return animated ? 0.94f + 0.06f*std::sin(static_cast<float>(std::fmod(time,1000.0))*1.8f) : 1.0f;
		}

		static bool finite(const math::vector3& p)
		{ return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
		static float effect_remaining(int tick, float lifetime)
		{
			const auto globals=memory::safe_read<std::uintptr_t>(addresses::globals::global_vars).value_or(0);
			const float time=globals?memory::safe_read<float>(globals+0x30).value_or(-1.0f):-1.0f;
			return projectile_state::remaining(tick,time,lifetime).value_or(-1.0f);
		}
		static math::vector3 floor_point(math::vector3 p, std::uintptr_t entity, math::vector3* normal=nullptr)
		{
			const auto trace=systems::g_tracing.trace(p+math::vector3{0,0,12},p-math::vector3{0,0,192},entity);
			if(!trace.all_solid && trace.fraction<1.0f && trace.normal.z>0.25f && finite(trace.end_pos))
			{
				if(normal) *normal=trace.normal;
				return trace.end_pos+math::vector3{0,0,1.5f};
			}
			return p+math::vector3{0,0,1.5f};
		}
		static void world_path(xdraw::draw_list& list, std::span<const fire_contour::point> path,xdraw::color color,float thickness)
		{
			std::vector<float> points;points.reserve(path.size()*2);
			const auto [w,h]=xdraw::viewport_size();
			const auto flush=[&] {
				if(points.size()>=4) list.polyline(points,color,false,thickness);
				points.clear();
			};
			for(const auto& p:path) {
				const auto clip=clip_position({p.x,p.y,p.z});
				if(!world_geometry::finite(clip) || clip.w<.1f) {flush();continue;}
				points.push_back(w*.5f*(1+clip.x/clip.w));points.push_back(h*.5f*(1-clip.y/clip.w));
			}
			flush();
		}
	} // namespace detail

	void overlay::on_render( xdraw::draw_list& draw_list, xdraw::draw_list& middle_draw_list )
	{
		if ( !systems::g_view.has_camera() )
		{
			this->m_indicator_states.clear();
			this->m_smoke_states.clear();
			this->m_fire_contours.clear();
			this->m_predicted_fires.clear();
			return;
		}
		const auto& overlay_cfg = settings::g_esp.m_projectile.m_overlay;
		this->add_predicted_infernos( draw_list );

		for ( const auto& projectile : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
		{
			if ( projectile.schema_hash == "C_Inferno"_hash )
			{
				if ( overlay_cfg.is_active( 5 ) || overlay_cfg.is_active( 3 ) || overlay_cfg.m_indicator.get_group( 1 ).enabled.value || overlay_cfg.m_indicator.get_group( 1 ).effect_icon.value || overlay_cfg.m_indicator.get_group( 1 ).effect_timer.value )
				{
					this->add_inferno( draw_list, middle_draw_list, projectile, overlay_cfg.m_infernos );
				}
				continue;
			}

			const auto info = this->get_info( projectile );
			if ( !info.valid( ) || info.detonated )
			{
				continue;
			}

			if(info.smoke_active)
			{
				if(info.distance<=overlay_cfg.get_group(2).max_distance.value) {
					if(overlay_cfg.m_smoke_area.enabled.value) add_smoke_area(draw_list,info);
					// Schema supplies the start tick, not smoke lifetime: mark this estimate.
					constexpr float lifetime=18.0f;
					add_world_indicator(middle_draw_list,info.origin,false,overlay_cfg.m_indicator.get_group(4),
						"smokegrenade",detail::effect_remaining(info.effect_tick_begin,lifetime),lifetime,true);
				}
				continue;
			}

			const auto& cfg = overlay_cfg.get_group( info.group_id );
			if ( !overlay_cfg.is_active( info.group_id ) || info.distance > cfg.max_distance )
			{
				continue;
			}

			const auto screen = systems::g_view.project( info.origin );
			if ( !systems::g_view.projection_valid( screen ) )
			{
				continue;
			}

			this->add_label( middle_draw_list, screen, info, cfg );
		}

		std::unordered_set<std::uintptr_t> active_smokes,active_fires;
		for(const auto& e:systems::g_entities.get_by_type(systems::entities::type::projectile))
		{
			if(e.schema_hash=="C_SmokeGrenadeProjectile"_hash) active_smokes.insert(e.ptr);
			if(e.schema_hash=="C_Inferno"_hash) active_fires.insert(e.ptr);
		}
		std::erase_if(m_smoke_states,[&](const auto& p){return !active_smokes.contains(p.first);});
		std::erase_if(m_fire_contours,[&](const auto& p){return !active_fires.contains(p.first);});
		this->add_landing_indicators( middle_draw_list );
	}

	void overlay::add_smoke_area(xdraw::draw_list& list, const info& info)
	{
		const auto& cfg=settings::g_esp.m_projectile.m_overlay.m_smoke_area;
		const float radius=std::clamp(cfg.radius.value,80.0f,220.0f);
		auto& cache=m_smoke_states[info.entity];
		// Formato real (grade de voxels). Fade do neverwin: cresce em 1,5 s e
		// some de 17 a 22 s. Sem layout/volume cai no circulo estimado abaixo.
		{
			constexpr float lifetime=22.0f;
			const float remaining=detail::effect_remaining(info.effect_tick_begin,lifetime);
			const float elapsed=remaining>=0?lifetime-remaining:3.0f;
			const auto smooth=[](float t){t=std::clamp(t,0.0f,1.0f);return t*t*(3.0f-2.0f*t);};
			const float fade=smooth((elapsed-0.1f)/1.4f)*smooth((elapsed-22.0f)/-5.0f);
			if(fade<=0.0f) return;
			if(add_smoke_voxels(list,info,cache,detail::pulse(cfg.animate.value)*fade)) return;
		}
		if(cache.tick!=info.effect_tick_begin || cache.radius!=radius || (cache.source-info.origin).length_sqr()>1.0f || cache.points.empty())
		{
			cache.tick=info.effect_tick_begin; cache.radius=radius; cache.source=info.origin;
			cache.center=detail::floor_point(info.origin,info.entity);
			cache.points.clear();
			for(int i=0;i<96;++i) {
				const float angle=2.0f*std::numbers::pi_v<float>*i/96.0f;
				cache.points.push_back(detail::floor_point(cache.center+math::vector3{std::cos(angle)*radius,std::sin(angle)*radius,0},info.entity));
			}
		}
		const float remaining=detail::effect_remaining(info.effect_tick_begin,18.0f);
		const float fade=remaining>=0?std::clamp(remaining/1.25f,0.0f,1.0f):1.0f;
		const float alpha=detail::pulse(cfg.animate.value)*fade;
		for(std::size_t i=0;i<cache.points.size();++i) {
			const auto a=cache.points[i], b=cache.points[(i+1)%cache.points.size()];
			// Skip ledges instead of drawing upright faces between floors.
			if(std::fabs(a.z-b.z)>24.0f || std::fabs(a.z-cache.center.z)>48.0f || std::fabs(b.z-cache.center.z)>48.0f) continue;
			detail::world_line(list,a,b,detail::opacity(cfg.outline_color.value,alpha*.8f),1.0f);
			if(cfg.glow.value) detail::world_line(xdraw::get_glow(),a,b,detail::opacity(cfg.outline_color.value,alpha*cfg.glow_strength.value),3.0f);
			const std::array<math::vector3,3> triangle{cache.center,a,b};
			const auto polygon=detail::project_polygon(triangle);
			// Shared triangle edges must not receive AA fringes (visible spokes).
			if(polygon.size()>=6) list.convex_filled(polygon,detail::opacity(cfg.fill_color.value,alpha),false);
		}
	}

	void overlay::add_world_indicator(xdraw::draw_list& list, const math::vector3& position, bool fire,
		const settings::esp::projectile::overlay::indicator::group& cfg, const char* icon,
		float remaining, float lifetime, bool effect, int self_damage, int enemy_damage, bool estimated, int flags)
	{
		if(!detail::finite(position)) return;
		const auto& overlay=settings::g_esp.m_projectile.m_overlay;
		const auto group=fire?3u:2u;
		const bool inherited_icon=effect && overlay.is_active(group) &&
			overlay.get_group(group).display.value!=settings::esp::projectile::overlay::group::display_type::text;
		const bool effect_visible=cfg.effect_icon.value || cfg.effect_timer.value || inherited_icon || cfg.enabled.value;
		if(effect ? !effect_visible : !cfg.enabled.value) return;
		const auto anchor=position+math::vector3{0,0,effect?detail::anchor_world_offset_z:0.0f};
		const auto projected=systems::g_view.project_full(anchor);
		const auto [w,h]=xdraw::viewport_size();
		const bool on_screen=projected.on_screen && projected.screen.x>=52 && projected.screen.x<=w-52 &&
			projected.screen.y>=52 && projected.screen.y<=h-90;
		const auto frac=remaining>=0 && lifetime>0 ? std::clamp(remaining/lifetime,0.0f,1.0f) : 1.0f;
		// Match enemy OOF's player origin AND yaw. g_view.origin() is read from a
		// different render structure and cannot be combined with the input yaw.
		const bool have_origin=systems::g_frame_data.valid();
		const auto delta=have_origin?position-systems::g_frame_data.origin():math::vector3{};
		const float meters=have_origin?std::sqrt(delta.length_sqr())*0.01905f:-1.0f;
		if(on_screen) {
			add_indicator(list,projected.screen.x,projected.screen.y,0,false,frac,1,fire,cfg,icon,remaining,self_damage,enemy_damage,effect,estimated,flags,meters);
			return;
		}
		if(!cfg.offscreen.value || !have_origin) return;
		const auto bearing=indicator_layout::bearing(delta.x,delta.y,systems::g_input.get_view_angles().y);
		if(!bearing) return;
		const float angle=*bearing;
		const float size=(!fire && (self_damage>=0 || enemy_damage>=0))?std::max(32.0f,cfg.offscreen_size.value):cfg.offscreen_size.value;
		const auto center=indicator_layout::offscreen(w,h,angle,cfg.offscreen_radius_x.value,cfg.offscreen_radius_y.value,size,cfg.arrow_height.value);
		add_indicator(list,center.x,center.y,angle,true,frac,1,fire,cfg,icon,remaining,self_damage,enemy_damage,effect,estimated,flags,meters);
	}

	void overlay::add_landing_indicators( xdraw::draw_list& draw_list )
	{
		const auto now = std::chrono::steady_clock::now( );
		const auto delta_time = xdraw::delta_time( );

		const auto [screen_w, screen_h] = xdraw::viewport_size( );

		const auto sw = static_cast< float >( screen_w );
		const auto sh = static_cast< float >( screen_h );

		const auto center_x = sw * 0.5f;
		const auto center_y = sh * 0.5f;

		std::unordered_set<std::uintptr_t> seen;

		const auto& ind = settings::g_esp.m_projectile.m_overlay.m_indicator;
		int damage_budget = 2;

		for ( const auto& gren : features::misc::g_projectile_trajectory.in_flight( ) )
		{
			if ( !gren.traj.valid || gren.detonated )
			{
				continue;
			}

			const auto is_he = gren.weapon_hash == "weapon_hegrenade"_hash;
			const auto is_molotov = gren.weapon_hash == "weapon_molotov"_hash || gren.weapon_hash == "weapon_incgrenade"_hash;

			const auto is_flash = gren.weapon_hash == "weapon_flashbang"_hash;
			const auto is_smoke = gren.weapon_hash == "weapon_smokegrenade"_hash;
			const auto is_decoy = gren.weapon_hash == "weapon_decoy"_hash;
			if ( !is_he && !is_molotov && !is_flash && !is_smoke && !is_decoy ) continue;
			const auto group_id = is_molotov ? 1u : is_flash ? 3u : is_smoke ? 4u : is_decoy ? 5u : 0u;
			const auto icon = is_flash ? "flashbang" : is_smoke ? "smokegrenade" : is_decoy ? "decoy" : "hegrenade";
			const auto& cfg = ind.get_group( group_id );

			const auto overlay_group = is_molotov ? 3u : is_flash ? 1u : is_smoke ? 2u : is_decoy ? 4u : 0u;
			const auto distance = std::sqrt( ( gren.traj.end_pos - systems::g_view.origin( ) ).length_sqr( ) ) * 0.01905f;
			if ( !cfg.enabled.value || !std::isfinite( gren.traj.duration ) || gren.traj.duration <= 0.0f ||
				distance > settings::g_esp.m_projectile.m_overlay.get_group( overlay_group ).max_distance.value )
			{
				continue;
			}

			seen.insert( gren.entity );

			auto& state = this->m_indicator_states[ gren.entity ];
			state.was_active = true;
			state.fade_alpha = 1.0f;

			const auto elapsed = std::chrono::duration<float>( now - gren.throw_time ).count( );

			if ( is_he && ( cfg.damage_self.value || cfg.damage_enemy.value ) && damage_budget > 0 &&
				std::chrono::duration<float>( now - state.damage_updated ).count( ) >= 0.15f )
			{
				--damage_budget;
				state.self_damage = state.enemy_damage = 0;
				state.self_lethal = state.enemy_lethal = false;
				for ( const auto& damage : features::misc::g_projectile_trajectory.estimate_he_damage( gren.traj.end_pos ) )
					if ( damage.is_self ) { state.self_damage = std::max( state.self_damage, damage.damage ); state.self_lethal |= damage.is_lethal; }
					else { state.enemy_damage = std::max( state.enemy_damage, damage.damage ); state.enemy_lethal |= damage.is_lethal; }
				state.damage_updated = now;
			}
			const auto self_damage = is_he && cfg.damage_self.value && state.damage_updated != std::chrono::steady_clock::time_point{} ? state.self_damage : -1;
			const auto enemy_damage = is_he && cfg.damage_enemy.value && state.damage_updated != std::chrono::steady_clock::time_point{} ? state.enemy_damage : -1;
			const int flags = ( self_damage > 0 && state.self_lethal ? k_self_lethal : 0 ) | ( enemy_damage > 0 && state.enemy_lethal ? k_enemy_lethal : 0 );
			const auto remaining = std::max( 0.0f, gren.traj.duration - elapsed );
			add_world_indicator(draw_list,gren.traj.end_pos,is_molotov,cfg,icon,remaining,gren.traj.duration,false,self_damage,enemy_damage,true,flags);
		}

		for ( auto it = this->m_indicator_states.begin( ); it != this->m_indicator_states.end( ); )
		{
			if ( seen.contains( it->first ) )
			{
				++it;
				continue;
			}

			it->second.fade_alpha -= detail::fade_speed * delta_time;

			if ( it->second.fade_alpha <= 0.0f )
			{
				it = this->m_indicator_states.erase( it );
			}
			else
			{
				++it;
			}
		}
	}

	void overlay::draw_he_preview(xdraw::draw_list& list,const math::vector3& position,int self_damage,int enemy_damage)
	{
		const auto projected=systems::g_view.project_full(position);
		if(!projected.on_screen) return;
		const auto& cfg=settings::g_esp.m_projectile.m_overlay.m_indicator.get_group(0);
		add_indicator(list,projected.screen.x,projected.screen.y,0,false,1,1,false,cfg,"hegrenade",-1,self_damage,enemy_damage,false,true);
	}


	void overlay::add_inferno(xdraw::draw_list& list, xdraw::draw_list& middle,
		const systems::entities::cached& entity, const settings::esp::projectile::overlay::infernos& cfg)
	{
		const int count_offset=SCHEMA("C_Inferno","m_fireCount"_hash);
		const int positions_offset=SCHEMA("C_Inferno","m_firePositions"_hash);
		const int burning_offset=SCHEMA("C_Inferno","m_bFireIsBurning"_hash);
		const int post_offset=SCHEMA("C_Inferno","m_bInPostEffectTime"_hash);
		if(count_offset<=0 || positions_offset<=0 || burning_offset<=0 || post_offset<=0) return;
		if(memory::safe_read<bool>(entity.ptr+post_offset).value_or(true)) return;
		const int count=std::clamp(memory::safe_read<int>(entity.ptr+count_offset).value_or(0),0,64);
		const auto& overlay=settings::g_esp.m_projectile.m_overlay;
		std::vector<math::vector3> centers;
		std::vector<fire_contour::cell> cells;
		math::vector3 average{};
		const int width_offset=SCHEMA("C_Inferno","m_maxFireHalfWidth"_hash);
		const float raw_width=width_offset>0?memory::safe_read<float>(entity.ptr+width_offset).value_or(38.0f):38.0f;
		// Expand each patch outward to cover the visible flame fringe, without
		// moving its ground anchor or changing the thin outline and timer.
		const float patch_radius=std::isfinite(raw_width)&&raw_width>=8.0f&&raw_width<=80.0f?raw_width:38.0f;
		const float radius=std::min(patch_radius+28.0f,100.0f);
		const int normal_offset=SCHEMA("C_Inferno","m_BurnNormal"_hash);
		const int parent_offset=SCHEMA("C_Inferno","m_fireParentPositions"_hash);
		for(int i=0;i<count;++i) {
			if(!memory::safe_read<bool>(entity.ptr+burning_offset+i).value_or(false)) continue;
			const auto position=memory::safe_read<math::vector3>(entity.ptr+positions_offset+i*sizeof(math::vector3));
			if(!position || !detail::finite(*position)) continue;
			math::vector3 normal{0,0,1};
			if(normal_offset>0) normal=memory::safe_read<math::vector3>(entity.ptr+normal_offset+i*sizeof(math::vector3)).value_or(normal);
			if(!detail::finite(normal) || normal.z<0.5f) normal={0,0,1};
			const auto center=*position+math::vector3{0,0,1.5f};
			centers.push_back(center); average=average+center;
			auto parent=parent_offset>0?memory::safe_read<math::vector3>(entity.ptr+parent_offset+i*sizeof(math::vector3)).value_or(*position):*position;
			parent=parent+math::vector3{0,0,1.5f};
			cells.push_back({{center.x,center.y,center.z},{parent.x,parent.y,parent.z},{normal.x,normal.y,normal.z},radius});
		}
		if(centers.empty()) return; // Extinguished fire must lose its marker immediately.
		average=average*(1.0f/static_cast<float>(centers.size()));
		if((average-systems::g_view.origin()).length_sqr()>std::pow(overlay.get_group(3).max_distance.value/0.01905f,2.0f)) return;
		const float alpha=detail::pulse(cfg.animate.value);
		// lethal = queima o local (inimigo, o proprio, time com friendly fire)
		const int owner_offset=SCHEMA("C_BaseEntity","m_hOwnerEntity"_hash);
		const bool lethal=fire_lethal(owner_offset>0?memory::safe_read<std::uint32_t>(entity.ptr+owner_offset).value_or(0):0);
		const auto& fill_color=lethal?cfg.fill_color.value:cfg.safe_fill_color.value;
		const auto& outline_color=lethal?cfg.outline_color.value:cfg.safe_outline_color.value;
		if(overlay.inferno.value) {
			auto& contour=m_fire_contours[entity.ptr];
			const auto now=std::chrono::steady_clock::now();
			if(contour.source!=cells && (contour.source.empty() || std::chrono::duration<float>(now-contour.updated).count()>=0.1f)) {
				contour.source=cells;
				const auto ground=fire_contour::ground_cells(cells,[&](fire_contour::point center,fire_contour::point& out_normal) {
					math::vector3 normal{0,0,1};
					const auto point=detail::floor_point({center.x,center.y,center.z-1.5f},entity.ptr,&normal);
					out_normal={normal.x,normal.y,normal.z};
					return fire_contour::point{point.x,point.y,point.z};
				});
				contour.outline=fire_contour::build(ground,&contour.fill,12.0f);
				contour.paths=fire_contour::paths(contour.outline);
				contour.updated=now;
			}
			for(const auto& triangle:contour.fill) {
				const std::array<math::vector3,3> world{{
					{triangle[0].x,triangle[0].y,triangle[0].z},
					{triangle[1].x,triangle[1].y,triangle[1].z},
					{triangle[2].x,triangle[2].y,triangle[2].z}}};
				const auto polygon=detail::project_polygon(world);
				if(polygon.size()>=6) list.convex_filled(polygon,detail::opacity(fill_color,alpha),false);
			}
			const float thickness=std::clamp(cfg.outline_thickness.value,.5f,1.5f);
			for(const auto& path:contour.paths) {
				detail::world_path(list,path,detail::opacity(outline_color,alpha*.5f),thickness);
				if(cfg.glow.value) detail::world_path(xdraw::get_glow(),path,detail::opacity(outline_color,alpha*cfg.glow_strength.value*.25f),thickness+1);
			}
		}
		const int lifetime_offset=SCHEMA("C_Inferno","m_nFireLifetime"_hash);
		float raw_lifetime=lifetime_offset>0?memory::safe_read<float>(entity.ptr+lifetime_offset).value_or(0.0f):0.0f;
		// O campo ja apareceu como inteiro (segundos): lido como float vira um
		// denormal e o timer caia sempre na estimativa de 7 s.
		if(!(std::isfinite(raw_lifetime) && raw_lifetime>0.5f && raw_lifetime<60.0f) && lifetime_offset>0) {
			const int as_int=memory::safe_read<int>(entity.ptr+lifetime_offset).value_or(0);
			if(as_int>0 && as_int<60) raw_lifetime=static_cast<float>(as_int);
		}
		const bool estimated=!(std::isfinite(raw_lifetime) && raw_lifetime>0.5f && raw_lifetime<60);
		const float lifetime=estimated?7.0f:raw_lifetime;
		const int tick_offset=SCHEMA("C_Inferno","m_nFireEffectTickBegin"_hash);
		const int tick=tick_offset>0?memory::safe_read<int>(entity.ptr+tick_offset).value_or(0):0;
		add_world_indicator(middle,average,true,overlay.m_indicator.get_group(1),"molotov",
			detail::effect_remaining(tick,lifetime),lifetime,true,-1,-1,estimated);
	}

	void overlay::add_label( xdraw::draw_list& draw_list, const math::vector2& screen, const info& info, const settings::esp::projectile::overlay::group& cfg )
	{
		static constexpr const char* k_names[ ]{ "he", "flash", "smoke", "molotov", "decoy" };
		static constexpr std::uint32_t k_hashes[ ]{ "C_HEGrenadeProjectile"_hash, "C_FlashbangProjectile"_hash, "C_SmokeGrenadeProjectile"_hash, "C_MolotovProjectile"_hash, "C_DecoyProjectile"_hash };

		const auto show_icon = cfg.display == settings::esp::projectile::overlay::group::display_type::icon || cfg.display == settings::esp::projectile::overlay::group::display_type::text_and_icon;
		const auto show_text = cfg.display == settings::esp::projectile::overlay::group::display_type::text || cfg.display == settings::esp::projectile::overlay::group::display_type::text_and_icon;
		auto y = screen.y;

		if ( show_icon )
		{
			const auto ico = systems::g_icons.get( k_hashes[ info.group_id ], 0.35f );
			if ( ico && ico->texture )
			{
				const auto iw = static_cast< float >( ico->width );
				const auto ih = static_cast< float >( ico->height );
				const auto ix = std::floorf( screen.x - iw * 0.5f );
				const auto iy = std::floorf( y - ih * 0.5f );

				constexpr auto outline{ xdraw::color{ 0, 0, 0, 255 } };

				draw_list.image( ix - 1.0f, iy, iw, ih, ico->texture.Get( ), outline );
				draw_list.image( ix + 1.0f, iy, iw, ih, ico->texture.Get( ), outline );
				draw_list.image( ix, iy - 1.0f, iw, ih, ico->texture.Get( ), outline );
				draw_list.image( ix, iy + 1.0f, iw, ih, ico->texture.Get( ), outline );
				draw_list.image( ix, iy, iw, ih, ico->texture.Get( ), cfg.icon_color );

				y += ih * 0.5f + 1.0f;
			}
		}

		if ( show_text )
		{
			xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

			const auto name = k_names[ info.group_id ];
			const auto [w, h] = xdraw::measure_text( name );
			draw_list.text( std::floorf( screen.x - w * 0.5f ), std::floorf( y ), name, cfg.text_color, xdraw::text_style::outlined );

			xdraw::pop_font( );
		}
	}

	overlay::info overlay::get_info( const systems::entities::cached& entity )
	{
		info info{};
		info.entity = entity.ptr;
		info.schema_hash = entity.schema_hash;
		info.group_id = this->get_projectile_group( entity.schema_hash );

		if ( !info.entity || info.group_id == UINT32_MAX )
		{
			return info;
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( info.entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			info.entity = 0;
			return info;
		}

		info.origin = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
		info.distance = systems::g_view.origin( ).distance( info.origin ) * 0.01905f;

		if ( info.group_id == 0 || info.group_id == 1 )
		{
			const auto explode_tick = memory::read<int>( info.entity + SCHEMA( "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"_hash ) );
			info.detonated = explode_tick > 0;
		}
		else if ( info.group_id == 2 )
		{
			info.effect_tick_begin = memory::read<int>( info.entity + SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash ) );
			info.smoke_active = memory::read<bool>( info.entity + SCHEMA( "C_SmokeGrenadeProjectile", "m_bDidSmokeEffect"_hash ) ) && info.effect_tick_begin>0;
			if(info.smoke_active) {
				const int pos_offset=SCHEMA("C_SmokeGrenadeProjectile","m_vSmokeDetonationPos"_hash);
				if(pos_offset>0) {
					const auto position=memory::safe_read<math::vector3>(info.entity+pos_offset);
					if(position && detail::finite(*position)) info.origin=*position;
				}
				info.distance=systems::g_view.origin().distance(info.origin)*0.01905f;
			}
		}
		else if ( info.group_id == 4 )
		{
			info.effect_tick_begin = memory::read<int>( info.entity + SCHEMA( "C_DecoyProjectile", "m_nDecoyShotTick"_hash ) );
		}

		return info;
	}

	std::uint32_t overlay::get_projectile_group( std::uint32_t schema_hash )
	{
		switch ( schema_hash )
		{
		case "C_HEGrenadeProjectile"_hash:    return 0;
		case "C_FlashbangProjectile"_hash:    return 1;
		case "C_SmokeGrenadeProjectile"_hash: return 2;
		case "C_MolotovProjectile"_hash:      return 3;
		case "C_DecoyProjectile"_hash:        return 4;
		default:                              return UINT32_MAX;
		}
	}

	bool overlay::fire_lethal( std::uint32_t owner_handle )
	{
		const auto local = systems::g_local.get( );
		if ( !local.pawn || !local.controller )
			return true;
		const auto local_handle = memory::safe_read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
		if ( !owner_handle || owner_handle == 0xFFFFFFFF || owner_handle == local_handle )
			return true; // dono desconhecido ou o proprio: queima
		const auto owner = systems::g_entities.lookup( owner_handle );
		if ( !owner )
			return true;
		const auto team = memory::safe_read<std::int32_t>( owner + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
		if ( local.is_this_other_team( team ) )
			return true;
		// time: so queima com friendly fire (competitivo liga, casual nao)
		const auto ff = CONVAR( "mp_friendlyfire" );
		return ff && ff->get<bool>( );
	}

	bool overlay::add_smoke_voxels( xdraw::draw_list& list, const info& info, smoke_state& cache, float alpha )
	{
		namespace sv = smoke_volume;
		const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_smoke_area;
		const auto now = std::chrono::steady_clock::now( );
		constexpr auto n = smoke_state::k_nodes;

		// a fumaca cresce e bala abre buraco: refaz o contorno 4x por segundo
		if ( !cache.voxel || std::chrono::duration<float>( now - cache.updated ).count( ) >= 0.25f )
		{
			sv::footprint fp{};
			if ( !sv::read( info.entity, fp ) )
			{
				cache.voxel = false;
				return false;
			}
			if ( !cache.voxel || ( fp.center - cache.grid_center ).length_sqr( ) > 1.0f )
			{
				cache.node_known.fill( false );
				cache.floor_z = detail::floor_point( info.origin, info.entity ).z - 1.5f;
			}
			cache.voxel = true;
			cache.grid_center = fp.center;
			cache.updated = now;

			const auto c = sv::march( fp );
			cache.fill = c.fill;
			cache.paths = fire_contour::paths( c.outline );
			// Chaikin nos lacos fechados: tira a escada da grade de 20 u
			for ( auto& path : cache.paths )
			{
				// vizinhos calculam o mesmo corte em ordem trocada: compara com folga
				const auto closed = path.size( ) > 3 && fire_contour::distance_xy( path.front( ), path.back( ) ) < 0.05f;
				for ( auto pass = 0; pass < 2 && path.size( ) >= 3; ++pass )
				{
					std::vector<fire_contour::point> smooth{};
					smooth.reserve( path.size( ) * 2 );
					const auto count = closed ? path.size( ) - 1 : path.size( );
					for ( std::size_t i = 0; i + ( closed ? 0 : 1 ) < count; ++i )
					{
						const auto& a = path[ i ];
						const auto& b = path[ ( i + 1 ) % count ];
						smooth.push_back( fire_contour::mix( a, b, 0.25f ) );
						smooth.push_back( fire_contour::mix( a, b, 0.75f ) );
					}
					if ( closed && !smooth.empty( ) )
						smooth.push_back( smooth.front( ) );
					path = std::move( smooth );
				}
			}
		}

		// chao por no da grade: traces com orcamento, o resto usa o chao da detonacao
		static int s_trace_budget{};
		static std::chrono::steady_clock::time_point s_budget_frame{};
		if ( now - s_budget_frame > std::chrono::milliseconds( 4 ) )
		{
			s_budget_frame = now;
			s_trace_budget = 48;
		}
		const auto node_z = [ & ]( int x, int y ) -> float
			{
				x = std::clamp( x, -1, n - 2 );
				y = std::clamp( y, -1, n - 2 );
				const auto idx = ( y + 1 ) * n + ( x + 1 );
				if ( !cache.node_known[ idx ] )
				{
					if ( s_trace_budget <= 0 )
						return cache.floor_z;
					--s_trace_budget;
					const auto wx = cache.grid_center.x + ( static_cast< float >( x ) - 16.0f ) * sv::k_cell + sv::k_cell * 0.5f;
					const auto wy = cache.grid_center.y + ( static_cast< float >( y ) - 16.0f ) * sv::k_cell + sv::k_cell * 0.5f;
					const auto tr = systems::g_tracing.trace( { wx, wy, cache.floor_z + 72.0f }, { wx, wy, cache.floor_z - 96.0f }, info.entity );
					const auto ok = !tr.all_solid && tr.fraction < 1.0f && tr.normal.z > 0.5f && std::isfinite( tr.end_pos.z );
					cache.node_z[ idx ] = ok ? tr.end_pos.z : cache.floor_z;
					cache.node_known[ idx ] = true;
				}
				return cache.node_z[ idx ];
			};
		const auto world = [ & ]( const fire_contour::point& p )
			{
				const auto x0 = static_cast< int >( std::floor( p.x ) ), y0 = static_cast< int >( std::floor( p.y ) );
				const auto fx = p.x - static_cast< float >( x0 ), fy = p.y - static_cast< float >( y0 );
				const auto z = ( node_z( x0, y0 ) * ( 1 - fx ) + node_z( x0 + 1, y0 ) * fx ) * ( 1 - fy ) +
					( node_z( x0, y0 + 1 ) * ( 1 - fx ) + node_z( x0 + 1, y0 + 1 ) * fx ) * fy;
				return math::vector3{
					cache.grid_center.x + ( p.x - 16.0f ) * sv::k_cell + sv::k_cell * 0.5f,
					cache.grid_center.y + ( p.y - 16.0f ) * sv::k_cell + sv::k_cell * 0.5f,
					z + 1.5f };
			};

		const auto fill = detail::opacity( cfg.fill_color.value, alpha );
		if ( fill.a > 0 )
		{
			std::vector<math::vector3> poly{};
			for ( const auto& cell : cache.fill )
			{
				poly.clear( );
				for ( const auto& p : cell )
					poly.push_back( world( p ) );
				const auto projected = detail::project_polygon( poly );
				// quadrados vizinhos dividem aresta: sem AA (senao aparece a grade)
				if ( projected.size( ) >= 6 )
					list.convex_filled( projected, fill, false );
			}
		}

		std::vector<fire_contour::point> world_path{};
		for ( const auto& path : cache.paths )
		{
			world_path.clear( );
			for ( const auto& p : path )
			{
				const auto w = world( p );
				world_path.push_back( { w.x, w.y, w.z } );
			}
			detail::world_path( list, world_path, detail::opacity( cfg.outline_color.value, alpha * 0.8f ), 1.0f );
			if ( cfg.glow.value )
				detail::world_path( xdraw::get_glow( ), world_path, detail::opacity( cfg.outline_color.value, alpha * cfg.glow_strength.value ), 3.0f );
		}
		return true;
	}

	void overlay::add_predicted_infernos( xdraw::draw_list& list )
	{
		const auto& overlay_cfg = settings::g_esp.m_projectile.m_overlay;
		const auto& cfg = overlay_cfg.m_projectile_inferno;
		if ( !cfg.enabled.value )
		{
			this->m_predicted_fires.clear( );
			return;
		}

		std::vector<std::uintptr_t> smokes{};
		const int smoke_tick_offset = SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash );
		for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
			if ( e.schema_hash == "C_SmokeGrenadeProjectile"_hash && smoke_tick_offset > 0 && memory::safe_read<int>( e.ptr + smoke_tick_offset ).value_or( 0 ) > 0 )
				smokes.push_back( e.ptr );
		const auto in_smoke = [ & ]( const math::vector3& p )
			{
				for ( const auto s : smokes )
					if ( smoke_volume::contains( s, p ) )
						return true;
				return false;
			};

		for ( auto& [key, state] : this->m_predicted_fires )
			state.seen = false;

		const auto now = std::chrono::steady_clock::now( );
		const auto local = systems::g_local.get( );
		const auto feed = [ & ]( std::uintptr_t key, const features::misc::projectile_trajectory::trajectory& traj, bool incendiary, bool lethal, std::uintptr_t ignore )
			{
				if ( !traj.valid || traj.end_tick < 0 || traj.extinguished )
					return;
				auto& state = this->m_predicted_fires[ key ];
				state.seen = true;
				state.lethal = lethal;
				// a da mao mexe todo frame: refaz no maximo a cada 50 ms ou se andou
				const auto moved = ( traj.end_pos - state.impact ).length_sqr( ) > 4.0f;
				const auto stale = std::chrono::duration<float>( now - state.updated ).count( ) >= ( key == k_held_fire_key ? 0.05f : 0.5f );
				if ( !state.source.empty( ) && !( moved && stale ) && !( key != k_held_fire_key && stale ) )
					return;
				state.impact = traj.end_pos;
				state.updated = now;
				state.source = inferno_predict::simulate( { traj.end_pos, traj.end_velocity, traj.on_surface, incendiary }, ignore, in_smoke );
				state.fill.clear( );
				state.paths.clear( );
				if ( state.source.empty( ) )
					return;
				const auto outline = fire_contour::build( state.source, &state.fill, 12.0f );
				state.paths = fire_contour::paths( outline );
			};

		for ( const auto& gren : features::misc::g_projectile_trajectory.in_flight( ) )
		{
			const auto molotov = gren.weapon_hash == "weapon_molotov"_hash;
			const auto incendiary = gren.weapon_hash == "weapon_incgrenade"_hash;
			if ( ( !molotov && !incendiary ) || gren.detonated )
				continue;
			feed( gren.entity, gren.traj, incendiary, fire_lethal( gren.thrower_handle ), gren.entity );
		}
		if ( !cfg.hide_held.value && local.pawn )
		{
			if ( const auto held = features::misc::g_projectile_trajectory.held( ) )
			{
				const auto molotov = held->weapon_hash == "weapon_molotov"_hash;
				const auto incendiary = held->weapon_hash == "weapon_incgrenade"_hash;
				if ( molotov || incendiary )
					feed( k_held_fire_key, held->traj, incendiary, true, local.pawn );
			}
		}
		std::erase_if( this->m_predicted_fires, []( const auto& p ) { return !p.second.seen; } );

		const auto alpha = 0.85f + 0.15f * std::sin( static_cast< float >( std::fmod( std::chrono::duration<double>( now.time_since_epoch( ) ).count( ), 1000.0 ) ) * 4.0f );
		for ( const auto& [key, state] : this->m_predicted_fires )
		{
			const auto& fill_col = state.lethal ? cfg.fill_color.value : cfg.safe_fill_color.value;
			const auto& line_col = state.lethal ? cfg.outline_color.value : cfg.safe_outline_color.value;
			for ( const auto& triangle : state.fill )
			{
				const std::array<math::vector3, 3> world{ {
					{ triangle[ 0 ].x, triangle[ 0 ].y, triangle[ 0 ].z },
					{ triangle[ 1 ].x, triangle[ 1 ].y, triangle[ 1 ].z },
					{ triangle[ 2 ].x, triangle[ 2 ].y, triangle[ 2 ].z } } };
				const auto polygon = detail::project_polygon( world );
				if ( polygon.size( ) >= 6 )
					list.convex_filled( polygon, detail::opacity( fill_col, alpha ), false );
			}
			// tracejado: e previsao, nao fogo de verdade
			for ( const auto& path : state.paths )
			{
				std::vector<fire_contour::point> dash{};
				float walked{};
				for ( std::size_t i = 1; i < path.size( ); ++i )
				{
					const auto& a = path[ i - 1 ];
					const auto& b = path[ i ];
					const auto len = std::hypot( b.x - a.x, b.y - a.y );
					const auto on = std::fmod( walked, 16.0f ) < 10.0f;
					if ( on )
					{
						if ( dash.empty( ) )
							dash.push_back( a );
						dash.push_back( b );
					}
					else if ( dash.size( ) >= 2 )
					{
						detail::world_path( list, dash, detail::opacity( line_col, alpha ), 1.25f );
						dash.clear( );
					}
					else
					{
						dash.clear( );
					}
					walked += len;
				}
				if ( dash.size( ) >= 2 )
					detail::world_path( list, dash, detail::opacity( line_col, alpha ), 1.25f );
			}
		}
	}

} // namespace features::esp::projectile
