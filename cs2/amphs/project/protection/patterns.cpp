#include <pch/pch.hpp>
#include <protection/game_addresses.hpp>

namespace patterns {

	const ::protection::addresses::address_t& add_entity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4889B720210000488D05*????????48890733D2+78~"),
		::protection::addresses::address_type::pattern,
		"client.dll:4889B720210000488D05*????????48890733D2+78~");

	const ::protection::addresses::address_t& base_fire_guns_get_inaccuracy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????84C00F84C6FEFFFF"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????84C00F84C6FEFFFF");

	const ::protection::addresses::address_t& button_state_alloc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B54CA088D4101894708EB16488B0F>E8????????488BD0488BCF-80"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B54CA088D4101894708EB16488B0F>E8????????488BD0488BCF-80");

	const ::protection::addresses::address_t& cmd_interpreter = ADDRESS_IMPL(
		::protection::addresses::hash("rendersystemdx11.dll:>E8????????4183BDC000000000"),
		::protection::addresses::address_type::pattern,
		"rendersystemdx11.dll:>E8????????4183BDC000000000");

	const ::protection::addresses::address_t& create_move = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:FFFFFFFF488D05*????????48890D????????+28~"),
		::protection::addresses::address_type::pattern,
		"client.dll:FFFFFFFF488D05*????????48890D????????+28~");

	const ::protection::addresses::address_t& csgo_input = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:84C0740C488D0D*????????E8????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:84C0740C488D0D*????????E8????????");

	const ::protection::addresses::address_t& draw_flash_effect = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:85D20F88????????48894C24??5556"),
		::protection::addresses::address_type::pattern,
		"client.dll:85D20F88????????48894C24??5556");

	// Landing effects of the pawn (Gear.JumpLand + impact sound by fall
	// velocity, xmm1), client 0x1808DE310 build 2026-10-14.
	const ::protection::addresses::address_t& land_effects = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:405553488DAC24????????4881EC????????488BD90F29B424????????488B89????????0F28F1"),
		::protection::addresses::address_type::pattern,
		"client.dll:405553488DAC24????????4881EC????????488BD90F29B424????????488B89????????0F28F1");

	const ::protection::addresses::address_t& draw_legs = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8BDC5553565741??498DAB????????4881EC????????8B4224"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8BDC5553565741??498DAB????????4881EC????????8B4224");

	const ::protection::addresses::address_t& draw_overhead = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC??488BD983FA??75??"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC??488BD983FA??75??");

	const ::protection::addresses::address_t& draw_scene_object = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:488D05*????????488907488B7C2448+8~"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:488D05*????????488907488B7C2448+8~");

	const ::protection::addresses::address_t& draw_scene_object_array = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:488BC4488950??488948??555356574154415541564157488DA8????????4881EC????????0F2970??"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:488BC4488950??488948??555356574154415541564157488DA8????????4881EC????????0F2970??");

	const ::protection::addresses::address_t& draw_skybox_array = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:4585C90F8E????????4C8BDC"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:4585C90F8E????????4C8BDC");

	const ::protection::addresses::address_t& dynamic_light_alloc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BD94533C0488B0D????????BA01000000>E8????????8B0B"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BD94533C0488B0D????????BA01000000>E8????????8B0B");

	const ::protection::addresses::address_t& dynamic_light_manager = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????4885C97408488BD7E8????????E8????????488B05"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????4885C97408488BD7E8????????E8????????488B05");

	const ::protection::addresses::address_t& dynamic_light_time = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20488BD985D2741A488B05????????F30F104830"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20488BD985D2741A488B05????????F30F104830");

	const ::protection::addresses::address_t& engine_client_cmd = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:488BC448895808488968104889701857415641574881EC????????0F2970D8410FB6E98D42FC4D8BF88BFA4C8BF183F801"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:488BC448895808488968104889701857415641574881EC????????0F2970D8410FB6E98D42FC4D8BF88BFA4C8BF183F801");

	const ::protection::addresses::address_t& entity_list = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????8BFBC1EB0E"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????8BFBC1EB0E");

	const ::protection::addresses::address_t& filesystem_close = ADDRESS_IMPL(
		::protection::addresses::hash("filesystem_stdio.dll:488D8F20FFFFFF8BD5>E8????????FFD3"),
		::protection::addresses::address_type::pattern,
		"filesystem_stdio.dll:488D8F20FFFFFF8BD5>E8????????FFD3");

	const ::protection::addresses::address_t& find_hud_element = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4885C04C8D761C"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4885C04C8D761C");

	const ::protection::addresses::address_t& frame_input_ring_base = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:488D05*????????0F1004C8"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:488D05*????????0F1004C8");

	const ::protection::addresses::address_t& frame_input_ring_idx = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:486315*????????83FA0A7D61"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:486315*????????83FA0A7D61");

	const ::protection::addresses::address_t& frame_stage_notify = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C241848896C2420574883EC40488BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C241848896C2420574883EC40488BF9");

	const ::protection::addresses::address_t& game_entity_system = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????EB028BC6"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????EB028BC6");

	const ::protection::addresses::address_t& game_event_get_controller = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D05*????????4D8BF8488901+80~"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D05*????????4D8BF8488901+80~");

	const ::protection::addresses::address_t& game_event_get_float = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????0F28D8895C2420"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????0F28D8895C2420");

	const ::protection::addresses::address_t& game_event_get_int = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????3D00800000"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????3D00800000");

	const ::protection::addresses::address_t& game_event_get_pawn = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D05*????????4D8BF8488901+88~"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D05*????????4D8BF8488901+88~");

	const ::protection::addresses::address_t& game_event_get_string = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????85DB0F9FC3"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????85DB0F9FC3");

	const ::protection::addresses::address_t& game_event_manager = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????488B01FF50??FFC3~"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????488B01FF50??FFC3~");

	const ::protection::addresses::address_t& game_rules = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????4C897010"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????4C897010");

	const ::protection::addresses::address_t& game_scene_node_set_mesh_group = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????8B852C850100"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????8B852C850100");

	const ::protection::addresses::address_t& game_scene_node_set_skeleton = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4084ED7417"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4084ED7417");

	const ::protection::addresses::address_t& game_trace_manager = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????488D3452~"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????488D3452~");

	const ::protection::addresses::address_t& generate_primitives = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:488D05*????????488905????????C605????????004883C428E9+20~"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:488D05*????????488905????????C605????????004883C428E9+20~");

	const ::protection::addresses::address_t& get_aim_punch = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:498B8E????????488D542420>E8????????F30F1015????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:498B8E????????488D542420>E8????????F30F1015????????");

	// Wrapper ( pawn, out, bool ) -> AimPunchServices (pawn+0x1598) com o tempo do
	// TICK (0x8534E0 na build 10-22). E o punch que o jogo soma no ShotAngle; o
	// get_aim_punch acima usa o tempo do render. Call site: log do shot angle.
	const ::protection::addresses::address_t& get_removed_aim_punch = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4C8BC0488D55??488BCBE8????????488D0D"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4C8BC0488D55??488BCBE8????????488D0D");

	const ::protection::addresses::address_t& get_bone_index = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:448B42??488B12E9"),
		::protection::addresses::address_type::pattern,
		"client.dll:448B42??488B12E9");

	const ::protection::addresses::address_t& get_glow_color = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????F30F10BE????????488BCF"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????F30F10BE????????488BCF");

	const ::protection::addresses::address_t& get_inaccuracy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??5556574881EC????????440F298424"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??5556574881EC????????440F298424");

	const ::protection::addresses::address_t& get_interp_amount = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????418B9668030000"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????418B9668030000");

	const ::protection::addresses::address_t& get_spread = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:486391????????488B818803000085D278104883FA02730AF30F10849050070000C3"),
		::protection::addresses::address_type::pattern,
		"client.dll:486391????????488B818803000085D278104883FA02730AF30F10849050070000C3");

	const ::protection::addresses::address_t& get_net_channel = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:4C8B05????????4D85C07410"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:4C8B05????????4D85C07410");

	const ::protection::addresses::address_t& get_tick_view_angles = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2408574881ECF0000000F30F100A488D8C2410010000418BD8488BFAE8????????F30F104F04"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2408574881ECF0000000F30F100A488D8C2410010000418BD8488BFAE8????????F30F104F04");

	const ::protection::addresses::address_t& get_transforms_for_hitbox_list = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??555657415441554881EC????????4963304D8BE0488BEA488BD985F6"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??555657415441554881EC????????4963304D8BE0488BEA488BD985F6");

	const ::protection::addresses::address_t& get_usercmd = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC208BDAE8????????4C8BC0"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC208BDAE8????????4C8BC0");

	const ::protection::addresses::address_t& get_usercmd_base = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC28>E8????????8B8010590000"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC28>E8????????8B8010590000");

	const ::protection::addresses::address_t& get_view_angles = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:8B0D????????8BD3>E8????????F20F1000"),
		::protection::addresses::address_type::pattern,
		"client.dll:8B0D????????8BD3>E8????????F20F1000");

	// Refeitas 2026-08-05 (build CS2 pos 03/08 quebrou as sigs de callsite).
	// Ambas agora apontam pro CORPO da funcao (nao pelo `>E8` do callsite),
	// entao sobrevivem a shifts do redor. Validadas 1-match no IDA 14172+.
	const ::protection::addresses::address_t& get_world_group_handle = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4055488BEC4883EC??85D2"),
		::protection::addresses::address_type::pattern,
		"client.dll:40 55 48 8B EC 48 83 EC ?? 85 D2");

	const ::protection::addresses::address_t& get_world_group_id = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B41??4885C074??488B40??8B48"),
		::protection::addresses::address_type::pattern,
		"client.dll:48 8B 41 ?? 48 85 C0 74 ?? 48 8B 40 ?? 8B 48");

	// 2026-08-05 — glow port do amphs. Sigs validadas 1-match no IDA (build 03/08+).
	// hkGlowPawnThink: sub_180C2CCB0 do amphs — pawn glow think, chama SetGlow.
	const ::protection::addresses::address_t& glow_pawn_think = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40555657488D6C24glowpawnthink"),
		::protection::addresses::address_type::pattern,
		"client.dll:40 55 56 57 48 8D 6C 24 ?? 48 81 EC ?? ?? ?? ?? 48 83 79");

	// SetGlow(glowProp, type, time) — chamado do detour do think pra REGISTRAR o
	// glowProp na lista do manager (write direto em m_iGlowType nao registra).
	const ::protection::addresses::address_t& glow_set_type = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??5748glowsettype"),
		::protection::addresses::address_type::pattern,
		"client.dll:48 89 5C 24 ?? 57 48 83 EC ?? 48 8B 05 ?? ?? ?? ?? 48 8B D9 F3 0F 10 41");

	// PlayerNearDrawThunk: vfunc de pawn (C_CSPlayerPawn slot 305) `return !IsCameraNearEye(this)` —
	// quando devolve true, modelo pode desenhar sem fade → outline nao some de perto.
	// Update 2026-10-22 (1.41.9.2): virou `if (vfunc 0xAC8) return true; return !near_eye_cache`
	// (IsCameraNearEye cacheado por frame em pawn+0x351C/0x3520); mesma assinatura bool(pawn).
	const ::protection::addresses::address_t& glow_near_draw = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20488B01488BD9FF90????????84C074??B0014883C4205BC3FF15"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20488B01488BD9FF90????????84C074??B0014883C4205BC3FF15");

	// GlowSuppressJnz: sig no meio do builder que aponta 0xA bytes antes do jnz
	// do cleanup por proximidade. NOPar 6 bytes desse jnz mantem glow em qualquer
	// range. Layout: 48 8B CB | E8 rel32 | 84 C0 | <jnz @ +0xA> | 48 8B 4F 18.
	const ::protection::addresses::address_t& glow_suppress_jnz = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BCBE8glowsuppress"),
		::protection::addresses::address_type::pattern,
		"client.dll:48 8B CB E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 48 8B 4F 18");

	const ::protection::addresses::address_t& global_vars = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B05*????????448B4044"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B05*????????448B4044");

	const ::protection::addresses::address_t& handle_view_angles = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:FFFFFFFF488D05*????????48890D????????+40~"),
		::protection::addresses::address_type::pattern,
		"client.dll:FFFFFFFF488D05*????????48890D????????+40~");

	const ::protection::addresses::address_t& history_field_alloc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????488BD0488D4E28"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????488BD0488D4E28");

	const ::protection::addresses::address_t& hud = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B05*????????4885C07471"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B05*????????4885C07471");

	const ::protection::addresses::address_t& hud_death_notice_clear = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:85C07509488D4EE0>E8????????488B5C2440"),
		::protection::addresses::address_type::pattern,
		"client.dll:85C07509488D4EE0>E8????????488B5C2440");

	// CCSGO_HudReticle::Apply — engine chama TODO frame, passando um int em [rcx+96]
	// (a2 recebido) que decide o modo do crosshair: 1=escondido (faca/nade/etc),
	// 2=nativo do player, 3=observer. Portada do vixy antigo (misc.cpp ReticleHook,
	// 14/07 — validada unica no client.dll de hoje). Force Crosshair hooka aqui
	// pra sobrescrever 1 -> 2 antes do original.
	// 30/09 (1.41.8.8): Valve inlinou o Apply no update do HUD (sub 0xEAB710) e trocou o
	// int de modo 1/2/3 por um bool "mostrar crosshair nativo" (byte em a2+0). Agora o
	// pattern aponta pro BUILDER que preenche a2 (this-0x20, a2) — RVA 0xEB01B0, unico
	// caller 0xEAB7BA — e o hook forca o byte pra 1 DEPOIS do original.
	const ::protection::addresses::address_t& hud_reticle_apply = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4053554154415541574883EC??48897424??4C8BE248897C24??488BD94C897424??E8????????4C8BF8E8"),
		::protection::addresses::address_type::pattern,
		"client.dll:4053554154415541574883EC??48897424??4C8BE248897C24??488BD94C897424??E8????????4C8BF8E8");

	const ::protection::addresses::address_t& hud_weapon_selection_update = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:498BE35FC3488BCB>E8????????488BCBE8????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:498BE35FC3488BCB>E8????????488BCBE8????????");

	const ::protection::addresses::address_t& init_particle_path_buffer = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??574883EC??8B41??488D79"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??574883EC??8B41??488D79");

	const ::protection::addresses::address_t& init_particle_path_buffer_alt = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??574883EC??8B41??488D79"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??574883EC??8B41??488D79");

	const ::protection::addresses::address_t& is_glowing = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:0000488BEA488BF9>E8????????4533F684C0"),
		::protection::addresses::address_type::pattern,
		"client.dll:0000488BEA488BF9>E8????????4533F684C0");

	const ::protection::addresses::address_t& item_system = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC28488B05????????4885C00F8581"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC28488B05????????4885C00F8581");

	const ::protection::addresses::address_t& kv3_alloc = ADDRESS_IMPL(
		::protection::addresses::hash("tier0.dll:40534883EC3080FA060FB6C241B916"),
		::protection::addresses::address_type::pattern,
		"tier0.dll:40534883EC3080FA060FB6C241B916");

	const ::protection::addresses::address_t& kv3_destroy = ADDRESS_IMPL(
		::protection::addresses::hash("tier0.dll:405741574883EC384C8B01448BFA498BC0488BF948C1E802"),
		::protection::addresses::address_type::pattern,
		"tier0.dll:405741574883EC384C8B01448BFA498BC0488BF948C1E802");

	const ::protection::addresses::address_t& kv3_load = ADDRESS_IMPL(
		::protection::addresses::hash("tier0.dll:44242848897C2420>E8????????0FB6D88B4C2444"),
		::protection::addresses::address_type::pattern,
		"tier0.dll:44242848897C2420>E8????????0FB6D88B4C2444");

	const ::protection::addresses::address_t& level_initialization = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D05*????????C6411000+B8~"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D05*????????C6411000+B8~");

	const ::protection::addresses::address_t& level_shutdown = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC??488B0D????????488D15????????4533C94533C0488B01FF50304885C074??488B0D????????488BD04C8B0141FF50404883C4??"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC??488B0D????????488D15????????4533C94533C0488B01FF50304885C074??488B0D????????488BD04C8B0141FF50404883C4??");

	const ::protection::addresses::address_t& light_data_queue = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:488B05*????????48C1E104+8"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:488B05*????????48C1E104+8");

	const ::protection::addresses::address_t& light_scene_object = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:>E8????????440F285C2460"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:>E8????????440F285C2460");

	const ::protection::addresses::address_t& local_player_controller = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48391D*????????7504B001"),
		::protection::addresses::address_type::pattern,
		"client.dll:48391D*????????7504B001");

	const ::protection::addresses::address_t& log_internal = ADDRESS_IMPL(
		::protection::addresses::hash("tier0.dll:>E8????????448B55B3"),
		::protection::addresses::address_type::pattern,
		"tier0.dll:>E8????????448B55B3");

	const ::protection::addresses::address_t& material_create = ADDRESS_IMPL(
		::protection::addresses::hash("materialsystem2.dll:48895C24??48896C24??48897424??48897C24??41564881EC????????488B05????????488BF2"),
		::protection::addresses::address_type::pattern,
		"materialsystem2.dll:48895C24??48896C24??48897424??48897C24??41564881EC????????488B05????????488BF2");

	const ::protection::addresses::address_t& material_manager = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????80A5E7000000EF"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????80A5E7000000EF");

	const ::protection::addresses::address_t& override_view = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:A8000000488D05*????????4C89742420+78~"),
		::protection::addresses::address_type::pattern,
		"client.dll:A8000000488D05*????????4C89742420+78~");

	// parse_report_hit saiu daqui (2026-10-08): resolvido pelo RTTI de
	// CCSUsrMsg_ReportHit em hooks/impl/cheat.cpp (resolve_report_hit_dtor).

	const ::protection::addresses::address_t& particle_create_effect = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8BDC534881EC90000000F20F1005"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8BDC534881EC90000000F20F1005");

	const ::protection::addresses::address_t& particle_destroy_effect = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:83FAFF0F84????????4154"),
		::protection::addresses::address_type::pattern,
		"client.dll:83FAFF0F84????????4154");

	// C_BaseEntity attachment lookup by name (sub_180952A70 em 2026-10-03):
	// (entidade, uint8_t* out, nome) -> *out = indice+1 do attachment no modelo, 0 = nao existe.
	// So attachments (hash MurmurHash2 seed 0x31415926), nunca ossos. O AddControlPoint
	// (particle_set_entity_binding) usa a mesma busca e cai pra PATTACH_ABSORIGIN_FOLLOW calado
	// quando falha (no HUD weapon isso = particula no olho).
	const ::protection::addresses::address_t& particle_find_attachment = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24084889742410574883EC20488BF9498BF0488B89????????488BDA488B01FF50684885C075"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24084889742410574883EC20488BF9498BF0488B89????????488BDA488B01FF50684885C075");

	const ::protection::addresses::address_t& particle_manager = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B35*????????44896C24??"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B35*????????44896C24??");

	const ::protection::addresses::address_t& particle_set_control_point = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC58F3410F105104F3410F1009F3410F105908"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC58F3410F105104F3410F1009F3410F105908");

	const ::protection::addresses::address_t& particle_set_entity_binding = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4154415541574881EC900000004D8BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:4154415541574881EC900000004D8BF9");

	const ::protection::addresses::address_t& particle_set_transform = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48896C24??48897424??574883EC40488BF9498BE9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48896C24??48897424??574883EC40488BF9498BE9");

	const ::protection::addresses::address_t& planted_c4 = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B1D*????????488BD34C8B81"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B1D*????????488BD34C8B81");

	const ::protection::addresses::address_t& post_network_data_received = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C241048894C24085556574154415541564157488DAC24????????4881EC????????4C8BF1488B0D????????488B01FF90B8000000488BC8488B10FF5238498BCE"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C241048894C24085556574154415541564157488DAC24????????4881EC????????4C8BF1488B0D????????488B01FF90B8000000488BC8488B10FF5238498BCE");

	const ::protection::addresses::address_t& prediction_finish_move = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:450FB6CC4D8BC6498BD5488BCF>E8????????488B8798010000"),
		::protection::addresses::address_type::pattern,
		"client.dll:450FB6CC4D8BC6498BD5488BCF>E8????????488B8798010000");

	const ::protection::addresses::address_t& prediction_player = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B4738488D0D????????488905*????????488D15????????83FD03"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B4738488D0D????????488905*????????488D15????????83FD03");

	const ::protection::addresses::address_t& prediction_process_movement = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4D8BC6498BD5488BCF488BD8>E8????????FFD3"),
		::protection::addresses::address_type::pattern,
		"client.dll:4D8BC6498BD5488BCF488BD8>E8????????FFD3");

	const ::protection::addresses::address_t& prediction_reset_pawn = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B114885D274??806A????75??488B05????????8B4044894218"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B114885D274??806A????75??488B05????????8B4044894218");

	const ::protection::addresses::address_t& prediction_seed = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:8B3D*????????488B03488BCB"),
		::protection::addresses::address_type::pattern,
		"client.dll:8B3D*????????488B03488BCB");

	const ::protection::addresses::address_t& prediction_set_pawn = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??574883EC2048C70100000000488BFA488BD94885D274??488B02"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??574883EC2048C70100000000488BFA488BD94885D274??488B02");

	const ::protection::addresses::address_t& prediction_set_state = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:8B81????????84D274??FFC08981????????C383E8018981????????75??80B9"),
		::protection::addresses::address_type::pattern,
		"client.dll:8B81????????84D274??FFC08981????????C383E8018981????????75??80B9");

	const ::protection::addresses::address_t& prediction_setup_move = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:498BD5498BCE458B4044>E8????????488B074D8BC6"),
		::protection::addresses::address_type::pattern,
		"client.dll:498BD5498BCE458B4044>E8????????488B074D8BC6");

	const ::protection::addresses::address_t& prediction_state = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????33D28B5B38"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????33D28B5B38");

	const ::protection::addresses::address_t& prepare_scene_material = ADDRESS_IMPL(
		::protection::addresses::hash("materialsystem2.dll:48895C24084889742410574883EC30488B5920"),
		::protection::addresses::address_type::pattern,
		"materialsystem2.dll:48895C24084889742410574883EC30488B5920");

	const ::protection::addresses::address_t& process_input_event = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:CCCC48895C2408574883EC20C6410800488D05*????????488901488BD9+20~"),
		::protection::addresses::address_type::pattern,
		"client.dll:CCCC48895C2408574883EC20C6410800488D05*????????488901488BD9+20~");

	const ::protection::addresses::address_t& read_frame_input = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4D8BC58BD3"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4D8BC58BD3");

	const ::protection::addresses::address_t& remove_entity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4889B720210000488D05*????????48890733D2+80~"),
		::protection::addresses::address_type::pattern,
		"client.dll:4889B720210000488D05*????????48890733D2+80~");

	// 30/09 (1.41.8.8): o call site (builder do reticle) foi recompilado, mas a funcao
	// em si ficou identica — pattern direto no prologo (RVA 0x82A300).
	const ::protection::addresses::address_t& render_crosshair = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2408574883EC20488BD9E8????????4885C00F84????????488B05????????80785800740DB001"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2408574883EC20488BD9E8????????4885C00F84????????488B05????????80785800740DB001");

	const ::protection::addresses::address_t& render_decals = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:B001488BD7498BCD>E8????????488B05"),
		::protection::addresses::address_type::pattern,
		"client.dll:B001488BD7498BCD>E8????????488B05");

	const ::protection::addresses::address_t& render_game_system_storage = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????418BD6E8????????418B5F"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????418BD6E8????????418B5F");

	const ::protection::addresses::address_t& render_scope = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC453574883EC68488BFA"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC453574883EC68488BFA");

	// +12: imm32 do "add rcx, X" = offset do volume no C_SmokeGrenadeProjectile
	const ::protection::addresses::address_t& smoke_volume_offset = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:66C781????????00014881C1????????E8????????488BCB4883C4205BE9"),
		::protection::addresses::address_type::pattern,
		"client.dll:66C781????????00014881C1????????E8????????488BCB4883C4205BE9");

	// +7: disp8 do ponteiro dos dados; +45: disp32 do indice do frame
	const ::protection::addresses::address_t& smoke_volume_data_frame = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B53184C8B4A??498B44C1084C0FA3C073??488B4308C7000000803F32C0488B5C24??4883C4305FC3486382????????4C8D4424"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B53184C8B4A??498B44C1084C0FA3C073??488B4308C7000000803F32C0488B5C24??4883C4305FC3486382????????4C8D4424");

	// +50: disp32 do inicio das celulas (16 B cada, densidade float em +0)
	const ::protection::addresses::address_t& smoke_volume_cells = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48C1E00F488D5424??4803C10F297424??4803C0C74424??0000803F488D4C24??C74424??000000000F57F6F3410F1084C1"),
		::protection::addresses::address_type::pattern,
		"client.dll:48C1E00F488D5424??4803C10F297424??4803C0C74424??0000803F488D4C24??C74424??000000000F57F6F3410F1084C1");

	const ::protection::addresses::address_t& render_smoke = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:5C24284889442420>E8????????488B5C2460"),
		::protection::addresses::address_type::pattern,
		"client.dll:5C24284889442420>E8????????488B5C2460");

	const ::protection::addresses::address_t& render_view = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8BDC53555741554881ECD8000000488D05????????48C7442448????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8BDC53555741554881ECD8000000488D05????????48C7442448????????");

	const ::protection::addresses::address_t& resource_system_load = ADDRESS_IMPL(
		::protection::addresses::hash("resourcesystem.dll:48895C24??48896C24??48897424??574883EC??488B01"),
		::protection::addresses::address_type::pattern,
		"resourcesystem.dll:48895C24??48896C24??48897424??574883EC??488B01");

	const ::protection::addresses::address_t& resource_system_precache = ADDRESS_IMPL(
		::protection::addresses::hash("resourcesystem.dll:405355574881EC80000000"),
		::protection::addresses::address_type::pattern,
		"resourcesystem.dll:405355574881EC80000000");

	const ::protection::addresses::address_t& serialize_move_crc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??5556574883EC30498BC0488BFA488BF1488B09F6C103"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??5556574883EC30498BC0488BFA488BF1488B09F6C103");

	const ::protection::addresses::address_t& service_read = ADDRESS_IMPL(
		::protection::addresses::hash("filesystem_stdio.dll:00488907488D05*????????488987E0000000~"),
		::protection::addresses::address_type::pattern,
		"filesystem_stdio.dll:00488907488D05*????????488987E0000000~");

	const ::protection::addresses::address_t& set_info = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:40554157488D6C24??4881EC????????4533FF"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:40554157488D6C24??4881EC????????4533FF");

	const ::protection::addresses::address_t& set_player_model = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D15????????488BCB>E8????????488BD7488BCB"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D15????????488BCB>E8????????488BD7488BCB");

	const ::protection::addresses::address_t& set_postprocess_vec = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:>E8????????440F289424"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:>E8????????440F289424");

	const ::protection::addresses::address_t& set_shader_param = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????0FB64335"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????0FB64335");

	const ::protection::addresses::address_t& set_shader_param_i = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48896C24??48897424??574883EC20660F6ECA418BF0"),
		::protection::addresses::address_type::pattern,
		"client.dll:48896C24??48897424??574883EC20660F6ECA418BF0");

	// fullbright: copia o ambiente pra view (RE neverwin 2026-10-28, 1 hit)
	const ::protection::addresses::address_t& view_ambient_copy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48897424??48897C24??55488BEC4883EC40488BF10F57C9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48897424??48897C24??55488BEC4883EC40488BF10F57C9");

	const ::protection::addresses::address_t& set_view_angles = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:85D275??486381"),
		::protection::addresses::address_type::pattern,
		"client.dll:85D275??486381");

	// Callback JS Panorama "SetLocalPlayerReady" — aceita a partida MM nativamente
	// ('this' ignorado; chamar com (nullptr, "")). Validado unico no client.dll atual.
	const ::protection::addresses::address_t& set_local_player_ready = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC?488BDA488D15????????488BCBFF15"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC?488BDA488D15????????488BCBFF15");

	// 2026-08-08: disp 0x14C8 -> 0x1458 (classe do hud encolheu no update do CS2);
	// 2026-11-21: disp 0x1458 -> 0x1468 (update 1.42.0.0); validado unico
	const ::protection::addresses::address_t& set_voice_data = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4C39B568140000"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4C39B568140000");

	const ::protection::addresses::address_t& simulation_player = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C3905*????????400F94C5"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C3905*????????400F94C5");

	const ::protection::addresses::address_t& sort_primitives = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:4585C90F84????????5556574883EC30"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:4585C90F84????????5556574883EC30");

	const ::protection::addresses::address_t& setup_fog = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48896C24??48897424??48894C24??5741544155415641574883EC20486302"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48896C24??48897424??48894C24??5741544155415641574883EC20486302");

	const ::protection::addresses::address_t& play_sound = ADDRESS_IMPL(
		::protection::addresses::hash("soundsystem.dll:4C8BDC55415541564157"),
		::protection::addresses::address_type::pattern,
		"soundsystem.dll:4C8BDC55415541564157");

	const ::protection::addresses::address_t& string_copy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????0F104588"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????0F104588");

	const ::protection::addresses::address_t& subtick_move_alloc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B54CA088D4101894708EB16488B0F>E8????????488BD0488BCF"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B54CA088D4101894708EB16488B0F>E8????????488BD0488BCF");

	const ::protection::addresses::address_t& trace_bullet = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40535741564883EC508B8424"),
		::protection::addresses::address_type::pattern,
		"client.dll:40535741564883EC508B8424");

	const ::protection::addresses::address_t& trace_bullet_data_init = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C240848896C2410488974241857415641574883EC40F20F1002"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C240848896C2410488974241857415641574883EC40F20F1002");

	const ::protection::addresses::address_t& trace_bullet_free = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????3BDE744E"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????3BDE744E");

	const ::protection::addresses::address_t& trace_bullet_update = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????F3440F105D74"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????F3440F105D74");

	const ::protection::addresses::address_t& trace_filter_init = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48897424??574883EC??0FB641??33FF24"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48897424??574883EC??0FB641??33FF24");

	const ::protection::addresses::address_t& trace_filter_set_collision = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:000041B800010000>E8????????4C397F38"),
		::protection::addresses::address_type::pattern,
		"client.dll:000041B800010000>E8????????4C397F38");

	const ::protection::addresses::address_t& trace_hull = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????440F2F6D4C"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????440F2F6D4C");

	const ::protection::addresses::address_t& trace_hull_context = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D8B????????4889442428488D45??F30F11442468F30F5805????????F30F114C24644889442420F30F11442458E8????????440F2F6D4C"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D8B????????4889442428488D45??F30F11442468F30F5805????????F30F114C24644889442420F30F11442458E8????????440F2F6D4C");

	const ::protection::addresses::address_t& trace_ray = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895424??48894C24??55535657415441564157488DAC24????????B8????0000"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895424??48894C24??55535657415441564157488DAC24????????B8????0000");

	const ::protection::addresses::address_t& trace_ray_entity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8BDC49895B0849896B1049897318574881EC8000000033C00F57C0660F7F442440498BF849C743C8FFFFFFFF488BF2488B9424B0000000"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8BDC49895B0849896B1049897318574881EC8000000033C00F57C0660F7F442440498BF849C743C8FFFFFFFF488BF2488B9424B0000000");

	const ::protection::addresses::address_t& update_fov_sensitivity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48896C24??4889742418574883EC30488BB9????????488BF1"),
		::protection::addresses::address_type::pattern,
		"client.dll:48896C24??4889742418574883EC30488BB9????????488BF1");

	const ::protection::addresses::address_t& utl_vector_push = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4C8BD0458B4A10"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4C8BD0458B4A10");

	const ::protection::addresses::address_t& view_matrix = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D0D*????????48C1E006"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D0D*????????48C1E006");

	// GetVmOffset — engine reads convar+clamp; hook overwrites after original (amphs)
	// 2026-11-21: prologo trocado no update 1.42.0.0 (push rdi + sub rsp,0x20 em vez de 5 push + sub rsp,0x20)
	const ::protection::addresses::address_t& viewmodel_get_offset = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48896C24??48897424??574883EC20498BE8488BF2488BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48896C24??48897424??574883EC20498BE8488BF2488BF9");

	// C_CS2HudModelArms::UpdateAndSetupView — hand roll/pitch/yaw + spin.
	// 10-28: angles nao vai mais pra [rax+18h] no prologo (fica em r12); mesma assinatura.
	const ::protection::addresses::address_t& viewmodel_update_setup_view = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC4448848204889501055534156488D68??4881EC"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC4448848204889501055534156488D68??4881EC");

	// C_CS2HudModelArms calc do viewmodel (bob/sway/in air/lower/ladder), chamado pela
	// UpdateAndSetupView com copias de origin/angles. Chama CViewEffects slot 12 (call [r9+60h]).
	const ::protection::addresses::address_t& viewmodel_calc = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC45556574157488DA8????????4881EC????????488BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC45556574157488DA8????????4881EC????????488BF9");

	const ::protection::addresses::address_t& viewmodel_update_mesh = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????498D8D??????????????488D5424"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????498D8D??????????????488D5424");

	const ::protection::addresses::address_t& weapon_calculate_spread = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:28F3440F11442420>E8????????488D85B0000000"),
		::protection::addresses::address_type::pattern,
		"client.dll:28F3440F11442420>E8????????488D85B0000000");

	// Match the entity-index helper itself. The old short call-site signature
	// now resolves to an unrelated function and leaves weapon selection at -1.
	const ::protection::addresses::address_t& weapon_get_entity_index = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC084C8B0D????????4C8BDA488B49104983C1104885C9"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC084C8B0D????????4C8BDA488B49104983C1104885C9");

	const ::protection::addresses::address_t& weapon_get_model_path = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2410564883EC20488B1D????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2410564883EC20488B1D????????");

	const ::protection::addresses::address_t& weapon_get_recoil_offset = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????488D44243C"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????488D44243C");

	const ::protection::addresses::address_t& weapon_get_viewmodel = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20488BD9E8????????4883BB8803000000"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20488BD9E8????????4883BB8803000000");

	const ::protection::addresses::address_t& weapon_recoil_data = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D0D*????????488D8424????????41B801000000"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D0D*????????488D8424????????41B801000000");

	const ::protection::addresses::address_t& weapon_set_mesh_group_mask = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48897424??574883EC??488D99????????488B71"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48897424??574883EC??488D99????????488B71");

	const ::protection::addresses::address_t& weapon_update_accuracy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:405741564883EC??488BF9E8????????4C8BF04885C0"),
		::protection::addresses::address_type::pattern,
		"client.dll:405741564883EC??488BF9E8????????4C8BF04885C0");

	// Custom paintkit colors. Ambas RE-validadas no IDA na build de 2026-08-05
	// (ver memoria project_amphs_paintkit_colors_RE_2026_08_05):
	//   build_composite_material  = sub_1807C5DD0(weapon, bool) — o arg1 e a ARMA
	//     (arg1 + 0x608 e o composite material, o mesmo ponteiro que
	//      weapon_update_composite_material ja recebe neste repo).
	//   composite_material_append = sub_1807C3150(vec, loose_var) — resolvido pelo
	//     E8 do 1o append (o de "g_flWearAmount"); e o append do
	//     CUtlVector<CompositeMaterialInputLooseVariable_t> (elemento 0x288).
	// ── Paintkit colors: 3 ancoras de MIDHOOK (RE 2026-08-05, build atual) ──
	// Offsets a somar no match: regen +9, weapon/knife +43, glove +15.
	// Update 1.41.8.8 (2026-09-30): o regen saiu do weapon_update_skin(weapon,bool)
	// pra um helper novo (weapon, item_view, bool, bool, ctx) em RVA 0x7FFE90;
	// vetor agora em rbp-0x30 (era rsp+0x20), item view segue em RDI.
	// ⚠️ No BuildModern desta build o item view esta em R13 (no amphs era R15:
	// `49 8B CF` virou `49 8B CD`).
	const ::protection::addresses::address_t& pk_anchor_regen = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D55??F30F1175??488D4D??F30F1175??F30F1175??F30F11B5????????C745??05000000E8"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D55??F30F1175??488D4D??F30F1175??F30F1175??F30F11B5????????C745??05000000E8");

	const ::protection::addresses::address_t& pk_anchor_weapon = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48897C243848C744244000000000897C2430FF50280F28D0"),
		::protection::addresses::address_type::pattern,
		"client.dll:48897C243848C744244000000000897C2430FF50280F28D0");

	// 1.41.9.0 (2026-10-08): registradores trocados — item view r14->rdi, zero
	// r13->rsi. O `mov rcx,rdi` faz parte da pattern de proposito: se o registro
	// do item view mudar de novo, a pattern quebra em vez de ler o errado.
	// Hook = match+17 (call [rax+0x28]); vetor segue em rsp+0x40.
	const ::protection::addresses::address_t& pk_anchor_glove = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BCF4889742448488974245089742440FF5028"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BCF4889742448488974245089742440FF5028");

	// BuildModern branch "gloves/paints/" (1P HUD / inspect). Unico no client.dll
	// 2026-08-28. Item view = R13, vetor = rsp+0x38, hook = match+45 (mov rdx,rax
	// imediatamente antes do 1o append de g_flWearAmount). O site 3P (pk_anchor_glove)
	// nao cobre este branch — daí o rebuild piscava sem pintar.
	const ::protection::addresses::address_t& pk_anchor_glove_fp = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:0F57C9498BCD48897C243848897C2440897C2430FF50280F28D0"),
		::protection::addresses::address_type::pattern,
		"client.dll:0F57C9498BCD48897C243848897C2440897C2430FF50280F28D0");

	// Blood color (features/world/blood_color.cpp): FX_CSBloodSpray (efeito "csblood",
	// sub_180D22040 em 2026-10-06), em volta do particle_create_effect do sangue de mundo:
	//   +0x00 `mov r8, rbx; mov rcx, rax; mov [rsp+20h], rdi; call create` (rbx = path)
	//   +0x15 `mov edx, [rsp+70h]; lea rcx, [rbp-28h]` (rax = manager, [rsp+70h] = indice)
	// 2 midhooks; o create em si NAO e hookado (PATTERN dele por call site no cheat).
	const ::protection::addresses::address_t& blood_spray_create = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8BC3488BC848897C2420E8????????E8????????8B542470488D4D"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8BC3488BC848897C2420E8????????E8????????8B542470488D4D");

	// sub_180744D00(out, name, vec) — monta o composite material a partir do vetor
	// de loose vars. ⭐ Recebe o VETOR como 3o argumento, e e o ponto de
	// convergencia de arma, faca E luva (9 xrefs, entre elas os sites que o amphs
	// hooka separadamente). Por isso da pra injetar as cores com UM detour normal,
	// sem midhook.
	const ::protection::addresses::address_t& composite_material_from_vars = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48895424??565741544155"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48895424??565741544155");

	const ::protection::addresses::address_t& build_composite_material = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4055564157488D6C24??4881EC????????488B05????????440FB6FA488BF180785800"),
		::protection::addresses::address_type::pattern,
		"client.dll:4055564157488D6C24??4881EC????????488B05????????440FB6FA488BF180785800");

	const ::protection::addresses::address_t& composite_material_append = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:C745??05000000>E8????????0F28B424????????4C39AD"),
		::protection::addresses::address_type::pattern,
		"client.dll:C745??05000000>E8????????0F28B424????????4C39AD");

    // Complete shader-variable resolver (installed RVA 0x2d3b0), not its
    // direct-material-value helper: glove wear uses expression source type 7.
    // Eleven arguments: descriptor in R9; in/out/count/material in args 5/6/7/8;
    // packed bounds and two context pointers in args 9/10/11. Verified against
    // the complete caller's rsp+0x20..0x50 stores and all callee stack accesses.
    // Exact prologue pins the stack layout used by this callback.
	// CResourceName::Set(this, const char* name, uint32 type_fourcc) — client.dll
	// sub_181979530 (build 2026-10-01). Chamado pelo loop que resolve o runtime
	// path de loose vars RESOURCE_TEXTURE dos composites (lea rcx,[rbx+180h];
	// r8d='vtex'). Usado pelo custom colors pra montar a loose var g_tPattern.
	const ::protection::addresses::address_t& resource_name_set = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48896C24??565741564883EC??8B4104488D7908498BE8488BD9A9FFFFFF3F"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48896C24??565741564883EC??8B4104488D7908498BE8488BD9A9FFFFFF3F");

	// Executor de CompMatPropertyMutator_t do composite (client sub_1814D7C80,
	// build 2026-10-01): (mutator, target KV3, CompositeMaterial instance, ?).
	// Mutator: +0 m_bEnabled, +4 m_nMutatorCommandType (1 = COPY_MATCHING_KEYS),
	// +0x48 m_strCopyMatchingKeys_InputContainerSrc, +0x378 m_vecConditions.
	// Instance: +0x30 count / +0x38 containers (stride 0x138, alias CUtlString +0xF0).
	// Hookado (jmp com trampolim) pelo custom colors: depois do COPY_MATCHING_KEYS
	// de "exposed_params" re-aplica o "econ_instance" (nossas loose vars).
	const ::protection::addresses::address_t& composite_mutator_execute = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC44C8948204C8940184889501048894808555356574154415541564157488DA8????????4881EC????????0F2970A8498BF8"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC44C8948204C8940184889501048894808555356574154415541564157488DA8????????4881EC????????0F2970A8498BF8");

	// KeyValues3 member name (client sub_1819B8380, build 2026-10-01):
	// (kv, index) -> const char*. So diagnostico do custom colors.
	const ::protection::addresses::address_t& kv3_member_name = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:0FB601C0E802240F3C09751B488B410885D278133B50107D0E448BC2488BD1488BC8E9????????33C0C3"),
		::protection::addresses::address_type::pattern,
		"client.dll:0FB601C0E802240F3C09751B488B410885D278133B50107D0E448BC2488BD1488BC8E9????????33C0C3");

	const ::protection::addresses::address_t& msys_material_variable_resolve = ADDRESS_IMPL(
		::protection::addresses::hash("materialsystem2.dll:48895C2408488974241048897C2418554154415541564157488D6C24904881EC70010000496381EC000000"),
		::protection::addresses::address_type::pattern,
		"materialsystem2.dll:48895C2408488974241048897C2418554154415541564157488D6C24904881EC70010000496381EC000000");

	const ::protection::addresses::address_t& weapon_update_composite_material = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C241048896C2418488974242057415641574883EC20440FB6F2488BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C241048896C2418488974242057415641574883EC20440FB6F2488BF9");

	const ::protection::addresses::address_t& weapon_update_mesh = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????498D8C2408060000"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????498D8C2408060000");

	const ::protection::addresses::address_t& weapon_update_skin = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4055564157488D6C24??4881EC????????488B05????????440FB6FA488BF1"),
		::protection::addresses::address_type::pattern,
		"client.dll:4055564157488D6C24??4881EC????????488B05????????440FB6FA488BF1");

	// Guarda do helper de regen (RVA 0x7FFE90 em 1.41.8.8): `cmp dword [rsi+0xAB0],0 / jg`
	// e `cmp dword [rsi+0xAC8],0 / jg` com rsi = ARMA (rcx). Owner do composite em
	// weapon+0x610 -> contadores em owner+0x4A0/+0x4B8 (materiais vivos / builds em
	// andamento). Nao chamamos: o changer le os disp32 em match+2 e match+15.
	// Unico no client.dll de 2026-09-30.
	const ::protection::addresses::address_t& weapon_composite_counts = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:83BE????????000F8F????????83BE????????000F8F"),
		::protection::addresses::address_type::pattern,
		"client.dll:83BE????????000F8F????????83BE????????000F8F");

	// Dentro do regen (weapon_update_skin, RVA 0x803fd0 em 1.41.9.3):
	// `movzx ebx, byte [rsi+X]` com rsi = ARMA; X = flag "stickers ja montados"
	// (0x1B20). Zerada, o regen dispara o build dos stickers (sub_180805130) =
	// segundo job de composite no mesmo owner. O neverwin grava 1 antes de todo
	// rebuild. Nao chamamos: o changer le o disp32 em match+3. Unico no client.
	const ::protection::addresses::address_t& weapon_sticker_build_flag = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:0FB69E????????488D8E????????488B01FF5018"),
		::protection::addresses::address_type::pattern,
		"client.dll:0FB69E????????488D8E????????488B01FF5018");

	const ::protection::addresses::address_t& econ_item_view_set_attribute = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20488BD94881C108020000"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20488BD94881C108020000");

	const ::protection::addresses::address_t& econ_item_view_remove_attribute = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20486381????????440FB7CA"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20486381????????440FB7CA");

	const ::protection::addresses::address_t& econ_item_view_invalidate_description = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48897424??574883EC20488DB9????????488BF1"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48897424??574883EC20488DB9????????488BF1");

	const ::protection::addresses::address_t& set_bodygroup = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:85D20F88????????555657"),
		::protection::addresses::address_type::pattern,
		"client.dll:85D20F88????????555657");

	// CBodyComponent::SetMaterialGroup (binding de script "SetMaterialGroup"):
	// (body_component, CUtlStringToken) -> skeleton->SetMaterialGroup. Usado pela
	// aba chicken pra trocar a cor do pet (material groups "1".."13").
	const ::protection::addresses::address_t& set_material_group = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC20488B49088BDA488B01FF50704885C0740F8BD3488BC8"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC20488B49088BDA488B01FF50704885C0740F8BD3488BC8");

	// C_Chicken::SetActivity(chicken, EChickenActivity, variation): so empurra pro
	// animgraph quando a atividade muda (mesma acao repetida reinicia o clipe).
	// Corpo inteiro: cmp [rcx+X],edx / je / mov [rcx+X],edx / mov edx,r8d / jmp.
	// X = atividade atual (m_bIsPreviewModel + 4): 0x1AE4 ate 1.41.9.6, 0x1B14 em
	// 1.41.9.7 (2026-11-11). Coringa no disp; o chicken.cpp le X em match+2.
	// Unico no client de 2026-11-04 e 2026-11-11.
	const ::protection::addresses::address_t& chicken_set_activity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:3991????000074??8991????0000418BD0E9"),
		::protection::addresses::address_type::pattern,
		"client.dll:3991????000074??8991????0000418BD0E9");

	// C_Chicken::LookAtWorldPos(chicken, const Vector* world): converte pra vetor local da cabeca (head_attach) e seta m_lookatTarget no graph.
	const ::protection::addresses::address_t& chicken_look_at = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC448895808574881ECF00000000F2970E8"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC448895808574881ECF00000000F2970E8");

	// vftable de CEntitySpawner<C_BaseModelEntity> (slot 0 = cria o CEntityKeyValues do spawner).
	const ::protection::addresses::address_t& entity_spawner_vtable = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488D05*????????4C897DE8"),
		::protection::addresses::address_type::pattern,
		"client.dll:488D05*????????4C897DE8");

	// CEntitySpawner<C_BaseModelEntity>::Spawn(spawner, uint32* out_handle). Copias do template so diferem em strings, entao a assinatura e no call site (breakables).
	const ::protection::addresses::address_t& entity_spawner_spawn = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????488B5F1044387B24"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????488B5F1044387B24");

	// CGameEntitySystem::FindFactory(es, classname, CUtlString* alias).
	const ::protection::addresses::address_t& entity_find_factory = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C240848897424184889542410"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C240848897424184889542410");

	// CEntityKeyValues::FindOrCreateMember(kv, const EntityKeyId*).
	const ::protection::addresses::address_t& entity_kv_find_or_create = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC388B024533C0"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC388B024533C0");

	// CEntityKeyValues::SetString(kv, member, const char*).
	const ::protection::addresses::address_t& entity_kv_set_string = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C241048896C2418564883EC2048833900"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C241048896C2418564883EC2048833900");

	// CEntityKeyValues::SetVector(kv, const EntityKeyId*, const float[3]).
	const ::protection::addresses::address_t& entity_kv_set_vector = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC408B02498BD8894424308B4204"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC408B02498BD8894424308B4204");

	// KeyValues3::SetType(member, type, subtype, 0,0,0,0) — valor escalar vai em member+8.
	const ::protection::addresses::address_t& entity_kv3_set_type = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:40534883EC404C8B11"),
		::protection::addresses::address_type::pattern,
		"client.dll:40534883EC404C8B11");

	// CEntityKeyValues dtor (o free de 56 bytes vem depois, via g_pMemAlloc).
	const ::protection::addresses::address_t& entity_kv_destroy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C240848896C24104889742418574883EC20488B7908488BD9"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C240848896C24104889742418574883EC20488B7908488BD9");

	// SetParent(child, parent, attachment_token, const CTransform*) — mesmo parente/token = caminho rapido que aplica pos/quat/escala.
	const ::protection::addresses::address_t& entity_set_parent = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????8B570883FAFF"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????8B570883FAFF");

	// EntSetLocalScale(ent, float) -> CGameSceneNode m_flScale local + dirty.
	const ::protection::addresses::address_t& entity_set_local_scale = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????4032FFEB??"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????4032FFEB??");

	// UTIL_Remove com filhos; recusa entidade networked.
	const ::protection::addresses::address_t& entity_remove_hierarchy = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2410574883EC20488BF9E8????????488BD8"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2410574883EC20488BF9E8????????488BD8");

	// SetAbsOrigin(ent, const Vector*); entidade client-only atualiza o simulation time sozinha.
	const ::protection::addresses::address_t& entity_set_abs_origin = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2408574883EC60488B01488BFA48"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2408574883EC60488B01488BFA48");

	// SetAbsAngles(ent, const QAngle*) em graus (sem checagem de NaN). Copias de template: assinatura no call site da root motion do frango.
	const ::protection::addresses::address_t& entity_set_abs_angles = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????488BCFE8????????488D542430"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????488BCFE8????????488D542430");

	// SetAbsScale(ent, float) -> NodeSetAbsScale (mesmo caminho do SetScale de script).
	const ::protection::addresses::address_t& entity_set_abs_scale = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B8930030000E9????????CCCCCCCC48895C241048896C"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B8930030000E9????????CCCCCCCC48895C241048896C");

	// CCS2ChickenGraphController::SetLifeStage(ctrl, int 0..3) — 0x148 = lista do param m_lifeStage.
	const ::protection::addresses::address_t& chicken_set_life_stage = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4C8B89480100004D85C974??"),
		::protection::addresses::address_type::pattern,
		"client.dll:4C8B89480100004D85C974??");

	// ─── preview 3d / cosmeticos ───────────────────────────────────────────
	// Assinaturas conferidas contra client.dll/panorama.dll de 2026-09-07:
	// cada uma da exatamente 1 hit no modulo.

	// CUIEngine** global. rip-relative do 48 89 0D.
	const ::protection::addresses::address_t& panorama_ui_engine = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488978??48890D*????????"),
		::protection::addresses::address_type::pattern,
		"client.dll:488978??48890D*????????");

	// CMainMenuPanel2D** — raiz Panorama do menu principal.
	const ::protection::addresses::address_t& panorama_main_menu_panel = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:EC28488B05*????????488D15????????488B4808"),
		::protection::addresses::address_type::pattern,
		"client.dll:EC28488B05*????????488D15????????488B4808");

	// CHudPanel2D** — raiz Panorama em partida.
	const ::protection::addresses::address_t& panorama_hud_panel = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488935*????????E8????????4885"),
		::protection::addresses::address_type::pattern,
		"client.dll:488935*????????E8????????4885");

	// CUIEngine::RunScript(engine, panel, src, origin_file, line).
	const ::protection::addresses::address_t& panorama_run_script = ADDRESS_IMPL(
		::protection::addresses::hash("panorama.dll:4C894C24??4C894424??48895424??5553565741544156"),
		::protection::addresses::address_type::pattern,
		"panorama.dll:4C894C24??4C894424??48895424??5553565741544156");

	// Realiza os render targets de uma composition layer — hook de captura.
	const ::protection::addresses::address_t& panorama_create_render_targets = ADDRESS_IMPL(
		::protection::addresses::hash("panorama.dll:4C8BDC55574155498DAB????????4881EC????????4883B9????????00488BF90F85????????49895B18488D5918"),
		::protection::addresses::address_type::pattern,
		"panorama.dll:4C8BDC55574155498DAB????????4881EC????????4883B9????????00488BF90F85????????49895B18488D5918");

	// Cache hit do RT da layer — recaptura sem passar pelo create.
	const ::protection::addresses::address_t& panorama_acquire_layer_rt = ADDRESS_IMPL(
		::protection::addresses::hash("panorama.dll:488BC453574883EC7848FF81A8000000488BF9488970E8488BF2"),
		::protection::addresses::address_type::pattern,
		"panorama.dll:488BC453574883EC7848FF81A8000000488BF9488970E8488BF2");

	// C_CSGO_PreviewPlayer::ctor — captura o preview player pra girar o yaw.
	const ::protection::addresses::address_t& preview_player_ctor = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C2410574883EC20488BF9E8????????C787????00000000803F488D05????????488907"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C2410574883EC20488BF9E8????????C787????00000000803F488D05????????488907");

	// Expoe o CUI_Item3dPanel real (necessario na transicao N->0 stickers).
	const ::protection::addresses::address_t& preview_sticker_in_model_panel = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4885D20F84????????48896C2418574883EC40488BCA48895C2450498BF9"),
		::protection::addresses::address_type::pattern,
		"client.dll:4885D20F84????????48896C2418574883EC40488BCA48895C2450498BF9");

	// Libera os composites do owner — limpa material velho de sticker.
	const ::protection::addresses::address_t& release_composite_materials = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C241048896C2418488974242057415641574883EC20440FB6F2488BF9E8????????4533FF488BF0"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C241048896C2418488974242057415641574883EC20440FB6F2488BF9E8????????4533FF488BF0");

	// CreateTempPreviewItem(CEconItemPreviewDataBlock*, uint64* out_id).
	const ::protection::addresses::address_t& create_preview_item = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24084889742410574883EC2048B8FF7FFF7FFF7FFF7F488BFA483905????????488BF1751A"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24084889742410574883EC2048B8FF7FFF7FFF7FFF7F488BFA483905????????488BF1751A");

	// Base pra resolver ctor/ParseFromArray/dtor do CEconItemPreviewDataBlock.
	const ::protection::addresses::address_t& decode_preview_string = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:405541544155415641574881EC????????488D6C242048899D????????4D8BF8"),
		::protection::addresses::address_type::pattern,
		"client.dll:405541544155415641574881EC????????488D6C242048899D????????4D8BF8");

	// Cria a entidade do chaveiro no mundo.
	const ::protection::addresses::address_t& add_keychain_entity = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:44884424??48895424??48894C24??555356574154415541564157488DAC24"),
		::protection::addresses::address_type::pattern,
		"client.dll:44884424??48895424??48894C24??555356574154415541564157488DAC24");

	// Acha o addon de chaveiro do viewmodel/HUD.
	const ::protection::addresses::address_t& find_hud_keychain_addon = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:498BF9458BF04533C94C8BFA488BD9>E8????????8BC84885FF"),
		::protection::addresses::address_type::pattern,
		"client.dll:498BF9458BF04533C94C8BFA488BD9>E8????????8BC84885FF");

	// Remove o addon de chaveiro antigo antes de recriar.
	const ::protection::addresses::address_t& remove_hud_keychain_addon = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:4883EC284885C90F84????????488B51108B42300FBAE00B7307C1E8"),
		::protection::addresses::address_type::pattern,
		"client.dll:4883EC284885C90F84????????488B51108B42300FBAE00B7307C1E8");

	// ─── ESP sobre o preview 3d ────────────────────────────────────────────
	// Conferidos contra a client.dll de 2026-09-09: 1 hit cada.

	// int GetBoneIdByName( entity, nome ). Le o esqueleto em entity+0x330 logo
	// de cara: chamar antes do modelo estar pronto crasha.
	const ::protection::addresses::address_t& get_bone_id_by_name = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:>E8????????488BCF85C078??448BC0"),
		::protection::addresses::address_type::pattern,
		"client.dll:>E8????????488BCF85C078??448BC0");

	// ( panel, float* out_xy, const char* bone ) — cuidado com a ordem.
	const ::protection::addresses::address_t& get_bone_position_in_panel_space = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??48896C24??48897424??574883EC50F30F100D????????488BF10F28D1488D4C2460"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??48896C24??48897424??574883EC50F30F100D????????488BF10F28D1488D4C2460");

	// Modo nativo de aplicar adesivo: globais que o CMsgApplySticker (sub que monta msg 1086) le. int slot atual.
	const ::protection::addresses::address_t& sticker_tool_slot = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:8B05*????????488B4C244083491004894128"),
		::protection::addresses::address_type::pattern,
		"client.dll:8B05*????????488B4C244083491004894128");

	// int indice do adesivo nos parametros do material (o setup nativo so preenche
	// slot/indice quando o item e uma FERRAMENTA de adesivo; com a arma fica -1).
	const ::protection::addresses::address_t& sticker_tool_index = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:8B05*????????85C00F88????????B9040000003BC10F4FC1"),
		::protection::addresses::address_type::pattern,
		"client.dll:8B05*????????85C00F88????????B9040000003BC10F4FC1");

	// float[2] offset x/y ja projetado na arma (mesma unidade do atributo).
	const ::protection::addresses::address_t& sticker_tool_offset = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:F30F1005*????????81481080000000F30F11403C"),
		::protection::addresses::address_type::pattern,
		"client.dll:F30F1005*????????81481080000000F30F11403C");

	// float rotacao em graus.
	const ::protection::addresses::address_t& sticker_tool_rotation = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:F30F1005*????????488B44244083481020F30F114034"),
		::protection::addresses::address_type::pattern,
		"client.dll:F30F1005*????????488B44244083481020F30F114034");

	// float escala (so vai na msg se > 0).
	const ::protection::addresses::address_t& sticker_tool_scale = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:F30F1005*????????0F2FC1760E"),
		::protection::addresses::address_type::pattern,
		"client.dll:F30F1005*????????0F2FC1760E");

	// bool 'cursor sobre o item' do picking da render (CUI_Item3dPanel mouse down le). Painel escondido nao pica: setado por nos.
	const ::protection::addresses::address_t& item_panel_pick_hit = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:0FB605*????????488D542430488BCF88471DC6471C01"),
		::protection::addresses::address_type::pattern,
		"client.dll:0FB605*????????488D542430488BCF88471DC6471C01");

	// Modo nativo de chaveiro: float[3] offset x/y/z (lidos pela msg de aplicar chaveiro). Vem do PICKING 3D sob o cursor.
	const ::protection::addresses::address_t& keychain_tool_offset = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:F30F1005*????????488B0D????????4881C1A000000081481080000000"),
		::protection::addresses::address_type::pattern,
		"client.dll:F30F1005*????????488B0D????????4881C1A000000081481080000000");

	// Global do input system (vfunc +0x178 = GetCursorPos(self, float* x, float* y, window)) — no site do picking da render.
	const ::protection::addresses::address_t& input_system_cursor_owner = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B0D*????????4C8D8560040000"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B0D*????????4C8D8560040000");

	// Endereco de RETORNO do GetCursorPos chamado pelo picking (CMouseTraceCoordReadback): so nesse retorno o cursor vira pixel do nosso preview.
	const ::protection::addresses::address_t& pick_cursor_return = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:41FF9278010000F3440F2C8558040000+7"),
		::protection::addresses::address_type::pattern,
		"client.dll:41FF9278010000F3440F2C8558040000+7");

	// ( panel, float* out_xy, x, y, z )
	const ::protection::addresses::address_t& get_position_in_panel_space = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488BC4488958??574881EC????????F30F108424"),
		::protection::addresses::address_type::pattern,
		"client.dll:488BC4488958??574881EC????????F30F108424");

	// ─── server lagger ────────────────────────────────────────────────────────
	// NetworkGameClient singleton: MOV RAX, [rip+rel32] ... no engine2.dll.
	const ::protection::addresses::address_t& network_game_client = ADDRESS_IMPL(
		::protection::addresses::hash("engine2.dll:488B05*????????4885C074068890"),
		::protection::addresses::address_type::pattern,
		"engine2.dll:488B05*????????4885C074068890");

	// CNetworkMessages singleton: MOV RCX, [rip+rel32] ... no networksystem.dll.
	const ::protection::addresses::address_t& net_messages = ADDRESS_IMPL(
		::protection::addresses::hash("networksystem.dll:488B0D*????????4C8B43??488B01"),
		::protection::addresses::address_type::pattern,
		"networksystem.dll:488B0D*????????4C8B43??488B01");

	// postfx_depth object snow, gatilho do motor (RE 2026-10-07, ida_work/cs2_20261007/translucent_hook.md).
	// scenesystem CRenderBatchList::Begin (sub_1800A2D30): hook inline, prologo sem rip-relative.
	const ::protection::addresses::address_t& scene_batch_begin = ADDRESS_IMPL(
		::protection::addresses::hash("scenesystem.dll:48895C240848896C241048897424185741544155415641574881EC????????0FB681????????488BD94C8BFA4533F6458BE1"),
		::protection::addresses::address_type::pattern,
		"scenesystem.dll:48895C240848896C241048897424185741544155415641574881EC????????0FB681????????488BD94C8BFA4533F6458BE1");

	// Frost nativo (CS2 11-11): teste de "ceu aberto" da geada — trace 4096 u pra
	// cima, mascara 0x1C100B; true = aberto. sub_C8E870 no client.dll de 11-11,
	// 1 hit (RE 2026-11-13, features/world/frost.hpp). Hookado pro "keep indoors".
	const ::protection::addresses::address_t& frost_sky_test = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:48895C24??574881EC????????488BD9488BFA488D8C24????????E8????????33C0C78424????????00000007"),
		::protection::addresses::address_type::pattern,
		"client.dll:48895C24??574881EC????????488BD9488BFA488D8C24????????E8????????33C0C78424????????00000007");

	// Frost nativo, CS2 1.41.9.8 (2026-11-17): as convars r_csgo_frost_* SAIRAM do
	// client.dll. Geada liga por mundo: o spawn do CMapInfo faz
	//   WorldRendererMgr->SetFrostEnabled( world, m_bFrostEnabled )  (vfunc 0x1C8; 0x1D0 = IsFrostEnabled)
	//   world = sub_3B7C20( *g_world_resolver, identity->+0x38 )
	// Este trecho (client 11-17 0xD29475; 11-11 0xD28895, 1 hit nos dois) da os
	// tres: +0x03 rel32 -> WorldRendererMgr*, +0x22 rel32 -> resolver, +0x27 rel32
	// -> funcao. Lido por features/world/impl/frost.cpp, nao hookado.
	const ::protection::addresses::address_t& frost_world_setter = ADDRESS_IMPL(
		::protection::addresses::hash("client.dll:488B05????????488B56100FB69E????????488B088B5238488BB9C8010000488B0D????????E8????????488B0D????????440FB6C3488BD0FFD7"),
		::protection::addresses::address_type::pattern,
		"client.dll:488B05????????488B56100FB69E????????488B088B5238488BB9C8010000488B0D????????E8????????488B0D????????440FB6C3488BD0FFD7");

	// rendersystemdx11 IRenderContext::QueueRenderThreadCallback (vfunc 142, sub_180021A20). So chamar, NAO hookar.
	const ::protection::addresses::address_t& render_queue_callback = ADDRESS_IMPL(
		::protection::addresses::hash("rendersystemdx11.dll:40534883EC408B81????????488BD92B81????????83E810C744243014801000"),
		::protection::addresses::address_type::pattern,
		"rendersystemdx11.dll:40534883EC408B81????????488BD92B81????????83E810C744243014801000");

	// Auto sv_cheats (misc/impl/other.cpp, so leitura). Servidor local (listen):
	// ctor do CGameEntitySystem do server.dll guarda o ponteiro em um global
	// (`mov cs:g_pEntitySystem, rbx`; RE 2026-10-08 server 0x18138397F, o
	// global vizinho guarda es+0x10 = chunks, mesmo layout do client).
	const ::protection::addresses::address_t& server_entity_system = ADDRESS_IMPL(
		::protection::addresses::hash("server.dll:488D43104533FF48891D*????????4885DB490F44C7"),
		::protection::addresses::address_type::pattern,
		"server.dll:488D43104533FF48891D*????????4885DB490F44C7");

} // namespace patterns
