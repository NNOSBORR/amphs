#pragma once
#include "edgebug_state.hpp"
#include "blockbot_prediction.hpp"
#include "texture_seam.hpp"
#include "head_surf.hpp"

namespace features::movement {

	class bhop
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	class airstrafe
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		// Chamar no COMECO do create_move, antes de qualquer produtor mexer no
		// pb: guarda o yaw original do comando, que e a direcao para onde o jogador esta
		// realmente olhando neste tick.
		void store_angles( systems::input::usercmd* cmd );

	private:
		// Port do air strafe da NL (neverwin.dll 0x1801F8670).
		void nl_strafe( systems::input::usercmd* cmd, proto::base_usercmd_pb* base, std::uintptr_t pawn );
		void rotate_to_stop( proto::base_usercmd_pb* base, const math::vector3& velocity ) const;

		math::vector3 m_angles{};
	};

	class jumpbug
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool active_this_tick( ) const { return this->m_active_this_tick; }
		[[nodiscard]] float landing_fraction( ) const { return this->m_landing_fraction; }

	private:
		[[nodiscard]] float get_impulse_mul( std::uintptr_t local_pawn ) const;

		float m_landing_fraction{ 1.0f };
		bool m_active_this_tick{ false };
	};

	class fastladder
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	// Falling side-edge entry with jump held through the native ladder window.
	class fireman
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool active_this_tick( ) const { return m_active_this_tick; }

	private:
		std::uintptr_t m_pawn{};
		std::intptr_t m_last_command{}, m_retry_command{};
		int m_attempt_ticks{};
		bool m_active_this_tick{};
	};

	class edgejump
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	class edgestop
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	class edgebug
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		void on_render( xdraw::draw_list& draw_list );

		[[nodiscard]] bool active_this_tick( ) const { return this->m_active_this_tick; }
		[[nodiscard]] detail::edgebug_phase phase( ) const { return this->m_machine.phase; }

	private:
		// Whether the automatic duck was down last tick, so the press and the
		// release each emit exactly one edge.
		bool m_ducking{ false };
		bool m_active_this_tick{ false };
		// Phase, candidate, cooldown and the hit/miss tally. Lives outside the
		// class body so the transitions can be tested without an engine.
		detail::edgebug_machine m_machine{};
	};

	class slowwalk
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	// Counter-strafe on the ground on the axes whose keys were released
	// (quickstop_control.hpp). Runs after slowwalk, before slide walk.
	class quickstop
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool active_this_tick( ) const { return this->m_active_this_tick; }

	private:
		bool m_active_this_tick{ false };
	};

	// Ends every ground tick with the analog impulse flipped (-wish at
	// when=63/64) so the legs read the opposite direction (CS:GO slide walk).
	class slidewalk
	{
	public:
		void on_create_move( systems::input::usercmd* cmd ) const;
	};

	// Locks onto a nearby player and walks into their path (or stays under
	// them when they stand on our head). Optional jump copy.
	class blockbot
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		void on_render( xdraw::draw_list& draw_list );
		void reset( );

	private:
		std::uint32_t m_target_handle{};
		bool m_target_was_grounded{ true };
		bool m_jump_held{ false };
		// Amostras do alvo travado (reset na troca de alvo / level reset).
		detail::blockbot_history m_history{};
		// Histerese do controle: deadband de posicao e input cheio x neutro.
		bool m_settled{ false };
		bool m_input_active{ false };
		bool m_strafe_side{ false };
	};

	// Texture Bug v33: air stuck on an OPEN seam of a flat wall's collision
	// mesh (texture_seam.hpp, impl/texture_seam.cpp). pixel_surf calls it for
	// the Texture key while airborne; true = the command was driven (out says
	// which buttons to send).
	class texture_seam
	{
	public:
		bool drive( systems::input::usercmd* cmd, detail::seam_drive& out );
	};

	// Headsurf (head_surf.hpp, impl/head_surf.cpp): pixel catch on the front
	// edge of a moving player's head. pixel_surf calls it in the air before
	// its ledge solver; true = the command was driven (out says which buttons
	// to send). ledge_recent: the ledge solver drove a world lip lately.
	class head_surf
	{
	public:
		bool drive( systems::input::usercmd* cmd, detail::head_drive& out, bool ledge_recent );
	};

	class pixel_surf
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool active_this_tick( ) const { return m_active_this_tick; }
		[[nodiscard]] bool contact_confirmed() const { return m_contact_confirmed; }
		// v23 wall jump assist steered a GROUNDED command. Bhop must still run
		// its on-ground recovery tap on such a command (it only yields to the
		// airborne surf/entry), so this is separate from active_this_tick().
		[[nodiscard]] bool ground_assist_this_tick() const { return m_ground_assist; }
		// v24: this AIRBORNE command lands next to a hover wall the hull is not
		// touching: bhop must not press its landing hop here (it stays
		// stripped); the next, grounded command belongs to the wall jump assist.
		[[nodiscard]] bool defer_hop_this_tick() const { return m_defer_hop; }
		// Normal of the wall currently targeted (entry approach or hold), zero
		// vector when none. Written once per create-move; display use only.
		[[nodiscard]] math::vector3 target_normal() const { return m_target_normal; }
		[[nodiscard]] bool route_planned() const { return m_route_planned; }
		// v31: the game-movement simulation matched reality on recent checks.
		[[nodiscard]] bool engine_trusted() const { return m_engine_trusted; }
		// v32: thin traces the ledge search spent this command (telemetry/tests).
		[[nodiscard]] int ledge_traces() const { return m_ledge_traces; }
		// The ledge solver drove one of the last few commands: the engine's
		// landing sound on the catch is muted (hooks::cheat::land_effects).
		[[nodiscard]] bool ledge_engaged() const { return m_ledge_quiet>0; }
		// Movement recorder playback on a pixel surf stretch: run even with the
		// toggle off (set by create_move right before on_create_move).
		void set_replay_assist( bool on ) { m_replay_assist = on; }
		[[nodiscard]] math::vector3 route_position() const { return m_route_position; }
		[[nodiscard]] int route_ticks() const { return m_route_ticks; }
	private:
		bool m_active_this_tick{};
		bool m_contact_confirmed{};
		bool m_ground_assist{};
		bool m_defer_hop{};
		math::vector3 m_target_normal{};
		bool m_route_planned{};
		bool m_engine_trusted{};
		int m_ledge_traces{};
		int m_ledge_quiet{};
		bool m_replay_assist{};
		math::vector3 m_route_position{};
		int m_route_ticks{};
	};

	// Texture Bug - wall strafe (2026-10-31, texture_bug_strafe.hpp,
	// impl/texture_bug.cpp): airborne with the key held, pushes into the
	// nearest wall at the magic angle so the hull grinds along it. Runs right
	// after pixel surf and yields to it (and to edge bug / jump bug / attack).
	class texture_bug
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool active_this_tick( ) const { return m_active_this_tick; }
		// Speed (u/s) of a glide detected since the last call, 0 = none. The
		// chat line goes out from the frame stage (impacts::on_frame_stage_notify).
		[[nodiscard]] int take_glide_announce( ) { return m_announce.exchange( 0 ); }

	private:
		struct episode
		{
			std::uintptr_t pawn{};
			std::intptr_t command{};
			bool locked{}, locked_left{};
			float locked_parallel{};
			int lost_ticks{}, key{ -1 };
			bool drove_last{}, notified{};
			int glide_ticks{};
			float last_vz{};
		} m_state{};
		bool m_active_this_tick{};
		std::atomic<int> m_announce{};
	};

	class test_strafer
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		[[nodiscard]] bool is_active( ) const;
		[[nodiscard]] bool handled_this_tick( ) const { return this->m_handled_this_tick; }
		[[nodiscard]] bool yielding_this_tick( ) const { return this->m_yield_this_tick; }

	private:
		void quantized_path( systems::input::usercmd* cmd );
		[[nodiscard]] bool apply_yaw_subtick( proto::base_usercmd_pb* base, float when, float yaw_delta ) const;
		void check_button( std::uintptr_t current_buttons, std::uintptr_t button );
		[[nodiscard]] static math::vector2 movement_from_buttons( std::uintptr_t pressed );

		std::uintptr_t m_last_buttons{};
		std::uintptr_t m_last_pressed{};
		std::uint32_t m_substep_counter{};
		bool m_yield_this_tick{};
		bool m_handled_this_tick{};
	};

} // namespace features::movement
