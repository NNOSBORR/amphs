#include <pch/pch.hpp>

#include "lua_internal.hpp"
#include "policy.hpp"

#include <core/rendering/rendering.hpp>

#include <wincodec.h>
#include <wrl/client.h>
#include <core/rendering/hud_fonts.hpp>

// render.* 2D (so dentro do callback "paint") e client.notify. Roda na DLL e
// no preview. Tudo aqui executa na thread do present, dentro do frame do xdraw.

namespace lua::detail {

	namespace {

		// ------------------------------------------------------------------
		// imagens: render.load_image / render.image / render.image_uv
		// ------------------------------------------------------------------
		// Arquivo em lua\images\ (nome passa por policy::check_asset_name). O
		// load_image le e sonda tamanho/quadros na hora; a textura so nasce no
		// primeiro render.image, na thread do present (load_texture gera mips no
		// contexto imediato). O __gc pode rodar com a textura ainda na draw list
		// do frame atual, entao a liberacao vai pra uma fila drenada no comeco do
		// proximo on_paint (render_begin_frame), quando o frame ja foi desenhado.

		constexpr const char* k_image_mt = "amphs.image";
		constexpr const char* k_image_exts = ".png;.jpg;.jpeg;.gif;.bmp";
		constexpr const char* k_image_count_key = "amphs.image_count";
		constexpr std::size_t k_image_max_bytes = 16u * 1024 * 1024;
		constexpr int k_image_max_side = 4096;
		constexpr int k_gif_max_side = 2048;
		constexpr int k_gif_max_frames = 512;
		constexpr std::uint64_t k_gif_max_pixels = 16ull * 1024 * 1024;   // canvas * quadros (frames + compostos)
		constexpr int k_images_per_script = 32;

		struct lua_image
		{
			std::string name{};
			std::string bytes{};   // arquivo cru ate virar textura
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
			xdraw::gif_image gif{};
			int w{}, h{}, frames{ 1 };
			int want_frame{ -1 };  // set_frame antes de decodificar
			bool animated{}, decoded{}, failed{};
			float speed{ 1.0f };
			std::uint64_t ticked{}; // ultimo frame em que o gif andou
		};

		struct image_ud { lua_image* p; };

		xdraw::draw_list* paint_list( lua_State* L );   // definido junto do render.* abaixo

		std::mutex g_release_mtx{};
		std::vector<std::unique_ptr<lua_image>> g_release{};
		std::uint64_t g_frame{ 1 };

		std::wstring widen( std::string_view s )
		{
			if ( s.empty( ) ) return {};
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			std::wstring out( static_cast< std::size_t >( std::max( n, 0 ) ), L'\0' );
			if ( n > 0 ) MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), out.data( ), n );
			return out;
		}

		// tamanho e quadros sem tocar na GPU; recusa o que estouraria memoria no decode
		bool probe_image( const std::string& data, bool gif, int& w, int& h, int& frames, std::string& why )
		{
			using Microsoft::WRL::ComPtr;
			ComPtr<IWICImagingFactory> factory{};
			auto hr = CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) );
			if ( hr == CO_E_NOTINITIALIZED )
			{
				( void )CoInitializeEx( nullptr, COINIT_MULTITHREADED );
				hr = CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) );
			}
			if ( FAILED( hr ) || !factory ) { why = "image decoder unavailable"; return false; }

			ComPtr<IWICStream> stream{};
			ComPtr<IWICBitmapDecoder> decoder{};
			ComPtr<IWICBitmapFrameDecode> frame{};
			UINT count{}, fw{}, fh{};
			if ( FAILED( factory->CreateStream( &stream ) )
				|| FAILED( stream->InitializeFromMemory( reinterpret_cast< BYTE* >( const_cast< char* >( data.data( ) ) ), static_cast< DWORD >( data.size( ) ) ) )
				|| FAILED( factory->CreateDecoderFromStream( stream.Get( ), nullptr, WICDecodeMetadataCacheOnDemand, &decoder ) )
				|| FAILED( decoder->GetFrameCount( &count ) ) || count == 0
				|| FAILED( decoder->GetFrame( 0, &frame ) ) || FAILED( frame->GetSize( &fw, &fh ) ) || fw == 0 || fh == 0 )
			{
				why = "not a valid image";
				return false;
			}

			w = static_cast< int >( std::min<UINT>( fw, 1u << 20 ) );
			h = static_cast< int >( std::min<UINT>( fh, 1u << 20 ) );
			frames = gif ? static_cast< int >( std::min<UINT>( count, 1u << 20 ) ) : 1;
			// gif: o canvas de load_gif e a "logical screen" do cabecalho, nao o quadro 0
			if ( gif && data.size( ) >= 10 && std::memcmp( data.data( ), "GIF", 3 ) == 0 )
			{
				const auto* b = reinterpret_cast< const unsigned char* >( data.data( ) );
				w = std::max( w, b[ 6 ] | ( b[ 7 ] << 8 ) );
				h = std::max( h, b[ 8 ] | ( b[ 9 ] << 8 ) );
			}

			if ( frames > 1 )
			{
				if ( w > k_gif_max_side || h > k_gif_max_side || frames > k_gif_max_frames
					|| static_cast< std::uint64_t >( w ) * h * frames > k_gif_max_pixels )
				{
					why = "gif too big (max 2048x2048, 512 frames, ~16M pixels in total)";
					return false;
				}
			}
			else if ( w > k_image_max_side || h > k_image_max_side )
			{
				why = "image too big (max 4096x4096)";
				return false;
			}
			return true;
		}

		lua_image& check_image( lua_State* L, int idx )
		{
			auto* ud = static_cast< image_ud* >( luaL_checkudata( L, idx, k_image_mt ) );
			if ( !ud->p ) luaL_error( L, "image was released" );
			return *ud->p;
		}

		bool ensure_texture( lua_State* L, lua_image& im )
		{
			if ( im.decoded ) return true;
			if ( im.failed ) return false;
			const std::span data{ reinterpret_cast< const std::byte* >( im.bytes.data( ) ), im.bytes.size( ) };
			if ( im.animated )
			{
				im.gif = xdraw::load_gif( data );
				im.decoded = im.gif.valid( );
				if ( im.decoded )
				{
					im.frames = im.gif.frame_count( );
					if ( im.want_frame >= 0 ) im.gif.current_idx = std::min( im.want_frame, im.frames - 1 );
				}
			}
			else
			{
				im.srv = xdraw::load_texture( data );
				im.decoded = im.srv != nullptr;
			}
			std::string{ }.swap( im.bytes );
			if ( !im.decoded )
			{
				im.failed = true;
				log_script( L, "image '" + im.name + "' failed to decode" );
			}
			return im.decoded;
		}

		ID3D11ShaderResourceView* image_srv( lua_image& im )
		{
			if ( !im.animated ) return im.srv.Get( );
			if ( im.ticked != g_frame )
			{
				im.ticked = g_frame;
				im.gif.update( std::clamp( xdraw::delta_time( ) * im.speed, 0.0f, 1.0f ) );
			}
			return im.gif.current_srv( );
		}

		int l_render_load_image( lua_State* L )
		{
			// load_image(file) -> image | nil, erro      (arquivo em lua\images\)
			std::size_t len{};
			const char* s = luaL_checklstring( L, 1, &len );
			const std::string name{ s, len };
			std::string why{};
			if ( !policy::check_asset_name( name, k_image_exts, why ) )
			{
				lua_pushnil( L );
				lua_pushstring( L, why.c_str( ) );
				return 2;
			}
			lua_getfield( L, LUA_REGISTRYINDEX, k_image_count_key );
			const auto count = static_cast< int >( lua_tointeger( L, -1 ) );
			lua_pop( L, 1 );
			if ( count >= k_images_per_script )
			{
				lua_pushnil( L );
				lua_pushstring( L, "too many images (32 per script; load them once at the top of the script)" );
				return 2;
			}

			auto path = lua_dir( ) + L"\\images";
			CreateDirectoryW( path.c_str( ), nullptr );
			path += L'\\';
			path += widen( name );

			auto im = std::make_unique<lua_image>( );
			const bool gif = name.size( ) > 4 && _stricmp( name.c_str( ) + name.size( ) - 4, ".gif" ) == 0;
			if ( !read_binary( path, im->bytes, k_image_max_bytes ) )
				why = "file not found in lua\\images (or bigger than 16 MB)";
			else if ( probe_image( im->bytes, gif, im->w, im->h, im->frames, why ) )
				why.clear( );
			if ( !why.empty( ) )
			{
				lua_pushnil( L );
				lua_pushstring( L, why.c_str( ) );
				return 2;
			}
			im->animated = gif && im->frames > 1;
			im->name = name;

			auto* ud = static_cast< image_ud* >( lua_newuserdatauv( L, sizeof( image_ud ), 0 ) );
			ud->p = nullptr;
			luaL_setmetatable( L, k_image_mt );
			ud->p = im.release( );
			lua_pushinteger( L, count + 1 );
			lua_setfield( L, LUA_REGISTRYINDEX, k_image_count_key );
			return 1;
		}

		int l_render_image( lua_State* L )
		{
			// image(img, x, y [, w, h [, color [, rounding]]])
			auto* dl = paint_list( L );
			auto& im = check_image( L, 1 );
			const auto x = num( L, 2 ), y = num( L, 3 );
			const auto w = opt_num( L, 4, static_cast< float >( im.w ) );
			const auto h = opt_num( L, 5, static_cast< float >( im.h ) );
			const auto tint = lua_isnoneornil( L, 6 ) ? xdraw::color{ 255, 255, 255, 255 } : check_color( L, 6 );
			const auto round = opt_num( L, 7, 0.0f );
			if ( w <= 0.0f || h <= 0.0f || tint.a == 0 || !ensure_texture( L, im ) ) return 0;
			auto* srv = image_srv( im );
			if ( !srv ) return 0;
			if ( round > 0.0f )
				dl->image( x, y, w, h, srv, xdraw::corner_radius{ round }, tint );
			else
				dl->image( x, y, w, h, srv, tint );
			return 0;
		}

		int l_render_image_uv( lua_State* L )
		{
			// image_uv(img, x, y, w, h, u0, v0, u1, v1 [, color])   sprite sheet
			auto* dl = paint_list( L );
			auto& im = check_image( L, 1 );
			const auto x = num( L, 2 ), y = num( L, 3 ), w = num( L, 4 ), h = num( L, 5 );
			const auto u0 = num( L, 6 ), v0 = num( L, 7 ), u1 = num( L, 8 ), v1 = num( L, 9 );
			const auto tint = lua_isnoneornil( L, 10 ) ? xdraw::color{ 255, 255, 255, 255 } : check_color( L, 10 );
			if ( w <= 0.0f || h <= 0.0f || tint.a == 0 || !ensure_texture( L, im ) ) return 0;
			if ( auto* srv = image_srv( im ) )
				dl->image_uv( x, y, w, h, srv, u0, v0, u1, v1, tint );
			return 0;
		}

		int l_image_size( lua_State* L )
		{
			const auto& im = check_image( L, 1 );
			lua_pushinteger( L, im.w );
			lua_pushinteger( L, im.h );
			return 2;
		}

		int l_image_frames( lua_State* L )
		{
			lua_pushinteger( L, check_image( L, 1 ).frames );
			return 1;
		}

		int l_image_frame( lua_State* L )
		{
			const auto& im = check_image( L, 1 );
			lua_pushinteger( L, im.animated && im.decoded ? im.gif.current_idx + 1 : 1 );
			return 1;
		}

		int l_image_set_frame( lua_State* L )
		{
			auto& im = check_image( L, 1 );
			const auto i = static_cast< int >( std::clamp<lua_Integer>( luaL_checkinteger( L, 2 ), 1, im.frames ) ) - 1;
			if ( !im.animated ) return 0;
			if ( im.decoded )
			{
				im.gif.current_idx = std::min( i, im.gif.frame_count( ) - 1 );
				im.gif.elapsed = 0.0f;
			}
			else
				im.want_frame = i;
			return 0;
		}

		int l_image_reset( lua_State* L )
		{
			auto& im = check_image( L, 1 );
			if ( im.decoded ) im.gif.reset( );
			else im.want_frame = 0;
			return 0;
		}

		int l_image_set_speed( lua_State* L )
		{
			// 0 = pausa, 1 = normal
			check_image( L, 1 ).speed = std::clamp( static_cast< float >( luaL_checknumber( L, 2 ) ), 0.0f, 8.0f );
			return 0;
		}

		int l_image_tostring( lua_State* L )
		{
			const auto* ud = static_cast< image_ud* >( luaL_checkudata( L, 1, k_image_mt ) );
			if ( ud->p ) lua_pushfstring( L, "image(%s, %dx%d)", ud->p->name.c_str( ), ud->p->w, ud->p->h );
			else lua_pushliteral( L, "image(released)" );
			return 1;
		}

		int l_image_gc( lua_State* L )
		{
			auto* ud = static_cast< image_ud* >( luaL_checkudata( L, 1, k_image_mt ) );
			if ( ud->p )
			{
				std::scoped_lock lock{ g_release_mtx };
				g_release.emplace_back( ud->p );
				ud->p = nullptr;
			}
			return 0;
		}

		// ------------------------------------------------------------------
		// render
		// ------------------------------------------------------------------

		int g_clip_depth{};

		xdraw::draw_list* paint_list( lua_State* L )
		{
			if ( !paint_active( ) )
			{
				luaL_error( L, "render functions can only be used inside a 'paint' callback" );
				return nullptr;
			}
			return &xdraw::get( paint_on_top( ) ? xdraw::layer::top : xdraw::layer::bottom );
		}

		xdraw::font* flag_font( std::string_view flags )
		{
			using sz = rendering::fonts::size;
			auto& f = rendering::g_fonts;
			const auto size = flags.find( '+' ) != std::string_view::npos ? sz::big
				: flags.find( '-' ) != std::string_view::npos ? sz::petite : sz::normal;
			if ( flags.find( 'b' ) != std::string_view::npos ) return rendering::g_hud_fonts.bold[ size ];
			if ( flags.find( 'p' ) != std::string_view::npos ) return f.smallest_pixel7[ size ];
			return rendering::g_hud_fonts.medium[ size ];
		}

		int l_render_line( lua_State* L )
		{
			auto* dl = paint_list( L );
			dl->line( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), check_color( L, 5 ), opt_num( L, 6, 1.0f ) );
			return 0;
		}

		int l_render_rect( lua_State* L )
		{
			auto* dl = paint_list( L );
			const auto c = check_color( L, 5 );
			const auto round = opt_num( L, 6, 0.0f );
			const auto thick = opt_num( L, 7, 1.0f );
			if ( round > 0.0f )
				dl->rect( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), c, xdraw::corner_radius{ round }, thick );
			else
				dl->rect( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), c, thick );
			return 0;
		}

		int l_render_rect_filled( lua_State* L )
		{
			auto* dl = paint_list( L );
			const auto c = check_color( L, 5 );
			const auto round = opt_num( L, 6, 0.0f );
			if ( round > 0.0f )
				dl->rect_filled( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), c, xdraw::corner_radius{ round } );
			else
				dl->rect_filled( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), c );
			return 0;
		}

		int l_render_gradient( lua_State* L )
		{
			auto* dl = paint_list( L );
			// gradient(x, y, w, h, tl, tr [, br, bl]) — so 2 cores = horizontal
			const auto tl = check_color( L, 5 );
			const auto tr = check_color( L, 6 );
			const auto br = lua_isnoneornil( L, 7 ) ? tr : check_color( L, 7 );
			const auto bl = lua_isnoneornil( L, 8 ) ? tl : check_color( L, 8 );
			const auto round = opt_num( L, 9, 0.0f );
			if ( round > 0.0f )
				dl->rect_filled_gradient( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), tl, tr, br, bl, xdraw::corner_radius{ round } );
			else
				dl->rect_filled_gradient( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), tl, tr, br, bl );
			return 0;
		}

		int l_render_circle( lua_State* L )
		{
			auto* dl = paint_list( L );
			dl->circle( num( L, 1 ), num( L, 2 ), num( L, 3 ), check_color( L, 4 ), opt_num( L, 5, 1.0f ) );
			return 0;
		}

		int l_render_circle_filled( lua_State* L )
		{
			auto* dl = paint_list( L );
			dl->circle_filled( num( L, 1 ), num( L, 2 ), num( L, 3 ), check_color( L, 4 ) );
			return 0;
		}

		int l_render_triangle( lua_State* L )
		{
			auto* dl = paint_list( L );
			dl->triangle_filled( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), num( L, 5 ), num( L, 6 ), check_color( L, 7 ) );
			return 0;
		}

		int l_render_polyline( lua_State* L )
		{
			// polyline({x1,y1,x2,y2,...}, color [, thickness [, closed]])
			auto* dl = paint_list( L );
			luaL_checktype( L, 1, LUA_TTABLE );
			const auto n = std::min<lua_Integer>( luaL_len( L, 1 ), 2048 );
			std::vector<float> pts{};
			pts.reserve( static_cast< std::size_t >( n ) );
			for ( lua_Integer i = 1; i <= n; ++i )
			{
				lua_rawgeti( L, 1, i );
				pts.push_back( static_cast< float >( lua_tonumber( L, -1 ) ) );
				lua_pop( L, 1 );
			}
			if ( pts.size( ) >= 4 )
				dl->polyline( { pts.data( ), pts.size( ) & ~std::size_t{ 1 } }, check_color( L, 2 ), lua_toboolean( L, 4 ), opt_num( L, 3, 1.0f ) );
			return 0;
		}

		int l_render_text( lua_State* L )
		{
			// text(x, y, text, color [, flags])
			// flags: c = centro-x, C = centro x/y, r = alinha a direita, o = contorno,
			//        s = sombra, b = negrito, + grande, - pequeno, p = pixel
			auto* dl = paint_list( L );
			auto x = num( L, 1 ), y = num( L, 2 );
			std::size_t len{};
			const char* str = luaL_tolstring( L, 3, &len );
			const std::string text{ str, len };
			lua_pop( L, 1 );
			const auto col = check_color( L, 4 );
			const std::string_view flags = luaL_optstring( L, 5, "" );
			auto* f = flag_font( flags );
			const auto [ tw, th ] = xdraw::measure_text( text, f );
			if ( flags.find( 'C' ) != std::string_view::npos ) { x -= tw * 0.5f; y -= th * 0.5f; }
			else if ( flags.find( 'c' ) != std::string_view::npos ) x -= tw * 0.5f;
			else if ( flags.find( 'r' ) != std::string_view::npos ) x -= tw;
			x = std::floor( x );
			y = std::floor( y );
			if ( flags.find( 'o' ) != std::string_view::npos )
				dl->text( x, y, text, col, xdraw::text_style::outlined, f );
			else if ( flags.find( 's' ) != std::string_view::npos )
				dl->text( x, y, text, col, xdraw::text_style::shadowed, f );
			else
				dl->text( x, y, text, col, f );
			return 0;
		}

		int l_render_measure( lua_State* L )
		{
			std::size_t len{};
			const char* str = luaL_tolstring( L, 1, &len );
			const std::string text{ str, len };
			lua_pop( L, 1 );
			const auto [ w, h ] = xdraw::measure_text( text, flag_font( luaL_optstring( L, 2, "" ) ) );
			lua_pushnumber( L, w );
			lua_pushnumber( L, h );
			return 2;
		}

		int l_render_blur( lua_State* L )
		{
			auto* dl = paint_list( L );
			const auto round = opt_num( L, 5, 0.0f );
			if ( round > 0.0f )
				dl->rect_filled_blurred( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ), xdraw::corner_radius{ round } );
			else
				dl->rect_filled_blurred( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ) );
			return 0;
		}

		int l_render_push_clip( lua_State* L )
		{
			auto* dl = paint_list( L );
			if ( g_clip_depth >= 32 ) return luaL_error( L, "clip stack overflow" );
			dl->push_clip( num( L, 1 ), num( L, 2 ), num( L, 3 ), num( L, 4 ) );
			++g_clip_depth;
			return 0;
		}

		int l_render_pop_clip( lua_State* L )
		{
			auto* dl = paint_list( L );
			if ( g_clip_depth <= 0 ) return 0;
			dl->pop_clip( );
			--g_clip_depth;
			return 0;
		}

		int l_render_screen_size( lua_State* L )
		{
			const auto [ w, h ] = xdraw::viewport_size( );
			lua_pushinteger( L, w );
			lua_pushinteger( L, h );
			return 2;
		}

	} // namespace

	void open_render_api( lua_State* L )
	{
		static const luaL_Reg render_f[]{
			{ "line", l_render_line }, { "rect", l_render_rect }, { "rect_filled", l_render_rect_filled },
			{ "gradient", l_render_gradient }, { "circle", l_render_circle }, { "circle_filled", l_render_circle_filled },
			{ "triangle", l_render_triangle }, { "polyline", l_render_polyline }, { "text", l_render_text },
			{ "measure_text", l_render_measure }, { "blur", l_render_blur }, { "push_clip", l_render_push_clip },
			{ "pop_clip", l_render_pop_clip }, { "screen_size", l_render_screen_size },
			{ "load_image", l_render_load_image }, { "image", l_render_image }, { "image_uv", l_render_image_uv },
			{ nullptr, nullptr } };
		set_funcs( L, "render", render_f );

		luaL_newmetatable( L, k_image_mt );
		static const luaL_Reg image_m[]{
			{ "size", l_image_size }, { "frames", l_image_frames }, { "frame", l_image_frame },
			{ "set_frame", l_image_set_frame }, { "reset", l_image_reset }, { "set_speed", l_image_set_speed },
			{ nullptr, nullptr } };
		luaL_newlib( L, image_m );
		lua_setfield( L, -2, "__index" );
		lua_pushcfunction( L, l_image_tostring );
		lua_setfield( L, -2, "__tostring" );
		lua_pushcfunction( L, l_image_gc );
		lua_setfield( L, -2, "__gc" );
		lua_pop( L, 1 );
	}

	void render_begin_frame( )
	{
		++g_frame;
		// texturas soltas pelo __gc ate o frame anterior: o xdraw ja desenhou esse frame
		std::vector<std::unique_ptr<lua_image>> dead{};
		{
			std::scoped_lock lock{ g_release_mtx };
			dead.swap( g_release );
		}
	}

	void render_begin_script( lua_State* )
	{
		g_clip_depth = 0;
	}

	void render_end_script( )
	{
		while ( g_clip_depth > 0 )
		{
			xdraw::get( paint_on_top( ) ? xdraw::layer::top : xdraw::layer::bottom ).pop_clip( );
			--g_clip_depth;
		}
	}

	void render_draw_overlay( )
	{
	}

} // namespace lua::detail
