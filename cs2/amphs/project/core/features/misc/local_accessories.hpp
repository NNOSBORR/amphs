#pragma once

#include "client_props.hpp"

namespace features::misc {

	class local_accessories
	{
	public:
		void on_frame_stage_notify( );
		void on_level_shutdown( );

	private:
		struct slot
		{
			std::uint32_t handle{ client_props::invalid_handle };
			int index{};
			long long retry_ms{};
		};
		// Props on one pawn. The local player owns one; every synced peer
		// wearing something owns another, keyed by Steam ID.
		struct rig
		{
			std::uint32_t parent{ client_props::invalid_handle };
			std::string model{};
			slot hat{}, eyewear{};
		};
		static void clear( rig& r );
		static void sync( slot& state, std::uintptr_t parent, int index, const char* model, const client_props::transform& xf );
		static bool update( rig& r, std::uintptr_t pawn, int hat, int eyewear, const client_props::transform& hat_xf, const client_props::transform& eyewear_xf );
		void update_remote( );
		void clear_remote( );
		rig m_local{};
		std::unordered_map<std::uint64_t, rig> m_remote{};
	};

} // namespace features::misc
