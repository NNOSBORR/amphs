#define NOMINMAX
#include <pch/pch.hpp>

#include "xdraw.hpp"

#include <wincodec.h>
#include <algorithm>
#include <string>
#include <numbers>
#include <memory>
#include <atomic>

#include "dependencies/freetype/include.hpp"
#include "dependencies/nanosvg/include.hpp"

#include "dependencies/fonts.hpp"
#include "dependencies/shaders.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// pixel shader do vidro liquido (fonte: dependencies/glass_ps.hlsl, fxc -> .inc)
namespace xdraw::glass_shader {
#include "dependencies/glass_ps.inc"
} // namespace xdraw::glass_shader

namespace xdraw {

	using Microsoft::WRL::ComPtr;

	namespace detail {
		// One atomic value keeps width/height coherent for game-thread projection.
		std::atomic<std::uint64_t> output_size{};

		struct state
		{
			ComPtr<ID3D11Device> device{};
			ComPtr<ID3D11DeviceContext> context{};

			ComPtr<ID3D11Buffer> vb{};
			ComPtr<ID3D11Buffer> ib{};
			ComPtr<ID3D11Buffer> cb{};
			std::uint32_t vb_capacity{};
			std::uint32_t ib_capacity{};

			ComPtr<ID3D11VertexShader> vs{};
			ComPtr<ID3D11PixelShader> ps{};
			ComPtr<ID3D11PixelShader> mask_ps{};
			ComPtr<ID3D11InputLayout> layout{};
			ComPtr<ID3D11RasterizerState> rasterizer{};
			ComPtr<ID3D11BlendState> blend{};
			ComPtr<ID3D11DepthStencilState> depth{};
			ComPtr<ID3D11SamplerState> sampler{};

			ComPtr<ID3D11Texture2D> white_tex{};
			ComPtr<ID3D11ShaderResourceView> white_srv{};

			draw_list lists[ 3 ]{};

			std::vector<std::unique_ptr<font>> fonts{};
			float text_scale{ 1.0f };
			std::vector<font*> font_stack{};

			font* primary_font{};
			font* math_font{};

			LARGE_INTEGER perf_freq{};
			LARGE_INTEGER last_time{};
			float dt{};
			float fps{};
			float time_scale{ 1.0f }; // set_time_scale (menu: velocidade das animacoes)

			static constexpr auto k_blur_iterations{ 4 };
			int blur_levels{ k_blur_iterations }; // set_blur_strength: 0 = sem blur

			struct blur_level
			{
				ComPtr<ID3D11Texture2D> tex{};
				ComPtr<ID3D11RenderTargetView> rtv{};
				ComPtr<ID3D11ShaderResourceView> srv{};
				int w{};
				int h{};
			};

			blur_level blur_chain[ k_blur_iterations ]{};
			ComPtr<ID3D11Texture2D> blur_scene_tex{};
			ComPtr<ID3D11ShaderResourceView> blur_scene_srv{};
			ComPtr<ID3D11VertexShader> blur_vs{};
			ComPtr<ID3D11PixelShader> blur_downsample_ps{};
			ComPtr<ID3D11PixelShader> blur_upsample_ps{};
			ComPtr<ID3D11Buffer> blur_cb{};
			ComPtr<ID3D11BlendState> blur_blend{};
			ComPtr<ID3D11RasterizerState> blur_rasterizer{};
			int blur_cached_w{};
			int blur_cached_h{};

			ComPtr<ID3D11Texture2D> glow_tex{};
			ComPtr<ID3D11RenderTargetView> glow_rtv{};
			ComPtr<ID3D11ShaderResourceView> glow_srv{};
			ComPtr<ID3D11BlendState> glow_additive_blend{};

			draw_list glow_lists[ 3 ]{};

			// vidro liquido (rect_filled_blurred): shader proprio + um bloco de
			// parametros por retangulo. Sem o shader, ou com enabled = false, o
			// vidro sai pelo caminho antigo (blur + tinta por cima).
			ComPtr<ID3D11PixelShader> glass_ps{};
			ComPtr<ID3D11Buffer> glass_cb{};
			// Padrao conferido no AmphsPreview em 2026-11-10 (cards, ilha, pilulas,
			// popup, escala 125%): discreto, sem lente de aumento.
			glass_style glass{
				.enabled = true,
				.refraction = 20.0f,
				.band = 13.0f,
				.chroma = 2.5f,
				.clarity = 0.40f,
				.edge = 0.80f,
				.edge_width = 1.25f,
				.back_light = 0.22f,
				.sheen = 0.18f,
				.inner_shadow = 0.16f,
				.ink_thin = 0.50f,
				.light_x = -0.55f,
				.light_y = -0.83f,
				.glow_radius = 90.0f,
			};
			glass_fx fx{};
		};

		static state g{};

		static constexpr std::uint32_t k_initial_vb_size{ 64u * 1024u * sizeof( vertex ) };
		static constexpr std::uint32_t k_initial_ib_size{ 128u * 1024u * sizeof( std::uint32_t ) };

		static bool create_buffer( ID3D11Device* dev, ComPtr<ID3D11Buffer>& buf, std::uint32_t size, D3D11_BIND_FLAG bind )
		{
			D3D11_BUFFER_DESC desc{};
			desc.ByteWidth = size;
			desc.Usage = D3D11_USAGE_DYNAMIC;
			desc.BindFlags = bind;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			return SUCCEEDED( dev->CreateBuffer( &desc, nullptr, &buf ) );
		}

		static bool grow_buffer( ComPtr<ID3D11Buffer>& buf, std::uint32_t& capacity, std::uint32_t required, D3D11_BIND_FLAG bind )
		{
			if ( required <= capacity )
			{
				return true;
			}

			capacity = std::max( capacity * 2u, required );
			buf.Reset( );
			return create_buffer( g.device.Get( ), buf, capacity, bind );
		}

		static bool create_shaders( )
		{
			HRESULT hr{};

			hr = g.device->CreateVertexShader( shaders::vs_bytecode, sizeof( shaders::vs_bytecode ), nullptr, &g.vs );
			if ( FAILED( hr ) )
			{
				return false;
			}

			hr = g.device->CreatePixelShader( shaders::ps_bytecode, sizeof( shaders::ps_bytecode ), nullptr, &g.ps );
			// opcional: sem ele a silhueta cai no shader normal (so perde o glow do preview)
			if ( SUCCEEDED( hr ) )
			{
				g.device->CreatePixelShader( shaders::mask_ps_bytecode, sizeof( shaders::mask_ps_bytecode ), nullptr, &g.mask_ps );
			}
			if ( FAILED( hr ) )
			{
				return false;
			}

			D3D11_INPUT_ELEMENT_DESC input_desc[ ]
			{
				{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof( vertex, pos ), D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof( vertex, uv ), D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof( vertex, col ), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};

			hr = g.device->CreateInputLayout( input_desc, 3, shaders::vs_bytecode, sizeof( shaders::vs_bytecode ), &g.layout );

			return SUCCEEDED( hr );
		}

		static bool create_states( )
		{
			D3D11_RASTERIZER_DESC rd{};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.ScissorEnable = TRUE;
			rd.DepthClipEnable = TRUE;

			if ( FAILED( g.device->CreateRasterizerState( &rd, &g.rasterizer ) ) )
			{
				return false;
			}

			D3D11_BLEND_DESC bd{};
			bd.RenderTarget[ 0 ].BlendEnable = TRUE;
			bd.RenderTarget[ 0 ].SrcBlend = D3D11_BLEND_SRC_ALPHA;
			bd.RenderTarget[ 0 ].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
			bd.RenderTarget[ 0 ].BlendOp = D3D11_BLEND_OP_ADD;
			bd.RenderTarget[ 0 ].SrcBlendAlpha = D3D11_BLEND_ONE;
			bd.RenderTarget[ 0 ].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
			bd.RenderTarget[ 0 ].BlendOpAlpha = D3D11_BLEND_OP_ADD;
			bd.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

			if ( FAILED( g.device->CreateBlendState( &bd, &g.blend ) ) )
			{
				return false;
			}

			D3D11_DEPTH_STENCIL_DESC dd{};
			dd.DepthEnable = FALSE;

			if ( FAILED( g.device->CreateDepthStencilState( &dd, &g.depth ) ) )
			{
				return false;
			}

			D3D11_SAMPLER_DESC sd{};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
			sd.MaxLOD = D3D11_FLOAT32_MAX;

			return SUCCEEDED( g.device->CreateSamplerState( &sd, &g.sampler ) );
		}

		static bool create_white_texture( )
		{
			D3D11_TEXTURE2D_DESC td{};
			td.Width = 1;
			td.Height = 1;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_IMMUTABLE;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			const auto white{ 0xffffffffu };
			D3D11_SUBRESOURCE_DATA init{ &white, 4, 0 };

			if ( FAILED( g.device->CreateTexture2D( &td, &init, &g.white_tex ) ) )
			{
				return false;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
			sv.Format = td.Format;
			sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sv.Texture2D.MipLevels = 1;

			return SUCCEEDED( g.device->CreateShaderResourceView( g.white_tex.Get( ), &sv, &g.white_srv ) );
		}

		// ------------------------------------------------------------ vidro liquido
#ifdef AMPHS_PREVIEW
		// So no AmphsPreview: AMPHS_XDRAW_PROF=<arquivo> mede o custo do end_frame
		// (GPU por timestamp query + CPU do envio) e grava a media a cada 240 frames.
		struct prof_state
		{
			static constexpr auto k_sets{ 4 };
			bool checked{};
			bool on{};
			char path[ MAX_PATH ]{};
			ComPtr<ID3D11Query> disjoint[ k_sets ]{};
			ComPtr<ID3D11Query> t0[ k_sets ]{};
			ComPtr<ID3D11Query> t1[ k_sets ]{};
			bool pending[ k_sets ]{};
			int cur{};
			LARGE_INTEGER cpu_begin{};
			double gpu_ms{};
			double cpu_ms{};
			int gpu_samples{};
			int frames{};
			int blur_passes{};
			int glass_rects{};
		};

		static prof_state prof{};

		static void prof_begin( )
		{
			if ( !prof.checked )
			{
				prof.checked = true;
				const auto n = GetEnvironmentVariableA( "AMPHS_XDRAW_PROF", prof.path, sizeof( prof.path ) );
				prof.on = n > 0 && n < sizeof( prof.path );

				const D3D11_QUERY_DESC dj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
				const D3D11_QUERY_DESC ts{ D3D11_QUERY_TIMESTAMP, 0 };
				for ( auto i = 0; prof.on && i < prof_state::k_sets; ++i )
				{
					if ( FAILED( g.device->CreateQuery( &dj, &prof.disjoint[ i ] ) )
						|| FAILED( g.device->CreateQuery( &ts, &prof.t0[ i ] ) )
						|| FAILED( g.device->CreateQuery( &ts, &prof.t1[ i ] ) ) )
					{
						prof.on = false;
					}
				}
			}

			if ( !prof.on )
			{
				return;
			}

			// colhe o conjunto mais antigo (4 frames atras) antes de reusar
			const auto k = prof.cur;
			if ( prof.pending[ k ] )
			{
				D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
				UINT64 a{}, b{};
				if ( g.context->GetData( prof.disjoint[ k ].Get( ), &dj, sizeof( dj ), 0 ) == S_OK
					&& g.context->GetData( prof.t0[ k ].Get( ), &a, sizeof( a ), 0 ) == S_OK
					&& g.context->GetData( prof.t1[ k ].Get( ), &b, sizeof( b ), 0 ) == S_OK
					&& !dj.Disjoint && dj.Frequency > 0 && b >= a )
				{
					prof.gpu_ms += static_cast< double >( b - a ) * 1000.0 / static_cast< double >( dj.Frequency );
					++prof.gpu_samples;
				}

				prof.pending[ k ] = false;
			}

			g.context->Begin( prof.disjoint[ k ].Get( ) );
			g.context->End( prof.t0[ k ].Get( ) );
			QueryPerformanceCounter( &prof.cpu_begin );
		}

		static void prof_end( )
		{
			if ( !prof.on )
			{
				return;
			}

			LARGE_INTEGER now{};
			QueryPerformanceCounter( &now );
			if ( g.perf_freq.QuadPart > 0 )
			{
				prof.cpu_ms += static_cast< double >( now.QuadPart - prof.cpu_begin.QuadPart ) * 1000.0 / static_cast< double >( g.perf_freq.QuadPart );
			}

			const auto k = prof.cur;
			g.context->End( prof.t1[ k ].Get( ) );
			g.context->End( prof.disjoint[ k ].Get( ) );
			prof.pending[ k ] = true;
			prof.cur = ( k + 1 ) % prof_state::k_sets;

			if ( ++prof.frames < 240 )
			{
				return;
			}

			FILE* f{};
			if ( fopen_s( &f, prof.path, "a" ) == 0 && f )
			{
				const auto frames = static_cast< double >( prof.frames );
				std::fprintf( f, "glass=%d frames=%d gpu_ms=%.4f gpu_n=%d cpu_ms=%.4f blur_passes=%.2f glass_rects=%.2f\n",
					g.glass.enabled && g.glass_ps ? 1 : 0, prof.frames,
					prof.gpu_samples > 0 ? prof.gpu_ms / static_cast< double >( prof.gpu_samples ) : -1.0, prof.gpu_samples,
					prof.cpu_ms / frames, static_cast< double >( prof.blur_passes ) / frames, static_cast< double >( prof.glass_rects ) / frames );
				std::fclose( f );
			}

			prof.gpu_ms = 0.0;
			prof.cpu_ms = 0.0;
			prof.gpu_samples = 0;
			prof.frames = 0;
			prof.blur_passes = 0;
			prof.glass_rects = 0;
		}

		// So no AmphsPreview: AMPHS_GLASS="on=1,refr=14,band=12,..." ajusta o estilo
		// do vidro sem recompilar (afinar por print).
		static void apply_glass_env( )
		{
			char buf[ 512 ]{};
			const auto n = GetEnvironmentVariableA( "AMPHS_GLASS", buf, sizeof( buf ) );
			if ( n == 0 || n >= sizeof( buf ) )
			{
				return;
			}

			auto& s = g.glass;
			struct entry
			{
				const char* key;
				float* value;
			};
			const entry table[ ]
			{
				{ "refr", &s.refraction }, { "band", &s.band }, { "chroma", &s.chroma }, { "clarity", &s.clarity },
				{ "edge", &s.edge }, { "edgew", &s.edge_width }, { "back", &s.back_light }, { "sheen", &s.sheen },
				{ "shadow", &s.inner_shadow }, { "thin", &s.ink_thin }, { "lx", &s.light_x }, { "ly", &s.light_y },
				{ "glowr", &s.glow_radius },
			};

			const char* p = buf;
			while ( *p )
			{
				const char* eq = std::strchr( p, '=' );
				if ( !eq )
				{
					break;
				}

				const std::string_view key{ p, static_cast< std::size_t >( eq - p ) };
				char* end{};
				const auto v = std::strtof( eq + 1, &end );

				if ( key == "on" )
				{
					s.enabled = v != 0.0f;
				}

				for ( const auto& e : table )
				{
					if ( key == e.key )
					{
						*e.value = v;
					}
				}

				p = end;
				while ( *p == ',' || *p == ';' || *p == ' ' )
				{
					++p;
				}
			}
		}
#endif

		// Opcional: se o shader/buffer nao sair, o vidro fica no caminho antigo.
		static void create_glass_resources( )
		{
			const void* code = glass_shader::glass_ps_bytecode;
			std::size_t size = sizeof( glass_shader::glass_ps_bytecode );

#ifdef AMPHS_PREVIEW
			apply_glass_env( );

			// AMPHS_GLASS_CSO=<.cso do fxc>: testa o shader sem recompilar o preview
			std::vector<char> cso{};
			{
				char path[ MAX_PATH ]{};
				const auto n = GetEnvironmentVariableA( "AMPHS_GLASS_CSO", path, sizeof( path ) );
				if ( n > 0 && n < sizeof( path ) )
				{
					const auto file = CreateFileA( path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr );
					if ( file != INVALID_HANDLE_VALUE )
					{
						const auto len = GetFileSize( file, nullptr );
						if ( len != INVALID_FILE_SIZE && len > 0 )
						{
							cso.resize( len );
							DWORD got{};
							if ( !ReadFile( file, cso.data( ), len, &got, nullptr ) || got != len )
							{
								cso.clear( );
							}
						}

						CloseHandle( file );
					}
				}
			}

			if ( !cso.empty( ) )
			{
				code = cso.data( );
				size = cso.size( );
			}
#endif

			g.glass_ps.Reset( );
			g.glass_cb.Reset( );

			if ( FAILED( g.device->CreatePixelShader( code, size, nullptr, &g.glass_ps ) ) )
			{
				g.glass_ps.Reset( );
				return;
			}

			D3D11_BUFFER_DESC cbd{};
			cbd.ByteWidth = sizeof( float ) * 32;
			cbd.Usage = D3D11_USAGE_DYNAMIC;
			cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

			if ( FAILED( g.device->CreateBuffer( &cbd, nullptr, &g.glass_cb ) ) )
			{
				g.glass_ps.Reset( );
				g.glass_cb.Reset( );
			}
		}

		// Retangulo + estilo -> constant buffer do shader (layout em glass_ps.hlsl).
		static void update_glass_cb( const draw_list::glass_rect& gr )
		{
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if ( FAILED( g.context->Map( g.glass_cb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			{
				return;
			}

			const auto& s = g.glass;
			const auto sc = gr.scale;
			const auto hx = gr.w * 0.5f;
			const auto hy = gr.h * 0.5f;
			const auto mn = std::min( hx, hy );

			// Forma pequena (pilula, chip): a faixa nao passa de 80% da meia-altura
			// e a lente encolhe na mesma proporcao (mesma "inclinacao" do vidro).
			const auto band_full = std::max( s.band * sc, 0.5f );
			const auto band = std::max( std::min( band_full, mn * 0.8f ), 0.5f );
			const auto k = band / band_full;
			const auto max_r = std::max( std::max( gr.r[ 0 ], gr.r[ 1 ] ), std::max( gr.r[ 2 ], gr.r[ 3 ] ) );
			const auto lens_r = std::clamp( std::max( max_r, band ), 0.0f, std::max( mn, 0.0f ) );

			auto lx = s.light_x;
			auto ly = s.light_y;
			const auto ll = std::sqrt( lx * lx + ly * ly );
			if ( ll > 0.0001f )
			{
				lx /= ll;
				ly /= ll;
			}
			else
			{
				lx = -0.6f;
				ly = -0.8f;
			}

			const auto ink = gr.ink.to_float( );
			const auto lens = std::clamp( gr.lens, 0.0f, 4.0f );
			const auto glow_r = std::max( s.glow_radius * sc, 4.0f );
			const auto inv_w = 1.0f / static_cast< float >( std::max( g.blur_cached_w, 1 ) );
			const auto inv_h = 1.0f / static_cast< float >( std::max( g.blur_cached_h, 1 ) );

			const float data[ 32 ]
			{
				gr.x + hx, gr.y + hy, hx, hy,
				gr.r[ 0 ], gr.r[ 1 ], gr.r[ 2 ], gr.r[ 3 ],
				ink[ 0 ], ink[ 1 ], ink[ 2 ], ink[ 3 ],
				inv_w, inv_h, 1.0f / std::max( gr.tint_a, 1.0f / 255.0f ), lens_r,
				s.refraction * sc * k * lens, band, s.chroma * sc * k * lens, std::clamp( s.clarity, 0.0f, 1.0f ),
				s.edge, std::max( s.edge_width * sc, 0.5f ), s.inner_shadow, std::clamp( s.ink_thin, 0.0f, 1.0f ),
				lx, ly, s.back_light, s.sheen,
				gr.glow_x, gr.glow_y, std::max( gr.glow, 0.0f ), 1.0f / ( glow_r * glow_r ),
			};

			std::memcpy( mapped.pData, data, sizeof( data ) );
			g.context->Unmap( g.glass_cb.Get( ), 0 );
		}

		static bool create_blur_resources( )
		{
			D3D11_BLEND_DESC bbd{};
			bbd.RenderTarget[ 0 ].BlendEnable = FALSE;
			bbd.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

			if ( FAILED( g.device->CreateBlendState( &bbd, &g.blur_blend ) ) )
			{
				return false;
			}

			D3D11_RASTERIZER_DESC brd{};
			brd.FillMode = D3D11_FILL_SOLID;
			brd.CullMode = D3D11_CULL_NONE;
			brd.ScissorEnable = FALSE;
			brd.DepthClipEnable = TRUE;

			if ( FAILED( g.device->CreateRasterizerState( &brd, &g.blur_rasterizer ) ) )
			{
				return false;
			}

			D3D11_BUFFER_DESC cbd{};
			cbd.ByteWidth = 16;
			cbd.Usage = D3D11_USAGE_DYNAMIC;
			cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

			if ( FAILED( g.device->CreateBuffer( &cbd, nullptr, &g.blur_cb ) ) )
			{
				return false;
			}

			auto hr = g.device->CreateVertexShader( shaders::blur_fullscreen_vs_bytecode, sizeof( shaders::blur_fullscreen_vs_bytecode ), nullptr, &g.blur_vs );
			if ( FAILED( hr ) )
			{
				return false;
			}

			hr = g.device->CreatePixelShader( shaders::blur_downsample_ps_bytecode, sizeof( shaders::blur_downsample_ps_bytecode ), nullptr, &g.blur_downsample_ps );
			if ( FAILED( hr ) )
			{
				return false;
			}

			hr = g.device->CreatePixelShader( shaders::blur_upsample_ps_bytecode, sizeof( shaders::blur_upsample_ps_bytecode ), nullptr, &g.blur_upsample_ps );
			if ( FAILED( hr ) )
			{
				return false;
			}

			D3D11_BLEND_DESC abd{};
			abd.RenderTarget[ 0 ].BlendEnable = TRUE;
			abd.RenderTarget[ 0 ].SrcBlend = D3D11_BLEND_ONE;
			abd.RenderTarget[ 0 ].DestBlend = D3D11_BLEND_ONE;
			abd.RenderTarget[ 0 ].BlendOp = D3D11_BLEND_OP_ADD;
			abd.RenderTarget[ 0 ].SrcBlendAlpha = D3D11_BLEND_ONE;
			abd.RenderTarget[ 0 ].DestBlendAlpha = D3D11_BLEND_ONE;
			abd.RenderTarget[ 0 ].BlendOpAlpha = D3D11_BLEND_OP_ADD;
			abd.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

			if ( FAILED( g.device->CreateBlendState( &abd, &g.glow_additive_blend ) ) )
			{
				return false;
			}

			create_glass_resources( );

			return true;
		}

		static void create_blur_textures( int w, int h )
		{
			g.blur_scene_tex.Reset( );
			g.blur_scene_srv.Reset( );

			D3D11_TEXTURE2D_DESC td{};
			td.Width = static_cast< UINT >( w );
			td.Height = static_cast< UINT >( h );
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			g.device->CreateTexture2D( &td, nullptr, &g.blur_scene_tex );

			D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
			sv.Format = td.Format;
			sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sv.Texture2D.MipLevels = 1;

			g.device->CreateShaderResourceView( g.blur_scene_tex.Get( ), &sv, &g.blur_scene_srv );

			auto mw = w;
			auto mh = h;

			for ( auto i = 0; i < state::k_blur_iterations; ++i )
			{
				mw = std::max( 1, mw / 2 );
				mh = std::max( 1, mh / 2 );

				auto& lvl = g.blur_chain[ i ];
				lvl.tex.Reset( );
				lvl.rtv.Reset( );
				lvl.srv.Reset( );
				lvl.w = mw;
				lvl.h = mh;

				D3D11_TEXTURE2D_DESC ltd{};
				ltd.Width = static_cast< UINT >( mw );
				ltd.Height = static_cast< UINT >( mh );
				ltd.MipLevels = 1;
				ltd.ArraySize = 1;
				ltd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				ltd.SampleDesc.Count = 1;
				ltd.Usage = D3D11_USAGE_DEFAULT;
				ltd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

				g.device->CreateTexture2D( &ltd, nullptr, &lvl.tex );
				g.device->CreateRenderTargetView( lvl.tex.Get( ), nullptr, &lvl.rtv );
				g.device->CreateShaderResourceView( lvl.tex.Get( ), nullptr, &lvl.srv );
			}

			g.blur_cached_w = w;
			g.blur_cached_h = h;

			g.glow_tex.Reset( );
			g.glow_rtv.Reset( );
			g.glow_srv.Reset( );

			D3D11_TEXTURE2D_DESC gtd{};
			gtd.Width = static_cast< UINT >( w );
			gtd.Height = static_cast< UINT >( h );
			gtd.MipLevels = 1;
			gtd.ArraySize = 1;
			gtd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			gtd.SampleDesc.Count = 1;
			gtd.Usage = D3D11_USAGE_DEFAULT;
			gtd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

			g.device->CreateTexture2D( &gtd, nullptr, &g.glow_tex );
			g.device->CreateRenderTargetView( g.glow_tex.Get( ), nullptr, &g.glow_rtv );
			g.device->CreateShaderResourceView( g.glow_tex.Get( ), nullptr, &g.glow_srv );
		}

		static void update_blur_cb( float tex_w, float tex_h )
		{
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if ( SUCCEEDED( g.context->Map( g.blur_cb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			{
				auto data = static_cast< float* >( mapped.pData );
				data[ 0 ] = 1.0f / tex_w;
				data[ 1 ] = 1.0f / tex_h;
				data[ 2 ] = 0.0f;
				data[ 3 ] = 0.0f;
				g.context->Unmap( g.blur_cb.Get( ), 0 );
			}
		}

		static void run_blur_pass( )
		{
			auto* ctx = g.context.Get( );

			ComPtr<ID3D11RenderTargetView> orig_rtv{};
			ComPtr<ID3D11DepthStencilView> orig_dsv{};
			ctx->OMGetRenderTargets( 1, &orig_rtv, &orig_dsv );

			D3D11_VIEWPORT orig_vp{};
			UINT num_vp{ 1 };
			ctx->RSGetViewports( &num_vp, &orig_vp );

			ComPtr<ID3D11Resource> bb_resource{};
			if ( orig_rtv )
			{
				orig_rtv->GetResource( &bb_resource );
			}

			if ( !bb_resource )
			{
				return;
			}

			ctx->CopyResource( g.blur_scene_tex.Get( ), bb_resource.Get( ) );
#ifdef AMPHS_PREVIEW
			++prof.blur_passes;
#endif

			ctx->IASetInputLayout( nullptr );
			ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
			ctx->VSSetShader( g.blur_vs.Get( ), nullptr, 0 );
			ctx->PSSetSamplers( 0, 1, g.sampler.GetAddressOf( ) );

			constexpr float bf[ 4 ]{ 0, 0, 0, 0 };
			ctx->OMSetBlendState( g.blur_blend.Get( ), bf, 0xFFFFFFFF );
			ctx->RSSetState( g.blur_rasterizer.Get( ) );

			ID3D11ShaderResourceView* null_srv{ nullptr };
			D3D11_VIEWPORT vp{};
			vp.MaxDepth = 1.0f;

			ctx->PSSetShader( g.blur_downsample_ps.Get( ), nullptr, 0 );

			// set_blur_strength: menos niveis = desfoque mais leve (o resultado
			// sempre volta pro nivel 0, que e o que o rect_filled_blurred amostra)
			const auto levels = std::clamp( g.blur_levels, 1, state::k_blur_iterations );

			for ( auto i = 0; i < levels; ++i )
			{
				auto& dst = g.blur_chain[ i ];
				auto* src_srv = i == 0 ? g.blur_scene_srv.Get( ) : g.blur_chain[ i - 1 ].srv.Get( );
				const auto src_w = static_cast< float >( i == 0 ? g.blur_cached_w : g.blur_chain[ i - 1 ].w );
				const auto src_h = static_cast< float >( i == 0 ? g.blur_cached_h : g.blur_chain[ i - 1 ].h );

				ctx->PSSetShaderResources( 0, 1, &null_srv );
				ctx->OMSetRenderTargets( 1, dst.rtv.GetAddressOf( ), nullptr );

				vp.Width = static_cast< float >( dst.w );
				vp.Height = static_cast< float >( dst.h );
				ctx->RSSetViewports( 1, &vp );

				update_blur_cb( src_w, src_h );
				ctx->PSSetConstantBuffers( 0, 1, g.blur_cb.GetAddressOf( ) );
				ctx->PSSetShaderResources( 0, 1, &src_srv );
				ctx->Draw( 3, 0 );
			}

			ctx->PSSetShader( g.blur_upsample_ps.Get( ), nullptr, 0 );

			for ( int i = levels - 1; i > 0; --i )
			{
				auto& src = g.blur_chain[ i ];
				auto& dst = g.blur_chain[ i - 1 ];

				ctx->PSSetShaderResources( 0, 1, &null_srv );
				ctx->OMSetRenderTargets( 1, dst.rtv.GetAddressOf( ), nullptr );

				vp.Width = static_cast< float >( dst.w );
				vp.Height = static_cast< float >( dst.h );
				ctx->RSSetViewports( 1, &vp );

				update_blur_cb( static_cast< float >( src.w ), static_cast< float >( src.h ) );
				ctx->PSSetConstantBuffers( 0, 1, g.blur_cb.GetAddressOf( ) );
				ctx->PSSetShaderResources( 0, 1, src.srv.GetAddressOf( ) );
				ctx->Draw( 3, 0 );
			}

			ctx->PSSetShaderResources( 0, 1, &null_srv );
			ctx->OMSetRenderTargets( 1, orig_rtv.GetAddressOf( ), orig_dsv.Get( ) );
			ctx->RSSetViewports( 1, &orig_vp );
		}

		static void run_glow_blur( int passes )
		{
			auto* ctx = g.context.Get( );
			passes = std::clamp( passes, 1, state::k_blur_iterations );

			ComPtr<ID3D11RenderTargetView> orig_rtv{};
			ComPtr<ID3D11DepthStencilView> orig_dsv{};
			ctx->OMGetRenderTargets( 1, &orig_rtv, &orig_dsv );

			D3D11_VIEWPORT orig_vp{};
			UINT num_vp{ 1 };
			ctx->RSGetViewports( &num_vp, &orig_vp );

			ctx->IASetInputLayout( nullptr );
			ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
			ctx->VSSetShader( g.blur_vs.Get( ), nullptr, 0 );
			ctx->PSSetSamplers( 0, 1, g.sampler.GetAddressOf( ) );

			constexpr float bf[ 4 ]{};
			ctx->OMSetBlendState( g.blur_blend.Get( ), bf, 0xFFFFFFFF );
			ctx->RSSetState( g.blur_rasterizer.Get( ) );

			ID3D11ShaderResourceView* null_srv{};
			D3D11_VIEWPORT vp{};
			vp.MaxDepth = 1.0f;

			ctx->PSSetShader( g.blur_downsample_ps.Get( ), nullptr, 0 );

			for ( auto i = 0; i < passes; ++i )
			{
				auto& dst = g.blur_chain[ i ];
				auto* src_srv = i == 0 ? g.glow_srv.Get( ) : g.blur_chain[ i - 1 ].srv.Get( );
				const auto src_w = static_cast< float >( i == 0 ? g.blur_cached_w : g.blur_chain[ i - 1 ].w );
				const auto src_h = static_cast< float >( i == 0 ? g.blur_cached_h : g.blur_chain[ i - 1 ].h );

				ctx->PSSetShaderResources( 0, 1, &null_srv );
				ctx->OMSetRenderTargets( 1, dst.rtv.GetAddressOf( ), nullptr );

				vp.Width = static_cast< float >( dst.w );
				vp.Height = static_cast< float >( dst.h );
				ctx->RSSetViewports( 1, &vp );

				update_blur_cb( src_w, src_h );
				ctx->PSSetConstantBuffers( 0, 1, g.blur_cb.GetAddressOf( ) );
				ctx->PSSetShaderResources( 0, 1, &src_srv );
				ctx->Draw( 3, 0 );
			}

			ctx->PSSetShader( g.blur_upsample_ps.Get( ), nullptr, 0 );

			for ( int i = passes - 1; i > 0; --i )
			{
				auto& src = g.blur_chain[ i ];
				auto& dst = g.blur_chain[ i - 1 ];

				ctx->PSSetShaderResources( 0, 1, &null_srv );
				ctx->OMSetRenderTargets( 1, dst.rtv.GetAddressOf( ), nullptr );

				vp.Width = static_cast< float >( dst.w );
				vp.Height = static_cast< float >( dst.h );
				ctx->RSSetViewports( 1, &vp );

				update_blur_cb( static_cast< float >( src.w ), static_cast< float >( src.h ) );
				ctx->PSSetConstantBuffers( 0, 1, g.blur_cb.GetAddressOf( ) );
				ctx->PSSetShaderResources( 0, 1, src.srv.GetAddressOf( ) );
				ctx->Draw( 3, 0 );
			}

			ctx->PSSetShaderResources( 0, 1, &null_srv );
			ctx->OMSetRenderTargets( 1, orig_rtv.GetAddressOf( ), orig_dsv.Get( ) );
			ctx->RSSetViewports( 1, &orig_vp );
		}

		static void render_draw_list_to_rt( draw_list& dl, int rt_w, int rt_h )
		{
			if ( dl.vertices.empty( ) || dl.commands.empty( ) )
			{
				return;
			}

			auto* ctx = g.context.Get( );

			const auto vtx_bytes = static_cast< std::uint32_t >( dl.vertices.size( ) ) * static_cast< std::uint32_t >( sizeof( vertex ) );
			const auto idx_bytes = static_cast< std::uint32_t >( dl.indices.size( ) ) * static_cast< std::uint32_t >( sizeof( std::uint32_t ) );

			grow_buffer( g.vb, g.vb_capacity, vtx_bytes, D3D11_BIND_VERTEX_BUFFER );
			grow_buffer( g.ib, g.ib_capacity, idx_bytes, D3D11_BIND_INDEX_BUFFER );

			D3D11_MAPPED_SUBRESOURCE vtx_map{}, idx_map{};

			if ( FAILED( ctx->Map( g.vb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &vtx_map ) ) )
			{
				return;
			}

			if ( FAILED( ctx->Map( g.ib.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &idx_map ) ) )
			{
				ctx->Unmap( g.vb.Get( ), 0 );
				return;
			}

			std::memcpy( vtx_map.pData, dl.vertices.data( ), vtx_bytes );
			std::memcpy( idx_map.pData, dl.indices.data( ), idx_bytes );

			ctx->Unmap( g.vb.Get( ), 0 );
			ctx->Unmap( g.ib.Get( ), 0 );

			D3D11_RECT full_scissor{};
			full_scissor.right = static_cast< LONG >( rt_w );
			full_scissor.bottom = static_cast< LONG >( rt_h );

			ctx->IASetInputLayout( g.layout.Get( ) );
			ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );

			const std::uint32_t stride = sizeof( vertex );
			const std::uint32_t zero{};
			ctx->IASetVertexBuffers( 0, 1, g.vb.GetAddressOf( ), &stride, &zero );
			ctx->IASetIndexBuffer( g.ib.Get( ), DXGI_FORMAT_R32_UINT, 0 );

			ctx->VSSetShader( g.vs.Get( ), nullptr, 0 );
			ctx->VSSetConstantBuffers( 0, 1, g.cb.GetAddressOf( ) );
			ctx->PSSetShader( g.ps.Get( ), nullptr, 0 );
			ctx->PSSetSamplers( 0, 1, g.sampler.GetAddressOf( ) );

			ctx->RSSetState( g.rasterizer.Get( ) );
			ctx->RSSetScissorRects( 1, &full_scissor );

			constexpr float bf[ 4 ]{};
			ctx->OMSetBlendState( g.blend.Get( ), bf, 0xFFFFFFFF );
			ctx->OMSetDepthStencilState( g.depth.Get( ), 0 );

			ID3D11ShaderResourceView* bound_tex{};

			for ( auto& cmd : dl.commands )
			{
				if ( cmd.idx_count == 0 )
				{
					continue;
				}

				if ( cmd.has_scissor )
				{
					auto s = cmd.scissor;
					s.left = std::max( full_scissor.left, s.left );
					s.top = std::max( full_scissor.top, s.top );
					s.right = std::min( full_scissor.right, s.right );
					s.bottom = std::min( full_scissor.bottom, s.bottom );

					if ( s.right <= s.left || s.bottom <= s.top )
					{
						continue;
					}

					ctx->RSSetScissorRects( 1, &s );
				}
				else
				{
					ctx->RSSetScissorRects( 1, &full_scissor );
				}

				if ( cmd.texture != bound_tex )
				{
					ctx->PSSetShaderResources( 0, 1, &cmd.texture );
					bound_tex = cmd.texture;
				}

				ctx->DrawIndexed( cmd.idx_count, cmd.idx_offset, 0 );
			}
		}

		static char32_t decode_utf8( const char*& p, const char* end )
		{
			if ( p >= end )
			{
				return 0;
			}

			auto b = static_cast< std::uint8_t >( *p );
			char32_t cp;
			int extra;

			if ( b < 0x80 ) { cp = b; extra = 0; }
			else if ( b < 0xc0 ) { ++p; return 0xfffd; }
			else if ( b < 0xe0 ) { cp = b & 0x1f; extra = 1; }
			else if ( b < 0xf0 ) { cp = b & 0x0f; extra = 2; }
			else if ( b < 0xf8 ) { cp = b & 0x07; extra = 3; }
			else { ++p; return 0xfffd; }

			++p;

			for ( auto i = 0; i < extra; ++i )
			{
				if ( p >= end )
				{
					return 0xfffd;
				}

				auto cont = static_cast< std::uint8_t >( *p );

				if ( ( cont & 0xc0 ) != 0x80 )
				{
					return 0xfffd;
				}

				cp = ( cp << 6 ) | ( cont & 0x3f );
				++p;
			}

			return cp;
		}

	} // namespace detail

	font::~font( )
	{
		if ( this->ft_face )
		{
			FT_Done_Face( static_cast< FT_Face >( this->ft_face ) );
		}

		if ( this->ft_library )
		{
			FT_Done_FreeType( static_cast< FT_Library >( this->ft_library ) );
		}
	}

	bool font::has_glyph( char32_t cp ) const
	{
		if ( !this->ft_face )
		{
			return false;
		}

		return FT_Get_Char_Index( static_cast< FT_Face >( this->ft_face ), cp ) != 0;
	}

	const glyph& font::get( char32_t cp )
	{
		const auto it = this->glyph_cache.find( cp );
		if ( it != this->glyph_cache.end( ) )
		{
			return it->second;
		}

		if ( this->rasterize( cp ) )
		{
			return this->glyph_cache[ cp ];
		}

		return this->missing_glyph;
	}

	std::pair<font*, const glyph*> font::resolve( char32_t cp )
	{
		const auto it = this->glyph_cache.find( cp );
		if ( it != this->glyph_cache.end( ) )
		{
			return { this, &it->second };
		}

		if ( this->has_glyph( cp ) )
		{
			if ( this->rasterize( cp ) )
			{
				return { this, &this->glyph_cache[ cp ] };
			}
		}

		if ( this->fallback )
		{
			return this->fallback->resolve( cp );
		}

		return { this, &this->missing_glyph };
	}

	std::pair<float, float> font::measure( std::string_view str )
	{
		auto w{ 0.0f };
		auto h{ 0.0f };
		auto line_w{ 0.0f };

		const char* p = str.data( );
		const char* end = p + str.size( );

		while ( p < end )
		{
			const auto cp = detail::decode_utf8( p, end );
			if ( cp == U'\n' )
			{
				w = std::max( w, line_w );
				h += this->line_height;
				line_w = 0.0f;
				continue;
			}

			if ( cp < 32 )
			{
				continue;
			}

			auto [owner, gl] = this->resolve( cp );
			line_w += gl->advance;
		}

		w = std::max( w, line_w );

		if ( line_w > 0.0f || h == 0.0f )
		{
			h += this->line_height;
		}

		return { std::ceil( w ), h };
	}

	void font::flush_atlas( )
	{
		if ( !this->atlas_dirty || !this->atlas_tex )
		{
			return;
		}

		ComPtr<ID3D11Device> dev{};
		this->atlas_tex->GetDevice( &dev );

		ComPtr<ID3D11DeviceContext> ctx{};
		dev->GetImmediateContext( &ctx );

		D3D11_BOX box{};
		box.left = 0;
		box.top = 0;
		box.right = static_cast< UINT >( this->atlas_w );
		box.bottom = static_cast< UINT >( this->atlas_h );
		box.front = 0;
		box.back = 1;

		ctx->UpdateSubresource( this->atlas_tex.Get( ), 0, &box, this->atlas_bitmap.data( ), static_cast< UINT >( this->atlas_w * 4 ), 0 );

		this->atlas_dirty = false;
	}

	bool font::rasterize( char32_t cp )
	{
		auto face = static_cast< FT_Face >( this->ft_face );
		if ( !face )
		{
			return false;
		}

		// FT_LOAD_COLOR faz o freetype devolver BGRA nas fontes de emoji. O autohint
		// so vale pra contorno; em glifo bitmap ele e ignorado.
		if ( FT_Load_Char( face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL | FT_LOAD_FORCE_AUTOHINT | FT_LOAD_COLOR ) != 0 )
		{
			return false;
		}

		auto& slot = face->glyph;
		auto& bmp = slot->bitmap;
		const auto gw = static_cast< int >( bmp.width );
		const auto gh = static_cast< int >( bmp.rows );

		if ( this->pen_x + gw + 1 > this->atlas_w )
		{
			this->pen_x = 1;
			this->pen_y += row_h + 1;
			this->row_h = 0;
		}

		if ( this->pen_y + gh + 1 > this->atlas_h )
		{
			glyph gl{};
			gl.advance = static_cast< float >( slot->advance.x ) / 64.0f;
			this->glyph_cache[ cp ] = gl;
			return true;
		}

		const auto is_bgra = ( bmp.pixel_mode == FT_PIXEL_MODE_BGRA );

		for ( int y = 0; y < gh; ++y )
		{
			for ( int x = 0; x < gw; ++x )
			{
				const auto dst = static_cast< std::size_t >( ( this->pen_y + y ) * this->atlas_w + ( this->pen_x + x ) ) * 4;

				if ( is_bgra )
				{
					const auto src = static_cast< std::size_t >( y * bmp.pitch + x * 4 );
					this->atlas_bitmap[ dst + 0 ] = bmp.buffer[ src + 2 ];
					this->atlas_bitmap[ dst + 1 ] = bmp.buffer[ src + 1 ];
					this->atlas_bitmap[ dst + 2 ] = bmp.buffer[ src + 0 ];
					this->atlas_bitmap[ dst + 3 ] = bmp.buffer[ src + 3 ];
					continue;
				}

				this->atlas_bitmap[ dst + 0 ] = 255;
				this->atlas_bitmap[ dst + 1 ] = 255;
				this->atlas_bitmap[ dst + 2 ] = 255;
				this->atlas_bitmap[ dst + 3 ] = bmp.buffer[ y * bmp.pitch + x ];
			}
		}

		glyph gl{};
		gl.color_glyph = is_bgra;
		gl.advance = static_cast< float >( slot->advance.x ) / 64.0f;
		gl.bearing_x = static_cast< float >( slot->bitmap_left );
		gl.bearing_y = static_cast< float >( slot->bitmap_top );
		gl.width = static_cast< float >( gw );
		gl.height = static_cast< float >( gh );
		gl.atlas_x = static_cast< float >( this->pen_x );
		gl.atlas_y = static_cast< float >( this->pen_y );

		this->glyph_cache[ cp ] = gl;

		this->pen_x += gw + 1;
		this->row_h = std::max( row_h, gh );
		this->atlas_dirty = true;

		return true;
	}

	void draw_list::clear( )
	{
		this->vertices.clear( );
		this->indices.clear( );
		this->commands.clear( );
		this->clip_stack.clear( );
		this->glass_rects.clear( );
		this->glass_pending = -1;
	}

	void draw_list::push_clip( float x, float y, float w, float h )
	{
		D3D11_RECT r{};
		r.left = static_cast< long >( std::floor( x ) );
		r.top = static_cast< long >( std::floor( y ) );
		r.right = static_cast< long >( std::ceil( x + w ) );
		r.bottom = static_cast< long >( std::ceil( y + h ) );

		if ( !this->clip_stack.empty( ) )
		{
			const auto& p = this->clip_stack.back( );
			r.left = std::max( r.left, p.left );
			r.top = std::max( r.top, p.top );
			r.right = std::min( r.right, p.right );
			r.bottom = std::min( r.bottom, p.bottom );
		}

		this->clip_stack.push_back( r );
	}

	void draw_list::push_clip_absolute( float x, float y, float w, float h )
	{
		D3D11_RECT r{};
		r.left = static_cast< long >( std::floor( x ) );
		r.top = static_cast< long >( std::floor( y ) );
		r.right = static_cast< long >( std::ceil( x + w ) );
		r.bottom = static_cast< long >( std::ceil( y + h ) );

		this->clip_stack.push_back( r );
	}

	void draw_list::pop_clip( )
	{
		if ( !this->clip_stack.empty( ) )
		{
			this->clip_stack.pop_back( );
		}
	}

	void draw_list::rect_filled( float x, float y, float w, float h, color col )
	{
		if ( w <= 0.0f || h <= 0.0f || col.a == 0 )
		{
			return;
		}

		// tinta do vidro liquido: vai pro shader do vidro em vez de virar geometria
		if ( this->glass_pending >= 0 && this->fold_glass_ink( x, y, w, h, corner_radius{}, col ) )
		{
			return;
		}

		this->ensure_cmd( nullptr );

		auto a = this->emit_vtx( x, y, 0, 0, col );
		auto b = this->emit_vtx( x + w, y, 1, 0, col );
		auto c = this->emit_vtx( x + w, y + h, 1, 1, col );
		auto d = this->emit_vtx( x, y + h, 0, 1, col );

		this->emit_quad( a, b, c, d );
	}

	void draw_list::rect_filled( float x, float y, float w, float h, color col, corner_radius rounding, bool aa )
	{
		if ( w <= 0.0f || h <= 0.0f || col.a == 0 )
		{
			return;
		}

		// tinta do vidro liquido: vai pro shader do vidro em vez de virar geometria
		if ( this->glass_pending >= 0 && this->fold_glass_ink( x, y, w, h, rounding, col ) )
		{
			return;
		}

		if ( rounding.tl <= 0.5f && rounding.tr <= 0.5f && rounding.br <= 0.5f && rounding.bl <= 0.5f )
		{
			this->rect_filled( x, y, w, h, col );
			return;
		}

		std::vector<float> path{};
		this->build_rounded_rect_path( x, y, w, h, rounding, path );
		this->convex_filled( path, col, aa );
	}

	void draw_list::rect_filled_gradient( float x, float y, float w, float h, color tl, color tr, color br, color bl )
	{
		if ( w <= 0.0f || h <= 0.0f )
		{
			return;
		}

		this->ensure_cmd( nullptr );

		const auto a = this->emit_vtx( x, y, 0, 0, tl );
		const auto b = this->emit_vtx( x + w, y, 1, 0, tr );
		const auto c = this->emit_vtx( x + w, y + h, 1, 1, br );
		const auto d = this->emit_vtx( x, y + h, 0, 1, bl );

		this->emit_quad( a, b, c, d );
	}

	void draw_list::rect_filled_gradient( float x, float y, float w, float h, color tl, color tr, color br, color bl, corner_radius rounding, bool aa )
	{
		if ( w <= 0.0f || h <= 0.0f )
		{
			return;
		}

		if ( rounding.tl <= 0.5f && rounding.tr <= 0.5f && rounding.br <= 0.5f && rounding.bl <= 0.5f )
		{
			this->rect_filled_gradient( x, y, w, h, tl, tr, br, bl );
			return;
		}

		std::vector<float> path{};
		this->build_rounded_rect_path( x, y, w, h, rounding, path );

		const auto count = static_cast< int >( path.size( ) ) / 2;
		if ( count < 3 )
		{
			return;
		}

		const auto inv_w = 1.0f / w;
		const auto inv_h = 1.0f / h;

		auto lerp_color = [ & ]( float px, float py ) -> color
			{
				const auto sx = std::clamp( ( px - x ) * inv_w, 0.0f, 1.0f );
				const auto sy = std::clamp( ( py - y ) * inv_h, 0.0f, 1.0f );

				const auto r = static_cast< std::uint8_t >( tl.r * ( 1 - sx ) * ( 1 - sy ) + tr.r * sx * ( 1 - sy ) + bl.r * ( 1 - sx ) * sy + br.r * sx * sy );
				const auto g = static_cast< std::uint8_t >( tl.g * ( 1 - sx ) * ( 1 - sy ) + tr.g * sx * ( 1 - sy ) + bl.g * ( 1 - sx ) * sy + br.g * sx * sy );
				const auto b_ = static_cast< std::uint8_t >( tl.b * ( 1 - sx ) * ( 1 - sy ) + tr.b * sx * ( 1 - sy ) + bl.b * ( 1 - sx ) * sy + br.b * sx * sy );
				const auto a_ = static_cast< std::uint8_t >( tl.a * ( 1 - sx ) * ( 1 - sy ) + tr.a * sx * ( 1 - sy ) + bl.a * ( 1 - sx ) * sy + br.a * sx * sy );

				return color{ r, g, b_, a_ };
			};

		this->ensure_cmd( nullptr );

		if ( !aa )
		{
			std::uint32_t first{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
				const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
				const auto v = this->emit_vtx( px, py, 0.5f, 0.5f, lerp_color( px, py ) );

				if ( i == 0 )
				{
					first = v;
				}
			}

			for ( auto i = 0; i < count - 2; ++i )
			{
				this->emit_idx( first, first + static_cast< std::uint32_t >( i + 1 ), first + static_cast< std::uint32_t >( i + 2 ) );
			}

			return;
		}

		constexpr auto aa_fringe{ 1.0f };
		constexpr auto aa_half = aa_fringe * 0.5f;

		auto centroid_x{ 0.0f };
		auto centroid_y{ 0.0f };

		for ( auto i = 0; i < count; ++i )
		{
			centroid_x += path[ static_cast< std::size_t >( i ) * 2 ];
			centroid_y += path[ static_cast< std::size_t >( i ) * 2 + 1 ];
		}

		centroid_x /= static_cast< float >( count );
		centroid_y /= static_cast< float >( count );

		std::vector<float> normals( count * 2 );

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto dx = path[ static_cast< std::size_t >( j ) * 2 ] - path[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = path[ static_cast< std::size_t >( j ) * 2 + 1 ] - path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = -dx / len;
			}
		}

		{
			const auto mid_x = ( path[ 0 ] + path[ 2 ] ) * 0.5f;
			const auto mid_y = ( path[ 1 ] + path[ 3 ] ) * 0.5f;
			const auto dot = normals[ 0 ] * ( mid_x - centroid_x ) + normals[ 1 ] * ( mid_y - centroid_y );

			if ( dot < 0.0f )
			{
				for ( auto i = 0; i < count * 2; ++i )
				{
					normals[ i ] = -normals[ i ];
				}
			}
		}

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );

		for ( auto i = 0; i < count; ++i )
		{
			const auto prev = ( i + count - 1 ) % count;
			auto nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
			auto ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;
			auto miter{ 1.0f };

			const auto dm = std::sqrt( nx * nx + ny * ny );
			if ( dm > 0.0001f )
			{
				miter = std::min( 1.0f / dm, 4.0f );
				nx /= dm;
				ny /= dm;
			}

			const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto inset = aa_half * miter;
			const auto outset = aa_half * miter;

			const auto col = lerp_color( px, py );

			this->emit_vtx( px - nx * inset, py - ny * inset, 0.5f, 0.5f, col );
			this->emit_vtx( px + nx * outset, py + ny * outset, 0.5f, 0.5f, col.alpha( 0 ) );
		}

		const auto inner0 = base;

		for ( auto i = 0; i < count - 2; ++i )
		{
			this->emit_idx( inner0, base + static_cast< std::uint32_t >( ( i + 1 ) * 2 ), base + static_cast< std::uint32_t >( ( i + 2 ) * 2 ) );
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto ci = base + static_cast< std::uint32_t >( i * 2 );
			const auto ni = base + static_cast< std::uint32_t >( j * 2 );

			this->emit_quad( ci, ni, ni + 1, ci + 1 );
		}
	}

	void draw_list::rect_filled_blurred( float x, float y, float w, float h, color tint )
	{
		if ( w <= 0.0f || h <= 0.0f || tint.a == 0 || detail::g.blur_levels <= 0 )
		{
			return;
		}

		auto* blur_srv = detail::g.blur_chain[ 0 ].srv.Get( );
		if ( !blur_srv )
		{
			return;
		}

		const auto vp_w = static_cast< float >( detail::g.blur_cached_w );
		const auto vp_h = static_cast< float >( detail::g.blur_cached_h );

		if ( vp_w <= 0.0f || vp_h <= 0.0f )
		{
			return;
		}

		const auto u0 = x / vp_w;
		const auto v0 = y / vp_h;
		const auto u1 = ( x + w ) / vp_w;
		const auto v1 = ( y + h ) / vp_h;

		this->ensure_cmd( blur_srv );
		this->mark_glass( x, y, w, h, corner_radius{}, tint );

		auto a = this->emit_vtx( x, y, u0, v0, tint );
		auto b = this->emit_vtx( x + w, y, u1, v0, tint );
		auto c = this->emit_vtx( x + w, y + h, u1, v1, tint );
		auto d = this->emit_vtx( x, y + h, u0, v1, tint );
		this->emit_quad( a, b, c, d );
	}

	void draw_list::rect_filled_blurred( float x, float y, float w, float h, corner_radius rounding, color tint, bool aa )
	{
		if ( w <= 0.0f || h <= 0.0f || tint.a == 0 || detail::g.blur_levels <= 0 )
		{
			return;
		}

		if ( rounding.tl <= 0.5f && rounding.tr <= 0.5f && rounding.br <= 0.5f && rounding.bl <= 0.5f )
		{
			this->rect_filled_blurred( x, y, w, h, tint );
			return;
		}

		auto blur_srv = detail::g.blur_chain[ 0 ].srv.Get( );
		if ( !blur_srv )
		{
			return;
		}

		const auto vp_w = static_cast< float >( detail::g.blur_cached_w );
		const auto vp_h = static_cast< float >( detail::g.blur_cached_h );

		if ( vp_w <= 0.0f || vp_h <= 0.0f )
		{
			return;
		}

		std::vector<float> path{};
		this->build_rounded_rect_path( x, y, w, h, rounding, path );

		const auto count = static_cast< int >( path.size( ) ) / 2;
		if ( count < 3 )
		{
			return;
		}

		this->ensure_cmd( blur_srv );
		this->mark_glass( x, y, w, h, rounding, tint );

		if ( !aa )
		{
			std::uint32_t first{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
				const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
				const auto vtx = this->emit_vtx( px, py, px / vp_w, py / vp_h, tint );

				if ( i == 0 )
				{
					first = vtx;
				}
			}

			for ( auto i = 0; i < count - 2; ++i )
			{
				this->emit_idx( first, first + static_cast< std::uint32_t >( i + 1 ), first + static_cast< std::uint32_t >( i + 2 ) );
			}

			return;
		}

		constexpr auto aa_fringe{ 1.0f };
		constexpr auto aa_half = aa_fringe * 0.5f;

		const auto transparent = tint.alpha( 0 );

		auto centroid_x{ 0.0f };
		auto centroid_y{ 0.0f };

		for ( auto i = 0; i < count; ++i )
		{
			centroid_x += path[ static_cast< std::size_t >( i ) * 2 ];
			centroid_y += path[ static_cast< std::size_t >( i ) * 2 + 1 ];
		}

		centroid_x /= static_cast< float >( count );
		centroid_y /= static_cast< float >( count );

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );
		this->emit_vtx( centroid_x, centroid_y, centroid_x / vp_w, centroid_y / vp_h, tint );

		std::vector<float> normals( count * 2 );

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto dx = path[ static_cast< std::size_t >( j ) * 2 ] - path[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = path[ static_cast< std::size_t >( j ) * 2 + 1 ] - path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = -dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = dx / len;
			}
		}

		{
			const auto mid_x = ( path[ 0 ] + path[ 2 ] ) * 0.5f;
			const auto mid_y = ( path[ 1 ] + path[ 3 ] ) * 0.5f;
			const auto dot = normals[ 0 ] * ( mid_x - centroid_x ) + normals[ 1 ] * ( mid_y - centroid_y );

			if ( dot < 0.0f )
			{
				for ( auto i = 0; i < count * 2; ++i )
				{
					normals[ i ] = -normals[ i ];
				}
			}
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto prev = ( i + count - 1 ) % count;

			auto nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
			auto ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;
			auto miter{ 1.0f };

			const auto dm = std::sqrt( nx * nx + ny * ny );
			if ( dm > 0.0001f )
			{
				miter = std::min( 1.0f / dm, 4.0f );
				nx /= dm;
				ny /= dm;
			}

			const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto offset = aa_half * miter;

			const auto inner_x = px - nx * offset;
			const auto inner_y = py - ny * offset;
			const auto outer_x = px + nx * offset;
			const auto outer_y = py + ny * offset;

			this->emit_vtx( inner_x, inner_y, inner_x / vp_w, inner_y / vp_h, tint );
			this->emit_vtx( outer_x, outer_y, outer_x / vp_w, outer_y / vp_h, transparent );
		}

		const auto center = base;
		for ( auto i = 0; i < count; ++i )
		{
			const auto next = ( i + 1 ) % count;
			const auto curr_inner = base + 1 + static_cast< std::uint32_t >( i * 2 );
			const auto next_inner = base + 1 + static_cast< std::uint32_t >( next * 2 );

			this->emit_idx( center, curr_inner, next_inner );
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto next = ( i + 1 ) % count;
			const auto ci = base + 1 + static_cast< std::uint32_t >( i * 2 );
			const auto co = ci + 1;
			const auto ni = base + 1 + static_cast< std::uint32_t >( next * 2 );
			const auto no_ = ni + 1;

			this->emit_quad( ci, ni, no_, co );
		}
	}

	void draw_list::circle_filled( float cx, float cy, float radius, color col, int segments, bool aa )
	{
		if ( radius <= 0.0f || col.a == 0 )
		{
			return;
		}

		if ( segments <= 0 )
		{
			segments = this->auto_segments( radius );
		}

		const auto step = 2.0f * std::numbers::pi_v<float> / static_cast< float >( segments );
		std::vector<float> pts( segments * 2 );

		for ( auto i = 0; i < segments; ++i )
		{
			const auto a = step * static_cast< float >( i );
			pts[ static_cast< std::size_t >( i ) * 2 ] = cx + std::cos( a ) * radius;
			pts[ static_cast< std::size_t >( i ) * 2 + 1 ] = cy + std::sin( a ) * radius;
		}

		this->convex_filled( pts, col, aa );
	}

	void draw_list::triangle_filled( float x0, float y0, float x1, float y1, float x2, float y2, color col, bool aa )
	{
		if ( col.a == 0 )
		{
			return;
		}

		if ( aa )
		{
			const float pts[ ]{ x0, y0, x1, y1, x2, y2 };
			this->convex_filled( std::span<const float>{ pts, 6 }, col, true );
			return;
		}

		this->ensure_cmd( nullptr );

		const auto a = this->emit_vtx( x0, y0, 0, 0, col );
		const auto b = this->emit_vtx( x1, y1, 0, 0, col );
		const auto c = this->emit_vtx( x2, y2, 0, 0, col );

		this->emit_idx( a, b, c );
	}

	void draw_list::convex_filled( std::span<const float> points, color col, bool aa )
	{
		const auto count = static_cast< int >( points.size( ) ) / 2;
		if ( count < 3 || col.a == 0 )
		{
			return;
		}

		this->ensure_cmd( nullptr );

		if ( !aa )
		{
			std::uint32_t first{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto v = this->emit_vtx( points[ i * 2 ], points[ i * 2 + 1 ], 0.5f, 0.5f, col );

				if ( i == 0 )
				{
					first = v;
				}
			}

			for ( auto i = 0; i < count - 2; ++i )
			{
				this->emit_idx( first, first + static_cast< std::uint32_t >( i + 1 ), first + static_cast< std::uint32_t >( i + 2 ) );
			}

			return;
		}

		constexpr auto aa_fringe{ 1.0f };
		constexpr auto aa_half = aa_fringe * 0.5f;

		const auto transparent = col.alpha( 0 );

		auto centroid_x{ 0.0f };
		auto centroid_y{ 0.0f };

		for ( auto i = 0; i < count; ++i )
		{
			centroid_x += points[ static_cast< std::size_t >( i ) * 2 ];
			centroid_y += points[ static_cast< std::size_t >( i ) * 2 + 1 ];
		}

		centroid_x /= static_cast< float >( count );
		centroid_y /= static_cast< float >( count );

		std::vector<float> normals( count * 2 );

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto dx = points[ static_cast< std::size_t >( j ) * 2 ] - points[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = points[ static_cast< std::size_t >( j ) * 2 + 1 ] - points[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = -dx / len;
			}
		}

		{
			const auto mid_x = ( points[ 0 ] + points[ 2 ] ) * 0.5f;
			const auto mid_y = ( points[ 1 ] + points[ 3 ] ) * 0.5f;
			const auto to_mid_x = mid_x - centroid_x;
			const auto to_mid_y = mid_y - centroid_y;
			const auto dot = normals[ 0 ] * to_mid_x + normals[ 1 ] * to_mid_y;

			if ( dot < 0.0f )
			{
				for ( auto i = 0; i < count * 2; ++i )
				{
					normals[ i ] = -normals[ i ];
				}
			}
		}

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );

		for ( auto i = 0; i < count; ++i )
		{
			const auto prev = ( i + count - 1 ) % count;

			auto nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
			auto ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;
			auto miter{ 1.0f };

			const auto dm = std::sqrt( nx * nx + ny * ny );
			if ( dm > 0.0001f )
			{
				miter = 1.0f / dm;
				nx /= dm;
				ny /= dm;
			}

			miter = std::min( miter, 4.0f );

			const auto px = points[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = points[ static_cast< std::size_t >( i ) * 2 + 1 ];

			const auto inset = aa_half * miter;
			const auto outset = aa_half * miter;

			this->emit_vtx( px - nx * inset, py - ny * inset, 0.5f, 0.5f, col );
			this->emit_vtx( px + nx * outset, py + ny * outset, 0.5f, 0.5f, transparent );
		}

		const auto inner0 = base;
		for ( auto i = 0; i < count - 2; ++i )
		{
			this->emit_idx( inner0, base + static_cast< std::uint32_t >( ( i + 1 ) * 2 ), base + static_cast< std::uint32_t >( ( i + 2 ) * 2 ) );
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto ci = base + static_cast< std::uint32_t >( i * 2 );
			const auto co = ci + 1;
			const auto ni = base + static_cast< std::uint32_t >( j * 2 );
			const auto no_ = ni + 1;

			this->emit_quad( ci, ni, no_, co );
		}
	}

	void draw_list::rect( float x, float y, float w, float h, color col, float thickness, bool aa )
	{
		if ( w <= 0.0f || h <= 0.0f || col.a == 0 || thickness <= 0.0f )
		{
			return;
		}

		const float pts[ ]{ x, y, x + w, y, x + w, y + h, x, y + h };
		this->polyline( std::span<const float>{ pts, 8 }, col, true, thickness, aa );
	}

	void draw_list::rect( float x, float y, float w, float h, color col, corner_radius rounding, float thickness, bool aa )
	{
		if ( w <= 0.0f || h <= 0.0f || col.a == 0 || thickness <= 0.0f )
		{
			return;
		}

		if ( rounding.tl <= 0.5f && rounding.tr <= 0.5f && rounding.br <= 0.5f && rounding.bl <= 0.5f )
		{
			this->rect( x, y, w, h, col, thickness, aa );
			return;
		}

		std::vector<float> path{};
		this->build_rounded_rect_path( x, y, w, h, rounding, path );
		this->polyline( path, col, true, thickness, aa );
	}

	void draw_list::circle( float cx, float cy, float radius, color col, float thickness, int segments, bool aa )
	{
		if ( radius <= 0.0f || col.a == 0 || thickness <= 0.0f )
		{
			return;
		}

		if ( segments <= 0 )
		{
			segments = this->auto_segments( radius );
		}

		const auto step = 2.0f * std::numbers::pi_v<float> / static_cast< float >( segments );
		std::vector<float> pts( segments * 2 );

		for ( auto i = 0; i < segments; ++i )
		{
			const auto a = step * static_cast< float >( i );
			pts[ static_cast< std::size_t >( i ) * 2 ] = cx + std::cos( a ) * radius;
			pts[ static_cast< std::size_t >( i ) * 2 + 1 ] = cy + std::sin( a ) * radius;
		}

		this->polyline( pts, col, true, thickness, aa );
	}

	void draw_list::line( float x0, float y0, float x1, float y1, color col, float thickness, bool aa )
	{
		if ( col.a == 0 || thickness <= 0.0f )
		{
			return;
		}

		const auto dx = x1 - x0;
		const auto dy = y1 - y0;
		const auto len = std::sqrt( dx * dx + dy * dy );

		if ( len < 0.0001f )
		{
			return;
		}

		if ( aa )
		{
			const float pts[ ]{ x0, y0, x1, y1 };
			this->polyline( std::span<const float>{ pts, 4 }, col, false, thickness, true );
			return;
		}

		const auto nx = -dy / len;
		const auto ny = dx / len;
		const auto half = thickness * 0.5f;

		this->ensure_cmd( nullptr );

		const auto a = this->emit_vtx( x0 + nx * half, y0 + ny * half, 0, 0, col );
		const auto b = this->emit_vtx( x1 + nx * half, y1 + ny * half, 1, 0, col );
		const auto c = this->emit_vtx( x1 - nx * half, y1 - ny * half, 1, 1, col );
		const auto d = this->emit_vtx( x0 - nx * half, y0 - ny * half, 0, 1, col );

		this->emit_quad( a, b, c, d );
	}

	void draw_list::polyline( std::span<const float> points, color col, bool closed, float thickness, bool aa )
	{
		const auto count = static_cast< int >( points.size( ) ) / 2;
		if ( count < 2 || col.a == 0 || thickness <= 0.0f )
		{
			return;
		}

		const auto seg_count = closed ? count : ( count - 1 );

		this->ensure_cmd( nullptr );

		std::vector<float> normals( seg_count * 2 );

		for ( auto i = 0; i < seg_count; ++i )
		{
			const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
			const auto dx = points[ static_cast< std::size_t >( j ) * 2 ] - points[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = points[ static_cast< std::size_t >( j ) * 2 + 1 ] - points[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = -dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = dx / len;
			}
		}

		auto get_normal = [ & ]( int i, float& out_nx, float& out_ny, float& out_miter )
			{
				if ( closed )
				{
					const auto prev = ( ( i - 1 ) + seg_count ) % seg_count;
					out_nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ ( static_cast< std::size_t >( i ) % seg_count ) * 2 ] ) * 0.5f;
					out_ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ ( static_cast< std::size_t >( i ) % seg_count ) * 2 + 1 ] ) * 0.5f;
				}
				else if ( i == 0 )
				{
					out_nx = normals[ 0 ];
					out_ny = normals[ 1 ];
				}
				else if ( i == count - 1 )
				{
					out_nx = normals[ ( static_cast< std::size_t >( seg_count ) - 1 ) * 2 ];
					out_ny = normals[ ( static_cast< std::size_t >( seg_count ) - 1 ) * 2 + 1 ];
				}
				else
				{
					out_nx = ( normals[ ( static_cast< std::size_t >( i ) - 1 ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
					out_ny = ( normals[ ( static_cast< std::size_t >( i ) - 1 ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;
				}

				const auto dm = std::sqrt( out_nx * out_nx + out_ny * out_ny );
				if ( dm > 0.0001f )
				{
					out_nx /= dm;
					out_ny /= dm;
					out_miter = std::min( 1.0f / dm, 4.0f );
				}
				else
				{
					out_miter = 1.0f;
				}
			};

		if ( !aa )
		{
			const auto half = thickness * 0.5f;
			std::uint32_t first_top{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto px = points[ static_cast< std::size_t >( i ) * 2 ];
				const auto py = points[ static_cast< std::size_t >( i ) * 2 + 1 ];

				float nx, ny, miter;
				get_normal( i, nx, ny, miter );

				const auto ext = half * miter;

				auto top = this->emit_vtx( px + nx * ext, py + ny * ext, 0, 0, col );
				this->emit_vtx( px - nx * ext, py - ny * ext, 1, 1, col );

				if ( i == 0 )
				{
					first_top = top;
				}
			}

			for ( auto i = 0; i < seg_count; ++i )
			{
				const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
				const auto ct = first_top + static_cast< std::uint32_t >( i * 2 );
				const auto cb = ct + 1;
				const auto nt = first_top + static_cast< std::uint32_t >( j * 2 );
				const auto nb = nt + 1;

				this->emit_quad( ct, nt, nb, cb );
			}

			return;
		}

		constexpr auto fringe{ 1.0f };
		const auto half = ( thickness - fringe ) * 0.5f;
		const auto half_stroke = std::max( half, 0.0f );
		const auto half_outer = half_stroke + fringe;
		const auto transparent = col.alpha( 0 );

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );

		for ( auto i = 0; i < count; ++i )
		{
			const auto px = points[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = points[ static_cast< std::size_t >( i ) * 2 + 1 ];

			float nx, ny, miter;
			get_normal( i, nx, ny, miter );

			const auto stroke_ext = half_stroke * miter;
			const auto outer_ext = half_outer * miter;

			this->emit_vtx( px + nx * outer_ext, py + ny * outer_ext, 0, 0, transparent );
			this->emit_vtx( px + nx * stroke_ext, py + ny * stroke_ext, 0, 0, col );
			this->emit_vtx( px - nx * stroke_ext, py - ny * stroke_ext, 1, 1, col );
			this->emit_vtx( px - nx * outer_ext, py - ny * outer_ext, 1, 1, transparent );
		}

		for ( auto i = 0; i < seg_count; ++i )
		{
			const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
			const auto ci = base + static_cast< std::uint32_t >( i * 4 );
			const auto ni = base + static_cast< std::uint32_t >( j * 4 );

			this->emit_quad( ci + 0, ci + 1, ni + 1, ni + 0 );
			this->emit_quad( ci + 1, ci + 2, ni + 2, ni + 1 );
			this->emit_quad( ci + 2, ci + 3, ni + 3, ni + 2 );
		}
	}

	void draw_list::polyline_gradient( std::span<const float> points, std::span<const color> colors, bool closed, float thickness, bool aa )
	{
		const auto count = static_cast< int >( points.size( ) ) / 2;
		if ( count < 2 || thickness <= 0.0f || colors.empty( ) )
		{
			return;
		}

		const auto seg_count = closed ? count : ( count - 1 );

		this->ensure_cmd( nullptr );

		std::vector<float> normals( seg_count * 2 );

		for ( auto i = 0; i < seg_count; ++i )
		{
			const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
			const auto dx = points[ static_cast< std::size_t >( j ) * 2 ] - points[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = points[ static_cast< std::size_t >( j ) * 2 + 1 ] - points[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = -dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = dx / len;
			}
		}

		auto get_normal = [ & ]( int i, float& out_nx, float& out_ny, float& out_miter )
			{
				if ( closed )
				{
					const auto prev = ( ( i - 1 ) + seg_count ) % seg_count;
					out_nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ ( static_cast< std::size_t >( i ) % seg_count ) * 2 ] ) * 0.5f;
					out_ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ ( static_cast< std::size_t >( i ) % seg_count ) * 2 + 1 ] ) * 0.5f;
				}
				else if ( i == 0 )
				{
					out_nx = normals[ 0 ];
					out_ny = normals[ 1 ];
				}
				else if ( i == count - 1 )
				{
					out_nx = normals[ ( static_cast< std::size_t >( seg_count ) - 1 ) * 2 ];
					out_ny = normals[ ( static_cast< std::size_t >( seg_count ) - 1 ) * 2 + 1 ];
				}
				else
				{
					out_nx = ( normals[ ( static_cast< std::size_t >( i ) - 1 ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
					out_ny = ( normals[ ( static_cast< std::size_t >( i ) - 1 ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;
				}

				const auto dm = std::sqrt( out_nx * out_nx + out_ny * out_ny );
				if ( dm > 0.0001f )
				{
					out_nx /= dm;
					out_ny /= dm;
					out_miter = std::min( 1.0f / dm, 4.0f );
				}
				else
				{
					out_miter = 1.0f;
				}
			};

		auto get_color = [ & ]( int i ) -> color
			{
				return colors[ std::min( static_cast< std::size_t >( i ), colors.size( ) - 1 ) ];
			};

		if ( !aa )
		{
			const auto half = thickness * 0.5f;
			std::uint32_t first_top{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto px = points[ static_cast< std::size_t >( i ) * 2 ];
				const auto py = points[ static_cast< std::size_t >( i ) * 2 + 1 ];
				const auto c = get_color( i );

				float nx, ny, miter;
				get_normal( i, nx, ny, miter );

				const auto ext = half * miter;

				auto top = this->emit_vtx( px + nx * ext, py + ny * ext, 0, 0, c );
				this->emit_vtx( px - nx * ext, py - ny * ext, 1, 1, c );

				if ( i == 0 )
				{
					first_top = top;
				}
			}

			for ( auto i = 0; i < seg_count; ++i )
			{
				const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
				const auto ct = first_top + static_cast< std::uint32_t >( i * 2 );
				const auto cb = ct + 1;
				const auto nt = first_top + static_cast< std::uint32_t >( j * 2 );
				const auto nb = nt + 1;

				this->emit_quad( ct, nt, nb, cb );
			}

			return;
		}

		constexpr auto fringe{ 1.0f };
		const auto half = ( thickness - fringe ) * 0.5f;
		const auto half_stroke = std::max( half, 0.0f );
		const auto half_outer = half_stroke + fringe;

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );

		for ( auto i = 0; i < count; ++i )
		{
			const auto px = points[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = points[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto c = get_color( i );
			const auto transparent = c.alpha( 0 );

			float nx, ny, miter;
			get_normal( i, nx, ny, miter );

			const auto stroke_ext = half_stroke * miter;
			const auto outer_ext = half_outer * miter;

			this->emit_vtx( px + nx * outer_ext, py + ny * outer_ext, 0, 0, transparent );
			this->emit_vtx( px + nx * stroke_ext, py + ny * stroke_ext, 0, 0, c );
			this->emit_vtx( px - nx * stroke_ext, py - ny * stroke_ext, 1, 1, c );
			this->emit_vtx( px - nx * outer_ext, py - ny * outer_ext, 1, 1, transparent );
		}

		for ( auto i = 0; i < seg_count; ++i )
		{
			const auto j = closed ? ( ( i + 1 ) % count ) : ( i + 1 );
			const auto ci = base + static_cast< std::uint32_t >( i * 4 );
			const auto ni = base + static_cast< std::uint32_t >( j * 4 );

			this->emit_quad( ci + 0, ci + 1, ni + 1, ni + 0 );
			this->emit_quad( ci + 1, ci + 2, ni + 2, ni + 1 );
			this->emit_quad( ci + 2, ci + 3, ni + 3, ni + 2 );
		}
	}

	void draw_list::text( float x, float y, std::string_view str, color col, font* f )
	{
		if ( str.empty( ) || col.a == 0 )
		{
			return;
		}

		if ( !f )
		{
			f = current_font( );
		}

		if ( !f || !f->atlas_srv )
		{
			return;
		}

		// Menu escalado: desenha com a fonte do tamanho real e calcula tudo em
		// pixel de TELA (inteiro), dividindo pela escala no fim — o end_scale
		// multiplica de volta e cada letra cai exata no pixel, sem esticar.
		const auto ts = detail::g.text_scale;
		if ( std::fabs( ts - 1.0f ) > 0.01f )
		{
			if ( auto* v = f->scaled( ts ); v && v != f && v->atlas_srv )
			{
				const auto inv = 1.0f / ts;
				auto px = std::floor( x * ts + 0.5f );
				auto py = std::floor( y * ts + 0.5f + v->ascent );
				const auto line_x = px;

				auto p = str.data( );
				auto end = p + str.size( );
				while ( p < end )
				{
					const auto cp = detail::decode_utf8( p, end );
					if ( cp == U'\n' )
					{
						px = line_x;
						py += v->line_height;
						continue;
					}
					if ( cp < 32 )
					{
						continue;
					}

					auto [owner, gl] = v->resolve( cp );
					if ( gl->width > 0.0f && gl->height > 0.0f )
					{
						owner->flush_atlas( );
						const auto inv_w = 1.0f / static_cast< float >( owner->atlas_w );
						const auto inv_h = 1.0f / static_cast< float >( owner->atlas_h );
						this->ensure_cmd( owner->atlas_srv.Get( ) );

						const auto gx = ( px + gl->bearing_x ) * inv;
						const auto gy = ( py - gl->bearing_y ) * inv;
						const auto gw = gl->width * inv;
						const auto gh = gl->height * inv;
						const auto u0 = gl->atlas_x * inv_w;
						const auto v0 = gl->atlas_y * inv_h;
						const auto u1 = ( gl->atlas_x + gl->width ) * inv_w;
						const auto v1 = ( gl->atlas_y + gl->height ) * inv_h;
						const auto vcol = gl->color_glyph ? color{ 255, 255, 255, col.a } : col;

						auto a = this->emit_vtx( gx, gy, u0, v0, vcol );
						auto b = this->emit_vtx( gx + gw, gy, u1, v0, vcol );
						auto c2 = this->emit_vtx( gx + gw, gy + gh, u1, v1, vcol );
						auto d = this->emit_vtx( gx, gy + gh, u0, v1, vcol );
						this->emit_quad( a, b, c2, d );
					}
					px += gl->advance;
				}
				return;
			}
		}

		auto cx = std::floor( x );
		auto cy = std::floor( y + f->ascent );

		auto p = str.data( );
		auto end = p + str.size( );

		while ( p < end )
		{
			const auto cp = detail::decode_utf8( p, end );
			if ( cp == U'\n' )
			{
				cx = std::floor( x );
				cy += f->line_height;
				continue;
			}

			if ( cp < 32 )
			{
				continue;
			}

			auto [owner, gl] = f->resolve( cp );

			if ( gl->width > 0.0f && gl->height > 0.0f )
			{
				owner->flush_atlas( );

				const auto inv_w = 1.0f / static_cast< float >( owner->atlas_w );
				const auto inv_h = 1.0f / static_cast< float >( owner->atlas_h );

				this->ensure_cmd( owner->atlas_srv.Get( ) );

				const auto gx = cx + gl->bearing_x;
				const auto gy = cy - gl->bearing_y;
				const auto gw = gl->width;
				const auto gh = gl->height;

				const auto u0 = gl->atlas_x * inv_w;
				const auto v0 = gl->atlas_y * inv_h;
				const auto u1 = ( gl->atlas_x + gl->width ) * inv_w;
				const auto v1 = ( gl->atlas_y + gl->height ) * inv_h;

				const auto vcol = gl->color_glyph ? color{ 255, 255, 255, col.a } : col;

				auto a = this->emit_vtx( gx, gy, u0, v0, vcol );
				auto b = this->emit_vtx( gx + gw, gy, u1, v0, vcol );
				auto c2 = this->emit_vtx( gx + gw, gy + gh, u1, v1, vcol );
				auto d = this->emit_vtx( gx, gy + gh, u0, v1, vcol );
				this->emit_quad( a, b, c2, d );
			}

			cx += gl->advance;
		}
	}

	void draw_list::text( float x, float y, std::string_view str, color col, text_style style, font* f )
	{
		this->text( x, y, str, col, style, color{}, f );
	}

	void draw_list::text( float x, float y, std::string_view str, color col, text_style style, color shadow_col, font* f )
	{
		if ( str.empty( ) || col.a == 0 )
		{
			return;
		}

		const auto default_shadow = color{ 0, 0, 0, static_cast< std::uint8_t >( static_cast< float >( col.a ) * 0.64f ) };
		const auto& effect_col = shadow_col.a > 0 ? shadow_col : default_shadow;

		switch ( style )
		{
		case text_style::shadowed:
			this->text( x + 1.0f, y + 1.0f, str, effect_col, f );
			break;

		case text_style::outlined:
		{
			constexpr float offsets[ ][ 2 ]
			{
				{ -1.0f,  0.0f }, { 1.0f, 0.0f },
				{  0.0f, -1.0f }, { 0.0f, 1.0f }
			};

			for ( const auto& [ox, oy] : offsets )
			{
				this->text( x + ox, y + oy, str, effect_col, f );
			}

			break;
		}

		default:
			break;
		}

		this->text( x, y, str, col, f );
	}

	void draw_list::image( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, color tint )
	{
		this->image_uv( x, y, w, h, tex, 0, 0, 1, 1, tint );
	}

	void draw_list::image( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, corner_radius rounding, color tint, bool aa )
	{
		if ( !tex || w <= 0.0f || h <= 0.0f || tint.a == 0 )
		{
			return;
		}

		if ( rounding.tl <= 0.5f && rounding.tr <= 0.5f && rounding.br <= 0.5f && rounding.bl <= 0.5f )
		{
			this->image( x, y, w, h, tex, tint );
			return;
		}

		std::vector<float> path{};
		this->build_rounded_rect_path( x, y, w, h, rounding, path );

		const auto count = static_cast< int >( path.size( ) ) / 2;
		if ( count < 3 )
		{
			return;
		}

		const auto inv_w = 1.0f / w;
		const auto inv_h = 1.0f / h;

		this->ensure_cmd( tex );

		if ( !aa )
		{
			std::uint32_t first{};

			for ( auto i = 0; i < count; ++i )
			{
				const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
				const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
				const auto u = std::clamp( ( px - x ) * inv_w, 0.0f, 1.0f );
				const auto v = std::clamp( ( py - y ) * inv_h, 0.0f, 1.0f );
				const auto vtx = this->emit_vtx( px, py, u, v, tint );

				if ( i == 0 )
				{
					first = vtx;
				}
			}

			for ( auto i = 0; i < count - 2; ++i )
			{
				this->emit_idx( first, first + static_cast< std::uint32_t >( i + 1 ), first + static_cast< std::uint32_t >( i + 2 ) );
			}

			return;
		}

		constexpr auto aa_fringe{ 1.0f };
		constexpr auto aa_half = aa_fringe * 0.5f;

		const auto transparent = tint.alpha( 0 );

		auto centroid_x{ 0.0f };
		auto centroid_y{ 0.0f };

		for ( auto i = 0; i < count; ++i )
		{
			centroid_x += path[ static_cast< std::size_t >( i ) * 2 ];
			centroid_y += path[ static_cast< std::size_t >( i ) * 2 + 1 ];
		}

		centroid_x /= static_cast< float >( count );
		centroid_y /= static_cast< float >( count );

		std::vector<float> normals( count * 2 );

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto dx = path[ static_cast< std::size_t >( j ) * 2 ] - path[ static_cast< std::size_t >( i ) * 2 ];
			const auto dy = path[ static_cast< std::size_t >( j ) * 2 + 1 ] - path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.0001f )
			{
				normals[ static_cast< std::size_t >( i ) * 2 ] = dy / len;
				normals[ static_cast< std::size_t >( i ) * 2 + 1 ] = -dx / len;
			}
		}

		{
			const auto mid_x = ( path[ 0 ] + path[ 2 ] ) * 0.5f;
			const auto mid_y = ( path[ 1 ] + path[ 3 ] ) * 0.5f;
			const auto dot = normals[ 0 ] * ( mid_x - centroid_x ) + normals[ 1 ] * ( mid_y - centroid_y );

			if ( dot < 0.0f )
			{
				for ( auto i = 0; i < count * 2; ++i )
				{
					normals[ i ] = -normals[ i ];
				}
			}
		}

		const auto base = static_cast< std::uint32_t >( this->vertices.size( ) );

		for ( auto i = 0; i < count; ++i )
		{
			const auto prev = ( i + count - 1 ) % count;
			auto nx = ( normals[ static_cast< std::size_t >( prev ) * 2 ] + normals[ static_cast< std::size_t >( i ) * 2 ] ) * 0.5f;
			auto ny = ( normals[ static_cast< std::size_t >( prev ) * 2 + 1 ] + normals[ static_cast< std::size_t >( i ) * 2 + 1 ] ) * 0.5f;

			const auto dm = std::sqrt( nx * nx + ny * ny );
			auto miter{ 1.0f };

			if ( dm > 0.0001f )
			{
				miter = std::min( 1.0f / dm, 4.0f );
				nx /= dm;
				ny /= dm;
			}

			const auto px = path[ static_cast< std::size_t >( i ) * 2 ];
			const auto py = path[ static_cast< std::size_t >( i ) * 2 + 1 ];
			const auto inset = aa_half * miter;
			const auto outset = aa_half * miter;

			const auto u = std::clamp( ( px - x ) * inv_w, 0.0f, 1.0f );
			const auto v = std::clamp( ( py - y ) * inv_h, 0.0f, 1.0f );

			this->emit_vtx( px - nx * inset, py - ny * inset, u, v, tint );
			this->emit_vtx( px + nx * outset, py + ny * outset, u, v, transparent );
		}

		const auto inner0 = base;
		for ( auto i = 0; i < count - 2; ++i )
		{
			this->emit_idx( inner0, base + static_cast< std::uint32_t >( ( i + 1 ) * 2 ), base + static_cast< std::uint32_t >( ( i + 2 ) * 2 ) );
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto j = ( i + 1 ) % count;
			const auto ci = base + static_cast< std::uint32_t >( i * 2 );
			const auto ni = base + static_cast< std::uint32_t >( j * 2 );

			this->emit_quad( ci, ni, ni + 1, ci + 1 );
		}
	}

	void draw_list::image_uv( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, float u0, float v0, float u1, float v1, color tint )
	{
		if ( !tex || w <= 0.0f || h <= 0.0f || tint.a == 0 )
		{
			return;
		}

		this->ensure_cmd( tex );

		const auto a = this->emit_vtx( x, y, u0, v0, tint );
		const auto b = this->emit_vtx( x + w, y, u1, v0, tint );
		const auto c = this->emit_vtx( x + w, y + h, u1, v1, tint );
		const auto d = this->emit_vtx( x, y + h, u0, v1, tint );

		this->emit_quad( a, b, c, d );
	}

	void draw_list::image_uv_mask( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, float u0, float v0, float u1, float v1, color col )
	{
		if ( !tex || w <= 0.0f || h <= 0.0f || col.a == 0 )
		{
			return;
		}

		this->mask_mode = true;
		this->ensure_cmd( tex );
		this->mask_mode = false;

		const auto a = this->emit_vtx( x, y, u0, v0, col );
		const auto b = this->emit_vtx( x + w, y, u1, v0, col );
		const auto c = this->emit_vtx( x + w, y + h, u1, v1, col );
		const auto d = this->emit_vtx( x, y + h, u0, v1, col );

		this->emit_quad( a, b, c, d );
	}

	// ------------------------------------------------------------ vidro liquido
	namespace {

		// raios como o build_rounded_rect_path usa: limitados a metade do menor
		// lado; canto <= 0.5 px conta como vivo
		void glass_radii( float w, float h, const corner_radius& r, float out[ 4 ] )
		{
			const auto max_r = std::min( w, h ) * 0.5f;
			const float in[ 4 ]{ r.tl, r.tr, r.br, r.bl };

			for ( auto i = 0; i < 4; ++i )
			{
				const auto v = std::clamp( in[ i ], 0.0f, max_r );
				out[ i ] = v <= 0.5f ? 0.0f : v;
			}
		}

	} // namespace

	// Chamado pelo rect_filled_blurred logo depois do ensure_cmd: marca o comando
	// como vidro liquido e guarda a geometria pro SDF do shader. Desligado (ou sem
	// shader) nao faz nada e o retangulo sai pelo caminho antigo.
	void draw_list::mark_glass( float x, float y, float w, float h, const corner_radius& r, color tint )
	{
		this->glass_pending = -1;

		const auto& d = detail::g;
		if ( !d.glass.enabled || !d.glass_ps || this->mask_mode || this->commands.empty( ) )
		{
			return;
		}

		// um comando so pra este retangulo (o ensure_cmd pode ter reaproveitado o
		// de um vidro fosco comum): os parametros da lente vao por comando
		if ( this->commands.back( ).idx_count != 0 || this->commands.back( ).glass >= 0 )
		{
			auto cmd = this->commands.back( );
			cmd.idx_offset = static_cast< std::uint32_t >( this->indices.size( ) );
			cmd.idx_count = 0;
			cmd.glass = -1;
			this->commands.push_back( std::move( cmd ) );
		}

		glass_rect gr{};
		gr.x = x;
		gr.y = y;
		gr.w = w;
		gr.h = h;
		glass_radii( w, h, r, gr.r );
		gr.tint_a = static_cast< float >( tint.a ) / 255.0f;
		gr.lens = d.fx.lens;
		gr.glow = d.fx.glow;
		gr.glow_x = d.fx.glow_x;
		gr.glow_y = d.fx.glow_y;

		const auto index = static_cast< std::int32_t >( this->glass_rects.size( ) );
		this->glass_rects.push_back( gr );
		this->commands.back( ).glass = index;
		this->glass_pending = index;
	}

	// O padrao de quem desenha vidro e: rect_filled_blurred( geo ) e em seguida
	// rect_filled( geo, tinta ). Se a tinta vier colada no vidro (mesma geometria,
	// mesmo recorte, nada desenhado no meio) ela entra no shader do vidro: o
	// resultado do miolo e o mesmo dos dois blends, mas a luz de borda fica por
	// cima da tinta e a tinta afina na faixa da lente.
	bool draw_list::fold_glass_ink( float x, float y, float w, float h, const corner_radius& r, color col )
	{
		const auto index = this->glass_pending;
		this->glass_pending = -1;

		// qualquer desenho depois do vidro abre comando novo (nada e mesclado num
		// comando de vidro), entao "ultimo comando = este vidro" basta
		if ( index < 0 || this->commands.empty( ) || this->commands.back( ).glass != index
			|| static_cast< std::size_t >( index ) >= this->glass_rects.size( ) )
		{
			return false;
		}

		const auto& cmd = this->commands.back( );
		const auto has_clip = !this->clip_stack.empty( );
		if ( cmd.has_scissor != has_clip )
		{
			return false;
		}

		if ( has_clip )
		{
			const auto& clip = this->clip_stack.back( );
			if ( cmd.scissor.left != clip.left || cmd.scissor.top != clip.top || cmd.scissor.right != clip.right || cmd.scissor.bottom != clip.bottom )
			{
				return false;
			}
		}

		auto& gr = this->glass_rects[ static_cast< std::size_t >( index ) ];
		const auto same = [ ]( float a, float b ) { return std::fabs( a - b ) <= 0.26f; };
		if ( !same( x, gr.x ) || !same( y, gr.y ) || !same( w, gr.w ) || !same( h, gr.h ) )
		{
			return false;
		}

		float rr[ 4 ]{};
		glass_radii( w, h, r, rr );
		for ( auto i = 0; i < 4; ++i )
		{
			if ( !same( rr[ i ], gr.r[ i ] ) )
			{
				return false;
			}
		}

		gr.ink = col;
		return true;
	}

	void draw_list::ensure_cmd( ID3D11ShaderResourceView* texture )
	{
		auto tex = texture ? texture : detail::g.white_srv.Get( );
		const auto has_clip = !this->clip_stack.empty( );
		D3D11_RECT clip{};

		if ( has_clip )
		{
			clip = this->clip_stack.back( );
		}

		if ( !this->commands.empty( ) )
		{
			auto& last = this->commands.back( );
			if ( last.texture == tex && last.has_scissor == has_clip && last.mask == this->mask_mode && last.glass < 0 )
			{
				if ( !has_clip )
				{
					return;
				}

				if ( last.scissor.left == clip.left && last.scissor.top == clip.top && last.scissor.right == clip.right && last.scissor.bottom == clip.bottom )
				{
					return;
				}
			}
		}

		draw_cmd cmd{};
		cmd.idx_offset = static_cast< std::uint32_t >( this->indices.size( ) );
		cmd.texture = tex;
		cmd.retained_texture = tex;
		cmd.has_scissor = has_clip;
		cmd.scissor = clip;
		cmd.mask = this->mask_mode;
		this->commands.push_back( std::move( cmd ) );
	}

	// ------------------------------------------------------------------- pop
	namespace {

		// Depois de transformar os vertices de uma lista (pos = pivo + (pos - pivo)
		// * scale + d): recortes, retangulos do vidro liquido e o uv do vidro fosco
		// dos comandos a partir de first_cmd acompanham. keep_clip = recorte que
		// ja valia antes (o do pai): comando com ele fica como esta.
		void retarget_cmds( draw_list& dl, std::size_t first_cmd, std::size_t first_vtx, float scale, float px, float py, float dx, float dy, const D3D11_RECT* keep_clip )
		{
			auto* blur_srv = detail::g.blur_chain[ 0 ].srv.Get( );
			const auto bw = static_cast< float >( detail::g.blur_cached_w );
			const auto bh = static_cast< float >( detail::g.blur_cached_h );

			const auto tx = [ & ]( float v ) { return px + ( v - px ) * scale + dx; };
			const auto ty = [ & ]( float v ) { return py + ( v - py ) * scale + dy; };

			for ( auto c = first_cmd > 0 ? first_cmd - 1 : 0; c < dl.commands.size( ); ++c )
			{
				auto& cmd = dl.commands[ c ];
				const auto fresh = c >= first_cmd;

				if ( fresh && cmd.has_scissor )
				{
					const auto parent = keep_clip && cmd.scissor.left == keep_clip->left && cmd.scissor.top == keep_clip->top
						&& cmd.scissor.right == keep_clip->right && cmd.scissor.bottom == keep_clip->bottom;

					if ( !parent )
					{
						cmd.scissor.left = static_cast< LONG >( std::floor( tx( static_cast< float >( cmd.scissor.left ) ) ) );
						cmd.scissor.top = static_cast< LONG >( std::floor( ty( static_cast< float >( cmd.scissor.top ) ) ) );
						cmd.scissor.right = static_cast< LONG >( std::ceil( tx( static_cast< float >( cmd.scissor.right ) ) ) );
						cmd.scissor.bottom = static_cast< LONG >( std::ceil( ty( static_cast< float >( cmd.scissor.bottom ) ) ) );

						if ( keep_clip )
						{
							cmd.scissor.left = std::max( cmd.scissor.left, keep_clip->left );
							cmd.scissor.top = std::max( cmd.scissor.top, keep_clip->top );
							cmd.scissor.right = std::min( cmd.scissor.right, keep_clip->right );
							cmd.scissor.bottom = std::min( cmd.scissor.bottom, keep_clip->bottom );
						}
					}
				}

				if ( fresh && cmd.glass >= 0 && static_cast< std::size_t >( cmd.glass ) < dl.glass_rects.size( ) )
				{
					auto& gr = dl.glass_rects[ static_cast< std::size_t >( cmd.glass ) ];
					gr.x = tx( gr.x );
					gr.y = ty( gr.y );
					gr.w *= scale;
					gr.h *= scale;
					for ( auto& r : gr.r )
					{
						r *= scale;
					}
					gr.scale *= scale;
				}

				if ( blur_srv && cmd.texture == blur_srv && bw > 0.0f && bh > 0.0f )
				{
					for ( auto k = cmd.idx_offset; k < cmd.idx_offset + cmd.idx_count; ++k )
					{
						const auto vi = dl.indices[ k ];
						if ( vi < first_vtx )
						{
							continue;
						}

						auto& vx = dl.vertices[ vi ];
						vx.uv[ 0 ] = vx.pos[ 0 ] / bw;
						vx.uv[ 1 ] = vx.pos[ 1 ] / bh;
					}
				}
			}
		}

	} // namespace

	draw_list::pop_mark draw_list::begin_pop( ) const
	{
		pop_mark m{};
		m.vtx = this->vertices.size( );
		m.cmd = this->commands.size( );
		m.has_clip = !this->clip_stack.empty( );
		if ( m.has_clip )
		{
			m.clip = this->clip_stack.back( );
		}
		return m;
	}

	void draw_list::end_pop( const pop_mark& mark, float scale, float pivot_x, float pivot_y, float dx, float dy, float alpha )
	{
		if ( mark.vtx >= this->vertices.size( ) )
		{
			return;
		}

		const auto a = std::clamp( alpha, 0.0f, 1.0f );
		const auto moved = std::fabs( scale - 1.0f ) > 0.0004f || std::fabs( dx ) > 0.01f || std::fabs( dy ) > 0.01f;
		if ( !moved && a >= 0.999f )
		{
			return;
		}

		for ( auto v = mark.vtx; v < this->vertices.size( ); ++v )
		{
			auto& vx = this->vertices[ v ];
			if ( moved )
			{
				vx.pos[ 0 ] = pivot_x + ( vx.pos[ 0 ] - pivot_x ) * scale + dx;
				vx.pos[ 1 ] = pivot_y + ( vx.pos[ 1 ] - pivot_y ) * scale + dy;
			}
			if ( a < 0.999f )
			{
				vx.col.a = static_cast< std::uint8_t >( static_cast< float >( vx.col.a ) * a );
			}
		}

		if ( moved )
		{
			retarget_cmds( *this, mark.cmd, mark.vtx, scale, pivot_x, pivot_y, dx, dy, mark.has_clip ? &mark.clip : nullptr );
		}
	}

	// ------------------------------------------------------------------ fade
	// Rolagem sem moldura (Island): o conteudo de uma coluna rolavel nao tem
	// fundo pra esconder o corte, entao em vez de um degrade pintado por cima
	// (nao ha cor de fundo: atras e o jogo) o proprio conteudo esmaece nas
	// bordas. begin_fade marca o ponto; end_fade recorta cada triangulo
	// desenhado depois da marca nas linhas das faixas e multiplica o alfa dos
	// vertices por uma rampa linear (0 na borda -> 1 no fim da faixa). Como a
	// rampa e linear dentro de cada faixa, a interpolacao por vertice sai exata.

	draw_list::fade_mark draw_list::begin_fade( )
	{
		// comando novo e vazio, como no begin_scale: sem ele o primeiro desenho
		// depois da marca seria mesclado no comando anterior e nao daria pra
		// reescrever os indices so do trecho marcado
		if ( !this->commands.empty( ) )
		{
			auto sentinel = this->commands.back( );
			sentinel.idx_offset = static_cast< std::uint32_t >( this->indices.size( ) );
			sentinel.idx_count = 0;
			sentinel.glass = -1;
			this->commands.push_back( std::move( sentinel ) );
		}

		fade_mark m{};
		m.idx = this->indices.size( );
		m.cmd = this->commands.empty( ) ? 0 : this->commands.size( ) - 1;
		return m;
	}

	namespace {

		struct fade_vtx
		{
			float x{}, y{}, u{}, v{};
			float r{}, g{}, b{}, a{};
		};

		[[nodiscard]] fade_vtx fade_mix( const fade_vtx& p, const fade_vtx& q, float t )
		{
			return {
				p.x + ( q.x - p.x ) * t, p.y + ( q.y - p.y ) * t,
				p.u + ( q.u - p.u ) * t, p.v + ( q.v - p.v ) * t,
				p.r + ( q.r - p.r ) * t, p.g + ( q.g - p.g ) * t,
				p.b + ( q.b - p.b ) * t, p.a + ( q.a - p.a ) * t };
		}

		// Sutherland-Hodgman contra uma linha horizontal; keep_ge: fica y >= line
		[[nodiscard]] int fade_clip( const fade_vtx* in, int n, fade_vtx* out, float line, bool keep_ge )
		{
			auto count{ 0 };
			for ( auto i = 0; i < n; ++i )
			{
				const auto& p = in[ i ];
				const auto& q = in[ ( i + 1 ) % n ];
				const auto p_in = keep_ge ? p.y >= line : p.y <= line;
				const auto q_in = keep_ge ? q.y >= line : q.y <= line;

				if ( p_in )
				{
					out[ count++ ] = p;
				}
				if ( p_in != q_in )
				{
					const auto dy = q.y - p.y;
					out[ count++ ] = fade_mix( p, q, std::fabs( dy ) > 1e-6f ? ( line - p.y ) / dy : 0.0f );
				}
			}
			return count;
		}

	} // namespace

	void draw_list::end_fade( const fade_mark& mark, float y_top, float y_bottom, float fade_top, float fade_bottom )
	{
		const auto has_top = fade_top > 0.25f;
		const auto has_bottom = fade_bottom > 0.25f;
		if ( ( !has_top && !has_bottom ) || mark.idx >= this->indices.size( ) || mark.cmd >= this->commands.size( ) )
		{
			return;
		}

		constexpr auto k_far{ 1.0e9f };
		// faixas: [a0,a1] sobe de 0 a 1, [a1,b0] cheio, [b0,b1] desce de 1 a 0
		const auto a0 = has_top ? y_top : -k_far;
		const auto a1 = has_top ? y_top + fade_top : -k_far;
		const auto b1 = has_bottom ? y_bottom : k_far;
		const auto b0 = has_bottom ? y_bottom - fade_bottom : k_far;
		if ( a1 >= b0 )
		{
			return;
		}

		std::vector<std::uint32_t> out{};
		out.reserve( this->indices.size( ) - mark.idx + 512 );

		const auto emit_band = [ & ]( const fade_vtx* tri, float lo, float hi, int ramp )
		{
			fade_vtx tmp[ 8 ]{}, poly[ 8 ]{};
			auto n = fade_clip( tri, 3, tmp, lo, true );
			if ( n < 3 ) return;
			n = fade_clip( tmp, n, poly, hi, false );
			if ( n < 3 ) return;

			std::uint32_t ids[ 8 ]{};
			for ( auto i = 0; i < n; ++i )
			{
				auto f{ 1.0f };
				if ( ramp > 0 ) f = std::clamp( ( poly[ i ].y - lo ) / ( hi - lo ), 0.0f, 1.0f );
				else if ( ramp < 0 ) f = std::clamp( ( hi - poly[ i ].y ) / ( hi - lo ), 0.0f, 1.0f );

				const auto c8 = [ ]( float v ) { return static_cast< std::uint8_t >( std::clamp( v + 0.5f, 0.0f, 255.0f ) ); };
				ids[ i ] = this->emit_vtx( poly[ i ].x, poly[ i ].y, poly[ i ].u, poly[ i ].v,
					color{ c8( poly[ i ].r ), c8( poly[ i ].g ), c8( poly[ i ].b ), c8( poly[ i ].a * f ) } );
			}
			for ( auto i = 1; i + 1 < n; ++i )
			{
				out.push_back( ids[ 0 ] );
				out.push_back( ids[ i ] );
				out.push_back( ids[ i + 1 ] );
			}
		};

		for ( auto c = mark.cmd; c < this->commands.size( ); ++c )
		{
			auto& cmd = this->commands[ c ];
			const auto start = static_cast< std::size_t >( cmd.idx_offset );
			const auto count = static_cast< std::size_t >( cmd.idx_count );
			const auto new_offset = mark.idx + out.size( );

			// comando de antes da marca (so o sentinela pode cair aqui): nao mexe
			if ( start < mark.idx )
			{
				continue;
			}

			for ( std::size_t k = 0; k + 2 < count; k += 3 )
			{
				const std::uint32_t i3[ 3 ]{ this->indices[ start + k ], this->indices[ start + k + 1 ], this->indices[ start + k + 2 ] };

				auto y_min{ k_far }, y_max{ -k_far };
				for ( const auto i : i3 )
				{
					const auto y = this->vertices[ i ].pos[ 1 ];
					y_min = std::min( y_min, y );
					y_max = std::max( y_max, y );
				}

				// inteiro na faixa cheia (o caso comum): passa como esta
				if ( y_min >= a1 && y_max <= b0 )
				{
					out.push_back( i3[ 0 ] );
					out.push_back( i3[ 1 ] );
					out.push_back( i3[ 2 ] );
					continue;
				}

				// inteiro fora: alfa zero, nem emite
				if ( y_max <= a0 || y_min >= b1 )
				{
					continue;
				}

				fade_vtx tri[ 3 ]{};
				for ( auto j = 0; j < 3; ++j )
				{
					const auto& v = this->vertices[ i3[ j ] ];
					tri[ j ] = { v.pos[ 0 ], v.pos[ 1 ], v.uv[ 0 ], v.uv[ 1 ],
						static_cast< float >( v.col.r ), static_cast< float >( v.col.g ), static_cast< float >( v.col.b ), static_cast< float >( v.col.a ) };
				}

				if ( has_top ) emit_band( tri, a0, a1, 1 );
				emit_band( tri, a1, b0, 0 );
				if ( has_bottom ) emit_band( tri, b0, b1, -1 );
			}

			cmd.idx_offset = static_cast< std::uint32_t >( new_offset );
			cmd.idx_count = static_cast< std::uint32_t >( mark.idx + out.size( ) - new_offset );
		}

		this->indices.resize( mark.idx );
		this->indices.insert( this->indices.end( ), out.begin( ), out.end( ) );
	}

	std::uint32_t draw_list::emit_vtx( float x, float y, float u, float v, color c )
	{
		auto idx = static_cast< std::uint32_t >( this->vertices.size( ) );
		this->vertices.push_back( { { x, y }, { u, v }, c } );
		return idx;
	}

	void draw_list::emit_idx( std::uint32_t a, std::uint32_t b, std::uint32_t c )
	{
		this->indices.push_back( a );
		this->indices.push_back( b );
		this->indices.push_back( c );
		this->commands.back( ).idx_count += 3;
	}

	void draw_list::emit_quad( std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d )
	{
		this->emit_idx( a, b, c );
		this->emit_idx( a, c, d );
	}

	int draw_list::auto_segments( float radius ) const
	{
		if ( radius <= 0.0f )
		{
			return 4;
		}

		const auto segs = static_cast< int >( std::ceil( std::numbers::pi_v<float> *2.0f * radius / 1.5f ) );
		return std::clamp( segs, 24, 128 );
	}

	void draw_list::build_rounded_rect_path( float x, float y, float w, float h, corner_radius r, std::vector<float>& path ) const
	{
		path.clear( );

		const auto max_r = std::min( w, h ) * 0.5f;
		r.tl = std::clamp( r.tl, 0.0f, max_r );
		r.tr = std::clamp( r.tr, 0.0f, max_r );
		r.br = std::clamp( r.br, 0.0f, max_r );
		r.bl = std::clamp( r.bl, 0.0f, max_r );

		constexpr auto half_pi = std::numbers::pi_v<float> *0.5f;

		auto arc = [ & ]( float cx, float cy, float radius, float start_angle, int segments )
			{
				if ( radius <= 0.5f )
				{
					if ( path.empty( ) || path[ path.size( ) - 2 ] != cx || path[ path.size( ) - 1 ] != cy )
					{
						path.push_back( cx );
						path.push_back( cy );
					}

					return;
				}

				const auto step = half_pi / static_cast< float >( segments );

				for ( auto i = 0; i < segments; ++i )
				{
					const auto a = start_angle + step * static_cast< float >( i );
					path.push_back( cx + std::cos( a ) * radius );
					path.push_back( cy + std::sin( a ) * radius );
				}
			};

		const auto segs_tl = std::max( 1, this->auto_segments( r.tl ) / 4 );
		arc( x + r.tl, y + r.tl, r.tl, std::numbers::pi_v<float>, segs_tl );

		const auto segs_tr = std::max( 1, this->auto_segments( r.tr ) / 4 );
		arc( x + w - r.tr, y + r.tr, r.tr, std::numbers::pi_v<float> +half_pi, segs_tr );

		const auto segs_br = std::max( 1, this->auto_segments( r.br ) / 4 );
		arc( x + w - r.br, y + h - r.br, r.br, 0.0f, segs_br );

		const auto segs_bl = std::max( 1, this->auto_segments( r.bl ) / 4 );
		arc( x + r.bl, y + h - r.bl, r.bl, half_pi, segs_bl );
	}

	void gif_image::update( float dt )
	{
		if ( this->frames.size( ) <= 1 )
		{
			return;
		}

		this->elapsed += dt;

		while ( this->elapsed >= this->frames[ this->current_idx ].delay )
		{
			this->elapsed -= this->frames[ this->current_idx ].delay;
			this->current_idx = ( this->current_idx + 1 ) % static_cast< int >( this->frames.size( ) );
		}
	}

	void gif_image::reset( )
	{
		this->current_idx = 0;
		this->elapsed = 0.0f;
	}

	ID3D11ShaderResourceView* gif_image::current_srv( ) const
	{
		if ( this->composited.empty( ) )
		{
			return nullptr;
		}

		return this->composited[ this->current_idx ].Get( );
	}

	namespace detail {
		// definido junto do load_font, la embaixo.
		font* load_system_font( std::initializer_list<const wchar_t*> candidates, float size_px );
	}

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context )
	{
		if ( !device || !context )
		{
			return false;
		}

		detail::g.device = device;
		detail::g.context = context;

		if ( !detail::create_shaders( ) )
		{
			return false;
		}

		if ( !detail::create_states( ) )
		{
			return false;
		}

		if ( !detail::create_white_texture( ) )
		{
			return false;
		}

		if ( !detail::create_blur_resources( ) )
		{
			return false;
		}

		if ( !detail::create_buffer( device, detail::g.cb, sizeof( float ) * 16, D3D11_BIND_CONSTANT_BUFFER ) )
		{
			return false;
		}

		detail::g.vb_capacity = detail::k_initial_vb_size;
		detail::g.ib_capacity = detail::k_initial_ib_size;

		if ( !detail::create_buffer( device, detail::g.vb, detail::g.vb_capacity, D3D11_BIND_VERTEX_BUFFER ) )
		{
			return false;
		}

		if ( !detail::create_buffer( device, detail::g.ib, detail::g.ib_capacity, D3D11_BIND_INDEX_BUFFER ) )
		{
			return false;
		}

		const auto inter = load_font( std::span<const std::byte>( reinterpret_cast< const std::byte* >( fonts::inter ), sizeof( fonts::inter ) ), 15.0f );
		if ( !inter )
		{
			return false;
		}

		const auto math = load_font( std::span<const std::byte>( reinterpret_cast< const std::byte* >( fonts::noto_math ), sizeof( fonts::noto_math ) ), 15.0f );
		if ( math )
		{
			inter->fallback = math;
			detail::g.math_font = math;
		}

		// Inter cobre latim + cirilico, e so. Nick em japones/chines/coreano ou com
		// emoji caia no missing_glyph mesmo chegando correto da memoria do jogo.
		// As fontes do Windows resolvem isso sem inchar a DLL: sao carregadas do
		// disco em vez de embutidas.
		auto* tail = math ? math : inter;

		const auto chain = [ &tail ]( font* next )
			{
				if ( next )
				{
					tail->fallback = next;
					tail = next;
				}
			};

		chain( detail::load_system_font( { L"YuGothR.ttc", L"YuGothM.ttc", L"msgothic.ttc", L"meiryo.ttc", L"msyh.ttc", L"simsun.ttc", L"malgun.ttf" }, 15.0f ) );
		chain( detail::load_system_font( { L"seguiemj.ttf" }, 15.0f ) );
		chain( detail::load_system_font( { L"seguisym.ttf", L"arial.ttf" }, 15.0f ) );

		QueryPerformanceFrequency( &detail::g.perf_freq );
		QueryPerformanceCounter( &detail::g.last_time );

		return true;
	}

	void begin_frame( bool update_timing )
	{
		detail::g.text_scale = 1.0f;
		detail::g.time_scale = 1.0f;
		detail::g.fx = glass_fx{};
		// The host can leave a radar/shadow/blur viewport active. Only the bound
		// output texture defines our pixel coordinate space. Query it here, on
		// the render thread, before building any draw lists.
		ComPtr<ID3D11RenderTargetView> output;
		if ( detail::g.context ) detail::g.context->OMGetRenderTargets( 1, &output, nullptr );
		ComPtr<ID3D11Resource> resource;
		ComPtr<ID3D11Texture2D> texture;
		if ( output ) output->GetResource( &resource );
		if ( resource && SUCCEEDED( resource.As( &texture ) ) )
		{
			D3D11_TEXTURE2D_DESC desc{};
			texture->GetDesc( &desc );
			set_viewport_size( static_cast<int>( desc.Width ), static_cast<int>( desc.Height ) );
		}
		else set_viewport_size( 0, 0 );

		if ( update_timing )
		{
			LARGE_INTEGER now{};
			QueryPerformanceCounter( &now );

			const auto ticks = now.QuadPart - detail::g.last_time.QuadPart;
			detail::g.dt = static_cast< float >( ticks ) / static_cast< float >( detail::g.perf_freq.QuadPart );
			detail::g.dt = std::min( detail::g.dt, 0.1f );
			detail::g.last_time = now;
#ifdef AMPHS_PREVIEW
			// so no AmphsPreview: AMPHS_ANIM_SLOWMO=<fator, ex 0.1> desacelera as
			// animacoes pra printar um quadro do meio delas
			{
				static bool s_slowmo_read{};
				static float s_slowmo{ 1.0f };
				if ( !s_slowmo_read )
				{
					s_slowmo_read = true;
					char buf[ 32 ]{};
					const auto n = GetEnvironmentVariableA( "AMPHS_ANIM_SLOWMO", buf, sizeof( buf ) );
					const auto v = n > 0 && n < sizeof( buf ) ? std::strtof( buf, nullptr ) : 1.0f;
					s_slowmo = v > 0.0f && v <= 4.0f ? v : 1.0f;
				}
				detail::g.dt *= s_slowmo;
			}
#endif

			if ( detail::g.dt > 0.0f )
			{
				const auto instant = 1.0f / detail::g.dt;
				detail::g.fps = detail::g.fps * 0.9f + instant * 0.1f;
			}
		}

		for ( auto i = 0; i < 3; ++i )
		{
			detail::g.lists[ i ].clear( );
			detail::g.glow_lists[ i ].clear( );
		}
	}

	void end_frame( )
	{
		auto& d = detail::g;
		const auto [width, height] = viewport_size( );
		if ( !d.context || width <= 0 || height <= 0 ) return;
#ifdef AMPHS_PREVIEW
		detail::prof_begin( );
#endif
		const D3D11_VIEWPORT vp{ 0, 0, static_cast<float>( width ), static_cast<float>( height ), 0, 1 };

		D3D11_RECT full_scissor{};
		full_scissor.right = static_cast< LONG >( std::ceil( vp.Width ) );
		full_scissor.bottom = static_cast< LONG >( std::ceil( vp.Height ) );

		auto bb_w{ 0 };
		auto bb_h{ 0 };

		{
			ComPtr<ID3D11RenderTargetView> rtv{};
			d.context->OMGetRenderTargets( 1, &rtv, nullptr );

			if ( rtv )
			{
				ComPtr<ID3D11Resource> res{};
				rtv->GetResource( &res );

				ComPtr<ID3D11Texture2D> bb_tex{};
				if ( res && SUCCEEDED( res.As( &bb_tex ) ) )
				{
					D3D11_TEXTURE2D_DESC desc{};
					bb_tex->GetDesc( &desc );
					bb_w = static_cast< int >( desc.Width );
					bb_h = static_cast< int >( desc.Height );
				}
			}
		}

		if ( bb_w > 0 && bb_h > 0 && ( bb_w != d.blur_cached_w || bb_h != d.blur_cached_h ) )
		{
			detail::create_blur_textures( bb_w, bb_h );
		}

		{
			D3D11_MAPPED_SUBRESOURCE cb_map{};
			if ( SUCCEEDED( d.context->Map( d.cb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &cb_map ) ) )
			{
				auto m = static_cast< float* >( cb_map.pData );
				std::memset( m, 0, sizeof( float ) * 16 );

				m[ 0 ] = 2.0f / vp.Width;
				m[ 5 ] = 2.0f / -vp.Height;
				m[ 10 ] = 0.5f;
				m[ 12 ] = -1.0f;
				m[ 13 ] = 1.0f;
				m[ 14 ] = 0.5f;
				m[ 15 ] = 1.0f;

				d.context->Unmap( d.cb.Get( ), 0 );
			}
		}

		auto setup_pipeline = [ & ]( )
			{
				d.context->RSSetViewports( 1, &vp );
				d.context->IASetInputLayout( d.layout.Get( ) );
				d.context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );

				const std::uint32_t stride = sizeof( vertex );
				const std::uint32_t zero{ 0 };
				d.context->IASetVertexBuffers( 0, 1, d.vb.GetAddressOf( ), &stride, &zero );
				d.context->IASetIndexBuffer( d.ib.Get( ), DXGI_FORMAT_R32_UINT, 0 );

				d.context->VSSetShader( d.vs.Get( ), nullptr, 0 );
				d.context->VSSetConstantBuffers( 0, 1, d.cb.GetAddressOf( ) );
				d.context->PSSetShader( d.ps.Get( ), nullptr, 0 );
				d.context->PSSetSamplers( 0, 1, d.sampler.GetAddressOf( ) );

				d.context->RSSetState( d.rasterizer.Get( ) );
				d.context->RSSetScissorRects( 1, &full_scissor );

				constexpr float bf[ 4 ]{ 0, 0, 0, 0 };
				d.context->OMSetBlendState( d.blend.Get( ), bf, 0xffffffff );
				d.context->OMSetDepthStencilState( d.depth.Get( ), 0 );
			};

		auto blur_srv = d.blur_chain[ 0 ].srv.Get( );

		auto render_layer = [ & ]( draw_list& dl )
			{
				if ( dl.vertices.empty( ) || dl.commands.empty( ) )
				{
					return;
				}

				const auto vtx_bytes = static_cast< std::uint32_t >( dl.vertices.size( ) ) * static_cast< std::uint32_t >( sizeof( vertex ) );
				const auto idx_bytes = static_cast< std::uint32_t >( dl.indices.size( ) ) * static_cast< std::uint32_t >( sizeof( std::uint32_t ) );

				detail::grow_buffer( d.vb, d.vb_capacity, vtx_bytes, D3D11_BIND_VERTEX_BUFFER );
				detail::grow_buffer( d.ib, d.ib_capacity, idx_bytes, D3D11_BIND_INDEX_BUFFER );

				D3D11_MAPPED_SUBRESOURCE vtx_map{}, idx_map{};

				if ( FAILED( d.context->Map( d.vb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &vtx_map ) ) )
				{
					return;
				}

				if ( FAILED( d.context->Map( d.ib.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &idx_map ) ) )
				{
					d.context->Unmap( d.vb.Get( ), 0 );
					return;
				}

				std::memcpy( vtx_map.pData, dl.vertices.data( ), vtx_bytes );
				std::memcpy( idx_map.pData, dl.indices.data( ), idx_bytes );

				d.context->Unmap( d.vb.Get( ), 0 );
				d.context->Unmap( d.ib.Get( ), 0 );

				auto pipeline_dirty{ true };
				auto blur_stale{ true };
				ID3D11ShaderResourceView* bound_tex{ nullptr };
				auto bound_scissor = full_scissor;
				auto bound_ps{ 0 }; // 0 normal, 1 silhueta, 2 vidro liquido
				auto scene_bound{ false };

				for ( auto i = 0ull; i < dl.commands.size( ); ++i )
				{
					auto& cmd = dl.commands[ i ];

					if ( cmd.idx_count == 0 )
					{
						continue;
					}

					const auto is_blur = blur_srv && cmd.texture == blur_srv;

					if ( is_blur && blur_stale && d.blur_scene_tex )
					{
						detail::run_blur_pass( );
						pipeline_dirty = true;
						blur_stale = false;
					}

					if ( pipeline_dirty )
					{
						setup_pipeline( );
						pipeline_dirty = false;
						bound_tex = nullptr;
						bound_scissor = full_scissor;
						bound_ps = 0;
					}

					const auto want_glass = is_blur && cmd.glass >= 0 && d.glass_ps && d.glass_cb
						&& static_cast< std::size_t >( cmd.glass ) < dl.glass_rects.size( );
					const auto want_ps = want_glass ? 2 : ( cmd.mask && d.mask_ps ? 1 : 0 );
					if ( want_ps != bound_ps )
					{
						d.context->PSSetShader( want_ps == 2 ? d.glass_ps.Get( ) : want_ps == 1 ? d.mask_ps.Get( ) : d.ps.Get( ), nullptr, 0 );
						bound_ps = want_ps;
					}

					if ( want_glass )
					{
						detail::update_glass_cb( dl.glass_rects[ static_cast< std::size_t >( cmd.glass ) ] );
						d.context->PSSetConstantBuffers( 0, 1, d.glass_cb.GetAddressOf( ) );

						// t1 = cena nitida que alimentou o blur (so leitura: o
						// blur_pass copia pra ela, nunca a usa de alvo)
						auto* scene = d.blur_scene_srv.Get( );
						d.context->PSSetShaderResources( 1, 1, &scene );
						scene_bound = true;
#ifdef AMPHS_PREVIEW
						++detail::prof.glass_rects;
#endif
					}

					auto scissor = full_scissor;

					if ( cmd.has_scissor )
					{
						scissor.left = std::max( full_scissor.left, cmd.scissor.left );
						scissor.top = std::max( full_scissor.top, cmd.scissor.top );
						scissor.right = std::min( full_scissor.right, cmd.scissor.right );
						scissor.bottom = std::min( full_scissor.bottom, cmd.scissor.bottom );

						if ( scissor.right <= scissor.left || scissor.bottom <= scissor.top )
						{
							continue;
						}
					}

					if ( scissor.left != bound_scissor.left || scissor.top != bound_scissor.top || scissor.right != bound_scissor.right || scissor.bottom != bound_scissor.bottom )
					{
						d.context->RSSetScissorRects( 1, &scissor );
						bound_scissor = scissor;
					}

					if ( cmd.texture != bound_tex )
					{
						d.context->PSSetShaderResources( 0, 1, &cmd.texture );
						bound_tex = cmd.texture;
					}

					d.context->DrawIndexed( cmd.idx_count, cmd.idx_offset, 0 );

					if ( !is_blur )
					{
						blur_stale = true;
					}
				}

				// a proxima camada (e quem mais desenhar depois) espera o shader normal
				if ( bound_ps != 0 )
				{
					d.context->PSSetShader( d.ps.Get( ), nullptr, 0 );
				}

				if ( scene_bound )
				{
					ID3D11ShaderResourceView* none{ nullptr };
					d.context->PSSetShaderResources( 1, 1, &none );
				}
			};

		auto has_any_glow{ false };

		for ( auto i = 0; i < 3; ++i )
		{
			if ( !d.glow_lists[ i ].vertices.empty( ) )
			{
				has_any_glow = true;
				break;
			}
		}

		if ( has_any_glow && d.glow_rtv && d.glow_srv && d.blur_cached_w > 0 && d.blur_cached_h > 0 )
		{
			auto* ctx = d.context.Get( );

			ComPtr<ID3D11RenderTargetView> orig_rtv{};
			ComPtr<ID3D11DepthStencilView> orig_dsv{};
			ctx->OMGetRenderTargets( 1, &orig_rtv, &orig_dsv );

			D3D11_VIEWPORT orig_vp{};
			UINT orig_vp_count{ 1 };
			ctx->RSGetViewports( &orig_vp_count, &orig_vp );

			const float clear_col[ 4 ]{};
			ctx->ClearRenderTargetView( d.glow_rtv.Get( ), clear_col );

			ctx->OMSetRenderTargets( 1, d.glow_rtv.GetAddressOf( ), nullptr );

			D3D11_VIEWPORT glow_vp{};
			glow_vp.Width = static_cast< float >( d.blur_cached_w );
			glow_vp.Height = static_cast< float >( d.blur_cached_h );
			glow_vp.MaxDepth = 1.0f;
			ctx->RSSetViewports( 1, &glow_vp );

			for ( auto i = 0; i < 3; ++i )
			{
				detail::render_draw_list_to_rt( d.glow_lists[ i ], d.blur_cached_w, d.blur_cached_h );
			}

			ctx->OMSetRenderTargets( 1, orig_rtv.GetAddressOf( ), orig_dsv.Get( ) );
			ctx->RSSetViewports( 1, &orig_vp );

			detail::run_glow_blur( 3 );

			auto blurred = d.blur_chain[ 0 ].srv.Get( );
			if ( blurred )
			{
				constexpr auto composite_tint = color{ 255, 255, 255, 255 };

				draw_list composite{};
				composite.ensure_cmd( blurred );

				const auto fw = static_cast< float >( d.blur_cached_w );
				const auto fh = static_cast< float >( d.blur_cached_h );

				auto a = composite.emit_vtx( 0, 0, 0, 0, composite_tint );
				auto b = composite.emit_vtx( fw, 0, 1, 0, composite_tint );
				auto c = composite.emit_vtx( fw, fh, 1, 1, composite_tint );
				auto dd = composite.emit_vtx( 0, fh, 0, 1, composite_tint );
				composite.emit_quad( a, b, c, dd );

				const auto cvb = static_cast< std::uint32_t >( composite.vertices.size( ) * sizeof( vertex ) );
				const auto cib = static_cast< std::uint32_t >( composite.indices.size( ) * sizeof( std::uint32_t ) );

				detail::grow_buffer( d.vb, d.vb_capacity, cvb, D3D11_BIND_VERTEX_BUFFER );
				detail::grow_buffer( d.ib, d.ib_capacity, cib, D3D11_BIND_INDEX_BUFFER );

				D3D11_MAPPED_SUBRESOURCE vm{}, im{};

				if ( SUCCEEDED( ctx->Map( d.vb.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &vm ) ) )
				{
					if ( SUCCEEDED( ctx->Map( d.ib.Get( ), 0, D3D11_MAP_WRITE_DISCARD, 0, &im ) ) )
					{
						std::memcpy( vm.pData, composite.vertices.data( ), cvb );
						std::memcpy( im.pData, composite.indices.data( ), cib );
						ctx->Unmap( d.ib.Get( ), 0 );
					}

					ctx->Unmap( d.vb.Get( ), 0 );
				}

				setup_pipeline( );

				constexpr float bf[ 4 ]{};
				ctx->OMSetBlendState( d.glow_additive_blend.Get( ), bf, 0xffffffff );
				ctx->PSSetShaderResources( 0, 1, &blurred );
				ctx->DrawIndexed( composite.commands[ 0 ].idx_count, 0, 0 );

				ID3D11ShaderResourceView* null_srv{};
				ctx->PSSetShaderResources( 0, 1, &null_srv );
				ctx->OMSetBlendState( d.blend.Get( ), bf, 0xffffffff );
			}
		}

		render_layer( d.lists[ 0 ] );
		render_layer( d.lists[ 1 ] );
		render_layer( d.lists[ 2 ] );
#ifdef AMPHS_PREVIEW
		detail::prof_end( );
#endif
	}

	static draw_list* scale_list( int i )
	{
		return i < 3 ? &detail::g.lists[ i ] : &detail::g.glow_lists[ i - 3 ];
	}

	scale_mark begin_scale( )
	{
		scale_mark m{};
		for ( auto i = 0; i < 6; ++i )
		{
			auto* dl = scale_list( i );
			m.vtx[ i ] = dl->vertices.size( );
			// Comando novo e vazio: sem isto o primeiro desenho escalado poderia
			// ser mesclado no comando anterior (mesma textura/scissor) e o
			// scissor dele seria escalado junto.
			if ( !dl->commands.empty( ) )
			{
				auto sentinel = dl->commands.back( );
				sentinel.idx_offset = static_cast< std::uint32_t >( dl->indices.size( ) );
				sentinel.idx_count = 0;
				sentinel.glass = -1;
				dl->commands.push_back( std::move( sentinel ) );
			}
			m.cmd[ i ] = dl->commands.size( );
			if ( !dl->commands.empty( ) ) m.cmd[ i ] -= 1;
		}
		return m;
	}

	void fade_since( const scale_mark& mark, float alpha )
	{
		if ( alpha >= 0.999f )
		{
			return;
		}

		const auto a = std::clamp( alpha, 0.0f, 1.0f );
		for ( auto i = 0; i < 6; ++i )
		{
			auto* dl = scale_list( i );
			for ( auto v = mark.vtx[ i ]; v < dl->vertices.size( ); ++v )
			{
				auto& col = dl->vertices[ v ].col;
				col.a = static_cast< std::uint8_t >( static_cast< float >( col.a ) * a );
			}
		}
	}

	void scale_since( const scale_mark& mark, float scale, float pivot_x, float pivot_y )
	{
		if ( std::fabs( scale - 1.0f ) < 0.0004f )
		{
			return;
		}

		for ( auto i = 0; i < 6; ++i )
		{
			auto* dl = scale_list( i );
			if ( mark.vtx[ i ] >= dl->vertices.size( ) )
			{
				continue;
			}

			for ( auto v = mark.vtx[ i ]; v < dl->vertices.size( ); ++v )
			{
				auto& vx = dl->vertices[ v ];
				vx.pos[ 0 ] = pivot_x + ( vx.pos[ 0 ] - pivot_x ) * scale;
				vx.pos[ 1 ] = pivot_y + ( vx.pos[ 1 ] - pivot_y ) * scale;
			}

			retarget_cmds( *dl, mark.cmd[ i ], mark.vtx[ i ], scale, pivot_x, pivot_y, 0.0f, 0.0f, nullptr );
		}
	}

	void end_scale( const scale_mark& mark, float scale )
	{
		if ( std::fabs( scale - 1.0f ) < 0.001f )
		{
			return;
		}

		auto* blur_srv = detail::g.blur_chain[ 0 ].srv.Get( );
		const auto bw = static_cast< float >( detail::g.blur_cached_w );
		const auto bh = static_cast< float >( detail::g.blur_cached_h );

		for ( auto i = 0; i < 6; ++i )
		{
			auto* dl = scale_list( i );

			for ( auto v = mark.vtx[ i ]; v < dl->vertices.size( ); ++v )
			{
				dl->vertices[ v ].pos[ 0 ] *= scale;
				dl->vertices[ v ].pos[ 1 ] *= scale;
			}

			for ( auto c = mark.cmd[ i ]; c < dl->commands.size( ); ++c )
			{
				auto& cmd = dl->commands[ c ];

				if ( cmd.has_scissor )
				{
					cmd.scissor.left = static_cast< LONG >( std::floor( cmd.scissor.left * scale ) );
					cmd.scissor.top = static_cast< LONG >( std::floor( cmd.scissor.top * scale ) );
					cmd.scissor.right = static_cast< LONG >( std::ceil( cmd.scissor.right * scale ) );
					cmd.scissor.bottom = static_cast< LONG >( std::ceil( cmd.scissor.bottom * scale ) );
				}

				// vidro liquido: centro/raios do SDF acompanham os vertices
				if ( cmd.glass >= 0 && static_cast< std::size_t >( cmd.glass ) < dl->glass_rects.size( ) )
				{
					auto& gr = dl->glass_rects[ static_cast< std::size_t >( cmd.glass ) ];
					gr.x *= scale;
					gr.y *= scale;
					gr.w *= scale;
					gr.h *= scale;
					for ( auto& r : gr.r )
					{
						r *= scale;
					}
					gr.scale *= scale;
					gr.glow_x *= scale;
					gr.glow_y *= scale;
				}

				// vidro fosco amostra a cena na posicao da tela: o uv sai da
				// posicao, entao tem que acompanhar o vertice escalado
				if ( blur_srv && cmd.texture == blur_srv && bw > 0.0f && bh > 0.0f )
				{
					for ( auto k = cmd.idx_offset; k < cmd.idx_offset + cmd.idx_count; ++k )
					{
						auto& vx = dl->vertices[ dl->indices[ k ] ];
						vx.uv[ 0 ] = vx.pos[ 0 ] / bw;
						vx.uv[ 1 ] = vx.pos[ 1 ] / bh;
					}
				}
			}
		}
	}

	draw_list& get( layer l )
	{
		return detail::g.lists[ static_cast< int >( l ) ];
	}

	draw_list& get_glow( layer l )
	{
		return detail::g.glow_lists[ static_cast< int >( l ) ];
	}

	glass_style& glass_params( )
	{
		return detail::g.glass;
	}

	void set_glass_fx( const glass_fx& fx )
	{
		detail::g.fx = fx;
	}

	const glass_fx& current_glass_fx( )
	{
		return detail::g.fx;
	}

	ComPtr<ID3D11ShaderResourceView> create_srv_from_rgba( const std::uint8_t* pixels, int w, int h )
	{
		D3D11_TEXTURE2D_DESC td{};
		td.Width = static_cast< UINT >( w );
		td.Height = static_cast< UINT >( h );
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA init{};
		init.pSysMem = pixels;
		init.SysMemPitch = static_cast< UINT >( w * 4 );

		ComPtr<ID3D11Texture2D> tex{};
		if ( FAILED( detail::g.device->CreateTexture2D( &td, &init, &tex ) ) )
		{
			return nullptr;
		}

		D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
		sv.Format = td.Format;
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = 1;

		ComPtr<ID3D11ShaderResourceView> srv{};
		if ( FAILED( detail::g.device->CreateShaderResourceView( tex.Get( ), &sv, &srv ) ) )
		{
			return nullptr;
		}

		return srv;
	}

	ComPtr<ID3D11ShaderResourceView> load_texture( std::span<const std::byte> data, int* w, int* h )
	{
		static ComPtr<IWICImagingFactory> factory = [ ]
			{
				ComPtr<IWICImagingFactory> f{};
				( void )CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &f ) );
				return f;
			}( );

		if ( !factory )
		{
			return nullptr;
		}

		ComPtr<IWICStream> stream{};
		if ( FAILED( factory->CreateStream( &stream ) ) )
		{
			return nullptr;
		}

		if ( FAILED( stream->InitializeFromMemory( reinterpret_cast< BYTE* >( const_cast< std::byte* >( data.data( ) ) ), static_cast< DWORD >( data.size( ) ) ) ) )
		{
			return nullptr;
		}

		ComPtr<IWICBitmapDecoder> decoder{};
		if ( FAILED( factory->CreateDecoderFromStream( stream.Get( ), nullptr, WICDecodeMetadataCacheOnDemand, &decoder ) ) )
		{
			return nullptr;
		}

		ComPtr<IWICBitmapFrameDecode> frame{};
		if ( FAILED( decoder->GetFrame( 0, &frame ) ) )
		{
			return nullptr;
		}

		std::uint32_t width, height;
		frame->GetSize( &width, &height );

		ComPtr<IWICFormatConverter> converter;
		if ( FAILED( factory->CreateFormatConverter( &converter ) ) )
		{
			return nullptr;
		}

		if ( FAILED( converter->Initialize( frame.Get( ), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) ) )
		{
			return nullptr;
		}

		std::vector<BYTE> pixels( width * height * 4 );
		if ( FAILED( converter->CopyPixels( nullptr, width * 4, static_cast< std::uint32_t >( pixels.size( ) ), pixels.data( ) ) ) )
		{
			return nullptr;
		}

		if ( w ) { *w = static_cast< int >( width ); }
		if ( h ) { *h = static_cast< int >( height ); }

		D3D11_TEXTURE2D_DESC td{};
		td.Width = width;
		td.Height = height;
		td.MipLevels = 0;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

		ComPtr<ID3D11Texture2D> tex{};
		if ( FAILED( detail::g.device->CreateTexture2D( &td, nullptr, &tex ) ) )
		{
			return nullptr;
		}

		detail::g.context->UpdateSubresource( tex.Get( ), 0, nullptr, pixels.data( ), width * 4, 0 );

		D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
		sv.Format = td.Format;
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = static_cast< UINT >( -1 );

		ComPtr<ID3D11ShaderResourceView> srv{};
		if ( FAILED( detail::g.device->CreateShaderResourceView( tex.Get( ), &sv, &srv ) ) )
		{
			return nullptr;
		}

		detail::g.context->GenerateMips( srv.Get( ) );
		return srv;
	}

	ComPtr<ID3D11ShaderResourceView> load_svg( std::span<const std::byte> data, float scale, int* out_width, int* out_height )
	{
		std::string str( reinterpret_cast< const char* >( data.data( ) ), data.size( ) );

		auto image = nsvgParse( str.data( ), "px", 96.0f );
		if ( !image )
		{
			return nullptr;
		}

		const auto width = static_cast< int >( image->width * scale );
		const auto height = static_cast< int >( image->height * scale );

		if ( width <= 0 || height <= 0 )
		{
			nsvgDelete( image );
			return nullptr;
		}

		auto rast = nsvgCreateRasterizer( );
		if ( !rast )
		{
			nsvgDelete( image );
			return nullptr;
		}

		std::vector<unsigned char> pixels( static_cast< std::size_t >( width ) * height * 4 );
		nsvgRasterize( rast, image, 0, 0, scale, pixels.data( ), width, height, width * 4 );
		nsvgDeleteRasterizer( rast );
		nsvgDelete( image );

		if ( out_width ) { *out_width = width; }
		if ( out_height ) { *out_height = height; }

		static ComPtr<IWICImagingFactory> factory = [ ]
			{
				ComPtr<IWICImagingFactory> f{};
				( void )CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &f ) );
				return f;
			}( );

		if ( !factory )
		{
			return nullptr;
		}

		ComPtr<IWICBitmap> wic_bitmap{};
		if ( FAILED( factory->CreateBitmapFromMemory( static_cast< UINT >( width ), static_cast< UINT >( height ), GUID_WICPixelFormat32bppRGBA, static_cast< UINT >( width ) * 4, static_cast< UINT >( pixels.size( ) ), pixels.data( ), &wic_bitmap ) ) )
		{
			return nullptr;
		}

		ComPtr<IStream> mem_stream{};
		if ( FAILED( CreateStreamOnHGlobal( nullptr, TRUE, &mem_stream ) ) )
		{
			return nullptr;
		}

		ComPtr<IWICBitmapEncoder> encoder{};
		if ( FAILED( factory->CreateEncoder( GUID_ContainerFormatPng, nullptr, &encoder ) ) )
		{
			return nullptr;
		}

		if ( FAILED( encoder->Initialize( mem_stream.Get( ), WICBitmapEncoderNoCache ) ) )
		{
			return nullptr;
		}

		ComPtr<IWICBitmapFrameEncode> frame{};
		if ( FAILED( encoder->CreateNewFrame( &frame, nullptr ) ) )
		{
			return nullptr;
		}

		if ( FAILED( frame->Initialize( nullptr ) ) )
		{
			return nullptr;
		}

		if ( FAILED( frame->SetSize( static_cast< UINT >( width ), static_cast< UINT >( height ) ) ) )
		{
			return nullptr;
		}

		auto fmt = GUID_WICPixelFormat32bppRGBA;
		if ( FAILED( frame->SetPixelFormat( &fmt ) ) )
		{
			return nullptr;
		}

		if ( FAILED( frame->WriteSource( wic_bitmap.Get( ), nullptr ) ) )
		{
			return nullptr;
		}

		if ( FAILED( frame->Commit( ) ) || FAILED( encoder->Commit( ) ) )
		{
			return nullptr;
		}

		STATSTG stat{};
		if ( FAILED( mem_stream->Stat( &stat, 1 ) ) )
		{
			return nullptr;
		}

		const auto png_size = static_cast< std::size_t >( stat.cbSize.QuadPart );
		std::vector<std::byte> png_data( png_size );

		LARGE_INTEGER seek{};
		mem_stream->Seek( seek, STREAM_SEEK_SET, nullptr );

		ULONG read{};
		if ( FAILED( mem_stream->Read( png_data.data( ), static_cast< ULONG >( png_size ), &read ) ) )
		{
			return nullptr;
		}

		return load_texture( std::span<const std::byte>{ png_data.data( ), read }, nullptr, nullptr );
	}

	ComPtr<ID3D11ShaderResourceView> load_svg( const char* svg_text, float scale, int* out_width, int* out_height )
	{
		return load_svg( std::span<const std::byte>{ reinterpret_cast< const std::byte* >( svg_text ), std::strlen( svg_text ) }, scale, out_width, out_height );
	}

	gif_image load_gif( std::span<const std::byte> data )
	{
		gif_image result{};

		static ComPtr<IWICImagingFactory> factory = [ ]
			{
				ComPtr<IWICImagingFactory> f{};
				( void )CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &f ) );
				return f;
			}( );

		if ( !factory || !detail::g.device )
		{
			return result;
		}

		ComPtr<IWICStream> stream{};
		if ( FAILED( factory->CreateStream( &stream ) ) )
		{
			return result;
		}

		if ( FAILED( stream->InitializeFromMemory( reinterpret_cast< BYTE* >( const_cast< std::byte* >( data.data( ) ) ), static_cast< DWORD >( data.size( ) ) ) ) )
		{
			return result;
		}

		ComPtr<IWICBitmapDecoder> decoder{};
		if ( FAILED( factory->CreateDecoderFromStream( stream.Get( ), nullptr, WICDecodeMetadataCacheOnDemand, &decoder ) ) )
		{
			return result;
		}

		UINT frame_count{};
		if ( FAILED( decoder->GetFrameCount( &frame_count ) ) || frame_count == 0 )
		{
			return result;
		}

		{
			ComPtr<IWICMetadataQueryReader> meta{};
			if ( SUCCEEDED( decoder->GetMetadataQueryReader( &meta ) ) )
			{
				PROPVARIANT val{};

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/logscrdesc/Width", &val ) ) && val.vt == VT_UI2 )
				{
					result.canvas_w = val.uiVal;
				}
				PropVariantClear( &val );

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/logscrdesc/Height", &val ) ) && val.vt == VT_UI2 )
				{
					result.canvas_h = val.uiVal;
				}
				PropVariantClear( &val );
			}
		}

		if ( result.canvas_w <= 0 || result.canvas_h <= 0 )
		{
			ComPtr<IWICBitmapFrameDecode> f0{};
			if ( SUCCEEDED( decoder->GetFrame( 0, &f0 ) ) )
			{
				UINT w{}, h{};
				f0->GetSize( &w, &h );
				result.canvas_w = static_cast< int >( w );
				result.canvas_h = static_cast< int >( h );
			}
		}

		if ( result.canvas_w <= 0 || result.canvas_h <= 0 )
		{
			return result;
		}

		struct raw_frame
		{
			std::vector<std::uint8_t> pixels;
			int x{}, y{}, w{}, h{};
			float delay{};
			int disposal{};
		};

		std::vector<raw_frame> raw( frame_count );
		result.frames.resize( frame_count );

		for ( UINT i = 0; i < frame_count; ++i )
		{
			ComPtr<IWICBitmapFrameDecode> frame{};
			if ( FAILED( decoder->GetFrame( i, &frame ) ) )
			{
				return {};
			}

			UINT fw{}, fh{};
			frame->GetSize( &fw, &fh );

			auto& rf = raw[ i ];
			rf.w = static_cast< int >( fw );
			rf.h = static_cast< int >( fh );

			ComPtr<IWICMetadataQueryReader> meta{};
			if ( SUCCEEDED( frame->GetMetadataQueryReader( &meta ) ) )
			{
				PROPVARIANT val{};

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/imgdesc/Left", &val ) ) && val.vt == VT_UI2 )
				{
					rf.x = val.uiVal;
				}
				PropVariantClear( &val );

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/imgdesc/Top", &val ) ) && val.vt == VT_UI2 )
				{
					rf.y = val.uiVal;
				}
				PropVariantClear( &val );

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/grctlext/Delay", &val ) ) && val.vt == VT_UI2 )
				{
					rf.delay = static_cast< float >( val.uiVal ) * 0.01f;
					if ( rf.delay < 0.02f )
					{
						rf.delay = 0.1f;
					}
				}
				else
				{
					rf.delay = 0.1f;
				}
				PropVariantClear( &val );

				PropVariantInit( &val );
				if ( SUCCEEDED( meta->GetMetadataByName( L"/grctlext/Disposal", &val ) ) && val.vt == VT_UI1 )
				{
					rf.disposal = val.bVal;
				}
				PropVariantClear( &val );
			}
			else
			{
				rf.delay = 0.1f;
			}

			ComPtr<IWICFormatConverter> converter{};
			if ( FAILED( factory->CreateFormatConverter( &converter ) ) )
			{
				return {};
			}

			if ( FAILED( converter->Initialize( frame.Get( ), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) ) )
			{
				return {};
			}

			rf.pixels.resize( static_cast< std::size_t >( fw ) * fh * 4 );
			if ( FAILED( converter->CopyPixels( nullptr, fw * 4, static_cast< UINT >( rf.pixels.size( ) ), rf.pixels.data( ) ) ) )
			{
				return {};
			}

			result.frames[ i ].delay = rf.delay;
			result.frames[ i ].x = rf.x;
			result.frames[ i ].y = rf.y;
			result.frames[ i ].w = rf.w;
			result.frames[ i ].h = rf.h;
			result.frames[ i ].disposal = rf.disposal;
		}

		const auto canvas_bytes = static_cast< std::size_t >( result.canvas_w ) * result.canvas_h * 4;
		std::vector<std::uint8_t> canvas( canvas_bytes, 0 );
		std::vector<std::uint8_t> prev_canvas;

		result.composited.resize( frame_count );

		for ( UINT i = 0; i < frame_count; ++i )
		{
			auto& rf = raw[ i ];

			if ( rf.disposal == 3 )
			{
				prev_canvas = canvas;
			}

			for ( int row = 0; row < rf.h; ++row )
			{
				const auto dy = rf.y + row;
				if ( dy < 0 || dy >= result.canvas_h )
				{
					continue;
				}

				for ( int col = 0; col < rf.w; ++col )
				{
					const auto dx = rf.x + col;
					if ( dx < 0 || dx >= result.canvas_w )
					{
						continue;
					}

					const auto src = ( static_cast< std::size_t >( row ) * rf.w + col ) * 4;
					const auto dst = ( static_cast< std::size_t >( dy ) * result.canvas_w + dx ) * 4;
					const auto sa = rf.pixels[ src + 3 ];

					if ( sa == 255 )
					{
						canvas[ dst + 0 ] = rf.pixels[ src + 0 ];
						canvas[ dst + 1 ] = rf.pixels[ src + 1 ];
						canvas[ dst + 2 ] = rf.pixels[ src + 2 ];
						canvas[ dst + 3 ] = 255;
					}
					else if ( sa > 0 )
					{
						const auto da = canvas[ dst + 3 ];
						const auto inv = 255 - sa;
						const auto out_a = sa + ( ( da * inv ) / 255 );

						if ( out_a > 0 )
						{
							canvas[ dst + 0 ] = static_cast< std::uint8_t >( ( rf.pixels[ src + 0 ] * sa + canvas[ dst + 0 ] * da * inv / 255 ) / out_a );
							canvas[ dst + 1 ] = static_cast< std::uint8_t >( ( rf.pixels[ src + 1 ] * sa + canvas[ dst + 1 ] * da * inv / 255 ) / out_a );
							canvas[ dst + 2 ] = static_cast< std::uint8_t >( ( rf.pixels[ src + 2 ] * sa + canvas[ dst + 2 ] * da * inv / 255 ) / out_a );
							canvas[ dst + 3 ] = static_cast< std::uint8_t >( out_a );
						}
					}
				}
			}

			result.composited[ i ] = create_srv_from_rgba( canvas.data( ), result.canvas_w, result.canvas_h );
			if ( !result.composited[ i ] )
			{
				result.frames.clear( );
				result.composited.clear( );
				return result;
			}

			switch ( rf.disposal )
			{
			case 2:
			{
				for ( int row = 0; row < rf.h; ++row )
				{
					const auto dy = rf.y + row;
					if ( dy < 0 || dy >= result.canvas_h )
					{
						continue;
					}

					const auto x0 = std::max( 0, rf.x );
					const auto x1 = std::min( result.canvas_w, rf.x + rf.w );

					if ( x0 < x1 )
					{
						const auto off = ( static_cast< std::size_t >( dy ) * result.canvas_w + x0 ) * 4;
						std::memset( &canvas[ off ], 0, static_cast< std::size_t >( x1 - x0 ) * 4 );
					}
				}
				break;
			}

			case 3:
				if ( !prev_canvas.empty( ) )
				{
					canvas = prev_canvas;
				}

				break;

			default:
				break;
			}
		}

		return result;
	}

	namespace detail {

		// FT_New_Memory_Face NAO copia o buffer: ele precisa sobreviver a fonte pelo
		// resto do processo. Por isso os bytes ficam num static, nao numa local.
		font* load_system_font( std::initializer_list<const wchar_t*> candidates, float size_px )
		{
			static std::vector<std::vector<char>> s_keepalive{};

			wchar_t windows_dir[ MAX_PATH ]{};
			if ( !GetWindowsDirectoryW( windows_dir, MAX_PATH ) )
			{
				return nullptr;
			}

			for ( const auto* candidate : candidates )
			{
				const auto path = std::wstring{ windows_dir } + L"\Fonts\\" + candidate;

				std::ifstream file( path, std::ios::binary | std::ios::ate );
				if ( !file )
				{
					continue;
				}

				const auto size = file.tellg( );
				if ( size <= 0 )
				{
					continue;
				}

				std::vector<char> bytes( static_cast< std::size_t >( size ) );
				file.seekg( 0 );
				if ( !file.read( bytes.data( ), size ) )
				{
					continue;
				}

				// mover o vector preserva o ponteiro do heap, entao o realloc do
				// s_keepalive nao invalida o buffer que o freetype ja esta usando.
				s_keepalive.push_back( std::move( bytes ) );
				const auto& stored = s_keepalive.back( );

				if ( auto* loaded = load_font( std::span<const std::byte>(
					reinterpret_cast< const std::byte* >( stored.data( ) ), stored.size( ) ), size_px ) )
				{
					return loaded;
				}

				s_keepalive.pop_back( );
			}

			return nullptr;
		}

	} // namespace detail

	font* load_font( std::span<const std::byte> data, float size_px, int atlas_w, int atlas_h )
	{
		FT_Library ft{};
		if ( FT_Init_FreeType( &ft ) != 0 )
		{
			return nullptr;
		}

		FT_Face face{};
		if ( FT_New_Memory_Face( ft, reinterpret_cast< const FT_Byte* >( data.data( ) ), static_cast< FT_Long >( data.size( ) ), 0, &face ) != 0 )
		{
			FT_Done_FreeType( ft );
			return nullptr;
		}

		FT_Size_RequestRec req{};
		req.type = FT_SIZE_REQUEST_TYPE_REAL_DIM;
		req.height = static_cast< FT_Long >( size_px * 64.0f );
		FT_Request_Size( face, &req );

		auto f = std::make_unique<font>( );
		f->source = data;
		f->size = size_px;
		f->atlas_w = atlas_w;
		f->atlas_h = atlas_h;
		f->ascent = static_cast< float >( FT_MulFix( face->ascender, face->size->metrics.y_scale ) ) / 64.0f;
		f->descent = static_cast< float >( FT_MulFix( face->descender, face->size->metrics.y_scale ) ) / 64.0f;
		f->line_height = static_cast< float >( face->size->metrics.height ) / 64.0f;
		f->ft_library = ft;
		f->ft_face = face;
		f->atlas_bitmap.resize( static_cast< std::size_t >( atlas_w * atlas_h ) * 4, 0 );

		for ( auto i = 0; i < 96; ++i )
		{
			f->rasterize( static_cast< char32_t >( 32 + i ) );
		}

		D3D11_TEXTURE2D_DESC td{};
		td.Width = static_cast< UINT >( atlas_w );
		td.Height = static_cast< UINT >( atlas_h );
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA init{};
		init.pSysMem = f->atlas_bitmap.data( );
		init.SysMemPitch = static_cast< UINT >( atlas_w * 4 );

		if ( FAILED( detail::g.device->CreateTexture2D( &td, &init, &f->atlas_tex ) ) )
		{
			return nullptr;
		}

		D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
		sv.Format = td.Format;
		sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = 1;

		if ( FAILED( detail::g.device->CreateShaderResourceView( f->atlas_tex.Get( ), &sv, &f->atlas_srv ) ) )
		{
			return nullptr;
		}

		f->atlas_dirty = false;

		detail::g.fonts.push_back( std::move( f ) );
		auto result = detail::g.fonts.back( ).get( );

		if ( !detail::g.primary_font )
		{
			detail::g.primary_font = result;
			detail::g.font_stack.push_back( result );
		}

		return result;
	}

	void push_font( font* f )
	{
		detail::g.font_stack.push_back( f ? f : detail::g.primary_font );
	}

	void pop_font( )
	{
		if ( detail::g.font_stack.size( ) > 1 )
		{
			detail::g.font_stack.pop_back( );
		}
	}

	font* current_font( )
	{
		return detail::g.font_stack.empty( ) ? detail::g.primary_font : detail::g.font_stack.back( );
	}

	font* primary_font( )
	{
		return detail::g.primary_font;
	}

	void set_viewport_size( int width, int height )
	{
		const auto packed = width > 0 && height > 0
			? ( static_cast<std::uint64_t>( width ) << 32 ) | static_cast<std::uint32_t>( height ) : 0;
		detail::output_size.store( packed, std::memory_order_release );
	}

	std::pair<int, int> viewport_size( )
	{
		const auto packed = detail::output_size.load( std::memory_order_acquire );
		return { static_cast<int>( packed >> 32 ), static_cast<int>( packed & 0xffffffffu ) };
	}

	std::pair<float, float> measure_text( std::string_view str, font* f )
	{
		auto ff = f ? f : current_font( );
		if ( !ff )
		{
			return { 0.0f, 0.0f };
		}

		// com escala, mede na fonte que vai desenhar (a do tamanho real) e volta
		// pra unidade logica: o layout bate com o texto desenhado
		const auto ts = detail::g.text_scale;
		if ( std::fabs( ts - 1.0f ) > 0.01f )
		{
			if ( auto* v = ff->scaled( ts ) )
			{
				const auto [w, h] = v->measure( str );
				return { std::ceil( w / ts ), h / ts };
			}
		}

		return ff->measure( str );
	}

	void set_text_scale( float scale )
	{
		detail::g.text_scale = ( std::isfinite( scale ) && scale > 0.1f ) ? scale : 1.0f;
	}

	float text_scale( )
	{
		return detail::g.text_scale;
	}

	font* font::scaled( float scale )
	{
		if ( this->source.empty( ) || this->size <= 0.0f )
		{
			return nullptr;
		}

		const auto key = static_cast< int >( std::lround( scale * 20.0f ) );
		if ( key == 20 )
		{
			return this;
		}

		for ( auto& [k, f] : this->variants )
		{
			if ( k == key )
			{
				return f;
			}
		}

		// arrastando a borda passa por varias escalas: guarda so as 2 ultimas
		// (cada uma e um atlas de textura)
		while ( this->variants.size( ) >= 2 )
		{
			auto* old = this->variants.front( ).second;
			this->variants.erase( this->variants.begin( ) );
			auto& list = detail::g.fonts;
			list.erase( std::remove_if( list.begin( ), list.end( ), [ old ]( const std::unique_ptr<font>& p ) { return p.get( ) == old; } ), list.end( ) );
		}

		auto* v = load_font( this->source, this->size * static_cast< float >( key ) / 20.0f, 512, 512 );
		if ( !v )
		{
			return nullptr;
		}
		v->fallback = this->fallback ? this->fallback->scaled( scale ) : nullptr;
		this->variants.emplace_back( key, v );
		return v;
	}

	float delta_time( )
	{
		const auto scale = detail::g.time_scale;
		if ( scale == 1.0f )
		{
			return detail::g.dt;
		}
		return std::min( detail::g.dt * scale, 0.05f );
	}

	void set_time_scale( float scale )
	{
		detail::g.time_scale = std::isfinite( scale ) ? std::clamp( scale, 0.25f, 4.0f ) : 1.0f;
	}

	void set_blur_strength( int levels )
	{
		detail::g.blur_levels = std::clamp( levels, 0, detail::state::k_blur_iterations );
	}

	int blur_strength( )
	{
		return detail::g.blur_levels;
	}

	float framerate( )
	{
		return detail::g.fps;
	}

	ID3D11Device* device( )
	{
		return detail::g.device.Get( );
	}

} // namespace xdraw
