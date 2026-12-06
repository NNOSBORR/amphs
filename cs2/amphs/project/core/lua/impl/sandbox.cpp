// Sandbox dos scripts: so libs sem acesso a disco/processo/bytecode.
// Sem pch/xdraw de proposito: compila sozinho no harness tests/lua_security.

#include "lua_internal.hpp"

namespace lua::detail {

	namespace {

		// load(chunk [, chunkname [, mode [, env]]]) — so texto, nunca bytecode
		int l_safe_load( lua_State* L )
		{
			std::size_t len{};
			const char* code = nullptr;
			if ( lua_type( L, 1 ) == LUA_TSTRING )
				code = lua_tolstring( L, 1, &len );
			else
				return luaL_error( L, "load: only string chunks are allowed" );

			const char* chunkname = luaL_optstring( L, 2, "=(load)" );
			const auto has_env = !lua_isnone( L, 4 );
			const auto status = luaL_loadbufferx( L, code, len, chunkname, "t" );
			if ( status != LUA_OK )
			{
				lua_pushnil( L );
				lua_insert( L, -2 );
				return 2;
			}
			if ( has_env )
			{
				lua_pushvalue( L, 4 );
				if ( !lua_setupvalue( L, -2, 1 ) ) lua_pop( L, 1 );
			}
			return 1;
		}

	} // namespace

	void open_sandbox( lua_State* L )
	{
		static const luaL_Reg libs[]{
			{ LUA_GNAME, luaopen_base },
			{ LUA_TABLIBNAME, luaopen_table },
			{ LUA_STRLIBNAME, luaopen_string },
			{ LUA_MATHLIBNAME, luaopen_math },
			{ LUA_UTF8LIBNAME, luaopen_utf8 },
			{ LUA_COLIBNAME, luaopen_coroutine },
			{ LUA_OSLIBNAME, luaopen_os },
		};
		for ( const auto& l : libs )
		{
			luaL_requiref( L, l.name, l.func, 1 );
			lua_pop( L, 1 );
		}

		// base: fora tudo que le disco ou aceita bytecode
		for ( const auto* name : { "dofile", "loadfile", "loadstring" } )
		{
			lua_pushnil( L );
			lua_setglobal( L, name );
		}
		lua_pushcfunction( L, l_safe_load );
		lua_setglobal( L, "load" );

		// os: so relogio/data
		lua_getglobal( L, "os" );
		for ( const auto* name : { "execute", "exit", "getenv", "remove", "rename", "tmpname", "setlocale" } )
		{
			lua_pushnil( L );
			lua_setfield( L, -2, name );
		}
		lua_pop( L, 1 );

		// string.dump gera bytecode
		lua_getglobal( L, "string" );
		lua_pushnil( L );
		lua_setfield( L, -2, "dump" );
		lua_pop( L, 1 );

		// package/require/io/debug nunca sao abertos
	}

} // namespace lua::detail
