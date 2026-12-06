#pragma once

#include <cstdint>
#include <string>

namespace features::misc::accessory_models {

	inline constexpr const char* hat_names[]{ "none", "party hat", "top hat", "wizard hat", "alien", "banana", "sprout", "helmet", "armor helmet" };
	inline constexpr const char* eyewear_names[]{ "none", "glasses", "nose glasses" };
	inline constexpr const char* hats[]{
		nullptr,
		"models/photobooth/silly_hats/party.vmdl",
		"models/photobooth/silly_hats/top_hat.vmdl",
		"models/photobooth/silly_hats/wizard_hat.vmdl",
		"models/photobooth/silly_hats/alien.vmdl",
		"models/photobooth/silly_hats/banana.vmdl",
		"models/photobooth/silly_hats/sprout.vmdl",
		"models/photobooth/silly_hats/helmet.vmdl",
		"models/photobooth/silly_hats/armor_helmet.vmdl",
	};
	inline constexpr const char* eyewear[]{ nullptr, "models/photobooth/silly_hats/glasses.vmdl", "models/photobooth/silly_hats/nose_glasses.vmdl" };

} // namespace features::misc::accessory_models

namespace features::misc::client_props {

	inline constexpr std::uint32_t invalid_handle{ 0xffffffffu };
	// Native CTransform: local position/scale followed by an xyzw quaternion.
	struct alignas( 16 ) transform
	{
		float pos[3]{};
		float scale{ 1.0f };
		float quat[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
	};

	// Game thread only. Implemented alongside the existing chicken spawner;
	// the same map-owned precache and serial-checked handles serve both users.
	[[nodiscard]] std::uint32_t full_handle( std::uintptr_t entity );
	[[nodiscard]] std::uintptr_t resolve( std::uint32_t handle );
	[[nodiscard]] std::string model_name( std::uintptr_t entity );
	[[nodiscard]] std::uint32_t spawn( std::uintptr_t parent, const char* model, const char* attachment );
	[[nodiscard]] bool place( std::uintptr_t prop, std::uintptr_t parent, const char* attachment, const transform& xf );
	// prop_dynamic solto no mundo (sem parent), sem sombra e sem colisao.
	// `group_source` so empresta o spawn group (o prop morre com o mapa).
	[[nodiscard]] std::uint32_t spawn_world( std::uintptr_t group_source, const char* model );
	// Mesmo prop solto, escolhendo se projeta sombra (pet 3D: sim; domo: nao).
	[[nodiscard]] std::uint32_t spawn_world( std::uintptr_t group_source, const char* model, bool shadows );
	// prop_dynamic animado: comeca tocando a sequencia `anim` (KV DefaultAnim), em loop ou nao.
	[[nodiscard]] std::uint32_t spawn_world_anim( std::uintptr_t group_source, const char* model, bool shadows, const char* anim, bool loop );
	// material group por nome (variantes de cor dos pets: "c0".."c9")
	bool set_material_group( std::uintptr_t entity, const char* group );
	void remove( std::uint32_t& handle );

} // namespace features::misc::client_props
