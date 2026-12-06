#pragma once

// Interno do motor Lua: compartilhado entre os modulos do impl/.
//
//   engine.cpp      ciclo de vida, callbacks, ui.*, input/client/json, console (preview + DLL)
//   sandbox.cpp     libs seguras e load() so texto (sem xdraw: compila no harness de testes)
//   policy.cpp      regras de seguranca puras (engine.exec, cvars, nomes de arquivo, rate limit)
//   api_render.cpp  render.* 2D, fontes, imagens, client.notify (preview + DLL)
//   game_api.cpp    entity/cmd/event/engine/globals/trace/cvar (so DLL; preview usa
//                   preview/preview_lua_game.cpp)
//
// O Lua e compilado como C (lua_error = longjmp). Nunca como C++: throw C++
// nao funciona na DLL manual-mapped e derruba o jogo (ver CMakeLists).
// Toda execucao de script passa pelo seh_pcall de engine.cpp.

extern "C" {
#include <external/lua/lua.h>
#include <external/lua/lualib.h>
#include <external/lua/lauxlib.h>
}

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace xdraw { struct color; }

namespace lua::detail {

	// userdata generico com prazo de validade (cmd do create_move, evento de
	// jogo): o ponteiro so vale durante o callback e e zerado logo depois.
	struct handle
	{
		void* ptr{};
		int kind{};
	};

	enum handle_kind : int { k_cmd = 1, k_event = 2 };

	// metatables registradas por open_game_api
	inline constexpr const char* k_cmd_mt = "amphs.cmd";
	inline constexpr const char* k_event_mt = "amphs.event";
	inline constexpr const char* k_entity_mt = "amphs.entity";

	// ------------------------------------------------------------------
	// game_api.cpp (DLL) / preview_lua_game.cpp (preview)
	// ------------------------------------------------------------------

	// entity, engine, globals, trace, cvar e as metatables de cmd/event/entity.
	void open_game_api( lua_State* L );

	// ------------------------------------------------------------------
	// sandbox.cpp
	// ------------------------------------------------------------------

	// base/table/string/math/utf8/coroutine/os(time,clock,date); load() so texto;
	// sem io/package/debug/dofile/loadfile/string.dump. print e registrado por engine.cpp.
	void open_sandbox( lua_State* L );

	// ------------------------------------------------------------------
	// api_render.cpp
	// ------------------------------------------------------------------

	void open_render_api( lua_State* L );   // render.* e client.notify
	void render_begin_frame( );              // topo do on_paint: libera texturas do __gc (frame anterior ja desenhado)
	void render_begin_script( lua_State* L ); // antes do "paint" de cada script
	void render_end_script( );               // depois: fecha clip esquecido, zera contadores
	void render_draw_overlay( );             // notificacoes etc., uma vez por frame (thread do present)

	// ------------------------------------------------------------------
	// engine.cpp
	// ------------------------------------------------------------------

	// Empilha um handle do tipo `kind` apontando para `ptr` com a metatable `mt`.
	void push_handle( lua_State* L, void* ptr, int kind, const char* mt );
	// Zera o handle no indice `idx` (depois do callback).
	void expire_handle( lua_State* L, int idx );
	// Valida e devolve o ponteiro (erro Lua se expirou).
	void* check_handle( lua_State* L, int idx, const char* mt );

	// helpers de tipos do prelude (vector/color sao tabelas com metatable)
	void push_vector( lua_State* L, float x, float y, float z );
	bool read_vector( lua_State* L, int idx, float out[ 3 ] );
	// aceita color(), {r,g,b,a}, {r=,g=,b=,a=} ou "#rrggbb[aa]"
	xdraw::color check_color( lua_State* L, int idx );
	void push_color( lua_State* L, const xdraw::color& c );

	// mescla funcs na tabela global `table` (cria se nao existir)
	void set_funcs( lua_State* L, const char* table, const luaL_Reg* funcs );

	// nome do script dono do estado (para mensagens)
	const char* script_name( lua_State* L );
	// true enquanto o top-level do script roda (ui.* so pode ser criado ai)
	bool script_loading( lua_State* L );
	// true dentro do callback "paint" ou "menu_paint" (render.* so funciona ai)
	bool paint_active( );
	// true dentro de "menu_paint": render.* desenha na camada top (por cima do menu)
	bool paint_on_top( );

	// log a partir das bindings
	void log_script( lua_State* L, const std::string& text );

	// %APPDATA%\amphs.club\lua (sem barra no fim). Subpastas de dados dos
	// scripts ficam AQUI dentro — nunca montar caminho com texto do script sem
	// passar por policy::check_asset_name.
	const std::wstring& lua_dir( );
	bool read_binary( const std::wstring& path, std::string& out, std::size_t max_bytes );
	bool write_binary( const std::wstring& path, std::string_view data );   // .tmp + rename

	// argumentos numericos
	inline float num( lua_State* L, int idx ) { return static_cast< float >( luaL_checknumber( L, idx ) ); }
	inline float opt_num( lua_State* L, int idx, float def ) { return static_cast< float >( luaL_optnumber( L, idx, def ) ); }

} // namespace lua::detail
