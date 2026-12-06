#include <pch/pch.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/preview_panorama.hpp>
#include <core/features/preview/preview_item.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <utilities/logging/logging.hpp>

namespace features::preview {

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context )
	{
		return panorama::initialize( device, context );
	}

	void shutdown( )
	{
		panorama::shutdown( );
	}

	void process_main_thread( )
	{
		item::process_pending( );
		panorama::process_main_thread( );
	}

	bool run_panorama_script( const char* script )
	{
		return panorama::run_panorama_script( script );
	}

	bool run_hud_panorama_script( const char* script )
	{
		return panorama::run_hud_panorama_script( script );
	}

	bool run_panorama_script_bridged( const char* script )
	{
		return panorama::run_panorama_script_bridged( script );
	}

	void tick_render_thread( )
	{
		panorama::tick_render_thread( );
	}

	namespace {
		// Marcado no primeiro submit vindo do menu: a partir dai o aquecimento
		// para de mandar request e sai da frente.
		std::atomic_bool g_ui_requested{ false };
	}

	void submit( const request& req )
	{
		g_ui_requested.store( true, std::memory_order_release );
		panorama::request( req );
	}

	void warm_up( )
	{
		if ( g_ui_requested.load( std::memory_order_acquire ) )
		{
			return;
		}

		const auto status = get_status( );
		if ( status == preview::status::uninitialized || status == preview::status::missing_patterns )
		{
			return;
		}

		// Janela curta e fixa. Nao adianta insistir: se em 25 s a cena nao subiu,
		// insistir so mantem um painel 3d escondido gastando frame.
		constexpr auto k_window = std::chrono::seconds{ 25 };

		static std::chrono::steady_clock::time_point started{};
		static auto finished{ false };

		if ( finished )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );

		if ( started.time_since_epoch( ).count( ) == 0 )
		{
			started = now;
		}

		if ( now - started > k_window )
		{
			finished = true;
			panorama::close( );
			logging::console::print( xs( "[preview] aquecimento encerrado\n" ) );
			return;
		}

		// Uma arma qualquer com icone serve: o custo esta em carregar o mapa
		// vanity e os materiais, nao no item.
		static std::uint16_t warm_def{};

		if ( warm_def == 0 )
		{
			for ( const auto* gun : changer::g_econ_item_system.guns( ) )
			{
				if ( !gun->image_inventory.empty( ) )
				{
					warm_def = static_cast< std::uint16_t >( gun->def_index );
					break;
				}
			}

			if ( warm_def == 0 )
			{
				return;
			}

			logging::console::print( xs( "[preview] aquecendo cena com def={}\n" ), warm_def );
		}

		request warm{};
		warm.mode = presentation::weapon;
		warm.def_index = warm_def;

		panorama::request( warm );
	}

	void keep_alive( )
	{
		panorama::keep_alive( );
	}

	void close( )
	{
		panorama::close( );
	}

	void set_rotation( float rotation_x, float rotation_y )
	{
		panorama::set_rotation( rotation_x, rotation_y );
	}

	void set_placement_seed( float offset_x, float offset_y, float rotation, bool apply_now )
	{
		panorama::set_placement_seed( offset_x, offset_y, rotation, apply_now );
	}

	void placement_input( pointer_event event, float local_x, float local_y, int wheel )
	{
		panorama::placement_input( event, local_x, local_y, wheel );
	}

	placement_result get_placement( )
	{
		return panorama::get_placement( );
	}

	void set_placement_pick( float pixel_x, float pixel_y, bool valid )
	{
		panorama::set_placement_pick( pixel_x, pixel_y, valid );
	}

	bool bone_uv( const char* bone, float& u, float& v )
	{
		return panorama::bone_uv( bone, u, v );
	}

	bool has_bone_projection( )
	{
		return panorama::has_bone_projection( );
	}

	std::uintptr_t preview_player_entity( )
	{
		return panorama::preview_player_entity( );
	}

	frame get_frame( )
	{
		return panorama::get_frame( );
	}

	frame get_occluded_frame( ) { return panorama::get_occluded_frame( ); }

	bool read_frame_pixels( std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height )
	{
		return panorama::read_frame_pixels( rgba, width, height );
	}

	ID3D11ShaderResourceView* snapshot_frame( ) { return panorama::snapshot_frame( ); }
	int comparison_side( std::uintptr_t entity ) { return panorama::comparison_side( entity ); }
	std::uintptr_t preview_weapon_entity( ) { return panorama::preview_weapon_entity( ); }
	int weapon_comparison_side( std::uintptr_t entity ) { return panorama::weapon_comparison_side( entity ); }
	std::uintptr_t comparison_scene_object( std::uintptr_t entity, std::uintptr_t scene_object ) {
		return panorama::comparison_scene_object(entity, scene_object);
	}

	status get_status( )
	{
		return panorama::get_status( );
	}

	const char* status_text( )
	{
		return panorama::status_text( );
	}

	request make_weapon_request( std::uint16_t def_index, const settings::changer::applied_skin& skin )
	{
		request req{};

		req.mode = presentation::weapon;
		req.def_index = def_index;
		req.paint_kit = skin.paint_kit_id;
		req.seed = skin.seed;
		req.wear = skin.wear;
		req.stattrak = skin.stattrak;
		req.stattrak_kills = 0;
		req.custom_colors = skin.custom_colors;
		std::copy( std::begin( skin.colors ), std::end( skin.colors ), req.colors.begin( ) );

		// A raridade entra no protobuf pra caixa de nome/borda do item nativo
		// bater com a do inventario; sem ela o preview mostra tudo como comum.
		if ( const auto* pk = changer::g_econ_item_system.find_paint_kit( skin.paint_kit_id ) )
		{
			req.rarity = pk->rarity;
		}

		for ( std::size_t slot{}; slot < req.stickers.size( ) && slot < skin.stickers.size( ); ++slot )
		{
			const auto& source = skin.stickers[ slot ];
			auto& destination = req.stickers[ slot ];

			destination.enabled = source.enabled;
			destination.kit = source.kit;
			destination.wear = source.wear;
			destination.scale = source.scale;
			destination.rotation = source.rotation;
			destination.offset_x = source.offset_x;
			destination.offset_y = source.offset_y;
		}

		req.keychain.enabled = skin.keychain.enabled;
		req.keychain.id = skin.keychain.id;
		req.keychain.seed = skin.keychain.seed;
		req.keychain.offset_x = skin.keychain.offset_x;
		req.keychain.offset_y = skin.keychain.offset_y;
		req.keychain.offset_z = skin.keychain.offset_z;

		return req;
	}

	request make_agent_request( std::uint16_t def_index )
	{
		request req{};

		req.mode = presentation::player;
		req.def_index = def_index;

		if ( const auto* def = changer::g_econ_item_system.find_def( static_cast< std::int16_t >( def_index ) ) )
		{
			req.model_path = def->model_player;
			req.counter_terrorist = def->team( ) == 3;
		}

		return req;
	}

} // namespace features::preview
