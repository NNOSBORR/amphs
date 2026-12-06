#pragma once
// Stub minimo do xdraw para player_flags_test.cpp. So o que player_flags.hpp usa;
// o draw_list GRAVA as chamadas para o teste inspecionar.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xdraw {

	enum class text_style
	{
		none,
		outlined,
		shadow,
	};

	struct color
	{
		std::uint8_t r{}, g{}, b{}, a{};

		constexpr color( ) = default;
		constexpr color( std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255 ) : r{ r }, g{ g }, b{ b }, a{ a } {}

		constexpr color alpha( std::uint8_t a_ ) const { return color{ r, g, b, a_ }; }
		constexpr bool operator==( const color& ) const = default;
	};

	struct corner_radius
	{
		float tl{}, tr{}, br{}, bl{};
		constexpr corner_radius( ) = default;
		constexpr corner_radius( float all ) : tl{ all }, tr{ all }, br{ all }, bl{ all } {}
	};

	// Metricas fixas: 6 px por caractere, linha de 10 px.
	inline constexpr float k_stub_char_w{ 6.0f };
	inline constexpr float k_stub_line_h{ 10.0f };

	inline std::pair<float, float> measure_text( std::string_view str )
	{
		return { k_stub_char_w * static_cast<float>( str.size( ) ), k_stub_line_h };
	}

	struct draw_call
	{
		enum class type { rect_filled, circle, text } kind{};
		float x{}, y{}, w{}, h{};	// circle: x,y = centro, w = raio, h = espessura
		color col{};
		std::string text{};
		int segments{};
		text_style style{};
	};

	struct draw_list
	{
		std::vector<draw_call> calls{};

		void rect_filled( float x, float y, float w, float h, color col, corner_radius, bool = true )
		{
			calls.push_back( { draw_call::type::rect_filled, x, y, w, h, col } );
		}

		void circle( float cx, float cy, float radius, color col, float thickness = 1.0f, int segments = 0, bool = true )
		{
			draw_call c{ draw_call::type::circle, cx, cy, radius, thickness, col };
			c.segments = segments;
			calls.push_back( c );
		}

		void text( float x, float y, std::string_view str, color col, text_style style )
		{
			draw_call c{ draw_call::type::text, x, y, 0.0f, 0.0f, col };
			c.text = std::string( str );
			c.style = style;
			calls.push_back( c );
		}

		std::size_t count( draw_call::type t ) const
		{
			std::size_t n{};
			for ( const auto& c : calls )
				n += c.kind == t;
			return n;
		}
	};

} // namespace xdraw
