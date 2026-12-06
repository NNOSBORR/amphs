#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>

#include "../world.hpp"

namespace features::world {

    namespace {

        using bone_pair = std::pair<std::uint32_t, std::uint32_t>;
        namespace b = cstypes::bone_ids;

        // Capsulas da mascara: (osso a, osso b), raio em unidades do mundo.
        struct capsule { bone_pair bones; float radius; };
        constexpr std::array<capsule, kill_wave::k_segments> k_capsules{ {
            { { b::head, b::head }, 6.5f },
            { { b::head, b::neck }, 5.0f },
            { { b::neck, b::spine_4 }, 6.0f },
            { { b::spine_4, b::spine_2 }, 9.0f },
            { { b::spine_2, b::pelvis }, 8.5f },
            { { b::spine_4, b::left_shoulder }, 5.0f },
            { { b::left_shoulder, b::left_elbow }, 4.0f },
            { { b::left_elbow, b::left_hand }, 3.5f },
            { { b::spine_4, b::right_shoulder }, 5.0f },
            { { b::right_shoulder, b::right_elbow }, 4.0f },
            { { b::right_elbow, b::right_hand }, 3.5f },
            { { b::pelvis, b::left_hip }, 6.0f },
            { { b::left_hip, b::left_knee }, 5.0f },
            { { b::left_knee, b::left_foot }, 4.0f },
            { { b::right_hip, b::right_knee }, 5.0f },
            { { b::right_knee, b::right_foot }, 4.0f },
        } };

        struct bone_record
        {
            math::vector3 position{};
            float scale{};
            float rotation[ 4 ]{};
        };
        static_assert( sizeof( bone_record ) == 32 );

        [[nodiscard]] bool is_zero( const math::vector3& v )
        {
            return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
        }

        [[nodiscard]] float duration_seconds( )
        {
            const auto value = settings::g_world.m_scene.kill_shockwave_duration.value;
            return std::isfinite( value ) ? std::clamp( value, 0.2f, 2.0f ) : 0.6f;
        }

    } // namespace

    // Mesma leitura do systems::bones, mas so com safe_read: o pawn morto
    // pode virar ragdoll/ser reciclado no meio da janela do efeito.
    bool kill_wave::read_bones( std::uintptr_t pawn, std::array<math::vector3, 27>& out )
    {
        if ( !pawn ) return false;
        const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
        if ( !node || !*node ) return false;
        const auto model_state = *node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
        const auto cache = memory::safe_read<std::uintptr_t>( model_state + 0x80 );
        const auto count = memory::safe_read<int>( model_state + 0x8c );
        if ( !cache || !*cache || !count || *count <= 0 || *count > 512 ) return false;

        auto any{ false };
        for ( std::uint32_t id = 0; id < out.size( ); ++id )
        {
            out[ id ] = {};
            if ( static_cast< int >( id ) >= *count ) continue;
            const auto bone = memory::safe_read<bone_record>( *cache + id * sizeof( bone_record ) );
            if ( !bone || !std::isfinite( bone->position.x ) || !std::isfinite( bone->position.y ) || !std::isfinite( bone->position.z ) )
                continue;
            out[ id ] = bone->position;
            any = any || !is_zero( bone->position );
        }
        return any;
    }

    void kill_wave::trigger( std::uintptr_t victim_pawn )
    {
        std::array<math::vector3, 27> bones{};
        const auto has_bones = read_bones( victim_pawn, bones );

        // Centro da onda: peito pelo osso; sem ossos (pawn ja virando ragdoll
        // no evento), cai pra origem do pawn + altura do peito. Sem centro o
        // passe so fazia o cinza — era o "so escurece a tela".
        auto center = has_bones && !is_zero( bones[ b::spine_2 ] ) ? bones[ b::spine_2 ] : math::vector3{};
        if ( is_zero( center ) && victim_pawn )
        {
            const auto node = memory::safe_read<std::uintptr_t>( victim_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
            if ( node && *node )
            {
                const auto origin = memory::safe_read<math::vector3>( *node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
                if ( origin && std::isfinite( origin->x ) && std::isfinite( origin->y ) && std::isfinite( origin->z ) && !is_zero( *origin ) )
                    center = *origin + math::vector3{ 0.0f, 0.0f, 40.0f };
            }
        }
        diag::writef( diag::level::info, "[kill wave] trigger pawn=%llx bones=%d center=(%.0f %.0f %.0f)",
                      static_cast< unsigned long long >( victim_pawn ), has_bones ? 1 : 0, center.x, center.y, center.z );

        const std::lock_guard lock{ this->m_mutex };
        this->m_pawn = has_bones ? victim_pawn : 0;
        this->m_bones = bones;
        this->m_has_bones = has_bones;
        this->m_center = center;
        this->m_center_valid = !is_zero( center );
        this->m_start = std::chrono::steady_clock::now( );
        this->m_active = true;
    }

    void kill_wave::preview( )
    {
        // Botao "test" do menu: onda saindo de 220 u na frente da camera, sem mascara.
        const auto origin = systems::g_view.origin( );
        const auto angles = systems::g_view.angles( );
        const auto pitch = angles.x * std::numbers::pi_v<float> / 180.0f;
        const auto yaw = angles.y * std::numbers::pi_v<float> / 180.0f;
        const math::vector3 forward{ std::cos( pitch ) * std::cos( yaw ), std::cos( pitch ) * std::sin( yaw ), -std::sin( pitch ) };

        const std::lock_guard lock{ this->m_mutex };
        this->m_pawn = 0;
        this->m_has_bones = false;
        this->m_center = origin + forward * 220.0f;
        this->m_center_valid = systems::g_view.has_camera( );
        this->m_start = std::chrono::steady_clock::now( );
        this->m_active = true;
    }

    void kill_wave::on_frame_stage( )
    {
        std::uintptr_t pawn{};
        {
            const std::lock_guard lock{ this->m_mutex };
            if ( !this->m_active ) return;
            const auto elapsed = std::chrono::duration<float>( std::chrono::steady_clock::now( ) - this->m_start ).count( );
            if ( elapsed > duration_seconds( ) + 0.1f )
            {
                this->m_active = false;
                this->m_pawn = 0;
                return;
            }
            pawn = this->m_pawn;
        }
        if ( !pawn ) return;

        // Segue o ragdoll caindo; se a leitura falhar, fica a ultima pose.
        std::array<math::vector3, 27> bones{};
        if ( !read_bones( pawn, bones ) ) return;
        const std::lock_guard lock{ this->m_mutex };
        if ( this->m_pawn != pawn ) return;
        this->m_bones = bones;
    }

    void kill_wave::on_level_shutdown( )
    {
        const std::lock_guard lock{ this->m_mutex };
        this->m_active = false;
        this->m_pawn = 0;
        this->m_has_bones = false;
    }

    kill_wave::snapshot kill_wave::get( ) const
    {
        snapshot result{};
        const std::lock_guard lock{ this->m_mutex };
        if ( !this->m_active ) return result;

        const auto elapsed = std::chrono::duration<float>( std::chrono::steady_clock::now( ) - this->m_start ).count( );
        const auto duration = duration_seconds( );
        if ( elapsed < 0.0f || elapsed > duration ) return result;

        result.active = true;
        result.progress = elapsed / duration;
        result.center = this->m_center;
        result.center_valid = this->m_center_valid;
        if ( this->m_has_bones )
        {
            for ( std::size_t i = 0; i < k_capsules.size( ); ++i )
            {
                const auto& cap = k_capsules[ i ];
                const auto& a = this->m_bones[ cap.bones.first ];
                const auto& c = this->m_bones[ cap.bones.second ];
                if ( is_zero( a ) || is_zero( c ) ) continue;
                result.segments[ result.segment_count++ ] = { a, c, cap.radius };
            }
            // O ragdoll anda: o centro da onda fica onde ele morreu, a mascara segue.
        }
        return result;
    }

} // namespace features::world
