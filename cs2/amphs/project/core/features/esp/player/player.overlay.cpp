#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "../player_visibility.hpp"
#include "../player_label.hpp"
#include "../skeleton_style.hpp"
#include "../item_tags.hpp"
#include "../readiness_bar.hpp"
#include "../esp_blocks.hpp"
#include "../oof_shapes.hpp"

namespace features::esp::player {
	namespace detail {
		bool finite(const math::vector3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
		std::optional<math::vector3> observer_eye(const systems::local::snapshot& local)
		{
			const auto pawn=local.view_pawn();
			const int node_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
			const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
			const int view_offset=SCHEMA("C_BaseModelEntity","m_vecViewOffset"_hash);
			if(!pawn || node_offset<=0 || origin_offset<=0 || view_offset<=0) return std::nullopt;
			const auto node=memory::safe_read<std::uintptr_t>(pawn+node_offset).value_or(0);
			if(!node) return std::nullopt;
			const auto origin=memory::safe_read<math::vector3>(node+origin_offset);
			const auto offset=memory::safe_read<math::vector3>(pawn+view_offset);
			if(!origin || !offset || !finite(*origin) || !finite(*offset)) return std::nullopt;
			const auto eye=*origin+*offset;
			return finite(eye)?std::optional{eye}:std::nullopt;
		}
		bool point_visible(const math::vector3& eye,const math::vector3& point,std::uintptr_t skip,std::uintptr_t target)
		{
			const auto result=systems::g_tracing.trace(eye,point,skip);
			return player_visibility::trace_visible(result.hit_entity,target,result.fraction,result.all_solid);
		}
	}

	void overlay::clear_snapshot()
	{
		const std::scoped_lock lock(m_snapshot_mutex);
		m_snapshot.clear();
		m_snapshot_observer=0;
		m_snapshot_viewport={};
		m_snapshot_time={};
	}

	// Called only from the game thread after render-start updates. Engine tracing
	// and entity reads must finish before publishing value-only data to Present.
	void overlay::update_snapshot()
	{
		const auto local=systems::g_local.get();
		const auto viewport=xdraw::viewport_size();
		if(!local.is_valid() || !systems::g_view.has_camera() ||
			viewport.first<=0 || viewport.second<=0 ||
			(!settings::g_esp.m_player.m_overlay[0].any() && !settings::g_esp.m_player.m_overlay[1].any())) {
			m_readiness.clear();
			clear_snapshot(); return;
		}
		{
			const bool radar_on=settings::g_misc.reveal_radar.value;
			const auto now=std::chrono::steady_clock::now();
			if(m_radar_was_on && !radar_on) m_radar_quiet_until=now+std::chrono::milliseconds(1500);
			m_radar_was_on=radar_on;
			m_spotted_untrusted=radar_on || now<m_radar_quiet_until;
		}
		std::vector<info> next;
		const auto entities=systems::g_entities.get_by_type(systems::entities::type::player);
		next.reserve(std::min<std::size_t>(entities.size(),64));
		std::size_t checked=0;
		for(const auto& entity:entities) {
			if(checked++>=64) break;
			auto value=get_info(entity,local);
			if(value.valid() && std::isfinite(value.distance)) next.push_back(std::move(value));
		}
		std::sort(next.begin(),next.end(),[](const info& a,const info& b){return a.distance>b.distance;});
		// Readiness: quem saiu da lista (morto, sumiu) recomeca do zero.
		std::erase_if(m_readiness,[&next](const auto& kv){
			return std::none_of(next.begin(),next.end(),[&kv](const info& i){return i.controller==kv.first;});
		});
		// A resize during collection invalidates pixel coordinates for this batch.
		if(viewport!=xdraw::viewport_size()) { clear_snapshot(); return; }
		const std::scoped_lock lock(m_snapshot_mutex);
		m_snapshot=std::move(next);
		m_snapshot_observer=local.view_pawn();
		m_snapshot_viewport=viewport;
		m_snapshot_time=std::chrono::steady_clock::now();
	}

	void overlay::on_render( xdraw::draw_list& draw_list )
	{
		if ( !settings::g_esp.m_player.m_overlay[ 0 ].any( ) && !settings::g_esp.m_player.m_overlay[ 1 ].any( ) )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) || !systems::g_entities.exists( local.view_controller( ) ) )
		{
			return;
		}

		std::vector<info> players;
		{
			const std::scoped_lock lock(m_snapshot_mutex);
			if(m_snapshot_observer != local.view_pawn() ||
				m_snapshot_viewport != xdraw::viewport_size() ||
				std::chrono::steady_clock::now()-m_snapshot_time > std::chrono::milliseconds(250)) return;
			players=m_snapshot;
		}
		for ( const auto& info : players )
		{
            const auto preference=player_list::get(info.steam_id);
            if(preference.disable_visuals) continue;
			const auto& cfg = settings::g_esp.m_player.m_overlay[ info.is_other_team ? 0 : 1 ];
			if ( !cfg.any( ) )
			{
				continue;
			}

			if ( cfg.m_oof_arrow.enabled.value )
			{
				this->add_oof_arrow( draw_list, info, cfg.m_oof_arrow );
			}

			const auto& bounds = info.bounds;
			if ( !bounds.valid )
			{
				continue;
			}

			overlay::draw_offsets offsets{};

			if ( cfg.m_box.enabled.value )
			{
				this->add_box( draw_list, bounds, info, cfg.m_box );
			}

			if ( cfg.m_skeleton.enabled.value )
			{
				this->add_skeleton( draw_list, info, cfg.m_skeleton, local );
			}

			// skeleton do backtrack do trigger: independente do skeleton do ESP
			if ( info.trigger_bt_valid )
			{
				this->add_trigger_backtrack_skeleton( draw_list, info, local );
			}

			if ( cfg.m_health_bar.enabled.value )
			{
				this->add_health_bar( draw_list, bounds, info, cfg.m_health_bar, offsets );
			}

			if ( cfg.m_ammo_bar.enabled.value && info.weapon.valid( ) )
			{
				this->add_ammo_bar( draw_list, bounds, info, cfg.m_ammo_bar, offsets );
			}

			if ( cfg.m_readiness_bar.enabled.value )
			{
				this->add_readiness_bar( draw_list, bounds, info, cfg.m_readiness_bar, offsets );
			}

			// nome + avatar + aviso de cheater: um bloco so, no lado do nome
			this->add_name( draw_list, bounds, info, cfg, offsets, cfg.m_cheater_warning.value && preference.cheater );

			if ( cfg.m_weapon.enabled.value && !info.weapon.name.empty( ) )
			{
				this->add_weapon( draw_list, bounds, info, cfg.m_weapon, offsets );
			}

			if ( cfg.m_item_tags.enabled.value )
			{
				this->add_item_tags( draw_list, bounds, info, cfg.m_item_tags, offsets );
			}

			if ( cfg.m_info_flags.enabled.value )
			{
				this->add_flags( draw_list, bounds, info, cfg.m_info_flags, offsets );
			}
		}
	}

	void overlay::add_box( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::box& cfg )
	{
		if(!player_visibility::enabled(cfg.enabled.value,info.visibility_known)) return;
		const auto color=player_visibility::color(info.is_visible,cfg.visible_color.value,cfg.occluded_color.value);
		if(color.a==0) return;
		const auto x = std::floorf( bounds.min.x );
		const auto y = std::floorf( bounds.min.y );
		const auto w = std::floorf( bounds.max.x - bounds.min.x );
		const auto h = std::floorf( bounds.max.y - bounds.min.y );

		if ( cfg.fill.value )
		{
			constexpr auto edge_alpha{ 0.5f };
			constexpr auto center_alpha{ 0.08f };
			constexpr auto center_brightness{ 0.4f };
			constexpr auto desaturation{ 0.7f };

			const auto r = color.r / 255.0f;
			const auto g = color.g / 255.0f;
			const auto b = color.b / 255.0f;
			const auto avg = ( r + g + b ) / 3.0f;

			const auto edge_r = r * desaturation + avg * ( 1.0f - desaturation );
			const auto edge_g = g * desaturation + avg * ( 1.0f - desaturation );
			const auto edge_b = b * desaturation + avg * ( 1.0f - desaturation );
			const auto edge_color = xdraw::color( static_cast< std::uint8_t >( edge_r * 255 ), static_cast< std::uint8_t >( edge_g * 255 ), static_cast< std::uint8_t >( edge_b * 255 ), static_cast< std::uint8_t >( 255 * edge_alpha ) );
			const auto center_color = xdraw::color( static_cast< std::uint8_t >( edge_r * 255 * center_brightness ), static_cast< std::uint8_t >( edge_g * 255 * center_brightness ), static_cast< std::uint8_t >( edge_b * 255 * center_brightness ), static_cast< std::uint8_t >( 255 * center_alpha ) );

			const auto mid_y = y + h * 0.5f;

			draw_list.rect_filled_gradient( x + 1, y + 1, w - 2, mid_y - y - 1, edge_color, edge_color, center_color, center_color );
			draw_list.rect_filled_gradient( x + 1, mid_y, w - 2, y + h - mid_y - 1, center_color, center_color, edge_color, edge_color );
		}

		if ( cfg.style == settings::esp::player::overlay::box::style_type::full )
		{
			auto draw_full_rect = [ & ]( float rx, float ry, float rw, float rh, const xdraw::color& col, float thickness )
				{
					const auto t = std::clamp( thickness, 0.0f, std::min( rw, rh ) * 0.5f );

					if ( t <= 0.0f )
					{
						return;
					}

					draw_list.ensure_cmd( nullptr );

					auto v = draw_list.emit_vtx( rx, ry, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx, ry + t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh, 0, 0, col );
					draw_list.emit_vtx( rx, ry + rh, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx, ry + rh - t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx + rw - t, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw - t, ry + rh - t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );
				};

			if ( cfg.outline.value )
			{
				draw_full_rect( x - 1, y - 1, w + 2, h + 2, xdraw::color( 0, 0, 0, 180 ), 1.0f );
				draw_full_rect( x, y, w, h, xdraw::color( 0, 0, 0, 200 ), 2.0f );
			}

			draw_full_rect( x, y, w, h, color, 1.0f );
		}
		else
		{
			const auto corner = std::min( cfg.corner_length.value, std::min( w, h ) * 0.4f );

			auto draw_cornered_rect = [ & ]( float rx, float ry, float rw, float rh, const xdraw::color& col, float corner_len, float thickness )
				{
					const auto max_corner = std::min( rw, rh ) * 0.5f;
					const auto cl = std::min( corner_len, max_corner );
					const auto t = std::clamp( thickness, 0.0f, std::min( rw, rh ) * 0.5f );

					if ( t <= 0.0f )
					{
						return;
					}

					draw_list.ensure_cmd( nullptr );

					auto v = draw_list.emit_vtx( rx, ry, 0, 0, col );
					draw_list.emit_vtx( rx + cl, ry, 0, 0, col );
					draw_list.emit_vtx( rx + cl, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx, ry + t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + cl, 0, 0, col );
					draw_list.emit_vtx( rx, ry + cl, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx + rw - cl, ry, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + rw - cl, ry + t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx + rw - t, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + cl, 0, 0, col );
					draw_list.emit_vtx( rx + rw - t, ry + cl, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx + rw - t, ry + rh - cl, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh - cl, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw - t, ry + rh - t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx + rw - cl, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + rw, ry + rh, 0, 0, col );
					draw_list.emit_vtx( rx + rw - cl, ry + rh, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx, ry + rh - cl, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + rh - cl, 0, 0, col );
					draw_list.emit_vtx( rx + t, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx, ry + rh - t, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );

					v = draw_list.emit_vtx( rx, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + cl, ry + rh - t, 0, 0, col );
					draw_list.emit_vtx( rx + cl, ry + rh, 0, 0, col );
					draw_list.emit_vtx( rx, ry + rh, 0, 0, col );
					draw_list.emit_quad( v, v + 1, v + 2, v + 3 );
				};

			if ( cfg.outline )
			{
				draw_cornered_rect( x - 1, y - 1, w + 2, h + 2, xdraw::color( 0, 0, 0, 180 ), corner + 1, 1.0f );
				draw_cornered_rect( x, y, w, h, xdraw::color( 0, 0, 0, 200 ), corner, 2.0f );
			}

			draw_cornered_rect( x, y, w, h, color, corner, 1.0f );
		}
	}

	void overlay::add_skeleton( xdraw::draw_list& draw_list, const info& info, const settings::esp::player::overlay::skeleton& cfg, const systems::local::snapshot& local )
	{
		if(!player_visibility::enabled(cfg.enabled.value,info.visibility_known)) return;

		const auto is_backtrack = ( cfg.type == settings::esp::player::overlay::skeleton::mode::backtrack );
		if ( is_backtrack )
		{
			if ( !local.is_alive || !info.historical_valid )
			{
				return;
			}

			this->draw_skeleton_joints( draw_list, info.historical_positions, info.historical_visible, cfg.thickness, cfg.visible_color.value, cfg.occluded_color.value );
			return;
		}

		std::array<math::vector3, 27> positions{};
		std::array<bool, 27> visible{};
		for ( std::size_t i = 0; i < 27; ++i )
		{
			positions[ i ] = info.bones[ i ].position;
			visible[ i ] = info.bone_visible[ i ];
		}

		this->draw_skeleton_joints( draw_list, positions, visible, cfg.thickness, cfg.visible_color.value, cfg.occluded_color.value );
	}

	// Skeleton do backtrack do trigger: o record mais velho que o trigger ainda
	// alcanca (janela em ms de legit > trigger > backtrack). Mostra o alcance
	// real do lag comp pro trigger, independente do skeleton do ESP.
	void overlay::add_trigger_backtrack_skeleton( xdraw::draw_list& draw_list, const info& info, const systems::local::snapshot& local )
	{
		if ( !local.is_alive || !info.trigger_bt_valid )
		{
			return;
		}

		const auto& color = settings::g_combat.m_legitbot.trigger_backtrack_color.value;
		auto occluded = color;
		occluded.a = static_cast< std::uint8_t >( occluded.a / 2 );
		this->draw_skeleton_joints( draw_list, info.trigger_bt_positions, info.trigger_bt_visible, 1.5f, color, occluded );
	}

	void overlay::draw_skeleton_joints( xdraw::draw_list& draw_list, const std::array<math::vector3, 27>& positions, const std::array<bool, 27>& visible, float thickness, const xdraw::color& visible_color, const xdraw::color& occluded_color ) const
	{
		namespace style = skeleton_style;

		// Osso do jogo que alimenta cada articulacao do estilo.
		constexpr std::array<std::uint32_t, style::joint_count> k_source
		{
			cstypes::bone_ids::head, cstypes::bone_ids::neck, cstypes::bone_ids::spine_2, cstypes::bone_ids::pelvis,
			cstypes::bone_ids::left_shoulder, cstypes::bone_ids::left_elbow, cstypes::bone_ids::left_hand,
			cstypes::bone_ids::right_shoulder, cstypes::bone_ids::right_elbow, cstypes::bone_ids::right_hand,
			cstypes::bone_ids::left_hip, cstypes::bone_ids::left_knee, cstypes::bone_ids::left_foot,
			cstypes::bone_ids::right_hip, cstypes::bone_ids::right_knee, cstypes::bone_ids::right_foot,
		};

		style::joints joints{};

		for ( std::size_t i = 0; i < k_source.size( ); ++i )
		{
			const auto idx = static_cast< std::size_t >( k_source[ i ] );
			if ( idx >= 27 )
			{
				continue;
			}

			const auto& position = positions[ idx ];
			if ( position.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto projected = systems::g_view.project( position );
			if ( !systems::g_view.projection_valid( projected ) )
			{
				continue;
			}

			joints[ i ] = { projected.x, projected.y, true, visible[ idx ] };
		}

		style::draw( draw_list, joints, thickness, visible_color, occluded_color );
	}

	void overlay::add_health_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::health_bar& cfg, draw_offsets& offsets )
	{
		auto& anim = this->m_animations[ info.controller ];

		constexpr auto bar_size = 3.5f, padding = 4.0f;
		const auto clamped_health = std::clamp( info.health, 0, 100 );
		const auto target_fraction = clamped_health / 100.0f;

		if ( !anim.initialized || ( target_fraction - anim.health.value( ) > 0.5f ) )
		{
			anim.health.snap( target_fraction );
			anim.initialized = true;
		}
		else
		{
			anim.health.set_target( target_fraction );
			anim.health.update( );
		}

		const auto fraction = anim.health.value( );
		const auto outline_size = cfg.outline_setting.value ? 1.0f : 0.0f;
		// lado (left/top/bottom/right) e geometria saem do layout compartilhado
		// com o preview do menu (esp_layout.hpp)
		const auto side = layout::to_side( cfg.position.value );
		const auto vertical = layout::vertical( side );
		const auto r = layout::bar( offsets, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, side, bar_size, padding, outline_size );
		const auto x = r.x, y = r.y, bar_w = r.w, bar_h = r.h;
		const auto filled = ( clamped_health >= 100 ) ? ( vertical ? bar_h : bar_w ) : std::floorf( ( vertical ? bar_h : bar_w ) * fraction );

		if ( cfg.glow )
		{
			auto& glow = xdraw::get_glow( );
			const auto gc = cfg.glow_color.value;
			const auto glow_a = static_cast< std::uint8_t >( static_cast< float >( gc.a ) * cfg.glow_strength );
			const auto glow_col = xdraw::color{ gc.r, gc.g, gc.b, glow_a };

			for ( auto t = 0; t < 3; ++t )
			{
				const auto expand = static_cast< float >( t ) * 0.75f;
				glow.rect_filled( x - expand, y - expand, bar_w + expand * 2.0f, bar_h + expand * 2.0f, glow_col );
			}
		}

		if ( cfg.outline_setting.value )
		{
			draw_list.rect_filled( x - 1, y - 1, bar_w + 2, bar_h + 2, cfg.outline_color );
		}

		draw_list.rect_filled( x, y, bar_w, bar_h, cfg.background_color );

		if ( filled > 0 )
		{
			if ( cfg.gradient )
			{
				if ( vertical )
				{
					draw_list.rect_filled_gradient( x, y + bar_h - filled, bar_w, filled, cfg.full_color, cfg.full_color, cfg.low_color, cfg.low_color );
				}
				else
				{
					draw_list.rect_filled_gradient( x, y, filled, bar_h, cfg.low_color, cfg.full_color, cfg.full_color, cfg.low_color );
				}
			}
			else
			{
				if ( vertical )
				{
					draw_list.rect_filled( x, y + bar_h - filled, bar_w, filled, cfg.full_color );
				}
				else
				{
					draw_list.rect_filled( x, y, filled, bar_h, cfg.full_color );
				}
			}
		}

		if ( cfg.show_value && clamped_health < 100 )
		{
			xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

			const auto text = std::to_string( clamped_health );
			const auto [text_w, text_h] = xdraw::measure_text( text );
			const auto text_x = std::floorf( x + ( bar_w * 0.5f ) - ( text_w * 0.5f ) );
			const auto text_y = vertical ? std::floorf( y + bar_h - filled - text_h - 2.0f ) : std::floorf( y - text_h - 2.0f );

			draw_list.text( text_x, text_y, text, cfg.text_color, xdraw::text_style::outlined );
			xdraw::pop_font( );
		}
	}

	void overlay::add_ammo_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::ammo_bar& cfg, draw_offsets& offsets )
	{
		if ( !ammo_bar::valid(info.weapon.ammo,info.weapon.max_ammo) )
		{
			return;
		}

		auto& anim = this->m_animations[ info.controller ];

		constexpr auto bar_size = 3.5f, padding = 4.0f;
		const auto clamped_ammo = std::clamp( info.weapon.ammo, 0, info.weapon.max_ammo );
		const auto fraction = anim.ammo.update(clamped_ammo,info.weapon.max_ammo,
			info.pawn,info.weapon.ptr,xdraw::delta_time());
		const auto outline_size = cfg.outline_setting.value ? 1.0f : 0.0f;
		const auto side = layout::to_side( cfg.position.value );
		const auto vertical = layout::vertical( side );
		const auto r = layout::bar( offsets, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, side, bar_size, padding, outline_size );
		const auto x = r.x, y = r.y, bar_w = r.w, bar_h = r.h;
		const auto filled = ( clamped_ammo == info.weapon.max_ammo ) ? ( vertical ? bar_h : bar_w ) : std::floorf( ( vertical ? bar_h : bar_w ) * fraction );

		if ( cfg.glow )
		{
			auto& glow = xdraw::get_glow( );
			const auto gc = cfg.glow_color.value;
			const auto glow_a = static_cast< std::uint8_t >( static_cast< float >( gc.a ) * cfg.glow_strength );
			const auto glow_col = xdraw::color{ gc.r, gc.g, gc.b, glow_a };

			for ( auto t = 0; t < 3; ++t )
			{
				const auto expand = static_cast< float >( t ) * 0.75f;
				glow.rect_filled( x - expand, y - expand, bar_w + expand * 2.0f, bar_h + expand * 2.0f, glow_col );
			}
		}

		if ( cfg.outline_setting.value )
		{
			draw_list.rect_filled( x - 1, y - 1, bar_w + 2, bar_h + 2, cfg.outline_color );
		}

		draw_list.rect_filled( x, y, bar_w, bar_h, cfg.background_color );

		if ( filled > 0 )
		{
			if ( cfg.gradient )
			{
				if ( vertical )
				{
					draw_list.rect_filled_gradient( x, y + bar_h - filled, bar_w, filled, cfg.full_color, cfg.full_color, cfg.low_color, cfg.low_color );
				}
				else
				{
					draw_list.rect_filled_gradient( x, y, filled, bar_h, cfg.low_color, cfg.full_color, cfg.full_color, cfg.low_color );
				}
			}
			else
			{
				if ( vertical )
				{
					draw_list.rect_filled( x, y + bar_h - filled, bar_w, filled, cfg.full_color );
				}
				else
				{
					draw_list.rect_filled( x, y, filled, bar_h, cfg.full_color );
				}
			}
		}

		if ( cfg.show_value )
		{
			xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

			const auto text = std::format( "{}/{}", clamped_ammo, info.weapon.max_ammo );
			const auto [text_w, text_h] = xdraw::measure_text( text );
			const auto text_x = std::floorf( x + ( bar_w * 0.5f ) - ( text_w * 0.5f ) );
			const auto text_y = vertical ? std::floorf( y + bar_h - filled - text_h - 2.0f ) :
				cfg.position == settings::esp::player::overlay::ammo_bar::position_type::top ?
				std::floorf(y-text_h-2.0f) : std::floorf( y + bar_h + 2.0f );
			if(!vertical) {
				if(cfg.position == settings::esp::player::overlay::ammo_bar::position_type::top)offsets.top+=text_h+2.0f;
				else offsets.bottom+=text_h+2.0f;
			}

			draw_list.text( text_x, text_y, text, cfg.text_color, xdraw::text_style::outlined );
			xdraw::pop_font( );
		}
	}

	// Barra fina no estilo da ammo bar: so aparece enquanto a arma ativa nao pode
	// atirar e some com fade (o espaco fecha junto, quem vem embaixo nao pula).
	void overlay::add_readiness_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::readiness_bar& cfg, draw_offsets& offsets )
	{
		using position = settings::esp::player::overlay::readiness_bar::position_type;

		auto& fade = this->m_animations[ info.controller ].readiness;
		fade.step( info.weapon_busy, info.weapon_ready, xdraw::delta_time( ) );
		if ( fade.alpha <= 0.0f )
		{
			return;
		}

		constexpr auto bar_size = 2.5f, padding = 4.0f;
		const auto a = fade.alpha;
		const auto t = player_flags::detail::ease_out( a );
		const auto outline_size = cfg.outline_setting.value ? 1.0f : 0.0f;
		const auto side = layout::to_side( cfg.position.value );
		const auto vertical = layout::vertical( side );
		// o espaco reservado encolhe junto com o fade: quem vem depois nao pula
		const auto r = layout::bar( offsets, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, side, bar_size, padding, outline_size, t );
		const auto x = r.x, y = r.y, bar_w = r.w, bar_h = r.h;

		const auto scaled = [ a ]( xdraw::color c ) { return player_flags::detail::scale_alpha( c, a ); };

		if ( cfg.outline_setting.value )
		{
			draw_list.rect_filled( x - 1.0f, y - 1.0f, bar_w + 2.0f, bar_h + 2.0f, scaled( cfg.outline_color ) );
		}

		draw_list.rect_filled( x, y, bar_w, bar_h, scaled( cfg.background_color ) );

		const auto fill = std::floorf( ( vertical ? bar_h : bar_w ) * std::clamp( fade.shown, 0.0f, 1.0f ) );
		if ( fill > 0.0f )
		{
			if ( vertical )
				draw_list.rect_filled( x, y + bar_h - fill, bar_w, fill, scaled( cfg.color ) );
			else
				draw_list.rect_filled( x, y, fill, bar_h, scaled( cfg.color ) );
		}
	}

	// bomb / kit / zeus / granadas numa linha embaixo da arma (item_tags.hpp).
	void overlay::add_item_tags( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::item_tags& cfg, draw_offsets& offsets )
	{
		namespace it = item_tags;
		using tag = settings::esp::player::overlay::item_tags::tag;

		const auto mode = static_cast<it::display>( cfg.display.value );
		const auto icon_of = [ mode ]( int id ) -> it::icon
			{
				if ( mode == it::display::text )
					return {};
				const auto ico = systems::g_icons.get( std::string( it::icon_name( id ) ), 0.3f );
				if ( !ico || !ico->texture || ico->height <= 0 )
					return {};
				return { ico->texture.Get( ), static_cast<float>( ico->width ), static_cast<float>( ico->height ) };
			};

		std::array<it::entry, it::k_count> entries{};
		std::size_t n{};
		const auto push = [ & ]( int id, bool active, xdraw::color color, int count = 1, bool pulse = false )
			{
				entries[ n++ ] = { id, active, it::label( id ), color, active ? icon_of( id ) : it::icon{}, count, pulse };
			};

		push( it::bomb, cfg.has( tag::bomb ) && info.has_c4, cfg.bomb_color, 1, true );
		push( it::kit, cfg.has( tag::kit ) && info.has_defuser, cfg.kit_color );
		push( it::taser, cfg.has( tag::taser ) && info.has_taser, cfg.taser_color );
		const auto nades = cfg.has( tag::grenades );
		for ( int g = 0; g < 5; ++g )
		{
			push( it::he + g, nades && info.grenades[ g ] > 0, cfg.grenade_color, info.grenades[ g ] );
		}

		xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );
		auto& anim = this->m_animations[ info.controller ];
		const auto side = cfg.side.value;
		const auto box = layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y };
		// em cima/embaixo mantem a folga de 2px que a linha sempre teve
		auto at = layout::anchor_for( offsets, box, side, it::full_height( ) + 2.0f );
		if ( side == layout::side::bottom ) at.y += 2.0f;
		const auto align = at.a == layout::align::left ? 1 : at.a == layout::align::right ? 2 : 0;
		const auto used = it::draw( draw_list, at.x, at.y, std::span<const it::entry>( entries.data( ), n ), anim.tags, xdraw::delta_time( ), mode, 1.0f, align );
		layout::advance( offsets, side, used > 0.0f && !layout::vertical( side ) ? used + 2.0f : used );
		xdraw::pop_font( );
	}

	void overlay::add_name( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay& cfg, draw_offsets& offsets, bool warning )
	{
		const auto show_label = cfg.m_name.enabled.value || cfg.m_avatar.value;
		if ( !show_label && !warning )
		{
			return;
		}

		const auto pref=player_list::get(info.steam_id);
        std::string label=pref.alias.empty()?info.name:pref.alias;
        const auto color=pref.whitelist?xdraw::color{static_cast<std::uint8_t>(pref.color),static_cast<std::uint8_t>(pref.color>>8),static_cast<std::uint8_t>(pref.color>>16),255}:cfg.m_name.color.value;
		const auto texture = cfg.m_avatar.value ? m_avatars.get( info.steam_id ) : nullptr;
		const auto name = cfg.m_name.enabled.value ? std::string_view{ label } : std::string_view{};
		layout::draw_label_block( draw_list, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, cfg.m_name.side.value, offsets,
			name, cfg.m_avatar.value, texture, color, warning, cfg.m_cheater_warning_color.value );
	}

	void overlay::add_weapon( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::weapon& cfg, draw_offsets& offsets )
	{
		const auto show_icon = cfg.display == settings::esp::player::overlay::weapon::display_type::icon || cfg.display == settings::esp::player::overlay::weapon::display_type::text_and_icon;
		const auto show_text = cfg.display == settings::esp::player::overlay::weapon::display_type::text || cfg.display == settings::esp::player::overlay::weapon::display_type::text_and_icon;

		ID3D11ShaderResourceView* icon{};
		float iw{}, ih{};
		if ( show_icon )
		{
			const auto icon_name = ( info.weapon.name == "knife_ct" || info.weapon.name == "knife_t" ) ? std::string{ "knife" } : info.weapon.name;
			if ( const auto ico = systems::g_icons.get( icon_name, 0.35f ); ico && ico->texture )
			{
				icon = ico->texture.Get( );
				iw = static_cast< float >( ico->width );
				ih = static_cast< float >( ico->height );
			}
		}

		xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );
		layout::draw_weapon_block( draw_list, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, cfg.side.value, offsets,
			icon, iw, ih, show_text ? std::string_view{ info.weapon.name } : std::string_view{}, cfg.icon_color.value, cfg.text_color.value );
		xdraw::pop_font( );
	}

	void overlay::add_flags( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::info_flags& cfg, draw_offsets& offsets )
	{
		using flag = settings::esp::player::overlay::info_flags::flag;
		namespace pf = player_flags;

		xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

		// Ordem da pilha (a animacao e por id, entao a ordem pode diferir do enum).
		std::array<pf::entry, flag::count> entries{};
		std::size_t n{};
		const auto push = [ & ]( flag f, bool active, std::string text, xdraw::color color, pf::kind type = pf::kind::plain, float value = 0.0f )
			{
				entries[ n++ ] = { static_cast<int>( f ), cfg.has( f ) && active, std::move( text ), color, type, value };
			};

		// Reveal radar ja foi tratado no get_info (m_spotted_untrusted).
		const auto spotted = info.is_spotted;
		const auto hostage = info.has_hostage || info.is_grabbing_hostage;

		push( flag::money, true, std::format( "${}", info.money ), cfg.money_color );
		push( flag::armor, info.armor > 0, info.has_helmet ? "hk" : "k", cfg.armor_color );
		push( flag::kit, info.has_defuser, "kit", cfg.kit_color );
		push( flag::hostage, hostage, info.has_hostage ? "hostage" : "grabbing", cfg.hostage_color, pf::kind::hostage, info.has_hostage ? 0.0f : 1.0f );
		push( flag::scoped, info.is_scoped, "zoom", cfg.scoped_color );
		push( flag::defusing, info.is_defusing, "defusing", cfg.defusing_color );
		push( flag::reloading, info.is_reloading, "reload", cfg.reloading_color, pf::kind::reload );
		push( flag::flashed, info.is_flashed, "flashed", cfg.flashed_color );
		push( flag::spotted, spotted, "spotted", cfg.spotted_color, pf::kind::spotted );
		push( flag::ping, true, {}, pf::ping_color( info.ping ), pf::kind::ping, static_cast<float>( info.ping ) );
		push( flag::distance, true, std::format( "{:.0f}m", info.distance ), cfg.distance_color );

		auto& anim = this->m_animations[ info.controller ];
		const auto side = cfg.side.value;
		auto at = layout::anchor_for( offsets, layout::box{ bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y }, side, anim.flags.last_height );
		// a coluna da direita sempre comecou 4px depois da caixa
		if ( side == layout::side::right ) at.x += 1.0f;
		const auto align = side == layout::side::left ? 1 : layout::vertical( side ) ? 0 : 2;
		const auto used = pf::draw( draw_list, at.x, at.y, std::span<const pf::entry>( entries.data( ), n ), anim.flags, xdraw::delta_time( ), 1.0f, align );
		layout::advance( offsets, side, used );

		xdraw::pop_font( );
	}

	void overlay::add_oof_arrow( xdraw::draw_list& draw_list, const info& info, const settings::esp::player::overlay::oof_arrow& cfg )
	{
		auto& st = this->m_animations[ info.controller ].oof;
		const float dt = std::clamp( xdraw::delta_time( ), 0.0f, 0.1f );

		bool off_screen = false;
		float angle = st.angle;
		const auto head = info.bones[ cstypes::bone_ids::head ].position;
		const auto proj = systems::g_view.project_full( head );
		if ( !( proj.on_screen && proj.w > 0.0f ) && systems::g_frame_data.valid( ) )
		{
			const auto to_target = info.origin - systems::g_frame_data.origin( );
			if ( std::isfinite( to_target.x ) && std::isfinite( to_target.y ) && to_target.length_2d( ) >= 1.0f )
			{
				// Match the live input yaw and player origins used by the reference OOF implementation.
				// The view system's cached origin/angles describe a different render structure.
				const auto target_yaw = std::atan2f( to_target.y, to_target.x );
				const auto view_yaw = math::helpers::deg_to_rad( systems::g_input.get_view_angles( ).y );
				angle = view_yaw - target_yaw - std::numbers::pi_v<float> *0.5f;
				off_screen = std::isfinite( angle );
			}
		}

		// entra em ~0.1 s, sai em ~0.07 s (na ultima direcao conhecida)
		const float target = off_screen ? 1.0f : 0.0f;
		st.alpha += ( target - st.alpha ) * std::min( 1.0f, dt * ( off_screen ? 10.0f : 14.0f ) );
		if ( off_screen )
		{
			if ( !st.tracking || cfg.snap.value ) st.angle = angle;
			else st.angle += oof_shapes::shortest_delta( st.angle, angle ) * std::min( 1.0f, dt * 16.0f );
			st.angle = std::remainder( st.angle, std::numbers::pi_v<float> * 2.0f );
			st.tracking = true;
		}
		if ( st.alpha < 0.01f )
		{
			if ( !off_screen ) st.tracking = false;
			return;
		}

		draw_oof( draw_list, xdraw::get_glow( ), cfg, { st.angle, st.alpha, info.distance, info.health, info.is_visible, info.name } );
	}

	// Tags de item: varre m_hMyWeapons (networkado pra todo pawn, inimigo
	// incluso — ver scoreboard_weapons.cpp) pelo item def de cada arma.
	void overlay::read_inventory( info& info )
	{
		const auto services_offset = SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash );
		const auto weapons_offset = SCHEMA( "CPlayer_WeaponServices", "m_hMyWeapons"_hash );
		const auto attribute_offset = SCHEMA( "C_EconEntity", "m_AttributeManager"_hash );
		const auto item_offset = SCHEMA( "C_AttributeContainer", "m_Item"_hash );
		const auto def_offset = SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash );
		if ( services_offset <= 0 || weapons_offset <= 0 || attribute_offset <= 0 || item_offset <= 0 || def_offset <= 0 )
		{
			return;
		}

		const auto services = memory::safe_read<std::uintptr_t>( info.pawn + services_offset ).value_or( 0 );
		if ( !services )
		{
			return;
		}

		const auto base = services + weapons_offset;
		const auto size = memory::safe_read<int>( base ).value_or( 0 );
		const auto data = memory::safe_read<std::uintptr_t>( base + 0x8 ).value_or( 0 );
		if ( !data || size <= 0 || size > 64 )
		{
			return;
		}

		namespace ids = cstypes::item_definition_index;
		const auto bump = [ ]( std::uint8_t& v ) { if ( v < 9 ) ++v; };

		for ( int i = 0; i < size; ++i )
		{
			const auto handle = memory::safe_read<std::uint32_t>( data + static_cast<std::uintptr_t>( i ) * sizeof( std::uint32_t ) ).value_or( 0 );
			if ( !handle || handle == 0xFFFFFFFFu )
			{
				continue;
			}

			const auto weapon = systems::g_entities.lookup( handle );
			if ( !weapon )
			{
				continue;
			}

			switch ( memory::safe_read<std::uint16_t>( weapon + attribute_offset + item_offset + def_offset ).value_or( 0 ) )
			{
			case ids::weapon_c4_explosive: info.has_c4 = true; break;
			case ids::weapon_zeus_x27: info.has_taser = true; break;
			case ids::weapon_high_explosive_grenade: bump( info.grenades[ 0 ] ); break;
			case ids::weapon_flashbang: bump( info.grenades[ 1 ] ); break;
			case ids::weapon_smoke_grenade: bump( info.grenades[ 2 ] ); break;
			case ids::weapon_molotov:
			case ids::weapon_incendiary_grenade: bump( info.grenades[ 3 ] ); break;
			case ids::weapon_decoy_grenade: bump( info.grenades[ 4 ] ); break;
			default: break;
			}
		}
	}

	// Readiness: le os tempos da arma ativa e passa pro tracker do jogador
	// (readiness_bar.hpp explica as fontes e os fallbacks).
	void overlay::read_readiness( info& info )
	{
		readiness::input in{};
		in.weapon = info.weapon.ptr;

		const auto globals = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
		in.now = globals ? memory::safe_read<float>( globals + 0x30 ).value_or( -1.0f ) : -1.0f;

		if ( in.weapon && info.weapon.vdata )
		{
			const auto weapon = in.weapon;
			const auto vdata = info.weapon.vdata;

			const auto next_offset = SCHEMA( "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"_hash );
			const auto ratio_offset = SCHEMA( "C_BasePlayerWeapon", "m_flNextPrimaryAttackTickRatio"_hash );
			if ( next_offset > 0 )
			{
				const auto tick = memory::safe_read<int>( weapon + next_offset ).value_or( 0 );
				auto ratio = ratio_offset > 0 ? memory::safe_read<float>( weapon + ratio_offset ).value_or( 0.0f ) : 0.0f;
				if ( !std::isfinite( ratio ) )
					ratio = 0.0f;
				if ( tick > 0 )
					in.next_attack = ( static_cast<float>( tick ) + std::clamp( ratio, 0.0f, 1.0f ) ) * cstypes::tick_interval;
			}

			if ( const auto deploy_offset = SCHEMA( "C_CSWeaponBase", "m_nDeployTick"_hash ); deploy_offset > 0 )
			{
				const auto tick = memory::safe_read<int>( weapon + deploy_offset ).value_or( 0 );
				if ( tick > 0 )
					in.deploy_start = static_cast<float>( tick ) * cstypes::tick_interval;
			}

			if ( const auto shot_offset = SCHEMA( "C_CSWeaponBase", "m_fLastShotTime"_hash ); shot_offset > 0 )
				in.last_shot = memory::safe_read<float>( weapon + shot_offset ).value_or( -1.0f );

			if ( const auto offset = SCHEMA( "CCSWeaponBaseVData", "m_flDeployDuration"_hash ); offset > 0 )
				in.deploy_duration = memory::safe_read<float>( vdata + offset ).value_or( 0.0f );

			// CFiringModeFloat = float[2]; [0] = modo primario.
			if ( const auto offset = SCHEMA( "CCSWeaponBaseVData", "m_flCycleTime"_hash ); offset > 0 )
				in.cycle_time = memory::safe_read<float>( vdata + offset ).value_or( 0.0f );

			const auto attribute_offset = SCHEMA( "C_EconEntity", "m_AttributeManager"_hash );
			const auto item_offset = SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			const auto def_offset = SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash );
			if ( attribute_offset > 0 && item_offset > 0 && def_offset > 0 )
				in.def_index = memory::safe_read<std::uint16_t>( weapon + attribute_offset + item_offset + def_offset ).value_or( 0 );

			in.clip = info.weapon.ammo;
			in.in_reload = info.is_reloading;
		}

		if ( !std::isfinite( in.now ) )
			in.now = -1.0f;
		if ( !std::isfinite( in.last_shot ) )
			in.last_shot = -1.0f;
		if ( !std::isfinite( in.deploy_duration ) )
			in.deploy_duration = 0.0f;
		if ( !std::isfinite( in.cycle_time ) )
			in.cycle_time = 0.0f;

		const auto out = this->m_readiness[ info.controller ].update( in, this->m_reload_times );
		info.weapon_busy = out.busy;
		info.weapon_ready = out.ready;
	}

	overlay::info overlay::get_info( const systems::entities::cached& player, const systems::local::snapshot& local )
	{
		info info{};
		info.controller = player.ptr;

		if ( !info.controller )
		{
			return info;
		}

		if ( !memory::read<bool>( info.controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
		{
			return info;
		}

		const auto pawn_handle = memory::read<std::uint32_t>( info.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
		if ( !pawn_handle )
		{
			return info;
		}

		info.pawn = systems::g_entities.lookup( pawn_handle );
		if ( !info.pawn || info.pawn == local.view_pawn( ) )
		{
			return info;
		}

		info.health = memory::read<int>( info.pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
		if ( info.health <= 0 )
		{
			return info;
		}

		info.team = memory::read<int>( info.pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		info.is_other_team = local.is_this_other_team( info.team );

		const auto game_scene_node = memory::read<std::uintptr_t>( info.pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			return info;
		}

		// m_bDormant is ambiguous across the current schema scopes and can
		// resolve to unrelated data. Keep the last known transform, as chams do.

		const auto steam_offset = SCHEMA( "CBasePlayerController", "m_steamID"_hash );
		if ( steam_offset > 0 )
			info.steam_id = memory::safe_read<std::uint64_t>( info.controller + steam_offset ).value_or(0);

		const auto name_ptr = memory::read<std::uintptr_t>( info.controller + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) );
		if ( name_ptr )
		{
			info.name = memory::read_string( name_ptr, 128 );
			std::ranges::transform( info.name, info.name.begin( ), [ ]( unsigned char c ) { return std::tolower( c ); } );
		}

		const auto money_services = memory::read<std::uintptr_t>( info.controller + SCHEMA( "CCSPlayerController", "m_pInGameMoneyServices"_hash ) );
		if ( money_services )
		{
			info.money = memory::read<int>( money_services + SCHEMA( "CCSPlayerController_InGameMoneyServices", "m_iAccount"_hash ) );
		}

		const auto item_services = memory::read<std::uintptr_t>( info.pawn + SCHEMA( "C_BasePlayerPawn", "m_pItemServices"_hash ) );
		if ( item_services )
		{
			info.has_helmet = memory::read<bool>( item_services + SCHEMA( "CCSPlayer_ItemServices", "m_bHasHelmet"_hash ) );
			info.has_defuser = memory::read<bool>( item_services + SCHEMA( "CCSPlayer_ItemServices", "m_bHasDefuser"_hash ) );
		}

		info.origin = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
		info.distance = systems::g_view.origin( ).distance( info.origin ) * 0.01905f;
		info.ping = memory::read<int>( info.controller + SCHEMA( "CCSPlayerController", "m_iPing"_hash ) );
		info.armor = memory::read<int>( info.pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) );
		info.is_scoped = memory::read<bool>( info.pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) );
		info.is_defusing = memory::read<bool>( info.pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsDefusing"_hash ) );
		info.is_flashed = memory::read<float>( info.pawn + SCHEMA( "C_CSPlayerPawnBase", "m_flFlashBangTime"_hash ) ) > 0.0f;

		// spotted: o mesmo estado que acende o blip no radar nativo
		// (m_bSpotted ou algum bit de observador em m_bSpottedByMask).
		{
			const auto state_offset = SCHEMA( "C_CSPlayerPawn", "m_entitySpottedState"_hash );
			const auto spotted_offset = SCHEMA( "EntitySpottedState_t", "m_bSpotted"_hash );
			const auto mask_offset = SCHEMA( "EntitySpottedState_t", "m_bSpottedByMask"_hash );
			// Reveal radar so escreve nos inimigos; aliados continuam confiaveis.
			if ( state_offset > 0 && !( info.is_other_team && m_spotted_untrusted ) )
			{
				const auto state = info.pawn + state_offset;
				if ( spotted_offset > 0 )
					info.is_spotted = memory::safe_read<bool>( state + spotted_offset ).value_or( false );
				if ( !info.is_spotted && mask_offset > 0 )
					info.is_spotted = memory::safe_read<std::uint64_t>( state + mask_offset ).value_or( 0 ) != 0;
			}
		}

		// hostage: pegando (animacao de grab) ou ja carregando. Os campos so
		// existem em mapa de refem; fora dele ficam false.
		{
			auto grab_offset = SCHEMA( "C_CSPlayerPawn", "m_bIsGrabbingHostage"_hash );
			if ( grab_offset <= 0 )
				grab_offset = SCHEMA( "C_CSPlayerPawnBase", "m_bIsGrabbingHostage"_hash );
			if ( grab_offset > 0 )
				info.is_grabbing_hostage = memory::safe_read<bool>( info.pawn + grab_offset ).value_or( false );

			const auto services_offset = SCHEMA( "C_CSPlayerPawn", "m_pHostageServices"_hash );
			const auto carried_offset = SCHEMA( "CCSPlayer_HostageServices", "m_hCarriedHostage"_hash );
			if ( services_offset > 0 && carried_offset > 0 )
			{
				const auto services = memory::safe_read<std::uintptr_t>( info.pawn + services_offset ).value_or( 0 );
				const auto handle = services ? memory::safe_read<std::uint32_t>( services + carried_offset ).value_or( 0xFFFFFFFFu ) : 0xFFFFFFFFu;
				// So o handle: lookup nao confere serial (slot reaproveitado casaria) e o
				// refem pode nem estar networkado pra nos enquanto o handle e valido.
				info.has_hostage = handle && handle != 0xFFFFFFFFu;
			}
		}

		info.bones = systems::g_bones.get_skeleton( info.pawn );

		{
			const auto eye = detail::observer_eye(local);
			const auto skip = local.view_pawn( );
			auto any_visible{ false };

			for ( auto i = 0u; i < info.bones.size( ); ++i )
			{
				const auto& pos = info.bones[ i ].position;
				if ( !eye || !detail::finite(pos) || pos.length_sqr( ) < 1.0f )
				{
					continue;
				}

				const auto vis = detail::point_visible(*eye,pos,skip,info.pawn);
				info.visibility_known=true;

				info.bone_visible[ i ] = vis;
				any_visible = any_visible || vis;
			}

			info.is_visible = any_visible;
		}

		info.bounds=systems::g_bounds.get(info.pawn);
		const auto& skeleton_cfg=settings::g_esp.m_player.m_overlay[info.is_other_team ? 0 : 1].m_skeleton;
		if(local.is_alive && skeleton_cfg.enabled.value &&
			skeleton_cfg.type == settings::esp::player::overlay::skeleton::mode::backtrack) {
			const auto eye=detail::observer_eye(local);
			const auto record=combat::g_shared.lc().get_oldest_was_valid_visual(info.pawn);
			if(eye && record && record->origin.distance(info.origin)>=0.25f) {
				for(std::size_t i=0;i<info.historical_positions.size();++i) {
					const auto pos=record->bones[i].position;
					info.historical_positions[i]=pos;
					info.historical_visible[i]=detail::finite(pos) && pos.length_sqr()>=1.0f &&
						detail::point_visible(*eye,pos,local.view_pawn(),info.pawn);
				}
				info.historical_valid=true;
			}
		}

		// skeleton do backtrack do trigger: so inimigo, so com trigger backtrack +
		// checkbox skeleton no grupo da arma atual (janela publicada pelo legit)
		if ( const auto trigger_ticks = combat::g_legit.trigger_backtrack_visual_ticks( ); trigger_ticks > 0 && local.is_alive && info.is_other_team )
		{
			const auto eye = detail::observer_eye( local );
			const auto record = combat::g_shared.lc( ).get_oldest_was_valid_visual( info.pawn, trigger_ticks );
			if ( eye && record && record->origin.distance( info.origin ) >= 0.25f )
			{
				for ( std::size_t i = 0; i < info.trigger_bt_positions.size( ); ++i )
				{
					const auto pos = record->bones[ i ].position;
					info.trigger_bt_positions[ i ] = pos;
					info.trigger_bt_visible[ i ] = detail::finite( pos ) && pos.length_sqr( ) >= 1.0f &&
						detail::point_visible( *eye, pos, local.view_pawn( ), info.pawn );
				}
				info.trigger_bt_valid = true;
			}
		}

		const auto weapon_services = memory::read<std::uintptr_t>( info.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
		if ( weapon_services )
		{
			const auto weapon_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
			if ( weapon_handle )
			{
				info.weapon.ptr = systems::g_entities.lookup( weapon_handle );
				if ( info.weapon.ptr )
				{
					info.weapon.vdata = memory::read<std::uintptr_t>( info.weapon.ptr + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 );
					if ( info.weapon.vdata )
					{
						const auto ammunition=ammo_bar::read(info.weapon.ptr,info.weapon.vdata,
							SCHEMA("C_BasePlayerWeapon","m_iClip1"_hash),
							SCHEMA("CBasePlayerWeaponVData","m_iMaxClip1"_hash),
							[](std::uintptr_t address){return memory::safe_read<int>(address);});
						info.weapon.ammo=ammunition.first;
						info.weapon.max_ammo=ammunition.second;

						const auto reload_offset = SCHEMA( "C_CSWeaponBase", "m_bInReload"_hash );
						if ( reload_offset > 0 )
							info.is_reloading = memory::safe_read<bool>( info.weapon.ptr + reload_offset ).value_or( false );

						const auto weapon_name_ptr = memory::read<const char*>( info.weapon.vdata + SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) );
						if ( weapon_name_ptr )
						{
							info.weapon.name = memory::read_string( reinterpret_cast< std::uintptr_t >( weapon_name_ptr ), 64 );
							if ( info.weapon.name.starts_with( "weapon_" ) )
							{
								info.weapon.name.erase( 0, 7 );
							}
						}
					}
				}
			}
		}

		{
			const auto& extras=settings::g_esp.m_player.m_overlay[info.is_other_team?0:1];
			if(extras.m_item_tags.enabled.value) read_inventory(info);
			if(extras.m_readiness_bar.enabled.value) read_readiness(info);
		}

		if(settings::g_esp.m_player.m_overlay[info.is_other_team?0:1].m_ammo_bar.enabled.value) {
			// Game-thread only. Bounded diagnostic for live collection failures;
			// never print player names or account identifiers.
			static auto next=std::chrono::steady_clock::time_point{};
			const auto now=std::chrono::steady_clock::now();
			if(now>=next) {
				next=now+std::chrono::seconds(5);
				logging::console::print("[ammo bar] weapon={} vdata={} clip={} capacity={} drawable={}\n",
					info.weapon.ptr!=0,info.weapon.vdata!=0,info.weapon.ammo,info.weapon.max_ammo,
					ammo_bar::valid(info.weapon.ammo,info.weapon.max_ammo));
			}
		}
		return info;
	}

} // namespace features::esp::player
