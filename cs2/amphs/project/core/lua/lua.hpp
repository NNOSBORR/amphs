#pragma once

// Motor de scripts Lua do amphs (Lua 5.4 compilado como C++, ver external/lua).
//
// Threads: paint roda na thread do present, create_move/eventos na do jogo e o
// menu mexe na lista pela do present. Tudo que toca num lua_State passa pelo
// mutex recursivo interno — os scripts sao pequenos, a contencao e irrelevante.
//
// Sandbox: sem io/package/debug/loadfile/dofile, os so com time/clock/date,
// load() so aceita texto, cada chamada tem prazo (hook de instrucoes) e cada
// script tem teto de memoria. Erro em callback descarrega o script.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lua {

	struct script_info
	{
		std::string name{};        // nome do arquivo sem ".lua"
		std::int64_t modified{};   // unix time do arquivo
		bool loaded{};
		bool autoload{};
		std::string error{};       // ultimo erro (load ou callback)
	};

	enum class log_level : int { info, warn, error, script };

	struct console_line
	{
		std::string text{};
		log_level level{};
		double time{};             // segundos desde o init
	};

	void initialize( );
	void shutdown( );

	// pasta %APPDATA%\amphs.club\lua (criada no initialize)
	[[nodiscard]] std::wstring directory( );
	void open_directory( );

	// lista local (varre a pasta; barato, cacheado por 1 s)
	[[nodiscard]] std::vector<script_info> list( bool force_rescan = false );

	bool load( const std::string& name );
	void unload( const std::string& name );
	bool reload( const std::string& name );
	[[nodiscard]] bool is_loaded( const std::string& name );
	void set_autoload( const std::string& name, bool on );

	// arquivos
	[[nodiscard]] bool exists( const std::string& name );
	[[nodiscard]] std::string read_source( const std::string& name );
	bool write_source( const std::string& name, std::string_view code );
	bool remove( const std::string& name );
	// nome livre derivado de `base` ("x", "x (2)", ...)
	[[nodiscard]] std::string unique_name( const std::string& base );
	[[nodiscard]] std::string sanitize_name( std::string_view name );

	// compila sem rodar; devolve "" ou a mensagem de erro (linha incluida)
	[[nodiscard]] std::string check_syntax( std::string_view code, const std::string& chunk_name );

	// console
	void log( log_level level, std::string text );
	[[nodiscard]] std::vector<console_line> console( std::size_t max_lines = 300 );
	void console_clear( );
	[[nodiscard]] std::uint64_t console_revision( );

	// hooks (chamados pelo cheat)
	void on_paint( );                                   // dentro do frame do xdraw
	void on_create_move( void* usercmd );               // systems::input::usercmd*
	void on_frame_stage( int stage );
	void on_game_event( const char* name, std::uintptr_t event );
	void on_level_init( const char* map );
	void on_level_shutdown( );

	// callback "override_view": o script pode trocar fov/origem/angulos da camera.
	// Chamado pelo hook de camera do cheat (so DLL) na thread do jogo.
	struct view_override
	{
		float fov{};
		float origin[ 3 ]{};
		float angles[ 3 ]{};
		bool fov_changed{};
		bool origin_changed{};
		bool angles_changed{};
	};
	void on_override_view( view_override& view );

	// callback "menu_paint": desenha por cima do menu (camada top), so com o menu aberto
	void on_menu_paint( );

	// UI criada pelos scripts (aba Lua > my scripts, painel da direita)
	[[nodiscard]] bool has_script_ui( );
	void draw_script_ui( float width );

	// quantos scripts carregados (watermark/status)
	[[nodiscard]] int loaded_count( );

	// referencia da API mostrada no editor (aba "api")
	[[nodiscard]] const char* api_reference( );

} // namespace lua
