#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/resources/fonts/jakarta.hpp>
#include <core/resources/fonts/pixel7.hpp>
#include <core/resources/ffdigits/ffdigits.hpp>
#include <core/resources/brand/brand.hpp>
#include "../rendering.hpp"
#include "../hud_fonts.hpp"

namespace rendering {

	namespace
	{
		// tamanhos do menu (Plus Jakarta Sans), em px do xdraw
		constexpr auto k_menu_petite{ 12.5f };
		constexpr auto k_menu_normal{ 15.5f };
		constexpr auto k_menu_big{ 18.5f };
		constexpr auto k_menu_nav{ 13.5f };
		constexpr auto k_menu_heading{ 11.0f };
	}

	void fonts::initialize( )
	{
		const auto inter_regular = std::as_bytes( std::span{ resources::fonts::inter::regular } );
		const auto inter_bold_ttf = std::as_bytes( std::span{ resources::fonts::inter::bold } );
		const auto jakarta_medium = std::as_bytes( std::span{ resources::fonts::jakarta::medium } );
		const auto jakarta_bold = std::as_bytes( std::span{ resources::fonts::jakarta::bold } );

		// HUD: Inter, igual sempre foi (ver hud_fonts.hpp)
		this->load_family( this->velocity_counter, inter_regular, { 12.0f, 20.0f, 28.0f } );
		this->load_family( g_hud_fonts.medium, inter_regular, { 12.0f, 15.0f, 18.0f } );
		this->load_family( g_hud_fonts.bold, inter_bold_ttf, { 12.0f, 15.0f, 18.0f } );
		this->load_family( this->smallest_pixel7, std::as_bytes( std::span{ resources::fonts::pixel7::smallest } ), { 9.0f, 10.5f, 14.0f } );
		this->hit_number_fortnite = xdraw::load_font( inter_bold_ttf, 34.0f );

		// MENU: Plus Jakarta Sans 500/700. inter_medium[ normal ] e a fonte padrao do
		// menu (push em menu::draw). O xdraw pede o tamanho como ascender - descender
		// e o Jakarta tem em menor que a Inter nessa conta (0.794 x 0.827): +0.5 px
		// devolve a mesma altura de x e a mesma largura de linha de antes.
		this->load_family( this->inter_medium, jakarta_medium, { k_menu_petite, k_menu_normal, k_menu_big } );
		this->load_family( this->inter_bold, jakarta_bold, { k_menu_petite, k_menu_normal, k_menu_big } );
		// cabecalho dos cards do menu (caixa alta pequena, estilo neverlose)
		this->menu_heading = xdraw::load_font( jakarta_bold, k_menu_heading );
		this->nav_bold = xdraw::load_font( jakarta_bold, k_menu_nav );
		this->nav_regular = xdraw::load_font( jakarta_medium, k_menu_nav );

		// O Jakarta so cobre latim + cirilico basico. O texto padrao do menu cai na
		// fonte primaria do xdraw (Inter 15 + math + CJK + emoji: nick de jogador na
		// player list); os outros tamanhos caem na Inter do HUD mais proxima.
		const auto chain = [ ]( xdraw::font* f, xdraw::font* fallback )
		{
			if ( f && fallback && f != fallback )
			{
				f->fallback = fallback;
			}
		};
		for ( auto i = 0ull; i < static_cast< std::size_t >( size::count ); ++i )
		{
			chain( this->inter_medium.sizes[ i ], g_hud_fonts.medium.sizes[ i ] );
			chain( this->inter_bold.sizes[ i ], g_hud_fonts.bold.sizes[ i ] );
		}
		chain( this->inter_medium[ size::normal ], xdraw::primary_font( ) );
		chain( this->menu_heading, g_hud_fonts.bold[ size::petite ] );
		chain( this->nav_bold, g_hud_fonts.bold[ size::petite ] );
		chain( this->nav_regular, g_hud_fonts.medium[ size::petite ] );

		// marca amphs: wordmark do topo da sidebar + "Hex a" + camadas da pilula
		this->brand_bold = xdraw::load_font( std::as_bytes( std::span{ resources::brand::unbounded_bold } ), 13.0f );
		this->brand_regular = xdraw::load_font( std::as_bytes( std::span{ resources::brand::unbounded_regular } ), 13.0f );
		this->brand_wm_bold = xdraw::load_font( std::as_bytes( std::span{ resources::brand::unbounded_bold } ), 11.5f );
		this->brand_wm_regular = xdraw::load_font( std::as_bytes( std::span{ resources::brand::unbounded_regular } ), 11.5f );
		const auto png = [ ]( const auto& blob ) { return std::as_bytes( std::span{ blob } ); };
		this->brand_mark = xdraw::load_texture( png( resources::brand::mark ) );
		this->brand_pill_tint = xdraw::load_texture( png( resources::brand::pill_tint ) );
		this->brand_pill_base = xdraw::load_texture( png( resources::brand::pill_base ) );

		// Sprites Fortnite: decodifica cada PNG embutido pra uma SRV via WIC. load_texture
		// usa o device interno do xdraw, entao roda depois de xdraw::initialize (initialize
		// dos fonts ja acontece com o renderer pronto).
		for ( auto i = 0; i < 10; ++i )
		{
			auto w{ 0 };
			auto h{ 0 };
			this->fortnite_digits[ i ] = xdraw::load_texture(
				std::span<const std::byte>( reinterpret_cast< const std::byte* >( resources::ffdigits::data[ i ] ), resources::ffdigits::size[ i ] ),
				&w, &h );

			if ( i == 0 )
			{
				this->fortnite_digit_w = w;
				this->fortnite_digit_h = h;
			}
		}
	}

	void fonts::load_family( family_t& family, std::span<const std::byte> data, const std::array<float, static_cast< std::size_t >( size::count )>& sizes )
	{
		for ( auto i = 0ull; i < sizes.size( ); ++i )
		{
			family.sizes[ i ] = xdraw::load_font( data, sizes[ i ] );
		}
	}

} // namespace rendering
