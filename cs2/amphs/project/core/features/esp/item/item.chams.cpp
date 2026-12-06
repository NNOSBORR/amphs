#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "../primitive_buffer.hpp"
#include <core/features/preview/preview.hpp>
#include <core/features/preview/uv_scan.hpp>

namespace features::esp::item {

	namespace {
		// Escritos pelo menu (thread de render), lidos no generate_primitives.
		std::atomic_int g_preview_group{ -1 };
		std::atomic_int g_preview_layer{ 1 };
	}

	void chams::set_preview_group( int group, int layer )
	{
		g_preview_layer.store( layer, std::memory_order_release );
		g_preview_group.store( group, std::memory_order_release );
	}

	bool chams::on_generate_primitives( std::uintptr_t owner_entity, std::uint32_t owner_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view )
	{
		// ── leitura da superficie pra pintura 3D (features::preview::uv_scan) ──
		// Enquanto o menu le a arma do preview, ela sai com o material de listras do
		// passo atual em vez da skin. So a arma do NOSSO painel, e so nesses frames.
		if ( owner_entity )
		{
			if ( const auto scan = features::preview::uv_scan::hook_material( ); scan && owner_entity == features::preview::preview_weapon_entity( ) )
			{
				const auto before = detail::read_primitive_buffer( primitive_buffer );
				const auto prev_count = before ? before->count( ) : -1;
				original_fn( a1, scene_object, scene_view, primitive_buffer );
				const auto after = detail::read_primitive_buffer( primitive_buffer );
				const auto new_count = after ? after->count( ) : -1;
				if ( after && prev_count >= 0 && prev_count < new_count )
				{
					for ( auto i = prev_count; i < new_count; ++i )
					{
						detail::replace_primitive( after->at( i ), scan, xdraw::color{ 255, 255, 255, 255 } );
					}
				}
				return true;
			}
		}

		// Visible/invisible layers are independent; no hidden master gate.
		const auto& chams_cfg = settings::g_esp.m_item.m_chams;

		// ── arma do card PREVIEW (visuals > world esp > items) ──
		// Casa por ponteiro com as entidades dos NOSSOS paineis (a classe e a
		// real da arma, C_DEagle etc.): arma do mapa, do inventario ou do menu
		// principal nunca bate. Painel 0 = camada invisivel, 1 = visivel.
		if ( const auto group = g_preview_group.load( std::memory_order_acquire );
			group >= 0 && group < static_cast< int >( settings::esp::item::k_group_count ) && owner_entity )
		{
			auto side = features::preview::weapon_comparison_side( owner_entity );
			if ( side < 0 && owner_entity == features::preview::preview_weapon_entity( ) )
			{
				side = g_preview_layer.load( std::memory_order_acquire ) == 0 ? 0 : 1;
			}

			if ( side >= 0 )
			{
				const auto& cfg = chams_cfg.get_group( static_cast< std::uint32_t >( group ) );
				const bool hidden = side == 0;
				const auto& layer = hidden ? cfg.secondary : cfg.primary;
				if ( !layer.enabled.value )
				{
					// camada desligada: arma original, mesmo que o grupo do mapa
					// (classe real) tenha chams ligado
					return false;
				}

				this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view, layer.color,
					hidden ? settings::esp::to_occluded_cham( layer.material.value ) : settings::esp::to_visible_cham( layer.material.value ) );
				return true;
			}
		}

		const auto group_id = this->get_item_group( owner_hash );
		if ( group_id == UINT32_MAX )
		{
			return false;
		}

		const auto owner_handle = memory::read<std::uint32_t>( owner_entity + SCHEMA( "C_BaseEntity", "m_hOwnerEntity"_hash ) );
		if ( owner_handle && owner_handle != 0xffffffff )
		{
			return false;
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( owner_entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( game_scene_node )
		{
			const auto parent_node = memory::read<std::uintptr_t>( game_scene_node + SCHEMA( "CGameSceneNode", "m_pParent"_hash ) );
			if ( parent_node )
			{
				return false;
			}
		}

		// Same prepass-bit handling as player chams: cleared while active (per-pixel),
		// restored when the group toggles off.
		const auto set_prepass_bit = [ & ]( bool enable )
			{
				const auto flags = memory::safe_read<std::uint8_t>( scene_object + 0x78 );
				if ( !flags )
				{
					return;
				}

				const auto updated = enable
					? static_cast<std::uint8_t>( *flags | ( 1u << 3 ) )
					: static_cast<std::uint8_t>( *flags & ~( 1u << 3 ) );

				if ( updated != *flags )
				{
					(void) memory::safe_write<std::uint8_t>( scene_object + 0x78, updated );
				}
			};

		const auto& cfg = chams_cfg.get_group( group_id );
		if ( !cfg.primary.enabled.value && !cfg.secondary.enabled.value )
		{
			set_prepass_bit( true );
			return false;
		}

		set_prepass_bit( false );

		if ( cfg.secondary.enabled.value )
		{
			this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view, cfg.secondary.color, settings::esp::to_occluded_cham( cfg.secondary.material.value ) );
		}

		if ( cfg.primary.enabled.value )
		{
			this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view, cfg.primary.color, settings::esp::to_visible_cham( cfg.primary.material.value ) );
		}
		else
		{
			// Preserve the normal visible item over the ignore-z pass.
			original_fn( a1, scene_object, scene_view, primitive_buffer );
		}

		return true;
	}

	void chams::apply_layer( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id )
	{
		const auto before = detail::read_primitive_buffer( primitive_buffer );
		const auto prev_count = before ? before->count() : -1;

		original_fn( a1, scene_object, scene_view, primitive_buffer );

		const auto after = detail::read_primitive_buffer( primitive_buffer );
		const auto new_count = after ? after->count() : -1;
		if ( !after || prev_count < 0 || prev_count >= new_count )
		{
			return;
		}

		const auto material = systems::materials::find_colored(material_id, color, scene_object);
		if ( !material )
		{
			return;
		}

		for ( auto i = prev_count; i < new_count; ++i )
		{
			detail::replace_primitive( after->at( i ), material, color );
		}
	}

	std::uint32_t chams::get_item_group( std::uint32_t schema_hash )
	{
		switch ( schema_hash )
		{
		case "C_DEagle"_hash:
		case "C_WeaponElite"_hash:
		case "C_WeaponFiveSeven"_hash:
		case "C_WeaponGlock"_hash:
		case "C_WeaponHKP2000"_hash:
		case "C_WeaponUSPSilencer"_hash:
		case "C_WeaponP250"_hash:
		case "C_WeaponCZ75a"_hash:
		case "C_WeaponTec9"_hash:
		case "C_WeaponRevolver"_hash:
			return 0;

		case "C_WeaponMAC10"_hash:
		case "C_WeaponMP5SD"_hash:
		case "C_WeaponMP7"_hash:
		case "C_WeaponMP9"_hash:
		case "C_WeaponBizon"_hash:
		case "C_WeaponP90"_hash:
		case "C_WeaponUMP45"_hash:
			return 1;

		case "C_AK47"_hash:
		case "C_WeaponM4A1"_hash:
		case "C_WeaponM4A1Silencer"_hash:
		case "C_WeaponAug"_hash:
		case "C_WeaponFamas"_hash:
		case "C_WeaponGalilAR"_hash:
		case "C_WeaponSG556"_hash:
			return 2;

		case "C_WeaponNOVA"_hash:
		case "C_WeaponSawedoff"_hash:
		case "C_WeaponXM1014"_hash:
		case "C_WeaponMag7"_hash:
			return 3;

		case "C_WeaponAWP"_hash:
		case "C_WeaponG3SG1"_hash:
		case "C_WeaponSCAR20"_hash:
		case "C_WeaponSSG08"_hash:
		case "C_WeaponM249"_hash:
		case "C_WeaponNegev"_hash:
			return 4;

		case "C_HEGrenade"_hash:
		case "C_Flashbang"_hash:
		case "C_SmokeGrenade"_hash:
		case "C_MolotovGrenade"_hash:
		case "C_IncendiaryGrenade"_hash:
		case "C_DecoyGrenade"_hash:
		case "C_C4"_hash:
		case "C_WeaponTaser"_hash:
		case "C_Item_Healthshot"_hash:
		case "C_Knife"_hash:
			return 5;

		default:
			return UINT32_MAX;
		}
	}

} // namespace features::esp::item
