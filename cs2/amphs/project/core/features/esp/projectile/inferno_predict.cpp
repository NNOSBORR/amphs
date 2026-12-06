#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <protection/game_addresses.hpp>
#include <core/systems/systems.hpp>
#include "../inferno_predict.hpp"

namespace features::esp::inferno_predict {

	namespace {

		// distancia entre chamas (inferno_flame_spacing do CS:GO; o CS2 nao expoe)
		constexpr float k_spacing{ 42.0f };
		// mesmo alargamento do contorno do fogo de verdade (projectile.overlay.cpp)
		constexpr float k_patch_radius{ 38.0f + 28.0f };
		// degrau maximo entre chama e filha (o fogo nao sobe parede)
		constexpr float k_max_step{ 28.0f };

		template<class T>
		[[nodiscard]] T cvar( c_convar* cv, T fallback )
		{
			if ( !cv )
				return fallback;
			const auto v = cv->get<T>( );
			if constexpr ( std::is_floating_point_v<T> )
				return std::isfinite( v ) && v > 0 ? v : fallback;
			else
				return v > 0 ? v : fallback;
		}

		struct flame
		{
			math::vector3 pos{}, normal{ 0, 0, 1 }, dir{};
			int parent{ -1 }, depth{};
		};

		// chao embaixo de p (de cima pra baixo); nullopt = vazio ou parede
		[[nodiscard]] std::optional<std::pair<math::vector3, math::vector3>> ground( const math::vector3& p, float up, float down, std::uintptr_t ignore )
		{
			const auto tr = systems::g_tracing.trace( p + math::vector3{ 0, 0, up }, p - math::vector3{ 0, 0, down }, ignore );
			if ( tr.all_solid || tr.fraction >= 1.0f || tr.normal.z < 0.7f )
				return std::nullopt;
			if ( !std::isfinite( tr.end_pos.x ) || !std::isfinite( tr.end_pos.z ) )
				return std::nullopt;
			return std::pair{ tr.end_pos, tr.normal };
		}

		[[nodiscard]] math::vector3 rotate_z( const math::vector3& v, float degrees )
		{
			const auto r = degrees * std::numbers::pi_v<float> / 180.0f;
			const auto c = std::cos( r ), s = std::sin( r );
			return { v.x * c - v.y * s, v.x * s + v.y * c, 0.0f };
		}

	} // namespace

	std::vector<fire_contour::cell> simulate( const impact& in, std::uintptr_t ignore,
		const std::function<bool( const math::vector3& )>& in_smoke )
	{
		std::vector<fire_contour::cell> out{};
		if ( !std::isfinite( in.position.x ) || !std::isfinite( in.position.y ) || !std::isfinite( in.position.z ) )
			return out;

		const auto max_range = in.incendiary ? cvar( CONVAR( "inferno_max_range_ct" ), 110.0f ) : cvar( CONVAR( "inferno_max_range" ), 150.0f );
		const auto max_flames = std::clamp( cvar( CONVAR( "inferno_max_flames" ), 16 ), 1, 64 );
		const auto max_depth = std::clamp( cvar( CONVAR( "inferno_child_spawn_max_depth" ), 4 ), 1, 8 );
		const auto spawn_angle = std::clamp( cvar( CONVAR( "inferno_spawn_angle" ), 45.0f ), 5.0f, 90.0f );
		const auto velocity_factor = std::clamp( cvar( CONVAR( "inferno_velocity_factor" ), 0.003f ), 0.0f, 0.02f );

		// raiz: na superficie da queda, ou ate 128 u abaixo de quem estourou no ar
		const auto root = in.on_surface ? ground( in.position, 8.0f, 32.0f, ignore ) : ground( in.position, 0.0f, 128.0f, ignore );
		if ( !root )
			return out;
		if ( in_smoke && in_smoke( root->first ) )
			return out; // molotov que cai na smoke apaga

		auto forward = math::vector3{ in.velocity.x, in.velocity.y, 0.0f };
		const auto speed = std::sqrt( forward.length_sqr( ) );
		forward = speed > 1.0f ? forward * ( 1.0f / speed ) : math::vector3{ 1, 0, 0 };
		// vies: quanto a velocidade empurra o leque pra frente (0 parado .. 1)
		const auto bias = std::clamp( speed * velocity_factor, 0.0f, 1.0f );

		std::vector<flame> flames{};
		flames.push_back( { root->first, root->second, forward, -1, 0 } );

		// raiz espalha em volta (6 direcoes, as de frente mais longe); filhas
		// seguem em leque estreito +-spawn_angle/2 da direcao da mae
		std::size_t head{ 0 };
		while ( head < flames.size( ) && static_cast< int >( flames.size( ) ) < max_flames )
		{
			const auto parent = flames[ head ];
			const auto parent_index = static_cast< int >( head++ );
			if ( parent.depth >= max_depth )
				continue;

			std::vector<std::pair<math::vector3, float>> tries{};
			if ( parent.parent < 0 )
			{
				for ( auto k = 0; k < 6; ++k )
				{
					const auto d = rotate_z( forward, k * 60.0f );
					tries.push_back( { d, k_spacing * ( 1.0f + 0.6f * bias * d.dot( forward ) ) } );
				}
			}
			else
			{
				tries.push_back( { rotate_z( parent.dir, -spawn_angle * 0.5f ), k_spacing } );
				tries.push_back( { rotate_z( parent.dir, spawn_angle * 0.5f ), k_spacing } );
			}

			for ( const auto& [dir, step] : tries )
			{
				if ( static_cast< int >( flames.size( ) ) >= max_flames )
					break;
				const auto guess = parent.pos + dir * step;
				const auto offset = guess - root->first;
				if ( offset.x * offset.x + offset.y * offset.y > max_range * max_range )
					continue;
				const auto hit = ground( guess, k_max_step + 4.0f, k_max_step + 36.0f, ignore );
				if ( !hit || std::fabs( hit->first.z - parent.pos.z ) > k_max_step )
					continue;
				// sem parede entre a mae e a filha
				const auto los = systems::g_tracing.trace( parent.pos + math::vector3{ 0, 0, 10 }, hit->first + math::vector3{ 0, 0, 10 }, ignore );
				if ( los.fraction < 0.97f )
					continue;
				if ( in_smoke && in_smoke( hit->first ) )
					continue;
				auto crowded{ false };
				for ( const auto& f : flames )
				{
					const auto d = f.pos - hit->first;
					if ( d.x * d.x + d.y * d.y < k_spacing * k_spacing * 0.36f && std::fabs( d.z ) < 24.0f )
					{
						crowded = true;
						break;
					}
				}
				if ( crowded )
					continue;
				flames.push_back( { hit->first, hit->second, dir, parent_index, parent.depth + 1 } );
			}
		}

		out.reserve( flames.size( ) );
		for ( const auto& f : flames )
		{
			const auto& p = f.parent >= 0 ? flames[ static_cast< std::size_t >( f.parent ) ].pos : f.pos;
			out.push_back( {
				{ f.pos.x, f.pos.y, f.pos.z + 1.5f },
				{ p.x, p.y, p.z + 1.5f },
				{ f.normal.x, f.normal.y, f.normal.z },
				k_patch_radius } );
		}
		return out;
	}

} // namespace features::esp::inferno_predict
