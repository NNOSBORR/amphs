#include <pch/pch.hpp>
#include <core/features/world/night_lights.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/features/movement/recorder.hpp>
#include <core/features/movement/recorder_feedback.hpp>
#include <core/features/movement/player_trail.hpp>
#include <core/features/movement/pixel_surf_spots.hpp>
#include <core/features/misc/performance.hpp>
#include <core/features/misc/flash_guard.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/features/esp/glow_outline.hpp>
#include <core/features/esp/aura.hpp>
#include <core/features/world/smoke_alpha.hpp>
#include <core/features/world/flash_color.hpp>

#include <core/lua/lua.hpp>
#include "../rendering.hpp"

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
		features::movement::recorder::feedback::shutdown();
		xdraw::set_viewport_size( 0, 0 );
		features::world::g_postfx.shutdown( );
		features::world::sky_shader::shutdown( );
		features::esp::glow_outline::shutdown( );
		features::esp::aura::shutdown( );
		features::world::smoke_alpha::shutdown( );
		features::world::flash_color::shutdown( );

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

	void context::on_present( IDXGISwapChain* swap_chain )
	{
		if ( !this->m_initialized ) [[unlikely]]
		{
			if ( !this->initialize( swap_chain ) ) [[unlikely]]
			{
				return;
			}
		}

		this->try_bind_ui_assets( );
		features::misc::g_dlight.on_present( );

		// PostFX (motion blur + chromatic aberration) roda ANTES do xdraw/menu
		// pra que o borrado nao suje o menu/ESP.
		// Shader sky: compilacao/cubemap/decisao de caminho antes do postfx (que
		// desenha o caminho de tela dele).
		features::world::sky_shader::on_present( this->m_device, this->m_context );
		features::esp::glow_outline::on_present( this->m_device, this->m_context );
		features::world::smoke_alpha::on_present( this->m_device, this->m_context );
		features::world::flash_color::on_present( this->m_device, this->m_context );
		// Aura: composta antes do postfx (looks/crt passam por cima dela); vira o frame dela.
		{
			ID3D11Texture2D* back_buffer{};
			if ( FAILED( swap_chain->GetBuffer( 0, __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &back_buffer ) ) ) )
				back_buffer = nullptr;
			features::esp::aura::apply_present( this->m_device, this->m_context, back_buffer, this->m_rtv );
			if ( back_buffer ) back_buffer->Release( );
		}
		features::world::g_postfx.apply( swap_chain, this->m_device, this->m_context, this->m_rtv );

		m_context->OMSetRenderTargets( 1, &this->m_rtv, nullptr );

		xdraw::begin_frame( true );
		{
			auto& dl = xdraw::get( xdraw::layer::bottom );
			features::esp::player::g_footprints.on_render( dl );
			features::esp::player::g_sound.on_render( dl );

			if ( this->m_ui_assets_ready && systems::g_local.get( ).is_valid( ) && systems::g_view.has_camera( ) )
			{
				features::misc::g_impacts.on_render_early( dl );
				features::movement::g_edgebug.on_render( dl );
				features::movement::g_blockbot.on_render( dl );
				features::movement::pixel_surf_spots::draw( dl );
				features::movement::recorder::draw_world( dl );
				{
					const auto local = systems::g_local.get( );
					features::movement::player_trail::draw( dl, local.pawn, local.is_alive );
				}
				features::esp::item::g_overlay.on_render( dl );
				features::misc::g_chicken.on_render( dl );
				features::misc::custom_pet::on_render( dl );
				features::esp::projectile::g_overlay.on_render( dl, xdraw::get( xdraw::layer::middle ) );
				features::esp::player::g_overlay.on_render( dl );
				features::misc::g_projectile_trajectory.on_render( dl );
				features::misc::g_grenade_helper.on_render( dl );
				features::misc::g_flash_guard.on_render( dl );
				if ( !features::misc::k_grenade_aim_retired )
					features::misc::g_grenade_aim.on_render( dl );
				features::combat::g_legit.on_render( dl );
				features::misc::g_impacts.on_render( dl );
				features::misc::g_hud.on_render( dl );
				features::misc::g_buy_log.on_render( dl );
				features::esp::other::g_overlay.on_render( dl );
			}

			// scripts Lua desenham na camada de baixo (junto do ESP, sob o menu)
			if ( this->m_ui_assets_ready )
			{
				lua::on_paint( );
				g_widgets.draw( );
				// performance mode: fps / frametime / 1% low (+ custo do amphs)
				features::misc::performance::on_render( dl );
			}

			g_menu.draw( );
			if ( this->m_ui_assets_ready )
				features::movement::recorder::feedback::draw( xdraw::get( xdraw::layer::top ) );
		}
		xdraw::end_frame( );
	}

	void context::on_resize_buffers( )
	{
		xdraw::set_viewport_size( 0, 0 );
		features::world::g_postfx.on_resize( );
		features::world::sky_shader::on_resize( );
		features::esp::glow_outline::on_resize( );
		features::esp::aura::on_resize( );
		features::world::smoke_alpha::on_resize( );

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
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.Width = static_cast< float >( back_buffer_desc.Width );
			viewport.Height = static_cast< float >( back_buffer_desc.Height );
			viewport.MinDepth = 0.0f;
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
