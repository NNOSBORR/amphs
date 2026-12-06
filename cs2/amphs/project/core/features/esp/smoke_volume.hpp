#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include <core/features/esp/fire_contour.hpp>
#include <utilities/math/math.hpp>

// Grade de voxels da smoke volumetrica (RE do neverwin.dll 10-28, conferido no
// client.dll 1.41.9.2). Volume = smoke + off_volume; dados = [volume + off_data];
// frame = int em volume + off_frame (<= 0x400); celula = dados + off_cells +
// (frame << 19) + 16 * morton(x, y, z), densidade float em +0. Grade 32^3 de
// 20 u centrada em volume + 0xE8. Os 3 offsets saem dos operandos das assinaturas
// smoke_volume_* (patterns.cpp).
namespace features::esp::smoke_volume {

	constexpr int k_grid{ 32 };
	constexpr float k_cell{ 20.0f };
	// "celula ocupada" do neverwin (densidade crua, nao normalizada)
	constexpr float k_dense{ 5.0f };

	struct layout
	{
		std::uint32_t volume{}, data{}, frame{}, cells{};
		[[nodiscard]] bool valid( ) const { return volume && data && frame && cells; }
	};
	[[nodiscard]] const layout& get_layout( );

	// Coluna (x, y): maior densidade nas camadas baixas + camada mais baixa densa.
	struct footprint
	{
		math::vector3 center{};
		std::array<float, k_grid * k_grid> density{};
		std::array<std::int8_t, k_grid * k_grid> low_z{};
		bool valid{};

		[[nodiscard]] float at( int x, int y ) const
		{
			return x < 0 || y < 0 || x >= k_grid || y >= k_grid ? 0.0f : density[ y * k_grid + x ];
		}
		// centro da celula (x, y, z) no mundo
		[[nodiscard]] math::vector3 world( float x, float y, float z ) const
		{
			return { center.x + ( x - 16.0f ) * k_cell + k_cell * 0.5f, center.y + ( y - 16.0f ) * k_cell + k_cell * 0.5f, center.z + ( z - 16.0f ) * k_cell };
		}
	};
	[[nodiscard]] bool read( std::uintptr_t smoke, footprint& out );

	// ponto dentro de smoke ja aberta (fogo previsto apaga, smoke na mao estoura)
	[[nodiscard]] bool contains( std::uintptr_t smoke, const math::vector3& p );

	// Contorno por marching squares no campo das colunas. outline = segmentos
	// (juntar com fire_contour::paths); fill = poligonos convexos por quadrado.
	// z ainda e 0: quem desenha poe o chao.
	struct contour
	{
		std::vector<fire_contour::segment> outline{};
		std::vector<std::vector<fire_contour::point>> fill{};
	};
	[[nodiscard]] contour march( const footprint& fp, float iso = k_dense );

} // namespace features::esp::smoke_volume
