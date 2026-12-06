// Gatilho do motor pro object snow. Visao geral em ../scene_layers.hpp; RE em
// C:\Users\mahir\ida_work\cs2_20261007\translucent_hook.md.
#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>
#include <core/features/world/scene_layers.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/features/esp/glow_outline.hpp>
#include <core/features/world/smoke_alpha.hpp>
#include <core/features/world/flash_color.hpp>
#include "scene_layers_walk.hpp"
#include "postfx/postfx_depth.hpp"

namespace features::world::scene_layers {

    namespace {

        constexpr int k_queue_slot{ 142 };              // IRenderContext::QueueRenderThreadCallback
        constexpr std::uintptr_t k_view_name{ 0x3C28 }; // CSceneView vfunc 0 = return this+0x3C28 (so validacao)

        // Objeto do callback: o interpretador faz obj->vtable[0](obj) e NAO solta
        // nada (dono = quem gravou). Estatico: vive o tempo do modulo.
        struct render_cb
        {
            const void* const* vtable;
        };
        void __fastcall cb_exec( render_cb* self );
        const void* const g_cb_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_exec ) };
        render_cb g_cb{ g_cb_vtable };

        // Shader sky: inicio (gravado na layer de ceu, antes dos draws dela) e
        // fim (gravado nas layers seguintes da mesma view) da janela do ceu.
        void __fastcall cb_sky_begin_exec( render_cb* self );
        void __fastcall cb_sky_end_exec( render_cb* self );
        const void* const g_cb_sky_begin_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_sky_begin_exec ) };
        const void* const g_cb_sky_end_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_sky_end_exec ) };
        render_cb g_cb_sky_begin{ g_cb_sky_begin_vtable };
        render_cb g_cb_sky_end{ g_cb_sky_end_vtable };

        // Glow outline: um callback por tipo de layer do glow (janela de captura /
        // troca de PS em esp/glow_outline).
        template <features::esp::glow_outline::layer_kind K>
        void __fastcall cb_glow_exec( render_cb* self );
        template <features::esp::glow_outline::layer_kind K>
        struct glow_cb
        {
            static inline const void* const vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_glow_exec<K> ) };
            static inline render_cb cb{ vtable };
        };

        // Smoke transparency: abre na "MboitFinalPass", fecha em qualquer outra
        // layer da view principal (world/smoke_alpha).
        void __fastcall cb_smoke_open_exec( render_cb* self );
        void __fastcall cb_smoke_close_exec( render_cb* self );
        const void* const g_cb_smoke_open_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_smoke_open_exec ) };
        const void* const g_cb_smoke_close_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_smoke_close_exec ) };
        render_cb g_cb_smoke_open{ g_cb_smoke_open_vtable };
        render_cb g_cb_smoke_close{ g_cb_smoke_close_vtable };

        // Flash color: abre na "FlashbangOverlay", fecha em qualquer outra layer
        // da view principal (world/flash_color).
        void __fastcall cb_flash_open_exec( render_cb* self );
        void __fastcall cb_flash_close_exec( render_cb* self );
        const void* const g_cb_flash_open_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_flash_open_exec ) };
        const void* const g_cb_flash_close_vtable[ 1 ]{ reinterpret_cast< const void* >( &cb_flash_close_exec ) };
        render_cb g_cb_flash_open{ g_cb_flash_open_vtable };
        render_cb g_cb_flash_close{ g_cb_flash_close_vtable };

        using queue_fn = void( __fastcall* )( std::uintptr_t ctx, render_cb* cb );

        std::uintptr_t g_queue{};                       // vfunc 142 (resolvido no init)
        std::uintptr_t g_sw_vtable{};                   // CRenderContextDx11_SoftwareCommandLists
        std::uintptr_t g_ctx_offset{ 0x20 };            // batch -> IRenderContext* (lido do codigo)
        walk::layout g_layout{};

        std::atomic<bool> g_installed{};                // checagens estaticas ok
        std::atomic<bool> g_layout_ok{};                // lista validada no Present
        std::atomic<bool> g_want{};                     // object snow ligado
        std::atomic<bool> g_want_sky{};                 // shader sky ligado (layers de ceu)
        std::atomic<bool> g_want_glow{};                // glow outline ligado (layers do glow)
        std::atomic<bool> g_want_smoke{};               // smoke transparency ligado (MboitFinalPass)
        std::atomic<bool> g_want_flash{};               // flash color ligado (FlashbangOverlay)
        std::atomic<std::uintptr_t> g_seen_sky_view{};  // ultima Csgo3DSkyboxView (diagnostico)
        std::atomic<unsigned> g_sky_queued{};           // inicios de janela gravados
        std::atomic<unsigned> g_sky_executed{};         // inicios executados (render thread)
        std::atomic<bool> g_disabled{};                 // shutdown
        std::atomic<std::uintptr_t> g_seen_view{};      // ultima view "Player 0" vista no Begin
        std::atomic<unsigned> g_queued{};               // callbacks gravados (job threads)
        std::atomic<unsigned> g_deferred{};             // contexto nao-software visto
        std::atomic<unsigned> g_executed{};             // callbacks executados (render thread)
        std::atomic<unsigned> g_presents{};

        const char* g_install_status{ "not installed" };
        unsigned g_validate_failures{};
        bool g_list_logged{};
        bool g_sky_list_logged{};
        unsigned g_last_sky_queued{};
        unsigned g_sky_quiet{};
        unsigned g_last_queued{}, g_last_deferred{};

        // Render thread (reproducao da display list). Nada de SEH aqui.
        void __fastcall cb_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            g_executed.fetch_add( 1, std::memory_order_relaxed );
            (void) postfx_depth::object_snow_engine_point( );
        }

        void __fastcall cb_sky_begin_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            g_sky_executed.fetch_add( 1, std::memory_order_relaxed );
            sky_shader::on_sky_layer_begin( );
        }

        void __fastcall cb_sky_end_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            sky_shader::on_sky_layer_end( );
        }

        template <features::esp::glow_outline::layer_kind K>
        void __fastcall cb_glow_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            features::esp::glow_outline::on_layer( K );
        }

        void __fastcall cb_smoke_open_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            smoke_alpha::on_layer( true );
        }

        void __fastcall cb_smoke_close_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            smoke_alpha::on_layer( false );
        }

        void __fastcall cb_flash_open_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            flash_color::on_layer( true );
        }

        void __fastcall cb_flash_close_exec( render_cb* )
        {
            if ( g_disabled.load( std::memory_order_relaxed ) ) return;
            flash_color::on_layer( false );
        }

        // Diagnostico 1x: lista de layers de uma view qualquer (thread do Present, SEH).
        void log_layer_list( std::uintptr_t view, const char* label )
        {
            const auto base = memory::safe_read<std::uintptr_t>( view + g_layout.list_base );
            const auto head = memory::safe_read<std::uint16_t>( view + g_layout.list_head );
            const auto count = memory::safe_read<std::uint16_t>( view + g_layout.list_count );
            if ( !base || !head || !count || !*base || !*count || *count > 512 ) return;
            diag::writef( diag::level::info, "[layers] view \"%s\": %u layers", label, static_cast< unsigned >( *count ) );
            auto idx = *head;
            for ( int i = 0; idx != 0xFFFF && i <= *count && i < 512 && idx < 4096; ++i )
            {
                const auto e = *base + g_layout.elem_size * idx;
                const auto layer = memory::safe_read<std::uintptr_t>( e );
                const auto next = memory::safe_read<std::uint16_t>( e + g_layout.elem_next );
                if ( !layer || !*layer || !next ) return;
                char name[ 64 ]{};
                if ( !memory::safe_string( reinterpret_cast< const char* >( *layer + g_layout.layer_name ), name, sizeof( name ) ) ) return;
                diag::writef( diag::level::info, "[layers]  %3d %s%s", i, name, walk::is_sky_layer( name ) ? "  <== sky" : "" );
                idx = *next;
            }
        }

        // Thread do Present: valida o layout da lista da view com leitura segura.
        bool validate_layout( std::uintptr_t view )
        {
            char vname[ 16 ]{};
            if ( !memory::safe_string( reinterpret_cast< const char* >( view + k_view_name ), vname, sizeof( vname ) ) ) return false;
            if ( std::strcmp( vname, "Player 0" ) != 0 ) return false;
            const auto mem = memory::safe_read<std::uint32_t>( view + g_layout.list_mem );
            const auto base = memory::safe_read<std::uintptr_t>( view + g_layout.list_base );
            const auto head = memory::safe_read<std::uint16_t>( view + g_layout.list_head );
            const auto count = memory::safe_read<std::uint16_t>( view + g_layout.list_count );
            if ( !mem || !base || !head || !count ) return false;
            if ( !( *mem & 0x7FFFFFFFu ) || !*base || !*count || *count > 512 ) return false;

            struct entry { char name[ 48 ]; std::uint32_t type; std::uint64_t flags; };
            static entry entries[ 512 ];   // so a thread do Present usa
            int walked = 0;
            int anchor = -1;
            auto idx = *head;
            for ( int guard = 0; idx != 0xFFFF && guard <= *count && guard < 512; ++guard )
            {
                if ( idx >= 4096 ) return false;
                const auto e = *base + g_layout.elem_size * idx;
                const auto layer = memory::safe_read<std::uintptr_t>( e );
                const auto next = memory::safe_read<std::uint16_t>( e + g_layout.elem_next );
                if ( !layer || !*layer || !next ) return false;
                char name[ 64 ]{};
                if ( !memory::safe_string( reinterpret_cast< const char* >( *layer + g_layout.layer_name ), name, sizeof( name ) ) ) return false;
                const auto type = memory::safe_read<std::uint32_t>( *layer + g_layout.layer_type );
                const auto flags = memory::safe_read<std::uint64_t>( *layer + g_layout.layer_flags );
                if ( !type || !flags || *type > 16 ) return false;
                auto& out = entries[ walked ];
                _snprintf_s( out.name, sizeof( out.name ), _TRUNCATE, "%s", name );
                out.type = *type;
                out.flags = *flags;
                if ( anchor < 0 && walk::is_anchor( name ) ) anchor = walked;
                ++walked;
                idx = *next;
            }
            const bool ok = walked == *count && anchor >= 0;
            if ( !g_list_logged && walked > 0 )
            {
                // Diagnostico 1x: a lista real da view principal (confirma a ancora).
                g_list_logged = true;
                diag::writef( diag::level::info, "[layers] view \"Player 0\": %d layers (count %u) anchor=%s (index %d) layout=%s",
                              walked, static_cast< unsigned >( *count ), anchor >= 0 ? entries[ anchor ].name : "none", anchor, ok ? "ok" : "INVALID" );
                for ( int i = 0; i < walked; ++i )
                    diag::writef( diag::level::info, "[layers]  %3d %-44s type=%u flags=0x%llx%s%s", i, entries[ i ].name, entries[ i ].type,
                                  static_cast< unsigned long long >( entries[ i ].flags ), i == anchor ? "  <== anchor" : "",
                                  walk::is_sky_layer( entries[ i ].name ) ? "  <== sky" : "" );
            }
            return ok;
        }

    } // namespace

    bool install( std::uintptr_t begin )
    {
        g_installed.store( false );
        if ( !begin ) { g_install_status = "begin hook missing"; return false; }

        // Offsets lidos do proprio codigo do Begin (patterns de sanidade do RE).
        constexpr std::uint8_t k_name_site[ ]{ 0x49, 0x8B, 0x07, 0x49, 0x8B, 0xCF, 0xFF, 0x10, 0x48, 0x8D, 0x8F };
        constexpr std::uint8_t k_ctx_site[ ]{ 0x41, 0xFF, 0xD5, 0x48, 0x89, 0x43 };
        std::uint8_t code[ sizeof( k_name_site ) ]{};
        for ( std::size_t i = 0; i < sizeof( code ); ++i )
        {
            const auto b = memory::safe_read<std::uint8_t>( begin + 0x12F + i );
            if ( !b ) { g_install_status = "begin unreadable"; return false; }
            code[ i ] = *b;
        }
        if ( std::memcmp( code, k_name_site, sizeof( k_name_site ) ) != 0 ) { g_install_status = "layer name site changed"; return false; }
        const auto name_off = memory::safe_read<std::int32_t>( begin + 0x13A );
        for ( std::size_t i = 0; i < sizeof( k_ctx_site ); ++i )
        {
            const auto b = memory::safe_read<std::uint8_t>( begin + 0x15B + i );
            if ( !b || *b != k_ctx_site[ i ] ) { g_install_status = "batch ctx site changed"; return false; }
        }
        const auto ctx_off = memory::safe_read<std::uint8_t>( begin + 0x161 );
        if ( !name_off || *name_off < 0x100 || *name_off > 0x2000 || !ctx_off || *ctx_off < 0x8 || *ctx_off > 0x80 )
        {
            g_install_status = "offsets out of range";
            return false;
        }
        g_layout.layer_name = static_cast< std::uintptr_t >( *name_off );
        g_ctx_offset = *ctx_off;

        g_queue = PATTERN( patterns::render_queue_callback );
        if ( !g_queue ) { g_install_status = "queue callback pattern"; return false; }
        g_sw_vtable = memory::find_vtable_by_rtti( addresses::modules::render_system_dx11, "CRenderContextDx11_SoftwareCommandLists" );
        if ( !g_sw_vtable ) { g_install_status = "software ctx vtable"; return false; }
        const auto slot = memory::safe_read<std::uintptr_t>( g_sw_vtable + k_queue_slot * sizeof( std::uintptr_t ) );
        if ( !slot || *slot != g_queue ) { g_install_status = "vfunc 142 mismatch"; return false; }

        g_install_status = "installed";
        g_installed.store( true );
        diag::writef( diag::level::info, "[layers] engine trigger installed: layer name +0x%llx, batch ctx +0x%llx, queue cb ok",
                      static_cast< unsigned long long >( g_layout.layer_name ), static_cast< unsigned long long >( g_ctx_offset ) );
        return true;
    }

    // THREAD DE JOB. Sem SEH, sem alocacao, sem lock, sem log.
    void on_layer_begin( std::uintptr_t batch, std::uintptr_t view, std::uintptr_t layer )
    {
        const bool snow = g_want.load( std::memory_order_relaxed );
        const bool sky = g_want_sky.load( std::memory_order_relaxed );
        const bool glow = g_want_glow.load( std::memory_order_relaxed );
        const bool smoke = g_want_smoke.load( std::memory_order_relaxed );
        const bool flash = g_want_flash.load( std::memory_order_relaxed );
        if ( !g_installed.load( std::memory_order_relaxed ) || ( !snow && !sky && !glow && !smoke && !flash )
             || g_disabled.load( std::memory_order_relaxed ) || !batch || !view || !layer )
            return;
        using name_fn = const char*( __fastcall* )( std::uintptr_t );
        const auto view_vt = *reinterpret_cast< name_fn* const* >( view );
        const char* vname = view_vt ? view_vt[ 0 ]( view ) : nullptr;      // o proprio Begin chama isto
        if ( !vname ) return;
        const bool main = walk::name_eq( vname, "Player 0" );
        // Ceu: view principal + 3D skybox (mesma camera girada; o ceu 2D de mapa
        // com 3D skybox sai na layer "Sky" dela, atras dos predios).
        const bool sky_view = sky && ( main || walk::name_eq( vname, "Csgo3DSkyboxView" ) );
        // Flash: a FlashbangOverlay e' aceita em qualquer view (o hook de 10-14
        // so olhava a "Player 0" e nunca viu a layer em jogo).
        const bool flash_layer = flash && flash_color::is_overlay_layer( reinterpret_cast< const char* >( layer + g_layout.layer_name ) );
        if ( !main && !sky_view && !flash_layer ) return;
        if ( main ) g_seen_view.store( view, std::memory_order_relaxed );
        else if ( sky_view ) g_seen_sky_view.store( view, std::memory_order_relaxed );
        if ( !g_layout_ok.load( std::memory_order_relaxed ) ) return;

        const auto ctx = *reinterpret_cast< const std::uintptr_t* >( batch + g_ctx_offset );
        if ( !ctx ) return;
        if ( *reinterpret_cast< const std::uintptr_t* >( ctx ) != g_sw_vtable )
        {
            // r_dx11_software_cmd_lists 0: draws vao num ID3D11CommandList executado
            // ANTES do stream; o callback rodaria depois da layer inteira.
            g_deferred.fetch_add( 1, std::memory_order_relaxed );
            return;
        }
        if ( glow && main )
        {
            namespace go = features::esp::glow_outline;
            render_cb* cb{};
            switch ( go::classify_layer( reinterpret_cast< const char* >( layer + g_layout.layer_name ) ) )
            {
            case go::layer_kind::solid: cb = &glow_cb<go::layer_kind::solid>::cb; break;
            case go::layer_kind::blur_y: cb = &glow_cb<go::layer_kind::blur_y>::cb; break;
            case go::layer_kind::compose: cb = &glow_cb<go::layer_kind::compose>::cb; break;
            case go::layer_kind::other: cb = &glow_cb<go::layer_kind::other>::cb; break;
            default: break;
            }
            if ( cb ) reinterpret_cast< queue_fn >( g_queue )( ctx, cb );
        }
        if ( smoke && main )
        {
            const bool final_pass = smoke_alpha::is_final_layer( reinterpret_cast< const char* >( layer + g_layout.layer_name ) );
            reinterpret_cast< queue_fn >( g_queue )( ctx, final_pass ? &g_cb_smoke_open : &g_cb_smoke_close );
        }
        if ( flash_layer )
        {
            flash_color::note_layer_view( main );
            reinterpret_cast< queue_fn >( g_queue )( ctx, &g_cb_flash_open );
        }
        else if ( flash && main )
            reinterpret_cast< queue_fn >( g_queue )( ctx, &g_cb_flash_close );
        // Neve antes do inicio da janela do ceu: o draw do pass dela nunca cai
        // dentro da troca de PS.
        if ( snow && main && walk::classify( view, layer, g_layout ) > 0 )
        {
            reinterpret_cast< queue_fn >( g_queue )( ctx, &g_cb );
            g_queued.fetch_add( 1, std::memory_order_relaxed );
        }
        if ( sky_view )
        {
            const int s = walk::classify_sky( view, layer, g_layout );
            if ( s == 2 )
            {
                reinterpret_cast< queue_fn >( g_queue )( ctx, &g_cb_sky_begin );
                g_sky_queued.fetch_add( 1, std::memory_order_relaxed );
            }
            else
            {
                // Toda layer que nao e' ceu fecha a janela (nao so as depois do
                // ceu na mesma view): sem layer gravada depois do ceu (olhando
                // pro pe) a janela do 3D skybox vazava pra view principal.
                reinterpret_cast< queue_fn >( g_queue )( ctx, &g_cb_sky_end );
            }
        }
    }

    void on_present( )
    {
        g_presents.fetch_add( 1, std::memory_order_relaxed );
        const bool want = postfx_depth::object_snow_wanted( );
        const bool want_sky = sky_shader::wants_layer_hooks( );
        const bool want_glow = esp::glow_outline::wants_layer_hooks( );
        const bool want_smoke = smoke_alpha::wants_layer_hooks( );
        const bool want_flash = flash_color::wants_layer_hooks( );
        if ( !g_installed.load( std::memory_order_relaxed ) )
        {
            g_want.store( false, std::memory_order_relaxed );
            g_want_sky.store( false, std::memory_order_relaxed );
            g_want_glow.store( false, std::memory_order_relaxed );
            g_want_smoke.store( false, std::memory_order_relaxed );
            g_want_flash.store( false, std::memory_order_relaxed );
            postfx_depth::set_engine_trigger_status( g_install_status );
            return;
        }
        if ( !g_layout_ok.load( std::memory_order_relaxed ) )
        {
            const auto view = g_seen_view.load( std::memory_order_relaxed );
            if ( view && g_validate_failures < 600 )
            {
                if ( validate_layout( view ) ) g_layout_ok.store( true, std::memory_order_relaxed );
                else if ( ++g_validate_failures == 600 )
                    diag::writef( diag::level::warning, "[layers] layer list layout never validated - engine trigger off (D3D heuristic only)" );
            }
            postfx_depth::set_engine_trigger_status( !view ? "waiting for view" : g_validate_failures >= 600 ? "layout invalid" : "validating" );
        }
        else
        {
            const auto queued = g_queued.load( std::memory_order_relaxed );
            const auto deferred = g_deferred.load( std::memory_order_relaxed );
            const bool deferred_now = deferred != g_last_deferred && queued == g_last_queued;
            postfx_depth::set_engine_trigger_status( deferred_now ? "deferred contexts" : queued != g_last_queued ? "ok" : "no anchor layer" );
            g_last_queued = queued;
            g_last_deferred = deferred;
        }
        // Flash color: cego e sem FlashbangOverlay gravada -> lista da view
        // principal com o flash ativo (1x), pra ver onde a layer foi parar.
        if ( g_layout_ok.load( std::memory_order_relaxed ) && flash_color::wants_layer_dump( ) )
        {
            const auto view = g_seen_view.load( std::memory_order_relaxed );
            if ( view ) log_layer_list( view, "Player 0 (flashed)" );
        }
        if ( g_layout_ok.load( std::memory_order_relaxed ) && want_sky )
        {
            const auto sky_view = g_seen_sky_view.load( std::memory_order_relaxed );
            if ( sky_view && !g_sky_list_logged )
            {
                g_sky_list_logged = true;
                log_layer_list( sky_view, "Csgo3DSkyboxView" );
            }
            const auto sq = g_sky_queued.load( std::memory_order_relaxed );
            g_sky_quiet = sq != g_last_sky_queued ? 0u : g_sky_quiet + 1u;
            if ( g_sky_quiet == 300 )
                diag::writef( diag::level::warning, "[layers] shader sky: no \"Sky\"/\"Skybox\" layer recorded for 300 frames (executed %u)",
                              g_sky_executed.load( std::memory_order_relaxed ) );
            g_last_sky_queued = sq;
        }
        g_want.store( want, std::memory_order_relaxed );
        g_want_sky.store( want_sky, std::memory_order_relaxed );
        g_want_glow.store( want_glow, std::memory_order_relaxed );
        g_want_smoke.store( want_smoke, std::memory_order_relaxed );
        g_want_flash.store( want_flash, std::memory_order_relaxed );
    }

    void shutdown_drain( )
    {
        g_want.store( false );
        g_want_sky.store( false );
        g_want_glow.store( false );
        g_want_smoke.store( false );
        g_want_flash.store( false );
        g_disabled.store( true );
        // Display lists ja gravadas guardam &g_cb por 1-2 frames: espera 3 Presents
        // (teto de 300 ms: o Present pode ja estar desligado).
        const auto start = g_presents.load( );
        for ( int i = 0; i < 60 && g_presents.load( ) - start < 3; ++i ) Sleep( 5 );
    }

} // namespace features::world::scene_layers
