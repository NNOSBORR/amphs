#pragma once

#include <core/features/preview/preview.hpp>

namespace features::preview::panorama {

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context );
	void shutdown( );

	void process_main_thread( );
	void tick_render_thread( );
	bool run_panorama_script( const char* script );
	bool run_hud_panorama_script( const char* script );
	bool run_panorama_script_bridged( const char* script );

	void request( const preview::request& req );
	void set_rotation( float rotation_x, float rotation_y );
	void set_placement_seed( float offset_x, float offset_y, float rotation, bool apply_now );
	void placement_input( preview::pointer_event event, float local_x, float local_y, int wheel );
	[[nodiscard]] preview::placement_result get_placement( );
	void set_placement_pick( float pixel_x, float pixel_y, bool valid );
	void keep_alive( );
	void close( );

	[[nodiscard]] bool bone_uv( const char* bone, float& u, float& v );
	[[nodiscard]] bool has_bone_projection( );
	[[nodiscard]] std::uintptr_t preview_player_entity( );
	[[nodiscard]] std::uintptr_t preview_weapon_entity( );
	[[nodiscard]] int weapon_comparison_side( std::uintptr_t entity );

	[[nodiscard]] preview::frame get_frame( );
	[[nodiscard]] preview::frame get_occluded_frame( );
	[[nodiscard]] bool read_frame_pixels( std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height );
	[[nodiscard]] ID3D11ShaderResourceView* snapshot_frame( );
	[[nodiscard]] int comparison_side( std::uintptr_t entity );
	[[nodiscard]] std::uintptr_t comparison_scene_object( std::uintptr_t entity, std::uintptr_t scene_object );
	[[nodiscard]] preview::status get_status( );
	[[nodiscard]] const char* status_text( );

} // namespace features::preview::panorama
