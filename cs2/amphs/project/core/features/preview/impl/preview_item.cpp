#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/features/preview/preview_item.hpp>
#include <core/features/preview/material_key.hpp>
#include <core/features/preview/item_identity.hpp>
#include <core/features/preview/custom_model.hpp>
#include <core/features/changer/player_model.hpp>
#include <future>
#include <core/features/changer/changer.hpp>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/skin_paint.hpp>
#include <core/features/changer/glove_tint.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>

namespace features::preview::item {

	namespace detail {

		// Offsets dos CALLs dentro do decode_preview_string. Conferidos byte a byte
		// contra a client.dll de 2026-09-07: os tres sao 0xE8 nesses deslocamentos.
		constexpr std::ptrdiff_t k_preview_block_ctor_call{ 0x158 };
		constexpr std::ptrdiff_t k_parse_from_array_call{ 0x2AD };
		constexpr std::ptrdiff_t k_preview_block_dtor_call{ 0x2CC };

		// Deixa edicoes rapidas de slider assentarem antes de consumir o proximo
		// slot temporario de item.
		constexpr auto k_request_settle = std::chrono::milliseconds{ 35 };
		constexpr auto k_retry_interval = std::chrono::milliseconds{ 500 };

		using preview_block_ctor_t = void* ( __fastcall* )( void*, std::int64_t, char );
		using parse_from_array_t = bool ( __fastcall* )( void*, const void*, int );
		using preview_block_dtor_t = void ( __fastcall* )( void* );
		using create_preview_item_t = void* ( __fastcall* )( const void*, std::uint64_t* );

		preview_block_ctor_t g_preview_block_ctor{};
		parse_from_array_t g_parse_from_array{};
		preview_block_dtor_t g_preview_block_dtor{};
		create_preview_item_t g_create_preview_item{};

		std::atomic_bool g_initialized{ false };
		std::atomic_bool g_result_locked{ false };
		std::atomic_uint64_t g_latest_revision{ 0 };

		struct pending_request
		{
			std::vector<std::uint8_t> protobuf{};
			std::vector<std::uint8_t> source_protobuf{};
			std::uint16_t def_index{};
			std::string model_path{};
			bool custom_model{};
			bool counter_terrorist{};
			std::uint64_t inventory_item_id{};
			bool loadout_player{};
			std::uint64_t loadout_revision{};
			int paint_kit{};
			float material_wear{};
			// paintkit_colors::pattern_generation no envio: textura de pattern
			// recolorida que fica pronta depois forca um novo build do preview
			std::uint32_t pattern_generation{};
			std::uint64_t revision{};
			bool complex_cosmetics{};
			settings::changer::applied_skin sticker_state{};
			presentation mode{ presentation::weapon };
		};

		std::mutex g_state_mutex{};
		pending_request g_pending{};
		result g_result{};
		std::unordered_map<std::uint64_t, settings::changer::applied_skin> g_color_overrides{};
		std::uint64_t g_processed_revision{};
		std::uint64_t g_last_attempt_revision{};
		std::chrono::steady_clock::time_point g_last_attempt{};
		std::chrono::steady_clock::time_point g_pending_changed{};

        std::future<status> g_model_validation;
        std::string g_validation_path;
        std::unordered_map<std::string, status> g_model_validation_cache;
        std::uint64_t g_validation_retry_revision{};

        status validate_model(const std::string& path) {
            if (!custom_model::safe_path(path) || changer::player_model::is_blacklisted(path))
                return status::invalid_custom_model;
            int missing{}, total{};
            if (!changer::player_model::validate(path, missing, total) || (total > 0 && missing == total))
                return status::invalid_custom_model;
            changer::player_model::warm_model(path);
            return status::ready;
        }

		// ─── protobuf minimo ─────────────────────────────────────────────────
		// So o necessario pro CEconItemPreviewDataBlock. Nao vale trazer protobuf
		// de verdade pra escrever oito campos.
		class proto_writer
		{
		public:
			explicit proto_writer( std::size_t reserve = 128 )
			{
				this->m_data.reserve( reserve );
			}

			void uint32_field( std::uint32_t field, std::uint32_t value )
			{
				this->tag( field, 0 );
				this->varint( value );
			}

			void float_field( std::uint32_t field, float value )
			{
				this->tag( field, 5 );

				const auto bits = std::bit_cast< std::uint32_t >( value );
				this->m_data.push_back( static_cast< std::uint8_t >( bits & 0xFFu ) );
				this->m_data.push_back( static_cast< std::uint8_t >( ( bits >> 8 ) & 0xFFu ) );
				this->m_data.push_back( static_cast< std::uint8_t >( ( bits >> 16 ) & 0xFFu ) );
				this->m_data.push_back( static_cast< std::uint8_t >( ( bits >> 24 ) & 0xFFu ) );
			}

			void string_field( std::uint32_t field, const std::string& value )
			{
				if ( value.empty( ) )
				{
					return;
				}

				this->tag( field, 2 );
				this->varint( value.size( ) );
				this->m_data.insert( this->m_data.end( ), value.begin( ), value.end( ) );
			}

			void message_field( std::uint32_t field, const proto_writer& message )
			{
				if ( message.m_data.empty( ) )
				{
					return;
				}

				this->tag( field, 2 );
				this->varint( message.m_data.size( ) );
				this->m_data.insert( this->m_data.end( ), message.m_data.begin( ), message.m_data.end( ) );
			}

			[[nodiscard]] std::vector<std::uint8_t> take( ) { return std::move( this->m_data ); }

		private:
			void tag( std::uint32_t field, std::uint32_t wire_type )
			{
				this->varint( ( static_cast< std::uint64_t >( field ) << 3 ) | wire_type );
			}

			void varint( std::uint64_t value )
			{
				while ( value >= 0x80 )
				{
					this->m_data.push_back( static_cast< std::uint8_t >( value ) | 0x80u );
					value >>= 7;
				}

				this->m_data.push_back( static_cast< std::uint8_t >( value ) );
			}

			std::vector<std::uint8_t> m_data{};
		};

		void add_sticker( proto_writer& outer, std::size_t slot, const preview::sticker& sticker )
		{
			if ( !sticker.enabled || sticker.kit <= 0 )
			{
				return;
			}

			// Imagem do usuario: o item do preview leva o adesivo portador. 0 = a
			// textura ainda nao esta pronta; quando ficar, o protobuf muda e o
			// preview remonta sozinho.
			const auto kit = changer::sticker_images::resolve_kit( sticker.kit );
			if ( kit <= 0 )
			{
				return;
			}

			proto_writer message{ 64 };

			message.uint32_field( 1, static_cast< std::uint32_t >( slot ) );
			message.uint32_field( 2, static_cast< std::uint32_t >( kit ) );
			message.float_field( 3, std::clamp( sticker.wear, 0.0f, 1.0f ) );
			message.float_field( 4, std::clamp( sticker.scale, 0.1f, 5.0f ) );
			message.float_field( 5, std::clamp( sticker.rotation, -180.0f, 180.0f ) );

			if ( sticker.offset_x != 0.0f || sticker.offset_y != 0.0f )
			{
				message.float_field( 7, std::clamp( sticker.offset_x, -0.5f, 0.5f ) );
				message.float_field( 8, std::clamp( sticker.offset_y, -0.5f, 0.5f ) );
			}

			// CEconItemPreviewDataBlock.stickers = campo 12
			outer.message_field( 12, message );
		}

		void add_keychain( proto_writer& outer, const preview::keychain& keychain )
		{
			if ( !keychain.enabled || keychain.id <= 0 )
			{
				return;
			}

			proto_writer message{ 64 };

			// O bloco atual reusa a mensagem aninhada de Sticker pros chaveiros; o
			// populador nativo consome a lista de keychains separado.
			message.uint32_field( 1, 0 );
			message.uint32_field( 2, static_cast< std::uint32_t >( keychain.id ) );

			if ( keychain.offset_x != 0.0f )
			{
				message.float_field( 7, keychain.offset_x );
			}

			if ( keychain.offset_y != 0.0f )
			{
				message.float_field( 8, keychain.offset_y );
			}

			if ( keychain.offset_z != 0.0f )
			{
				message.float_field( 9, keychain.offset_z );
			}

			// "pattern" da mensagem aninhada e o seed inteiro do chaveiro.
			message.uint32_field( 10, static_cast< std::uint32_t >( std::clamp( keychain.seed, 0, 100000 ) ) );

			// CEconItemPreviewDataBlock.keychains = campo 20
			outer.message_field( 20, message );
		}

		[[nodiscard]] bool has_complex_cosmetics( const preview::request& req )
		{
			if ( req.keychain.enabled && req.keychain.id > 0 )
			{
				return true;
			}

			return std::any_of( req.stickers.begin( ), req.stickers.end( ),
				[]( const preview::sticker& sticker ) { return sticker.enabled && sticker.kit > 0; } );
		}

		[[nodiscard]] std::vector<std::uint8_t> build_preview_data( const preview::request& req, std::uint64_t tint_generation = 0 )
		{
			proto_writer writer{ 256 };

			// CEconItemPreviewDataBlock:
			//  3 defindex, 4 paintindex, 5 rarity, 7 paintwear (bits do float),
			//  8 paintseed, 9/10 StatTrak, 11 customname, 12 stickers, 20 keychains
			writer.uint32_field( 3, req.def_index );

			if ( req.paint_kit > 0 )
			{
				writer.uint32_field( 4, static_cast< std::uint32_t >( req.paint_kit ) );

				if ( req.rarity > 0 )
				{
					writer.uint32_field( 5, static_cast< std::uint32_t >( req.rarity ) );
				}

				const auto wear = material_key_wear( req.wear, req.custom_colors ? tint_generation : 0 );
				writer.uint32_field( 7, std::bit_cast< std::uint32_t >( wear ) );
				writer.uint32_field( 8, static_cast< std::uint32_t >( std::clamp( req.seed, 0, 1000 ) ) );
			}

			if ( req.stattrak )
			{
				// score type 0 = contador de kills padrao
				writer.uint32_field( 9, 0 );
				writer.uint32_field( 10, static_cast< std::uint32_t >( std::max( req.stattrak_kills, 0 ) ) );
			}

			writer.string_field( 11, req.custom_name );

			for ( std::size_t slot{}; slot < req.stickers.size( ); ++slot )
			{
				add_sticker( writer, slot, req.stickers[ slot ] );
			}

			add_keychain( writer, req.keychain );

			return writer.take( );
		}

		// Espelha os stickers do request num applied_skin, pra reusar o
		// cosmetics::apply no item temporario (o protobuf sozinho as vezes nao
		// materializa todos os atributos de free placement).
		[[nodiscard]] settings::changer::applied_skin to_sticker_state( const preview::request& req )
		{
			settings::changer::applied_skin state{};
			state.custom_colors = req.custom_colors;
			state.paint_kit_id = req.paint_kit; // layout das cores (paintkit_colors::layout_for)
			std::copy(req.colors.begin(), req.colors.end(), std::begin(state.colors));
			state.keychain.enabled = req.keychain.enabled;
			state.keychain.id = req.keychain.id;
			state.keychain.seed = req.keychain.seed;
			state.keychain.offset_x = req.keychain.offset_x;
			state.keychain.offset_y = req.keychain.offset_y;
			state.keychain.offset_z = req.keychain.offset_z;

			for ( std::size_t slot{}; slot < state.stickers.size( ) && slot < req.stickers.size( ); ++slot )
			{
				const auto& source = req.stickers[ slot ];
				auto& destination = state.stickers[ slot ];

				destination.enabled = source.enabled;
				destination.kit = source.kit;
				destination.wear = source.wear;
				destination.scale = source.scale;
				destination.rotation = source.rotation;
				destination.offset_x = source.offset_x;
				destination.offset_y = source.offset_y;
			}

			return state;
		}

		template <typename T>
		[[nodiscard]] T resolve_call( std::uintptr_t function_base, std::ptrdiff_t call_offset )
		{
			if ( !function_base )
			{
				return nullptr;
			}

			const auto call = function_base + call_offset;

			const auto opcode = memory::safe_read<std::uint8_t>( call );
			if ( !opcode.has_value( ) || *opcode != 0xE8 )
			{
				return nullptr;
			}

			const auto relative = memory::safe_read<std::int32_t>( call + 1 );
			if ( !relative.has_value( ) )
			{
				return nullptr;
			}

			return reinterpret_cast< T >( call + 5 + *relative );
		}

	} // namespace detail

	bool initialize( )
	{
		shutdown( );

		const auto creator = PATTERN( patterns::create_preview_item );
		const auto decoder = PATTERN( patterns::decode_preview_string );

		if ( !creator || !decoder )
		{
			logging::console::print( xs( "[preview] item: pattern faltando (create={:#x} decode={:#x})\n" ), creator, decoder );
			return false;
		}

		detail::g_create_preview_item = reinterpret_cast< detail::create_preview_item_t >( creator );
		detail::g_preview_block_ctor = detail::resolve_call<detail::preview_block_ctor_t>( decoder, detail::k_preview_block_ctor_call );
		detail::g_parse_from_array = detail::resolve_call<detail::parse_from_array_t>( decoder, detail::k_parse_from_array_call );
		detail::g_preview_block_dtor = detail::resolve_call<detail::preview_block_dtor_t>( decoder, detail::k_preview_block_dtor_call );

		if ( !detail::g_preview_block_ctor || !detail::g_parse_from_array || !detail::g_preview_block_dtor )
		{
			logging::console::print( xs( "[preview] item: calls do decode_preview_string nao resolveram\n" ) );
			shutdown( );
			return false;
		}

		detail::g_initialized.store( true, std::memory_order_release );
		return true;
	}

	void shutdown( )
	{
		detail::g_initialized.store( false, std::memory_order_release );
        if (detail::g_model_validation.valid()) detail::g_model_validation.wait();
        detail::g_model_validation = {};
        detail::g_validation_path.clear();
        detail::g_validation_retry_revision = 0;
        detail::g_model_validation_cache.clear();
		detail::g_result_locked.store( false, std::memory_order_release );
		detail::g_latest_revision.store( 0, std::memory_order_release );

		{
			std::lock_guard lock{ detail::g_state_mutex };

			detail::g_pending = {};
			detail::g_result = {};
			detail::g_color_overrides.clear();
			detail::g_processed_revision = 0;
			detail::g_last_attempt_revision = 0;
			detail::g_last_attempt = {};
			detail::g_pending_changed = {};
		}

		detail::g_preview_block_ctor = nullptr;
		detail::g_parse_from_array = nullptr;
		detail::g_preview_block_dtor = nullptr;
		detail::g_create_preview_item = nullptr;
	}

	void request( const preview::request& req )
	{
		if ( !detail::g_initialized.load( std::memory_order_acquire ) || req.def_index == 0 )
		{
			return;
		}

		auto protobuf = detail::build_preview_data( req );
		const auto color_state = detail::to_sticker_state(req);

		std::lock_guard lock{ detail::g_state_mutex };

		const auto same_item = detail::g_pending.def_index == req.def_index
			&& detail::g_pending.model_path == req.model_path
			&& detail::g_pending.custom_model == req.custom_model
			&& detail::g_pending.counter_terrorist == req.counter_terrorist
			&& detail::g_pending.paint_kit == req.paint_kit
			&& detail::g_pending.mode == req.mode
			&& detail::g_pending.inventory_item_id == req.inventory_item_id
			&& detail::g_pending.loadout_player == req.loadout_player
			&& detail::g_pending.loadout_revision == req.loadout_revision
			&& detail::g_pending.source_protobuf == protobuf;
		// desenho do usuario (skin_paint) remonta igual ao custom colors, mesmo desligado
		const auto painted = req.mode == presentation::weapon && req.paint_kit > 0
			&& changer::skin_paint::revision( static_cast< std::int16_t >( req.def_index ), req.paint_kit ) != 0;
		const auto pattern_generation = ( req.custom_colors || painted ) ? changer::paintkit_colors::preview_generation( ) : 0u;
		if (same_item && detail::g_pending.sticker_state.custom_colors == req.custom_colors
			&& detail::g_pending.pattern_generation == pattern_generation
			&& std::equal(req.colors.begin(), req.colors.end(), std::begin(detail::g_pending.sticker_state.colors)))
		{
			return;
		}

        // The menu submits its current palette every frame. Keep a color-only
        // snapshot stable until it has rendered and retired; cancelling it on
        // each mouse movement starves the preview throughout a continuous drag.
        // The next frame after release submits the newest palette, including the
        // final value after mouse-up. Item/seed/wear/team changes and OFF still
        // supersede immediately through the existing stale-candidate path.
        if (same_item && req.custom_colors && detail::g_pending.sticker_state.custom_colors
            && (detail::g_pending.revision != detail::g_processed_revision
                || detail::g_result_locked.load(std::memory_order_acquire))) return;

		detail::g_pending.source_protobuf = protobuf;
        const auto generation=(req.custom_colors || painted) && !req.inventory_item_id ? next_material_generation() : 0;
        detail::g_pending.material_wear=material_key_wear(req.wear,generation);
		detail::g_pending.protobuf = generation
			? detail::build_preview_data( req, generation ) : std::move( protobuf );
		detail::g_pending.def_index = req.def_index;
		detail::g_pending.model_path = req.model_path;
		detail::g_pending.custom_model = req.custom_model;
		detail::g_pending.counter_terrorist = req.counter_terrorist;
		detail::g_pending.paint_kit = req.paint_kit;
		detail::g_pending.complex_cosmetics = detail::has_complex_cosmetics( req );
		detail::g_pending.sticker_state = color_state;
		detail::g_pending.pattern_generation = pattern_generation;
		detail::g_pending.inventory_item_id = req.inventory_item_id;
		detail::g_pending.loadout_player = req.loadout_player;
		detail::g_pending.loadout_revision = req.loadout_revision;
		detail::g_pending.mode = req.mode;
		++detail::g_pending.revision;

		detail::g_pending_changed = std::chrono::steady_clock::now( );
		detail::g_latest_revision.store( detail::g_pending.revision, std::memory_order_release );
	}

	void process_pending( )
	{
		if ( !detail::g_initialized.load( std::memory_order_acquire ) )
		{
			return;
		}

		// A arma VIVA tem prioridade sobre o preview: o refresh de material/HUD
		// dela mexe no mesmo pipeline de custom material. Enquanto isso rola, so
		// deixa a request mais nova enfileirada.
		if ( changer::is_update_pending( ) )
		{
			return;
		}

		if ( detail::g_result_locked.load( std::memory_order_acquire ) )
		{
			return;
		}

		detail::pending_request req{};

		{
			std::lock_guard lock{ detail::g_state_mutex };

			if ( detail::g_pending.revision == 0 || detail::g_pending.revision == detail::g_processed_revision )
			{
				return;
			}

			const auto now = std::chrono::steady_clock::now( );

			if ( detail::g_pending_changed.time_since_epoch( ).count( ) != 0
				&& now - detail::g_pending_changed < detail::k_request_settle )
			{
				return;
			}

			if ( detail::g_last_attempt_revision == detail::g_pending.revision
				&& now - detail::g_last_attempt < detail::k_retry_interval )
			{
				return;
			}

			detail::g_last_attempt_revision = detail::g_pending.revision;
			detail::g_last_attempt = now;
			req = detail::g_pending;
		}

        if (req.custom_model) {
            // UI Rescan/Retry uses loadout_revision without touching equipped items.
            if (detail::g_validation_retry_revision != req.loadout_revision) {
                if (detail::g_model_validation.valid()
                    && detail::g_model_validation.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return;
                if (detail::g_model_validation.valid()) { try { (void)detail::g_model_validation.get(); } catch (...) {} }
                detail::g_model_validation_cache.clear();
                {
                    std::lock_guard lock{changer::player_model::g_validate_mutex};
                    changer::player_model::g_validate_cache.erase(req.model_path);
                }
                detail::g_validation_retry_revision = req.loadout_revision;
            }
            if (detail::g_model_validation.valid()) {
                if (detail::g_model_validation.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return;
                auto checked = status::invalid_custom_model;
                try { checked = detail::g_model_validation.get(); } catch (...) {}
                detail::g_model_validation_cache[detail::g_validation_path] = checked;
            }
            const auto checked = detail::g_model_validation_cache.find(req.model_path);
            if (checked == detail::g_model_validation_cache.end()) {
                detail::g_validation_path = req.model_path;
                try {
                    detail::g_model_validation = std::async(std::launch::async, [path=req.model_path] { return detail::validate_model(path); });
                } catch (...) {
                    detail::g_model_validation_cache[req.model_path] = status::custom_model_unavailable;
                }
                return;
            }
            if (checked->second != status::ready) {
                if (req.mode == presentation::weapon)
                    logging::console::print(xs("[preview custom weapon] validation failed rev={} def={} status={} model={}"),
                        req.revision, req.def_index, static_cast<int>(checked->second), req.model_path);
                std::lock_guard lock{detail::g_state_mutex};
                detail::g_result = {};
                detail::g_result.revision = req.revision;
                detail::g_result.custom_model = true;
                detail::g_result.model_status = checked->second;
                detail::g_result.valid = true;
                detail::g_processed_revision = req.revision;
                return;
            }
        }

		if ( req.protobuf.empty( ) )
		{
			return;
		}

		// Buffer do CEconItemPreviewDataBlock na pilha: ctor/parse/dtor do proprio
		// jogo cuidam do conteudo, so a casca e nossa.
		alignas( 16 ) std::array<std::uint8_t, 0x100> preview_block{};

		detail::g_preview_block_ctor( preview_block.data( ), 0, 0 );

		const auto parsed = detail::g_parse_from_array(
			preview_block.data( ),
			req.protobuf.data( ),
			static_cast< int >( req.protobuf.size( ) ) );

		std::uint64_t item_id{req.inventory_item_id};
		void* item_view{};

		if ( parsed && !req.inventory_item_id )
		{
            const auto* definition=changer::g_econ_item_system.find_def(req.def_index);
            if (req.sticker_state.custom_colors && definition &&
                definition->category==changer::econ_item_system::item_category::glove) {
                // Publish before the factory: native glove views may be copied
                // or composed before their temporary item ID can be rebound.
                const auto palette=changer::paintkit_colors::glove_palette_for(req.sticker_state.paint_kit_id,req.sticker_state.colors,settings::changer::applied_skin::k_max_colors);
                changer::g_glove_tints.publish(req.material_wear,palette.color,palette.mask);
                changer::g_glove_trace_remaining.store(12,std::memory_order_relaxed);
                static unsigned logged{};
                if (logged++<128) logging::console::print(xs("[glove tint] preview palette rev={} def={} kit={} wear={} bits={:#x} colors={:08x}/{:08x}/{:08x}/{:08x}"),
                    req.revision,req.def_index,req.paint_kit,req.material_wear,std::bit_cast<std::uint32_t>(req.material_wear),
                    req.sticker_state.colors[0],req.sticker_state.colors[1],req.sticker_state.colors[2],req.sticker_state.colors[3]);
            }
			// The native factory alternates two IDs and may compose the material
			// before returning. Publish the color for its NEXT slot beforehand;
			// publishing only afterwards can reuse the previous tint on that slot.
			const auto creator = reinterpret_cast<std::uintptr_t>(detail::g_create_preview_item);
			constexpr std::array<std::uint8_t,3> counter_instruction{0x48,0x39,0x05};
			if (memory::safe_read<std::array<std::uint8_t,3>>(creator + 0x1c).value_or(std::array<std::uint8_t,3>{}) == counter_instruction) {
				const auto displacement = memory::safe_read<std::int32_t>(creator + 0x1f);
				const auto previous = displacement ? memory::safe_read<std::uint64_t>(creator + 0x23 + *displacement) : std::nullopt;
				if (previous && (*previous == 0x7fff7fff7fff7fffull || *previous == 0x7fff7fff7fff7ffeull)) {
					const auto next = *previous == 0x7fff7fff7fff7fffull ? 0x7fff7fff7fff7ffeull : 0x7fff7fff7fff7fffull;
					std::lock_guard lock{detail::g_state_mutex};
					detail::g_color_overrides[next] = req.sticker_state;
				}
			}
			item_view = detail::g_create_preview_item( preview_block.data( ), &item_id );

            if (item_view && item_id) {
                const auto view = reinterpret_cast<std::uintptr_t>(item_view);
                if (req.sticker_state.custom_colors && definition &&
                    definition->category==changer::econ_item_system::item_category::glove) {
                    const auto table=memory::safe_read<std::uintptr_t>(view);
                    const auto getter=table && *table ? memory::safe_read<std::uintptr_t>(*table+0x28) : std::nullopt;
                    if (getter && *getter) {
                        const auto wear=memory::call<float>(*getter,view,0.f);
                        logging::console::print(xs("[glove tint] factory rev={} actual_wear={} bits={:#x}"),
                            req.revision,wear,std::bit_cast<std::uint32_t>(wear));
                    }
                }
                const auto id_address = view + SCHEMA("C_EconItemView", "m_iItemID"_hash);
                const auto high_address = view + SCHEMA("C_EconItemView", "m_iItemIDHigh"_hash);
                const auto low_address = view + SCHEMA("C_EconItemView", "m_iItemIDLow"_hash);
                const bool bound = bind_identity(item_id,
                    [&] {return memory::safe_read<std::uint64_t>(id_address);},
                    [&](bool high) {return memory::safe_read<std::uint32_t>(high ? high_address : low_address);},
                    [&](std::uint64_t value) {return memory::safe_write(id_address,value);},
                    [&](bool high,std::uint32_t value) {return memory::safe_write(high ? high_address : low_address,value);});
                if (!bound) {
                    // Do not hand an unidentified color request to the renderer.
                    detail::g_preview_block_dtor(preview_block.data());
                    return;
                }
            }
		}

		if ( parsed && item_view && item_id )
		{
			std::lock_guard lock{ detail::g_state_mutex };
			if (!req.inventory_item_id) {
				// Temp slots rotate. Keep bounded copies until a slot ID is reused.
				if (detail::g_color_overrides.size() >= 16 && !detail::g_color_overrides.contains(item_id))
					detail::g_color_overrides.clear();
				detail::g_color_overrides[item_id] = req.sticker_state;
			}
		}

		// The native protobuf factory owns paint and keychains on this temporary
		// item. Only patch free-placement stickers; do not invalidate its charm
		// attributes while the native attachment/material is loading.
		if ( parsed && item_view && req.mode == presentation::weapon )
		{
			changer::cosmetics::apply( reinterpret_cast< std::uintptr_t >( item_view ), req.sticker_state, changer::cosmetics::attribute_scope::preview_stickers );
		}

		detail::g_preview_block_dtor( preview_block.data( ) );

		if ( !parsed || (!item_view && !req.inventory_item_id) || item_id == 0 )
		{
			return;
		}

		{
			std::lock_guard lock{ detail::g_state_mutex };


			detail::g_result.loadout_player = req.loadout_player;
			detail::g_result.item_id = item_id;
			detail::g_result.def_index = req.def_index;
			detail::g_result.model_path = req.model_path;
			detail::g_result.custom_model = req.custom_model;
			detail::g_result.model_status = status::ready;
			detail::g_result.counter_terrorist = req.counter_terrorist;
			detail::g_result.paint_kit = req.paint_kit;
			detail::g_result.revision = req.revision;
			detail::g_result.complex_cosmetics = req.complex_cosmetics;
			detail::g_result.mode = req.mode;
			detail::g_result.valid = true;

			detail::g_processed_revision = req.revision;
			detail::g_result_locked.store( true, std::memory_order_release );
		}
	}

	bool color_override(std::uint64_t item_id, settings::changer::applied_skin& skin)
	{
		std::lock_guard lock{detail::g_state_mutex};
		const auto it = detail::g_color_overrides.find(item_id);
		if (it == detail::g_color_overrides.end()) return false;
		skin = it->second;
		return true;
	}

	void release_for_next_request( )
	{
		detail::g_result_locked.store( false, std::memory_order_release );
	}

	bool is_result_locked( )
	{
		return detail::g_result_locked.load( std::memory_order_acquire );
	}

	std::uint64_t latest_revision( )
	{
		return detail::g_latest_revision.load( std::memory_order_acquire );
	}

	result get_result( )
	{
		std::lock_guard lock{ detail::g_state_mutex };

		auto out = detail::g_result;
		const auto latest = detail::g_latest_revision.load( std::memory_order_acquire );

		// Se um estado mais novo chegou enquanto este item estava travado, nao
		// constroi/promove o intermediario obsoleto: mantem o frame bom anterior
		// e deixa o process_pending pular direto pro protobuf mais novo.
		out.current = out.valid && out.revision != 0 && out.revision == latest;

		return out;
	}

} // namespace features::preview::item
