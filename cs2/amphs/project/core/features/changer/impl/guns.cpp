#include <pch/pch.hpp>
#include <cstring>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/skin_paint.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
namespace features::changer {

	// Mesmo faux id das luvas: id que nao resolve nenhum item SOC real, forcando
	// o caminho de fallback. m_iItemID (64 bits) e um campo SEPARADO de
	// m_iItemIDHigh/Low no schema — escrever so high/low deixa o jogo resolver o
	// item SOC real pelo 64-bit quando o GC restaura o inventario, e os fallbacks
	// sao ignorados (skin some mesmo reaplicando).
	constexpr std::uint64_t k_faux_item_id{ 0xf000000000000010ull };

	// C4 (def 49): items_game da prefab "c4" = weapon_supports_stickers +
	// weapon_supports_keychains. Passa pelo mesmo pipeline de arma (stamp +
	// atributos + composite) so pra sticker/chaveiro: sem paint kit, sem mesh
	// group (o modelo nao tem grupos) e sem mexer no viewmodel.
	constexpr std::uint16_t k_c4_def{ 49 };

	[[nodiscard]] static bool uses_gun_pipeline( const econ_item_system::item_def* def, std::uint16_t index )
	{
		return def && ( def->category == econ_item_system::item_category::gun || index == k_c4_def );
	}

	namespace {
		struct composite_offsets
		{
			std::ptrdiff_t live{};
			std::ptrdiff_t building{};
			bool resolved{};
			bool valid{};
		};
		composite_offsets g_composite_offsets{};
		std::chrono::steady_clock::time_point g_last_attr_wait_log{};

		// Arma ativa ha pelo menos isso antes de conferir o material: nunca no
		// edge do swap (UAF do worker do composite, ver vixy-swap-apply-uaf).
		constexpr auto k_active_settle = std::chrono::milliseconds( 750 );
		constexpr int k_attribute_max_waits{ 5 };

		// Vigia do composite (ver o bloco no update_player).
		constexpr auto k_swap_guard = std::chrono::milliseconds( 250 );      // fora do edge do swap (UAF)
		constexpr auto k_rebuild_spacing = std::chrono::seconds( 1 );        // nunca 2 rebuilds < 1 s (cinza)
		constexpr auto k_empty_confirm = std::chrono::milliseconds( 150 );   // vazio estavel na arma ativa
		constexpr auto k_holstered_confirm = std::chrono::milliseconds( 1200 ); // rebuild da guardada teve tempo de montar
		// Job de composite normal termina em <500 ms. building>0 continuo por mais
		// que isto = job que o manager nunca vai entregar (cancelado/perdido): o
		// regen do jogo pula calado enquanto building>0 e o HUD nunca copia —
		// arma cinza pra sempre. O clear do rebuild cancela e zera o contador.
		// neverwin: espera 12 s antes de declarar o job perdido. Com 3 s o
		// vigia matava job que so estava lento (e o clear dele deixava cinza).
		constexpr auto k_build_stuck = std::chrono::seconds( 12 );
		// neverwin desiste depois de 8 builds pro mesmo item: rebuild sem fim
		// so empilha jobs e piora.
		constexpr int k_max_builds{ 8 };
		constexpr auto k_slow_retry = std::chrono::seconds( 5 );
		std::chrono::steady_clock::time_point g_last_noqueue_log{};
		constexpr int k_fast_failures{ 5 };
		constexpr int k_holstered_max_failures{ 5 };
	}

	bool composite_counts( std::uintptr_t weapon, int& live, int& building )
	{
		auto& offsets = g_composite_offsets;
		if ( !offsets.resolved )
		{
			offsets.resolved = true;
			// disp32 dos dois `cmp dword [rsi+X],0` (rsi = arma) em match+2 e match+15
			const auto match = PATTERN( patterns::weapon_composite_counts );
			const auto first = match ? memory::safe_read<std::int32_t>( match + 2 ) : std::nullopt;
			const auto second = match ? memory::safe_read<std::int32_t>( match + 15 ) : std::nullopt;
			offsets.valid = first && second && *first > 0x610 && *first < 0x4000 && *second > *first && *second < 0x4000;
			if ( offsets.valid )
			{
				offsets.live = *first;
				offsets.building = *second;
				logging::console::print( xs( "[changer] composite counters live={:#x} building={:#x}\n" ), offsets.live, offsets.building );
			}
			else
			{
				logging::console::print( xs( "[changer] composite counters unavailable (match={:#x}): material check off\n" ), match );
			}
		}

		if ( !offsets.valid || !weapon )
		{
			return false;
		}

		const auto live_count = memory::safe_read<int>( weapon + offsets.live );
		const auto building_count = memory::safe_read<int>( weapon + offsets.building );
		if ( !live_count || !building_count )
		{
			return false;
		}

		live = *live_count;
		building = *building_count;
		return true;
	}

	// Offset do byte "stickers ja montados" na arma (pattern weapon_sticker_build_flag).
	std::uint32_t sticker_build_flag_offset( )
	{
		static std::uint32_t offset{};
		static bool resolved{};
		if ( !resolved )
		{
			resolved = true;
			const auto match = PATTERN( patterns::weapon_sticker_build_flag );
			const auto disp = match ? memory::safe_read<std::int32_t>( match + 3 ) : std::nullopt;
			if ( disp && *disp > 0x610 && *disp < 0x4000 )
			{
				offset = static_cast< std::uint32_t >( *disp );
				logging::console::print( xs( "[changer] sticker build flag={:#x}\n" ), offset );
			}
			else
			{
				logging::console::print( xs( "[changer] sticker build flag unavailable (match={:#x})\n" ), match );
			}
		}
		return offset;
	}

	bool composite_stamp( std::uintptr_t weapon, float& stamp )
	{
		// Owner do composite: vivos +0x4A0, building +0x4B8, carimbo Plat_FloatTime
		// +0x4D8 (gravado no clear/add, sub_1814E7AA0 build 10-14) = vivo + 0x38.
		int live{}, building{};
		if ( !composite_counts( weapon, live, building ) )
		{
			return false;
		}
		const auto value = memory::safe_read<float>( weapon + g_composite_offsets.live + 0x38 );
		if ( !value )
		{
			return false;
		}
		stamp = *value;
		return true;
	}

	void guns::clear_weapon_state( )
	{
		this->m_applied_weapons.clear( );
		this->m_material_refresh.clear( );
		this->m_pending_keychains.clear( );
		this->m_applied_keychains.clear( );
		this->m_composite_watch.clear( );
		this->m_attribute_waits.clear( );
		this->m_paint_repairs.clear( );
		this->m_followups.clear( );
		this->m_deferred_paint.clear( );
		this->m_weapon_handles.clear( );
		this->m_last_active_handle = 0;
		this->m_pending_hud_iv = 0;
		this->m_loadout_stamped.clear( );
		this->m_fallback_events.clear( );
		this->m_deploy_probe = {};
	}

	void guns::on_level_shutdown( )
	{
		this->clear_weapon_state( );
		this->m_life.reset( );
		// originais so morrem aqui e no drop: respawn mantem a arma ja carimbada,
		// e sem o original ela nunca mais voltaria pra skin real
		this->m_originals.clear( );
		this->m_active_tracked = 0;
		// m_planted fica: isto roda todo frame com o local morto, e a bomba
		// plantada continua valendo (ponteiro novo / item sem faux id reaplicam)
	}

	void guns::on_frame_stage_notify( )
	{
        if (systems::g_local.is_in_cinematic()) return;
        const auto local = systems::g_local.get();
        const auto& skins = settings::g_changer.skins.for_team(local.team);
        update_player(local, skins);
        // bomba plantada: vale tambem morto/espectando (a bomba fica no mapa)
        if (local.controller) {
            const auto steam_id = memory::read<std::uint64_t>(local.controller + SCHEMA("CBasePlayerController", "m_steamID"_hash));
            update_planted_c4(settings::g_changer.skins.for_team(2), static_cast<std::uint32_t>(steam_id & 0xffffffff));
        }
    }

	namespace {
		bool planted_data_changed( std::uintptr_t planted )
		{
			// vtable[13] = OnDataChanged(DATA_UPDATE_DATATABLE_CHANGED): mesmo caminho
			// de um update de rede (regen do composite pelo item view da bomba)
			__try { memory::call_vfunc<void>( planted, 13, 0 ); return true; }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}
	}

	void guns::update_planted_c4( const settings::changer::skin_map_field::map_type& skins, std::uint32_t account_id )
	{
		const auto planted = memory::safe_read<std::uintptr_t>( addresses::globals::planted_c4 ).value_or( 0 );
		if ( planted != this->m_planted )
		{
			this->m_planted = planted;
			this->m_planted_applied.reset( );
			// recem-plantada: deixa o create/primeiro update do jogo terminar
			this->m_planted_next = std::chrono::steady_clock::now( ) + std::chrono::milliseconds( 300 );
		}
		if ( !planted || !account_id )
		{
			return;
		}

		const auto it = skins.find( static_cast< std::int16_t >( k_c4_def ) );
		if ( it == skins.end( ) || !it->second.has_cosmetics( ) )
		{
			return;
		}

		const auto container = SCHEMA( "C_PlantedC4", "m_AttributeManager"_hash );
		if ( container <= 0 )
		{
			return;
		}
		const auto iv = planted + container + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
		if ( memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ) != k_c4_def )
		{
			return;
		}

		const auto item_id = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
		const auto owner = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
		const auto stamped = item_id == k_faux_item_id;
		if ( !stamped && owner != account_id )
		{
			return; // bomba de outro jogador
		}
		const auto& skin = it->second;
		if ( stamped && this->m_planted_applied && *this->m_planted_applied == skin && cosmetics::matches( iv, skin, false, cosmetics::attribute_scope::live_weapon ) )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( now < this->m_planted_next )
		{
			return;
		}
		this->m_planted_next = now + std::chrono::seconds( 1 );

		memory::write<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), k_faux_item_id );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), static_cast< std::uint32_t >( k_faux_item_id >> 32 ) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), static_cast< std::uint32_t >( k_faux_item_id ) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), account_id );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), true );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), true );
		cosmetics::apply( iv, skin, cosmetics::attribute_scope::live_weapon );

		const auto ok = planted_data_changed( planted );
		this->m_planted_applied = skin;
		logging::console::print( xs( "[changer] planted c4 stickers={} charm={} attrs={} rebuild={}\n" ),
			skin.active_sticker_count( ), skin.keychain.active( ), cosmetics::attribute_count( iv ), ok );
		if ( !ok )
		{
			// layout mudou: nao insiste nessa bomba
			this->m_planted_next = now + std::chrono::hours( 1 );
		}
	}

    void guns::update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins, std::span<const std::uint32_t> remote_handles)
    {
        m_remote = local.pawn != systems::g_local.get().pawn;
        if (!m_remote) process_hud_clear();

		if ( !local.is_alive || !local.pawn || !local.controller || ( local.team != 2 && local.team != 3 ) )
		{
			this->on_level_shutdown( );
			return;
		}


		const auto spawn_offset = SCHEMA( "C_CSPlayerPawnBase", "m_flLastSpawnTimeIndex"_hash );
		const auto spawn = spawn_offset > 0 ? memory::safe_read<float>( local.pawn + spawn_offset ) : std::nullopt;
		if ( this->m_life.observe( local.pawn, local.team, spawn ) )
		{
			this->clear_weapon_state( );
		}

		// textura de pattern recolorida ficou pronta (worker do paintkit_colors):
		// so as armas com custom colors remontam pra pegar a loose var nova
		if ( const auto generation = paintkit_colors::pattern_generation( ); generation != this->m_pattern_generation )
		{
			this->m_pattern_generation = generation;
			// tambem as que tem (ou tinham) desenho no kit: o desenho vale sem custom colors
			static std::unordered_map<int, std::uint32_t> seen_paint{};
			std::erase_if( this->m_applied_weapons, [ ]( const auto& entry )
				{
					const auto kit = entry.second.paint_kit_id;
					return entry.second.custom_colors || ( kit > 0 && skin_paint::kit_stamp( kit ) != seen_paint[ kit ] );
				} );
			for ( auto& [ kit, stamp ] : seen_paint ) stamp = skin_paint::kit_stamp( kit );
		}

		// imagem de adesivo ficou pronta ou trocou de portador (sticker_images):
		// as armas com adesivo de imagem reaplicam os atributos com o kit certo
		{
			static std::uint32_t seen_sticker_generation{};
			if ( const auto generation = sticker_images::generation( ); generation != seen_sticker_generation )
			{
				seen_sticker_generation = generation;
				std::erase_if( this->m_applied_weapons, [ ]( const auto& entry )
					{
						return std::any_of( entry.second.stickers.begin( ), entry.second.stickers.end( ),
							[ ]( const auto& sticker ) { return sticker.active( ) && sticker.custom( ); } );
					} );
			}
		}

		const auto weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
		if ( !weapon_services )
		{
			return;
		}

		const auto weapons_base = weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hMyWeapons"_hash );
		const auto weapons_size = memory::safe_read<int>( weapons_base ).value_or( -1 );
		const auto weapons_data = memory::safe_read<std::uintptr_t>( weapons_base + 0x8 ).value_or( 0 );

		if ( !m_remote && (weapons_size < 0 || weapons_size > 64 || ( weapons_size && !weapons_data )) )
		{
			return;
		}

		const auto steam_id = memory::read<std::uintptr_t>( local.controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) );
		const auto account_id = static_cast< std::uint32_t >( steam_id & 0xffffffff );
		const auto active_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
		const auto active_weapon = systems::g_entities.lookup( active_handle );

		// Relogio da arma ativa ANTES do loop: no frame do swap a arma nova nao
		// pode herdar o tempo da anterior.
		const auto now = std::chrono::steady_clock::now( );
		if ( active_handle != this->m_active_tracked )
		{
			// Arma guardada com o composite ainda montando (troca rapida logo depois
			// de um rebuild) volta cinza e nada mais repara: re-arma o repaint de
			// confirmacao, que so roda quando ela voltar pra mao e assentar.
			// 10-29: so sem o vcompmat_watch. O "cinza" era o fallback pro
			// missing_paintkit (agora detectado e remontado so quando acontece), e
			// este re-arme remontava a arma a CADA troca primaria<->pistola — cada
			// rebuild e mais uma chance de fallback / job cortado pelo proximo swap.
			if ( !m_remote && this->m_active_tracked && !vcompmat_watch::available( ) )
			{
				const auto previous = this->m_material_refresh.find( this->m_active_tracked );
				if ( previous != this->m_material_refresh.end( ) && previous->second.applied
					&& now - previous->second.last < std::chrono::milliseconds( 1200 )
					&& this->m_applied_weapons.contains( this->m_active_tracked ) )
				{
					this->m_followups[ this->m_active_tracked ] = { now, 0 };
					logging::console::print( xs( "[changer] holstered during repaint handle={:#x}: repaint queued for next deploy\n" ), this->m_active_tracked );
				}
			}
			this->m_active_tracked = active_handle;
			this->m_active_since = now;
			if ( !m_remote )
			{
				this->m_deploy_probe = { active_handle, now, 0 };
			}
		}
		const auto active_settled = now - this->m_active_since >= k_active_settle;

		// Fallbacks pro missing_paintkit desde o ultimo frame (listener do tier0).
		// O casamento com a arma e pelo nome do kit no loop abaixo.
		this->m_fallback_events.clear( );
		if ( !m_remote && vcompmat_watch::available( ) )
		{
			vcompmat_watch::event batch[ 8 ]{};
			for ( auto guard = 0; guard < 4; ++guard )
			{
				const auto count = vcompmat_watch::read_since( this->m_fallback_seen, batch, std::size( batch ) );
				if ( !count )
				{
					break;
				}
				for ( std::size_t i = 0; i < count; ++i )
				{
					this->m_fallback_seen = batch[ i ].seq;
					this->m_fallback_events.push_back( batch[ i ] );
					logging::console::print( xs( "[changer] vcompmat fallback #{} {} (kit={})\n" ), batch[ i ].seq, batch[ i ].path, batch[ i ].stem );
				}
			}
		}

		// Equip no loadout regenerou o composite com o faux id (ver refresh_state.hpp):
		// remonta todas as nossas, fora da janela do swap. Consome a mudanca mesmo
		// sem arma aplicada: as adiadas abaixo esperam por ela.
		if ( !m_remote && now - this->m_active_since >= std::chrono::milliseconds( 250 )
			&& loadout_refresh_due( this->m_loadout_seen, k_loadout_debounce_guns ) )
		{
			logging::console::print( xs( "[changer] loadout changed: rebuilding {} weapons ({} deferred)\n" ),
				this->m_applied_weapons.size( ), this->m_loadout_stamped.size( ) );
			this->m_applied_weapons.clear( );
			this->m_composite_watch.clear( );
			this->m_attribute_waits.clear( );
			this->m_loadout_stamped.clear( );
			this->m_loadout_diag_from = now;
			this->m_loadout_diag_last = {};
		}
		// Mudanca ainda pendente: o regen do jogo pode passar por cima de um rebuild
		// nosso agora, e o refresh cancelaria o build no meio. Um rebuild so, no refresh.
		const auto loadout_pending = !m_remote && loadout_change_pending( this->m_loadout_seen );

		std::vector<std::uint32_t> handles;
		if(m_remote)handles.assign(remote_handles.begin(),remote_handles.end());
		else handles.reserve( weapons_size );
		for ( int i = 0; !m_remote && i < weapons_size; ++i )
		{
			const auto handle = memory::safe_read<std::uint32_t>( weapons_data + i * sizeof( std::uint32_t ) );
			if ( !handle ) return; // Do not publish a partially read collection.
			if ( *handle && *handle != 0xffffffffu ) handles.push_back( *handle );
		}
		std::sort( handles.begin( ), handles.end( ) );
		handles.erase( std::unique( handles.begin( ), handles.end( ) ), handles.end( ) );
		if ( handles != this->m_weapon_handles )
		{
			// Buying/dropping another item does not recreate attachments on the
			// weapons we still own. Full invalidation belongs to life/map changes.
			const auto dropped = [&handles]( const auto& entry ) {
				return !std::binary_search( handles.begin( ), handles.end( ), entry.first );
			};
			std::erase_if( this->m_applied_weapons, dropped );
			std::erase_if( this->m_material_refresh, dropped );
			std::erase_if( this->m_pending_keychains, dropped );
			std::erase_if( this->m_applied_keychains, dropped );
			std::erase_if( this->m_originals, dropped );
			std::erase_if( this->m_composite_watch, dropped );
			std::erase_if( this->m_attribute_waits, dropped );
			std::erase_if( this->m_paint_repairs, dropped );
			std::erase_if( this->m_followups, dropped );
			this->m_weapon_handles = handles;
		}

		for ( const auto handle : handles )
		{
			const auto weapon = systems::g_entities.lookup( handle );

			if ( !weapon )
			{
				continue;
			}

			const auto iv = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
			const auto current_def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
			const auto current_def = g_econ_item_system.find_def( static_cast< std::int16_t >( current_def_index ) );

			if ( !uses_gun_pipeline( current_def, current_def_index ) )
			{
				continue;
			}

			const auto skin_it = skins.find( current_def_index );

			// Entrada que nao carrega NADA (sem paint kit, sem sticker, sem
			// chaveiro) nao e "equipado" — e lixo. Carimbar faux item id e
			// remontar o composite por causa dela forcava a skin default na arma
			// viva a cada 300 ms. A UI nao cria mais entradas assim, mas a guarda
			// fica: config antiga pode ter, e o custo e um int compare.
			const auto configured = skin_it != skins.end( )
				&& ( skin_it->second.paint_kit_id != 0 || skin_it->second.has_cosmetics( ) );

			if ( !configured )
			{
				// Sem entrada (ou removida no menu): arma que NOS carimbamos volta pro
				// item real do inventario. Arma nunca tocada fica com o que o jogo deu.
				if ( !m_remote && this->m_originals.contains( handle ) && this->restore( handle, weapon, iv, active_handle, local.pawn ) )
				{
					this->m_originals.erase( handle );
					this->m_applied_weapons.erase( handle );
					this->m_material_refresh.erase( handle );
					this->m_pending_keychains.erase( handle );
					this->m_applied_keychains.erase( handle );
					this->m_composite_watch.erase( handle );
					this->m_attribute_waits.erase( handle );
				}
				continue;
			}

			const auto& skin = skin_it->second;

			// Estado real ANTES de qualquer carimbo (stamp/apply abaixo).
			if ( !m_remote )
			{
				this->capture_original( handle, weapon, iv );
			}

			// O job do composite (da arma OU do HUD high-res dela) pegou o .vcompmat
			// do kit ainda descarregado e montou com o missing_paintkit: cinza com
			// live>0. 600 ms = o load que a falha disparou termina (mesmo atraso do
			// neverwin); a remontagem sai no bloco de retry abaixo, com a arma na mao.
			if ( !m_remote && !this->m_fallback_events.empty( ) && skin.paint_kit_id > 0 )
			{
				const auto pk = g_econ_item_system.find_paint_kit( skin.paint_kit_id );
				for ( const auto& fallback : this->m_fallback_events )
				{
					if ( pk && vcompmat_watch::matches_kit( fallback, pk->name.c_str( ) ) )
					{
						auto& watch = this->m_composite_watch[ handle ];
						watch.fallback_due = now + std::chrono::milliseconds( 600 );
						logging::console::print( xs( "[changer] vcompmat fallback hit def={} handle={:#x} kit={} active={}\n" ),
							current_def_index, handle, pk->name, handle == active_handle );
						break;
					}
				}
			}

			// Diag do deploy (ver deploy_probe): arma e HUD dela 300 ms / 1,2 s apos a troca.
			if ( !m_remote && handle == active_handle && handle == this->m_deploy_probe.handle && this->m_deploy_probe.stage < 2 )
			{
				const auto due = this->m_deploy_probe.stage == 0 ? std::chrono::milliseconds( 300 ) : std::chrono::milliseconds( 1200 );
				if ( now - this->m_deploy_probe.since >= due )
				{
					int weapon_live{ -1 }, weapon_building{ -1 }, hud_live{ -1 }, hud_building{ -1 };
					float weapon_stamp{ -1.f }, hud_stamp{ -1.f };
					( void ) composite_counts( weapon, weapon_live, weapon_building );
					( void ) composite_stamp( weapon, weapon_stamp );
					const auto hud = this->find_hud_for_weapon( local.pawn, handle );
					if ( hud )
					{
						( void ) composite_counts( hud, hud_live, hud_building );
						( void ) composite_stamp( hud, hud_stamp );
					}
					const auto mesh_mask = [ ]( std::uintptr_t entity ) -> std::uint64_t
					{
						const auto node = entity ? memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) : 0;
						return node ? memory::safe_read<std::uint64_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + SCHEMA( "CModelState", "m_MeshGroupMask"_hash ) ).value_or( 0 ) : 0;
					};
					logging::console::print( xs( "[changer] deploy probe def={} handle={:#x} t={}ms weapon live={} building={} stamp={:.3f} mask={:#x} hud={:#x} live={} building={} stamp={:.3f} mask={:#x} pk={} fallbacks={}\n" ),
						current_def_index, handle,
						std::chrono::duration_cast<std::chrono::milliseconds>( now - this->m_deploy_probe.since ).count( ),
						weapon_live, weapon_building, weapon_stamp, mesh_mask( weapon ), hud, hud_live, hud_building, hud_stamp, mesh_mask( hud ),
						memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) ), vcompmat_watch::sequence( ) );
					++this->m_deploy_probe.stage;
				}
			}

			const auto applied_it = this->m_applied_weapons.find( handle );

			// Diag 1,5 s depois de cada refresh de loadout: transicoes do composite
			// da arma na mao (quando o regen do jogo bate vs o nosso build).
			if ( !m_remote && handle == active_handle && now - this->m_loadout_diag_from < std::chrono::milliseconds( 1500 ) )
			{
				loadout_diag sample{};
				( void ) composite_counts( weapon, sample.live, sample.building );
				( void ) composite_stamp( weapon, sample.stamp );
				if ( sample.live != this->m_loadout_diag_last.live || sample.building != this->m_loadout_diag_last.building
					|| sample.stamp != this->m_loadout_diag_last.stamp )
				{
					this->m_loadout_diag_last = sample;
					logging::console::print( xs( "[changer] loadout diag def={} handle={:#x} t={}ms live={} building={} stamp={:.3f}\n" ),
						current_def_index, handle,
						std::chrono::duration_cast<std::chrono::milliseconds>( now - this->m_loadout_diag_from ).count( ),
						sample.live, sample.building, sample.stamp );
				}
			}

			// Conferir o estado REAL: o cache por handle nao ve o jogo resetar
			// item id / fallbacks (respawn, round, GC). Se so confiassemos no
			// cache, a skin sumia ate dropar a arma.
			const auto live_paint_kit = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );
			const auto live_seed = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ) );
			const auto live_wear = memory::read<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ) );
			const auto live_stattrak = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ) );
			const auto live_id_high = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ) );
			const auto live_id_low = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ) );
			const auto live_item_id = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
			const auto live_account = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
			const auto live_initialized = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ) );
			const auto live_disallow_soc = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ) );

			const auto paint_ok = live_paint_kit == skin.paint_kit_id
				&& live_seed == skin.seed
				&& std::fabs( live_wear - skin.wear ) < 0.0001f
				&& live_stattrak == ( skin.stattrak ? 0 : -1 );

			const auto expected_id = m_remote ? synchronization::item_id(account_id,current_def_index) : k_faux_item_id;
			const auto identity_ok = live_id_high == static_cast<std::uint32_t>(expected_id >> 32)
				&& live_id_low == static_cast<std::uint32_t>(expected_id)
				&& live_item_id == expected_id
				&& live_account == account_id
				&& live_initialized
				&& live_disallow_soc;

			const auto have_cache = applied_it != this->m_applied_weapons.end( ) && applied_it->second == skin;

			// Attachment edits are owned by the complete settings snapshot. The
			// native attachment pass can normalize/add auxiliary item attributes;
			// comparing that list bit-for-bit every frame recreated working charms
			// once per second. Life/handle and network paint/identity checks above
			// still restore a weapon after respawn, a team swap or a network reset.

			// Rebuild que esperava o job em voo (rebuild_paint): monta quando o
			// job entregar; passou de k_build_stuck = job perdido, limpa por cima.
			if ( const auto deferred = this->m_deferred_paint.find( handle ); deferred != this->m_deferred_paint.end( ) )
			{
				int live_count{}, building_count{};
				const auto counted = composite_counts( weapon, live_count, building_count );
				const auto stuck = now - deferred->second.first >= k_build_stuck;
				if ( !counted || building_count <= 0 || stuck )
				{
					const auto kit = deferred->second.second;
					logging::console::print( xs( "[changer] deferred rebuild def={} handle={:#x} building={} waited_ms={}{}\n" ),
						current_def_index, handle, building_count,
						std::chrono::duration_cast<std::chrono::milliseconds>( now - deferred->second.first ).count( ), stuck ? " (stuck, forced)" : "" );
					this->m_deferred_paint.erase( deferred );
					this->rebuild_paint( weapon, handle, active_handle, local.pawn, g_econ_item_system.find_paint_kit( kit ), stuck );
				}
			}

			auto& refresh = this->m_material_refresh[ handle ];
			// Continuous tint drags must leave time for the shared preview pipeline.
			// Preserve the newest setting in config; sample live tint at most 2.5 Hz.
			if ( applied_it != this->m_applied_weapons.end( ) && !have_cache
				&& applied_it->second.custom_colors && skin.custom_colors
				&& applied_it->second.keychain == skin.keychain && applied_it->second.stickers == skin.stickers
				&& paint_ok && identity_ok && refresh.applied
				&& std::chrono::steady_clock::now( ) - refresh.last < std::chrono::milliseconds{ 400 } ) continue;

			// Vigia do composite. RE 10-19 (client 10-14): o regen da pintura
			// (sub_1807FF680, chamado pelo weapon_update_skin) so monta com a arma
			// em vivo<=0 && building<=0, modelo resolvido (sub_18021C840) e kit
			// resolvido no item view; senao sai calado. E o nosso rebuild_paint
			// LIMPA o composite antes (o "weapon_update_composite_material" e o
			// clear sub_1814E7AA0). Rebuild que nao montou = composite vazio = arma
			// sem skin, sem nenhum campo driftar. O HUD (sub_1810D4F60, todo frame)
			// so copia da arma com vivo>0 e building<=0, entao vazio na arma e
			// vazio na primeira pessoa tambem.
			// Antes: so a arma ativa, 750 ms assentada, 3 tentativas por handle —
			// a pistola guardada no spawn nunca era conferida e saia lisa na mao.
			auto material_lost = false;
			if ( !m_remote && have_cache && paint_ok && identity_ok && !refresh.pending && refresh.applied && skin.paint_kit_id > 0 )
			{
				int live_count{}, building_count{};
				if ( composite_counts( weapon, live_count, building_count ) )
				{
					auto& watch = this->m_composite_watch[ handle ];
					const auto is_active = handle == active_handle;
					const auto empty = live_count <= 0 && building_count <= 0;
					using clock_point = std::chrono::steady_clock::time_point;

					// Diag da arma na mao: loga TODA mudanca de estado da arma e do HUD dela
					// (contadores, carimbo, mascara). Os probes do deploy so olham 300 ms /
					// 1,2 s depois da troca e a skin some no meio do hold.
					if ( is_active )
					{
						const auto hand_hud = this->find_hud_for_weapon( local.pawn, handle );
						int diag_hud_live{ -1 }, diag_hud_building{ -1 };
						float diag_weapon_stamp{ -1.f }, diag_hud_stamp{ -1.f };
						( void ) composite_stamp( weapon, diag_weapon_stamp );
						if ( hand_hud )
						{
							( void ) composite_counts( hand_hud, diag_hud_live, diag_hud_building );
							( void ) composite_stamp( hand_hud, diag_hud_stamp );
						}
						const auto hand_mask = [ ]( std::uintptr_t entity ) -> std::uint64_t
						{
							const auto node = entity ? memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 ) : 0;
							return node ? memory::safe_read<std::uint64_t>( node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + SCHEMA( "CModelState", "m_MeshGroupMask"_hash ) ).value_or( 0 ) : 0;
						};
						const auto weapon_mask = hand_mask( weapon );
						const auto hud_mask = hand_mask( hand_hud );
						const float state[ 9 ]{ static_cast< float >( live_count ), static_cast< float >( building_count ), diag_weapon_stamp,
							static_cast< float >( hand_hud & 0xFFFFFF ), static_cast< float >( diag_hud_live ), static_cast< float >( diag_hud_building ), diag_hud_stamp,
							static_cast< float >( weapon_mask & 0xFF ), static_cast< float >( hud_mask & 0xFF ) };
						if ( std::memcmp( state, watch.hand_diag, sizeof( state ) ) != 0 )
						{
							std::memcpy( watch.hand_diag, state, sizeof( state ) );
							logging::console::print( xs( "[changer] hand state def={} handle={:#x} since_deploy_ms={} weapon live={} building={} stamp={:.3f} mask={:#x} hud={:#x} live={} building={} stamp={:.3f} mask={:#x} pk={}\n" ),
								current_def_index, handle,
								std::chrono::duration_cast<std::chrono::milliseconds>( now - this->m_active_since ).count( ),
								live_count, building_count, diag_weapon_stamp, weapon_mask, hand_hud, diag_hud_live, diag_hud_building, diag_hud_stamp, hud_mask,
								skin.paint_kit_id );
						}
					}
					if ( building_count > 0 )
					{
						if ( watch.building_since == clock_point{} ) watch.building_since = now;
					}
					else
					{
						watch.building_since = {};
					}
					if ( !empty )
					{
						watch.empty_since = {};
						if ( live_count > 0 && building_count <= 0 )
						{
							watch.confirm_pending = false;
							watch.failures = 0;
						}
					}
					else if ( watch.empty_since == clock_point{} )
					{
						watch.empty_since = now;
					}

					// Ativa: vazio na tela, repara logo (fora da janela do swap).
					// Guardada: vazio estavel por 1,2 s (rebuild nosso que nao montou OU
					// o jogo limpou depois), ate 5 vezes; no deploy vira o caso da ativa.
					// Building travado (RE 10-24, CCompositeMaterialOwner): o contador so
					// desce quando o manager entrega o job; job cancelado/perdido deixa
					// building=1 pra sempre, o regen pula e o HUD nao copia. Conta como
					// perdido tambem: o clear do rebuild cancela e zera.
					const char* reason{ nullptr };
					if ( watch.failures >= k_max_builds )
					{
						// desistiu (neverwin: "gave up after 8 builds"); zera quando montar
					}
					else if ( empty )
					{
						const auto due_active = is_active && now - watch.empty_since >= k_empty_confirm;
						const auto due_holstered = !is_active && watch.failures < k_holstered_max_failures
							&& now - watch.empty_since >= k_holstered_confirm && now - watch.rebuilt_at >= k_holstered_confirm;
						if ( due_active || due_holstered ) reason = "empty";
					}
					else if ( building_count > 0 && now - watch.building_since >= k_build_stuck
						&& ( is_active || watch.failures < k_holstered_max_failures ) )
					{
						reason = "stuck";
					}
					if ( watch.failures == k_max_builds && reason == nullptr && ( empty || building_count > 0 )
						&& now >= watch.next_try )
					{
						watch.next_try = now + std::chrono::hours( 1 );
						logging::console::print( xs( "[changer] composite gave up def={} handle={:#x} after {} builds live={} building={}\n" ),
							current_def_index, handle, watch.failures, live_count, building_count );
					}
					if ( reason && now - this->m_active_since >= k_swap_guard
						&& now - refresh.last >= k_rebuild_spacing && now >= watch.next_try )
					{
						material_lost = true;
						++watch.failures;
						watch.next_try = now + ( watch.failures <= k_fast_failures ? k_rebuild_spacing : k_slow_retry );
						if ( watch.failures <= k_fast_failures || watch.failures % 10 == 0 )
						{
							const auto since = empty ? watch.empty_since : watch.building_since;
							logging::console::print( xs( "[changer] composite {} def={} handle={:#x} active={} live={} building={} for_ms={} since_rebuild_ms={} try={} attrs={} model={}\n" ),
								reason, current_def_index, handle, is_active, live_count, building_count,
								std::chrono::duration_cast<std::chrono::milliseconds>( now - since ).count( ),
								std::chrono::duration_cast<std::chrono::milliseconds>( now - watch.rebuilt_at ).count( ),
								watch.failures, cosmetics::attribute_count( iv ),
								memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ) != 0 );
						}
					}

					// Primeira pessoa: arma pronta e o HUD ligado a ela sem composite
					// = o copy do HUD nao rodou. Nao remonta (nao resolveria); so
					// registra pra proxima rodada de RE.
					if ( is_active && live_count > 0 && building_count <= 0 && now - this->m_active_since >= k_swap_guard )
					{
						int hud_live{ -1 }, hud_building{ -1 };
						const auto hud = this->find_hud_for_weapon( local.pawn, handle );
						const auto hud_counted = hud && composite_counts( hud, hud_live, hud_building );

						// Mesh group. Kit legacy (AWP Asiimov etc.) so aparece no body_legacy
						// (mascara 2); com a mascara do body (1) a arma sai LISA com composite
						// vivo e carimbo em dia (log 10-30 aimbotz: AWP dada pelo mapa, tudo
						// live=1 e a tela default ate apertar 1/3). O SetModel do HUD depois do
						// nosso rebuild volta a mascara pro padrao (bit 63). neverwin confere
						// o mesh todo tick: troca o mesh primeiro e pinta depois.
						if ( now >= watch.mesh_next_fix )
						{
							const auto set_mask = PATTERN( patterns::weapon_set_mesh_group_mask );
							const auto node_offset = SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash );
							const auto state_offset = SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
							const auto mask_offset = SCHEMA( "CModelState", "m_MeshGroupMask"_hash );
							const auto pk = g_econ_item_system.find_paint_kit( skin.paint_kit_id );
							const auto desired = ( pk && pk->legacy_model ) ? std::uint64_t{ 2 } : std::uint64_t{ 1 };
							const auto fix_mesh = [ & ]( std::uintptr_t entity, const char* what )
							{
								const auto node = entity ? memory::safe_read<std::uintptr_t>( entity + node_offset ).value_or( 0 ) : 0;
								const auto mask = node ? memory::safe_read<std::uint64_t>( node + state_offset + mask_offset ) : std::nullopt;
								if ( !mask )
								{
									return false;
								}
								// bit 63 = "padrao do modelo" (body): certo pra kit normal, errado pra legacy
								const auto wrong = desired == 2 ? *mask != 2 : ( *mask != 1 && !( *mask & 0x8000000000000000ull ) );
								if ( !wrong )
								{
									return false;
								}
								memory::call<void>( set_mask, node, desired );
								logging::console::print( xs( "[changer] mesh group {} def={} handle={:#x} pk={} legacy={} mask={:#x} -> {:#x}\n" ),
									what, current_def_index, handle, skin.paint_kit_id, desired == 2, *mask, desired );
								return true;
							};
							if ( set_mask && node_offset && state_offset && mask_offset )
							{
								const auto weapon_fixed = fix_mesh( weapon, "weapon" );
								const auto hud_fixed = hud && fix_mesh( hud, "hud" );
								if ( weapon_fixed || hud_fixed )
								{
									watch.mesh_next_fix = now + std::chrono::milliseconds( 500 );
									if ( weapon_fixed && now - refresh.last >= k_rebuild_spacing )
									{
										// composite da arma montado com a malha errada: repinta
										material_lost = true;
									}
									else if ( hud_fixed && hud_counted && hud_live > 0 && hud_building <= 0 )
									{
										// HUD remonta/recopia com a malha certa (copy nativo pega HUD vazio)
										if ( const auto update_comp = PATTERN( patterns::weapon_update_composite_material ) )
										{
											memory::call<void>( update_comp, hud + 0x610, true );
										}
									}
								}
							}
						}

						// HUD vivo com o composite ANTERIOR ao da arma. Log 10-29 (aimbotz):
						// skin aplicada com a Deagle/M4 na mao, arma remontou na hora e o
						// HUD so recopiou no proximo deploy (carimbo do HUD = hora do swap,
						// 1,2-3 s depois) = skin "sumida" ate apertar 1/3. O copy nativo
						// (sub_1810D4F60) pega HUD vazio: limpa o owner do HUD (+0x610,
						// mesmo clear da arma) e o jogo copia no frame seguinte.
						float weapon_stamp{}, hud_stamp{};
						const auto have_stamps = hud_counted && composite_stamp( weapon, weapon_stamp ) && composite_stamp( hud, hud_stamp );

						// Composite novo da arma COM ela na mao (rebuild nosso, do jogo, compra
						// com a arma ja ativa). O deploy (1/3) faz o HUD recopiar; no meio do
						// hold o HUD pode ter montado a copia hi-res dele DEPOIS do carimbo da
						// arma a partir do estado velho, entao a regra do carimbo (abaixo) nao
						// ve. Primeiro carimbo de cada deploy so registra (o deploy ja copiou).
						if ( have_stamps )
						{
							if ( watch.hand_epoch != this->m_active_since )
							{
								watch.hand_epoch = this->m_active_since;
								watch.hand_stamp = weapon_stamp;
								// arma que nasceu/remontou ja na mao (aimbotz da a arma ativa; compra
								// com troca imediata): o copy do deploy pegou o composite de antes
								watch.hand_rebuilt = watch.rebuilt_at != std::chrono::steady_clock::time_point{}
									&& watch.rebuilt_at + std::chrono::milliseconds( 100 ) >= this->m_active_since;
								watch.hand_rebuilt_at = now;
							}
							else if ( weapon_stamp != watch.hand_stamp )
							{
								watch.hand_stamp = weapon_stamp;
								watch.hand_rebuilt = true;
								watch.hand_rebuilt_at = now;
							}
							if ( watch.hand_rebuilt && now - watch.hand_rebuilt_at >= std::chrono::milliseconds( 250 )
								&& hud_live > 0 && hud_building <= 0 )
							{
								watch.hand_rebuilt = false;
								watch.hud_stale_since = {};
								watch.hud_synced_stamp = weapon_stamp;
								if ( const auto update_comp = PATTERN( patterns::weapon_update_composite_material ) )
								{
									memory::call<void>( update_comp, hud + 0x610, true );
								}
								int after_live{ -1 }, after_building{ -1 };
								( void ) composite_counts( hud, after_live, after_building );
								logging::console::print( xs( "[changer] hud resync (rebuilt in hand) def={} handle={:#x} weapon stamp={:.3f} hud={:#x} stamp={:.3f} -> cleared live={} building={}\n" ),
									current_def_index, handle, weapon_stamp, hud, hud_stamp, after_live, after_building );
							}
						}

						const auto stale = have_stamps && hud_live > 0 && hud_building <= 0
							&& weapon_stamp > hud_stamp + 0.05f && weapon_stamp != watch.hud_synced_stamp;
						if ( !stale )
						{
							watch.hud_stale_since = {};
						}
						else if ( watch.hud_stale_since == std::chrono::steady_clock::time_point{} )
						{
							watch.hud_stale_since = now;
						}
						else if ( now - watch.hud_stale_since >= std::chrono::milliseconds( 300 ) )
						{
							watch.hud_stale_since = {};
							watch.hud_synced_stamp = weapon_stamp;
							if ( const auto update_comp = PATTERN( patterns::weapon_update_composite_material ) )
							{
								memory::call<void>( update_comp, hud + 0x610, true );
							}
							int after_live{ -1 }, after_building{ -1 };
							( void ) composite_counts( hud, after_live, after_building );
							logging::console::print( xs( "[changer] hud stale def={} handle={:#x} weapon stamp={:.3f} hud={:#x} stamp={:.3f} -> cleared live={} building={}\n" ),
								current_def_index, handle, weapon_stamp, hud, hud_stamp, after_live, after_building );
						}

						if ( hud_counted && hud_live <= 0 && hud_building <= 0 )
						{
							if ( watch.hud_empty_since == std::chrono::steady_clock::time_point{} )
							{
								watch.hud_empty_since = now;
							}
							if ( now - watch.hud_empty_since >= std::chrono::milliseconds( 300 ) && now - watch.last_hud_log >= std::chrono::seconds( 2 ) )
							{
								watch.last_hud_log = now;
								logging::console::print( xs( "[changer] hud without composite def={} handle={:#x} weapon live={} hud={:#x} empty_ms={}\n" ),
									current_def_index, handle, live_count, hud,
									std::chrono::duration_cast<std::chrono::milliseconds>( now - watch.hud_empty_since ).count( ) );
							}
						}
						else
						{
							watch.hud_empty_since = {};
						}
					}
				}
			}

			// Update de inventario/loadout reinicializa a lista de atributos do item
			// view (paint 6/7/8) sem tocar nos fallbacks: composite default, chaveiro
			// (entidade) fica. Confere 4x/s; teto de 3 reparos por minuto por arma.
			if ( !m_remote && !material_lost && have_cache && paint_ok && identity_ok && !refresh.pending
				&& skin.paint_kit_id > 0 && now >= this->m_next_paint_check )
			{
				if ( !cosmetics::paint_matches( iv, skin ) )
				{
					auto& repair = this->m_paint_repairs[ handle ];
					if ( now - repair.second > std::chrono::seconds( 60 ) )
					{
						repair = { 0, now };
					}
					if ( repair.first < 3 )
					{
						++repair.first;
						material_lost = true;
						logging::console::print( xs( "[changer] paint attributes lost def={} handle={:#x} repair={} attrs={}\n" ),
							current_def_index, handle, repair.first, cosmetics::attribute_count( iv ) );
					}
				}
			}

			// Retry do fallback pro missing_paintkit (marcado acima). So com a arma
			// na mao e fora do edge do swap: composite em arma guardada e o caso que
			// o SOURCE:MVM documenta como corrompendo o estado assincrono. Com job
			// em voo o rebuild_paint adia sozinho.
			if ( !m_remote && !material_lost && have_cache && paint_ok && identity_ok && !refresh.pending && skin.paint_kit_id > 0 )
			{
				const auto watch_it = this->m_composite_watch.find( handle );
				if ( watch_it != this->m_composite_watch.end( ) && watch_it->second.fallback_due != std::chrono::steady_clock::time_point{} )
				{
					auto& watch = watch_it->second;
					if ( now - watch.fallback_window > std::chrono::seconds( 60 ) )
					{
						watch.fallback_window = now;
						watch.fallback_tries = 0;
					}
					if ( watch.fallback_tries >= 3 )
					{
						watch.fallback_due = {};
						logging::console::print( xs( "[changer] vcompmat fallback gave up def={} handle={:#x} (3 retries in 60 s)\n" ), current_def_index, handle );
					}
					else if ( now >= watch.fallback_due && handle == active_handle && now - this->m_active_since >= k_swap_guard
						&& now - refresh.last >= k_rebuild_spacing )
					{
						watch.fallback_due = {};
						++watch.fallback_tries;
						material_lost = true;
						logging::console::print( xs( "[changer] composite fell back to missing_paintkit def={} handle={:#x} try={} -> rebuild\n" ),
							current_def_index, handle, watch.fallback_tries );
					}
				}
			}

			// Repaint de confirmacao (ver o agendamento depois do apply).
			auto followup = false;
			if ( !m_remote && !material_lost && have_cache && paint_ok && identity_ok && !refresh.pending
				&& handle == active_handle && active_settled )
			{
				// Um repaint so, com a arma pelo menos 1 s sem rebuild nenhum (inclui o
				// refresh de loadout). Encadear rebuild com o anterior ainda montando
				// (testado em 10-18 com 150 ms) apaga o composite sem remontar: cinza.
				const auto pending = this->m_followups.find( handle );
				if ( pending != this->m_followups.end( ) && now >= pending->second.first
					&& now - refresh.last >= std::chrono::seconds( 1 ) )
				{
					this->m_followups.erase( pending );
					followup = true;
					material_lost = true;
					logging::console::print( xs( "[changer] follow-up repaint def={} handle={:#x}\n" ), current_def_index, handle );
				}
			}

			if ( have_cache && paint_ok && identity_ok && !refresh.pending && !material_lost )
			{
				continue;
			}

			if ( !memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ) )
			{
				continue;
			}

			if ( loadout_pending )
			{
				// So carimba (campos + atributos, que o regen do jogo le). Sem cache:
				// o refresh, k_loadout_debounce_guns depois, remonta como first_apply.
				const auto stamped = std::find( this->m_loadout_stamped.begin( ), this->m_loadout_stamped.end( ), handle ) != this->m_loadout_stamped.end( );
				if ( !stamped || !paint_ok || !identity_ok )
				{
					( void ) this->apply( weapon, iv, handle, active_handle, local.pawn, &skin, account_id, false );
					if ( !stamped ) this->m_loadout_stamped.push_back( handle );
				}
				this->m_applied_weapons.erase( handle );
				continue;
			}

			// Reapply fields immediately, but retain material work across frames
			// when identity drift happens inside the rebuild cooldown.
			const auto first_apply = !have_cache;
			const auto paint_wiped = live_paint_kit != skin.paint_kit_id;

			// Only an explicit setting change or network/lifecycle repair rebuilds
			// the material and queues a native attachment. No polling repair for
			// engine-owned auxiliary attributes after a successful application.
			const auto material_change = first_apply || paint_wiped || material_lost;
			const auto do_rebuild = refresh.request( std::chrono::steady_clock::now( ), material_change, !identity_ok || !paint_ok );

			// Every actual rebuild shares the material pipeline with the preview.
			// Stable weapons do not request periodic rebuilds.
			if ( do_rebuild ) mark_update_pending( update_source::guns );
			if ( !do_rebuild )
			{
				if ( !paint_ok || !identity_ok ) this->stamp( weapon, iv, &skin, account_id );
				continue;
			}

			if ( first_apply || !identity_ok || !paint_ok )
			{
				const auto now = std::chrono::steady_clock::now( );
				if ( now - this->m_last_drift_log > std::chrono::seconds( 1 ) )
				{
					this->m_last_drift_log = now;
					logging::console::print(
						xs( "[changer] gun drift def={} handle={:#x}: pk={} seed={} wear={} st={} idhi={:#x} id={:#x} acc={} init={} attrs={} rebuild={} settings_current={} pending_charm={}\n" ),
						current_def_index, handle, live_paint_kit, live_seed, live_wear, live_stattrak,
						live_id_high, live_item_id, live_account, live_initialized, cosmetics::attribute_count( iv ),
						do_rebuild, have_cache, this->m_pending_keychains.contains( handle ) );
				}
			}

			if ( !this->apply( weapon, iv, handle, active_handle, local.pawn, &skin, account_id, do_rebuild ) )
			{
				// Rebuild adiado: sem cache o proximo frame volta como first_apply
				// (material_change) e tenta de novo; refresh segue pendente.
				this->m_applied_weapons.erase( handle );
				continue;
			}
			this->m_applied_weapons[ handle ] = skin;
			if ( do_rebuild )
			{
				refresh.complete( std::chrono::steady_clock::now( ) );
				if ( !m_remote && skin.paint_kit_id > 0 )
				{
					auto& watch = this->m_composite_watch[ handle ];
					watch.rebuilt_at = now;
					watch.confirm_pending = true;
					watch.empty_since = {};
					watch.building_since = {};

					// O regen enfileira o job NA HORA (building sobe sincrono). Nada
					// enfileirado = o manager recusou (job identico ja em voo pro mesmo
					// owner devolve 0), modelo nao resolvido ou kit fora do item view.
					// O vigia acima repara; aqui so fica o diagnostico.
					int live_after{}, building_after{};
					if ( composite_counts( weapon, live_after, building_after ) && live_after <= 0 && building_after <= 0
						&& now - g_last_noqueue_log >= std::chrono::seconds( 1 ) )
					{
						g_last_noqueue_log = now;
						logging::console::print( xs( "[changer] rebuild queued nothing def={} handle={:#x} active={} attrs={} model={}\n" ),
							current_def_index, handle, handle == active_handle, cosmetics::attribute_count( iv ),
							memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ) != 0 );
					}
				}
				// Rebuild no frame da criacao (arma comprada/pega ja na mao) ou com a
				// arma guardada nao pega: o composite fica default ate um deploy (o
				// "aperta 1 e 3" do usuario). Confirma uma vez com ela na mao, assentada.
				// 10-29: esse "nao pega" era o fallback pro missing_paintkit; com o
				// vcompmat_watch a remontagem so sai quando o jogo de fato caiu nele.
				if ( !m_remote && !followup && skin.paint_kit_id > 0 && !vcompmat_watch::available( ) )
				{
					this->m_followups[ handle ] = { now + std::chrono::seconds( 1 ), 0 };
				}
			}
		}

		if ( now >= this->m_next_paint_check )
		{
			this->m_next_paint_check = now + std::chrono::milliseconds( 250 );
		}

		this->process_keychains( local.pawn );

		if ( active_handle != this->m_last_active_handle )
		{
			this->m_last_active_handle = active_handle;

			// So arma que NOS aplicamos (igual faca): arma real sem entrada fica com o
			// mesh group que o jogo escolheu pra skin de inventario dela.
			if ( active_weapon && this->m_applied_weapons.contains( active_handle ) )
			{
				const auto iv = active_weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
				const auto def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
				const auto def = g_econ_item_system.find_def( static_cast< std::int16_t >( def_index ) );

				if ( def && def->category == econ_item_system::item_category::gun )
				{
					const auto paint_kit_id = memory::read<int>( active_weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );
					const auto pk = g_econ_item_system.find_paint_kit( paint_kit_id );
					this->update_view_model( local.pawn, pk );
				}
			}
		}
	}

	void guns::stamp( std::uintptr_t weapon, std::uintptr_t iv, const settings::changer::applied_skin* skin, std::uint32_t account_id )
	{
        const auto def=memory::read<std::uint16_t>(iv+SCHEMA("C_EconItemView","m_iItemDefinitionIndex"_hash));
        const auto id=m_remote?synchronization::item_id(account_id,def):k_faux_item_id;
		memory::write<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), id );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), static_cast<std::uint32_t>(id >> 32) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), static_cast<std::uint32_t>(id) );
		memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), account_id );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), true );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ), true );
		memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), true );

		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ), skin->paint_kit_id );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ), skin->seed );
		memory::write<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ), skin->wear );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ), skin->stattrak ? 0 : -1 );
	}

	bool guns::apply( std::uintptr_t weapon, std::uintptr_t iv, std::uint32_t handle, std::uint32_t active_handle, std::uintptr_t pawn, const settings::changer::applied_skin* skin, std::uint32_t account_id, bool rebuild )
	{
		this->m_pending_hud_iv = 0;
		this->stamp( weapon, iv, skin, account_id );
		cosmetics::apply( iv, *skin, cosmetics::attribute_scope::live_weapon );

		// Rebuild em cima de lista incompleta (paint 6/7/8 ainda fora) monta o
		// material sem o kit: arma stock fica stock. Espera alguns frames; teto
		// pra nao travar quando o jogo normaliza algum atributo auxiliar.
		if ( rebuild && !m_remote )
		{
			auto& waits = this->m_attribute_waits[ handle ];
			if ( !cosmetics::matches( iv, *skin, false, cosmetics::attribute_scope::live_weapon ) && waits < k_attribute_max_waits )
			{
				++waits;
				const auto now = std::chrono::steady_clock::now( );
				if ( now - g_last_attr_wait_log >= std::chrono::seconds( 1 ) )
				{
					g_last_attr_wait_log = now;
					logging::console::print( xs( "[changer] gun attrs incomplete handle={:#x} pk={} attrs={} wait={}: rebuild deferred\n" ),
						handle, skin->paint_kit_id, cosmetics::attribute_count( iv ), waits );
				}
				return false;
			}
			waits = 0;
		}

		// Chaveiro nao pode estar no item view durante o rebuild do material:
		// o jogo monta o composite sem o charm e ele nunca aparece. Zera agora e
		// deixa a passada diferida colocar de volta + recriar a entidade.
		if ( skin->keychain.active( ) && ( rebuild || this->m_pending_keychains.contains( handle ) ) )
		{
			cosmetics::set_keychain_id( iv, 0 );
		}

		// Restamping networked fields does not restart the native attachment delay.
		if ( rebuild ) this->queue_keychain( handle, weapon, iv, skin->keychain.active( ) ? skin->keychain.id : 0 );

		if ( rebuild )
		{
			const auto pk = g_econ_item_system.find_paint_kit( skin->paint_kit_id );
			this->rebuild_paint( weapon, handle, active_handle, pawn, pk );
			this->schedule_hud_clear( iv );
		}

		return true;
	}

	void guns::capture_original( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv )
	{
		if ( this->m_originals.contains( handle ) )
		{
			return;
		}

		// Ja carimbada (cache perdido sem drop): o estado real nao esta mais no
		// item view, e guardar o faux como "original" seria pior que nada.
		const auto item_id = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
		if ( item_id == k_faux_item_id )
		{
			return;
		}

		original_state original{};
		original.item_id = item_id;
		original.id_high = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ) );
		original.id_low = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ) );
		original.account_id = memory::read<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
		original.initialized = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ) );
		original.restore_custom_material = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ) );
		original.disallow_soc = memory::read<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ) );
		original.paint_kit = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ) );
		original.seed = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ) );
		original.wear = memory::read<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ) );
		original.stattrak = memory::read<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ) );
		original.attributes_ok = cosmetics::capture( iv, original.attributes );
		this->m_originals.emplace( handle, std::move( original ) );
	}

	bool guns::restore( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv, std::uint32_t active_handle, std::uintptr_t pawn )
	{
		const auto it = this->m_originals.find( handle );
		if ( it == this->m_originals.end( ) )
		{
			return true;
		}

		// Nunca no edge do swap; e modelo sem subclass resolvido nao monta nada.
		if ( std::chrono::steady_clock::now( ) - this->m_active_since < std::chrono::milliseconds( 250 )
			|| !memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ) )
		{
			return false;
		}

		const auto& original = it->second;
		this->m_pending_hud_iv = 0;

		// Mesma ordem do restore do synchronization: atributos, depois campos.
		// O jogo pode ja ter reescrito o item view (GC) — ai so os fallbacks sao nossos.
		const auto stamped = memory::read<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) ) == k_faux_item_id;
		if ( stamped )
		{
			if ( original.attributes_ok )
			{
				( void ) cosmetics::restore( iv, original.attributes );
			}

			memory::write<std::uint64_t>( iv + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), original.item_id );
			memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), original.id_high );
			memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), original.id_low );
			memory::write<std::uint32_t>( iv + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), original.account_id );
			memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), original.initialized );
			memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ), original.restore_custom_material );
			memory::write<bool>( iv + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), original.disallow_soc );
		}

		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackPaintKit"_hash ), original.paint_kit );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackSeed"_hash ), original.seed );
		memory::write<float>( weapon + SCHEMA( "C_EconEntity", "m_flFallbackWear"_hash ), original.wear );
		memory::write<int>( weapon + SCHEMA( "C_EconEntity", "m_nFallbackStatTrak"_hash ), original.stattrak );

		// Skin real vem do SOC, nao do fallback (normalmente 0). Pro mesh group
		// legacy vale o prefab real quando o item view o carrega.
		auto paint_kit = original.paint_kit;
		auto had_charm = false;
		for ( const auto& [name, bits] : original.attributes )
		{
			if ( name == "set item texture prefab" )
			{
				paint_kit = static_cast< int >( std::bit_cast< float >( bits ) );
			}
			else if ( name == "keychain slot 0 id" && bits )
			{
				had_charm = true;
			}
		}

		const auto applied_charm = this->m_applied_keychains.find( handle );
		had_charm |= applied_charm != this->m_applied_keychains.end( ) && applied_charm->second > 0;

		this->rebuild_paint( weapon, handle, active_handle, pawn, g_econ_item_system.find_paint_kit( paint_kit ) );
		this->schedule_hud_clear( iv );

		// Charm e entidade: sem recriar, o nosso fica pendurado (ou o real nao volta).
		if ( had_charm )
		{
			cosmetics::add_keychain_entity( weapon, iv );
			cosmetics::invalidate_hud_keychain( this->find_hud_model_weapon( pawn ), weapon );
		}

		logging::console::print( xs( "[changer] gun restored to inventory handle={:#x} id={:#x} pk={} stamped={} attrs={}\n" ),
			handle, original.item_id, paint_kit, stamped, original.attributes_ok );
		return true;
	}

	void guns::rebuild_paint( std::uintptr_t weapon, std::uint32_t handle, std::uint32_t active_handle, std::uintptr_t pawn, const econ_item_system::paint_kit* pk, bool force )
	{
		const auto is_legacy = pk && pk->legacy_model;
		const auto mesh_group = is_legacy ? std::uint64_t{ 2 } : std::uint64_t{ 1 };
		const auto iv = weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash );
		const auto def_index = memory::read<std::uint16_t>( iv + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
		const auto is_c4 = def_index == k_c4_def;

		// neverwin (sub_1802912B0): nunca limpa o composite com job em voo — o
		// clear cancela o job e o rebuild encadeado deixava a arma cinza. Adia
		// e o loop monta quando o job entregar (ou forca apos k_build_stuck).
		int live_count{}, building_count{};
		if ( !force && composite_counts( weapon, live_count, building_count ) && building_count > 0 )
		{
			auto& deferred = this->m_deferred_paint[ handle ];
			if ( deferred.first == std::chrono::steady_clock::time_point{} )
			{
				deferred.first = std::chrono::steady_clock::now( );
				logging::console::print( xs( "[changer] rebuild deferred def={} handle={:#x}: job in flight live={} building={}\n" ),
					def_index, handle, live_count, building_count );
			}
			deferred.second = pk ? pk->id : 0;
			return;
		}
		this->m_deferred_paint.erase( handle );

		// Chave nova no cache do composite: o job deste rebuild monta do zero em
		// vez de receber o composite cacheado (do preview / do build anterior).
		g_paintkit_colors.bump_build_generation( def_index );

		const auto weapon_scene_node = is_c4 ? std::uintptr_t{} : memory::read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		const auto set_mesh = [ & ]( )
		{
			if ( handle == active_handle && !is_c4 )
			{
				this->update_view_model( pawn, pk );
			}
			if ( weapon_scene_node )
			{
				if ( const auto set_mask = PATTERN( patterns::weapon_set_mesh_group_mask ) )
				{
					memory::call<void>( set_mask, weapon_scene_node, mesh_group );
				}
			}
		};

		// Ordem do neverwin: mesh (HUD + arma) -> vfunc 10(1) -> mesh de novo
		// (a vfunc pode voltar a mascara) -> flag dos stickers -> clear -> regen.
		set_mesh( );
		memory::call_vfunc<void>( weapon, 10, 1 );
		set_mesh( );

		// Flag "stickers ja montados" = 1: sem ela o regen dispara o build dos
		// stickers, segundo job no mesmo owner (dedupe/cancel = cinza).
		if ( const auto flag = sticker_build_flag_offset( ) )
		{
			memory::write<std::uint8_t>( weapon + flag, 1 );
		}

		if ( const auto update_comp = PATTERN( patterns::weapon_update_composite_material ) )
		{
			memory::call<void>( update_comp, weapon + 0x610, true );
		}

		// RE 2026-11-11 (client 10-17): o weapon_update_skin le esse byte e passa pro
		// regen (sub_1807FF680) como 4o argumento; o regen monta a lista de adesivos
		// com sub_180788E00(..., add_offsets = byte ^ 1). Com 1 (o que gravamos acima)
		// o deslocamento e a rotacao dos atributos sao IGNORADOS: na arma da mao todo
		// adesivo ficava na posicao padrao do slot (o do 5o slot, que usa a posicao do
		// 1o como referencia, caia sempre no mesmo lugar). Com posicao livre: 0 SO
		// durante a chamada (a leitura e sincrona) e 1 de novo logo depois — o segundo
		// build (sub_180805130, disparado quando o job termina com o byte em 0)
		// continua bloqueado.
		const auto flag = sticker_build_flag_offset( );
		const auto free_placement = flag && cosmetics::has_free_placement( iv );
		if ( free_placement )
		{
			memory::write<std::uint8_t>( weapon + flag, 0 );
		}

		// false = como o proprio jogo (regenerate_weapon_skins) e o neverwin chamam
		if ( const auto update_skin = PATTERN( patterns::weapon_update_skin ) )
		{
			memory::call<void>( update_skin, weapon, false );
		}

		if ( free_placement )
		{
			memory::write<std::uint8_t>( weapon + flag, 1 );
		}
	}

	void guns::update_view_model( std::uintptr_t pawn, const econ_item_system::paint_kit* pk )
	{
        if (m_remote) return;
		const auto view_model = this->find_hud_model_weapon( pawn );
		if ( !view_model )
		{
			return;
		}

		const auto view_model_scene_node = memory::read<std::uintptr_t>( view_model + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !view_model_scene_node )
		{
			return;
		}

		const auto is_legacy = pk && pk->legacy_model;
		memory::call<void>( PATTERN( patterns::weapon_set_mesh_group_mask ), view_model_scene_node, is_legacy ? std::uint64_t{ 2 } : std::uint64_t{ 1 } );
	}

	std::uintptr_t guns::find_hud_model_weapon( std::uintptr_t pawn )
	{
		const auto arms_handle = memory::read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) );
		if ( !arms_handle )
		{
			return 0;
		}

		const auto arms = systems::g_entities.lookup( arms_handle );
		if ( !arms )
		{
			return 0;
		}

		const auto arms_scene_node = memory::read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !arms_scene_node )
		{
			return 0;
		}

		auto child = memory::read<std::uintptr_t>( arms_scene_node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) );

		while ( child && child > 0x10000 )
		{
			const auto owner = memory::read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) );
			if ( owner && owner > 0x10000 )
			{
				const auto name = systems::g_entities.get_schema_name( owner );
				if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash )
				{
					return owner;
				}
			}

			child = memory::read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) );
		}

		return 0;
	}

	// HUD que esta mostrando ESTA arma (+0x520 = handle da arma do mundo, igual
	// knives/skin_glow): no swap ha dois HUDs e o primeiro filho pode ser o da
	// arma que esta saindo.
	std::uintptr_t guns::find_hud_for_weapon( std::uintptr_t pawn, std::uint32_t handle )
	{
		constexpr std::ptrdiff_t k_world_weapon_handle{ 0x520 };
		const auto node_offset = SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash );
		const auto arms_handle = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 );
		const auto arms = arms_handle ? systems::g_entities.lookup( arms_handle ) : 0;
		const auto arms_node = arms ? memory::safe_read<std::uintptr_t>( arms + node_offset ).value_or( 0 ) : 0;
		if ( !arms_node )
		{
			return 0;
		}

		auto child = memory::safe_read<std::uintptr_t>( arms_node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) ).value_or( 0 );
		for ( auto guard = 0; child > 0x10000 && guard < 64; ++guard )
		{
			const auto owner = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
			if ( owner > 0x10000 )
			{
				const auto name = systems::g_entities.get_schema_name( owner );
				if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash
					&& memory::safe_read<std::uint32_t>( owner + k_world_weapon_handle ).value_or( 0 ) == handle )
				{
					return owner;
				}
			}
			child = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) ).value_or( 0 );
		}
		return 0;
	}

	void guns::clear_hud_icon( std::uintptr_t iv )
	{
		const auto invalidate = PATTERN( patterns::econ_item_view_invalidate_description );
		if ( iv && invalidate )
		{
			memory::call<void>( invalidate, iv );
		}
	}

	void guns::schedule_hud_clear( std::uintptr_t iv )
	{
        if (m_remote) return;
		this->clear_hud_icon( iv );
		this->m_pending_hud_iv = 0;
	}

	void guns::process_hud_clear( )
	{
		this->m_pending_hud_iv = 0;
	}


	void guns::queue_keychain( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv, int id )
	{
		const auto applied = this->m_applied_keychains.find( handle );
		const auto had = ( applied != this->m_applied_keychains.end( ) ) ? applied->second : 0;

		// nada mudou e nao ha charm: nao mexe
		if ( had == id && id == 0 )
		{
			return;
		}

		// Carencia curta: o rebuild de composite deste frame precisa terminar
		// antes de a gente reintroduzir o id, senao voltamos ao caso de o charm
		// nao entrar no material.
		this->m_pending_keychains[ handle ] = pending_keychain
		{
			weapon,
			iv,
			id,
			std::chrono::steady_clock::now( ) + std::chrono::milliseconds( 120 )
		};
	}

	void guns::process_keychains( std::uintptr_t pawn )
	{
		if ( this->m_pending_keychains.empty( ) )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto hud_weapon = m_remote ? 0 : this->find_hud_model_weapon( pawn );

		for ( auto it = this->m_pending_keychains.begin( ); it != this->m_pending_keychains.end( ); )
		{
			const auto& pending = it->second;

			if ( now < pending.due )
			{
				++it;
				continue;
			}

			// A arma pode ter sido dropada entre o enfileiramento e agora.
			if ( systems::g_entities.lookup( it->first ) != pending.weapon )
			{
				it = this->m_pending_keychains.erase( it );
				continue;
			}

			const auto applied = this->m_applied_keychains.find( it->first );
			const bool had_charm = applied != this->m_applied_keychains.end( ) && applied->second > 0;
			// Remove the old native attachment while ID is zero before installing
			// another charm/position. Reusing it can retain the previous model.
			if ( had_charm )
			{
				( void ) cosmetics::set_keychain_id( pending.item_view, 0 );
				cosmetics::add_keychain_entity( pending.weapon, pending.item_view );
			}

			const bool completed = pending.id == 0 || cosmetics::set_keychain_id( pending.item_view, pending.id );
			if ( completed )
			{
				if ( pending.id > 0 ) cosmetics::add_keychain_entity( pending.weapon, pending.item_view );
				cosmetics::invalidate_hud_keychain( hud_weapon, pending.weapon );
				this->m_applied_keychains[ it->first ] = pending.id;
			}
			else
			{
				logging::console::print( xs( "[changer] charm ID attribute missing: handle={:#x} id={}\n" ), it->first, pending.id );
			}
			it = this->m_pending_keychains.erase( it );
		}
	}

} // namespace features::changer
