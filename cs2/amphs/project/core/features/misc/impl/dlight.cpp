#include <pch/pch.hpp>

#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>

#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <protection/game_addresses.hpp>

#include "../misc.hpp"

namespace features::misc {

	namespace {

		constexpr std::uintptr_t k_min_ptr = 0x10000000ull;
		constexpr std::uintptr_t k_max_ptr = 0x7FFFFFFFFFFFull;
		constexpr std::uint32_t k_color_exponent = 5u;
		constexpr float k_rgb_channel_scale = 1.0f / 255.0f;
		constexpr float k_entry_lifetime = 5.0f;

		// Slot keys must be 4-byte tokens with all bytes PRINTABLE — if any code path
		// in the engine reads the key as a C-string, a null byte in the last position
		// would collapse every slot's key onto the same string ("VLI"), and only one
		// entry would survive. 'VLI0'..'VLIF' keeps 16 distinct printable tokens.
		constexpr char k_slot_suffix[] = "0123456789ABCDEF";
		static_assert( sizeof( k_slot_suffix ) - 1 >= 16 );

		[[nodiscard]] inline bool valid_ptr( std::uintptr_t p ) noexcept
		{
			return p >= k_min_ptr && p <= k_max_ptr;
		}

		[[nodiscard]] inline std::uint32_t slot_key( std::size_t slot_idx ) noexcept
		{
			return 0x564C4900u | static_cast<std::uint32_t>(
				static_cast<std::uint8_t>( k_slot_suffix[ slot_idx & 0x0Fu ] ) );
		}

		[[nodiscard]] std::uint32_t pack_color( const xdraw::color& c )
		{
			return static_cast<std::uint32_t>( c.r )
				| ( static_cast<std::uint32_t>( c.g ) << 8u )
				| ( static_cast<std::uint32_t>( c.b ) << 16u )
				| ( k_color_exponent << 24u );
		}

	} // namespace

	void dlight::on_present( )
	{
		const std::lock_guard lock( this->m_mutex );

		// Settings are edited on Present. Publish a coherent snapshot for the game
		// thread without touching the engine's light manager from the render thread.
		const auto& cfg = settings::g_misc.m_dlight;

		// Master AND local — desligar apenas o local (mantendo enemies/teammates)
		// exige que os dois checkboxes participem da decisão.
		this->m_config.self.enabled = cfg.enabled.value && cfg.self_enabled.value;
		this->m_config.self.packed_color = pack_color( cfg.color.value );
		this->m_config.self.radius = std::max( cfg.radius.value, 1.0f );
		this->m_config.self.z_offset = cfg.z_offset.value;

		this->m_config.enemies.enabled = cfg.m_enemies.enabled.value;
		this->m_config.enemies.packed_color = pack_color( cfg.m_enemies.color.value );
		this->m_config.enemies.radius = std::max( cfg.m_enemies.radius.value, 1.0f );
		this->m_config.enemies.z_offset = cfg.m_enemies.z_offset.value;

		this->m_config.teammates.enabled = cfg.m_teammates.enabled.value;
		this->m_config.teammates.packed_color = pack_color( cfg.m_teammates.color.value );
		this->m_config.teammates.radius = std::max( cfg.m_teammates.radius.value, 1.0f );
		this->m_config.teammates.z_offset = cfg.m_teammates.z_offset.value;
	}

	void dlight::apply_scene_color( std::uintptr_t object ) const
	{
		if ( !object )
		{
			return;
		}

		// Linear scan over ≤16 atomics — cheaper than a map for this size and safe
		// to call from the render thread. First slot that matches wins; slots that
		// were retired have scene_object==0 and never spuriously match.
		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			const auto& s = this->m_slots[ i ];
			if ( s.scene_object.load( std::memory_order_acquire ) != object )
			{
				continue;
			}

			const auto packed = s.packed_color.load( std::memory_order_relaxed );
			const auto exponent = static_cast<std::int8_t>( packed >> 24u );
			const auto scale = std::ldexp( 1.0f, exponent )
				* s.scale.load( std::memory_order_relaxed )
				* k_rgb_channel_scale;
			// Source 2 normalizes RGBExp32 byte channels, then scales them by radius
			// when deriving linear attenuation. Preserve both parts for only our light.
			const math::vector3 color{
				static_cast<float>( packed & 0xFFu ) * scale,
				static_cast<float>( ( packed >> 8u ) & 0xFFu ) * scale,
				static_cast<float>( ( packed >> 16u ) & 0xFFu ) * scale };

			(void) memory::safe_write<math::vector3>( object + 0xE4, color );
			return;
		}
	}

	int dlight::active_entries( ) const
	{
		int n = 0;
		for ( const auto& s : this->m_slots )
		{
			n += s.entry != 0;
		}
		return n;
	}

	void dlight::reset_slot_state( std::size_t slot_idx )
	{
		auto& s = this->m_slots[ slot_idx ];
		s.pawn = 0;
		s.entry = 0;
		s.scene_object.store( 0, std::memory_order_release );
		s.packed_color.store( 0, std::memory_order_relaxed );
		s.scale.store( 0.0f, std::memory_order_relaxed );
		s.used_this_frame = false;
		s.logged_submission = false;
		s.logged_scene = false;
	}

	void dlight::retire_slot( std::size_t slot_idx )
	{
		auto& s = this->m_slots[ slot_idx ];
		const auto key = slot_key( slot_idx );

		if ( valid_ptr( this->m_manager ) && valid_ptr( s.entry )
			&& memory::safe_read<std::uint32_t>( s.entry + 0x24 ).value_or( 0 ) == key )
		{
			// The allocator owns the manager lock and releases the scene object
			// attached to an existing keyed entry before clearing the slot.
			if ( const auto alloc_light = PATTERN (patterns::dynamic_light_alloc) )
			{
				(void) memory::call<std::uintptr_t>( alloc_light, this->m_manager, key, 0 );
			}
		}

		this->reset_slot_state( slot_idx );
	}

	void dlight::retire_all_slots( )
	{
		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			if ( this->m_slots[ i ].entry )
			{
				this->retire_slot( i );
			}
			else
			{
				this->reset_slot_state( i );
			}
		}
	}

	void dlight::on_level_shutdown( )
	{
		const std::lock_guard lock( this->m_mutex );

		// Retire while the scene system is still alive. Keeping the engine entry
		// across teardown leaves its queued scene object pointing at a dead parent.
		this->retire_all_slots( );
		this->m_manager = 0;
	}

	std::size_t dlight::acquire_remote_slot( std::uintptr_t pawn )
	{
		// Prefer the slot that already holds this pawn — keeps the same key/entry
		// across frames so the engine's per-key attenuation state stays stable.
		for ( std::size_t i = 1; i < k_slot_count; ++i )
		{
			if ( this->m_slots[ i ].pawn == pawn && this->m_slots[ i ].entry )
			{
				return i;
			}
		}

		// Else grab the first free (or unused-and-untouched) slot.
		for ( std::size_t i = 1; i < k_slot_count; ++i )
		{
			auto& s = this->m_slots[ i ];
			if ( s.entry == 0 && !s.used_this_frame )
			{
				return i;
			}
		}

		return 0; // no free slot; caller will skip this pawn this frame
	}

	bool dlight::submit_slot(
		std::size_t slot_idx,
		std::uintptr_t pawn,
		const math::vector3& origin,
		const group_snapshot& cfg,
		std::uintptr_t alloc_light,
		float curtime )
	{
		auto& s = this->m_slots[ slot_idx ];
		const auto key = slot_key( slot_idx );

		const auto entry_key = valid_ptr( s.entry )
			? memory::safe_read<std::uint32_t>( s.entry + 0x24 ).value_or( 0 )
			: 0;

		if ( entry_key != key )
		{
			s.scene_object.store( 0, std::memory_order_release );
			s.packed_color.store( 0, std::memory_order_relaxed );
			s.scale.store( 0.0f, std::memory_order_relaxed );
			s.entry = memory::call<std::uintptr_t>( alloc_light, this->m_manager, key, 0 );
		}

		if ( !valid_ptr( s.entry ) )
		{
			s.entry = 0;
			return false;
		}

		const math::vector3 pos{ origin.x, origin.y, origin.z + cfg.z_offset };
		const auto write_ok = memory::safe_write<math::vector3>( s.entry + 0x04, pos )
			&& memory::safe_write<float>( s.entry + 0x10, cfg.radius )
			&& memory::safe_write<std::uint32_t>( s.entry + 0x14, cfg.packed_color )
			// Update before Source 2 copies the entry into its scene-light descriptor.
			&& memory::safe_write<float>( s.entry + 0x18, curtime + k_entry_lifetime )
			&& memory::safe_write<float>( s.entry + 0x1C, 0.0f );

		if ( !write_ok )
		{
			s.entry = 0;
			s.scene_object.store( 0, std::memory_order_release );
			s.packed_color.store( 0, std::memory_order_relaxed );
			s.scale.store( 0.0f, std::memory_order_relaxed );
			s.logged_submission = false;
			s.logged_scene = false;
			return false;
		}

		s.pawn = pawn;
		s.used_this_frame = true;
		s.packed_color.store( cfg.packed_color, std::memory_order_relaxed );
		s.scale.store( cfg.radius, std::memory_order_relaxed );

		const auto scene_object = memory::safe_read<std::uintptr_t>( s.entry + 0x48 ).value_or( 0 );
		s.scene_object.store( scene_object, std::memory_order_release );

		if ( !s.logged_submission )
		{
			logging::console::print(
				xs( "[dlight] slot={} submitted; entry={:#x} pawn={:#x} origin=({:.1f} {:.1f} {:.1f}) r={:.0f}" ),
				slot_idx, s.entry, pawn, pos.x, pos.y, pos.z, cfg.radius );
			s.logged_submission = true;
		}
		if ( !s.logged_scene && scene_object )
		{
			logging::console::print( xs( "[dlight] slot={} scene object active" ), slot_idx );
			s.logged_scene = true;
		}

		return true;
	}

	void dlight::on_frame_stage_notify( )
	{
		const std::lock_guard lock( this->m_mutex );

		const auto cfg = this->m_config;
		const auto any_enabled = cfg.self.enabled || cfg.enemies.enabled || cfg.teammates.enabled;

		const auto manager_slot = PATTERN (patterns::dynamic_light_manager);
		const auto manager = manager_slot
			? memory::safe_read<std::uintptr_t>( manager_slot ).value_or( 0 )
			: 0;
		const auto alloc_light = PATTERN (patterns::dynamic_light_alloc);
		const auto light_time = PATTERN (patterns::dynamic_light_time);

		if ( !any_enabled || !valid_ptr( manager ) || !alloc_light || !light_time )
		{
			if ( manager == this->m_manager )
			{
				this->retire_all_slots( );
			}
			else
			{
				for ( std::size_t i = 0; i < k_slot_count; ++i )
				{
					this->reset_slot_state( i );
				}
				this->m_manager = 0;
			}
			return;
		}

		if ( manager != this->m_manager )
		{
			// Manager was rebuilt (level change); drop stale entries without touching
			// the old, freed instance. Fresh manager gets slotted on demand below.
			for ( std::size_t i = 0; i < k_slot_count; ++i )
			{
				this->reset_slot_state( i );
			}
			this->m_manager = manager;
		}

		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			this->m_slots[ i ].used_this_frame = false;
		}

		float curtime{};
		memory::call<float*>( light_time, &curtime, 0 );

		const auto local = systems::g_local.get( );

		// --- SELF (slot 0) ---
		if ( cfg.self.enabled && local.pawn && local.is_alive )
		{
			const auto scene = memory::safe_read<std::uintptr_t>(
				local.pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			const auto origin = valid_ptr( scene )
				? memory::safe_read<math::vector3>(
					scene + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) )
				: std::nullopt;
			if ( origin && std::isfinite( origin->x ) && std::isfinite( origin->y ) && std::isfinite( origin->z ) )
			{
				(void) this->submit_slot( 0, local.pawn, *origin, cfg.self, alloc_light, curtime );
			}
		}

		// --- REMOTE PLAYERS (slots 1..N) ---
		// `get_by_type(player)` returns CCSPlayerController entries (see
		// entities::classify_entity — pawn types are NOT classified as player).
		// Legit does the same dance: skip local by controller, resolve m_hPawn to
		// the real pawn, then read pawn schema fields (health/team/scene node).
		if ( ( cfg.enemies.enabled || cfg.teammates.enabled ) && local.is_valid( ) )
		{
			const auto players = systems::g_entities.get_by_type( systems::entities::type::player );
			for ( const auto& p : players )
			{
				const auto controller = p.ptr;
				if ( !valid_ptr( controller ) || controller == local.controller )
				{
					continue;
				}

				const auto pawn_alive = memory::safe_read<bool>(
					controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false );
				if ( !pawn_alive )
				{
					continue;
				}

				const auto pawn_handle = memory::safe_read<std::uint32_t>(
					controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0u );
				const auto pawn = systems::g_entities.lookup( pawn_handle );
				if ( !valid_ptr( pawn ) || pawn == local.pawn )
				{
					continue;
				}

				const auto health = memory::safe_read<std::int32_t>(
					pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 );
				if ( health <= 0 )
				{
					continue;
				}

				const auto team = memory::safe_read<std::int32_t>(
					pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
				if ( team < 2 )
				{
					continue;
				}

				// Spectator/unassigned local (team < 2) has no allies — treat every
				// live player as enemy so at least the enemies toggle behaves.
				const auto is_enemy = ( local.team < 2 ) || ( team != local.team );
				const auto& group_cfg = is_enemy ? cfg.enemies : cfg.teammates;
				if ( !group_cfg.enabled )
				{
					continue;
				}

				const auto scene = memory::safe_read<std::uintptr_t>(
					pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
				if ( !valid_ptr( scene ) )
				{
					continue;
				}

				const auto origin = memory::safe_read<math::vector3>(
					scene + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
				if ( !origin || !std::isfinite( origin->x ) || !std::isfinite( origin->y ) || !std::isfinite( origin->z ) )
				{
					continue;
				}

				const auto slot_idx = this->acquire_remote_slot( pawn );
				if ( slot_idx == 0 )
				{
					continue; // pool full — silently skip this pawn
				}

				(void) this->submit_slot( slot_idx, pawn, *origin, group_cfg, alloc_light, curtime );
			}
		}

		// Retire slots whose owner was disabled, died, disconnected or displaced by
		// the pool overflow. Slot 0 is self — same rule.
		for ( std::size_t i = 0; i < k_slot_count; ++i )
		{
			if ( !this->m_slots[ i ].used_this_frame && this->m_slots[ i ].entry )
			{
				this->retire_slot( i );
			}
		}

		// Throttled heartbeat so the user can confirm remote slots are actually
		// getting scene objects (self alone works via slot 0; the second entry with
		// a distinct scene object is proof the engine accepted per-key allocation).
		static int s_heartbeat = 0;
		if ( ( ++s_heartbeat % 240 ) == 0 )
		{
			int with_entry = 0;
			int with_scene = 0;
			for ( const auto& s : this->m_slots )
			{
				if ( s.entry )
				{
					++with_entry;
				}
				if ( s.scene_object.load( std::memory_order_relaxed ) )
				{
					++with_scene;
				}
			}
			if ( with_entry > 0 )
			{
				logging::console::print( xs( "[dlight] active entries={} with_scene={}" ), with_entry, with_scene );
			}
		}
	}

} // namespace features::misc
