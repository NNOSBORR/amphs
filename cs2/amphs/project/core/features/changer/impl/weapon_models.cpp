#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/features/changer/weapon_model.hpp>
#include <protection/game_addresses.hpp>

namespace features::changer {

	namespace detail {

		static std::string weapon_model_name( std::uintptr_t entity )
		{
			const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return {};
			const auto name = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash )
				+ SCHEMA( "CModelState", "m_ModelName"_hash ) ).value_or( 0 );
			char buffer[ 512 ]{};
			return name && memory::safe_string( reinterpret_cast< const char* >( name ), buffer, sizeof( buffer ) ) ? std::string{ buffer } : std::string{};
		}

		// Mesma receita do player_models.cpp: sem precache o .vmdl solto vira o
		// "ERROR" gigante (SetModel so acha o que ja esta no cache de resources).
		static bool precache_weapon_model( const std::string& rel )
		{
			const auto init_path_buffer = PATTERN( patterns::init_particle_path_buffer );
			const auto precache_resource = PATTERN( patterns::resource_system_precache );

			if ( !init_path_buffer || !precache_resource || !addresses::globals::resource_system )
			{
				return false;
			}

			struct buffer_string
			{
				std::uint32_t m_unknown1{};
				std::uint32_t m_unknown2{ 0xc00000c8 };

				union
				{
					std::uintptr_t m_str_ptr;
					std::uint8_t data[ 0xc8 ];
				};

				std::uintptr_t m_unknown3{};
				std::uintptr_t m_unknown4{};
			} buffer;

			memory::call<void>( init_path_buffer, &buffer, rel.c_str( ) );
			buffer.m_unknown4 = 'ldmv';
			memory::call<void>( precache_resource, addresses::globals::resource_system, &buffer, "" );
			return true;
		}

		// Todos os .vmat faltando = FATAL ERROR "render with error material"
		// garantido. Nem tenta, e manda pra quarentena.
		static bool weapon_model_broken( const std::string& rel )
		{
			auto missing{ 0 };
			auto total{ 0 };
			if ( player_model::validate( rel, missing, total ) && total > 0 && missing == total )
			{
				player_model::add_to_blacklist( rel );
				return true;
			}
			return false;
		}

		// Todos os C_CS2HudModelWeapon debaixo dos bracos. No swap pode haver mais
		// de um (o que sai e o que entra) — pegar "o primeiro" jogava o modelo
		// da arma ativa no HUD da arma anterior.
		static std::vector<std::uintptr_t> hud_model_weapons( std::uintptr_t pawn )
		{
			std::vector<std::uintptr_t> out{};
			const auto arms_handle = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 );
			const auto arms = arms_handle ? systems::g_entities.lookup( arms_handle ) : 0;
			if ( !arms ) return out;

			const auto node = memory::safe_read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node ) return out;

			auto child = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) ).value_or( 0 );
			for ( auto guard = 0; child > 0x10000 && guard < 64; ++guard )
			{
				const auto owner = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
				if ( owner > 0x10000 )
				{
					const auto name = systems::g_entities.get_schema_name( owner );
					if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash ) out.push_back( owner );
				}
				child = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) ).value_or( 0 );
			}
			return out;
		}

		// Arma do MUNDO que este modelo de HUD esta mostrando. Offset sem nome de
		// schema — o mesmo do invalidate_hud_keychain (cosmetics.cpp), revalidado
		// no update de 2026-09-22. Andam juntos: se um mudar, muda o outro.
		static std::uintptr_t hud_linked_weapon( std::uintptr_t hud )
		{
			constexpr std::ptrdiff_t k_world_weapon_handle{ 0x520 };
			const auto handle = memory::safe_read<std::uint32_t>( hud + k_world_weapon_handle ).value_or( 0xffffffffu );
			return ( handle && handle != 0xffffffffu ) ? systems::g_entities.lookup( handle ) : 0;
		}

		static std::int16_t weapon_def( std::uintptr_t weapon )
		{
			const auto iv = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			return static_cast< std::int16_t >( memory::safe_read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 ) );
		}

	} // namespace detail

	std::string weapon_models::desired_for( std::int16_t def_index )
	{
		const auto* def = g_econ_item_system.find_def( def_index );
		if ( !def ) return {};

		using category = econ_item_system::item_category;
		if ( def->category != category::gun && def->category != category::knife ) return {};

		// Um custom por TIPO (faca inclusive). A animacao vem do animgraph da
		// arma viva, nao do modelo: modelo de kukri na faca default fica com a
		// animacao da default. A UI equipa o tipo certo via knife changer.
		// Facas default (42 CT / 59 T) nao aparecem no browser (nao tem skin), e
		// config antiga (antes do custom por tipo) gravava nelas — ignora.
		if ( def->category == category::knife && ( def_index == 42 || def_index == 59 ) ) return {};

		auto path = settings::g_changer.weapon_models.get( def_index );

		if ( path.empty( ) || !path.ends_with( ".vmdl" ) || player_model::is_blacklisted( path ) ) return {};

		// Modelo feito pra OUTRA arma nunca aplica: a animacao e da arma viva, e
		// butterfly na AWP (config do antigo "Show all") parecia vazamento.
		// Sem identidade legivel no arquivo, deixa passar.
		const auto id = weapon_model::identity( path );
		// config salvo de antes do filtro do scan: AG1 crasha no drop, nunca aplica
		if ( id.legacy_ag1 ) return {};
		if ( ( !id.base_model.empty( ) || !id.skeleton.empty( ) ) && !weapon_model::fits( id, weapon_model::key_for( def->model_player ) ) ) return {};
		return path;
	}

	bool weapon_models::owns( std::uintptr_t weapon ) const
	{
		if ( !weapon ) return false;
		for ( const auto& [handle, st] : this->m_states )
		{
			if ( st.weapon == weapon && !st.applied.empty( ) )
			{
				return detail::weapon_model_name( weapon ) == st.applied;
			}
		}
		return false;
	}

	void weapon_models::on_level_shutdown( )
	{
		this->m_states.clear( );
		this->m_hud_retry.clear( );
	}

	void weapon_models::on_frame_stage_notify( )
	{
		const auto now = GetTickCount64( );

		// CS2 vivo 5 s depois do apply = o modelo e confiavel, sai da quarentena
		if ( this->m_pending_confirm && now - this->m_apply_tick > 5000 )
		{
			this->m_pending_confirm = false;
			player_model::confirm_apply_ok( );
		}

		if ( systems::g_local.is_in_cinematic( ) ) return;
		const auto local = systems::g_local.get( );
		if ( !local.is_alive || !local.pawn )
		{
			this->on_level_shutdown( );
			return;
		}

		const auto set_model = PATTERN( patterns::set_player_model );
		const auto services = memory::safe_read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ).value_or( 0 );
		if ( !set_model || !services ) return;

		const auto weapons_base = services + SCHEMA( "CPlayer_WeaponServices", "m_hMyWeapons"_hash );
		const auto weapons_size = memory::safe_read<int>( weapons_base ).value_or( -1 );
		const auto weapons_data = memory::safe_read<std::uintptr_t>( weapons_base + 0x8 ).value_or( 0 );
		if ( weapons_size < 0 || weapons_size > 64 || ( weapons_size && !weapons_data ) ) return;

		std::unordered_set<std::uint32_t> seen{};

		for ( auto i = 0; i < weapons_size; ++i )
		{
			const auto handle = memory::safe_read<std::uint32_t>( weapons_data + i * sizeof( std::uint32_t ) ).value_or( 0 );
			if ( !handle || handle == 0xffffffffu ) continue;
			const auto weapon = systems::g_entities.lookup( handle );
			if ( !weapon ) continue;

			// Mesma guarda do guns: sem o subclass/vdata resolvido a arma ainda
			// esta nascendo e o SetModel seria sobrescrito (ou pior).
			if ( !memory::safe_read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ).value_or( 0 ) ) continue;

			seen.insert( handle );

			auto it = this->m_states.find( handle );
			if ( it != this->m_states.end( ) && it->second.weapon != weapon )
			{
				this->m_states.erase( it );
				it = this->m_states.end( );
			}

			const auto desired = desired_for( detail::weapon_def( weapon ) );
			const auto current = detail::weapon_model_name( weapon );
			if ( current.empty( ) ) continue;

			const auto restoring = desired.empty( );
			if ( restoring && it == this->m_states.end( ) ) continue;

			// Desligou: so devolve se o modelo ainda for o NOSSO. Se o jogo/knife
			// changer ja trocou, o original guardado pode estar velho.
			if ( restoring && current != it->second.applied )
			{
				this->m_states.erase( it );
				continue;
			}

			// copia: o restore apaga o state que guarda o original
			const std::string target = restoring ? it->second.original : desired;
			if ( target.empty( ) || current == target )
			{
				if ( restoring ) this->m_states.erase( it );
				continue;
			}

			if ( it != this->m_states.end( ) && it->second.applied == target && now < it->second.retry_tick ) continue;

			if ( !restoring )
			{
				if ( detail::weapon_model_broken( target ) ) continue;
				// persistido ANTES do apply: se o CS2 morrer agora, a proxima
				// injecao manda o modelo pra quarentena
				player_model::mark_applying( target );
				this->m_apply_tick = now;
				this->m_pending_confirm = true;
			}

			if ( !detail::precache_weapon_model( target ) ) continue;

			auto& st = this->m_states[ handle ];
			if ( st.weapon != weapon || st.original.empty( ) )
			{
				st.weapon = weapon;
				// original = o que estava antes do NOSSO primeiro SetModel; trocar
				// de custom pra custom nao sobrescreve
				st.original = current;
			}

			memory::call<void>( set_model, weapon, target.c_str( ) );
			const auto post = detail::weapon_model_name( weapon );

			// Sucesso libera reaplicar logo (o jogo pode reverter no respawn da
			// vdata); falha espera 1 s pra nao martelar o resource system.
			st.applied = restoring ? std::string{} : target;
			if ( !restoring ) this->m_our_paths.insert( target );
			st.retry_tick = now + ( post == target ? 100 : 1000 );

			if ( now - this->m_last_log > 1000 )
			{
				this->m_last_log = now;
				logging::console::print( xs( "[weapon-model] {} def={} handle={:#x} target={} ok={}\n" ),
					restoring ? "restore" : "apply", detail::weapon_def( weapon ), handle, target, post == target );
			}

			if ( restoring ) this->m_states.erase( handle );
		}

		std::erase_if( this->m_states, [ & ]( const auto& kv ) { return !seen.contains( kv.first ); } );

		this->apply_hud( local.pawn, now );
	}

	// Primeira pessoa: C_CS2HudModelWeapon e entidade SEPARADA da arma e e
	// reciclada entre armas. Cada HUD recebe o modelo da arma a que ele ESTA
	// LIGADO (handle em +0x520), nunca "o da arma ativa": no swap o HUD ainda
	// aponta pra arma que esta saindo, e aplicar o modelo da ativa nele fazia a
	// AWP custom aparecer com a faca na mao (e a faca em pose de outra arma).
	void weapon_models::apply_hud( std::uintptr_t pawn, std::uint64_t now )
	{
		const auto set_model = PATTERN( patterns::set_player_model );
		if ( !set_model ) return;

		for ( const auto hud : detail::hud_model_weapons( pawn ) )
		{
			const auto weapon = detail::hud_linked_weapon( hud );
			if ( !weapon ) continue;

			const auto current = detail::weapon_model_name( hud );
			if ( current.empty( ) ) continue;

			// custom da arma ligada = o state dela, e so se o modelo do mundo
			// ainda for o nosso (knife changer pode ter acabado de trocar)
			std::string custom{};
			for ( const auto& [handle, st] : this->m_states )
			{
				if ( st.weapon == weapon && !st.applied.empty( ) && detail::weapon_model_name( weapon ) == st.applied )
				{
					custom = st.applied;
					break;
				}
			}

			std::string target{};
			if ( !custom.empty( ) ) target = custom;
			// modelo nosso num HUD cuja arma nao tem custom: devolve pro modelo
			// da propria arma ligada
			else if ( this->m_our_paths.contains( current ) ) target = detail::weapon_model_name( weapon );

			if ( target.empty( ) || current == target || ( this->m_our_paths.contains( target ) && custom.empty( ) ) ) continue;

			auto& retry = this->m_hud_retry[ hud ];
			if ( now < retry ) continue;
			if ( !detail::precache_weapon_model( target ) ) continue;

			memory::call<void>( set_model, hud, target.c_str( ) );
			const auto post = detail::weapon_model_name( hud );
			retry = now + ( post == target ? 50 : 1000 );

			logging::console::print( xs( "[weapon-model] hud {} def={} target={} ok={}\n" ), custom.empty( ) ? "restore" : "apply",
				detail::weapon_def( weapon ), target, post == target );
		}

		// HUDs que sumiram
		if ( this->m_hud_retry.size( ) > 16 ) this->m_hud_retry.clear( );
	}

} // namespace features::changer
