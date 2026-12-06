#pragma once

#include "combat/combat.hpp"
#include "esp/esp.hpp"
#include "misc/misc.hpp"
#include "misc/chicken.hpp"
#include "misc/custom_pet.hpp"
#include "misc/grenade_helper.hpp"
#include "misc/grenade_aim.hpp"
#include "misc/local_accessories.hpp"
#include "movement/movement.hpp"
#include "world/world.hpp"
#include "world/sky_objects.hpp"
#include "changer/changer.hpp"
#include "changer/cosmetics.hpp"
#include "changer/paintkit_colors.hpp"
#include "changer/skin_effects.hpp"
#include "changer/skin_glow.hpp"
#include "preview/preview.hpp"

#include <core/settings.hpp>

namespace features {

	/// 2026-10-12 — camada combat/humanize/* (session_state + perception_gate +
	/// aim_physics) esconde o card HUMANIZE inteiro do aim legit (mouse override
	/// incluso) por enquanto. Codigo e settings continuam inteiros; enquanto
	/// oculto, humanize::begin_cmd forca os 3 toggles off. Setar false devolve a UI.
	inline constexpr bool k_hide_humanize = true;

	/// 2026-10-15 — pixel surf e texture bug fora do menu para o update publico.
	/// Codigo e settings continuam inteiros; enquanto oculto, o create_move zera
	/// os dois (valor, armado e o bind V do texture bug) antes de qualquer feature
	/// de movimento ler, entao config velha ou tecla nao religam. Setar false
	/// devolve os checkboxes e a linha "Pixel Surf" dos eventos.
	/// 2026-10-15 tarde: de volta (false) no build local pra teste; o loader
	/// publicado (v0.2) saiu com true.
	inline constexpr bool k_hide_pixel_surf = false;

	/// 2026-10-17: texture bug fora do menu a pedido (parede lisa soldada nao
	/// segura: so pega de 1 tick, ver memoria amphs-texture-bug). O create_move
	/// zera valor/armado/bind V todo tick, entao config velha nao religa.
	/// Codigo (texture_seam.cpp) fica no repo; false devolve o checkbox.
	inline constexpr bool k_hide_texture_bug = true;   // 2026-10-31 22:1x: wall strafe nao segura (log: 2.900 ticks colado, 0 deslize) - fora de novo

	/// 2026-10-31: texture bug = wall strafe proprio (texture_bug_strafe.hpp,
	/// impl/texture_bug.cpp, depois do pixel surf no create_move). true tira o
	/// modo texture de dentro do pixel_surf.cpp (seam v33 / hunt / air stuck
	/// ficam inertes); false volta o caminho antigo.
	inline constexpr bool k_texture_bug_wall_strafe = true;

	/// Movement features com padrao subtick nao-humano (yaw_delta sem mouse
	/// delta correspondente, stops instantaneos, hang em pixel). Historicamente
	/// gateado pelo safe_mode, mas a observacao em jogo (10-12) foi que o
	/// VACLive carimba por evento de kill (aim/HS%), nao pela movimentacao em
	/// si. Movement liberado: cada feature responde pelo proprio toggle.
	/// Bhop continua com miss_chance proprio (slider do user, sem gate).
	[[nodiscard]] inline bool movement_safe_blocked( )
	{
		return false;
	}

	namespace combat {

		inline shared g_shared{};
		inline misc g_misc{};
		inline legit g_legit{};

	} // namespace esp

	namespace esp {

		namespace player {

			inline glow g_glow{};
			inline chams g_chams{};
			inline overlay g_overlay{};
			inline sound g_sound{};
			inline footprints g_footprints{};

		} // namespace player

		namespace item {

			inline glow g_glow{};
			inline chams g_chams{};
			inline overlay g_overlay{};

		} // namespace item

		namespace projectile {

			inline overlay g_overlay{};
			inline tracers g_tracers{};

		} // namespace projectile

		namespace other {

			inline overlay g_overlay{};

		} // namespace other

	} // namespace esp

	namespace misc {

		inline projectile_trajectory g_projectile_trajectory{};
		inline dlight g_dlight{};
		inline impacts g_impacts{};
		inline removals g_removals{};
		inline camera g_camera{};
		inline hud g_hud{};
		inline other g_other{};
		inline chat g_chat{};
		inline votes g_votes{};
		inline team_damage g_team_damage{};
		inline scoreboard_weapons g_scoreboard_weapons{};
		inline buy_log g_buy_log{};
		inline server_lagger g_server_lagger{};
		inline chicken g_chicken{};
		inline local_accessories g_local_accessories{};
		inline grenade_helper g_grenade_helper{};
		inline grenade_aim g_grenade_aim{};

	} // namespace misc

	namespace movement {

		inline bhop g_bhop{};
		inline airstrafe g_airstrafe{};
		inline test_strafer g_test_strafer{};
		inline texture_seam g_texture_seam{};
		inline head_surf g_head_surf{};
		inline pixel_surf g_pixel_surf{};
		inline texture_bug g_texture_bug{};
		inline jumpbug g_jumpbug{};
		inline fastladder g_fastladder{};
		inline fireman g_fireman{};
		inline edgejump g_edgejump{};
		inline edgestop g_edgestop{};
		inline edgebug g_edgebug{};
		inline slowwalk g_slowwalk{};
		inline quickstop g_quickstop{};
		inline slidewalk g_slidewalk{};
		inline blockbot g_blockbot{};

	} // namespace movement

	namespace world {

		inline weather g_weather{};
		inline scene g_scene{};
		inline smoke g_smoke{};
		inline postfx g_postfx{};
		inline kill_wave g_kill_wave{};
		inline screen_fx g_screen_fx{};
		inline sky_dome g_sky_dome{};
		inline sky_objects g_sky_objects{};

	} // namespace world

	namespace changer {

		inline econ_item_system g_econ_item_system{};
		inline agents g_agents{};
		inline player_models g_player_models{};
		inline gloves g_gloves{};
		inline guns g_guns{};
		inline knives g_knives{};
		inline weapon_models g_weapon_models{};
		inline skin_effects g_skin_effects{};
		inline skin_glow g_skin_glow{};

	} // namespace changer

} // namespace features
