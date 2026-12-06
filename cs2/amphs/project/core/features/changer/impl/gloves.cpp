#include <pch/pch.hpp>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/features/preview/material_key.hpp>
#include <core/features/changer/glove_tint.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/logging/logging.hpp>

namespace features::changer {

	namespace detail {

		constexpr std::array<std::uint16_t, 3> glove_attribute_indices{ 6, 7, 8 };
		constexpr std::array<const char*, 3> glove_attribute_names
		{
			"set item texture prefab",
			"set item texture seed",
			"set item texture wear"
		};

		// Current C_EconItemView local-attribute vector layout, mirrored from Artisan.
		constexpr std::ptrdiff_t item_view_attribute_count_offset{ 0x210 };
		constexpr std::ptrdiff_t item_view_attribute_data_offset{ 0x218 };
		constexpr std::ptrdiff_t item_attribute_stride{ 0x48 };
		constexpr std::ptrdiff_t item_attribute_definition_offset{ 0x30 };
		constexpr std::ptrdiff_t item_attribute_value_offset{ 0x34 };
		constexpr auto maximum_attribute_count{ 16384 };
		constexpr std::size_t post_data_update_index{ 10 };
		constexpr std::uint64_t faux_item_id{ 0xf000000000000010ull };

		[[nodiscard]] std::uint32_t attribute_value_bits( float value )
		{
			std::uint32_t result{};
			static_assert( sizeof( result ) == sizeof( value ) );
			std::memcpy( &result, &value, sizeof( result ) );
			return result;
		}

	} // namespace detail

	void gloves::on_frame_stage_notify( )
	{
        if (systems::g_local.is_in_cinematic()) return;
        const auto local = systems::g_local.get();
        update_player(local, settings::g_changer.skins.for_team(local.team));
    }

    void gloves::update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins)
    {
        m_remote = local.pawn != systems::g_local.get().pawn;

		// Morto: m_hPawn do controller vira o observer, mas o corpo (ragdoll / death
		// cam) e o pawn do jogador (m_hPlayerPawn). Antes isso dava reset() e a luva
		// do mundo, destruida na morte, nunca era pedida de novo = luva sumia (o
		// body group segue escondendo a padrao). A neverwin cuida do pawn do jogador
		// vivo ou morto; aqui igual: segue com o player pawn e so mantem a luva.
		if ( !m_remote && !local.is_alive && local.controller && this->m_overridden )
		{
			const auto player_pawn = systems::g_entities.lookup(
				memory::read<std::uint32_t>( local.controller + SCHEMA( "CCSPlayerController", "m_hPlayerPawn"_hash ) ) );
			if ( player_pawn && player_pawn == this->m_tracked_pawn )
			{
				this->keep_world_gloves( player_pawn, false );
				return;
			}
		}

		if ( !local.is_alive || !local.pawn || !local.controller )
		{
			this->reset( );
			return;
		}

		if ( local.team != 2 && local.team != 3 )
		{
			return;
		}

		if ( this->m_tracked_pawn != local.pawn )
		{
			this->reset( );
			this->m_tracked_pawn = local.pawn;
		}

		// Troca de lado (CT<->T) com a MESMA pawn (half-time em competitivo, jointeam
		// em modos casuais): m_tracked_pawn nao muda, mas o item_view da luva foi
		// regerado pelo jogo para o novo time. Sem este bloco o m_original carimbado
		// do time anterior sobrevive, o restore volta a luva errada e o apply novo
		// disputa com a regenera o nativa sem gatilho explicito -- a skin nao aparece.
		// Mesmo tratamento que knives::update_player da ao retorno do observe.
		const auto spawn_offset = SCHEMA( "C_CSPlayerPawnBase", "m_flLastSpawnTimeIndex"_hash );
		const auto spawn = spawn_offset > 0 ? memory::safe_read<float>( local.pawn + spawn_offset ) : std::nullopt;
		if ( this->m_life.observe( local.pawn, local.team, spawn ) )
		{
			this->m_original = {};
			this->m_original_attributes = {};
			this->m_overridden = false;
			this->m_last_custom_colors = false;
			std::fill( std::begin( this->m_last_colors ), std::end( this->m_last_colors ), 0u );
			this->m_world_gloves_requests = 0;
			this->m_world_gloves_next = {};
			this->m_force_refresh = true;
		}

		const settings::changer::applied_skin* selected_skin{ nullptr };
		const econ_item_system::item_def* selected_glove_def{ nullptr };

		for ( const auto& [def_index, skin] : skins )
		{
			const auto def = g_econ_item_system.find_def( def_index );
			if ( !def || def->category != econ_item_system::item_category::glove )
			{
				continue;
			}

			selected_skin = &skin;
			selected_glove_def = def;
			break;
		}

		const auto item_view = local.pawn + SCHEMA( "C_CSPlayerPawn", "m_EconGloves"_hash );
		if ( !selected_glove_def )
		{
			if ( this->m_overridden )
			{
				this->restore( local.pawn, item_view, local.team );
			}

			return;
		}

		if ( !this->m_original.captured && !this->capture_original( item_view ) )
		{
			return;
		}

		const auto current_def = memory::read<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
		const auto current_id = memory::read<std::uint64_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );

		const auto account=static_cast<std::uint32_t>(memory::read<std::uint64_t>(local.controller+SCHEMA("CBasePlayerController","m_steamID"_hash)));
        const auto expected_id=m_remote?synchronization::item_id(account,static_cast<std::uint16_t>(selected_glove_def->def_index)):detail::faux_item_id;
		const auto attrs_ok = current_def == static_cast< std::uint16_t >( selected_glove_def->def_index ) &&
			current_id == expected_id &&
			this->paint_attributes_match( item_view, *selected_skin );

		const auto colors_match = ( this->m_last_custom_colors == selected_skin->custom_colors )
			&& ( !selected_skin->custom_colors || std::equal( std::begin( this->m_last_colors ),
				std::end( this->m_last_colors ), std::begin( selected_skin->colors ) ) );

		// Equip no loadout regenerou o composite com o faux id (ver refresh_state.hpp):
		// um apply so, sem virar gatilho por frame (invariante do gloves).
		if ( !m_remote && this->m_overridden && loadout_refresh_due( this->m_loadout_seen ) )
		{
			logging::console::print( xs( "[changer] loadout changed: repainting gloves\n" ) );
			this->m_force_refresh = true;
		}

		// Nao incluir needs_reapply no skip: o refresh seta a flag, e no frame
		// seguinte o apply rodava de novo em loop (luva piscando sem pintar).
		if ( attrs_ok && colors_match && !this->m_life.pending( ) && !this->m_force_refresh )
		{
			if ( !m_remote && this->m_overridden )
			{
				this->keep_world_gloves( local.pawn, true );
			}
			return;
		}

        // Rebuilding every mouse sample keeps the shared material pipeline's
        // 120 ms quiet window permanently busy. Sample color-only edits at a
        // bounded cadence; ordinary item changes and respawns remain immediate.
        const auto color_only = attrs_ok && !this->m_life.pending() && !this->m_force_refresh
            && this->m_last_custom_colors && selected_skin->custom_colors;
        if (color_only && std::chrono::steady_clock::now() - this->m_last_tint_update
            < std::chrono::milliseconds{400}) return;

		// Rebuild through the existing wear-generation key on a real tint change.
		// Material-resolver output addresses are borrowed only for that call:
		// retaining them for a later repaint can overwrite recycled engine memory.

		const auto steam_id = memory::read<std::uint64_t>( local.controller + SCHEMA( "CBasePlayerController", "m_steamID"_hash ) );
		this->m_force_refresh = false;
		this->apply( local.pawn, item_view, local.team, *selected_glove_def, *selected_skin, static_cast< std::uint32_t >( steam_id ) );
	}

	bool gloves::capture_original( std::uintptr_t item_view )
	{
		if ( !this->read_paint_attributes( item_view, this->m_original_attributes ) )
		{
			return false;
		}

		this->m_original.def_index = memory::read<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) );
		this->m_original.item_id = memory::read<std::uint64_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemID"_hash ) );
		this->m_original.id_high = memory::read<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ) );
		this->m_original.id_low = memory::read<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ) );
		this->m_original.account_id = memory::read<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ) );
		this->m_original.restore_custom_material = memory::read<bool>( item_view + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ) );
		this->m_original.initialized = memory::read<bool>( item_view + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ) );
		this->m_original.disallow_soc = memory::read<bool>( item_view + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ) );
		this->m_original.captured = true;
		return true;
	}

	bool gloves::read_paint_attributes( std::uintptr_t item_view, std::array<attribute_state, 3>& attributes ) const
	{
		attributes = {};

		const auto count = memory::read<int>( item_view + detail::item_view_attribute_count_offset );
		if ( count < 0 || count > detail::maximum_attribute_count )
		{
			return false;
		}

		const auto data = memory::read<std::uintptr_t>( item_view + detail::item_view_attribute_data_offset );
		if ( count && !data )
		{
			return false;
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto attribute = data + static_cast< std::ptrdiff_t >( i ) * detail::item_attribute_stride;
			const auto definition = memory::read<std::uint16_t>( attribute + detail::item_attribute_definition_offset );

			for ( std::size_t slot = 0; slot < detail::glove_attribute_indices.size( ); ++slot )
			{
				if ( definition == detail::glove_attribute_indices[ slot ] && !attributes[ slot ].present )
				{
					attributes[ slot ].value = memory::read<float>( attribute + detail::item_attribute_value_offset );
					attributes[ slot ].present = true;
					break;
				}
			}
		}

		return true;
	}

	bool gloves::restore_paint_attributes( std::uintptr_t item_view ) const
	{
		const auto set_attribute = PATTERN( patterns::econ_item_view_set_attribute );
		const auto remove_attribute = PATTERN( patterns::econ_item_view_remove_attribute );
		if ( !set_attribute || !remove_attribute )
		{
			return false;
		}

		for ( std::size_t slot = 0; slot < detail::glove_attribute_indices.size( ); ++slot )
		{
			if ( this->m_original_attributes[ slot ].present )
			{
				memory::call<void>( set_attribute, item_view, detail::glove_attribute_names[ slot ], this->m_original_attributes[ slot ].value );
			}
			else
			{
				memory::call<void>( remove_attribute, item_view, static_cast< int >( detail::glove_attribute_indices[ slot ] ) );
			}
		}

		return true;
	}

	bool gloves::paint_attributes_match( std::uintptr_t item_view, const settings::changer::applied_skin& skin ) const
	{
		std::array<attribute_state, 3> attributes{};
		if ( !this->read_paint_attributes( item_view, attributes ) )
		{
			return false;
		}

		const std::array expected
		{
			static_cast< float >( skin.paint_kit_id ),
			static_cast< float >( skin.seed ),
			this->effective_wear( skin )
		};

		for ( std::size_t slot = 0; slot < expected.size( ); ++slot )
		{
			if ( !attributes[ slot ].present ||
				detail::attribute_value_bits( attributes[ slot ].value ) != detail::attribute_value_bits( expected[ slot ] ) )
			{
				return false;
			}
		}

		return true;
	}

	void gloves::apply( std::uintptr_t pawn, std::uintptr_t item_view, int team, const econ_item_system::item_def& def, const settings::changer::applied_skin& skin, std::uint32_t account_id )
	{
        const auto id=m_remote?synchronization::item_id(account_id,static_cast<std::uint16_t>(def.def_index)):detail::faux_item_id;
		const auto set_attribute = PATTERN( patterns::econ_item_view_set_attribute );
		if ( !set_attribute )
		{
			return;
		}

		memory::write<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ), static_cast< std::uint16_t >( def.def_index ) );
		memory::write<std::uint64_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), id );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), static_cast< std::uint32_t >( id >> 32 ) );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), static_cast< std::uint32_t >( id ) );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), account_id );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ), true );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), true );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), true );

		if ( skin.custom_colors )
		{
			this->bump_tint_generation( );
			const auto palette=paintkit_colors::glove_palette_for(skin.paint_kit_id,skin.colors,settings::changer::applied_skin::k_max_colors);
			g_glove_tints.publish(this->effective_wear(skin),palette.color,palette.mask);
		}

		// Definitions 6/7/8 are semantic floats; bit-casting the paint kit makes the composite invalid.
		memory::call<void>( set_attribute, item_view, detail::glove_attribute_names[ 0 ], static_cast< float >( skin.paint_kit_id ) );
		memory::call<void>( set_attribute, item_view, detail::glove_attribute_names[ 1 ], static_cast< float >( skin.seed ) );
		memory::call<void>( set_attribute, item_view, detail::glove_attribute_names[ 2 ], this->effective_wear( skin ) );

		this->m_last_custom_colors = skin.custom_colors;
		std::copy( std::begin( skin.colors ), std::end( skin.colors ), std::begin( this->m_last_colors ) );

		mark_update_pending( update_source::gloves );
		this->m_last_tint_update = std::chrono::steady_clock::now();
		this->m_overridden = true;
		this->refresh( pawn, item_view, team );
		this->m_life.acknowledge( );
	}

	void gloves::restore( std::uintptr_t pawn, std::uintptr_t item_view, int team )
	{
		if ( !this->m_original.captured || !this->restore_paint_attributes( item_view ) )
		{
			return;
		}

		memory::write<std::uint16_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ), this->m_original.def_index );
		memory::write<std::uint64_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemID"_hash ), this->m_original.item_id );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDHigh"_hash ), this->m_original.id_high );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iItemIDLow"_hash ), this->m_original.id_low );
		memory::write<std::uint32_t>( item_view + SCHEMA( "C_EconItemView", "m_iAccountID"_hash ), this->m_original.account_id );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bRestoreCustomMaterialAfterPrecache"_hash ), this->m_original.restore_custom_material );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bInitialized"_hash ), this->m_original.initialized );
		memory::write<bool>( item_view + SCHEMA( "C_EconItemView", "m_bDisallowSOC"_hash ), this->m_original.disallow_soc );

		this->refresh( pawn, item_view, team );
		this->m_original = {};
		this->m_original_attributes = {};
		this->m_last_custom_colors = false;
		std::fill( std::begin( this->m_last_colors ), std::end( this->m_last_colors ), 0u );
		this->m_overridden = false;
	}

	void gloves::refresh( std::uintptr_t pawn, std::uintptr_t item_view, int team ) const
	{
		const auto invalidate = PATTERN( patterns::econ_item_view_invalidate_description );
		if ( invalidate )
		{
			memory::call<void>( invalidate, item_view );
		}

		memory::write<bool>( pawn + SCHEMA( "C_CSPlayerPawn", "m_bNeedToReApplyGloves"_hash ), true );
		memory::call_vfunc<void>( pawn, detail::post_data_update_index, 1 );

		const auto set_bodygroup = PATTERN( patterns::set_bodygroup );
		if ( set_bodygroup && !m_remote )
		{
			memory::call<void>( set_bodygroup, pawn, 0, 1u );
			memory::call<void>( set_bodygroup, pawn, team == 2 ? 0 : 1, 1u );
		}
	}

	void gloves::keep_world_gloves( std::uintptr_t pawn, bool alive )
	{
		const auto reapply_offset = SCHEMA( "C_CSPlayerPawn", "m_bNeedToReApplyGloves"_hash );
		auto spray_offset = SCHEMA( "C_CSPlayerPawn", "m_flNextSprayDecalTime"_hash );
		if ( !spray_offset )
		{
			spray_offset = SCHEMA( "C_CSPlayerPawnBase", "m_flNextSprayDecalTime"_hash );
		}
		if ( !pawn || !reapply_offset || !spray_offset )
		{
			return;
		}

		// handle da luva do mundo (C_WorldModelGloves): campo fora do schema, 8 bytes
		// depois de m_flNextSprayDecalTime (neverwin resolve igual)
		const auto handle = memory::safe_read<std::uint32_t>( pawn + spray_offset + 8 ).value_or( 0xFFFFFFFFu );
		const auto flag = memory::safe_read<bool>( pawn + reapply_offset ).value_or( false );
		const auto spawned = handle != 0xFFFFFFFFu && handle != 0 && systems::g_entities.lookup( handle ) != 0;

		if ( handle != this->m_world_gloves_logged || static_cast< int >( flag ) != this->m_world_gloves_logged_flag
			|| static_cast< int >( alive ) != this->m_world_gloves_logged_alive )
		{
			this->m_world_gloves_logged = handle;
			this->m_world_gloves_logged_flag = flag;
			this->m_world_gloves_logged_alive = alive;
			logging::console::print( xs( "[changer] gloves state alive={} world gloves={:#x} spawned={} reapply flag={} requests={}\n" ),
				alive, handle, spawned, flag, this->m_world_gloves_requests );
		}

		if ( spawned )
		{
			this->m_world_gloves_requests = 0;
			return;
		}

		// Morto o ClientThink pode nao consumir a flag (neverwin loga esse caso):
		// pede igual ao refresh() (flag + PostDataUpdate), sem body group nem
		// invalidate. 500 ms entre pedidos, teto de 10 por vida/troca.
		const auto now = std::chrono::steady_clock::now( );
		if ( this->m_world_gloves_requests >= 10 || now < this->m_world_gloves_next )
		{
			return;
		}

		++this->m_world_gloves_requests;
		this->m_world_gloves_next = now + std::chrono::milliseconds( 500 );
		memory::write<bool>( pawn + reapply_offset, true );
		memory::call_vfunc<void>( pawn, detail::post_data_update_index, 1 );
		logging::console::print( xs( "[changer] gloves world model missing -> reapply #{} alive={}\n" ), this->m_world_gloves_requests, alive );
	}

	void gloves::reset( )
	{
		this->m_world_gloves_requests = 0;
		this->m_world_gloves_next = {};
		this->m_last_tint_update = {};
		this->m_life.reset( );
		this->m_original = {};
		this->m_original_attributes = {};
		this->m_last_custom_colors = false;
		std::fill( std::begin( this->m_last_colors ), std::end( this->m_last_colors ), 0u );
		this->m_tracked_pawn = 0;
		this->m_overridden = false;
		// m_tint_generation fica: o cache de composite sobrevive
		// ao reset, e reusar um epsilon antigo pegaria material com tint velho.
	}

	// Epsilon so participa com custom_colors ON; OFF usa o wear exato, que so
	// aparece em materiais gerados sem tint (nunca colide com material tintado).
	float gloves::effective_wear( const settings::changer::applied_skin& skin ) const
	{
		return skin.custom_colors ? preview::material_key_wear(skin.wear,this->m_tint_generation) : skin.wear;
	}

	void gloves::bump_tint_generation( )
	{
		// Share the generation counter with previews so equal saved wear cannot
		// associate a preview palette with the equipped glove. Bounded at wear=1.
		this->m_tint_generation = preview::next_material_generation();
	}

} // namespace features::changer
