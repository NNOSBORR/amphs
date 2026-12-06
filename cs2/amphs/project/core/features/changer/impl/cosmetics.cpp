#include <pch/pch.hpp>
#include <core/features/changer/cosmetic_match.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/changer/changer.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/sticker_markup.hpp>
#include <protection/game_addresses.hpp>

namespace features::changer::cosmetics {

	namespace detail {

		// Mesmo layout de lista de atributos ja usado pelo gloves.cpp.
		constexpr std::ptrdiff_t item_view_attribute_count_offset{ 0x210 };
		constexpr std::ptrdiff_t item_view_attribute_data_offset{ 0x218 };
		constexpr std::ptrdiff_t item_attribute_stride{ 0x48 };
		constexpr std::ptrdiff_t item_attribute_definition_offset{ 0x30 };
		constexpr std::ptrdiff_t item_attribute_value_offset{ 0x34 };
		constexpr auto maximum_attribute_count{ 4096 };

		// Definition indices do econ schema.
		constexpr std::uint16_t attr_sticker_slot_0_id{ 113 };
		constexpr std::uint16_t attr_sticker_slot_stride{ 4 };
		constexpr std::uint16_t attr_sticker_slot_0_offset_x{ 278 };
		constexpr std::uint16_t attr_sticker_offset_stride{ 2 };
		constexpr std::uint16_t attr_sticker_slot_0_schema{ 290 };

		constexpr std::uint16_t attr_keychain_id{ 299 };
		constexpr std::uint16_t attr_keychain_offset_x{ 300 };
		constexpr std::uint16_t attr_keychain_offset_y{ 301 };
		constexpr std::uint16_t attr_keychain_offset_z{ 302 };
		constexpr std::uint16_t attr_keychain_seed{ 306 };

		[[nodiscard]] inline float as_bits( int value )
		{
			return std::bit_cast< float >( value );
		}

		[[nodiscard]] inline std::uint32_t value_bits( float value )
		{
			return std::bit_cast< std::uint32_t >( value );
		}

		// O nome do atributo e montado num buffer proprio: o jogo resolve o
		// definition index pelo nome, e as strings da client.dll sao os templates
		// "sticker slot %d <campo>" / "keychain slot %d <campo>".
		struct name_buffer
		{
			char data[ 48 ]{};

			[[nodiscard]] const char* sticker( std::size_t slot, const char* field )
			{
				std::snprintf( this->data, sizeof( this->data ), "sticker slot %d %s", static_cast< int >( slot ), field );
				return this->data;
			}

			[[nodiscard]] const char* keychain( const char* field )
			{
				std::snprintf( this->data, sizeof( this->data ), "keychain slot 0 %s", field );
				return this->data;
			}
		};

		// Um atributo desejado: (definition index, BITS do valor). Guardar bits e
		// nao float poe int e float no mesmo caminho de comparacao.
		struct desired_attribute
		{
			std::uint16_t definition{};
			std::uint32_t bits{};
			const char* field{};
			int slot{ -1 };   // >= 0 = sticker, -1 = chaveiro
		};

		using desired_list = std::vector<desired_attribute>;

		// Arma do item view (0 = ilegivel): escolhe a referencia de posicao dos adesivos.
		[[nodiscard]] inline std::int16_t def_of( std::uintptr_t item_view )
		{
			return item_view ? static_cast< std::int16_t >( memory::safe_read<std::uint16_t>(
				item_view + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 ) ) : std::int16_t{};
		}

		inline void collect( const settings::changer::applied_skin& skin, desired_list& out, attribute_scope scope, std::int16_t def = 0 )
		{
			out.clear( );
			out.reserve( settings::changer::k_sticker_slots * 7 + 10 );

			// A live weapon with local attachments also needs its paint in this
			// attribute list. Fallback fields alone do not describe that material.
			// Preview items already have factory-owned paint (including tint wear).
			if ( scope == attribute_scope::live_weapon )
			{
				if ( skin.paint_kit_id > 0 )
				{
					out.push_back( { 6, value_bits( static_cast<float>( skin.paint_kit_id ) ), "set item texture prefab", -2 } );
					out.push_back( { 7, value_bits( static_cast<float>( std::max( skin.seed, 0 ) ) ), "set item texture seed", -2 } );
					out.push_back( { 8, value_bits( skin.wear ), "set item texture wear", -2 } );
				}
				if ( skin.stattrak )
				{
					out.push_back( { 80, 0, "kill eater", -2 } );
					out.push_back( { 81, 0, "kill eater score type", -2 } );
				}
			}

			for ( std::size_t slot{}; slot < skin.stickers.size( ); ++slot )
			{
				const auto& sticker = skin.stickers[ slot ];
				if ( !sticker.active( ) )
				{
					continue;
				}

				// Imagem do usuario: o atributo leva o adesivo PORTADOR (a textura
				// dele ja trocada pela nossa). 0 = ainda nao esta pronta: o slot fica
				// de fora e entra quando sticker_images::generation( ) mudar.
				const auto kit = sticker_images::resolve_kit( sticker.kit );
				if ( kit <= 0 )
				{
					continue;
				}

				const auto base = static_cast< std::uint16_t >(
					attr_sticker_slot_0_id + static_cast< std::uint16_t >( slot ) * attr_sticker_slot_stride );

				const auto slot_index = static_cast< int >( slot );

				out.push_back( { base, value_bits( as_bits( kit ) ), "id", slot_index } );
				out.push_back( { static_cast< std::uint16_t >( base + 1 ),
					value_bits( std::clamp( sticker.wear, 0.0f, 1.0f ) ), "wear", slot_index } );
				out.push_back( { static_cast< std::uint16_t >( base + 2 ),
					value_bits( std::clamp( sticker.scale, 0.1f, 5.0f ) ), "scale", slot_index } );
				out.push_back( { static_cast< std::uint16_t >( base + 3 ),
					value_bits( std::clamp( sticker.rotation, -180.0f, 180.0f ) ), "rotation", slot_index } );

				// O par (offset x/y + schema) liga o FREE PLACEMENT do CS2. Sem ele
				// o jogo usa o layout padrao do kit — e nesse layout escala e
				// rotacao sao ignoradas, que era a queixa de "a escala nao
				// funciona". Por isso o gatilho nao e so "moveu": qualquer desvio
				// do padrao (escala != 1, rotacao != 0 ou offset != 0) entra em
				// free placement.
				//
				// Continua NAO entrando quando esta tudo no padrao: mandar 0/0
				// com escala 1 trocaria o layout do kit sem o usuario ter pedido.
				//
				// schema = Index do StickerMarkup do modelo a que o offset se refere
				// (sticker_markup.hpp). Slot sem marcacao propria nesta arma/malha (o
				// 5o na AK, na Deagle legacy...) NAO pode ficar no padrao: o jogo
				// procuraria a marcacao de mesmo numero, nao acharia e desenharia o
				// adesivo com offset/escala zerados. Entra em free placement apontando
				// pra uma marcacao que existe.
				const auto schema = def > 0 ? sticker_markup::reference_index( def, skin.paint_kit_id, slot_index ) : slot_index;
				const auto custom_placement = sticker.has_offset( )
					|| std::fabs( sticker.scale - 1.0f ) > 0.001f
					|| std::fabs( sticker.rotation ) > 0.001f
					|| schema != slot_index;

				if ( !custom_placement )
				{
					continue;
				}

				const auto offset_x = static_cast< std::uint16_t >(
					attr_sticker_slot_0_offset_x + static_cast< std::uint16_t >( slot ) * attr_sticker_offset_stride );

				const auto clamped_x = std::clamp( sticker.offset_x,
					settings::changer::applied_sticker::k_min_offset,
					settings::changer::applied_sticker::k_max_offset );

				const auto clamped_y = std::clamp( sticker.offset_y,
					settings::changer::applied_sticker::k_min_offset,
					settings::changer::applied_sticker::k_max_offset );

				out.push_back( { offset_x, value_bits( clamped_x ), "offset x", slot_index } );
				out.push_back( { static_cast< std::uint16_t >( offset_x + 1 ), value_bits( clamped_y ), "offset y", slot_index } );
				// Native placement offsets are relative to the StickerMarkup this
				// attribute names (the slot's own whenever the model has it).
				out.push_back( { static_cast< std::uint16_t >( attr_sticker_slot_0_schema + slot ),
					value_bits( as_bits( schema ) ), "schema", slot_index } );
			}

			if ( scope == attribute_scope::preview_stickers || !skin.keychain.active( ) )
			{
				return;
			}

			out.push_back( { attr_keychain_id, value_bits( as_bits( skin.keychain.id ) ), "id", -1 } );
			out.push_back( { attr_keychain_offset_x, value_bits( skin.keychain.offset_x ), "offset x", -1 } );
			out.push_back( { attr_keychain_offset_y, value_bits( skin.keychain.offset_y ), "offset y", -1 } );
			out.push_back( { attr_keychain_offset_z, value_bits( skin.keychain.offset_z ), "offset z", -1 } );
			out.push_back( { attr_keychain_seed, value_bits( as_bits( std::clamp( skin.keychain.seed, 0, 100000 ) ) ), "seed", -1 } );
		}

		// Todo definition index que ESTE modulo administra. O que estiver aqui e
		// nao estiver na lista desejada sai do item view.
		[[nodiscard]] inline bool owned_definition( std::uint16_t definition, attribute_scope scope = attribute_scope::attachments )
		{
			constexpr auto sticker_base_end = static_cast< std::uint16_t >(
				attr_sticker_slot_0_id + settings::changer::k_sticker_slots * attr_sticker_slot_stride );
			constexpr auto sticker_offset_end = static_cast< std::uint16_t >(
				attr_sticker_slot_0_offset_x + settings::changer::k_sticker_slots * attr_sticker_offset_stride );
			constexpr auto sticker_schema_end = static_cast< std::uint16_t >(
				attr_sticker_slot_0_schema + settings::changer::k_sticker_slots );

			return ( definition >= attr_sticker_slot_0_id && definition < sticker_base_end )
				|| ( definition >= attr_sticker_slot_0_offset_x && definition < sticker_offset_end )
				|| ( definition >= attr_sticker_slot_0_schema && definition < sticker_schema_end )
				|| ( scope != attribute_scope::preview_stickers && ((definition >= attr_keychain_id && definition <= attr_keychain_offset_z) || definition == attr_keychain_seed) )
				|| ( scope == attribute_scope::live_weapon && ( ( definition >= 6 && definition <= 8 ) || definition == 80 || definition == 81 ) );
		}

		// Le a lista viva. Retorna false quando o item view nao tem lista valida —
		// ponteiro mapeado com count absurdo e o shape classico de item morto.
		[[nodiscard]] inline bool read_attributes( std::uintptr_t item_view, std::unordered_map<std::uint16_t, std::uint32_t>& out )
		{
			out.clear( );

			if ( !item_view )
			{
				return false;
			}

			const auto count = memory::safe_read<int>( item_view + item_view_attribute_count_offset );
			if ( !count.has_value( ) || *count < 0 || *count > maximum_attribute_count )
			{
				return false;
			}

			if ( *count == 0 )
			{
				return true;
			}

			const auto data = memory::safe_read<std::uintptr_t>( item_view + item_view_attribute_data_offset );
			if ( !data.has_value( ) || !*data )
			{
				return false;
			}

			for ( auto i = 0; i < *count; ++i )
			{
				const auto attribute = *data + static_cast< std::ptrdiff_t >( i ) * item_attribute_stride;

				const auto definition = memory::safe_read<std::uint16_t>( attribute + item_attribute_definition_offset );
				const auto value = memory::safe_read<std::uint32_t>( attribute + item_attribute_value_offset );

				if ( !definition.has_value( ) || !value.has_value( ) )
				{
					return false;
				}

				out.emplace( *definition, *value );
			}

			return true;
		}

		// Reescreve os BITS crus direto na lista. O setter do jogo grava o float
		// que passamos, entao o bit_cast ja chegaria intacto — mas a lista e a
		// unica fonte de verdade, e este passo garante o valor exato mesmo se o
		// setter mudar de comportamento num update.
		[[nodiscard]] inline bool force_bits( std::uintptr_t item_view, std::uint16_t definition, std::uint32_t bits )
		{
			const auto count = memory::safe_read<int>( item_view + item_view_attribute_count_offset );
			if ( !count.has_value( ) || *count <= 0 || *count > maximum_attribute_count )
			{
				return false;
			}

			const auto data = memory::safe_read<std::uintptr_t>( item_view + item_view_attribute_data_offset );
			if ( !data.has_value( ) || !*data )
			{
				return false;
			}

			for ( auto i = 0; i < *count; ++i )
			{
				const auto attribute = *data + static_cast< std::ptrdiff_t >( i ) * item_attribute_stride;
				const auto current = memory::safe_read<std::uint16_t>( attribute + item_attribute_definition_offset );

				if ( current.has_value( ) && *current == definition )
				{
					return memory::safe_write<std::uint32_t>( attribute + item_attribute_value_offset, bits );
				}
			}
			return false;
		}

		// so FSN (escopo live_weapon) toca isto
		inline std::unordered_set<std::uintptr_t> paint_attr_logged{};

	} // namespace detail

    bool capture(std::uintptr_t item_view, saved_attributes& out) {
        std::unordered_map<std::uint16_t, std::uint32_t> live;
        if (!detail::read_attributes(item_view, live)) return false;
        settings::changer::applied_skin all;
        all.paint_kit_id = 1; all.stattrak = true;
        all.keychain.enabled = true; all.keychain.id = 1;
        for (auto& st : all.stickers) { st.enabled = true; st.kit = 1; st.offset_x = .1f; }
        detail::desired_list names;
        detail::collect(all, names, attribute_scope::live_weapon);
        out.clear();
        detail::name_buffer buffer;
        for (const auto& entry : names) {
            const auto it = live.find(entry.definition);
            if (it == live.end()) continue;
            const auto* name = entry.slot == -2 ? entry.field : entry.slot >= 0
                ? buffer.sticker(entry.slot, entry.field) : buffer.keychain(entry.field);
            out.emplace_back(name, it->second);
        }
        return true;
    }

    bool restore(std::uintptr_t item_view, const saved_attributes& attributes) {
        const auto set = PATTERN(patterns::econ_item_view_set_attribute);
        const auto remove = PATTERN(patterns::econ_item_view_remove_attribute);
        std::unordered_map<std::uint16_t, std::uint32_t> live;
        if (!set || !remove || !detail::read_attributes(item_view, live)) return false;
        for (const auto& [def, bits] : live)
            if (detail::owned_definition(def, attribute_scope::live_weapon))
                memory::call<void>(remove, item_view, static_cast<int>(def));
        for (const auto& [name, bits] : attributes)
            memory::call<void>(set, item_view, name.c_str(), std::bit_cast<float>(bits));
        return true;
    }

	std::vector<std::pair<int, std::uint32_t>> inventory_attributes(const settings::changer::applied_skin& skin, std::int16_t def)
	{
		detail::desired_list desired;
		detail::collect(skin, desired, attribute_scope::live_weapon, def);
		std::vector<std::pair<int, std::uint32_t>> result;
		result.reserve(desired.size());
		for (const auto& value : desired) result.emplace_back(value.definition, value.bits);
		return result;
	}

	void apply( std::uintptr_t item_view, const settings::changer::applied_skin& skin, attribute_scope scope )
	{
		const auto set_attribute = PATTERN( patterns::econ_item_view_set_attribute );
		const auto remove_attribute = PATTERN( patterns::econ_item_view_remove_attribute );

		if ( !item_view || !set_attribute || !remove_attribute )
		{
			return;
		}

		detail::desired_list desired{};
		detail::collect( skin, desired, scope, detail::def_of( item_view ) );

		std::unordered_map<std::uint16_t, std::uint32_t> live{};
		if ( !detail::read_attributes( item_view, live ) )
		{
			return;
		}

		// 1) tira o que sobrou de uma configuracao anterior
		for ( const auto& [definition, bits] : live )
		{
			if ( !detail::owned_definition( definition, scope ) )
			{
				continue;
			}

			const auto still_wanted = std::any_of( desired.begin( ), desired.end( ),
				[definition]( const detail::desired_attribute& entry ) { return entry.definition == definition; } );

			if ( !still_wanted )
			{
				memory::call<void>( remove_attribute, item_view, static_cast< int >( definition ) );
			}
		}

		// 2) escreve o desejado
		detail::name_buffer buffer{};
		for ( const auto& entry : desired )
		{
			const auto* name = entry.slot == -2 ? entry.field : ( entry.slot >= 0 )
				? buffer.sticker( static_cast< std::size_t >( entry.slot ), entry.field )
				: buffer.keychain( entry.field );

			memory::call<void>( set_attribute, item_view, name, std::bit_cast< float >( entry.bits ) );
			const auto forced = detail::force_bits( item_view, entry.definition, entry.bits );

			// Paint (6/7/8) que nao entrou na lista = o rebuild monta o material sem
			// o kit e a arma fica default. Loga uma vez por item view.
			if ( !forced && entry.definition >= 6 && entry.definition <= 8 )
			{
				auto& logged = detail::paint_attr_logged;
				if ( logged.size( ) > 256 ) logged.clear( );
				if ( logged.insert( item_view ).second )
				{
					logging::console::print( "[changer] paint attr missing after set_attribute iv={:#x} def={} count={}\n",
						item_view, entry.definition, attribute_count( item_view ) );
				}
			}
		}
	}

	int attribute_count( std::uintptr_t item_view )
	{
		const auto count = item_view ? memory::safe_read<int>( item_view + detail::item_view_attribute_count_offset ) : std::nullopt;
		return count.has_value( ) && *count >= 0 && *count <= detail::maximum_attribute_count ? *count : -1;
	}

	void clear( std::uintptr_t item_view )
	{
		const auto remove_attribute = PATTERN( patterns::econ_item_view_remove_attribute );
		if ( !item_view || !remove_attribute )
		{
			return;
		}

		std::unordered_map<std::uint16_t, std::uint32_t> live{};
		if ( !detail::read_attributes( item_view, live ) )
		{
			return;
		}

		for ( const auto& [definition, bits] : live )
		{
			if ( detail::owned_definition( definition ) )
			{
				memory::call<void>( remove_attribute, item_view, static_cast< int >( definition ) );
			}
		}
	}

	bool has_free_placement( std::uintptr_t item_view )
	{
		std::unordered_map<std::uint16_t, std::uint32_t> live{};
		if ( !item_view || !detail::read_attributes( item_view, live ) )
		{
			return false;
		}

		constexpr auto offset_end = static_cast< std::uint16_t >(
			detail::attr_sticker_slot_0_offset_x + settings::changer::k_sticker_slots * detail::attr_sticker_offset_stride );
		constexpr auto schema_end = static_cast< std::uint16_t >( detail::attr_sticker_slot_0_schema + settings::changer::k_sticker_slots );
		constexpr auto base_end = static_cast< std::uint16_t >(
			detail::attr_sticker_slot_0_id + settings::changer::k_sticker_slots * detail::attr_sticker_slot_stride );

		for ( const auto& [ definition, bits ] : live )
		{
			if ( ( definition >= detail::attr_sticker_slot_0_offset_x && definition < offset_end )
				|| ( definition >= detail::attr_sticker_slot_0_schema && definition < schema_end ) )
			{
				return true;
			}
			// rotacao (campo 3 de cada slot) tambem so entra com deslocamento ligado
			if ( definition >= detail::attr_sticker_slot_0_id && definition < base_end
				&& ( definition - detail::attr_sticker_slot_0_id ) % detail::attr_sticker_slot_stride == 3 && bits != 0 )
			{
				return true;
			}
		}
		return false;
	}

	bool matches( std::uintptr_t item_view, const settings::changer::applied_skin& skin, bool pending_keychain, attribute_scope scope )
	{
		detail::desired_list desired{};
		detail::collect( skin, desired, scope, detail::def_of( item_view ) );

		std::unordered_map<std::uint16_t, std::uint32_t> live{};
		if ( !detail::read_attributes( item_view, live ) )
		{
			return false;
		}

		return attributes_match( desired, live, [scope]( auto definition ) { return detail::owned_definition( definition, scope ); }, pending_keychain );
	}

	bool paint_matches( std::uintptr_t item_view, const settings::changer::applied_skin& skin )
	{
		if ( skin.paint_kit_id <= 0 )
		{
			return true;
		}

		detail::desired_list desired{};
		detail::collect( skin, desired, attribute_scope::live_weapon, detail::def_of( item_view ) );

		std::unordered_map<std::uint16_t, std::uint32_t> live{};
		if ( !detail::read_attributes( item_view, live ) )
		{
			return true; // lista ilegivel neste frame: nao conta como perda
		}

		for ( const auto& attribute : desired )
		{
			if ( attribute.definition < 6 || attribute.definition > 8 )
			{
				continue;
			}

			const auto it = live.find( attribute.definition );
			if ( it == live.end( ) || it->second != attribute.bits )
			{
				return false;
			}
		}

		return true;
	}

	bool needs_rebuild( std::uintptr_t item_view, const settings::changer::applied_skin& skin )
	{
		return !matches( item_view, skin );
	}

	// ─── chaveiro: parte nativa ──────────────────────────────────────────────

	bool set_keychain_id( std::uintptr_t item_view, int id )
	{
		if ( !item_view )
		{
			return false;
		}

		return detail::force_bits( item_view, detail::attr_keychain_id, detail::value_bits( detail::as_bits( id ) ) );
	}

	void add_keychain_entity( std::uintptr_t weapon, std::uintptr_t item_view )
	{
		const auto fn = PATTERN( patterns::add_keychain_entity );
		if ( !fn || !weapon || !item_view )
		{
			return;
		}

		// bool AddKeyChainEntity( C_CSWeaponBase*, C_EconItemView*, bool )
		( void ) memory::call<bool>( fn, weapon, item_view, false );
	}

	void invalidate_hud_keychain( std::uintptr_t hud_weapon, std::uintptr_t world_weapon )
	{
		// Offsets do C_CS2HudModelWeapon. Nao ha nome de schema pra eles — vieram
		// da leitura do proprio codigo do jogo (ChadWare2 mapeou e validou).
		// Revalidados no update de 2026-09-22 (+0xE0; handle em 0x520 nao mudou).
		constexpr std::ptrdiff_t k_world_weapon_handle{ 0x520 };
		constexpr std::ptrdiff_t k_addon_dict{ 0x1328 };
		constexpr std::ptrdiff_t k_addon_dict_flags{ 0x132C };
		constexpr std::ptrdiff_t k_addon_dict_data{ 0x1330 };
		constexpr std::ptrdiff_t k_keychain_state{ 0x1358 };
		constexpr std::uint32_t k_keychain_hash{ 0x0AA5272A };
		constexpr std::uint32_t k_invalid_handle{ 0xFFFFFFFFu };

		const auto find_addon = PATTERN( patterns::find_hud_keychain_addon );
		const auto util_remove = PATTERN( patterns::remove_hud_keychain_addon );

		if ( !hud_weapon || !world_weapon || !find_addon || !util_remove )
		{
			return;
		}

		// So mexe se o modelo de HUD estiver mesmo apontando pra ESTA arma: o
		// viewmodel e reciclado entre armas, e limpar o addon da arma errada
		// tirava o chaveiro da arma que estava na mao.
		const auto raw_handle = memory::safe_read<std::uint32_t>( hud_weapon + k_world_weapon_handle );
		if ( !raw_handle.has_value( ) || *raw_handle == k_invalid_handle )
		{
			return;
		}

		if ( systems::g_entities.lookup( *raw_handle ) != world_weapon )
		{
			return;
		}

		const auto index = memory::call<std::uint32_t>(
			find_addon,
			hud_weapon + k_addon_dict,
			"keychain",
			k_keychain_hash,
			nullptr );

		if ( index != k_invalid_handle )
		{
			const auto flags = memory::safe_read<std::uint32_t>( hud_weapon + k_addon_dict_flags );
			if ( !flags.has_value( ) )
			{
				return;
			}

			const auto allocation = *flags & 0x7FFFFFFFu;
			if ( allocation == 0 || index >= allocation )
			{
				return;
			}

			const auto data = memory::safe_read<std::uintptr_t>( hud_weapon + k_addon_dict_data );
			if ( !data.has_value( ) || !*data )
			{
				return;
			}

			// entrada de 16 bytes; o handle do addon fica no offset 12
			const auto slot = *data + static_cast< std::uintptr_t >( index ) * 16u + 12u;
			const auto handle = memory::safe_read<std::uint32_t>( slot );

			if ( handle.has_value( ) && *handle != k_invalid_handle )
			{
				if ( const auto addon = systems::g_entities.lookup( *handle ) )
				{
					memory::call<void>( util_remove, addon );
				}

				( void ) memory::safe_write<std::uint32_t>( slot, k_invalid_handle );
			}
		}

		// 0xFF = "estado desconhecido": forca o jogo a remontar o charm do HUD
		( void ) memory::safe_write<std::uint8_t>( hud_weapon + k_keychain_state, 0xFFu );
	}

} // namespace features::changer::cosmetics

namespace features::changer {

	namespace {
		// steady_clock, nao GetTickCount64: 15,6 ms de resolucao nao serve pra uma
		// janela desse tamanho.
		//
		// 250 ms era demais: com o heartbeat do changer a cada 300 ms, a janela
		// cobria quase todo o tempo e o preview 3d ficava permanentemente
		// bloqueado. Hoje so mudanca real marca (ver guns.cpp), e 120 ms basta
		// pro composite terminar.
		std::atomic<std::chrono::steady_clock::rep> g_last_update_tick{ 0 };
		constexpr auto k_update_window = std::chrono::milliseconds{ 120 };

		// Rajada = marcas emendadas sem 120 ms de silencio. Um rebuild real fecha
		// em poucas centenas de ms; rajada mais longa e alguem marcando todo frame
		// (2026-11-02: preview no spinner pra sempre nas abas Inventory e Players,
		// e o tick do preview saia antes do recuo de 8 s). Passou disso, o preview
		// deixa de esperar ate a rajada acabar.
		std::atomic<std::chrono::steady_clock::rep> g_update_streak_start{ 0 };
		constexpr auto k_update_max_streak = std::chrono::milliseconds{ 1500 };

		std::array<std::atomic<std::uint32_t>, static_cast< std::size_t >( update_source::count )> g_update_marks{};

		[[nodiscard]] std::chrono::steady_clock::time_point from_tick( std::chrono::steady_clock::rep raw )
		{
			return std::chrono::steady_clock::time_point{ std::chrono::steady_clock::duration{ raw } };
		}
	}

	void mark_update_pending( update_source source )
	{
		const auto now = std::chrono::steady_clock::now( );
		const auto previous = g_last_update_tick.exchange( now.time_since_epoch( ).count( ), std::memory_order_acq_rel );

		if ( previous == 0 || now - from_tick( previous ) >= k_update_window )
		{
			g_update_streak_start.store( now.time_since_epoch( ).count( ), std::memory_order_release );
		}

		if ( source < update_source::count )
		{
			g_update_marks[ static_cast< std::size_t >( source ) ].fetch_add( 1, std::memory_order_relaxed );
		}
	}

	bool is_update_pending( )
	{
		const auto raw = g_last_update_tick.load( std::memory_order_acquire );
		if ( raw == 0 )
		{
			return false;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( now - from_tick( raw ) >= k_update_window )
		{
			return false;
		}

		const auto streak = g_update_streak_start.load( std::memory_order_acquire );
		return streak == 0 || now - from_tick( streak ) < k_update_max_streak;
	}

	std::array<std::uint32_t, static_cast< std::size_t >( update_source::count )> take_update_marks( )
	{
		std::array<std::uint32_t, static_cast< std::size_t >( update_source::count )> marks{};
		for ( std::size_t i{}; i < marks.size( ); ++i )
		{
			marks[ i ] = g_update_marks[ i ].exchange( 0, std::memory_order_relaxed );
		}
		return marks;
	}

	std::int64_t update_streak_ms( )
	{
		const auto raw = g_last_update_tick.load( std::memory_order_acquire );
		const auto streak = g_update_streak_start.load( std::memory_order_acquire );
		const auto now = std::chrono::steady_clock::now( );
		if ( raw == 0 || streak == 0 || now - from_tick( raw ) >= k_update_window )
		{
			return 0;
		}
		return std::chrono::duration_cast< std::chrono::milliseconds >( now - from_tick( streak ) ).count( );
	}

} // namespace features::changer
