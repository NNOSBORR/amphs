#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/logging/logging.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>

#include "../flashlight.hpp"
#include "../deep_snow.hpp"
#include "postfx/postfx_vs.inc"
#include "postfx/postfx_ps_flashlight.inc"

namespace features::world::flashlight {

	namespace {

		// Publicado pela thread do jogo, lido pela de render.
		struct params
		{
			float color[ 3 ]{ 1.0f, 1.0f, 1.0f };
			float gain{};        // brilho (ganho do albedo vs exposicao do frame)
			float cos_outer{};   // borda externa do cone
			float cos_inner{};   // onde a luz e cheia
			float reach{ 700.0f };
			float fade{};        // 0..1 liga/desliga suave
		};
		std::mutex g_mutex{};
		params g_params{};
		std::atomic<bool> g_wanted{};
		float g_fade{};
		std::chrono::steady_clock::time_point g_last_tick{};

		// Espelho do cbuffer FlashCB (b0) do shader.
		struct flash_cb
		{
			float info[ 4 ];    // x has_exposure, y gain, z cos_outer, w cos_inner
			float color[ 4 ];   // rgb cor, w reach
			float origin[ 4 ];  // xyz origem do cone rel. ao olho (right, up, fwd), w fade
		};
		static_assert( sizeof( flash_cb ) == 3 * 16 );

		struct gpu_res
		{
			ID3D11Device* device{};
			ID3D11VertexShader* vs{};
			ID3D11PixelShader* ps{};
			ID3D11Buffer* cb{};
			ID3D11BlendState* blend{};
			ID3D11RasterizerState* raster{};
			bool failed{};
		} g_res{};

		template <typename T> void release( T*& p ) { if ( p ) { p->Release( ); p = nullptr; } }
		void release_res( )
		{
			release( g_res.vs ); release( g_res.ps ); release( g_res.cb ); release( g_res.blend ); release( g_res.raster );
			g_res.device = nullptr;
			g_res.failed = false;
		}

		[[nodiscard]] bool gun_in_hands( )
		{
			const auto& ctx = combat::g_shared.ctx( );
			return ctx.valid && ctx.weapon_type >= cstypes::weapon_type::pistol && ctx.weapon_type <= cstypes::weapon_type::lmg;
		}

	} // namespace

	void on_frame_stage( )
	{
		const auto& cfg = settings::g_misc.m_flashlight;
		const auto local = systems::g_local.get( );

		// faca/granada/C4 apagam a lanterna (pedido 10-13: "funciona ate com faca")
		auto on = cfg.enabled.value && local.pawn && local.is_alive;
		if ( on && !cfg.all_weapons.value )
		{
			on = gun_in_hands( );
		}

		// liga/desliga em ~0,12 s (troca de arma nao pisca)
		const auto now = std::chrono::steady_clock::now( );
		auto dt = g_last_tick.time_since_epoch( ).count( ) ? std::chrono::duration<float>( now - g_last_tick ).count( ) : 0.0f;
		g_last_tick = now;
		dt = std::clamp( dt, 0.0f, 0.1f );
		const auto step = dt / 0.12f;
		g_fade = std::clamp( g_fade + ( on ? step : -step ), 0.0f, 1.0f );

		params p{};
		p.fade = g_fade;
		if ( cfg.rainbow.value )
		{
			// matiz girando (voltas/s), saturacao cheia
			const auto t = std::chrono::duration<float>( now.time_since_epoch( ) ).count( );
			auto h = std::fmod( t * std::clamp( cfg.rainbow_speed.value, 0.05f, 5.0f ), 1.0f ) * 6.0f;
			const auto x = 1.0f - std::fabs( std::fmod( h, 2.0f ) - 1.0f );
			float r{}, g{}, b{};
			switch ( static_cast< int >( h ) )
			{
			case 0: r = 1.0f; g = x; break;
			case 1: r = x; g = 1.0f; break;
			case 2: g = 1.0f; b = x; break;
			case 3: g = x; b = 1.0f; break;
			case 4: r = x; b = 1.0f; break;
			default: r = 1.0f; b = x; break;
			}
			p.color[ 0 ] = r; p.color[ 1 ] = g; p.color[ 2 ] = b;
		}
		else
		{
			const auto& c = cfg.color.value;
			p.color[ 0 ] = c.r / 255.0f;
			p.color[ 1 ] = c.g / 255.0f;
			p.color[ 2 ] = c.b / 255.0f;
		}
		// brightness %: 100% = ~8x a exposicao do frame no albedo (bem acima do
		// ambiente de dia; a borda suave e a queda com a distancia evitam estourar).
		// Vai ate 200% (pedido 10-13: mais luz).
		p.gain = 8.0f * std::clamp( cfg.brightness.value, 1.0f, 200.0f ) / 100.0f;
		// size %: meio-angulo do cone 3..27 graus (80% = 12,6: disco de ~1/4 da
		// tela, como no video; 200% = quase meia tela); 40% de dentro pra fora e
		// a borda suave
		constexpr float k_deg = 3.14159265f / 180.0f;
		const auto half = ( 3.0f + 0.12f * std::clamp( cfg.size.value, 1.0f, 200.0f ) ) * k_deg;
		p.cos_outer = std::cos( half );
		p.cos_inner = std::cos( half * 0.6f );
		p.reach = std::clamp( cfg.reach.value, 100.0f, 3000.0f );

		{
			const std::scoped_lock lock( g_mutex );
			g_params = p;
		}
		g_wanted.store( g_fade > 0.001f, std::memory_order_release );
	}

	bool gpu_wanted( )
	{
		return g_wanted.load( std::memory_order_acquire );
	}

	bool draw_gpu( const deep_snow::draw_ctx& c )
	{
		if ( !c.context || !c.device || !c.rtv || !c.lin_srv || !c.depth_cb || !c.width || !c.height ) return false;
		params p{};
		{
			const std::scoped_lock lock( g_mutex );
			p = g_params;
		}
		if ( p.fade <= 0.001f ) return false;

		if ( g_res.device != c.device )
		{
			release_res( );
			g_res.device = c.device;
		}
		if ( g_res.failed ) return false;
		if ( !g_res.ps )
		{
			D3D11_BUFFER_DESC bd{};
			bd.ByteWidth = sizeof( flash_cb );
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			D3D11_BLEND_DESC bl{};
			auto& rt = bl.RenderTarget[ 0 ];
			rt.BlendEnable = TRUE;
			rt.SrcBlend = D3D11_BLEND_ONE; rt.DestBlend = D3D11_BLEND_ONE; rt.BlendOp = D3D11_BLEND_OP_ADD;
			rt.SrcBlendAlpha = D3D11_BLEND_ZERO; rt.DestBlendAlpha = D3D11_BLEND_ONE; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			D3D11_RASTERIZER_DESC rd{};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = TRUE;
			const bool ok = SUCCEEDED( c.device->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g_res.vs ) )
				&& SUCCEEDED( c.device->CreatePixelShader( g_postfx_ps_flashlight_bytecode, sizeof( g_postfx_ps_flashlight_bytecode ), nullptr, &g_res.ps ) )
				&& SUCCEEDED( c.device->CreateBuffer( &bd, nullptr, &g_res.cb ) )
				&& SUCCEEDED( c.device->CreateBlendState( &bl, &g_res.blend ) )
				&& SUCCEEDED( c.device->CreateRasterizerState( &rd, &g_res.raster ) );
			if ( !ok )
			{
				release_res( );
				g_res.device = c.device;
				g_res.failed = true;
				diag::writef( diag::level::warning, "[flashlight] shader pass: D3D resources failed" );
				return false;
			}
			diag::writef( diag::level::info, "[flashlight] shader pass ready" );
		}

		flash_cb cb{};
		cb.info[ 0 ] = c.exposure_srv ? 1.0f : 0.0f;
		cb.info[ 1 ] = p.gain;
		cb.info[ 2 ] = p.cos_outer;
		cb.info[ 3 ] = p.cos_inner;
		cb.color[ 0 ] = p.color[ 0 ]; cb.color[ 1 ] = p.color[ 1 ]; cb.color[ 2 ] = p.color[ 2 ];
		cb.color[ 3 ] = p.reach;
		// origem do cone um pouco a direita e abaixo do olho (lanterna na arma):
		// no chao o disco vira uma elipse leve, como no video
		cb.origin[ 0 ] = 6.0f; cb.origin[ 1 ] = -4.0f; cb.origin[ 2 ] = 0.0f;
		cb.origin[ 3 ] = p.fade;
		D3D11_MAPPED_SUBRESOURCE map{};
		if ( FAILED( c.context->Map( g_res.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map ) ) ) return false;
		std::memcpy( map.pData, &cb, sizeof( cb ) );
		c.context->Unmap( g_res.cb, 0 );

		// Estado do PS/OM/RS e' salvo/restaurado por quem chama (postfx_depth).
		D3D11_VIEWPORT vp{};
		vp.Width = static_cast<float>( c.width );
		vp.Height = static_cast<float>( c.height );
		vp.MaxDepth = 1.0f;
		c.context->OMSetRenderTargets( 1, &c.rtv, nullptr );
		c.context->RSSetViewports( 1, &vp );
		c.context->RSSetState( g_res.raster );
		c.context->GSSetShader( nullptr, nullptr, 0 );
		c.context->HSSetShader( nullptr, nullptr, 0 );
		c.context->DSSetShader( nullptr, nullptr, 0 );
		c.context->VSSetShader( g_res.vs, nullptr, 0 );
		c.context->PSSetShader( g_res.ps, nullptr, 0 );
		ID3D11ShaderResourceView* srvs[ 5 ]{ c.scene_srv, nullptr, c.exposure_srv, nullptr, c.lin_srv };
		c.context->PSSetShaderResources( 0, 5, srvs );
		ID3D11SamplerState* smps[ 2 ]{ c.smp_linear, c.smp_point };
		c.context->PSSetSamplers( 0, 2, smps );
		ID3D11Buffer* cbs[ 2 ]{ g_res.cb, c.depth_cb };
		c.context->PSSetConstantBuffers( 0, 2, cbs );
		const FLOAT factor[ 4 ]{};
		c.context->OMSetBlendState( g_res.blend, factor, 0xffffffff );
		c.context->OMSetDepthStencilState( nullptr, 0 );
		c.context->IASetInputLayout( nullptr );
		c.context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		c.context->Draw( 3, 0 );
		ID3D11ShaderResourceView* nulls[ 5 ]{};
		c.context->PSSetShaderResources( 0, 5, nulls );
		return true;
	}

} // namespace features::world::flashlight
