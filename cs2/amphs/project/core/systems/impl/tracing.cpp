#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <protection/game_addresses.hpp>
#include "../systems.hpp"
#include "../movement_trace_layout.hpp"

namespace systems {

	bool tracing::is_visible( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, std::uintptr_t skip_entity, std::uintptr_t mask ) const
	{
		auto current_start = start;
		auto entity_to_skip = skip_entity;

		constexpr auto max_penetrations{ 3 };

		for ( auto i = 0; i < max_penetrations; ++i )
		{
			const auto result = this->trace( current_start, end, entity_to_skip, mask );

			if ( result.hit_entity == target_entity || result.fraction > 0.97f )
			{
				return true;
			}

			if ( !result.hit_entity )
			{
				break;
			}

			const auto hit_health = memory::read<int>( result.hit_entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
			if ( hit_health > 0 && hit_health <= 100 )
			{
				entity_to_skip = result.hit_entity;
				current_start = result.end_pos + ( end - current_start ).normalized( );
				continue;
			}

			break;
		}

		return false;
	}

	tracing::result tracing::trace( const math::vector3& start, const math::vector3& end, std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer ) const
	{
		auto filter = this->make_filter( skip_entity, mask, layer );
		return this->trace( start, end, filter );
	}


	namespace {

		// ⚠️ PATTERN( ) devolve 0 quando a assinatura nao existe mais no jogo, e
		// memory::call pula direto pro endereco 0 — crash imediato, sem log e sem
		// pista. Assinatura desatualizada tem que DEGRADAR a feature, nunca
		// derrubar o CS2.
		//
		// Rodar tools/patcheck/check.bat depois de todo update: ele lista quais
		// assinaturas quebraram. Em 2026-09-09 ja havia duas quebradas aqui
		// (trace_ray_entity e trace_bullet_free) — inofensivas so porque os
		// wrappers delas nao tinham chamador.
		//
		// static bool sem inicializacao dinamica: zera na carga do modulo, entao
		// nao gera guard variable (o build nao tem statics thread-safe).
		[[nodiscard]] bool trace_fn_missing( std::uintptr_t address, const char* name, bool& warned )
		{
			if ( address )
			{
				return false;
			}

			if ( !warned )
			{
				warned = true;
				logging::console::print( xs( "[trace] assinatura ausente: {} — feature degradada\n" ), name );
			}

			return true;
		}

	} // namespace

	tracing::result tracing::trace( const math::vector3& start, const math::vector3& end, const filter& filter ) const
	{
		ray ray{};
		result result{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_ray );
		if ( trace_fn_missing( fn, "trace_ray", warned ) )
		{
			return result;
		}

		memory::call<bool>( fn, addresses::globals::game_trace_manager, &ray, &start, &end, &filter, &result  );

		return result;
	}

	tracing::result tracing::trace_hull( const math::vector3& start, const math::vector3& end, const math::vector3& mins, const math::vector3& maxs, std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer ) const
	{
		const auto filter = this->make_filter( skip_entity, mask, layer );
		return this->trace_hull( start, end, mins, maxs, filter );
	}

	tracing::result tracing::trace_hull( const math::vector3& start, const math::vector3& end, const math::vector3& mins, const math::vector3& maxs, const filter& filter ) const
	{
		ray ray{};
		ray.mins = mins;
		ray.maxs = maxs;
		ray.type = 2;

		result result{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_ray );
		if ( trace_fn_missing( fn, "trace_ray", warned ) )
		{
			return result;
		}

		memory::call<bool>( fn, addresses::globals::game_trace_manager, &ray, &start, &end, &filter, &result  );

		return result;
	}

	tracing::result tracing::trace_sphere( const math::vector3& start, const math::vector3& end, float radius, const filter& filter ) const
	{
		ray ray{};
		ray.mins = {};
		*reinterpret_cast< float* >( reinterpret_cast< std::uintptr_t >( &ray ) + 12 ) = radius;
		ray.type = 1;

		result result{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_ray );
		if ( trace_fn_missing( fn, "trace_ray", warned ) )
		{
			return result;
		}

		memory::call<bool>( fn, addresses::globals::game_trace_manager, &ray, &start, &end, &filter, &result  );

		return result;
	}

	tracing::result tracing::trace_to_entity( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer ) const
	{
		const auto filter = this->make_filter( skip_entity, mask, layer );
		return this->trace_to_entity( start, end, target_entity, filter );
	}

	tracing::result tracing::trace_to_entity( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, const filter& filter ) const
	{
		ray ray{};
		result result{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_ray_entity );
		if ( trace_fn_missing( fn, "trace_ray_entity", warned ) )
		{
			return result;
		}

		memory::call<bool>( fn, addresses::globals::game_trace_manager, &ray, &start, &end, target_entity, &filter, &result  );

		return result;
	}

	tracing::filter tracing::make_filter( std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer, int type ) const
	{
		filter filter{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_filter_init );
		if ( trace_fn_missing( fn, "trace_filter_init", warned ) )
		{
			return filter;
		}

		memory::call<void>( fn, &filter, skip_entity, mask, layer, type  );

		return filter;
	}

	tracing::filter tracing::make_filter( std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer ) const
	{
		filter filter{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_filter_init );
		if ( trace_fn_missing( fn, "trace_filter_init", warned ) )
		{
			return filter;
		}

		memory::call<void>( fn, &filter, skip_entity, mask, layer, 7  );

		return filter;
	}

	tracing::player_movement_filter tracing::make_player_movement_filter( std::uintptr_t entity, std::uintptr_t mask, std::uint8_t collision_group ) const
	{
		player_movement_filter filter{};

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_filter_set_collision );
		if ( trace_fn_missing( fn, "trace_filter_set_collision", warned ) )
		{
			return filter;
		}

		memory::call<void>( fn, &filter, entity, mask, static_cast< int >( collision_group )  );

		return filter;
	}

	tracing::result tracing::trace_player_bbox( const math::vector3& start, const math::vector3& end, const bbox_collision& bbox, const player_movement_filter& filter, std::uintptr_t movement_services ) const
	{
		result result{};
		// An unavailable native trace must not look like an empty sweep or a
		// successful contact to callers that inspect only part of the result.
		result.all_solid = true;

		static bool warned{};
		const auto fn = PATTERN( patterns::trace_hull );
		if ( trace_fn_missing( fn, "trace_hull", warned ) )
		{
			return result;
		}

		const auto site = PATTERN( patterns::trace_hull_context );
		const auto code = site ? memory::safe_read<std::array<std::uint8_t,56>>(site) : std::nullopt;
		const auto offset = code ? detail::movement_trace_offset(*code,site,fn) : std::nullopt;
		static bool context_warned{};
		if ( !movement_services || !offset )
		{
			trace_fn_missing(0,"trace_hull_context",context_warned);
			return result;
		}
		result = {};
		memory::call<void>( fn, movement_services + *offset, &result, &start, &end, &bbox, &filter );

		return result;
	}

	void tracing::setup_trace( trace_data* trace_data, const math::vector3& start, const math::vector3& delta, const filter& filter, int penetration_count, bool trace_world ) const
	{
		static bool warned{};
		const auto fn = PATTERN( patterns::trace_bullet_data_init );
		if ( trace_fn_missing( fn, "trace_bullet_data_init", warned ) )
		{
			return;
		}

		memory::call<void>( fn, trace_data, start, delta, filter, penetration_count, trace_world  );
	}

	void tracing::init_result( result* trace_result ) const
	{
		static bool warned{};
		const auto fn = PATTERN( patterns::trace_bullet_free );
		if ( trace_fn_missing( fn, "trace_bullet_free", warned ) )
		{
			return;
		}

		memory::call<void>( fn, trace_result  );
	}

	void tracing::finalize_trace( trace_data* trace_data, result* hit, float unknown_float, void* unknown ) const
	{
		static bool warned{};
		const auto fn = PATTERN( patterns::trace_bullet_update );
		if ( trace_fn_missing( fn, "trace_bullet_update", warned ) )
		{
			return;
		}

		memory::call<void>( fn, trace_data, hit, unknown_float, unknown  );
	}

} // namespace systems
