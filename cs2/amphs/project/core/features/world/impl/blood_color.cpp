#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../blood_color.hpp"

// Blood color: ver blood_color.hpp. Assets em tools/bloodfx (build.ps1 -> bloodfx.hpp,
// servidos pelo service_read via resources/particles/embedded.hpp).

namespace features::world {

    namespace {

        hooking::mid g_mid_before{};
        hooking::mid g_mid_after{};

        using clock = std::chrono::steady_clock;
        constexpr std::uint32_t k_invalid_effect{ 0xffffffffu };

        struct tracked_effect
        {
            std::uint32_t index{ k_invalid_effect };
            std::uintptr_t manager{};
            clock::time_point born{};
        };

        // escrito no hook (FX dispatch, thread do jogo) e lido no frame stage (mesma
        // thread); atomics so por seguranca. Nada aqui e thread_local.
        std::atomic<std::uint32_t> s_loaded_sets{};   // bit 0 tint, bit 1 neon
        std::atomic<bool> s_pending{};                 // swap feito, falta o CP
        std::uintptr_t s_set_control_point{};          // resolvido no install
        std::array<tracked_effect, 16> s_recent{};
        std::size_t s_recent_next{};
        bool s_installed{};
        bool s_faulted{};
        const clock::time_point s_epoch{ clock::now( ) };

        // offsets somados ao match do pattern blood_spray_create (ver patterns.cpp)
        constexpr std::size_t k_before_offset{ 0x00 };   // mov r8, rbx ; mov rcx, rax
        constexpr std::size_t k_after_offset{ 0x15 };    // mov edx, [rsp+70h] ; lea rcx, [rbp-28h]
        constexpr std::size_t k_effect_index_rsp{ 0x70 };
        constexpr int k_color_cp{ 16 };                  // contrato com tools/bloodfx/generate.py

        // Ordem = ROOTS de tools/bloodfx/generate.py (high, med, low).
        constexpr const char* k_stock_roots[ ]{
            "particles/blood_impact/blood_impact_high.vpcf",
            "particles/blood_impact/blood_impact_med.vpcf",
            "particles/blood_impact/blood_impact_low.vpcf" };
        // [set][root]: set 0 = tint ("_t", blend normal), 1 = neon ("_n", aditivo)
        constexpr const char* k_copy_roots[ 2 ][ 3 ]{
            { "particles/embedded/bloodfx/high_t.vpcf", "particles/embedded/bloodfx/med_t.vpcf", "particles/embedded/bloodfx/low_t.vpcf" },
            { "particles/embedded/bloodfx/high_n.vpcf", "particles/embedded/bloodfx/med_n.vpcf", "particles/embedded/bloodfx/low_n.vpcf" } };

        // rainbow: a cor dos efeitos recentes segue girando enquanto o sangue existe
        constexpr float k_live_seconds{ 3.0f };

        template <typename... A>
        bool invoke( std::uintptr_t address, A... args )
        {
            if ( !address ) return false;
            __try { memory::call<void>( address, args... ); return true; }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        // 1 ok, 0 recusado pelo manager (efeito ja destruido), -1 fault (SEH)
        int set_control_point( std::uintptr_t address, std::uintptr_t manager, std::uint32_t index, int cp, const math::vector3* value )
        {
            if ( !address ) return -1;
            __try { return memory::call<bool>( address, manager, index, cp, value, 0 ) ? 1 : 0; }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return -1; }
        }

        [[nodiscard]] int selected_mode( )
        {
            using mode = settings::world::blood::mode_id;
            return std::clamp( settings::g_world.m_blood.mode.value, 0, static_cast<int>( mode::k_mode_count ) - 1 );
        }

        [[nodiscard]] int selected_set( )
        {
            return selected_mode( ) == settings::world::blood::neon ? 1 : 0;
        }

        [[nodiscard]] int stock_root( std::uintptr_t path )
        {
            char buffer[ 64 ]{};
            if ( !path || !memory::safe_string( reinterpret_cast<const char*>( path ), buffer, sizeof( buffer ) ) )
                return -1;
            for ( int i = 0; i < static_cast<int>( std::size( k_stock_roots ) ); ++i )
                if ( std::strcmp( buffer, k_stock_roots[ i ] ) == 0 )
                    return i;
            return -1;
        }

        [[nodiscard]] math::vector3 hue_to_rgb( float hue )
        {
            const auto channel = [ hue ]( float offset )
            {
                const float k = std::fmod( offset + hue * 6.0f, 6.0f );
                return 1.0f - std::clamp( std::min( k, 4.0f - k ), 0.0f, 1.0f );
            };
            return { channel( 5.0f ) * 255.0f, channel( 3.0f ) * 255.0f, channel( 1.0f ) * 255.0f };
        }

        struct path_buffer
        {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{ 0xc00000c8 };
            union { std::uintptr_t pointer; std::uint8_t data[ 0xc8 ]; } storage{};
            std::uintptr_t unknown3{}, unknown4{};
        };
    }

    void blood_color::install( )
    {
        if ( s_installed ) return;
        s_installed = true;

        // resolvido aqui (thread de init): o midhook nao pode pagar o scan do PATTERN
        s_set_control_point = PATTERN( patterns::particle_set_control_point );

        const auto base = PATTERN( patterns::blood_spray_create );
        if ( !base || !s_set_control_point )
        {
            logging::console::print( xs( "[blood color] pattern blood_spray_create/set_control_point nao encontrado (feature off)" ) );
            return;
        }

        // o "after" primeiro: sem ele o swap deixaria o sangue sem cor (CP16 = 0 = preto)
        const bool after = g_mid_after.create( reinterpret_cast<void*>( base + k_after_offset ), &on_after_create ) && g_mid_after.enable( );
        const bool before = after && g_mid_before.create( reinterpret_cast<void*>( base + k_before_offset ), &on_before_create ) && g_mid_before.enable( );
        logging::console::print( xs( "[blood color] midhooks @ {:#x} after={} before={}" ), base, after, before );
    }

    math::vector3 blood_color::current_color( )
    {
        const auto& cfg = settings::g_world.m_blood;
        using mode = settings::world::blood::mode_id;
        switch ( selected_mode( ) )
        {
        case mode::rainbow:
        {
            const float t = std::chrono::duration<float>( clock::now( ) - s_epoch ).count( );
            const float speed = std::isfinite( cfg.rainbow_speed.value ) ? std::clamp( cfg.rainbow_speed.value, 0.05f, 10.0f ) : 1.0f;
            return hue_to_rgb( std::fmod( t * speed * 0.25f, 1.0f ) );
        }
        case mode::black: return { 12.0f, 12.0f, 12.0f };
        case mode::white: return { 235.0f, 235.0f, 235.0f };
        default:
        {
            const auto c = cfg.color.value;
            return { static_cast<float>( c.r ), static_cast<float>( c.g ), static_cast<float>( c.b ) };
        }
        }
    }

    // Antes do create: troca o path (rbx -> o `mov r8, rbx` realocado le o novo).
    void __fastcall blood_color::on_before_create( hooking::mid_context& ctx )
    {
        s_pending.store( false, std::memory_order_relaxed );
        if ( !settings::g_world.m_blood.enabled.value || s_faulted ) return;
        const int set = selected_set( );
        if ( !( s_loaded_sets.load( std::memory_order_relaxed ) & ( 1u << set ) ) ) return;
        const int root = stock_root( ctx.rbx );
        if ( root < 0 ) return; // friendly (aliado) ou path desconhecido: vanilla
        ctx.rbx = reinterpret_cast<std::uint64_t>( k_copy_roots[ set ][ root ] );
        s_pending.store( true, std::memory_order_relaxed );
    }

    // Depois do create: rax = particle manager, [rsp+70h] = indice. Cor no CP16.
    void __fastcall blood_color::on_after_create( hooking::mid_context& ctx )
    {
        if ( !s_pending.exchange( false, std::memory_order_relaxed ) ) return;
        const auto manager = static_cast<std::uintptr_t>( ctx.rax );
        const auto index = memory::safe_read<std::uint32_t>( ctx.rsp + k_effect_index_rsp ).value_or( k_invalid_effect );
        if ( !manager || index == k_invalid_effect ) return;

        const auto color = current_color( );
        const int result = set_control_point( s_set_control_point, manager, index, k_color_cp, &color );
        if ( result < 0 )
        {
            // SEH pegou: desliga ate trocar de mapa (o sangue volta a ser vanilla)
            s_faulted = true;
            return;
        }
        if ( result == 0 ) return;
        s_recent[ s_recent_next ] = { index, manager, clock::now( ) };
        s_recent_next = ( s_recent_next + 1 ) % s_recent.size( );
    }

    bool blood_color::load_set( int set )
    {
        const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
        const auto load = PATTERN( patterns::resource_system_load );
        if ( !init || !load || !addresses::globals::resource_system ) return false;

        for ( const char* path : k_copy_roots[ set ] )
        {
            path_buffer buffer{};
            if ( !invoke( init, &buffer, path ) ) return false;
            buffer.unknown4 = 'fcpv';
            // filhos, materiais e texturas vem como dependencia do root
            if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) ) return false;
        }
        return true;
    }

    void blood_color::on_frame_stage( )
    {
        const auto& cfg = settings::g_world.m_blood;
        if ( !cfg.enabled.value || s_faulted || !g_mid_before.is_enabled( ) ) return;

        const auto local = systems::g_local.get( );
        const auto manager = memory::safe_read<std::uintptr_t>( addresses::globals::particle_manager ).value_or( 0 );
        if ( !local.is_valid( ) || !manager ) return;

        const int set = selected_set( );
        const auto bit = 1u << set;
        if ( !( s_loaded_sets.load( std::memory_order_relaxed ) & bit ) )
        {
            if ( !load_set( set ) )
            {
                diag::writef( diag::level::error, "[blood color] resource load failed; set=%d (feature suspended until map change)", set );
                s_faulted = true;
                return;
            }
            s_loaded_sets.fetch_or( bit, std::memory_order_relaxed );
            diag::writef( diag::level::info, "[blood color] resources loaded; set=%d", set );
        }

        if ( selected_mode( ) != settings::world::blood::rainbow ) return;
        const auto now = clock::now( );
        const auto color = current_color( );
        for ( auto& fx : s_recent )
        {
            if ( fx.index == k_invalid_effect ) continue;
            if ( fx.manager != manager || std::chrono::duration<float>( now - fx.born ).count( ) > k_live_seconds )
            {
                fx = {};
                continue;
            }
            // efeito ja destruido: o manager so recusa (indice nao e reciclado)
            const int result = set_control_point( s_set_control_point, manager, fx.index, k_color_cp, &color );
            if ( result < 0 ) { s_faulted = true; return; }
            if ( result == 0 ) fx = {};
        }
    }

    void blood_color::release( )
    {
        // resources morrem com o mapa; recarrega no proximo
        s_loaded_sets.store( 0, std::memory_order_relaxed );
        s_pending.store( false, std::memory_order_relaxed );
        s_recent.fill( {} );
        s_recent_next = 0;
        s_faulted = false;
    }

} // namespace features::world
