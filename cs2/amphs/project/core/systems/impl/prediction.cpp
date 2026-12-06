#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <utilities/logging/logging.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include "../systems.hpp"

namespace systems {

	namespace detail {
		struct simulating_scope
		{
			std::atomic_int& count;
			explicit simulating_scope( std::atomic_int& c ) : count( c ) { ++count; }
			~simulating_scope( ) { --count; }
			simulating_scope( const simulating_scope& ) = delete;
			simulating_scope& operator=( const simulating_scope& ) = delete;
		};

		class state_guard
		{
		public:
			state_guard( ) { this->m_entries.reserve( 256 ); this->m_bytes.reserve( 4096 ); }
			~state_guard( ) { restore( ); }

			state_guard( const state_guard& ) = delete;
			state_guard& operator=( const state_guard& ) = delete;

			template <typename T>
			void save( std::uintptr_t address )
			{
				auto value = memory::read<T>( address );
				this->push( address, &value, sizeof( T ) );
			}

			void save_raw( std::uintptr_t address, std::size_t size )
			{
				this->push( address, reinterpret_cast< const void* >( address ), size );
			}

			template <typename T>
			void save_field( std::uintptr_t object, int offset )
			{
				// A missing schema field must not save/restore the object's vtable.
				if ( object && offset > 0 ) save<T>( object + offset );
			}

			// Writes every saved value back (reverse order) and keeps them, so
			// several speculative runs can start from the same snapshot.
			void reapply( ) const
			{
				for ( auto it = this->m_entries.rbegin( ); it != this->m_entries.rend( ); ++it )
				{
					std::memcpy( reinterpret_cast< void* >( it->address ), this->m_bytes.data( ) + it->offset, it->size );
				}
			}

			void restore( )
			{
				this->reapply( );
				this->m_entries.clear( );
				this->m_bytes.clear( );
			}

		private:
			struct entry
			{
				std::uintptr_t address{};
				std::size_t offset{};
				std::size_t size{};
			};

			void push( std::uintptr_t address, const void* source, std::size_t size )
			{
				const auto offset = this->m_bytes.size( );
				this->m_bytes.resize( offset + size );
				std::memcpy( this->m_bytes.data( ) + offset, source, size );
				this->m_entries.push_back( entry{ address, offset, size } );
			}

			std::vector<entry> m_entries;
			std::vector<std::uint8_t> m_bytes;
		};

		struct sim_context
		{
			systems::local::snapshot local{};
			std::uintptr_t global_vars{};
			std::uintptr_t old_slot{};
			std::uintptr_t game_scene_node{};
			std::uintptr_t movement_services{};
			std::uintptr_t aim_punch_services{};
			std::uintptr_t weapon_services{};
			std::uintptr_t weapon{};
			int encoded_origin_offset{};
			int encoded_origin_size{};
		};

		// Everything one speculative movement tick may write. Shared by
		// simulate (one tick + callback) and simulate_chain (N ticks).
		inline void save_movement_state( state_guard& g, const sim_context& c )
		{
			g.save<float>( c.global_vars + 48 );
			g.save<float>( c.global_vars + 52 );
			g.save<int>( c.global_vars + 68 );
			g.save<float>( c.global_vars + 80 );
			g.save<std::uint32_t>( c.global_vars + 88 );

			g.save<std::uint32_t>( addresses::globals::prediction_seed );
			g.save<std::uintptr_t>( addresses::globals::simulation_player );
			g.save<std::uintptr_t>( addresses::globals::prediction_player );

			if ( c.old_slot )
			{
				g.save<std::uint8_t>( c.old_slot + 140 );
			}

			g.save<int>( c.local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) );

			g.save<std::uint32_t>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_vecBaseVelocity"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_flFriction"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_flGravityScale"_hash ) );
			g.save<std::uint32_t>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_hGroundEntity"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) );
			g.save<int>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_nSimulationTick"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_BaseEntity", "m_flWaterLevel"_hash ) );

			g.save<math::vector3>( c.game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			g.save_raw( c.game_scene_node + c.encoded_origin_offset, static_cast< std::size_t >( c.encoded_origin_size ) );

			g.save<float>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_flVelocityModifier"_hash ) );
			g.save<int>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_iShotsFired"_hash ) );
			g.save<bool>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsWalking"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_angEyeAngles"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_flLastFiredWeaponTime"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_ignoreLadderJumpTime"_hash ) );
			g.save<float>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_grenadeParameterStashTime"_hash ) );
			g.save<bool>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_bGrenadeParametersStashed"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_angStashedShootAngles"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_vecStashedGrenadeThrowPosition"_hash ) );
			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_CSPlayerPawn", "m_vecStashedVelocity"_hash ) );
			if ( const auto offset = SCHEMA( "C_CSPlayerPawn", "m_angShootAngleHistory"_hash ); offset > 0 ) g.save_raw( c.local.pawn + offset, sizeof( math::vector3 ) * 2 );
			if ( const auto offset = SCHEMA( "C_CSPlayerPawn", "m_vecThrowPositionHistory"_hash ); offset > 0 ) g.save_raw( c.local.pawn + offset, sizeof( math::vector3 ) * 2 );
			if ( const auto offset = SCHEMA( "C_CSPlayerPawn", "m_vecVelocityHistory"_hash ); offset > 0 ) g.save_raw( c.local.pawn + offset, sizeof( math::vector3 ) * 2 );

			g.save<math::vector3>( c.local.pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );

			g.save<int>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_predictableBaseTick"_hash ) );
			g.save<float>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_predictableBaseTickInterpAmount"_hash ) );
			g.save<math::vector3>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_predictableBaseAngle"_hash ) );
			g.save<math::vector3>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_predictableBaseAngleVel"_hash ) );
			g.save<int>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_unpredictableBaseTick"_hash ) );
			g.save<math::vector3>( c.aim_punch_services + SCHEMA( "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle"_hash ) );

			g.save<float>( c.weapon_services + SCHEMA( "CCSPlayer_WeaponServices", "m_flNextAttack"_hash ) );
			g.save<std::uint32_t>( c.weapon_services + SCHEMA( "CCSPlayer_WeaponServices", "m_nOldTotalShootPositionHistoryCount"_hash ) );
			g.save<std::uint32_t>( c.weapon_services + SCHEMA( "CCSPlayer_WeaponServices", "m_nOldTotalInputHistoryCount"_hash ) );

			// PostThink_Weapon also consumes inspect input and changes the activity
			// timestamp. This is a speculative tick: none of those changes may leak
			// into the real tick or the c.weapon graph will see a second transition.
			// These fields precede m_weaponMode; the ranges below do not cover them.
			g.save_field<std::uint16_t>( c.weapon, SCHEMA( "C_CSWeaponBase", "m_iWeaponGameplayAnimState"_hash ) );
			g.save_field<float>( c.weapon, SCHEMA( "C_CSWeaponBase", "m_flWeaponGameplayAnimStateTimestamp"_hash ) );
			g.save_field<float>( c.weapon, SCHEMA( "C_CSWeaponBase", "m_flInspectCancelCompleteTime"_hash ) );
			g.save_field<bool>( c.weapon, SCHEMA( "C_CSWeaponBase", "m_bInspectPending"_hash ) );
			g.save_field<bool>( c.weapon, SCHEMA( "C_CSWeaponBase", "m_bInspectShouldLoop"_hash ) );
			g.save_field<bool>( c.weapon_services, SCHEMA( "CCSPlayer_WeaponServices", "m_bBlockInspectUntilNextGraphUpdate"_hash ) );

			g.save<float>( c.weapon + SCHEMA( "C_CSWeaponBase", "m_flNextClientFireBulletTime"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_CSWeaponBase", "m_flNextClientFireBulletTime_Repredict"_hash ) );
			g.save_raw( c.weapon + SCHEMA( "C_CSWeaponBase", "m_weaponMode"_hash ), SCHEMA( "C_CSWeaponBase", "m_flRecoilIndex"_hash ) + sizeof( float ) - SCHEMA( "C_CSWeaponBase", "m_weaponMode"_hash ) );
			g.save_raw( c.weapon + SCHEMA( "C_CSWeaponBase", "m_nPostponeFireReadyTicks"_hash ), SCHEMA( "C_CSWeaponBase", "m_bIsHauledBack"_hash ) + sizeof( bool ) - SCHEMA( "C_CSWeaponBase", "m_nPostponeFireReadyTicks"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_CSWeaponBase", "m_fLastShotTime"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_CSWeaponBase", "m_flNextAttackRenderTimeOffset"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_CSWeaponBase", "m_flWatTickOffset"_hash ) );
			g.save<int>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_flNextPrimaryAttackTickRatio"_hash ) );

			g.save<int>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextSecondaryAttackTick"_hash ) );
			g.save<float>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_flNextSecondaryAttackTickRatio"_hash ) );
			g.save<int>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_iClip1"_hash ) );
			g.save<int>( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_iClip2"_hash ) );
			g.save_raw( c.weapon + SCHEMA( "C_BasePlayerWeapon", "m_pReserveAmmo"_hash ), sizeof( int ) * 2 );
			g.save<int>( c.weapon + SCHEMA( "C_CSWeaponBaseGun", "m_zoomLevel"_hash ) );
			g.save<int>( c.weapon + SCHEMA( "C_CSWeaponBaseGun", "m_iBurstShotsRemaining"_hash ) );

			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flStamina"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bDucked"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bDucking"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bDesiresDuck"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bDuckOverride"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckAmount"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckSpeed"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckRootOffset"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckViewOffset"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flLastDuckTime"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flBombPlantViewOffset"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bSpeedCropped"_hash ) );
			g.save<int>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_nLadderSurfacePropIndex"_hash ) );
			g.save<math::vector2>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_vecLastPositionAtFullCrouchSpeed"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_duckUntilOnGround"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bHasWalkMovedSinceLastJump"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bInStuckTest"_hash ) );
			g.save<int>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_nOldWaterLevel"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flWaterEntryTime"_hash ) );
			g.save<math::vector3>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_vecForward"_hash ) );
			g.save<math::vector3>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_vecLeft"_hash ) );
			g.save<math::vector3>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_vecUp"_hash ) );
			g.save<int>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_nGameCodeHasMovedPlayerAfterCommand"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_fStashGrenadeParameterWhen"_hash ) );
			g.save<std::uintptr_t>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_nButtonDownMaskPrev"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flHeightAtJumpStart"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flMaxJumpHeightThisJump"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flMaxJumpHeightLastJump"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flStaminaAtJumpStart"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flVelMulAtJumpStart"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flAccumulatedJumpError"_hash ) );
			g.save<math::vector2>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_vecWalkWishVel"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bHasEverProcessedCommand"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flTicksSinceLastSurfingDetected"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bJumpApexPending"_hash ) );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bWasSurfing"_hash ) );
			g.save<int>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_nLastJumpTick"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flLastJumpFrac"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flLastJumpVelocityZ"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_gtLastTimeOnStaticWorldGround"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_gtLastTimeInAir"_hash ) );
			g.save_raw( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_LegacyJump"_hash ), 24 );
			g.save_raw( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_ModernJump"_hash ), 56 );
			g.save<bool>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_bUseFrictionStashedSpeed"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flUseFrictionStashedSpeedUntilFrac"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flFrictionStashedSpeed"_hash ) );

			g.save<float>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flFallVelocity"_hash ) );
			g.save<math::vector3>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_groundNormal"_hash ) );
			g.save<float>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flStepSoundTime"_hash ) );
			g.save<int>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_nStepside"_hash ) );
			g.save<std::uint32_t>( c.movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_surfaceProps"_hash ) );
			g.save<std::uintptr_t>( c.movement_services + 408 );

			// 2026-10-14 RE (D:\ida_work\cs2_20261014\client_re): state the
			// movement path writes that the list above missed. NAMED DATA FIELDS
			// ONLY: raw blocks of engine objects (scene node, ground topology /
			// anim state, the network velocity object, unnamed pawn bytes) carry
			// pointers, vectors and list links the engine reallocates during the
			// simulated tick - restoring them froze the game twice (2026-10-15
			// 08:11 and 12:31, create-move thread spinning).
			g.save_field<std::uint8_t>( c.local.pawn, SCHEMA( "C_BaseEntity", "m_MoveCollide"_hash ) );
			g.save_field<std::uint8_t>( c.local.pawn, SCHEMA( "C_BaseEntity", "m_MoveType"_hash ) );
			g.save_field<std::uint8_t>( c.local.pawn, SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) );
			g.save_field<math::vector3>( c.local.pawn, SCHEMA( "C_CSPlayerPawn", "m_vecStashedGrenadeThrowPawnCenter"_hash ) );
			// Landing bookkeeping (jump penalty F, forced landing steps).
			g.save_field<int>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_nLastUsableJumpPressTick"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flLastUsableJumpPressFrac"_hash ) );
			g.save_field<int>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_nLastLandedTick"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flLastLandedFrac"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flLastLandedVelocityX"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flLastLandedVelocityY"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flLastLandedVelocityZ"_hash ) );
			// Input state PostThink would refresh (toggle mask, maxspeed, last impulses).
			g.save_field<std::uint64_t>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_nToggleButtonDownMask"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_flForwardMove"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_flLeftMove"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_flUpMove"_hash ) );
			g.save_field<math::vector3>( c.movement_services, SCHEMA( "CPlayer_MovementServices", "m_vecLastMovementImpulses"_hash ) );
			g.save_field<math::vector3>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_vecLadderNormal"_hash ) );
			g.save_field<bool>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_bUsingGroundTopologyOffset"_hash ) );
			g.save_field<float>( c.movement_services, SCHEMA( "CCSPlayer_MovementServices", "m_flUsingGroundTopologyOffsetTransitionSmoothing"_hash ) );
		}

	} // namespace detail

	void prediction::capture_prestate( std::uintptr_t local_pawn, std::uintptr_t movement_services )
	{
		this->m_prestate.flags = memory::read<std::uint32_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
		this->m_prestate.networked_velocity = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );
		this->m_prestate.velocity = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) );
		this->m_prestate.stamina = memory::read<float>( movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flStamina"_hash ) );
		this->m_prestate.surface_friction = memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"_hash ) );

		// What SetupMove actually seeds the tick with (client 0x180A74890,
		// RE 2026-10-14): m_flCmdForwardMove only while the held mask
		// (CInButtonState m_nButtons +8) has W/S (0x18), m_flCmdLeftMove only
		// with A/D (0x600), |x| >= 10 or inf -> 0; up always. A raw read made
		// every "value - last_movement_impulses" analog delta wrong after a
		// tick whose keys were released (predicted != real movement).
		{
			const auto seed = [ ]( float v ) { return std::isfinite( v ) && std::fabs( v ) < 10.f ? v : 0.f; };
			const auto buttons = SCHEMA( "CPlayer_MovementServices", "m_nButtons"_hash );
			const auto held = memory::read<std::uint64_t>( movement_services + ( buttons > 0 ? buttons : 0x50 ) + 8 );
			const auto forward = memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flCmdForwardMove"_hash ) );
			const auto left = memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flCmdLeftMove"_hash ) );
			this->m_prestate.last_movement_impulses.x = ( held & 0x18 ) ? seed( forward ) : 0.f;
			this->m_prestate.last_movement_impulses.y = ( held & 0x600 ) ? seed( left ) : 0.f;
			this->m_prestate.last_movement_impulses.z = seed( memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flCmdUpMove"_hash ) ) );
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( game_scene_node )
		{
			this->m_prestate.origin = memory::read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			// m_vecOrigin is an encoded network-origin object, not a vector3.
			// Use the evaluated position anywhere a plain world-space vector is needed.
			this->m_prestate.networked_origin = this->m_prestate.origin;
		}
	}

	bool prediction::simulate( input::usercmd* cmd, const systems::local::snapshot& local, const std::function<void( )>& fn )
	{
		std::lock_guard simulation_lock( this->m_simulation_mtx );
		detail::simulating_scope simulating{ this->m_simulating };

		// PATTERN caches internally; local statics on top would be unguarded magic
		// statics (see utilities/lazy.hpp).
		const auto prediction_set_state = PATTERN( patterns::prediction_set_state );
		const auto prediction_set_pawn = PATTERN( patterns::prediction_set_pawn );
		const auto prediction_setup_move = PATTERN( patterns::prediction_setup_move );
		const auto prediction_process_movement = PATTERN( patterns::prediction_process_movement );
		const auto prediction_finish_move = PATTERN( patterns::prediction_finish_move );
		const auto prediction_reset_pawn = PATTERN( patterns::prediction_reset_pawn );

		if ( !prediction_set_state || !prediction_set_pawn || !prediction_setup_move ||
			!prediction_process_movement || !prediction_finish_move || !prediction_reset_pawn )
		{
			static bool logged = false;
			if ( !logged )
			{
				logging::console::print( xs( "[prediction] disabled: required helper unavailable" ) );
				logged = true;
			}

			return false;
		}

		const auto get_active_weapon = [ ]( std::uintptr_t pawn ) -> std::pair<std::uintptr_t, std::uintptr_t>
			{
				const auto weapon_services = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
				if ( !weapon_services )
				{
					return {};
				}

				const auto weapon_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
				if ( !weapon_handle )
				{
					return { weapon_services, 0 };
				}

				return { weapon_services, systems::g_entities.lookup( weapon_handle ) };
			};

		const auto game_scene_node = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		const auto aim_punch_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_pAimPunchServices"_hash ) );
		const auto [weapon_services, weapon] = get_active_weapon( local.pawn );

		if ( !game_scene_node || !movement_services || !aim_punch_services || !weapon )
		{
			return false;
		}

		const auto global_vars = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
		const auto cmd_ptr = reinterpret_cast< std::uintptr_t >( cmd );
		const auto old_slot = memory::safe_read<std::uintptr_t>( addresses::globals::source2client_prediction + 56 ).value_or( 0 );
		const auto pred_state = memory::safe_read<std::uintptr_t>( addresses::globals::prediction_state ).value_or( 0 );

		if ( !global_vars || !pred_state )
		{
			return false;
		}

		const auto encoded_origin_offset = SCHEMA( "CGameSceneNode", "m_vecOrigin"_hash );
		const auto rotation_offset = SCHEMA( "CGameSceneNode", "m_angRotation"_hash );
		const auto encoded_origin_size = rotation_offset - encoded_origin_offset;
		if ( encoded_origin_offset <= 0 || encoded_origin_size <= 0 || encoded_origin_size > 0x80 )
		{
			static bool logged = false;
			if ( !logged )
			{
				logging::console::print( xs( "[prediction] disabled: invalid encoded origin layout" ) );
				logged = true;
			}

			return false;
		}

		detail::state_guard guard;

		detail::save_movement_state( guard, detail::sim_context{ local, global_vars, old_slot, game_scene_node, movement_services,
			aim_punch_services, weapon_services, weapon, encoded_origin_offset, encoded_origin_size } );

		static std::atomic_bool first_prediction_traced{};
		const auto trace = !first_prediction_traced.exchange( true, std::memory_order_relaxed );
		diag::exception_scope exception_scope{ "prediction" };
		if ( trace )
		{
			diag::step( "prediction: state saved" );
		}

		{
			if ( old_slot )
			{
				// 10-24: igual ao simulate_batch. +140 = "resimulating": com 0 o engine
				// toca pulo/passo de novo nesta passada (legit/movimento rodam todo tick e
				// o jogador ouvia o audio duplicado). Com a flag de replay o pawn nem
				// anda, entao o som era efeito colateral puro.
				memory::write<std::uint8_t>( old_slot + 140, 1 );
			}

			const auto next_tick = memory::read<int>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) ) + 1;
			const auto next_time = static_cast< float >( next_tick ) * 0.015625f;

			memory::write<float>( global_vars + 48, next_time );
			memory::write<float>( global_vars + 52, 0.015625f );
			memory::write<int>( global_vars + 68, next_tick );
			memory::write<float>( global_vars + 80, 0.0f );
			memory::write<std::uint32_t>( global_vars + 88, GetCurrentThreadId( ) );

			memory::write( addresses::globals::simulation_player, local.pawn );
			memory::write( addresses::globals::prediction_player, local.pawn );
			memory::write<int>( local.controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ), next_tick );

			std::uintptr_t pawn_guard[ 1 ]{};
			memory::call<void>( prediction_set_pawn, pawn_guard, local.pawn );
			memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 1 ) );

			memory::call_vfunc<void>( movement_services, 47, cmd_ptr );  // SetupContext (46 antes do update 2026-09-22)
			if ( trace )
			{
				diag::step( "prediction: context ready" );
			}

			const auto move_data = memory::call_vfunc<std::uintptr_t>( movement_services, 38 );
			const bool fb_seedsync = memory::call_vfunc<bool>( movement_services, 49 );

			if ( !move_data )
			{
				memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 0 ) );
				memory::call<void>( prediction_reset_pawn, pawn_guard );
				memory::call_vfunc<void>( movement_services, 48 );  // CleanupContext
				return false;
			}

			memory::call<void>( prediction_setup_move, move_data, cmd_ptr, next_tick, fb_seedsync ? 1 : 0 );
			memory::call_vfunc<void>( movement_services, 39, cmd_ptr, move_data );  // SetupMove
			memory::write<std::uintptr_t>( movement_services + 408, 0 );
			if ( trace )
			{
				diag::step( "prediction: move ready" );
			}

			memory::call<void>( prediction_process_movement, movement_services, cmd_ptr, move_data, 1 );
			if ( trace )
			{
				diag::step( "prediction: movement processed" );
			}
			memory::call_vfunc<void>( movement_services, 43, cmd_ptr, move_data );  // PostThink (movement input state; RE 10-14)
			memory::call<void>( prediction_finish_move, movement_services, cmd_ptr, move_data, 1 );
			if ( trace )
			{
				diag::step( "prediction: move finished" );
			}

			memory::write( addresses::globals::simulation_player, 0ull );

			memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 0 ) );
			memory::call<void>( prediction_reset_pawn, pawn_guard );
			memory::call_vfunc<void>( movement_services, 48 );  // CleanupContext
			if ( trace )
			{
				diag::step( "prediction: context cleaned" );
				diag::step( "prediction: callback begin" );
			}

			fn( );
			if ( trace )
			{
				diag::step( "prediction: callback end" );
			}
		}

		if ( trace )
		{
			diag::step( "prediction: restore begin" );
		}
		guard.restore( );
		if ( trace )
		{
			diag::step( "prediction: restore end" );
		}

		return true;
	}

	int prediction::simulate_chain( input::usercmd* cmd, const systems::local::snapshot& local, int max_ticks,
		const std::function<chain_input( int )>& input, const std::function<bool( int, const chain_tick& )>& observe )
	{
		int ticks = 0;
		const auto run = this->simulate_batch( cmd, local, 1, max_ticks,
			[ & ]( int, int i ) { return input( i ); },
			[ & ]( int, int i, const chain_tick& t ) { ++ticks; return observe( i, t ); },
			[ ]( int ) { return true; } );
		return run < 0 ? -1 : ticks;
	}

	int prediction::simulate_batch( input::usercmd* cmd, const systems::local::snapshot& local, int candidates, int max_ticks,
		const std::function<chain_input( int, int )>& input, const std::function<bool( int, int, const chain_tick& )>& observe,
		const std::function<bool( int )>& proceed, const std::function<bool( int, chain_tick& )>* start )
	{
		// Each distinct refusal is logged once (in-game v25: the search never
		// ran and nothing said why).
		static std::uint32_t logged_refusals{};
		const auto refuse = [ ]( std::uint32_t bit, const char* why, long long a = 0, long long b = 0 ) -> int
			{
				if ( !( logged_refusals & bit ) )
				{
					logged_refusals |= bit;
					diag::writef( diag::level::info, "[prediction chain] unavailable: %s (%lld, %lld)", why, a, b );
				}
				return -1;
			};

		if ( !cmd || max_ticks <= 0 || candidates <= 0 || !local.pawn || !local.controller )
		{
			return refuse( 1u, "no command/pawn/controller", static_cast< long long >( local.pawn ), static_cast< long long >( local.controller ) );
		}

		std::lock_guard simulation_lock( this->m_simulation_mtx );
		detail::simulating_scope simulating{ this->m_simulating };

		const auto prediction_set_state = PATTERN( patterns::prediction_set_state );
		const auto prediction_set_pawn = PATTERN( patterns::prediction_set_pawn );
		const auto prediction_setup_move = PATTERN( patterns::prediction_setup_move );
		const auto prediction_process_movement = PATTERN( patterns::prediction_process_movement );
		const auto prediction_finish_move = PATTERN( patterns::prediction_finish_move );
		const auto prediction_reset_pawn = PATTERN( patterns::prediction_reset_pawn );

		if ( !prediction_set_state || !prediction_set_pawn || !prediction_setup_move ||
			!prediction_process_movement || !prediction_finish_move || !prediction_reset_pawn )
		{
			return refuse( 2u, "prediction helper pattern unresolved" );
		}

		const auto game_scene_node = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		const auto aim_punch_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_pAimPunchServices"_hash ) );
		const auto weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
		const auto weapon_handle = weapon_services
			? memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) ) : 0u;
		const auto weapon = weapon_handle ? systems::g_entities.lookup( weapon_handle ) : 0;

		// Same requirements as simulate: the state list saves weapon fields.
		if ( !game_scene_node || !movement_services || !aim_punch_services || !weapon_services || !weapon )
		{
			return refuse( 4u, "pawn services or active weapon missing", static_cast< long long >( movement_services ), static_cast< long long >( weapon ) );
		}

		const auto global_vars = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
		const auto old_slot = memory::safe_read<std::uintptr_t>( addresses::globals::source2client_prediction + 56 ).value_or( 0 );
		const auto pred_state = memory::safe_read<std::uintptr_t>( addresses::globals::prediction_state ).value_or( 0 );
		if ( !global_vars || !pred_state )
		{
			return refuse( 8u, "global vars / prediction state missing" );
		}

		const auto encoded_origin_offset = SCHEMA( "CGameSceneNode", "m_vecOrigin"_hash );
		const auto encoded_origin_size = SCHEMA( "CGameSceneNode", "m_angRotation"_hash ) - encoded_origin_offset;
		// schemas::lookup only sees fields declared on the named class, not
		// inherited ones: movement-services fields are tried on all three
		// levels (CCSPlayer_ -> _Humanoid -> CPlayer_MovementServices).
		const auto pick = [ ]( int a, int b, int c ) { return a > 0 ? a : b > 0 ? b : c > 0 ? c : 0; };
		const auto forward_offset = pick( SCHEMA( "CPlayer_MovementServices", "m_flCmdForwardMove"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flCmdForwardMove"_hash ), SCHEMA( "CCSPlayer_MovementServices", "m_flCmdForwardMove"_hash ) );
		const auto left_offset = pick( SCHEMA( "CPlayer_MovementServices", "m_flCmdLeftMove"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flCmdLeftMove"_hash ), SCHEMA( "CCSPlayer_MovementServices", "m_flCmdLeftMove"_hash ) );
		const auto up_offset = pick( SCHEMA( "CPlayer_MovementServices", "m_flCmdUpMove"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flCmdUpMove"_hash ), SCHEMA( "CCSPlayer_MovementServices", "m_flCmdUpMove"_hash ) );
		const auto prev_mask_offset = pick( SCHEMA( "CCSPlayer_MovementServices", "m_nButtonDownMaskPrev"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_nButtonDownMaskPrev"_hash ), SCHEMA( "CPlayer_MovementServices", "m_nButtonDownMaskPrev"_hash ) );
		const auto origin_offset = SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash );
		const auto velocity_offset = SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash );
		const auto flags_offset = SCHEMA( "C_BaseEntity", "m_fFlags"_hash );
		const auto ducked_offset = pick( SCHEMA( "CCSPlayer_MovementServices", "m_bDucked"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bDucked"_hash ), SCHEMA( "CPlayer_MovementServices", "m_bDucked"_hash ) );
		const auto duck_amount_offset = pick( SCHEMA( "CCSPlayer_MovementServices", "m_flDuckAmount"_hash ),
			SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flDuckAmount"_hash ), SCHEMA( "CPlayer_MovementServices", "m_flDuckAmount"_hash ) );
		const auto tickbase_offset = SCHEMA( "CBasePlayerController", "m_nTickBase"_hash );
		const auto impulses_offset = SCHEMA( "CPlayer_MovementServices", "m_vecLastMovementImpulses"_hash );
		const auto abs_velocity_offset = SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash );
		const auto ground_offset = SCHEMA( "C_BaseEntity", "m_hGroundEntity"_hash );
		// Only what the loop cannot work without is required; the rest is
		// written/read when present.
		if ( encoded_origin_offset <= 0 || encoded_origin_size <= 0 || encoded_origin_size > 0x80 )
		{
			return refuse( 16u, "encoded origin layout", encoded_origin_offset, encoded_origin_size );
		}
		if ( origin_offset <= 0 || velocity_offset <= 0 || flags_offset <= 0 || tickbase_offset <= 0 )
		{
			return refuse( 32u, "origin/velocity/flags/tickbase schema", origin_offset, velocity_offset );
		}
		{
			static bool layout_logged{};
			if ( !layout_logged )
			{
				layout_logged = true;
				diag::writef( diag::level::info, "[prediction chain] layout forward=0x%x left=0x%x up=0x%x prev_mask=0x%x ducked=0x%x duck_amount=0x%x",
					forward_offset, left_offset, up_offset, prev_mask_offset, ducked_offset, duck_amount_offset );
			}
		}

		auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base || !base->viewangles( ) )
		{
			return refuse( 64u, "command base/viewangles missing" );
		}
		// Raw pointers: mutable_*() would set has-bits before the save below
		// (a set bit over a null message is a crash in the serializer).
		auto angles = proto::impl_ptr<proto::msg_qangle>( base->m_viewangles );
		auto buttons_pb = proto::impl_ptr<proto::in_button_state_pb>( base->m_buttons_pb );
		const auto step_count = base->subtick_moves_size( );
		if ( !angles || step_count < 0 || step_count > 32 )
		{
			return refuse( 128u, "viewangles message / subtick count", step_count );
		}

		detail::state_guard guard;
		detail::save_movement_state( guard, detail::sim_context{ local, global_vars, old_slot, game_scene_node, movement_services,
			aim_punch_services, weapon_services, weapon, encoded_origin_offset, encoded_origin_size } );
		// Chain-only extras: the analog accumulators feed the next tick, and
		// the command is rewritten per simulated tick (restored in reverse).
		if ( forward_offset > 0 ) guard.save<float>( movement_services + forward_offset );
		if ( left_offset > 0 ) guard.save<float>( movement_services + left_offset );
		if ( up_offset > 0 ) guard.save<float>( movement_services + up_offset );
		// Crouch state declared on the humanoid level (the shared state list
		// names CCSPlayer_MovementServices and misses inherited fields).
		for ( const auto offset : { SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bDucked"_hash ),
				SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bDucking"_hash ),
				SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bInDuckJump"_hash ),
				SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bInCrouch"_hash ) } )
		{
			if ( offset > 0 ) guard.save<bool>( movement_services + offset );
		}
		for ( const auto offset : { SCHEMA( "CPlayer_MovementServices_Humanoid", "m_nCrouchState"_hash ),
				SCHEMA( "CPlayer_MovementServices_Humanoid", "m_flCrouchTransitionStartTime"_hash ),
				SCHEMA( "CPlayer_MovementServices", "m_nButtonDownMaskPrev"_hash ) } )
		{
			if ( offset > 0 ) guard.save<std::uint32_t>( movement_services + offset );
		}
		if ( prev_mask_offset > 0 ) guard.save<std::uintptr_t>( movement_services + prev_mask_offset );
		// CInButtonState of the services (vtable +0x50, held +0x58, changed
		// +0x60, scroll +0x68). SetupMove (0x180a746f0) seeds forward/left
		// from m_flCmdForwardMove/LeftMove (+0x1a0/+0x1a4) ONLY while the held
		// mask has W/S (0x18) / A/D (0x600); the real tick refreshes it after
		// moving (UpdateInputState), the chain writes it per simulated tick.
		// Verified against client.dll SHA256 d7db25d4 (2026-10-03).
		constexpr int k_held_buttons = 0x58;
		guard.save_raw( movement_services + 0x50, 0x20 );
		if ( duck_amount_offset > 0 ) guard.save<float>( movement_services + duck_amount_offset );
		guard.save_raw( reinterpret_cast< std::uintptr_t >( base ), sizeof( *base ) );
		guard.save_raw( reinterpret_cast< std::uintptr_t >( angles ), sizeof( *angles ) );
		guard.save_raw( reinterpret_cast< std::uintptr_t >( &cmd->buttons ), sizeof( cmd->buttons ) );
		if ( buttons_pb )
		{
			guard.save_raw( reinterpret_cast< std::uintptr_t >( buttons_pb ), sizeof( *buttons_pb ) );
		}
		for ( int i = 0; i < step_count; ++i )
		{
			if ( const auto step = base->mutable_subtick_moves( i ) )
			{
				guard.save_raw( reinterpret_cast< std::uintptr_t >( step ), sizeof( *step ) );
			}
		}

		constexpr std::uintptr_t controlled = cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
			| cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright
			| cstypes::command_buttons::in_duck | cstypes::command_buttons::in_jump;
		const auto original_buttons = cmd->buttons.value;
		auto last_wanted = original_buttons;
		int run_candidates = 0;
		const auto user_buttons = cmd->buttons.value & ~controlled;
		const auto user_changed = cmd->buttons.value_changed & ~controlled;

		diag::exception_scope exception_scope{ "prediction chain" };
		// One save for every candidate: each run starts from the snapshot.
		for ( int c = 0; c < candidates; ++c )
		{
		if ( c > 0 ) guard.reapply( );
		if ( !proceed( c ) ) break;
		last_wanted = original_buttons;
		if ( start && *start )
		{
			chain_tick from{};
			if ( ( *start )( c, from ) && std::isfinite( from.origin.x ) && std::isfinite( from.origin.y ) && std::isfinite( from.origin.z )
				&& std::isfinite( from.velocity.x ) && std::isfinite( from.velocity.y ) && std::isfinite( from.velocity.z ) )
			{
				// Airborne at an arbitrary point: origin (scene node, read by
				// SetupMove), both velocities, no ground. All saved above.
				memory::write<math::vector3>( game_scene_node + origin_offset, from.origin );
				memory::write<math::vector3>( local.pawn + velocity_offset, from.velocity );
				if ( abs_velocity_offset > 0 ) memory::write<math::vector3>( local.pawn + abs_velocity_offset, from.velocity );
				memory::write<std::uint32_t>( local.pawn + flags_offset,
					memory::read<std::uint32_t>( local.pawn + flags_offset ) & ~static_cast< std::uint32_t >( cstypes::entity_flags::on_ground ) );
				if ( ground_offset > 0 ) memory::write<std::uint32_t>( local.pawn + ground_offset, 0xFFFFFFFFu );
			}
		}
		++run_candidates;
		for ( int i = 0; i < max_ticks; ++i )
		{
			const auto in = input( c, i );
			if ( !std::isfinite( in.yaw ) || !std::isfinite( in.forward ) || !std::isfinite( in.left ) )
			{
				break;
			}

			// The command of this tick: one full-tick input, no subtick events.
			angles->set_y( std::remainder( in.yaw, 360.f ) );
			angles->set_z( 0.f );
			base->set_forwardmove( in.forward );
			base->set_leftmove( in.left );
			for ( int s = 0; s < step_count; ++s )
			{
				if ( const auto step = base->mutable_subtick_moves( s ) )
				{
					step->set_analog_forward_delta( 0.f );
					step->set_analog_left_delta( 0.f );
					step->set_yaw_delta( 0.f );
					step->set_pitch_delta( 0.f );
					step->set_button( 0 );
					step->set_pressed( false );
				}
			}
			// Key pulse: [0] neutral at when 0, [1] press at pulse_when, [2] release
			// at 1, the rest neutral at 1 - the engine drops every step of a
			// command whose `when` decreases by index (validator 0x180A77E10).
			// DoMovement splits the tick at each distinct when; the press counts
			// from its slice on. Committers use the same layout (pixel_surf.cpp).
			if ( in.pulse_button && step_count >= 3 && in.pulse_when == 0.f && std::isfinite( in.pulse_release )
				&& in.pulse_release > 0.f && in.pulse_release < 1.f )
			{
				// Start-of-tick pulse: [0] press @0, [1] release @pulse_release, rest @1.
				const float release = std::clamp( std::round( in.pulse_release * 64.f ) / 64.f, 1.f / 64.f, 63.f / 64.f );
				for ( int s = 0; s < step_count; ++s )
				{
					if ( const auto step = base->mutable_subtick_moves( s ) )
					{
						step->set_when( s == 0 ? 0.f : s == 1 ? release : 1.f );
						if ( s == 0 || s == 1 ) { step->set_button( in.pulse_button ); step->set_pressed( s == 0 ); }
					}
				}
			}
			else if ( in.pulse_button && step_count >= 3 && std::isfinite( in.pulse_when ) && in.pulse_when > 0.f && in.pulse_when < 1.f )
			{
				const float when = std::clamp( std::round( in.pulse_when * 64.f ) / 64.f, 1.f / 64.f, 63.f / 64.f );
				for ( int s = 0; s < step_count; ++s )
				{
					if ( const auto step = base->mutable_subtick_moves( s ) )
					{
						step->set_when( s == 0 ? 0.f : s == 1 ? when : 1.f );
						if ( s == 1 || s == 2 ) { step->set_button( in.pulse_button ); step->set_pressed( s == 1 ); }
					}
				}
			}
			else if ( in.whole_tick )
			{
				for ( int s = 0; s < step_count; ++s )
					if ( const auto step = base->mutable_subtick_moves( s ) )
						step->set_when( s == 0 ? 0.f : 1.f );
			}
			if ( forward_offset > 0 ) memory::write<float>( movement_services + forward_offset, in.forward );
			if ( left_offset > 0 ) memory::write<float>( movement_services + left_offset, in.left );

			std::uintptr_t wanted = user_buttons;
			if ( in.forward > 0.f ) wanted |= cstypes::command_buttons::in_forward;
			if ( in.forward < 0.f ) wanted |= cstypes::command_buttons::in_back;
			if ( in.left > 0.f ) wanted |= cstypes::command_buttons::in_moveleft;
			if ( in.left < 0.f ) wanted |= cstypes::command_buttons::in_moveright;
			if ( in.duck ) wanted |= cstypes::command_buttons::in_duck;
			if ( in.jump ) wanted |= cstypes::command_buttons::in_jump;
			const auto previous = prev_mask_offset > 0 ? memory::read<std::uintptr_t>( movement_services + prev_mask_offset )
				: ( i == 0 ? original_buttons : last_wanted );
			const auto changed = ( i == 0 ? user_changed : 0 ) | ( ( wanted ^ previous ) & controlled );
			last_wanted = wanted;
			cmd->buttons.value = wanted;
			{
				// Button state machine of CInButtonState (0x1804b5f40, table
				// 0x1821f9350): idle->press = held|changed, held->release =
				// changed only, no edge = changed cleared. The engine applies
				// subtick press events only for the pawn it is running, so the
				// chain sets the resulting state itself (jump/duck edges).
				const auto held_before = memory::read<std::uint64_t>( movement_services + k_held_buttons );
				const auto changed_before = memory::read<std::uint64_t>( movement_services + k_held_buttons + 8 );
				const std::uint64_t mask = controlled;
				const auto want = static_cast< std::uint64_t >( wanted ) & mask;
				const auto edges = ( held_before ^ want ) & mask;
				memory::write<std::uint64_t>( movement_services + k_held_buttons, ( held_before & ~mask ) | want );
				memory::write<std::uint64_t>( movement_services + k_held_buttons + 8, ( changed_before & ~mask ) | edges );
			}
			cmd->buttons.value_changed = changed;
			if ( buttons_pb )
			{
				buttons_pb->set_buttonstate1( wanted );
				buttons_pb->set_buttonstate2( changed );
			}

			if ( old_slot )
			{
				// Prediction slot byte +140 = "resimulating" (0x180bdc120). Sounds and
				// effects only fire while it is 0 (Default.WalkJump 0x1808df0a0):
				// the speculative chain must count as a resim or every simulated
				// jump/step is heard.
				memory::write<std::uint8_t>( old_slot + 140, 1 );
			}

			const auto next_tick = memory::read<int>( local.controller + tickbase_offset ) + 1;
			const auto next_time = static_cast< float >( next_tick ) * 0.015625f;
			memory::write<float>( global_vars + 48, next_time );
			memory::write<float>( global_vars + 52, 0.015625f );
			memory::write<int>( global_vars + 68, next_tick );
			memory::write<float>( global_vars + 80, 0.0f );
			memory::write<std::uint32_t>( global_vars + 88, GetCurrentThreadId( ) );
			memory::write( addresses::globals::simulation_player, local.pawn );
			memory::write( addresses::globals::prediction_player, local.pawn );
			memory::write<int>( local.controller + tickbase_offset, next_tick );

			const auto cmd_ptr = reinterpret_cast< std::uintptr_t >( cmd );
			std::uintptr_t pawn_guard[ 1 ]{};
			memory::call<void>( prediction_set_pawn, pawn_guard, local.pawn );
			memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 1 ) );
			memory::call_vfunc<void>( movement_services, 47, cmd_ptr );  // SetupContext
			const auto move_data = memory::call_vfunc<std::uintptr_t>( movement_services, 38 );
			const bool fb_seedsync = memory::call_vfunc<bool>( movement_services, 49 );
			if ( !move_data )
			{
				refuse( 256u, "move data unavailable" );
				memory::write( addresses::globals::simulation_player, 0ull );
				memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 0 ) );
				memory::call<void>( prediction_reset_pawn, pawn_guard );
				memory::call_vfunc<void>( movement_services, 48 );  // CleanupContext
				break;
			}
			// a4 is the engine's "replay" flag (RunCommand 0x180a726c0 passes
			// IsReplay && vfunc49; vfunc49 is true in normal play): with 1 the
			// tick gets frametime 0 (setup_move 0x180a535b0: start = tick - (a4^1))
			// and nothing moves. A speculative tick always advances.
			(void)fb_seedsync;
			memory::call<void>( prediction_setup_move, move_data, cmd_ptr, next_tick, 0 );
			memory::call_vfunc<void>( movement_services, 39, cmd_ptr, move_data );  // SetupMove
			memory::write<std::uintptr_t>( movement_services + 408, 0 );
			memory::call<void>( prediction_process_movement, movement_services, cmd_ptr, move_data, 1 );
			memory::call<void>( prediction_finish_move, movement_services, cmd_ptr, move_data, 1 );
			memory::write( addresses::globals::simulation_player, 0ull );
			memory::call<void>( prediction_set_state, pred_state, std::uint8_t( 0 ) );
			memory::call<void>( prediction_reset_pawn, pawn_guard );
			memory::call_vfunc<void>( movement_services, 48 );  // CleanupContext
			// PostThink (v43) is not run between simulated ticks: carry what it
			// would leave for the next one - the step validator accumulates from
			// m_vecLastMovementImpulses (client 0x180A77E10). Restored by the guard.
			if ( impulses_offset > 0 )
			{
				memory::write<math::vector3>( movement_services + impulses_offset, math::vector3{ in.forward, in.left, 0.f } );
			}

			chain_tick out{};
			out.origin = memory::read<math::vector3>( game_scene_node + origin_offset );
			out.velocity = memory::read<math::vector3>( local.pawn + velocity_offset );
			out.flags = memory::read<std::uint32_t>( local.pawn + flags_offset );
			out.ducked = ducked_offset > 0 && memory::read<bool>( movement_services + ducked_offset );
			out.duck_amount = duck_amount_offset > 0 ? memory::read<float>( movement_services + duck_amount_offset ) : 0.f;
			if ( !observe( c, i, out ) )
			{
				break;
			}
		}
		}

		guard.restore( );
		return run_candidates;
	}

} // namespace systems
