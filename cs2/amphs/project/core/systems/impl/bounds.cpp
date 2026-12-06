#include <pch/pch.hpp>
#include <cmath>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>

#include "../systems.hpp"
#include <core/features/esp/item_geometry.hpp>
#include <core/features/esp/player_bounds.hpp>

namespace systems {

	bounds::data bounds::get_oriented_item( std::uintptr_t entity )
	{
		if (!entity || !g_view.has_camera()) return {};
		const auto collision=memory::safe_read<std::uintptr_t>(entity+SCHEMA("C_BaseEntity","m_pCollision"_hash)).value_or(0);
		const auto scene=memory::safe_read<std::uintptr_t>(entity+SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash)).value_or(0);
		if (!collision || !scene) return {};
		const auto mins=memory::safe_read<math::vector3>(collision+SCHEMA("CCollisionProperty","m_vecMins"_hash));
		const auto maxs=memory::safe_read<math::vector3>(collision+SCHEMA("CCollisionProperty","m_vecMaxs"_hash));
		const auto origin=memory::safe_read<math::vector3>(scene+SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash));
		const auto angles=memory::safe_read<math::vector3>(scene+SCHEMA("CGameSceneNode","m_angAbsRotation"_hash));
		if (!mins || !maxs || !origin || !angles) return {};
		// Use one camera snapshot for all eight rotated corners.
		const auto view=g_view.matrix();
		features::esp::item_geometry::matrix snapshot{};
		for(int r=0;r<4;++r) for(int c=0;c<4;++c) snapshot[r][c]=view[r][c];
		const auto [width,height]=xdraw::viewport_size();
		const auto box=features::esp::item_geometry::project(
			{mins->x,mins->y,mins->z},{maxs->x,maxs->y,maxs->z},
			{origin->x,origin->y,origin->z},{angles->x,angles->y,angles->z},snapshot,
			static_cast<float>(width),static_cast<float>(height));
		return {{box.left,box.top},{box.right,box.bottom},box.valid};
	}

	bounds::data bounds::get( std::uintptr_t entity )
	{
		if (!entity || !g_view.has_camera()) return {};
		const int collision_offset=SCHEMA("C_BaseEntity","m_pCollision"_hash);
		const int scene_offset=SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash);
		const int origin_offset=SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash);
		const int mins_offset=SCHEMA("CCollisionProperty","m_vecMins"_hash);
		const int maxs_offset=SCHEMA("CCollisionProperty","m_vecMaxs"_hash);
		if (collision_offset<=0 || scene_offset<=0 || origin_offset<=0 || mins_offset<=0 || maxs_offset<=0)
			return {};
		const auto collision=memory::safe_read<std::uintptr_t>(entity+collision_offset).value_or(0);
		const auto scene=memory::safe_read<std::uintptr_t>(entity+scene_offset).value_or(0);
		if (!collision || !scene) return {};

		// Read the evaluated world origin, not the quantized network-origin type.
		const auto origin=memory::safe_read<math::vector3>(scene+origin_offset);
		const auto mins=memory::safe_read<math::vector3>(collision+mins_offset);
		const auto maxs=memory::safe_read<math::vector3>(collision+maxs_offset);
		if (!origin || !mins || !maxs) return {};

		const auto view=g_view.matrix();
		features::esp::item_geometry::matrix snapshot{};
		for (int r=0;r<4;++r) for (int c=0;c<4;++c) snapshot[r][c]=view[r][c];
		const auto [width,height]=xdraw::viewport_size();
		const auto box=features::esp::player_bounds::project(
			{mins->x,mins->y,mins->z},{maxs->x,maxs->y,maxs->z},
			{origin->x,origin->y,origin->z},snapshot,static_cast<float>(width),static_cast<float>(height));
		return {{box.left,box.top},{box.right,box.bottom},box.valid};
	}

} // namespace systems
