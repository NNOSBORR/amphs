#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <external/xdraw/xdraw.hpp>

// Estilo proprio do esqueleto do amphs. Compartilhado pelo ESP de jogador e pelo
// preview do menu, pra o preview mostrar exatamente o que aparece em jogo.
//
// Linha reta e fina (nada de spline), com a opacidade caindo do tronco pras
// pontas — maos e pes quase somem — e um arco aberto em cima da cabeca no lugar
// de fechar o pescoco num ponto. Escolhido pelo usuario em 2026-10-04 (opcoes
// D + G da prancha); a versao grossa com losango foi rejeitada.
namespace features::esp::skeleton_style {

	enum joint_id : int
	{
		head, neck, chest, pelvis,
		l_shoulder, l_elbow, l_hand,
		r_shoulder, r_elbow, r_hand,
		l_hip, l_knee, l_foot,
		r_hip, r_knee, r_foot,
		joint_count
	};

	struct joint
	{
		float x{}, y{};
		bool valid{};
		bool visible{};
	};

	using joints = std::array<joint, joint_count>;

	namespace detail {

		// Distancia de cada articulacao ate o tronco, em ossos. Dita o fade.
		constexpr std::array<int, joint_count> k_depth
		{
			0, 0, 0, 0,
			1, 2, 3,
			1, 2, 3,
			1, 2, 3,
			1, 2, 3,
		};

		// Opacidade perdida por osso de distancia: ponta fica com ~22%.
		constexpr float k_fade_per_depth{ 0.26f };

		// Cadeias desenhadas como uma polyline so: junta com miter, sem fresta.
		constexpr std::array<std::array<int, 4>, 5> k_chains
		{ {
			{ pelvis, chest, neck, -1 },
			{ neck, l_shoulder, l_elbow, l_hand },
			{ neck, r_shoulder, r_elbow, r_hand },
			{ pelvis, l_hip, l_knee, l_foot },
			{ pelvis, r_hip, r_knee, r_foot },
		} };

		// Segmento maior que isso na tela e teleporte de posicao, nao osso.
		constexpr float k_max_segment_sqr{ 250000.0f };

		// Abertura do arco da cabeca, pra cada lado do eixo pescoco -> cabeca.
		constexpr float k_arc_half_angle{ 1.22f }; // ~70 graus
		constexpr int k_arc_points{ 17 };

	} // namespace detail

	// Desenha o esqueleto. `alpha` multiplica as cores (fade do preview).
	inline void draw( xdraw::draw_list& dl, const joints& j, float thickness, xdraw::color visible_color, xdraw::color occluded_color, float alpha = 1.0f )
	{
		using namespace detail;

		const auto width = std::clamp( thickness, 0.5f, 6.0f );

		const auto color_at = [ & ]( int id )
		{
			const auto base = j[ id ].visible ? visible_color : occluded_color;
			const auto fade = 1.0f - k_fade_per_depth * static_cast< float >( k_depth[ id ] );
			return base.alpha( static_cast< std::uint8_t >( std::clamp( base.a * alpha * fade, 0.0f, 255.0f ) ) );
		};

		const auto linked = [ & ]( int a, int b )
		{
			if ( !j[ a ].valid || !j[ b ].valid )
			{
				return false;
			}
			const auto dx = j[ b ].x - j[ a ].x;
			const auto dy = j[ b ].y - j[ a ].y;
			return dx * dx + dy * dy <= k_max_segment_sqr;
		};

		// Cada cadeia vira polylines contiguas; articulacao faltando ou salto
		// de teleporte quebra a corrida em vez de ligar com o canto da tela.
		std::array<float, 8> points{};
		std::array<xdraw::color, 4> colors{};

		for ( const auto& chain : k_chains )
		{
			std::size_t count{};

			const auto flush = [ & ]( )
			{
				if ( count >= 2 )
				{
					dl.polyline_gradient( std::span<const float>{ points.data( ), count * 2 },
						std::span<const xdraw::color>{ colors.data( ), count }, false, width );
				}
				count = 0;
			};

			for ( std::size_t i = 0; i < chain.size( ) && chain[ i ] >= 0; ++i )
			{
				const auto id = chain[ i ];
				if ( !j[ id ].valid )
				{
					flush( );
					continue;
				}

				if ( count > 0 && !linked( chain[ i - 1 ], id ) )
				{
					flush( );
				}

				points[ count * 2 ] = j[ id ].x;
				points[ count * 2 + 1 ] = j[ id ].y;
				colors[ count ] = color_at( id );
				++count;
			}

			flush( );
		}

		// Cabeca: pescoco sobe ate perto do centro e um arco aberto fecha por
		// cima. Raio pela distancia pescoco -> cabeca, entao escala sozinho com
		// a distancia do jogador e inclina junto com o corpo.
		if ( linked( neck, head ) )
		{
			const auto dx = j[ head ].x - j[ neck ].x;
			const auto dy = j[ head ].y - j[ neck ].y;
			const auto len = std::sqrt( dx * dx + dy * dy );

			if ( len > 0.5f )
			{
				const auto ux = dx / len;
				const auto uy = dy / len;
				const auto r = std::clamp( len * 0.62f, 2.0f, 40.0f );
				const auto col = color_at( head );

				dl.line( j[ neck ].x, j[ neck ].y, j[ head ].x - ux * r * 0.2f, j[ head ].y - uy * r * 0.2f, col, width );

				std::array<float, k_arc_points * 2> arc{};
				const auto axis = std::atan2( uy, ux );

				for ( int i = 0; i < k_arc_points; ++i )
				{
					const auto t = static_cast< float >( i ) / static_cast< float >( k_arc_points - 1 );
					const auto a = axis - k_arc_half_angle + 2.0f * k_arc_half_angle * t;
					arc[ i * 2 ] = j[ head ].x + std::cos( a ) * r;
					arc[ i * 2 + 1 ] = j[ head ].y + std::sin( a ) * r;
				}

				dl.polyline( arc, col, false, width );
			}
		}
	}

} // namespace features::esp::skeleton_style
