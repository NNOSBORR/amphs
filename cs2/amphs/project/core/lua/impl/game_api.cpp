#include <pch/pch.hpp>

#include "../lua.hpp"
#include "lua_internal.hpp"
#include "policy.hpp"

#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>

// Bindings que dependem do jogo (so entram na DLL; o preview usa
// preview/preview_lua_game.cpp). Tudo aqui pode rodar na thread do present
// (paint) ou na do jogo (create_move/eventos), entao leitura de memoria do
// engine e SEMPRE safe_read/safe_string — ponteiro de player que morreu entre
// a lista e a chamada nao pode derrubar o jogo.

namespace lua::detail {

	namespace {

		// ------------------------------------------------------------------
		// player
		// ------------------------------------------------------------------

		struct player_ud
		{
			std::uintptr_t controller{};
			int index{};
		};

		template<class T>
		T rd( std::uintptr_t addr, T def = {} )
		{
			if ( !addr ) return def;
			return memory::safe_read<T>( addr ).value_or( def );
		}

		std::uintptr_t pawn_of( std::uintptr_t controller )
		{
			const auto off = SCHEMA( "CBasePlayerController", "m_hPawn"_hash );
			if ( off <= 0 ) return 0;
			const auto handle = rd<std::uint32_t>( controller + off );
			if ( !handle || handle == 0xFFFFFFFF ) return 0;
			return systems::g_entities.lookup( handle );
		}

		void push_player( lua_State* L, std::uintptr_t controller, int index )
		{
			auto* p = static_cast< player_ud* >( lua_newuserdatauv( L, sizeof( player_ud ), 0 ) );
			p->controller = controller;
			p->index = index;
			luaL_setmetatable( L, k_entity_mt );
		}

		player_ud& check_player( lua_State* L, int idx = 1 )
		{
			return *static_cast< player_ud* >( luaL_checkudata( L, idx, k_entity_mt ) );
		}

		// controller ainda existe? (player saiu do servidor = entidade some)
		std::uintptr_t live_controller( lua_State* L )
		{
			auto& p = check_player( L );
			if ( !p.controller || !systems::g_entities.exists( p.controller ) ) return 0;
			return p.controller;
		}

		bool pawn_alive( std::uintptr_t controller, std::uintptr_t pawn )
		{
			const auto alive_off = SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash );
			if ( alive_off > 0 && !rd<bool>( controller + alive_off ) ) return false;
			return pawn && rd<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) > 0;
		}

		bool read_origin( std::uintptr_t pawn, math::vector3& out )
		{
			const auto node = rd<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			if ( !node ) return false;
			const auto o = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			if ( !o || !std::isfinite( o->x ) || !std::isfinite( o->y ) || !std::isfinite( o->z ) ) return false;
			out = *o;
			return true;
		}

		int team_of( std::uintptr_t controller, std::uintptr_t pawn )
		{
			if ( pawn ) return rd<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
			return rd<int>( controller + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		}

		int l_player_name( lua_State* L )
		{
			const auto c = live_controller( L );
			if ( !c ) { lua_pushnil( L ); return 1; }
			// m_iszPlayerName e o nick cru (UTF-8); o sanitized vem vazio pra nick nao-ASCII
			char buf[ 128 ]{};
			const auto raw_off = SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash );
			if ( raw_off > 0 && memory::safe_string( reinterpret_cast< const char* >( c + raw_off ), buf, sizeof( buf ) ) && buf[ 0 ] )
			{
				lua_pushstring( L, buf );
				return 1;
			}
			const auto ptr = rd<std::uintptr_t>( c + SCHEMA( "CCSPlayerController", "m_sSanitizedPlayerName"_hash ) );
			if ( ptr && memory::safe_string( reinterpret_cast< const char* >( ptr ), buf, sizeof( buf ) ) )
				lua_pushstring( L, buf );
			else
				lua_pushstring( L, "" );
			return 1;
		}

		int l_player_health( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			lua_pushinteger( L, pawn && pawn_alive( c, pawn ) ? rd<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) : 0 );
			return 1;
		}

		int l_player_armor( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			lua_pushinteger( L, pawn ? rd<int>( pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) ) : 0 );
			return 1;
		}

		int l_player_team( lua_State* L )
		{
			const auto c = live_controller( L );
			lua_pushinteger( L, c ? team_of( c, pawn_of( c ) ) : 0 );
			return 1;
		}

		int l_player_money( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto services = c ? rd<std::uintptr_t>( c + SCHEMA( "CCSPlayerController", "m_pInGameMoneyServices"_hash ) ) : 0;
			lua_pushinteger( L, services ? rd<int>( services + SCHEMA( "CCSPlayerController_InGameMoneyServices", "m_iAccount"_hash ) ) : 0 );
			return 1;
		}

		int l_player_ping( lua_State* L )
		{
			const auto c = live_controller( L );
			lua_pushinteger( L, c ? rd<int>( c + SCHEMA( "CCSPlayerController", "m_iPing"_hash ) ) : 0 );
			return 1;
		}

		int l_player_alive( lua_State* L )
		{
			const auto c = live_controller( L );
			lua_pushboolean( L, c && pawn_alive( c, pawn_of( c ) ) );
			return 1;
		}

		int l_player_is_local( lua_State* L )
		{
			const auto c = live_controller( L );
			lua_pushboolean( L, c && c == systems::g_local.get( ).controller );
			return 1;
		}

		int l_player_is_enemy( lua_State* L )
		{
			const auto c = live_controller( L );
			if ( !c ) { lua_pushboolean( L, false ); return 1; }
			const auto local = systems::g_local.get( );
			if ( c == local.controller ) { lua_pushboolean( L, false ); return 1; }
			lua_pushboolean( L, local.is_this_other_team( team_of( c, pawn_of( c ) ) ) );
			return 1;
		}

		int l_player_scoped( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			lua_pushboolean( L, pawn && rd<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) ) );
			return 1;
		}

		int l_player_weapon( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			const auto services = pawn ? rd<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ) : 0;
			const auto handle = services ? rd<std::uint32_t>( services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) ) : 0;
			const auto weapon = handle && handle != 0xFFFFFFFF ? systems::g_entities.lookup( handle ) : 0;
			const auto vdata = weapon ? rd<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ) : 0;
			const auto name_ptr = vdata ? rd<std::uintptr_t>( vdata + SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) ) : 0;
			char buf[ 64 ]{};
			if ( name_ptr && memory::safe_string( reinterpret_cast< const char* >( name_ptr ), buf, sizeof( buf ) ) )
			{
				std::string_view n{ buf };
				if ( n.starts_with( "weapon_" ) ) n.remove_prefix( 7 );
				lua_pushlstring( L, n.data( ), n.size( ) );
			}
			else
			{
				lua_pushnil( L );
			}
			return 1;
		}

		int l_player_origin( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			math::vector3 o{};
			if ( !pawn || !read_origin( pawn, o ) ) { lua_pushnil( L ); return 1; }
			push_vector( L, o.x, o.y, o.z );
			return 1;
		}

		int l_player_eye( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			math::vector3 o{};
			if ( !pawn || !read_origin( pawn, o ) ) { lua_pushnil( L ); return 1; }
			const auto off = memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
			const auto dz = off && std::isfinite( off->z ) ? off->z : 64.0f;
			push_vector( L, o.x + ( off ? off->x : 0.0f ), o.y + ( off ? off->y : 0.0f ), o.z + dz );
			return 1;
		}

		int l_player_velocity( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			const auto v = pawn ? memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) ) : std::nullopt;
			if ( !v ) { lua_pushnil( L ); return 1; }
			push_vector( L, v->x, v->y, v->z );
			return 1;
		}

		int l_player_bbox( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto pawn = c ? pawn_of( c ) : 0;
			if ( !pawn || !pawn_alive( c, pawn ) ) { lua_pushnil( L ); return 1; }
			const auto b = systems::g_bounds.get( pawn );
			if ( !b.valid ) { lua_pushnil( L ); return 1; }
			lua_pushnumber( L, b.min.x );
			lua_pushnumber( L, b.min.y );
			lua_pushnumber( L, b.max.x );
			lua_pushnumber( L, b.max.y );
			return 4;
		}

		int l_player_index( lua_State* L )
		{
			lua_pushinteger( L, check_player( L ).index );
			return 1;
		}

		int l_player_steamid( lua_State* L )
		{
			const auto c = live_controller( L );
			const auto off = SCHEMA( "CBasePlayerController", "m_steamID"_hash );
			const auto id = c && off > 0 ? rd<std::uint64_t>( c + off ) : 0;
			// string: 64 bits nao cabem inteiros num double do Lua sem perda... cabem num
			// lua_Integer, mas string evita surpresa em json/concat
			lua_pushstring( L, std::to_string( id ).c_str( ) );
			return 1;
		}

		int l_player_eq( lua_State* L )
		{
			auto* a = static_cast< player_ud* >( luaL_testudata( L, 1, k_entity_mt ) );
			auto* b = static_cast< player_ud* >( luaL_testudata( L, 2, k_entity_mt ) );
			lua_pushboolean( L, a && b && a->controller == b->controller );
			return 1;
		}

		int l_player_tostring( lua_State* L )
		{
			lua_pushfstring( L, "player(%d)", check_player( L ).index );
			return 1;
		}

		// ------------------------------------------------------------------
		// entity
		// ------------------------------------------------------------------

		int l_entity_local( lua_State* L )
		{
			const auto local = systems::g_local.get( );
			if ( !local.controller ) { lua_pushnil( L ); return 1; }
			int index = 0;
			for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::player ) )
				if ( e.ptr == local.controller ) { index = e.index; break; }
			push_player( L, local.controller, index );
			return 1;
		}

		int l_entity_players( lua_State* L )
		{
			const bool enemies_only = lua_toboolean( L, 1 );
			const bool include_dead = lua_toboolean( L, 2 );
			const auto local = systems::g_local.get( );
			const auto list = systems::g_entities.get_by_type( systems::entities::type::player );
			lua_createtable( L, static_cast< int >( std::min<std::size_t>( list.size( ), 64 ) ), 0 );
			lua_Integer n = 1;
			for ( const auto& e : list )
			{
				if ( n > 64 ) break;
				if ( !e.ptr ) continue;
				const auto pawn = pawn_of( e.ptr );
				if ( !include_dead && !pawn_alive( e.ptr, pawn ) ) continue;
				if ( enemies_only && ( e.ptr == local.controller || !local.is_this_other_team( team_of( e.ptr, pawn ) ) ) ) continue;
				push_player( L, e.ptr, e.index );
				lua_rawseti( L, -2, n++ );
			}
			return 1;
		}

		// ------------------------------------------------------------------
		// render.world_to_screen
		// ------------------------------------------------------------------

		int l_world_to_screen( lua_State* L )
		{
			float v[ 3 ]{};
			if ( lua_istable( L, 1 ) )
			{
				if ( !read_vector( L, 1, v ) ) return luaL_argerror( L, 1, "vector expected" );
			}
			else
			{
				v[ 0 ] = static_cast< float >( luaL_checknumber( L, 1 ) );
				v[ 1 ] = static_cast< float >( luaL_checknumber( L, 2 ) );
				v[ 2 ] = static_cast< float >( luaL_checknumber( L, 3 ) );
			}
			const auto p = systems::g_view.project( { v[ 0 ], v[ 1 ], v[ 2 ] } );
			if ( !systems::g_view.projection_valid( p ) ) { lua_pushnil( L ); return 1; }
			lua_pushnumber( L, p.x );
			lua_pushnumber( L, p.y );
			return 2;
		}

		// ------------------------------------------------------------------
		// cmd
		// ------------------------------------------------------------------

		systems::input::usercmd* check_cmd( lua_State* L )
		{
			return static_cast< systems::input::usercmd* >( check_handle( L, 1, k_cmd_mt ) );
		}

		int l_cmd_buttons( lua_State* L )
		{
			lua_pushinteger( L, static_cast< lua_Integer >( check_cmd( L )->buttons.value ) );
			return 1;
		}

		int l_cmd_has_button( lua_State* L )
		{
			const auto* cmd = check_cmd( L );
			const auto mask = static_cast< std::uint64_t >( luaL_checkinteger( L, 2 ) );
			lua_pushboolean( L, ( cmd->buttons.value & mask ) != 0 );
			return 1;
		}

		int l_cmd_get_move( lua_State* L )
		{
			auto* cmd = check_cmd( L );
			const auto* base = cmd->csgo_user_cmd.has_base( ) ? cmd->csgo_user_cmd.mutable_base( ) : nullptr;
			lua_pushnumber( L, base ? base->forwardmove( ) : 0.0f );
			lua_pushnumber( L, base ? base->leftmove( ) : 0.0f );
			return 2;
		}

		int l_cmd_set_move( lua_State* L )
		{
			auto* cmd = check_cmd( L );
			auto* base = cmd->csgo_user_cmd.has_base( ) ? cmd->csgo_user_cmd.mutable_base( ) : nullptr;
			if ( !base ) return 0;
			const auto fwd = std::clamp( static_cast< float >( luaL_checknumber( L, 2 ) ), -1.0f, 1.0f );
			const auto side = std::clamp( static_cast< float >( luaL_optnumber( L, 3, base->leftmove( ) ) ), -1.0f, 1.0f );
			base->set_forwardmove( fwd );
			base->set_leftmove( side );
			return 0;
		}

		int l_cmd_viewangles( lua_State* L )
		{
			auto* cmd = check_cmd( L );
			auto* base = cmd->csgo_user_cmd.has_base( ) ? cmd->csgo_user_cmd.mutable_base( ) : nullptr;
			const auto* va = base && base->has_viewangles( ) ? base->viewangles( ) : nullptr;
			if ( !va ) { lua_pushnil( L ); return 1; }
			push_vector( L, va->x( ), va->y( ), va->z( ) );
			return 1;
		}

		int l_cmd_index( lua_State* L )
		{
			const std::string_view key = luaL_checkstring( L, 2 );
			if ( key == "command_number" )
			{
				lua_pushinteger( L, static_cast< lua_Integer >( check_cmd( L )->command_number ) );
				return 1;
			}
			// metodos
			luaL_getmetatable( L, k_cmd_mt );
			lua_getfield( L, -1, "__methods" );
			lua_getfield( L, -1, key.data( ) );
			return 1;
		}

		// ------------------------------------------------------------------
		// event
		// ------------------------------------------------------------------

		std::uintptr_t check_event( lua_State* L )
		{
			return reinterpret_cast< std::uintptr_t >( check_handle( L, 1, k_event_mt ) );
		}

		int l_event_int( lua_State* L )
		{
			const auto ev = check_event( L );
			const char* key = luaL_checkstring( L, 2 );
			const auto def = static_cast< int >( luaL_optinteger( L, 3, 0 ) );
			const auto fn = PATTERN( patterns::game_event_get_int );
			lua_pushinteger( L, fn ? memory::call<int>( fn, ev, key, def ) : def );
			return 1;
		}

		int l_event_float( lua_State* L )
		{
			const auto ev = check_event( L );
			const char* key = luaL_checkstring( L, 2 );
			const auto def = static_cast< float >( luaL_optnumber( L, 3, 0.0 ) );
			const auto fn = PATTERN( patterns::game_event_get_float );
			lua_pushnumber( L, fn ? memory::call<float>( fn, ev, key, def ) : def );
			return 1;
		}

		int l_event_bool( lua_State* L )
		{
			const auto ev = check_event( L );
			const char* key = luaL_checkstring( L, 2 );
			const auto fn = PATTERN( patterns::game_event_get_int );
			lua_pushboolean( L, fn && memory::call<int>( fn, ev, key, 0 ) != 0 );
			return 1;
		}

		int l_event_player( lua_State* L )
		{
			const auto ev = check_event( L );
			const char* key = luaL_checkstring( L, 2 );
			const auto fn = PATTERN( patterns::game_event_get_controller );
			if ( !fn ) { lua_pushnil( L ); return 1; }
			const auto hash = cstypes::make_event_hash( key );
			const auto controller = memory::call<std::uintptr_t>( fn, ev, &hash );
			if ( !controller || !systems::g_entities.exists( controller ) ) { lua_pushnil( L ); return 1; }
			int index = 0;
			for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::player ) )
				if ( e.ptr == controller ) { index = e.index; break; }
			push_player( L, controller, index );
			return 1;
		}

		// ------------------------------------------------------------------
		// engine / globals
		// ------------------------------------------------------------------

		int l_engine_exec( lua_State* L )
		{
			std::size_t len{};
			const char* cmd = luaL_checklstring( L, 1, &len );
			// comandos que tiram o usuario do jogo/do cheat ou gravam no disco ficam
			// fora; regras (e testes) em policy.cpp / tests/lua_security
			std::string why{};
			if ( !policy::check_console_command( { cmd, len }, why ) )
				return luaL_error( L, "engine.exec: %s", why.c_str( ) );
			const auto fn = PATTERN( patterns::engine_client_cmd );
			if ( !fn || !addresses::globals::source2engine_to_client ) return 0;
			std::string buf{ cmd, len };
			memory::call<void>( fn, addresses::globals::source2engine_to_client, 0, buf.c_str( ), 0x7ffef001 );
			return 0;
		}

		int l_engine_in_game( lua_State* L )
		{
			lua_pushboolean( L, systems::g_local.get( ).controller != 0 );
			return 1;
		}

		int l_engine_map( lua_State* L )
		{
			lua_pushstring( L, rendering::widgets::s_map_name.c_str( ) );
			return 1;
		}

		std::uintptr_t global_vars( )
		{
			return addresses::globals::global_vars ? rd<std::uintptr_t>( addresses::globals::global_vars ) : 0;
		}

		int l_globals_curtime( lua_State* L )
		{
			const auto g = global_vars( );
			lua_pushnumber( L, g ? rd<float>( g + 0x30 ) : 0.0f );
			return 1;
		}

		int l_globals_tickcount( lua_State* L )
		{
			const auto g = global_vars( );
			lua_pushinteger( L, g ? rd<int>( g + 0x44 ) : 0 );
			return 1;
		}

		int l_globals_realtime( lua_State* L )
		{
			lua_pushnumber( L, static_cast< double >( GetTickCount64( ) ) / 1000.0 );
			return 1;
		}

		int l_globals_frametime( lua_State* L )
		{
			lua_pushnumber( L, xdraw::delta_time( ) );
			return 1;
		}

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
		// player
		luaL_newmetatable( L, k_entity_mt );
		static const luaL_Reg player_m[]{
			{ "get_name", l_player_name }, { "get_health", l_player_health }, { "get_armor", l_player_armor },
			{ "get_team", l_player_team }, { "get_money", l_player_money }, { "get_ping", l_player_ping },
			{ "is_alive", l_player_alive }, { "is_local", l_player_is_local }, { "is_enemy", l_player_is_enemy },
			{ "is_scoped", l_player_scoped }, { "get_weapon", l_player_weapon }, { "get_origin", l_player_origin },
			{ "get_eye_pos", l_player_eye }, { "get_velocity", l_player_velocity }, { "get_bbox", l_player_bbox },
			{ "get_index", l_player_index }, { "get_steamid", l_player_steamid }, { nullptr, nullptr } };
		luaL_newlib( L, player_m );
		lua_setfield( L, -2, "__index" );
		lua_pushcfunction( L, l_player_eq );
		lua_setfield( L, -2, "__eq" );
		lua_pushcfunction( L, l_player_tostring );
		lua_setfield( L, -2, "__tostring" );
		lua_pop( L, 1 );

		// cmd (__index proprio por causa do campo command_number)
		luaL_newmetatable( L, k_cmd_mt );
		static const luaL_Reg cmd_m[]{
			{ "get_buttons", l_cmd_buttons }, { "has_button", l_cmd_has_button }, { "get_move", l_cmd_get_move },
			{ "set_move", l_cmd_set_move }, { "get_viewangles", l_cmd_viewangles }, { nullptr, nullptr } };
		luaL_newlib( L, cmd_m );
		lua_setfield( L, -2, "__methods" );
		lua_pushcfunction( L, l_cmd_index );
		lua_setfield( L, -2, "__index" );
		lua_pop( L, 1 );

		// event
		luaL_newmetatable( L, k_event_mt );
		static const luaL_Reg event_m[]{
			{ "get_int", l_event_int }, { "get_float", l_event_float }, { "get_bool", l_event_bool },
			{ "get_player", l_event_player }, { nullptr, nullptr } };
		luaL_newlib( L, event_m );
		lua_setfield( L, -2, "__index" );
		lua_pop( L, 1 );

		static const luaL_Reg entity_f[]{ { "get_local", l_entity_local }, { "get_players", l_entity_players }, { nullptr, nullptr } };
		set_table( L, "entity", entity_f );

		static const luaL_Reg engine_f[]{
			{ "exec", l_engine_exec }, { "is_in_game", l_engine_in_game }, { "get_map_name", l_engine_map }, { nullptr, nullptr } };
		set_table( L, "engine", engine_f );

		static const luaL_Reg globals_f[]{
			{ "curtime", l_globals_curtime }, { "tickcount", l_globals_tickcount },
			{ "realtime", l_globals_realtime }, { "frametime", l_globals_frametime }, { nullptr, nullptr } };
		set_table( L, "globals", globals_f );

		static const luaL_Reg render_f[]{ { "world_to_screen", l_world_to_screen }, { nullptr, nullptr } };
		set_table( L, "render", render_f );

		// botoes (cstypes::command_buttons)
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
