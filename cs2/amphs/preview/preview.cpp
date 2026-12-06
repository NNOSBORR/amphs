// ─── AmphsPreview.exe ────────────────────────────────────────────────────────
// Standalone DX11 window that renders the real in-game menu (xdraw + xui)
// without injecting into CS2.
//
// Build : build_preview.bat  (root)     Output: cs2\bin\AmphsPreview.exe
// Usage : INSERT toggles the menu, ESC quits.
//
// It links the ACTUAL menu translation units — no forked copy of the UI — plus
// preview_stubs.cpp, which supplies the game-side symbols the menu references.
// ─────────────────────────────────────────────────────────────────────────────

#include <pch/pch.hpp>

#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>

#include <d3d11.h>
#include <dxgi.h>

#include "resource.h"

#pragma comment( lib, "d3d11.lib" )
#pragma comment( lib, "dxgi.lib" )

// binds de demonstracao: o construtor de xui::setting registra no xui::binds,
// entao eles aparecem no keybind list REAL (widgets::keybinds) sem stub nenhum.
// toggle + active=true porque hold_on e reavaliado por frame pelo estado da tecla.
static xui::setting s_demo_bind_tp{ true, { VK_MBUTTON, xui::bind_mode::toggle, true }, "thirdperson", "preview" };

namespace {

	HWND g_window{ nullptr };
	ID3D11Device* g_device{ nullptr };
	ID3D11DeviceContext* g_device_context{ nullptr };
	IDXGISwapChain* g_swap_chain{ nullptr };

	bool create_device( HWND window )
	{
		DXGI_SWAP_CHAIN_DESC desc{};
		desc.BufferCount = 2;
		desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.BufferDesc.RefreshRate.Numerator = 60;
		desc.BufferDesc.RefreshRate.Denominator = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.OutputWindow = window;
		desc.SampleDesc.Count = 1;
		desc.Windowed = TRUE;
		desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

		D3D_FEATURE_LEVEL level{};

		return SUCCEEDED( D3D11CreateDeviceAndSwapChain(
			nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
			nullptr, 0, D3D11_SDK_VERSION,
			&desc, &g_swap_chain, &g_device, &level, &g_device_context ) );
	}

	void destroy_device( )
	{
		if ( g_swap_chain )
		{
			g_swap_chain->Release( );
			g_swap_chain = nullptr;
		}

		if ( g_device_context )
		{
			g_device_context->Release( );
			g_device_context = nullptr;
		}

		if ( g_device )
		{
			g_device->Release( );
			g_device = nullptr;
		}
	}

	// Teste automatizado: AMPHS_PREVIEW_SHOT=<pasta>. Quando aparece <pasta>\shot.req,
	// o backbuffer do frame vira <pasta>\shot.bmp e o .req some. Le o backbuffer
	// direto (PrintWindow/print da tela nao servem com a janela atras do jogo).
	void maybe_save_shot( )
	{
		static char dir[ MAX_PATH ]{};
		static const bool enabled = GetEnvironmentVariableA( "AMPHS_PREVIEW_SHOT", dir, sizeof( dir ) ) > 0;
		if ( !enabled )
			return;
		const auto req = std::string( dir ) + "\\shot.req";
		if ( GetFileAttributesA( req.c_str( ) ) == INVALID_FILE_ATTRIBUTES )
			return;

		ID3D11Texture2D* back{};
		if ( FAILED( g_swap_chain->GetBuffer( 0, __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &back ) ) ) )
			return;
		D3D11_TEXTURE2D_DESC desc{};
		back->GetDesc( &desc );
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		ID3D11Texture2D* staging{};
		if ( SUCCEEDED( g_device->CreateTexture2D( &desc, nullptr, &staging ) ) )
		{
			g_device_context->CopyResource( staging, back );
			D3D11_MAPPED_SUBRESOURCE map{};
			if ( SUCCEEDED( g_device_context->Map( staging, 0, D3D11_MAP_READ, 0, &map ) ) )
			{
				const auto w = static_cast< int >( desc.Width ), h = static_cast< int >( desc.Height );
				std::vector<std::uint8_t> px( static_cast< std::size_t >( w ) * h * 4 );
				for ( auto y = 0; y < h; ++y )
				{
					const auto* src = static_cast< const std::uint8_t* >( map.pData ) + static_cast< std::size_t >( y ) * map.RowPitch;
					auto* dst = px.data( ) + static_cast< std::size_t >( y ) * w * 4;
					for ( auto x = 0; x < w; ++x )
					{
						// RGBA -> BGRA (BMP)
						dst[ x * 4 + 0 ] = src[ x * 4 + 2 ];
						dst[ x * 4 + 1 ] = src[ x * 4 + 1 ];
						dst[ x * 4 + 2 ] = src[ x * 4 + 0 ];
						dst[ x * 4 + 3 ] = 255;
					}
				}
				g_device_context->Unmap( staging, 0 );

				BITMAPFILEHEADER fh{};
				BITMAPINFOHEADER ih{};
				ih.biSize = sizeof( ih );
				ih.biWidth = w;
				ih.biHeight = -h;
				ih.biPlanes = 1;
				ih.biBitCount = 32;
				fh.bfType = 0x4D42;
				fh.bfOffBits = sizeof( fh ) + sizeof( ih );
				fh.bfSize = fh.bfOffBits + static_cast< DWORD >( px.size( ) );
				if ( auto* f = std::fopen( ( std::string( dir ) + "\\shot.bmp" ).c_str( ), "wb" ) )
				{
					std::fwrite( &fh, sizeof( fh ), 1, f );
					std::fwrite( &ih, sizeof( ih ), 1, f );
					std::fwrite( px.data( ), 1, px.size( ), f );
					std::fclose( f );
				}
			}
			staging->Release( );
		}
		back->Release( );
		DeleteFileA( req.c_str( ) );
	}

	LRESULT __stdcall wnd_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
	{
		switch ( msg )
		{
		case WM_SIZE:
			if ( g_device && wparam != SIZE_MINIMIZED )
			{
				rendering::g_context.on_resize_buffers( );
				g_swap_chain->ResizeBuffers( 0, LOWORD( lparam ), HIWORD( lparam ), DXGI_FORMAT_UNKNOWN, 0 );
				rendering::g_context.on_resize_buffers_post( g_swap_chain );
			}
			return 0;

		case WM_KEYDOWN:
			if ( !( lparam & ( 1 << 30 ) ) )
			{
				if ( wparam == VK_INSERT )
				{
					rendering::g_menu.toggle( );
					return 0;
				}

				// ESC com a busca aberta so fecha a busca (o menu trata a tecla)
				// (campo de texto / editor Lua focado: ESC e deles, nao fecha o preview)
				if ( wparam == VK_ESCAPE && !rendering::g_menu.is_search_open( ) && !xui::ctx( ).active_text_input )
				{
					PostQuitMessage( 0 );
					return 0;
				}
			}
			break;

		case WM_DESTROY:
			PostQuitMessage( 0 );
			return 0;

		default:
			break;
		}

		xui::wndproc( msg, wparam, lparam );

		return DefWindowProcW( hwnd, msg, wparam, lparam );
	}

} // namespace

int __stdcall wWinMain( HINSTANCE instance, HINSTANCE, PWSTR, int )
{
	// WIC (xdraw::load_texture: miniaturas JPEG/PNG do menu) precisa de COM nesta
	// thread; no jogo o entry.cpp ja inicializa. Sem isso toda miniatura sai vazia.
	( void )CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED );

	WNDCLASSEXW wc{};
	wc.cbSize = sizeof( wc );
	wc.style = CS_CLASSDC;
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = instance;
	wc.hCursor = LoadCursorW( nullptr, IDC_ARROW );
	wc.hIcon = LoadIconW( instance, MAKEINTRESOURCEW( IDI_AMPHS_ICON ) );
	wc.hIconSm = wc.hIcon;
	wc.lpszClassName = L"AmphsPreview";

	if ( !RegisterClassExW( &wc ) )
	{
		return 1;
	}

	constexpr auto width{ 1280 };
	constexpr auto height{ 800 };

	const auto x = ( GetSystemMetrics( SM_CXSCREEN ) - width ) / 2;
	const auto y = ( GetSystemMetrics( SM_CYSCREEN ) - height ) / 2;

	g_window = CreateWindowExW( 0, wc.lpszClassName, L"amphs.club",
		WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y, width, height,
		nullptr, nullptr, instance, nullptr );

	if ( !g_window || !create_device( g_window ) )
	{
		destroy_device( );
		UnregisterClassW( wc.lpszClassName, instance );
		return 1;
	}

	ShowWindow( g_window, SW_SHOW );
	UpdateWindow( g_window );

	// widgets visiveis de cara: keybind list ligado (INSERT abre o menu para arrastar)
	settings::g_misc.m_keybind_list.enabled.value = true;
	settings::g_misc.m_impacts.hit_log.value = true;
	settings::g_misc.m_watermark.enabled.value = true;
	// watermark completo no preview pra avaliar o layout (usuario, ping, fps, hora)
	settings::g_misc.m_watermark.show_user.value = true;
	settings::g_misc.m_watermark.show_ping.value = true;
	settings::g_misc.m_watermark.show_fps.value = true;
	settings::g_misc.m_watermark.show_time.value = true;

	MSG msg{};

	while ( msg.message != WM_QUIT )
	{
		if ( PeekMessageW( &msg, nullptr, 0, 0, PM_REMOVE ) )
		{
			TranslateMessage( &msg );
			DispatchMessageW( &msg );
			continue;
		}

		// same entry point the Present hook uses in-game: it lazily initializes
		// xdraw/xui/fonts on the first call and then draws the menu
		rendering::g_context.on_present( g_swap_chain );
		maybe_save_shot( );

		g_swap_chain->Present( 1, 0 );
	}

	rendering::g_menu.shutdown( );
	rendering::g_context.shutdown( );
	destroy_device( );
	DestroyWindow( g_window );
	UnregisterClassW( wc.lpszClassName, instance );

	return 0;
}
