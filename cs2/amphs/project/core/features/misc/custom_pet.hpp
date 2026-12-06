#pragma once

#include <cstddef>
#include <iterator>
#include <string>
#include <vector>

namespace xdraw { struct draw_list; }

// Aba misc > pets: pet 3D que anda com voce. Tres fontes:
//  - pets fofos: modelos proprios em pecas (tools/petfx), animados por codigo;
//  - monstrinhos: modelos com esqueleto e sequencias (Quaternius CC0), o
//    codigo troca entre o prop "parado" e o "andando" e dispara acoes;
//  - modelo proprio: qualquer .vmdl (pasta csgo/custom_pets ou caminho).
// Tudo embutido na DLL (hook service_read), client-only, so voce ve.
namespace features::misc::custom_pet {

	// ORDEM ACOPLADA com tools/petfx/catalog.py (PETS) e petfx::k_pets. So APPEND.
	inline constexpr const char* k_builtin_names[ ]{
		"blobby", "smiley", "ghost", "slime", "kitty", "bat",
		"fire wisp", "heart", "star", "ufo", "frog",
		"bunny", "penguin", "panda", "duck", "octopus", "bee", "mushroom", "robot" };
	// ORDEM ACOPLADA com tools/petfx/build_monsters.py (MONSTERS) e petfx::k_monsters. So APPEND.
	inline constexpr const char* k_monster_names[ ]{
		"alien", "tall alien", "bee", "chicken", "crab", "cthulhu", "cyclops", "deer", "demon",
		"ghost", "green demon", "mushroom", "panda", "penguin", "pig", "skull", "yellow dragon", "yeti" };
	inline constexpr const char* k_mode_names[ ]{ "follow me", "orbit", "shoulder", "stay here" };
	inline constexpr const char* k_motion_names[ ]{ "auto (own)", "none", "bounce", "hop", "float", "wobble", "spin", "pulse", "sway", "shake" };
	// Monstrinhos animados DESLIGADOS (10-18, "deixe somente os nossos por hora"): o
	// pipeline (tools/petfx/build_monsters.py, INCLUDE_MONSTERS) e o codigo ficam;
	// petfx_rig.hpp diz se eles foram embutidos (PETFX_HAS_MONSTERS).
	// O menu mostra fofos | modelo proprio; source continua 0 fofo, 1 monstro, 2 proprio.
	inline constexpr const char* k_source_names[ ]{ "cute pets", "my 3d model" };
	// material group c0..c9 (tools/petfx PALETTES)
	inline constexpr const char* k_color_names[ ]{ "original", "pink", "blue", "mint", "yellow", "red", "purple", "orange", "black", "white" };

	inline constexpr int k_builtin_count = static_cast< int >( std::size( k_builtin_names ) );
	inline constexpr int k_monster_count = static_cast< int >( std::size( k_monster_names ) );
	inline constexpr int k_mode_count = static_cast< int >( std::size( k_mode_names ) );
	inline constexpr int k_motion_count = static_cast< int >( std::size( k_motion_names ) );
	inline constexpr int k_color_count = static_cast< int >( std::size( k_color_names ) );

	enum class mode : int { follow, orbit, shoulder, stay_here };
	enum class source : int { cute, animated, custom };

	// Pagina "chicken" da aba pets (pet do CS2). Fica VISIVEL: em 10-18 ela saiu por
	// engano (o pedido era tirar o pet 3D "chick" da lista dos fofos). true = esconde
	// a pagina e forca as opcoes do frango desligadas.
	inline constexpr bool k_hide_chicken = false;

	// Thread do jogo (FSN stage 7, depois do original).
	void on_frame_stage_notify( );
	void on_level_shutdown( );
	void place_here( );

	// Present: nome em cima do pet.
	void on_render( xdraw::draw_list& draw_list );

	// Card do menu: miniatura renderizada do pet escolhido (preview e DLL).
	void draw_preview( xdraw::draw_list& draw_list, float x, float y, float w, float h );

	// Modelos .vmdl_c soltos em <csgo>\custom_pets (caminho do engine, sem "_c").
	[[nodiscard]] const std::vector<std::string>& custom_models( );
	void refresh_custom_models( );
	void open_custom_folder( );
	[[nodiscard]] std::string status( );

} // namespace features::misc::custom_pet
