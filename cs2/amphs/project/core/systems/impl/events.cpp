#include <pch/pch.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

#include <core/lua/lua.hpp>
#include "../systems.hpp"

namespace systems {

	bool events::initialize( )
	{
		// 2026-10-18: nenhum listener e mais fatal. Evento ausente so loga warning
		// e desativa a feature que depende dele; o cheat sobe normal.
		if ( !register_listener( xs( "bullet_impact" ), [ ]( void* event ) {
			features::misc::g_impacts.on_bullet_impact( reinterpret_cast< std::uintptr_t >( event ) );
			lua::on_game_event( "bullet_impact", reinterpret_cast< std::uintptr_t >( event ) );
		} ) ) logging::console::print( xs( "[events] bullet_impact listener unavailable\n" ) );

		if ( !register_listener( xs( "player_footstep" ), [](void* event) {
			features::esp::player::g_sound.on_footstep(reinterpret_cast<std::uintptr_t>(event));
			lua::on_game_event( "player_footstep", reinterpret_cast< std::uintptr_t >( event ) );
		} ) ) logging::console::print(xs("[sound esp] player_footstep listener unavailable\n"));

		// 2026-10-18: evento ausente nao e mais fatal (igual player_footstep / vote_cast /
		// item_purchase). So loga e segue — a feature que depende do evento desliga sozinha.
		if ( !register_listener( xs( "player_hurt" ), [ ]( void* event ) {
			features::misc::g_impacts.on_player_hurt( reinterpret_cast< std::uintptr_t >( event ) );
			features::misc::g_team_damage.on_player_hurt( reinterpret_cast< std::uintptr_t >( event ) );
			lua::on_game_event( "player_hurt", reinterpret_cast< std::uintptr_t >( event ) );
		} ) ) logging::console::print( xs( "[events] player_hurt listener unavailable\n" ) );

		if ( !register_listener( xs( "round_start" ), [ ]( void* event ) {
			features::esp::player::g_sound.clear();
			features::esp::player::g_footprints.clear();
			// dissolve on death: os ragdolls somem no round novo
			features::esp::player::g_chams.ds( ).clear( );
			features::changer::random_loadout::on_round_start();
            features::misc::g_other.on_round_start( );
			features::misc::g_chat.on_round_start( );
			features::misc::g_team_damage.on_round_start( );
			features::misc::g_buy_log.on_round_start( );
			lua::on_game_event( "round_start", reinterpret_cast< std::uintptr_t >( event ) );
		} ) ) logging::console::print( xs( "[events] round_start listener unavailable\n" ) );

		// PluginSense-style kill say: dispara ao confirmarem uma morte cujo attacker somos nos.
		if ( !register_listener( xs( "player_death" ), [ ]( void* event ) {
			features::esp::player::g_sound.on_death(reinterpret_cast<std::uintptr_t>(event));
			features::esp::player::g_footprints.on_death(reinterpret_cast<std::uintptr_t>(event));
			features::esp::player::g_chams.ds( ).on_death( reinterpret_cast< std::uintptr_t >( event ) );
			features::misc::g_chat.on_player_death( reinterpret_cast< std::uintptr_t >( event ) );
			features::misc::g_team_damage.on_player_death( reinterpret_cast< std::uintptr_t >( event ) );
			lua::on_game_event( "player_death", reinterpret_cast< std::uintptr_t >( event ) );
		} ) ) logging::console::print( xs( "[events] player_death listener unavailable\n" ) );

		// reveal votes. Sem early-return: se a build do CS2 nao expuser vote_cast,
		// o feature morre sozinho e o resto do cheat continua subindo.
		register_listener( xs( "vote_cast" ), [ ]( void* event ) {
			features::misc::g_votes.on_vote_cast( reinterpret_cast< std::uintptr_t >( event ) );
			lua::on_game_event( "vote_cast", reinterpret_cast< std::uintptr_t >( event ) );
		} );

		register_listener( xs( "item_purchase" ), [ ]( void* event ) {
			features::misc::g_buy_log.on_item_purchase( reinterpret_cast< std::uintptr_t >( event ) );
			lua::on_game_event( "item_purchase", reinterpret_cast< std::uintptr_t >( event ) );
		} );

		// CCSPlayerInventory vfunc 18 (client+0x11775f0 no build 10-14) dispara isto a
		// cada mudanca no inventario (item criado/removido pelo changer, GC mandando
		// XP/drop/recarga). O jogo regenera o composite das armas junto, e nas
		// carimbadas com faux id a pintura volta default: guns/knives/gloves remontam.
		register_listener( xs( "inventory_updated" ), [ ]( void* ) {
			features::changer::note_loadout_change( );
		} );

		// team damage zera quando a partida recomeca (fim do warmup, rematch).
		// Sem early-return: se o evento sumir, o reset do warmup/level shutdown cobre.
		register_listener( xs( "begin_new_match" ), [ ]( void* event ) {
			features::misc::g_team_damage.reset( );
			lua::on_game_event( "begin_new_match", reinterpret_cast< std::uintptr_t >( event ) );
		} );

		// eventos que so os scripts Lua consomem. Sem early-return: evento que a
		// build do CS2 nao expuser so nao dispara o callback.
#define AMPHS_LUA_EVENT( name ) 		register_listener( xs( name ), [ ]( void* event ) { lua::on_game_event( name, reinterpret_cast< std::uintptr_t >( event ) ); } )
		AMPHS_LUA_EVENT( "player_spawn" );
		AMPHS_LUA_EVENT( "round_end" );
		AMPHS_LUA_EVENT( "round_freeze_end" );
		AMPHS_LUA_EVENT( "weapon_fire" );
		AMPHS_LUA_EVENT( "bomb_planted" );
		AMPHS_LUA_EVENT( "bomb_defused" );
		AMPHS_LUA_EVENT( "bomb_exploded" );
#undef AMPHS_LUA_EVENT

		return true;
	}

	void events::shutdown( )
	{
		features::esp::player::g_sound.clear();
		features::esp::player::g_footprints.clear();
        features::changer::random_loadout::cancel();
		// RemoveListener (slot 5) procura na lista global e ignora listener ausente:
		// chama pra todos, inclusive os que o AddListener recusou, antes de liberar.
		for ( auto& entry : m_listeners )
		{
			memory::call_vfunc<void>( addresses::globals::game_event_manager, 5, &entry->listener );
			entry->registered = false;
		}

		m_listeners.clear( );
	}

	bool events::register_listener( const char* event_name, handler_fn handler )
	{
		if ( !event_name || !handler )
		{
			return false;
		}

		auto current_entry = std::make_unique<entry>( );
		current_entry->handler = handler;
		current_entry->name = event_name;
		current_entry->registered = false;

		current_entry->vtable_data[ 0 ] = nullptr;
		current_entry->vtable_data[ 1 ] = reinterpret_cast< void* >( &fire_event );
		current_entry->vtable_data[ 2 ] = reinterpret_cast< void* >( &get_debug_id );

		current_entry->listener.vtable = current_entry->vtable_data;
		current_entry->listener.debug_id = static_cast< int >( m_listeners.size( ) + 1 );

		// AddListener (client+0x9c9d30 no build 10-14) devolve int: o id do evento
		// (descriptor+0xC) no sucesso, -1 na falha. Ler como bool pegava so o byte
		// baixo: evento com id 0x?00 voltava "falso", o entry era liberado com o jogo
		// ainda segurando o ponteiro, e o proximo FireEvent chamava memoria reciclada
		// (crash ao entrar na partida, 2026-10-18). O entry fica vivo de qualquer jeito:
		// nunca liberar um listener que o jogo possa ter guardado.
		const auto event_id = memory::call_vfunc<int>( addresses::globals::game_event_manager, 3, &current_entry->listener, event_name, false );
		current_entry->registered = event_id != -1;
		const auto registered = current_entry->registered;
		m_listeners.push_back( std::move( current_entry ) );

		return registered;
	}

	void events::unregister_listener( const char* event_name )
	{
		if ( !event_name )
		{
			return;
		}

		for ( auto it = m_listeners.begin( ); it != m_listeners.end( ); ++it )
		{
			if ( std::strcmp( ( *it )->name, event_name ) == 0 )
			{
				memory::call_vfunc<void>( addresses::globals::game_event_manager, 5, &( *it )->listener );
				( *it )->registered = false;
				m_listeners.erase( it );
				return;
			}
		}
	}

	void* __fastcall events::fire_event( void* self, void* event )
	{
		const auto current_listener = reinterpret_cast< listener* >( self );

		for ( const auto& entry : m_listeners )
		{
			if ( entry->listener.debug_id == current_listener->debug_id && entry->handler )
			{
				entry->handler( event );
				break;
			}
		}

		return nullptr;
	}

	int __fastcall events::get_debug_id( void* self )
	{
		const auto current_listener = reinterpret_cast< listener* >( self );
		return current_listener->debug_id;
	}

} // namespace systems
