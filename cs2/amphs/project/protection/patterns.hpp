#ifndef PATTERNS_HPP
#define PATTERNS_HPP

namespace protection::addresses { union address_t; }

namespace patterns {

	extern const ::protection::addresses::address_t& add_entity;
	extern const ::protection::addresses::address_t& base_fire_guns_get_inaccuracy;
	extern const ::protection::addresses::address_t& button_state_alloc;
	extern const ::protection::addresses::address_t& cmd_interpreter;
	extern const ::protection::addresses::address_t& create_move;
	extern const ::protection::addresses::address_t& csgo_input;
	extern const ::protection::addresses::address_t& draw_flash_effect;
	extern const ::protection::addresses::address_t& land_effects;
	extern const ::protection::addresses::address_t& draw_legs;
	extern const ::protection::addresses::address_t& draw_overhead;
	extern const ::protection::addresses::address_t& draw_scene_object;
	extern const ::protection::addresses::address_t& draw_scene_object_array;
	extern const ::protection::addresses::address_t& draw_skybox_array;
	extern const ::protection::addresses::address_t& dynamic_light_alloc;
	extern const ::protection::addresses::address_t& dynamic_light_manager;
	extern const ::protection::addresses::address_t& dynamic_light_time;
	extern const ::protection::addresses::address_t& engine_client_cmd;
	extern const ::protection::addresses::address_t& entity_list;
	extern const ::protection::addresses::address_t& filesystem_close;
	extern const ::protection::addresses::address_t& find_hud_element;
	extern const ::protection::addresses::address_t& frame_input_ring_base;
	extern const ::protection::addresses::address_t& frame_input_ring_idx;
	extern const ::protection::addresses::address_t& frame_stage_notify;
	extern const ::protection::addresses::address_t& game_entity_system;
	extern const ::protection::addresses::address_t& game_event_get_controller;
	extern const ::protection::addresses::address_t& game_event_get_float;
	extern const ::protection::addresses::address_t& game_event_get_int;
	extern const ::protection::addresses::address_t& game_event_get_pawn;
	extern const ::protection::addresses::address_t& game_event_get_string;
	extern const ::protection::addresses::address_t& game_event_manager;
	extern const ::protection::addresses::address_t& game_rules;
	extern const ::protection::addresses::address_t& game_scene_node_set_mesh_group;
	extern const ::protection::addresses::address_t& game_scene_node_set_skeleton;
	extern const ::protection::addresses::address_t& game_trace_manager;
	extern const ::protection::addresses::address_t& generate_primitives;
	extern const ::protection::addresses::address_t& get_aim_punch;
	extern const ::protection::addresses::address_t& get_removed_aim_punch;
	extern const ::protection::addresses::address_t& get_bone_index;
	extern const ::protection::addresses::address_t& get_glow_color;
	extern const ::protection::addresses::address_t& get_inaccuracy;
	extern const ::protection::addresses::address_t& get_interp_amount;
	extern const ::protection::addresses::address_t& get_spread;
	extern const ::protection::addresses::address_t& get_net_channel;
	extern const ::protection::addresses::address_t& get_tick_view_angles;
	extern const ::protection::addresses::address_t& get_transforms_for_hitbox_list;
	extern const ::protection::addresses::address_t& get_usercmd;
	extern const ::protection::addresses::address_t& get_usercmd_base;
	extern const ::protection::addresses::address_t& get_view_angles;
	extern const ::protection::addresses::address_t& get_world_group_handle;
	extern const ::protection::addresses::address_t& get_world_group_id;
	// 2026-08-05 — porte glow do amphs (visuals.cpp game-thread hooks).
	extern const ::protection::addresses::address_t& glow_pawn_think;
	extern const ::protection::addresses::address_t& glow_set_type;
	extern const ::protection::addresses::address_t& glow_near_draw;
	extern const ::protection::addresses::address_t& glow_suppress_jnz;
	extern const ::protection::addresses::address_t& global_vars;
	extern const ::protection::addresses::address_t& handle_view_angles;
	extern const ::protection::addresses::address_t& history_field_alloc;
	extern const ::protection::addresses::address_t& hud;
	extern const ::protection::addresses::address_t& hud_death_notice_clear;
	extern const ::protection::addresses::address_t& hud_reticle_apply;
	extern const ::protection::addresses::address_t& hud_weapon_selection_update;
	extern const ::protection::addresses::address_t& init_particle_path_buffer;
	extern const ::protection::addresses::address_t& init_particle_path_buffer_alt;
	extern const ::protection::addresses::address_t& is_glowing;
	extern const ::protection::addresses::address_t& item_system;
	extern const ::protection::addresses::address_t& kv3_alloc;
	extern const ::protection::addresses::address_t& kv3_destroy;
	extern const ::protection::addresses::address_t& kv3_load;
	extern const ::protection::addresses::address_t& level_initialization;
	extern const ::protection::addresses::address_t& level_shutdown;
	extern const ::protection::addresses::address_t& light_data_queue;
	extern const ::protection::addresses::address_t& light_scene_object;
	extern const ::protection::addresses::address_t& local_player_controller;
	extern const ::protection::addresses::address_t& log_internal;
	extern const ::protection::addresses::address_t& material_create;
	extern const ::protection::addresses::address_t& material_manager;
	extern const ::protection::addresses::address_t& override_view;
	extern const ::protection::addresses::address_t& particle_create_effect;
	extern const ::protection::addresses::address_t& particle_destroy_effect;
	extern const ::protection::addresses::address_t& particle_find_attachment;
	extern const ::protection::addresses::address_t& particle_manager;
	extern const ::protection::addresses::address_t& particle_set_control_point;
	extern const ::protection::addresses::address_t& particle_set_entity_binding;
	extern const ::protection::addresses::address_t& particle_set_transform;
	extern const ::protection::addresses::address_t& planted_c4;
	extern const ::protection::addresses::address_t& post_network_data_received;
	extern const ::protection::addresses::address_t& prediction_finish_move;
	extern const ::protection::addresses::address_t& prediction_player;
	extern const ::protection::addresses::address_t& prediction_process_movement;
	extern const ::protection::addresses::address_t& prediction_reset_pawn;
	extern const ::protection::addresses::address_t& prediction_seed;
	extern const ::protection::addresses::address_t& prediction_set_pawn;
	extern const ::protection::addresses::address_t& prediction_set_state;
	extern const ::protection::addresses::address_t& prediction_setup_move;
	extern const ::protection::addresses::address_t& prediction_state;
	extern const ::protection::addresses::address_t& prepare_scene_material;
	extern const ::protection::addresses::address_t& process_input_event;
	extern const ::protection::addresses::address_t& read_frame_input;
	extern const ::protection::addresses::address_t& remove_entity;
	extern const ::protection::addresses::address_t& render_crosshair;
	extern const ::protection::addresses::address_t& render_decals;
	extern const ::protection::addresses::address_t& render_game_system_storage;
	extern const ::protection::addresses::address_t& render_scope;
	extern const ::protection::addresses::address_t& render_smoke;
	// grade de voxels da smoke (features/esp/smoke_volume.hpp): offsets lidos dos operandos
	extern const ::protection::addresses::address_t& smoke_volume_offset;
	extern const ::protection::addresses::address_t& smoke_volume_data_frame;
	extern const ::protection::addresses::address_t& smoke_volume_cells;
	extern const ::protection::addresses::address_t& render_view;
	extern const ::protection::addresses::address_t& resource_system_load;
	extern const ::protection::addresses::address_t& resource_system_precache;
	extern const ::protection::addresses::address_t& serialize_move_crc;
	extern const ::protection::addresses::address_t& service_read;
	extern const ::protection::addresses::address_t& set_info;
	extern const ::protection::addresses::address_t& set_player_model;
	extern const ::protection::addresses::address_t& set_postprocess_vec;
	extern const ::protection::addresses::address_t& set_shader_param;
	extern const ::protection::addresses::address_t& set_shader_param_i;
	extern const ::protection::addresses::address_t& set_view_angles;
	extern const ::protection::addresses::address_t& view_ambient_copy;
	extern const ::protection::addresses::address_t& set_local_player_ready;
	extern const ::protection::addresses::address_t& set_voice_data;
	extern const ::protection::addresses::address_t& simulation_player;
	extern const ::protection::addresses::address_t& sort_primitives;
	extern const ::protection::addresses::address_t& setup_fog;
	extern const ::protection::addresses::address_t& play_sound;
	extern const ::protection::addresses::address_t& string_copy;
	extern const ::protection::addresses::address_t& subtick_move_alloc;
	extern const ::protection::addresses::address_t& trace_bullet;
	extern const ::protection::addresses::address_t& trace_bullet_data_init;
	extern const ::protection::addresses::address_t& trace_bullet_free;
	extern const ::protection::addresses::address_t& trace_bullet_update;
	extern const ::protection::addresses::address_t& trace_filter_init;
	extern const ::protection::addresses::address_t& trace_filter_set_collision;
	extern const ::protection::addresses::address_t& trace_hull;
	extern const ::protection::addresses::address_t& trace_hull_context;
	extern const ::protection::addresses::address_t& trace_ray;
	extern const ::protection::addresses::address_t& trace_ray_entity;
	extern const ::protection::addresses::address_t& update_fov_sensitivity;
	extern const ::protection::addresses::address_t& utl_vector_push;
	extern const ::protection::addresses::address_t& view_matrix;
	// Viewmodel offset+FOV reader (bypass engine clamp) — amphs ViewmodelHook
	extern const ::protection::addresses::address_t& viewmodel_get_offset;
	// Hand rotation: C_CS2HudModelArms::UpdateAndSetupView — amphs HandRotateHook
	extern const ::protection::addresses::address_t& viewmodel_update_setup_view;
	extern const ::protection::addresses::address_t& viewmodel_calc;
	extern const ::protection::addresses::address_t& viewmodel_update_mesh;
	extern const ::protection::addresses::address_t& weapon_calculate_spread;
	extern const ::protection::addresses::address_t& weapon_get_entity_index;
	extern const ::protection::addresses::address_t& weapon_get_model_path;
	extern const ::protection::addresses::address_t& weapon_get_recoil_offset;
	extern const ::protection::addresses::address_t& weapon_get_viewmodel;
	extern const ::protection::addresses::address_t& weapon_recoil_data;
	extern const ::protection::addresses::address_t& weapon_set_mesh_group_mask;
	extern const ::protection::addresses::address_t& weapon_update_accuracy;
	extern const ::protection::addresses::address_t& weapon_update_composite_material;
	extern const ::protection::addresses::address_t& build_composite_material;
	extern const ::protection::addresses::address_t& composite_material_append;
	extern const ::protection::addresses::address_t& msys_material_variable_resolve;
	extern const ::protection::addresses::address_t& resource_name_set;
	extern const ::protection::addresses::address_t& composite_mutator_execute;
	extern const ::protection::addresses::address_t& kv3_member_name;
	extern const ::protection::addresses::address_t& composite_material_from_vars;
	extern const ::protection::addresses::address_t& pk_anchor_regen;
	extern const ::protection::addresses::address_t& pk_anchor_weapon;
	extern const ::protection::addresses::address_t& pk_anchor_glove;
	extern const ::protection::addresses::address_t& pk_anchor_glove_fp;
	extern const ::protection::addresses::address_t& blood_spray_create;
	extern const ::protection::addresses::address_t& weapon_update_mesh;
	extern const ::protection::addresses::address_t& weapon_update_skin;
	extern const ::protection::addresses::address_t& weapon_composite_counts;
	extern const ::protection::addresses::address_t& weapon_sticker_build_flag;
	extern const ::protection::addresses::address_t& econ_item_view_set_attribute;
	extern const ::protection::addresses::address_t& econ_item_view_remove_attribute;
	extern const ::protection::addresses::address_t& econ_item_view_invalidate_description;
	extern const ::protection::addresses::address_t& set_bodygroup;
	extern const ::protection::addresses::address_t& set_material_group;
	extern const ::protection::addresses::address_t& chicken_set_activity;
	extern const ::protection::addresses::address_t& chicken_look_at;
	extern const ::protection::addresses::address_t& entity_spawner_vtable;
	extern const ::protection::addresses::address_t& entity_spawner_spawn;
	extern const ::protection::addresses::address_t& entity_find_factory;
	extern const ::protection::addresses::address_t& entity_kv_find_or_create;
	extern const ::protection::addresses::address_t& entity_kv_set_string;
	extern const ::protection::addresses::address_t& entity_kv_set_vector;
	extern const ::protection::addresses::address_t& entity_kv3_set_type;
	extern const ::protection::addresses::address_t& entity_kv_destroy;
	extern const ::protection::addresses::address_t& entity_set_parent;
	extern const ::protection::addresses::address_t& entity_set_local_scale;
	extern const ::protection::addresses::address_t& entity_remove_hierarchy;
	extern const ::protection::addresses::address_t& entity_set_abs_origin;
	extern const ::protection::addresses::address_t& entity_set_abs_angles;
	extern const ::protection::addresses::address_t& entity_set_abs_scale;
	extern const ::protection::addresses::address_t& chicken_set_life_stage;

	// ── preview 3d (Panorama) — porte 2026-09-07 ─────────────────────────────
	// O preview de arma/agente e o PROPRIO painel do CS2 (MapItemPreviewPanel /
	// MapPlayerPreviewPanel) criado via V8 e capturado do render target. Assinaturas
	// revalidadas contra a client.dll/panorama.dll de 2026-09-07 (1 hit cada).
	extern const ::protection::addresses::address_t& panorama_ui_engine;
	extern const ::protection::addresses::address_t& panorama_main_menu_panel;
	extern const ::protection::addresses::address_t& panorama_hud_panel;
	extern const ::protection::addresses::address_t& panorama_run_script;
	extern const ::protection::addresses::address_t& panorama_create_render_targets;
	extern const ::protection::addresses::address_t& panorama_acquire_layer_rt;
	extern const ::protection::addresses::address_t& preview_player_ctor;
	extern const ::protection::addresses::address_t& preview_sticker_in_model_panel;
	extern const ::protection::addresses::address_t& release_composite_materials;
	extern const ::protection::addresses::address_t& create_preview_item;
	extern const ::protection::addresses::address_t& decode_preview_string;

	// ── ESP sobre o preview 3d ───────────────────────────────────────────────
	// GetBonePositionInPanelSpace faz a projecao do osso PRA DENTRO do painel —
	// sem ele seria preciso ler a matriz world_to_clip do painel e o bone array na
	// mao. Assinatura: ( panel, float* out_xy, const char* bone_name ) — repare
	// que a saida vem ANTES do nome do osso.
	extern const ::protection::addresses::address_t& get_bone_id_by_name;
	extern const ::protection::addresses::address_t& get_bone_position_in_panel_space;
	extern const ::protection::addresses::address_t& sticker_tool_slot;
	extern const ::protection::addresses::address_t& sticker_tool_index;
	extern const ::protection::addresses::address_t& sticker_tool_offset;
	extern const ::protection::addresses::address_t& sticker_tool_rotation;
	extern const ::protection::addresses::address_t& sticker_tool_scale;
	extern const ::protection::addresses::address_t& item_panel_pick_hit;
	extern const ::protection::addresses::address_t& keychain_tool_offset;
	extern const ::protection::addresses::address_t& input_system_cursor_owner;
	extern const ::protection::addresses::address_t& pick_cursor_return;
	extern const ::protection::addresses::address_t& get_position_in_panel_space;

	// ── chaveiro (charm) no mundo/HUD ────────────────────────────────────────
	extern const ::protection::addresses::address_t& add_keychain_entity;
	extern const ::protection::addresses::address_t& find_hud_keychain_addon;
	extern const ::protection::addresses::address_t& remove_hud_keychain_addon;

	// ── server lagger ────────────────────────────────────────────────────────
	extern const ::protection::addresses::address_t& network_game_client;
	extern const ::protection::addresses::address_t& net_messages;
	extern const ::protection::addresses::address_t& scene_batch_begin;
	extern const ::protection::addresses::address_t& frost_sky_test;
	extern const ::protection::addresses::address_t& frost_world_setter;
	extern const ::protection::addresses::address_t& render_queue_callback;
	extern const ::protection::addresses::address_t& server_entity_system;

} // namespace patterns

#endif // !PATTERNS_HPP
