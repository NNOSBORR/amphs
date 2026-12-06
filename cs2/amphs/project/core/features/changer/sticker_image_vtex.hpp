#pragma once

// Adesivo com imagem do usuario (2026-11-11) — parte offline: arquivo de imagem
// -> RGBA 1024x1024 -> vtex_c no formato da textura de um adesivo do jogo.
//
// Como o jogo desenha adesivo (assets do pak01, 2026-11-11):
// - o composite `weapons/stickers/dev/_shared_sticker_generic.vcompmat` NAO assa
//   o adesivo numa textura: copia as chaves `*Sticker0` do .vmat do kit
//   (csgo_weapon_sticker.vfx) pro material da arma como `*StickerN`. A arte e a
//   textura `g_tSticker0` do kit, lida pelo handle na hora do render.
// - adesivo de papel comum: `g_tSticker0` e a UNICA textura propria do .vmat
//   (normal/holo/glitter/scratches sao as default de materials/default/...).
// - a textura: BC7 1024x1024 (os mais antigos; a maioria e 512), 9 mips menor
//   primeiro, LZ4 por mip quando ganha, fallback 32x32 no header — o mesmo
//   layout do atlas da C4, entao o parser e o do bomb_code_atlas.hpp.
//
// Aqui: decodifica PNG/JPG/BMP pelo WIC, encaixa a arte no quadrado mantendo a
// proporcao (alpha reto, cor sangrada pra fora da borda pra nao dar halo escuro
// no bilinear/mips), gera os mips ponderados por alpha e regrava o vtex_c com o
// MESMO header do adesivo portador. Header-only, sem engine e sem excecao: roda
// num worker da DLL e no harness offline. A thread que chama decode_fit precisa
// de COM inicializado.

#include <cctype>
#include <cmath>

#include <core/features/changer/bomb_code_atlas.hpp>

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace features::changer::sticker_images::vtex {
	constexpr int k_size{ 1024 };
	// A arte ocupa ate 944 px (4% de margem por lado): textura de adesivo do jogo
	// tambem nao encosta na borda, e a margem evita vazar no clamp do UV.
	constexpr int k_fit{ 944 };
	constexpr int k_max_source_side{ 8192 };

	// Arquivo de imagem -> RGBA k_size x k_size, alpha reto, arte centralizada.
	// rgba vazio = falhou (why diz o motivo, em ingles pro menu).
	[[nodiscard]] inline recolor::image decode_fit( std::span<const std::uint8_t> file, std::string& why )
	{
		using Microsoft::WRL::ComPtr;
		recolor::image out{};
		if ( file.empty( ) ) { why = "Empty file."; return out; }

		ComPtr<IWICImagingFactory> factory{};
		if ( FAILED( CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) ) ) || !factory )
		{
			why = "Image decoder unavailable.";
			return out;
		}

		ComPtr<IWICStream> stream{};
		ComPtr<IWICBitmapDecoder> decoder{};
		ComPtr<IWICBitmapFrameDecode> frame{};
		UINT sw{}, sh{};
		if ( FAILED( factory->CreateStream( &stream ) )
			|| FAILED( stream->InitializeFromMemory( const_cast< BYTE* >( file.data( ) ), static_cast< DWORD >( file.size( ) ) ) )
			|| FAILED( factory->CreateDecoderFromStream( stream.Get( ), nullptr, WICDecodeMetadataCacheOnDemand, &decoder ) )
			|| FAILED( decoder->GetFrame( 0, &frame ) ) || FAILED( frame->GetSize( &sw, &sh ) ) || !sw || !sh )
		{
			why = "Not a valid image.";
			return out;
		}
		if ( sw > static_cast< UINT >( k_max_source_side ) || sh > static_cast< UINT >( k_max_source_side ) )
		{
			why = "Image too big (max 8192 px).";
			return out;
		}

		const auto scale = std::min( static_cast< float >( k_fit ) / static_cast< float >( sw ), static_cast< float >( k_fit ) / static_cast< float >( sh ) );
		const auto dw = std::clamp( static_cast< int >( std::lround( static_cast< float >( sw ) * scale ) ), 1, k_fit );
		const auto dh = std::clamp( static_cast< int >( std::lround( static_cast< float >( sh ) * scale ) ), 1, k_fit );

		// escala em alpha pre-multiplicado (sem franja escura na borda), depois volta pra alpha reto
		ComPtr<IWICFormatConverter> converter{};
		ComPtr<IWICBitmapScaler> scaler{};
		std::vector<std::uint8_t> bgra( static_cast< std::size_t >( dw ) * dh * 4 );
		if ( FAILED( factory->CreateFormatConverter( &converter ) )
			|| FAILED( converter->Initialize( frame.Get( ), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) )
			|| FAILED( factory->CreateBitmapScaler( &scaler ) )
			|| FAILED( scaler->Initialize( converter.Get( ), static_cast< UINT >( dw ), static_cast< UINT >( dh ), WICBitmapInterpolationModeFant ) )
			|| FAILED( scaler->CopyPixels( nullptr, static_cast< UINT >( dw ) * 4, static_cast< UINT >( bgra.size( ) ), bgra.data( ) ) ) )
		{
			why = "Could not decode the image.";
			return out;
		}

		out.w = k_size;
		out.h = k_size;
		out.rgba.assign( static_cast< std::size_t >( k_size ) * k_size * 4, 0 );
		const auto ox = ( k_size - dw ) / 2, oy = ( k_size - dh ) / 2;
		for ( auto y = 0; y < dh; ++y )
		{
			const auto* src = bgra.data( ) + static_cast< std::size_t >( y ) * dw * 4;
			auto* dst = out.rgba.data( ) + ( static_cast< std::size_t >( y + oy ) * k_size + ox ) * 4;
			for ( auto x = 0; x < dw; ++x, src += 4, dst += 4 )
			{
				const std::uint32_t a = src[ 3 ];
				if ( !a ) continue;
				dst[ 0 ] = static_cast< std::uint8_t >( std::min<std::uint32_t>( 255, ( src[ 2 ] * 255u + a / 2 ) / a ) );
				dst[ 1 ] = static_cast< std::uint8_t >( std::min<std::uint32_t>( 255, ( src[ 1 ] * 255u + a / 2 ) / a ) );
				dst[ 2 ] = static_cast< std::uint8_t >( std::min<std::uint32_t>( 255, ( src[ 0 ] * 255u + a / 2 ) / a ) );
				dst[ 3 ] = static_cast< std::uint8_t >( a );
			}
		}
		return out;
	}

	// Sangra a cor dos pixels opacos pra dentro da area transparente (alpha fica
	// como esta). Pixel quase transparente (< 16) tambem recebe a cor do vizinho:
	// o despre-multiplicado dele e ruido.
	inline void bleed( recolor::image& img, int passes = 8 )
	{
		const auto w = img.w, h = img.h;
		if ( w <= 0 || h <= 0 || img.rgba.size( ) < static_cast< std::size_t >( w ) * h * 4 ) return;
		std::vector<std::uint8_t> filled( static_cast< std::size_t >( w ) * h );
		for ( std::size_t i = 0; i < filled.size( ); ++i ) filled[ i ] = img.rgba[ i * 4 + 3 ] >= 16;

		std::vector<std::uint32_t> pending{};
		std::vector<std::array<std::uint8_t, 3>> colors{};
		for ( auto pass = 0; pass < passes; ++pass )
		{
			pending.clear( );
			colors.clear( );
			for ( auto y = 0; y < h; ++y )
			{
				for ( auto x = 0; x < w; ++x )
				{
					const auto i = static_cast< std::size_t >( y ) * w + x;
					if ( filled[ i ] ) continue;
					std::uint32_t acc[ 3 ]{}, n{};
					const auto take = [ & ]( int nx, int ny )
					{
						if ( nx < 0 || ny < 0 || nx >= w || ny >= h ) return;
						const auto j = static_cast< std::size_t >( ny ) * w + nx;
						if ( !filled[ j ] ) return;
						acc[ 0 ] += img.rgba[ j * 4 ];
						acc[ 1 ] += img.rgba[ j * 4 + 1 ];
						acc[ 2 ] += img.rgba[ j * 4 + 2 ];
						++n;
					};
					take( x - 1, y ); take( x + 1, y ); take( x, y - 1 ); take( x, y + 1 );
					if ( !n ) continue;
					pending.push_back( static_cast< std::uint32_t >( i ) );
					colors.push_back( { static_cast< std::uint8_t >( acc[ 0 ] / n ), static_cast< std::uint8_t >( acc[ 1 ] / n ), static_cast< std::uint8_t >( acc[ 2 ] / n ) } );
				}
			}
			if ( pending.empty( ) ) break;
			for ( std::size_t k = 0; k < pending.size( ); ++k )
			{
				const auto i = static_cast< std::size_t >( pending[ k ] );
				img.rgba[ i * 4 ] = colors[ k ][ 0 ];
				img.rgba[ i * 4 + 1 ] = colors[ k ][ 1 ];
				img.rgba[ i * 4 + 2 ] = colors[ k ][ 2 ];
				filled[ i ] = 1;
			}
		}
	}

	// Metade do tamanho, cor ponderada por alpha (mip sem halo). Bloco todo
	// transparente fica com a media simples: e a cor sangrada.
	[[nodiscard]] inline recolor::image halve( const recolor::image& src )
	{
		const auto w = std::max( 1, src.w / 2 ), h = std::max( 1, src.h / 2 );
		recolor::image out{ w, h, std::vector<std::uint8_t>( static_cast< std::size_t >( w ) * h * 4 ) };
		for ( auto y = 0; y < h; ++y )
		{
			for ( auto x = 0; x < w; ++x )
			{
				std::uint32_t wc[ 3 ]{}, pc[ 3 ]{}, sa{};
				for ( auto j = 0; j < 2; ++j )
				{
					for ( auto i = 0; i < 2; ++i )
					{
						const auto* p = src.rgba.data( ) + ( static_cast< std::size_t >( std::min( src.h - 1, y * 2 + j ) ) * src.w + std::min( src.w - 1, x * 2 + i ) ) * 4;
						const std::uint32_t a = p[ 3 ];
						sa += a;
						for ( auto c = 0; c < 3; ++c ) { wc[ c ] += p[ c ] * a; pc[ c ] += p[ c ]; }
					}
				}
				auto* d = out.rgba.data( ) + ( static_cast< std::size_t >( y ) * w + x ) * 4;
				for ( auto c = 0; c < 3; ++c )
					d[ c ] = static_cast< std::uint8_t >( sa ? ( wc[ c ] + sa / 2 ) / sa : ( pc[ c ] + 2 ) / 4 );
				d[ 3 ] = static_cast< std::uint8_t >( ( sa + 2 ) / 4 );
			}
		}
		return out;
	}

	// vtex_c novo com o header do adesivo portador e os pixels de img (k_size²).
	// Vazio = falhou (portador com layout inesperado): quem chama pula o portador.
	[[nodiscard]] inline std::vector<std::uint8_t> build( std::span<const std::uint8_t> original, const recolor::image& img )
	{
		using namespace bomb_code::detail;
		vtex_info info{};
		if ( img.w != k_size || img.h != k_size || img.rgba.size( ) != static_cast< std::size_t >( k_size ) * k_size * 4
			|| !parse( original, info ) || info.width != k_size || info.height != k_size )
			return {};

		std::vector<std::vector<std::uint8_t>> mips( static_cast< std::size_t >( info.mips ) );
		std::vector<std::uint8_t> fallback{};
		auto level = img;
		for ( int m = 0; m < info.mips; ++m )
		{
			const auto w = std::max( 4, info.width >> m );
			while ( level.w > w ) level = halve( level );
			if ( level.w != w || level.h != w ) return {};
			mips[ static_cast< std::size_t >( m ) ] = recolor::encode_bc7( level );
			if ( mips[ static_cast< std::size_t >( m ) ].size( ) != mip_bytes( info.width, info.height, m ) ) return {};
			if ( w == 32 ) fallback = mips[ static_cast< std::size_t >( m ) ];
		}

		std::vector<std::uint8_t> out( original.begin( ), original.begin( ) + static_cast< std::ptrdiff_t >( info.header_size ) );
		if ( info.fallback && fallback.size( ) == 1024 ) std::memcpy( out.data( ) + info.fallback, fallback.data( ), 1024 );
		for ( int m = info.mips - 1; m >= 0; --m )
		{
			const auto& raw = mips[ static_cast< std::size_t >( m ) ];
			auto size = static_cast< std::uint32_t >( raw.size( ) );
			auto packed_ok{ false };
			if ( info.compressed )
			{
				std::vector<char> packed( static_cast< std::size_t >( LZ4_compressBound( static_cast< int >( raw.size( ) ) ) ) );
				const auto packed_size = LZ4_compress_default( reinterpret_cast< const char* >( raw.data( ) ), packed.data( ),
					static_cast< int >( raw.size( ) ), static_cast< int >( packed.size( ) ) );
				if ( packed_size > 0 && static_cast< std::size_t >( packed_size ) < raw.size( ) )
				{
					size = static_cast< std::uint32_t >( packed_size );
					out.insert( out.end( ), packed.begin( ), packed.begin( ) + packed_size );
					packed_ok = true;
				}
			}
			if ( !packed_ok ) out.insert( out.end( ), raw.begin( ), raw.end( ) );
			if ( info.sizes_slot ) std::memcpy( out.data( ) + info.sizes_slot + static_cast< std::size_t >( m ) * 4, &size, 4 );
		}
		return out;
	}

	// Nomes ".vtex" que um .vmat_c referencia (bloco RERL, texto puro). So os que
	// comecam com prefix. Portador valido = exatamente 1 textura em "stickers/".
	[[nodiscard]] inline std::vector<std::string> external_textures( std::span<const std::uint8_t> vmat, std::string_view prefix )
	{
		std::vector<std::string> out{};
		constexpr std::string_view suffix{ ".vtex" };
		const auto* data = reinterpret_cast< const char* >( vmat.data( ) );
		const std::string_view all{ data, vmat.size( ) };
		for ( std::size_t pos = all.find( suffix ); pos != std::string_view::npos; pos = all.find( suffix, pos + 1 ) )
		{
			auto begin = pos;
			while ( begin > 0 )
			{
				const auto c = static_cast< unsigned char >( all[ begin - 1 ] );
				if ( !( std::isalnum( c ) || c == '_' || c == '/' || c == '.' || c == '-' ) ) break;
				--begin;
			}
			const auto name = all.substr( begin, pos + suffix.size( ) - begin );
			if ( name.size( ) > suffix.size( ) && name.starts_with( prefix )
				&& std::find( out.begin( ), out.end( ), name ) == out.end( ) )
				out.emplace_back( name );
		}
		return out;
	}

} // namespace features::changer::sticker_images::vtex
