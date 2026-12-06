// ─── MenuPreview stubs ───────────────────────────────────────────────────────
// The preview links the real menu translation units, which reference a handful
// of game-side symbols (Steam, the econ item schema, impacts). Those live in
// files that would drag in the whole cheat, so the preview supplies its own
// definitions here instead.
//
// It also provides a preview-only rendering::context: same DX11 plumbing as
// core/rendering/impl/context.cpp, minus the per-frame feature rendering.
// ─────────────────────────────────────────────────────────────────────────────

#include <pch/pch.hpp>

#include <core/rendering/rendering.hpp>
#include <core/lua/lua.hpp>
#include <core/features/features.hpp>
#include <core/features/misc/performance.hpp>
#include <core/settings.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/paintkit_recolor.hpp>
#include <core/features/preview/uv_scan.hpp>
#include <utilities/steam/steam.hpp>
#include <core/systems/material_presets.hpp>
#include <core/features/misc/damage_indicator.hpp>
#include <core/features/world/night_lights.hpp>
#include <core/features/world/world_theme.hpp>

namespace {

	// Espelho do impacts::render_logs (H4, 2026-10-23): o impacts.cpp real nao
	// linka no preview, entao o demo solta linhas em loop (hit, hit, miss...)
	// com a MESMA animacao e o mesmo rendering::draw_log_line do jogo.
	// Arrasta pelo mesmo hud_drag/settings do jogo ("hud_hitlog").
	void draw_demo_hitlog( xdraw::draw_list& draw_list )
	{
		using rendering::log_span;
		using rendering::log_tone;

		const auto& s = xui::ctx( ).style;

		constexpr auto fade_ratio{ 0.8f };
		constexpr auto life{ 4.0f };
		constexpr auto every{ 1.1f };
		constexpr auto entry_spacing{ 2.0f };
		constexpr auto base_x{ 15.0f };
		constexpr auto base_y{ 15.0f };
		constexpr auto h{ 18.0f };
		constexpr auto r{ 6.0f };
		constexpr auto handle_w{ 170.0f };

		static constexpr log_span k_row0[ ]{ { "[hit] ", log_tone::tag_hit }, { "csgoroll", log_tone::main }, { " in ", log_tone::dim }, { "head", log_tone::main }, { " for ", log_tone::dim }, { "138", log_tone::hit_value }, { " (0 hp)", log_tone::dim } };
		static constexpr log_span k_row1[ ]{ { "[hit] ", log_tone::tag_hit }, { "yeezee", log_tone::main }, { " in ", log_tone::dim }, { "chest", log_tone::main }, { " for ", log_tone::dim }, { "41", log_tone::hit_value }, { " (59 hp)", log_tone::dim } };
		static constexpr log_span k_row2[ ]{ { "[miss] ", log_tone::tag_miss }, { "recoil master", log_tone::main }, { " due to ", log_tone::dim }, { "spread", log_tone::miss_value } };
		static constexpr log_span k_row3[ ]{ { "[hit] ", log_tone::tag_hit }, { "lucian", log_tone::main }, { " in ", log_tone::dim }, { "stomach", log_tone::main }, { " for ", log_tone::dim }, { "27", log_tone::hit_value }, { " (73 hp)", log_tone::dim } };
		static constexpr log_span k_row4[ ]{ { "[hit] ", log_tone::tag_hit }, { "knifed ", log_tone::dim }, { "csgoroll", log_tone::main }, { " for ", log_tone::dim }, { "65", log_tone::hit_value }, { " (35 hp)", log_tone::dim } };
		static constexpr log_span k_row5[ ]{ { "[miss] ", log_tone::tag_miss }, { "yeezee", log_tone::main }, { " due to ", log_tone::dim }, { "resolver", log_tone::miss_value } };

		struct row { const log_span* spans; std::size_t count; };
		static constexpr row k_rows[ ]{
			{ k_row0, std::size( k_row0 ) }, { k_row1, std::size( k_row1 ) }, { k_row2, std::size( k_row2 ) },
			{ k_row3, std::size( k_row3 ) }, { k_row4, std::size( k_row4 ) }, { k_row5, std::size( k_row5 ) },
		};

		struct live { std::size_t row; float born; animation::spring offset; animation::fade alpha; bool snapped; float y_s; };
		static std::vector<live> lives{};
		static std::size_t next_row{};
		static float last_spawn{ -100.0f };

		static const auto t0 = std::chrono::steady_clock::now( );
		const auto now = std::chrono::duration<float>( std::chrono::steady_clock::now( ) - t0 ).count( );

		if ( now - last_spawn >= every )
		{
			last_spawn = now;
			live l{};
			l.row = next_row++ % std::size( k_rows );
			l.born = now;
			l.offset.set_stiffness( 260.0f );
			l.offset.set_damping( 18.0f );
			l.offset.snap( -16.0f );
			l.offset.set_target( 0.0f );
			l.alpha.fade_in( 0.25f );
			l.y_s = -1.0f;
			lives.push_back( std::move( l ) );
			if ( lives.size( ) > 5 )
				lives.erase( lives.begin( ) );
		}

		auto& cfg = settings::g_misc.m_impacts;
		auto block_x{ 0.0f };
		auto block_y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_hitlog" ), handle_w, h,
			base_x, base_y, cfg.log_pos_x.value, cfg.log_pos_y.value, block_x, block_y );

		if ( grabbable )
		{
			draw_list.rect( block_x - 4.0f, block_y - 2.0f, handle_w + 8.0f, h + 4.0f, s.accent, xdraw::corner_radius{ r } );
		}

		const auto dt = xdraw::delta_time( );
		auto y_target{ 0.0f };
		auto extent_w{ handle_w };
		for ( auto it = lives.begin( ); it != lives.end( ); )
		{
			const auto elapsed = now - it->born;
			if ( elapsed > life && it->alpha.finished( ) )
			{
				it = lives.erase( it );
				continue;
			}

			const auto leaving = elapsed > life * fade_ratio;
			if ( leaving && it->alpha.alpha( ) > 0.5f )
				it->alpha.fade_out( 0.3f );

			it->offset.update( );
			it->alpha.update( );
			if ( !it->snapped && it->offset.settled( ) )
			{
				it->offset.snap( 0.0f );
				it->snapped = true;
			}

			const auto alpha = it->alpha.alpha( );
			const auto slide_x = it->snapped ? 0.0f : it->offset.value( );
			if ( it->y_s < 0.0f ) it->y_s = y_target;
			it->y_s += ( y_target - it->y_s ) * std::min( 14.0f * dt, 1.0f );

			const auto& rw = k_rows[ it->row ];
			rendering::draw_log_line( draw_list, block_x + slide_x, block_y + it->y_s, h, rw.spans, rw.count, alpha );
			extent_w = std::max( extent_w, rendering::measure_log_line( rw.spans, rw.count ) + slide_x );

			y_target += ( h + entry_spacing ) * ( leaving ? alpha : 1.0f );
			++it;
		}

		// mesma area real que o impacts::render_logs informa no jogo
		rendering::hud_occupy( xui::fnv1a( "hud_hitlog" ), block_x, block_y, extent_w, std::max( h, y_target - entry_spacing ) );
	}

} // namespace

// ─── rendering::context (preview flavour) ────────────────────────────────────
namespace rendering {

	bool context::try_bind_ui_assets( )
	{
		if ( this->m_ui_assets_ready )
		{
			return true;
		}

		g_fonts.initialize( );

		this->m_ui_assets_ready = true;
		return true;
	}

	bool context::initialize( IDXGISwapChain* swap_chain )
	{
		if ( this->m_initialized )
		{
			return true;
		}

		if ( FAILED( swap_chain->GetDevice( __uuidof( ID3D11Device ), reinterpret_cast< void** >( &this->m_device ) ) ) )
		{
			return false;
		}

		this->m_device->GetImmediateContext( &this->m_context );

		DXGI_SWAP_CHAIN_DESC desc{};
		swap_chain->GetDesc( &desc );

		this->m_window = desc.OutputWindow;

		this->create_rtv( swap_chain );
		this->setup_zdraw( this->m_window );

		g_menu.initialize_graphics( );
		this->try_bind_ui_assets( );

		this->m_initialized = true;
		return true;
	}

	void context::shutdown( )
	{
		xdraw::set_viewport_size( 0, 0 );
		if ( this->m_rtv )
		{
			this->m_rtv->Release( );
			this->m_rtv = nullptr;
		}

		if ( this->m_context )
		{
			this->m_context->Release( );
			this->m_context = nullptr;
		}

		if ( this->m_device )
		{
			this->m_device->Release( );
			this->m_device = nullptr;
		}

		this->m_window = nullptr;
		this->m_initialized = false;
	}

	// teste: AMPHS_PREVIEW_DMG=1 (aim), 2 (aim+trigger, valores diferentes),
	// 3 (so trigger) liga o damage override do legit com tecla "segurada" pra
	// ver o indicador embaixo da mira e o numero na lista de binds.
	static void draw_demo_damage_override( xdraw::draw_list& dl )
	{
		static const auto s_mode = [ ]( ) { char b[ 8 ]{}; return GetEnvironmentVariableA( "AMPHS_PREVIEW_DMG", b, sizeof( b ) ) > 0 ? b[ 0 ] - '0' : 0; }( );
		auto& lb = settings::g_combat.m_legitbot;
		if ( s_mode > 0 )
		{
			static bool s_armed{};
			if ( !s_armed )
			{
				s_armed = true;
				lb.m_damage_indicator.enabled.value = true;
				for ( auto& g : lb.groups )
				{
					g.damage_override_value.value = 100;
					g.trigger_damage_override_value.value = s_mode == 2 ? 80 : 100;
					if ( s_mode != 3 )
					{
						g.damage_override.bind = { .key = VK_XBUTTON2, .mode = xui::bind_mode::hold_on };
						g.damage_override.armed = true;
					}
					if ( s_mode >= 2 )
					{
						g.trigger_damage_override.bind = { .key = VK_XBUTTON1, .mode = xui::bind_mode::hold_on };
						g.trigger_damage_override.armed = true;
					}
				}
			}

			// mira de referencia no centro
			const auto [vw, vh] = xdraw::viewport_size( );
			const auto cx = std::floor( static_cast< float >( vw ) * 0.5f );
			const auto cy = std::floor( static_cast< float >( vh ) * 0.5f );
			const auto white = xdraw::color{ 230, 230, 235, 255 };
			dl.rect_filled( cx - 7.0f, cy - 0.5f, 5.0f, 1.0f, white );
			dl.rect_filled( cx + 2.0f, cy - 0.5f, 5.0f, 1.0f, white );
			dl.rect_filled( cx - 0.5f, cy - 7.0f, 1.0f, 5.0f, white );
			dl.rect_filled( cx - 0.5f, cy + 2.0f, 1.0f, 5.0f, white );
		}

		if ( !lb.m_damage_indicator.enabled.value )
		{
			features::misc::damage_indicator::draw( dl, {} );
			return;
		}

		// sem arma no preview: grupo "rifle" (o mesmo que get_group devolve)
		const auto& g = lb.groups[ 3 ];
		features::misc::damage_indicator::state ds{};
		ds.aim = g.damage_override.value;
		ds.trig = g.trigger_damage_override.value;
		ds.aim_value = g.damage_override_value.value;
		ds.trig_value = g.trigger_damage_override_value.value;
		ds.demo = !ds.aim && !ds.trig && g_menu.is_open( );
		features::misc::damage_indicator::draw( dl, ds );
	}

	void context::on_present( IDXGISwapChain* swap_chain )
	{
		if ( !this->m_initialized )
		{
			if ( !this->initialize( swap_chain ) )
			{
				return;
			}
		}

		this->try_bind_ui_assets( );

		const auto clear = xdraw::color{ 16, 17, 20, 255 };
		const float rgba[ 4 ]{ clear.r / 255.0f, clear.g / 255.0f, clear.b / 255.0f, 1.0f };
		this->m_context->ClearRenderTargetView( this->m_rtv, rgba );
		this->m_context->OMSetRenderTargets( 1, &this->m_rtv, nullptr );

		// teste: AMPHS_PREVIEW_BACKDROP=<png/jpg> pinta um print do jogo atras de
		// tudo, num passe proprio — o blur do vidro copia o backbuffer, entao o
		// fundo tem que estar nele antes do frame do menu.
		{
			static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_backdrop{};
			static bool s_backdrop_read{};
			if ( !s_backdrop_read )
			{
				s_backdrop_read = true;
				char path[ MAX_PATH ]{};
				if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_BACKDROP", path, sizeof( path ) ) > 0 )
				{
					if ( auto* f = std::fopen( path, "rb" ) )
					{
						std::vector<std::byte> bytes{};
						std::fseek( f, 0, SEEK_END );
						bytes.resize( static_cast< std::size_t >( std::ftell( f ) ) );
						std::fseek( f, 0, SEEK_SET );
						std::fread( bytes.data( ), 1, bytes.size( ), f );
						std::fclose( f );
						s_backdrop = xdraw::load_texture( bytes );
					}
				}
			}
			if ( s_backdrop )
			{
				const auto [vw, vh] = xdraw::viewport_size( );
				xdraw::begin_frame( false );
				xdraw::get( xdraw::layer::bottom ).image( 0.0f, 0.0f, static_cast< float >( vw ), static_cast< float >( vh ), s_backdrop.Get( ) );
				xdraw::end_frame( );
			}
		}

		xdraw::begin_frame( true );
		{
			// mesma ordem do on_present real: widgets primeiro, menu por cima
			if ( g_context.ui_assets_ready( ) )
			{
				lua::on_paint( );
				g_widgets.draw( );
				draw_demo_hitlog( xdraw::get( ) );
				draw_demo_damage_override( xdraw::get( ) );
				features::esp::other::g_overlay.on_render( xdraw::get( ) );
			}

			g_menu.draw( );
		}
		xdraw::end_frame( );
	}

	void context::on_resize_buffers( )
	{
		xdraw::set_viewport_size( 0, 0 );
		if ( this->m_rtv )
		{
			this->m_rtv->Release( );
			this->m_rtv = nullptr;
		}
	}

	void context::on_resize_buffers_post( IDXGISwapChain* swap_chain )
	{
		this->create_rtv( swap_chain );
	}

	void context::create_rtv( IDXGISwapChain* swap_chain )
	{
		ID3D11Texture2D* back_buffer{ nullptr };
		if ( SUCCEEDED( swap_chain->GetBuffer( 0, __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &back_buffer ) ) ) )
		{
			this->m_device->CreateRenderTargetView( back_buffer, nullptr, &this->m_rtv );

			D3D11_TEXTURE2D_DESC back_buffer_desc{};
			back_buffer->GetDesc( &back_buffer_desc );
			xdraw::set_viewport_size( static_cast<int>( back_buffer_desc.Width ), static_cast<int>( back_buffer_desc.Height ) );

			D3D11_VIEWPORT viewport{};
			viewport.Width = static_cast< float >( back_buffer_desc.Width );
			viewport.Height = static_cast< float >( back_buffer_desc.Height );
			viewport.MaxDepth = 1.0f;
			this->m_context->RSSetViewports( 1, &viewport );

			back_buffer->Release( );
		}
	}

	void context::setup_zdraw( HWND window )
	{
		if ( !xdraw::initialize( this->m_device, this->m_context ) )
		{
			return;
		}

		xui::initialize( window );
	}

} // namespace rendering

// ─── Systems (no game entities outside CS2) ──────────────────────────────────
// local::get( ) e inline e devolve um snapshot zerado, entao o watermark ja pula
// sozinho ping/tickrate/velocity. So exists( ) precisa de corpo.
namespace systems {

	bool entities::exists( std::uintptr_t ) const { return false; }
	std::uintptr_t entities::lookup( std::uint32_t ) const { return 0; }
	std::vector<entities::cached> entities::get_by_type( entities::type ) const { return {}; }

	// sem client.dll nao ha schema para resolver; os call sites que usariam o
	// offset estao todos atras de checagens de entidade, que aqui sao falsas
	std::uint32_t schemas::lookup( const char*, std::uint32_t ) { return 0; }

	// corpos KV3 dos embutidos moram em materials.cpp (so na DLL)
	namespace material_presets {
		const char* builtin_kv( settings::esp::cham_ids ) { return nullptr; }
	}

} // namespace systems

namespace memory {

	std::string read_string( std::uintptr_t, std::uintptr_t ) { return {}; }

	namespace detail {

		// O jogo fica em memory.cpp (fora do preview); aqui basta a copia com SEH.
		bool safe_copy_from( void* out, std::uintptr_t address, std::size_t size ) noexcept
		{
			if ( !out || !address ) return false;
			__try { std::memcpy( out, reinterpret_cast< const void* >( address ), size ); return true; }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}

		bool safe_copy_to( std::uintptr_t address, const void* in, std::size_t size ) noexcept
		{
			if ( !in || !address ) return false;
			__try { std::memcpy( reinterpret_cast< void* >( address ), in, size ); return true; }
			__except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
		}

	} // namespace detail

} // namespace memory

namespace math {

	float vector3::length_2d( ) const noexcept { return 0.0f; }
	float vector3::length( ) const noexcept { return 0.0f; }
	vector3 vector3::operator-( const vector3& ) const noexcept { return {}; }

} // namespace math

// ─── Steam (no client running outside the game) ──────────────────────────────
namespace steam {

	std::uint64_t user::get_steam_id( ) { return 0; }
	int friends::get_medium_friend_avatar( std::uint64_t ) { return 0; }
	bool utils::get_image_size( int, std::uint32_t*, std::uint32_t* ) { return false; }
	bool utils::get_image_rgba( int, std::uint8_t*, int ) { return false; }

} // namespace steam

// ─── Features referenced by the menu tabs ────────────────────────────────────
namespace features::misc {

	std::vector<std::string> impacts::list_custom_sounds( ) { return {}; }
	std::string impacts::custom_sounds_directory_narrow( ) { return {}; }
	void impacts::play_custom_sound( std::string_view, float ) const {}

	// nomes demo so no AmphsPreview: da corpo ao "steal from" sem jogo rodando
	std::vector<other::match_player> other::list_match_players( )
	{
		return { { "csgoroll", true }, { "recoil master", true }, { "yeezee", false } };
	}

} // namespace features::misc

// performance mode (misc > other): o performance.cpp real mexe em convar do
// jogo e nao linka aqui; o card mostra numeros demo pro layout ser avaliado.
namespace features::misc::performance {

	readout get_readout( )
	{
		readout r{};
		r.valid = true;
		r.fps = 288.0f;
		r.avg_ms = 3.47f;
		r.low1_fps = 181.0f;
		r.worst_ms = 7.9f;
		r.cost_valid = true;
		r.cost_ms = { 0.21f, 0.08f, 0.05f, 0.03f };
		r.convars_applied = 6;
		return r;
	}

	void seed_toggles_from_preset( int ) {}
	bool toggles_match_preset( int ) { return true; }

} // namespace features::misc::performance

namespace features::changer {

	bool econ_item_system::initialize( ) { return false; }

	const econ_item_system::item_def* econ_item_system::find_def( std::int16_t ) const { return nullptr; }
	const econ_item_system::paint_kit* econ_item_system::find_paint_kit( int ) const { return nullptr; }
	const econ_item_system::skin_image* econ_item_system::get_skin_image( const std::string& ) { return nullptr; }
	const econ_item_system::skin_image* econ_item_system::get_skin_image( std::int16_t, int ) { return nullptr; }
	const econ_item_system::sticker_kit* econ_item_system::find_sticker_kit( int ) const { return nullptr; }
	const econ_item_system::keychain_def* econ_item_system::find_keychain( int ) const { return nullptr; }
	int econ_item_system::combined_rarity( std::int16_t, int ) const { return 0; }
	void econ_item_system::flush_skin_images( ) {}
	std::string weapon_models::desired_for( std::int16_t ) { return {}; }
	paintkit_colors::layout paintkit_colors::layout_for( std::int16_t, int paint_kit_id )
	{
		layout l{};
		if ( !paint_kit_id ) return l;
		l.count = 4;
		for ( auto i = 0; i < 4; ++i ) { l.kind[ i ] = picker_kind::slot; l.index[ i ] = static_cast< std::uint8_t >( i ); l.defaults[ i ] = 0xFF808080u; }
		return l;
	}
	std::uint32_t paintkit_colors::pattern_generation( ) { return 0; }
	void paintkit_colors::invalidate( ) {}
	// Editor de desenho no preview: nao ha VPK, entao o "pattern" e uma estampa
	// gerada aqui (faixas + degrade) so pra ter cor embaixo do pincel/balde.
	int paintkit_colors::pattern_pixels( int, int size, std::shared_ptr<const recolor::image>& out )
	{
		static std::shared_ptr<const recolor::image> made{};
		if ( !made || made->w != size )
		{
			recolor::image img{ size, size, std::vector<std::uint8_t>( static_cast< std::size_t >( size ) * size * 4 ) };
			for ( auto y = 0; y < size; ++y )
			{
				for ( auto x = 0; x < size; ++x )
				{
					auto* p = img.rgba.data( ) + ( static_cast< std::size_t >( y ) * size + x ) * 4;
					const auto band = ( ( x + y ) / ( size / 8 ) ) % 3;
					const auto ring = ( x - size / 2 ) * ( x - size / 2 ) + ( y - size / 2 ) * ( y - size / 2 ) < ( size / 5 ) * ( size / 5 );
					p[ 0 ] = static_cast< std::uint8_t >( ring ? 240 : band == 0 ? 106 : band == 1 ? 37 : 23 );
					p[ 1 ] = static_cast< std::uint8_t >( ring ? 56 : band == 0 ? 43 : band == 1 ? 184 : 21 );
					p[ 2 ] = static_cast< std::uint8_t >( ring ? 155 : band == 0 ? 217 : band == 1 ? 176 : 31 );
					p[ 3 ] = 255;
				}
			}
			made = std::make_shared<const recolor::image>( std::move( img ) );
		}
		out = made;
		return 2;
	}

} // namespace features::changer

namespace features::changer::equipment {
    bool request(const entry&) { return false; }
    bool request_skin(std::int16_t,const settings::changer::applied_skin&,int) { return false; }
    bool local_skin(std::uint64_t,settings::changer::applied_skin&) { return false; }
    bool is_local_item(std::uint64_t) { return false; }
    bool failed() { return false; }
    std::string status() { return "Open the menu in game to add inventory items."; }
    std::size_t owned_count() { return 0; }
    void clear_owned() {}
    void tick() {}
}

// ─── preview 3d ──────────────────────────────────────────────────────────────
// O AmphsPreview.exe roda o menu fora do jogo: nao ha Panorama, nao ha item
// nativo e nao ha client.dll pra hookar. O painel do preview aparece com a
// mensagem de status, que e o suficiente pra avaliar o layout aqui.
namespace features::preview {

	bool initialize( ID3D11Device*, ID3D11DeviceContext* ) { return false; }
	void shutdown( ) {}
	void process_main_thread( ) {}
	void tick_render_thread( ) {}
	void submit( const request& ) {}
	void keep_alive( ) {}
	void close( ) {}
	void warm_up( ) {}
	bool bone_uv( const char*, float&, float& ) { return false; }
	bool has_bone_projection( ) { return false; }
	std::uintptr_t preview_player_entity( ) { return 0; }
	frame get_occluded_frame( ) { return {}; }
	int comparison_side( std::uintptr_t ) { return -1; }
	std::uintptr_t comparison_scene_object( std::uintptr_t, std::uintptr_t ) { return 0; }
	void set_rotation( float, float ) {}
	void set_placement_seed( float, float, float, bool ) {}
	void placement_input( pointer_event, float, float, int ) {}
	placement_result get_placement( ) { return {}; }
	void set_placement_pick( float, float, bool ) {}

	frame get_frame( ) { return {}; }
	bool read_frame_pixels( std::vector<std::uint8_t>&, std::uint32_t&, std::uint32_t& ) { return false; }
	ID3D11ShaderResourceView* snapshot_frame( ) { return nullptr; }
	status get_status( ) { return status::uninitialized; }
	const char* status_text( ) { return "preview 3d indisponivel fora do jogo"; }

	request make_weapon_request( std::uint16_t def_index, const settings::changer::applied_skin& )
	{
		request req{};
		req.mode = presentation::weapon;
		req.def_index = def_index;
		return req;
	}

	request make_agent_request( std::uint16_t def_index )
	{
		request req{};
		req.mode = presentation::player;
		req.def_index = def_index;
		return req;
	}

} // namespace features::preview

// O chams nao linka no AmphsPreview (arrasta o pipeline de material do jogo),
// mas o menu chama este setter todo frame na aba Visuals.
namespace features::esp::player {

	void chams::set_preview_subtab( int ) {}
	// editor de presets (visuals > materials)
	void chams::set_preview_material( int, std::uint32_t ) {}

} // namespace features::esp::player

namespace features::esp::item {

	// card PREVIEW do world esp (o painel 3D nao existe fora do jogo)
	void chams::set_preview_group( int, int ) {}

} // namespace features::esp::item

namespace features::changer::random_loadout {
bool equip_both(std::int16_t, const settings::changer::applied_skin&) { return false; }
void request() {}
void on_round_start() {}
void tick() {}
void cancel() {}
bool active() { return false; }
std::string status() { return {}; }
}

namespace features::changer::synchronization { const char* status() { return "Waiting for a match"; } }

// C4 > bomb screen (menu.skins.cpp): sem jogo nao ha textura pra trocar.
namespace features::changer::bomb_code { std::string status() { return {}; } }

// Stickers > My images (menu.skins.cpp): a biblioteca (sticker_images_library.cpp)
// entra no preview; a parte do jogo (portador/troca de textura) nao existe aqui.
namespace features::changer::sticker_images {
int resolve_kit( int kit ) { return is_custom( kit ) ? 0 : kit; }
std::uint32_t generation( ) { return 0; }
std::string status( int ) { return {}; }
}

// world visuals > "rescan" (menu.world.cpp): no preview nao ha cena do jogo.
namespace features::world {
	void scene::request_material_rescan( ) {}
	bool scene::sun_world_dir( float* ) const { return false; }
	void kill_wave::preview( ) {}
	void screen_fx::fire_hit( ) {}
	void screen_fx::fire_movement( int ) {}
} // namespace features::world

// world > scene > night lights: status do popup (sem mapa no preview).
namespace features::world::night_lights {
	status get_status( ) { return {}; }
} // namespace features::world::night_lights

// world > scene > world theme: contador do popup (sem mapa no preview).
namespace features::world::world_theme {
	status_info status( ) { return {}; }
} // namespace features::world::world_theme

// ─── uv_scan no preview do menu ──────────────────────────────────────────────
// Sem jogo nao ha arma pra ler: o mapa pixel -> textura e inventado aqui (uma
// "arma" eliptica com a textura esticada de um lado e ondulada), pra pintura 3D
// do paint_editor.hpp rodar pelo mesmo caminho do jogo.
namespace features::preview::uv_scan {
	namespace {
		constexpr int k_stub_w{ 960 }, k_stub_h{ 310 };
		std::vector<std::uint16_t> g_stub_u{}, g_stub_v{};
		bool g_stub_on{};
	}

	void tick( bool wanted, std::uint64_t )
	{
		g_stub_on = wanted;
		if ( !wanted || !g_stub_u.empty( ) ) return;

		g_stub_u.assign( static_cast< std::size_t >( k_stub_w ) * k_stub_h, k_none );
		g_stub_v.assign( static_cast< std::size_t >( k_stub_w ) * k_stub_h, k_none );
		for ( auto y = 0; y < k_stub_h; ++y )
		{
			for ( auto x = 0; x < k_stub_w; ++x )
			{
				const auto nx = ( static_cast< float >( x ) + 0.5f ) / k_stub_w, ny = ( static_cast< float >( y ) + 0.5f ) / k_stub_h;
				const auto ex = ( nx - 0.5f ) / 0.47f, ey = ( ny - 0.5f ) / 0.44f;
				if ( ex * ex + ey * ey > 1.0f ) continue;

				const auto u = std::clamp( 0.06f + 0.88f * ( nx * nx * 0.55f + nx * 0.45f ), 0.0f, 1.0f );
				const auto v = std::clamp( 0.10f + 0.80f * ny + 0.04f * std::sin( nx * 9.0f ), 0.0f, 1.0f );
				const auto i = static_cast< std::size_t >( y ) * k_stub_w + x;
				g_stub_u[ i ] = static_cast< std::uint16_t >( u * 65534.0f );
				g_stub_v[ i ] = static_cast< std::uint16_t >( v * 65534.0f );
			}
		}
	}

	state current( ) { return g_stub_on && !g_stub_u.empty( ) ? state::ready : state::off; }
	float progress( ) { return 1.0f; }
	const char* error( ) { return ""; }

	bool get( surface& out )
	{
		if ( !g_stub_on || g_stub_u.empty( ) ) return false;
		out = { k_stub_w, k_stub_h, g_stub_u.data( ), g_stub_v.data( ) };
		return true;
	}
}
