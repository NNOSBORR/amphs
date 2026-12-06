// Preview: versao falsa das bindings de jogo do Lua (core/lua/impl/game_api.cpp).
// Tres players de mentira andando pela tela pra dar pra testar script de ESP
// sem abrir o CS2; cmd/eventos nunca disparam aqui.

#include <pch/pch.hpp>

#include <core/lua/lua.hpp>
#include <core/lua/impl/lua_internal.hpp>

#include <cmath>

namespace lua::detail {

	namespace {

		struct fake_player
		{
			const char* name;
			int team;
			int health;
			int armor;
			const char* weapon;
			float phase;
		};

		constexpr fake_player k_players[]{
			{ "amphs", 3, 100, 100, "ak47", 0.0f },          // local
			{ "s1mple", 2, 74, 100, "awp", 0.7f },
			{ "zywoo", 2, 31, 0, "deagle", 2.1f },
			{ "teammate", 3, 100, 100, "m4a1", 4.0f },
		};

		struct player_ud { int index; };

		double now( )
		{
			return static_cast< double >( GetTickCount64( ) ) / 1000.0;
		}

		const fake_player& check( lua_State* L )
		{
			auto* p = static_cast< player_ud* >( luaL_checkudata( L, 1, k_entity_mt ) );
			return k_players[ std::clamp( p->index, 0, 3 ) ];
		}

		int index_of( lua_State* L )
		{
			return static_cast< player_ud* >( luaL_checkudata( L, 1, k_entity_mt ) )->index;
		}

		// caixa na tela: anda de um lado pro outro
		void box( int idx, float& x1, float& y1, float& x2, float& y2 )
		{
			const auto [ w, h ] = xdraw::viewport_size( );
			const auto t = static_cast< float >( now( ) ) * 0.6f + k_players[ idx ].phase;
			const auto cx = static_cast< float >( w ) * ( 0.25f + 0.18f * static_cast< float >( idx ) ) + std::sin( t ) * 60.0f;
			const auto cy = static_cast< float >( h ) * 0.62f;
			const auto bh = 150.0f - 25.0f * static_cast< float >( idx );
			const auto bw = bh * 0.45f;
			x1 = cx - bw * 0.5f;
			x2 = cx + bw * 0.5f;
			y1 = cy - bh;
			y2 = cy;
		}

		void push_player( lua_State* L, int idx )
		{
			auto* p = static_cast< player_ud* >( lua_newuserdatauv( L, sizeof( player_ud ), 0 ) );
			p->index = idx;
			luaL_setmetatable( L, k_entity_mt );
		}

		int l_name( lua_State* L ) { lua_pushstring( L, check( L ).name ); return 1; }
		int l_health( lua_State* L ) { lua_pushinteger( L, check( L ).health ); return 1; }
		int l_armor( lua_State* L ) { lua_pushinteger( L, check( L ).armor ); return 1; }
		int l_team( lua_State* L ) { lua_pushinteger( L, check( L ).team ); return 1; }
		int l_money( lua_State* L ) { lua_pushinteger( L, 4750 ); return 1; }
		int l_ping( lua_State* L ) { lua_pushinteger( L, 12 + index_of( L ) * 9 ); return 1; }
		int l_alive( lua_State* L ) { lua_pushboolean( L, check( L ).health > 0 ); return 1; }
		int l_is_local( lua_State* L ) { lua_pushboolean( L, index_of( L ) == 0 ); return 1; }
		int l_is_enemy( lua_State* L ) { lua_pushboolean( L, check( L ).team != k_players[ 0 ].team ); return 1; }
		int l_scoped( lua_State* L ) { lua_pushboolean( L, index_of( L ) == 1 ); return 1; }
		int l_weapon( lua_State* L ) { lua_pushstring( L, check( L ).weapon ); return 1; }
		int l_index( lua_State* L ) { lua_pushinteger( L, index_of( L ) + 1 ); return 1; }
		int l_steamid( lua_State* L ) { lua_pushstring( L, "76561198000000000" ); return 1; }

		int l_origin( lua_State* L )
		{
			const auto i = static_cast< float >( index_of( L ) );
			push_vector( L, 100.0f * i, 50.0f * i, 0.0f );
			return 1;
		}

		int l_eye( lua_State* L )
		{
			const auto i = static_cast< float >( index_of( L ) );
			push_vector( L, 100.0f * i, 50.0f * i, 64.0f );
			return 1;
		}

		int l_velocity( lua_State* L )
		{
			push_vector( L, 250.0f * std::cos( static_cast< float >( now( ) ) ), 0.0f, 0.0f );
			return 1;
		}

		int l_bbox( lua_State* L )
		{
			const auto idx = index_of( L );
			if ( idx == 0 ) { lua_pushnil( L ); return 1; }
			float x1, y1, x2, y2;
			box( idx, x1, y1, x2, y2 );
			lua_pushnumber( L, x1 );
			lua_pushnumber( L, y1 );
			lua_pushnumber( L, x2 );
			lua_pushnumber( L, y2 );
			return 4;
		}

		int l_eq( lua_State* L )
		{
			auto* a = static_cast< player_ud* >( luaL_testudata( L, 1, k_entity_mt ) );
			auto* b = static_cast< player_ud* >( luaL_testudata( L, 2, k_entity_mt ) );
			lua_pushboolean( L, a && b && a->index == b->index );
			return 1;
		}

		int l_get_local( lua_State* L ) { push_player( L, 0 ); return 1; }

		int l_get_players( lua_State* L )
		{
			const bool enemies_only = lua_toboolean( L, 1 );
			lua_newtable( L );
			lua_Integer n = 1;
			for ( int i = 0; i < 4; ++i )
			{
				if ( enemies_only && ( i == 0 || k_players[ i ].team == k_players[ 0 ].team ) ) continue;
				push_player( L, i );
				lua_rawseti( L, -2, n++ );
			}
			return 1;
		}

		int l_world_to_screen( lua_State* L )
		{
			// sem camera no preview: projecao ortografica boba em volta do centro
			float v[ 3 ]{};
			if ( lua_istable( L, 1 ) ) read_vector( L, 1, v );
			else { v[ 0 ] = static_cast< float >( luaL_checknumber( L, 1 ) ); v[ 1 ] = static_cast< float >( luaL_checknumber( L, 2 ) ); v[ 2 ] = static_cast< float >( luaL_checknumber( L, 3 ) ); }
			const auto [ w, h ] = xdraw::viewport_size( );
			lua_pushnumber( L, static_cast< float >( w ) * 0.5f + v[ 0 ] * 0.5f );
			lua_pushnumber( L, static_cast< float >( h ) * 0.5f - v[ 2 ] * 0.5f + v[ 1 ] * 0.2f );
			return 2;
		}

		int l_exec( lua_State* L )
		{
			log_script( L, std::string{ "engine.exec (preview, ignored): " } + luaL_checkstring( L, 1 ) );
			return 0;
		}

		int l_in_game( lua_State* L ) { lua_pushboolean( L, true ); return 1; }
		int l_map( lua_State* L ) { lua_pushstring( L, "de_mirage" ); return 1; }
		int l_curtime( lua_State* L ) { lua_pushnumber( L, now( ) ); return 1; }
		int l_tickcount( lua_State* L ) { lua_pushinteger( L, static_cast< lua_Integer >( now( ) * 64.0 ) ); return 1; }
		int l_realtime( lua_State* L ) { lua_pushnumber( L, now( ) ); return 1; }
		int l_frametime( lua_State* L ) { lua_pushnumber( L, xdraw::delta_time( ) ); return 1; }

		void set_table( lua_State* L, const char* name, const luaL_Reg* funcs )
		{
			if ( lua_getglobal( L, name ) != LUA_TTABLE )
			{
				lua_pop( L, 1 );
				lua_newtable( L );
			}
			luaL_setfuncs( L, funcs, 0 );
			lua_setglobal( L, name );
		}

	} // namespace

	void open_game_api( lua_State* L )
	{
		luaL_newmetatable( L, k_entity_mt );
		static const luaL_Reg player_m[]{
			{ "get_name", l_name }, { "get_health", l_health }, { "get_armor", l_armor }, { "get_team", l_team },
			{ "get_money", l_money }, { "get_ping", l_ping }, { "is_alive", l_alive }, { "is_local", l_is_local },
			{ "is_enemy", l_is_enemy }, { "is_scoped", l_scoped }, { "get_weapon", l_weapon }, { "get_origin", l_origin },
			{ "get_eye_pos", l_eye }, { "get_velocity", l_velocity }, { "get_bbox", l_bbox }, { "get_index", l_index },
			{ "get_steamid", l_steamid }, { nullptr, nullptr } };
		luaL_newlib( L, player_m );
		lua_setfield( L, -2, "__index" );
		lua_pushcfunction( L, l_eq );
		lua_setfield( L, -2, "__eq" );
		lua_pop( L, 1 );

		luaL_newmetatable( L, k_cmd_mt );
		lua_pop( L, 1 );
		luaL_newmetatable( L, k_event_mt );
		lua_pop( L, 1 );

		static const luaL_Reg entity_f[]{ { "get_local", l_get_local }, { "get_players", l_get_players }, { nullptr, nullptr } };
		set_table( L, "entity", entity_f );
		static const luaL_Reg engine_f[]{ { "exec", l_exec }, { "is_in_game", l_in_game }, { "get_map_name", l_map }, { nullptr, nullptr } };
		set_table( L, "engine", engine_f );
		static const luaL_Reg globals_f[]{
			{ "curtime", l_curtime }, { "tickcount", l_tickcount }, { "realtime", l_realtime }, { "frametime", l_frametime }, { nullptr, nullptr } };
		set_table( L, "globals", globals_f );
		static const luaL_Reg render_f[]{ { "world_to_screen", l_world_to_screen }, { nullptr, nullptr } };
		set_table( L, "render", render_f );

		static constexpr std::pair<const char*, std::uint64_t> buttons[]{
			{ "IN_ATTACK", 1ull << 0 }, { "IN_JUMP", 1ull << 1 }, { "IN_DUCK", 1ull << 2 }, { "IN_FORWARD", 1ull << 3 },
			{ "IN_BACK", 1ull << 4 }, { "IN_USE", 1ull << 5 }, { "IN_MOVELEFT", 1ull << 9 }, { "IN_MOVERIGHT", 1ull << 10 },
			{ "IN_ATTACK2", 1ull << 11 }, { "IN_RELOAD", 1ull << 13 }, { "IN_SPEED", 1ull << 16 } };
		for ( const auto& [ name, value ] : buttons )
		{
			lua_pushinteger( L, static_cast< lua_Integer >( value ) );
			lua_setglobal( L, name );
		}
	}

} // namespace lua::detail
