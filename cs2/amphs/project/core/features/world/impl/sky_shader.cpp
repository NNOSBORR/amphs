// Shader sky: render (compilacao, cubemap, troca do PS no draw do ceu do motor,
// caminho de tela). Visao geral em ../sky_shader.hpp.
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/features/misc/performance.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/features/world/shader_materials_table.hpp>
#include <core/features/world/ghost_weapon_bounds.hpp>
#include <core/features/esp/aura.hpp>
#include <utilities/cstypes.hpp>
#include "postfx/postfx_depth.hpp"
#include <core/features/features.hpp>
#include "postfx/sky_embedded.inc"
#include "postfx/postfx_vs.inc"
#include "postfx/postfx_ps_sky_cube.inc"
#include "postfx/postfx_ps_sky_composite.inc"

#include <d3dcompiler.h>
#include <condition_variable>
#include <thread>

namespace features::world::sky_shader {

    namespace {
        // Draws trocados por janela do ceu (malha do ceu + sprites de sol/lua).
        constexpr unsigned k_max_window_draws{ 8 };

        // Espelho exato do cbuffer AmphsSkyCB (impl/postfx/sky_common.hlsli).
        struct sky_constants
        {
            float param[ 8 ];
            float primary[ 4 ];
            float secondary[ 4 ];
            float frame[ 4 ];      // x,y resolucao de detalhe, z 1/res, w quadro
            float sky[ 4 ];        // x tempo, y brilho, z mascara por profundidade, w ceu a partir de
            float vp[ 4 ];         // xy canto do viewport, zw 1/tamanho
            float ray_c[ 4 ];
            float ray_x[ 4 ];
            float ray_y[ 4 ];
            float rot0[ 4 ];
            float rot1[ 4 ];
            float rot2[ 4 ];
            float face[ 4 ];       // x face, y 1/lado
            // live sky (campos documentados no sky_common.hlsli)
            float live_base[ 4 ];
            float live_top[ 4 ];
            float live_bottom[ 4 ];
            float live_cloud[ 4 ];
            float live_cloud_col[ 4 ];
            float live_cloud2[ 4 ];
            float live_storm[ 4 ];
            float live_misc[ 4 ];
            float live_orb[ 4 ];
            float live_orb_col[ 4 ];
            float live_orb2[ 4 ];
            float live_aurora[ 4 ];
            float live_aurora_a[ 4 ];
            float live_aurora_b[ 4 ];
            float live_fx[ 4 ];
            float live_fx_col[ 4 ];
        };
        static_assert( sizeof( sky_constants ) == 30 * 16 );

        struct composite_constants
        {
            float exposure, pad0, pad1, pad2;
        };

        template <class T>
        void safe_release( T*& p )
        {
            if ( p ) { p->Release( ); p = nullptr; }
        }

        std::uint64_t fnv64( const void* data, std::size_t size, std::uint64_t h = 1469598103934665603ull )
        {
            const auto* b = static_cast< const std::uint8_t* >( data );
            for ( std::size_t i = 0; i < size; ++i ) { h ^= b[ i ]; h *= 1099511628211ull; }
            return h;
        }

        // ── compilacao (thread propria) ──────────────────────────────────────

        using d3d_compile_fn = decltype( &D3DCompile );
        constexpr char k_cache_tag[ ]{ "amphs-sky-1" };
        constexpr UINT k_compile_flags{ D3DCOMPILE_OPTIMIZATION_LEVEL3 };

        struct compile_job
        {
            std::uint64_t key{};
            std::string source;
            std::string name;
            std::string entry;
            std::string target;
            std::wstring cache_dir;
        };

        struct compile_result
        {
            std::uint64_t key{};
            std::vector<std::uint8_t> code;
            std::string error;
            double seconds{};
            bool from_cache{};
        };

        struct worker_state
        {
            std::mutex mtx;
            std::condition_variable cv;
            std::deque<compile_job> jobs;
            std::vector<compile_result> done;
            std::thread thread;
            bool stop{};
            HMODULE dll{};
            d3d_compile_fn compile{};
        } g_worker{};

        bool read_binary( const std::wstring& path, std::vector<std::uint8_t>& out )
        {
            const HANDLE f = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( f == INVALID_HANDLE_VALUE ) return false;
            LARGE_INTEGER size{};
            bool ok = GetFileSizeEx( f, &size ) && size.QuadPart > 0 && size.QuadPart < 32 * 1024 * 1024;
            if ( ok )
            {
                out.resize( static_cast< std::size_t >( size.QuadPart ) );
                DWORD got{};
                ok = ReadFile( f, out.data( ), static_cast< DWORD >( out.size( ) ), &got, nullptr ) && got == out.size( );
            }
            CloseHandle( f );
            return ok;
        }

        void write_binary( const std::wstring& path, const void* data, std::size_t size )
        {
            // Escreve num .tmp e renomeia: cache meio escrito nunca e' lido.
            const std::wstring tmp = path + L".tmp";
            const HANDLE f = CreateFileW( tmp.c_str( ), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( f == INVALID_HANDLE_VALUE ) return;
            DWORD put{};
            const bool ok = WriteFile( f, data, static_cast< DWORD >( size ), &put, nullptr ) && put == size;
            CloseHandle( f );
            if ( !ok || !MoveFileExW( tmp.c_str( ), path.c_str( ), MOVEFILE_REPLACE_EXISTING ) ) DeleteFileW( tmp.c_str( ) );
        }

        std::wstring cache_path( const std::wstring& dir, std::uint64_t key )
        {
            wchar_t name[ 32 ]{};
            swprintf_s( name, L"%016llx.cso", static_cast< unsigned long long >( key ) );
            return dir + L"\\" + name;
        }

        void worker_main( )
        {
            for ( ;; )
            {
                compile_job job{};
                {
                    std::unique_lock lock( g_worker.mtx );
                    g_worker.cv.wait( lock, [ ] { return g_worker.stop || !g_worker.jobs.empty( ); } );
                    if ( g_worker.stop ) return;
                    job = std::move( g_worker.jobs.front( ) );
                    g_worker.jobs.pop_front( );
                }
                compile_result r{};
                r.key = job.key;
                const auto t0 = std::chrono::steady_clock::now( );
                const std::wstring cached = job.cache_dir.empty( ) ? std::wstring{} : cache_path( job.cache_dir, job.key );
                if ( !cached.empty( ) && read_binary( cached, r.code ) )
                {
                    r.from_cache = true;
                }
                else
                {
                    r.code.clear( );
                    if ( !g_worker.compile )
                    {
                        // 2026-10-12: so GetModuleHandle (sem LoadLibrary). CS2 sempre carrega
                        // d3dcompiler_47 ao subir o renderer; se por milagre nao estiver, a
                        // feature cai no erro abaixo em vez de puxar o modulo e deixar o
                        // simbolo LoadLibraryW no PE import da DLL.
                        if ( !g_worker.dll ) g_worker.dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
                        if ( g_worker.dll ) g_worker.compile = reinterpret_cast< d3d_compile_fn >( manual_resolver::get_proc( g_worker.dll, "D3DCompile" ) );
                    }
                    if ( !g_worker.compile )
                    {
                        r.error = "d3dcompiler_47.dll / D3DCompile not available";
                    }
                    else
                    {
                        ID3DBlob* code{};
                        ID3DBlob* errors{};
                        const HRESULT hr = g_worker.compile( job.source.data( ), job.source.size( ), job.name.c_str( ), nullptr, nullptr,
                                                             job.entry.c_str( ), job.target.c_str( ), k_compile_flags, 0, &code, &errors );
                        if ( SUCCEEDED( hr ) && code && code->GetBufferSize( ) )
                        {
                            const auto* p = static_cast< const std::uint8_t* >( code->GetBufferPointer( ) );
                            r.code.assign( p, p + code->GetBufferSize( ) );
                            if ( !cached.empty( ) ) write_binary( cached, r.code.data( ), r.code.size( ) );
                        }
                        else
                        {
                            if ( errors && errors->GetBufferSize( ) )
                                r.error.assign( static_cast< const char* >( errors->GetBufferPointer( ) ), errors->GetBufferSize( ) );
                            while ( !r.error.empty( ) && ( r.error.back( ) == '\0' || r.error.back( ) == '\n' || r.error.back( ) == '\r' ) ) r.error.pop_back( );
                            if ( r.error.empty( ) )
                            {
                                char buf[ 48 ]{};
                                std::snprintf( buf, sizeof( buf ), "D3DCompile failed (hr 0x%08lx)", static_cast< unsigned long >( hr ) );
                                r.error = buf;
                            }
                        }
                        safe_release( code );
                        safe_release( errors );
                    }
                }
                r.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now( ) - t0 ).count( );
                std::scoped_lock lock( g_worker.mtx );
                g_worker.done.push_back( std::move( r ) );
            }
        }

        void submit( compile_job&& job )
        {
            std::scoped_lock lock( g_worker.mtx );
            if ( !g_worker.thread.joinable( ) ) g_worker.thread = std::thread( worker_main );
            g_worker.jobs.push_back( std::move( job ) );
            g_worker.cv.notify_one( );
        }

        bool take_result( std::uint64_t key, compile_result& out )
        {
            std::scoped_lock lock( g_worker.mtx );
            for ( auto it = g_worker.done.begin( ); it != g_worker.done.end( ); ++it )
            {
                if ( it->key != key ) continue;
                out = std::move( *it );
                g_worker.done.erase( it );
                return true;
            }
            return false;
        }

        // Custo na GPU (timestamp, leitura sem flush 2+ frames depois). Media
        // exponencial em ms pro status do menu.
        struct gpu_timer
        {
            struct slot { ID3D11Query* dj{}; ID3D11Query* t0{}; ID3D11Query* t1{}; bool pending{}; };
            std::array<slot, 4> slots{};
            int open{ -1 };
            float ms{ -1.0f };
            bool created{};

            void create( ID3D11Device* device )
            {
                if ( created ) return;
                created = true;
                D3D11_QUERY_DESC ts{ D3D11_QUERY_TIMESTAMP, 0 };
                D3D11_QUERY_DESC dj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
                for ( auto& s : slots )
                    if ( FAILED( device->CreateQuery( &dj, &s.dj ) ) || FAILED( device->CreateQuery( &ts, &s.t0 ) ) || FAILED( device->CreateQuery( &ts, &s.t1 ) ) )
                        release_slot( s );
            }
            static void release_slot( slot& s )
            {
                if ( s.dj ) { s.dj->Release( ); s.dj = nullptr; }
                if ( s.t0 ) { s.t0->Release( ); s.t0 = nullptr; }
                if ( s.t1 ) { s.t1->Release( ); s.t1 = nullptr; }
                s.pending = false;
            }
            void begin( ID3D11DeviceContext* c )
            {
                if ( open >= 0 ) return;
                for ( int i = 0; i < static_cast< int >( slots.size( ) ); ++i )
                {
                    auto& s = slots[ i ];
                    if ( !s.dj || s.pending ) continue;
                    c->Begin( s.dj );
                    c->End( s.t0 );
                    open = i;
                    return;
                }
            }
            void end( ID3D11DeviceContext* c )
            {
                if ( open < 0 ) return;
                auto& s = slots[ open ];
                c->End( s.t1 );
                c->End( s.dj );
                s.pending = true;
                open = -1;
            }
            void poll( ID3D11DeviceContext* c )
            {
                for ( auto& s : slots )
                {
                    if ( !s.pending ) continue;
                    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
                    UINT64 a{}, b{};
                    if ( c->GetData( s.dj, &dj, sizeof( dj ), D3D11_ASYNC_GETDATA_DONOTFLUSH ) != S_OK ) continue;
                    if ( c->GetData( s.t0, &a, sizeof( a ), D3D11_ASYNC_GETDATA_DONOTFLUSH ) != S_OK ) continue;
                    if ( c->GetData( s.t1, &b, sizeof( b ), D3D11_ASYNC_GETDATA_DONOTFLUSH ) != S_OK ) continue;
                    s.pending = false;
                    if ( dj.Disjoint || !dj.Frequency || b < a ) continue;
                    const float v = static_cast< float >( double( b - a ) / double( dj.Frequency ) * 1000.0 );
                    ms = ms < 0.0f ? v : ms + ( v - ms ) * 0.1f;
                }
            }
            void release( )
            {
                for ( auto& s : slots ) release_slot( s );
                open = -1;
                ms = -1.0f;
                created = false;
            }
        };

        // ── estado ───────────────────────────────────────────────────────────

        struct program_state
        {
            std::string pack_key;
            std::uint64_t source_hash{};
            std::string pack_name;
            std::uint64_t key_live{};
            std::uint64_t key_face{};
            ID3D11PixelShader* live{};
            ID3D11PixelShader* face{};
            bool live_done{};
            bool face_done{};
            std::string error;
            double seconds{};
            bool from_cache{};
        };

        struct render_state
        {
            ID3D11Device* device{};
            ID3D11DeviceContext* immediate{};
            bool objects_ok{};
            bool objects_failed{};
            ID3D11Buffer* cb{};
            ID3D11Buffer* composite_cb{};
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps_cube{};
            ID3D11PixelShader* ps_composite{};
            ID3D11SamplerState* linear{};
            ID3D11BlendState* opaque{};
            ID3D11RasterizerState* raster{};
            std::string target{ "ps_5_0" };

            program_state prog{};

            // cubemap (modo cached)
            ID3D11Texture2D* cube{};
            ID3D11ShaderResourceView* cube_srv{};
            ID3D11RenderTargetView* cube_rtv[ 6 ]{};
            int cube_size{};
            bool cube_ever_complete{};
            int cube_next_face{ 6 };               // 6 = sem ciclo em andamento
            float cube_cycle_time{};
            std::uint64_t cube_hash{};
            std::chrono::steady_clock::time_point cube_last{};

            // caminho de tela
            ID3D11Texture2D* sky_tex{};
            ID3D11RenderTargetView* sky_rtv{};
            ID3D11ShaderResourceView* sky_srv{};
            ID3D11Texture2D* copy_tex{};
            ID3D11ShaderResourceView* copy_srv{};
            D3D11_TEXTURE2D_DESC screen_desc{};

            // frame
            sky_constants c{};
            bool enabled{};
            int quality{};
            int path{};
            int resolution{ 1024 };
            bool animated{ true };
            float time{};
            float real_time{};
            // live sky: acumulados (velocidade mexida no menu nao da salto)
            float live_wind[ 2 ]{};
            float live_evolve{};
            float live_aurora_t{};
            std::chrono::steady_clock::time_point last{};
            std::uint64_t frame{};
            std::uint64_t last_engine_frame{};
            bool want_screen{};
            bool layer_hooks{};
            bool draw_hooks{};

            // janela do ceu do motor (render thread)
            bool window{};
            // Assinatura do 1o draw trocado na janela (RT + VS) e contagem: o
            // callback de fim nao chega quando nenhuma layer depois do ceu e'
            // gravada (olhando pro pe: sem ceu na tela) e a janela vazava pro
            // pos-processo e pra HUD (painel da Panorama com ceu dentro).
            const void* window_rt{};
            const void* window_vs{};
            unsigned window_draws{};
            bool cb_dirty{ true };
            float cb_vp[ 4 ]{};
            bool swapped{};
            ID3D11PixelShader* saved_ps{};
            ID3D11Buffer* saved_cb{};
            ID3D11ShaderResourceView* saved_srv{};
            ID3D11SamplerState* saved_smp{};
            ID3D11BlendState* saved_blend{};
            FLOAT saved_factor[ 4 ]{};
            UINT saved_mask{};

            // custo na GPU: ceu no frame (motor ou tela) e ciclo de faces do cubemap
            gpu_timer draw_timer{};
            gpu_timer cube_timer{};
            std::uint64_t timed_frame{};
            bool timing_draw{};

            // diagnostico (5 s)
            std::chrono::steady_clock::time_point next_log{};
            unsigned sec_windows{};
            unsigned sec_draws{};
            unsigned sec_leaks{};                             // janelas fechadas pela guarda (fim perdido)
            unsigned sec_frames{};
            unsigned sec_screen{};
            unsigned sec_faces{};
            D3D11_TEXTURE2D_DESC sec_rt{};
            D3D11_VIEWPORT sec_vp{};
            bool logged_first_draw{};
        } g{};

        auto& cfg( ) { return settings::g_world.m_scene.skybox; }

        float clampf( float v, float lo, float hi, float def )
        {
            return std::isfinite( v ) ? std::clamp( v, lo, hi ) : def;
        }

        float srgb_to_linear( float c )
        {
            return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
        }

        bool write_buffer( ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, std::size_t bytes )
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            if ( FAILED( context->Map( buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m ) ) || !m.pData ) return false;
            std::memcpy( m.pData, data, bytes );
            context->Unmap( buffer, 0 );
            return true;
        }

        // Raio no mundo por pixel a partir da world->clip deste frame:
        // [row0; row1; row3] * v = (ndc.x, ndc.y, 1) (clip w = 1, olho na origem).
        // v(ndc) = inv * (x, y, 1) => colunas da inversa = ray_x, ray_y, ray_c.
        bool camera_rays( sky_constants& c )
        {
            if ( !systems::g_view.has_camera( ) ) return false;
            const auto m = systems::g_view.matrix( );
            const double a[ 3 ][ 3 ]{
                { m[ 0 ][ 0 ], m[ 0 ][ 1 ], m[ 0 ][ 2 ] },
                { m[ 1 ][ 0 ], m[ 1 ][ 1 ], m[ 1 ][ 2 ] },
                { m[ 3 ][ 0 ], m[ 3 ][ 1 ], m[ 3 ][ 2 ] },
            };
            const double det = a[ 0 ][ 0 ] * ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] )
                             - a[ 0 ][ 1 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 0 ] )
                             + a[ 0 ][ 2 ] * ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] );
            if ( !std::isfinite( det ) || std::fabs( det ) < 1e-12 ) return false;
            double inv[ 3 ][ 3 ]{};
            inv[ 0 ][ 0 ] = ( a[ 1 ][ 1 ] * a[ 2 ][ 2 ] - a[ 1 ][ 2 ] * a[ 2 ][ 1 ] ) / det;
            inv[ 0 ][ 1 ] = ( a[ 0 ][ 2 ] * a[ 2 ][ 1 ] - a[ 0 ][ 1 ] * a[ 2 ][ 2 ] ) / det;
            inv[ 0 ][ 2 ] = ( a[ 0 ][ 1 ] * a[ 1 ][ 2 ] - a[ 0 ][ 2 ] * a[ 1 ][ 1 ] ) / det;
            inv[ 1 ][ 0 ] = ( a[ 1 ][ 2 ] * a[ 2 ][ 0 ] - a[ 1 ][ 0 ] * a[ 2 ][ 2 ] ) / det;
            inv[ 1 ][ 1 ] = ( a[ 0 ][ 0 ] * a[ 2 ][ 2 ] - a[ 0 ][ 2 ] * a[ 2 ][ 0 ] ) / det;
            inv[ 1 ][ 2 ] = ( a[ 0 ][ 2 ] * a[ 1 ][ 0 ] - a[ 0 ][ 0 ] * a[ 1 ][ 2 ] ) / det;
            inv[ 2 ][ 0 ] = ( a[ 1 ][ 0 ] * a[ 2 ][ 1 ] - a[ 1 ][ 1 ] * a[ 2 ][ 0 ] ) / det;
            inv[ 2 ][ 1 ] = ( a[ 0 ][ 1 ] * a[ 2 ][ 0 ] - a[ 0 ][ 0 ] * a[ 2 ][ 1 ] ) / det;
            inv[ 2 ][ 2 ] = ( a[ 0 ][ 0 ] * a[ 1 ][ 1 ] - a[ 0 ][ 1 ] * a[ 1 ][ 0 ] ) / det;
            for ( int i = 0; i < 3; ++i )
            {
                c.ray_x[ i ] = static_cast< float >( inv[ i ][ 0 ] );
                c.ray_y[ i ] = static_cast< float >( inv[ i ][ 1 ] );
                c.ray_c[ i ] = static_cast< float >( inv[ i ][ 2 ] );
            }
            c.ray_x[ 3 ] = c.ray_y[ 3 ] = c.ray_c[ 3 ] = 0.0f;
            return std::isfinite( c.ray_c[ 0 ] ) && std::isfinite( c.ray_x[ 0 ] ) && std::isfinite( c.ray_y[ 0 ] );
        }

        // Rotacao do menu: R = Rx(tilt) * Rz(yaw), aplicada na direcao antes do EvaluateSky.
        void fill_rotation( sky_constants& c, float yaw_deg, float tilt_deg )
        {
            const float y = yaw_deg * std::numbers::pi_v<float> / 180.0f;
            const float t = tilt_deg * std::numbers::pi_v<float> / 180.0f;
            const float cy = std::cos( y ), sy = std::sin( y ), ct = std::cos( t ), st = std::sin( t );
            const float r[ 3 ][ 3 ]{ { cy, -sy, 0.0f }, { ct * sy, ct * cy, -st }, { st * sy, st * cy, ct } };
            for ( int i = 0; i < 3; ++i )
            {
                c.rot0[ i ] = r[ 0 ][ i ];
                c.rot1[ i ] = r[ 1 ][ i ];
                c.rot2[ i ] = r[ 2 ][ i ];
            }
        }

        int resolution_for( const pack_info& p )
        {
            switch ( cfg( ).shader_sky_resolution.value )
            {
            case 1: return 256;
            case 2: return 512;
            case 3: return 1024;
            case 4: return 2048;
            default: return std::clamp( p.resolution, 256, 2048 );
            }
        }

        bool ensure_objects( ID3D11Device* device, ID3D11DeviceContext* context )
        {
            if ( g.objects_ok && g.device == device ) return true;
            if ( g.objects_failed ) return false;
            g.device = device;
            g.immediate = context;
            g.target = device->GetFeatureLevel( ) >= D3D_FEATURE_LEVEL_11_0 ? "ps_5_0" : "ps_4_0";

            D3D11_BUFFER_DESC bd{};
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            bd.ByteWidth = sizeof( sky_constants );
            bool ok = SUCCEEDED( device->CreateBuffer( &bd, nullptr, &g.cb ) );
            bd.ByteWidth = sizeof( composite_constants );
            ok = ok && SUCCEEDED( device->CreateBuffer( &bd, nullptr, &g.composite_cb ) );
            ok = ok && SUCCEEDED( device->CreateVertexShader( g_postfx_vs_bytecode, sizeof( g_postfx_vs_bytecode ), nullptr, &g.vs ) );
            ok = ok && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_sky_cube_bytecode, sizeof( g_postfx_ps_sky_cube_bytecode ), nullptr, &g.ps_cube ) );
            ok = ok && SUCCEEDED( device->CreatePixelShader( g_postfx_ps_sky_composite_bytecode, sizeof( g_postfx_ps_sky_composite_bytecode ), nullptr, &g.ps_composite ) );

            D3D11_SAMPLER_DESC sd{};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            ok = ok && SUCCEEDED( device->CreateSamplerState( &sd, &g.linear ) );

            D3D11_BLEND_DESC bl{};
            bl.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            ok = ok && SUCCEEDED( device->CreateBlendState( &bl, &g.opaque ) );

            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            rd.DepthClipEnable = TRUE;
            ok = ok && SUCCEEDED( device->CreateRasterizerState( &rd, &g.raster ) );

            if ( !ok )
            {
                g.objects_failed = true;
                diag::writef( diag::level::warning, "[sky shader] D3D object creation failed" );
                return false;
            }
            g.objects_ok = true;
            return true;
        }

        void release_program( )
        {
            safe_release( g.prog.live );
            safe_release( g.prog.face );
            g.prog = {};
        }

        void release_cube( )
        {
            for ( auto*& r : g.cube_rtv ) safe_release( r );
            safe_release( g.cube_srv );
            safe_release( g.cube );
            g.cube_size = 0;
            g.cube_ever_complete = false;
            g.cube_next_face = 6;
            g.cube_hash = 0;
        }

        void release_screen( )
        {
            safe_release( g.sky_srv );
            safe_release( g.sky_rtv );
            safe_release( g.sky_tex );
            safe_release( g.copy_srv );
            safe_release( g.copy_tex );
            g.screen_desc = {};
        }

        std::string first_lines( const std::string& s, int lines )
        {
            std::size_t pos = 0;
            for ( int i = 0; i < lines && pos != std::string::npos; ++i )
            {
                pos = s.find( '\n', pos );
                if ( pos != std::string::npos ) ++pos;
            }
            return pos == std::string::npos ? s : s.substr( 0, pos - 1 );
        }

        void write_compile_log( const program_state& p )
        {
            const auto dir = user_folder( );
            if ( dir.empty( ) ) return;
            std::string text = "[amphs sky shader] pack: " + p.pack_name + "\n";
            text += p.error.empty( ) ? std::string{ "ok\n" } : p.error + "\n";
            write_binary( dir + L"\\compile.log", text.data( ), text.size( ) );
        }

        // Pack/fonte mudou => compila (ou acha no cache) live + face; recolhe resultados.
        void update_program( const pack_info& pack )
        {
            const std::uint64_t source_hash = fnv64( pack.source.data( ), pack.source.size( ) );
            if ( g.prog.pack_key != pack.key || g.prog.source_hash != source_hash )
            {
                release_program( );
                g.prog.pack_key = pack.key;
                g.prog.source_hash = source_hash;
                g.prog.pack_name = pack.name;

                // Embutido: bytecode do build (tools/skyshader/embed.py), sem compilar.
                if ( pack.builtin >= 0 && pack.builtin < static_cast< int >( std::size( sky_embedded::k_packs ) ) && g.target == "ps_5_0" )
                {
                    const auto& e = sky_embedded::k_packs[ pack.builtin ];
                    const auto load = [ & ]( const unsigned char* data, std::size_t size, std::size_t raw, ID3D11PixelShader*& out ) -> bool
                        {
                            std::vector<char> code( raw );
                            if ( sky_embedded::k_compressed )
                            {
                                const int n = LZ4_decompress_safe( reinterpret_cast< const char* >( data ), code.data( ),
                                                                   static_cast< int >( size ), static_cast< int >( raw ) );
                                if ( n != static_cast< int >( raw ) ) return false;
                            }
                            else
                            {
                                if ( size != raw ) return false;
                                std::memcpy( code.data( ), data, raw );
                            }
                            return SUCCEEDED( g.device->CreatePixelShader( code.data( ), code.size( ), nullptr, &out ) );
                        };
                    if ( load( e.live, e.live_size, e.live_raw, g.prog.live ) && load( e.face, e.face_size, e.face_raw, g.prog.face ) )
                    {
                        g.prog.live_done = g.prog.face_done = true;
                        g.prog.from_cache = true;
                        diag::writef( diag::level::info, "[sky shader] \"%s\" ready (builtin bytecode)", pack.name.c_str( ) );
                        return;
                    }
                    safe_release( g.prog.live );
                    safe_release( g.prog.face );
                    diag::writef( diag::level::warning, "[sky shader] \"%s\": builtin bytecode unusable, compiling", pack.name.c_str( ) );
                }

                std::string src;
                src.reserve( pack.source.size( ) + 16384 );
                src.append( reinterpret_cast< const char* >( sky_embedded::k_common ), sizeof( sky_embedded::k_common ) - 1 );
                src.append( reinterpret_cast< const char* >( sky_embedded::k_prelude ), sizeof( sky_embedded::k_prelude ) - 1 );
                src += "\n#line 1 \"" + pack.key + ".hlsl\"\n";
                src += pack.source;
                src += "\n#line 1 \"sky_entry.hlsli\"\n";
                src.append( reinterpret_cast< const char* >( sky_embedded::k_entry ), sizeof( sky_embedded::k_entry ) - 1 );

                const auto cache_dir = [ ]( ) -> std::wstring
                    {
                        const auto dir = user_folder( );
                        if ( dir.empty( ) ) return {};
                        const auto c = dir + L"\\cache";
                        CreateDirectoryW( c.c_str( ), nullptr );
                        return c;
                    }( );
                const auto make = [ & ]( const char* entry ) -> compile_job
                    {
                        compile_job j{};
                        j.source = src;
                        j.name = pack.key + ".hlsl";
                        j.entry = entry;
                        j.target = g.target;
                        j.cache_dir = cache_dir;
                        std::uint64_t h = fnv64( j.source.data( ), j.source.size( ) );
                        h = fnv64( j.entry.data( ), j.entry.size( ), h );
                        h = fnv64( j.target.data( ), j.target.size( ), h );
                        h = fnv64( k_cache_tag, sizeof( k_cache_tag ), h );
                        h = fnv64( &k_compile_flags, sizeof( k_compile_flags ), h );
                        j.key = h;
                        return j;
                    };
                auto live = make( "amphs_ps_live" );
                auto face = make( "amphs_ps_face" );
                g.prog.key_live = live.key;
                g.prog.key_face = face.key;
                submit( std::move( live ) );
                submit( std::move( face ) );
                diag::writef( diag::level::info, "[sky shader] compiling \"%s\" (%s, %zu bytes of source)", pack.name.c_str( ), g.target.c_str( ), src.size( ) );
            }

            const auto collect = [ & ]( std::uint64_t key, bool& done, ID3D11PixelShader*& out, const char* entry )
                {
                    if ( done ) return;
                    compile_result r{};
                    if ( !take_result( key, r ) ) return;
                    done = true;
                    g.prog.seconds += r.seconds;
                    g.prog.from_cache = r.from_cache;
                    if ( r.code.empty( ) )
                    {
                        if ( g.prog.error.empty( ) ) g.prog.error = r.error;
                        diag::writef( diag::level::warning, "[sky shader] %s %s failed: %s", g.prog.pack_name.c_str( ), entry, first_lines( r.error, 6 ).c_str( ) );
                        write_compile_log( g.prog );
                        return;
                    }
                    if ( FAILED( g.device->CreatePixelShader( r.code.data( ), r.code.size( ), nullptr, &out ) ) )
                    {
                        if ( g.prog.error.empty( ) ) g.prog.error = "CreatePixelShader failed";
                        return;
                    }
                    diag::writef( diag::level::info, "[sky shader] %s %s ready (%s, %.1f s, %zu bytes)", g.prog.pack_name.c_str( ), entry,
                                  r.from_cache ? "cache" : "compiled", r.seconds, r.code.size( ) );
                    if ( g.prog.live_done && g.prog.face_done && g.prog.error.empty( ) ) write_compile_log( g.prog );
                };
            collect( g.prog.key_live, g.prog.live_done, g.prog.live, "live" );
            collect( g.prog.key_face, g.prog.face_done, g.prog.face, "face" );
        }

        // Estado minimo que os passes do Present mexem (cubemap fora do postfx).
        struct saved_state
        {
            ID3D11RenderTargetView* rtv[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{};
            ID3D11DepthStencilView* dsv{};
            D3D11_VIEWPORT vp[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{};
            UINT vp_count{};
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps{};
            ID3D11GeometryShader* gs{};
            ID3D11HullShader* hs{};
            ID3D11DomainShader* ds{};
            ID3D11ShaderResourceView* srv[ 2 ]{};
            ID3D11SamplerState* smp{};
            ID3D11Buffer* cb{};
            ID3D11InputLayout* il{};
            D3D11_PRIMITIVE_TOPOLOGY topo{};
            ID3D11BlendState* blend{};
            FLOAT factor[ 4 ]{};
            UINT mask{};
            ID3D11DepthStencilState* dss{};
            UINT stencil_ref{};
            ID3D11RasterizerState* rs{};
        };

        void save( ID3D11DeviceContext* c, saved_state& s )
        {
            c->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.rtv, &s.dsv );
            s.vp_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            c->RSGetViewports( &s.vp_count, s.vp );
            c->VSGetShader( &s.vs, nullptr, nullptr );
            c->PSGetShader( &s.ps, nullptr, nullptr );
            c->GSGetShader( &s.gs, nullptr, nullptr );
            c->HSGetShader( &s.hs, nullptr, nullptr );
            c->DSGetShader( &s.ds, nullptr, nullptr );
            c->PSGetShaderResources( 0, 2, s.srv );
            c->PSGetSamplers( 0, 1, &s.smp );
            c->PSGetConstantBuffers( 0, 1, &s.cb );
            c->IAGetInputLayout( &s.il );
            c->IAGetPrimitiveTopology( &s.topo );
            c->OMGetBlendState( &s.blend, s.factor, &s.mask );
            c->OMGetDepthStencilState( &s.dss, &s.stencil_ref );
            c->RSGetState( &s.rs );
        }

        void restore( ID3D11DeviceContext* c, saved_state& s )
        {
            c->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.rtv, s.dsv );
            c->RSSetViewports( s.vp_count, s.vp_count ? s.vp : nullptr );
            c->VSSetShader( s.vs, nullptr, 0 );
            c->PSSetShader( s.ps, nullptr, 0 );
            c->GSSetShader( s.gs, nullptr, 0 );
            c->HSSetShader( s.hs, nullptr, 0 );
            c->DSSetShader( s.ds, nullptr, 0 );
            c->PSSetShaderResources( 0, 2, s.srv );
            c->PSSetSamplers( 0, 1, &s.smp );
            c->PSSetConstantBuffers( 0, 1, &s.cb );
            c->IASetInputLayout( s.il );
            c->IASetPrimitiveTopology( s.topo );
            c->OMSetBlendState( s.blend, s.factor, s.mask );
            c->OMSetDepthStencilState( s.dss, s.stencil_ref );
            c->RSSetState( s.rs );
            for ( auto*& r : s.rtv ) safe_release( r );
            safe_release( s.dsv );
            safe_release( s.vs ); safe_release( s.ps ); safe_release( s.gs ); safe_release( s.hs ); safe_release( s.ds );
            for ( auto*& r : s.srv ) safe_release( r );
            safe_release( s.smp ); safe_release( s.cb ); safe_release( s.il );
            safe_release( s.blend ); safe_release( s.dss ); safe_release( s.rs );
        }

        // Fullscreen triangle com o nosso VS/raster/blend; PS e recursos ja ligados.
        void fullscreen( ID3D11DeviceContext* c, ID3D11RenderTargetView* rtv, float w, float h )
        {
            D3D11_VIEWPORT vp{};
            vp.Width = w;
            vp.Height = h;
            vp.MaxDepth = 1.0f;
            c->OMSetRenderTargets( 1, &rtv, nullptr );
            c->RSSetViewports( 1, &vp );
            c->RSSetState( g.raster );
            c->VSSetShader( g.vs, nullptr, 0 );
            c->GSSetShader( nullptr, nullptr, 0 );
            c->HSSetShader( nullptr, nullptr, 0 );
            c->DSSetShader( nullptr, nullptr, 0 );
            const FLOAT zero[ 4 ]{};
            c->OMSetBlendState( g.opaque, zero, 0xffffffff );
            c->OMSetDepthStencilState( nullptr, 0 );
            c->IASetInputLayout( nullptr );
            c->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
            c->Draw( 3, 0 );
        }

        bool ensure_cube( int size )
        {
            if ( g.cube && g.cube_size == size ) return true;
            release_cube( );
            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = static_cast< UINT >( size );
            td.MipLevels = 1;
            td.ArraySize = 6;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
            if ( FAILED( g.device->CreateTexture2D( &td, nullptr, &g.cube ) ) ) return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = td.Format;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            sv.TextureCube.MipLevels = 1;
            if ( FAILED( g.device->CreateShaderResourceView( g.cube, &sv, &g.cube_srv ) ) ) { release_cube( ); return false; }
            for ( UINT f = 0; f < 6; ++f )
            {
                D3D11_RENDER_TARGET_VIEW_DESC rv{};
                rv.Format = td.Format;
                rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                rv.Texture2DArray.FirstArraySlice = f;
                rv.Texture2DArray.ArraySize = 1;
                if ( FAILED( g.device->CreateRenderTargetView( g.cube, &rv, &g.cube_rtv[ f ] ) ) ) { release_cube( ); return false; }
            }
            g.cube_size = size;
            return true;
        }

        // Cubemap: ciclo de 6 faces, 2 por Present (custo espalhado). Ciclo novo
        // quando parametros mudam ou, animado, a cada 1/rate s.
        void update_cube( ID3D11DeviceContext* context )
        {
            if ( !g.prog.face ) return;
            if ( !ensure_cube( g.resolution ) ) return;
            const auto now = std::chrono::steady_clock::now( );

            // Sliders, paleta, resolucao e programa (Frame.w = contador de quadro, fora).
            std::uint64_t h = fnv64( g.c.param, sizeof( g.c.param ) );
            h = fnv64( g.c.primary, sizeof( g.c.primary ), h );
            h = fnv64( g.c.secondary, sizeof( g.c.secondary ), h );
            h = fnv64( &g.cube_size, sizeof( g.cube_size ), h );
            h = fnv64( &g.prog.key_face, sizeof( g.prog.key_face ), h );
            const float rate = clampf( cfg( ).shader_sky_rate.value, 0.0f, 120.0f, 30.0f );
            if ( h != g.cube_hash )
            {
                g.cube_hash = h;
                g.cube_next_face = 0;
                g.cube_cycle_time = g.time;
            }
            else if ( g.cube_next_face >= 6 && g.animated && rate > 0.0f
                      && std::chrono::duration<float>( now - g.cube_last ).count( ) >= 1.0f / rate )
            {
                g.cube_next_face = 0;
                g.cube_cycle_time = g.time;
            }
            if ( g.cube_next_face >= 6 ) return;

            saved_state s{};
            save( context, s );
            sky_constants c = g.c;
            c.sky[ 0 ] = g.cube_cycle_time;
            c.sky[ 2 ] = 0.0f;
            c.face[ 1 ] = 1.0f / static_cast< float >( g.cube_size );
            context->PSSetShader( g.prog.face, nullptr, 0 );
            context->PSSetConstantBuffers( 0, 1, &g.cb );
            g.cube_timer.begin( context );
            for ( int n = 0; n < 2 && g.cube_next_face < 6; ++n, ++g.cube_next_face )
            {
                c.face[ 0 ] = static_cast< float >( g.cube_next_face );
                if ( !write_buffer( context, g.cb, &c, sizeof( c ) ) ) break;
                fullscreen( context, g.cube_rtv[ g.cube_next_face ], static_cast< float >( g.cube_size ), static_cast< float >( g.cube_size ) );
                ++g.sec_faces;
            }
            g.cube_timer.end( context );
            restore( context, s );
            if ( g.cube_next_face >= 6 )
            {
                g.cube_ever_complete = true;
                g.cube_last = now;
            }
            g.cb_dirty = true;
        }

        // PS do caminho atual (nullptr = nada pronto ainda).
        ID3D11PixelShader* active_ps( )
        {
            if ( g.quality == 1 ) return g.cube_ever_complete ? g.ps_cube : nullptr;
            return g.prog.live;
        }

        const char* rt_format_name( DXGI_FORMAT f )
        {
            switch ( f )
            {
            case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "rgba16f";
            case DXGI_FORMAT_R11G11B10_FLOAT: return "r11g11b10f";
            case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "rgba8";
            case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "bgra8";
            case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: return "rgb10a2";
            default: return "other";
            }
        }

        void compose_status( bool engine_seen )
        {
            if ( !g.prog.error.empty( ) )
            {
                set_status( "error: " + first_lines( g.prog.error, 1 ), true );
                return;
            }
            if ( !g.prog.live_done || !g.prog.face_done )
            {
                set_status( "compiling " + g.prog.pack_name + "...", false );
                return;
            }
            if ( g.quality == 1 && !g.cube_ever_complete )
            {
                set_status( "rendering cubemap...", false );
                return;
            }
            if ( !systems::g_view.has_camera( ) )
            {
                set_status( "ready (join a map)", false );
                return;
            }
            std::string text = g.path == 2 ? "screen path" : engine_seen ? "map sky" : g.path == 1 ? "waiting for the map sky" : "screen path (no map sky found)";
            char cost[ 64 ]{};
            if ( g.draw_timer.ms >= 0.0f )
            {
                std::snprintf( cost, sizeof( cost ), " - %.2f ms", g.draw_timer.ms );
                text += cost;
            }
            if ( g.quality == 1 && g.cube_timer.ms >= 0.0f )
            {
                std::snprintf( cost, sizeof( cost ), " + cubemap %.2f ms", g.cube_timer.ms );
                text += cost;
            }
            set_status( std::move( text ), false );
        }

        void log_second( bool engine_seen )
        {
            const auto now = std::chrono::steady_clock::now( );
            if ( now < g.next_log ) return;
            if ( g.next_log.time_since_epoch( ).count( ) != 0 )
            {
                diag::writef( diag::level::info,
                    "[sky shader] 5s: pack=%s quality=%s path=%s windows=%u draws=%u leaks=%u screen=%u faces=%u frames=%u rt=%ux%u %s x%u vp=%.0fx%.0f",
                    g.prog.pack_name.c_str( ), g.quality == 1 ? "cached" : "realtime",
                    g.path == 2 ? "screen" : engine_seen ? "engine" : g.path == 1 ? "engine(wait)" : "screen(auto)",
                    g.sec_windows, g.sec_draws, g.sec_leaks, g.sec_screen, g.sec_faces, g.sec_frames,
                    g.sec_rt.Width, g.sec_rt.Height, rt_format_name( g.sec_rt.Format ), g.sec_rt.SampleDesc.Count,
                    g.sec_vp.Width, g.sec_vp.Height );
            }
            g.next_log = now + std::chrono::seconds( 5 );
            g.sec_windows = g.sec_draws = g.sec_leaks = g.sec_screen = g.sec_faces = g.sec_frames = 0;
            g.sec_rt = {};
        }

        void restore_swap( ID3D11DeviceContext* context )
        {
            if ( !g.swapped ) return;
            context->PSSetShader( g.saved_ps, nullptr, 0 );
            context->PSSetConstantBuffers( 0, 1, &g.saved_cb );
            context->PSSetShaderResources( 0, 1, &g.saved_srv );
            context->PSSetSamplers( 0, 1, &g.saved_smp );
            context->OMSetBlendState( g.saved_blend, g.saved_factor, g.saved_mask );
            safe_release( g.saved_ps );
            safe_release( g.saved_cb );
            safe_release( g.saved_srv );
            safe_release( g.saved_smp );
            safe_release( g.saved_blend );
            g.swapped = false;
        }

        // ── shader materials ─────────────────────────────────────────────────
        // Marcador (12 x (20+k), RGBA8, 1 mip) reconhecido pelo SRV no
        // PSSetShaderResources; troca pela textura do slot k, renderizada aqui no
        // Present com o amphs_ps_tex do pack (512x256, mips, ~30 Hz).

        namespace sm = shader_materials;

        constexpr UINT k_tex_w{ 512 };
        constexpr UINT k_tex_h{ 256 };       // ceu (equiretangular 2:1); material = k_tex_w x k_tex_w
        constexpr float k_tex_rate{ 30.0f };
        constexpr std::uint64_t k_slot_idle_frames{ 240 };   // ~2 s sem bind = para de renderizar

        struct material_slot
        {
            ID3D11Texture2D* tex{};
            ID3D11RenderTargetView* rtv{};
            ID3D11ShaderResourceView* srv_srgb{};
            ID3D11ShaderResourceView* srv_unorm{};
            bool rendered{};
            std::uint64_t last_used{};                       // frame do ultimo bind do marcador
            std::chrono::steady_clock::time_point last_render{};
            // tempo proprio (settings::g_shader_tunes speed): trocar a velocidade nao salta a animacao
            float time{};
            float last_real{ -1.0f };
        };

        struct srv_cache_entry
        {
            const void* srv{};
            int slot{ -1 };                                   // -1 = nao e' marcador
            bool srgb{};
        };

        // PS do fill: so SV_Position (o VS do material fica o do motor). Posicao do pixel em
        // relacao ao olho = raio da camera * SV_Position.w (profundidade linear); normal da
        // face = cross(ddx(P), ddy(P)) -> contorno (fresnel) e sombreado sem precisar de
        // nenhuma saida do VS do jogo.
        // modo 0: ceu pela direcao da camera (mesma projecao do amphs_ps_tex: u=lon, v=|lat|/2.6)
        // modo 1: FIXO no objeto. Pixel perto de um player (ancoras b12: origem + yaw por
        // frame) -> triplanar no espaco do corpo dele (mirar/andar nao desliza). Arma de 1a
        // pessoa (perto do olho, sem player) -> tela em volta do ponto da propria arma
        // projetado (balanco compensado). Resto -> triplanar no mundo (parado no mundo).
        constexpr int k_fill_anchors{ 32 };
        constexpr char k_fill_hlsl[ ] = R"(
cbuffer AmphsFill : register(b13)
{
    float4 f_vp;      // xy canto do viewport, zw 1/tamanho
    float4 f_ray_c;
    float4 f_ray_x;
    float4 f_ray_y;
    float4 f_p;       // x modo (0 camera / 1 fixo), y escala, z rotacao (rad), w aspecto
    float4 f_flow;    // xy deslocamento da rolagem
    float4 f_p2;      // xy posicao da imagem, z contorno, w detalhe
    float4 f_edge;    // rgb cor do contorno
};
cbuffer AmphsAnchors : register(b12)
{
    float4 a_eye;     // xyz olho no mundo (da mesma world->clip dos raios), w quantidade de ancoras
    float4 a_vm;      // xyz raiz da arma 1a pessoa (osso 0, mundo), w escala do raio do viewmodel (FOV proprio)
    float4 a_vmq;     // rotacao da raiz da arma (quaternion xyzw)
    float4 a_vmi;     // x valido, y profundidade maxima do viewmodel
    float4 a_obj[32]; // xyz origem do player (pes), w yaw (rad)
};
Texture2D f_tex : register(t60);
SamplerState f_smp : register(s15);

float2 amphs_xform(float2 q, float sn, float cs)
{
    return float2(cs * q.x - sn * q.y, sn * q.x + cs * q.y) + f_flow.xy + f_p2.xy;
}

// v pela rotacao inversa do quaternion q (mundo -> espaco do osso)
float3 amphs_qinv(float4 q, float3 v)
{
    float3 u = -q.xyz;
    float3 t = 2.0 * cross(u, v);
    return v + q.w * t + cross(u, t);
}

float3 amphs_triplanar(float3 p, float3 n, float tile, float lod, float sn, float cs)
{
    float3 w = pow(abs(n), 4.0);
    w /= max(w.x + w.y + w.z, 1e-4);
    float3 c = 0.0;
    c += w.x * f_tex.SampleLevel(f_smp, amphs_xform(p.yz * tile, sn, cs), lod).rgb;
    c += w.y * f_tex.SampleLevel(f_smp, amphs_xform(p.xz * tile, sn, cs), lod).rgb;
    c += w.z * f_tex.SampleLevel(f_smp, amphs_xform(p.xy * tile, sn, cs), lod).rgb;
    return c;
}

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float2 s01 = (pos.xy - f_vp.xy) * f_vp.zw;
    float2 ndc = float2(s01.x * 2.0 - 1.0, 1.0 - s01.y * 2.0);
    float3 ray = f_ray_c.xyz + ndc.x * f_ray_x.xyz + ndc.y * f_ray_y.xyz;
    float3 V = normalize(-ray);
    float depth = max(pos.w, 1e-3);
    float3 P = ray * depth;
    float3 n = cross(ddx(P), ddy(P));
    float nl = length(n);
    n = nl > 1e-20 ? n / nl : V;
    n = dot(n, V) < 0.0 ? -n : n;
    // viewmodel: mesma profundidade, raio com o FOV do viewmodel
    float3 ray_vm = f_ray_c.xyz + a_vm.w * (ndc.x * f_ray_x.xyz + ndc.y * f_ray_y.xyz);
    float3 V_vm = normalize(-ray_vm);
    float3 P_vm = ray_vm * depth;
    float3 n_vm = cross(ddx(P_vm), ddy(P_vm));
    float nvl = length(n_vm);
    n_vm = nvl > 1e-20 ? n_vm / nvl : V_vm;
    n_vm = dot(n_vm, V_vm) < 0.0 ? -n_vm : n_vm;
    float3 ns = n;
    float3 vs = V;

    float sn, cs;
    sincos(f_p.z, sn, cs);
    float3 col;
    [branch] if (f_p.x < 0.5)
    {
        float3 d = normalize(ray);
        float lon = atan2(d.y, d.x) + f_p.z;
        float lat = min(abs(asin(clamp(d.z, -1.0, 1.0))), 1.3);
        float2 uv = float2(frac(lon * 0.15915494 + 0.5 + f_flow.x + f_p2.x * 0.5), saturate(lat / 2.6 + f_p2.y * 0.25));
        col = f_tex.SampleLevel(f_smp, uv, 0).rgb;
    }
    else
    {
        // tamanho do pixel no mundo -> mip certo (sem gradiente dentro do branch)
        float tile = f_p.y / 96.0;
        float footprint = depth * length(f_ray_y.xyz) * 2.0 * f_vp.w;
        float lod = max(log2(max(footprint * tile * 512.0, 1e-4)), 0.0);
        float3 W = a_eye.xyz + P;

        int best = -1;
        float best_d = 64.0 * 64.0;
        int count = (int)a_eye.w;
        [loop] for (int i = 0; i < count; ++i)
        {
            float3 dv = W - (a_obj[i].xyz + float3(0.0, 0.0, 36.0));
            float dd = dot(dv, dv);
            if (dd < best_d) { best_d = dd; best = i; }
        }
        [branch] if (best >= 0)
        {
            float ys, yc;
            sincos(-a_obj[best].w, ys, yc);
            float3 d = W - a_obj[best].xyz;
            float3 lp = float3(yc * d.x - ys * d.y, ys * d.x + yc * d.y, d.z);
            float3 ln = float3(yc * n.x - ys * n.y, ys * n.x + yc * n.y, n.z);
            col = amphs_triplanar(lp, ln, tile, lod, sn, cs);
        }
        else if (a_vmi.x > 0.5 && depth < a_vmi.y)
        {
            // arma/faca/luva: espaco do osso raiz da arma (posicao + rotacao) -> travado nela
            float3 lp = amphs_qinv(a_vmq, a_eye.xyz + P_vm - a_vm.xyz);
            float3 ln = amphs_qinv(a_vmq, n_vm);
            col = amphs_triplanar(lp, ln, f_p.y / 48.0, 0.0, sn, cs);
            ns = n_vm;
            vs = V_vm;
        }
        else
        {
            col = amphs_triplanar(W, n, tile, lod, sn, cs);
        }
    }

    // sombreado leve: luz vinda de cima/esquerda da camera
    float3 up = normalize(f_ray_y.xyz);
    float3 right = normalize(f_ray_x.xyz);
    float3 L = normalize(V * 0.75 + up * 0.55 - right * 0.3);
    float diff = saturate(dot(ns, L));
    col *= lerp(1.0, 0.45 + 0.8 * diff, f_p2.w);
    // contorno: borda/silhueta acesa (fresnel)
    float ndv = saturate(dot(ns, vs));
    col += f_edge.rgb * pow(1.0 - ndv, 3.0) * f_p2.z * 1.5;
    return float4(col, 1.0);
}
)";


        // Chams "ghost hp" (10-16): material com o marcador 13x19 (materials/chams/shader/
        // ghost_hp.vtex) troca o PS do draw por este. Corpo do player cortado na altura da
        // vida: embaixo = cor do layer (vida que sobra), em cima = vazado branco (vida perdida),
        // linha acesa no corte que desce animada a cada hit. Arma/mundo (sem ancora) = cheio.
        // Borda/centro pelo fresnel da normal da face (ddx/ddy), como o fill.
        constexpr int k_ghost_marker{ -2 };                    // srv_cache_entry::slot do marcador
        constexpr int k_aura_marker{ -3 };                     // marcador 14x20 da aura (features/esp/aura)
        constexpr UINT k_ghost_marker_w{ 13 };
        constexpr UINT k_ghost_marker_h{ 19 };
        constexpr char k_ghost_hlsl[ ] = R"(
cbuffer AmphsGhost : register(b13)
{
    float4 h_vp;      // xy canto do viewport, zw 1/tamanho
    float4 h_ray_c;
    float4 h_ray_x;
    float4 h_ray_y;
    float4 h_empty;   // rgb parte vazia (linear), a opacidade
    float4 h_def;     // rgb sem player (arma/mundo), a opacidade
};
cbuffer AmphsAnchors : register(b12)
{
    float4 a_eye;
    float4 a_vm;
    float4 a_vmq;
    float4 a_vmi;
    float4 a_obj[32]; // xyz pes, w yaw
    float4 a_hp[32];  // x vida mostrada 0..1, y altura do topo, z flash do hit, w 1 = player local
    float4 a_col[32]; // rgb cor da vida (linear), a opacidade
    float4 a_wpn;     // arma 1a pessoa: x/y inicio/fim no eixo x do osso (coronha -> cano), z municao 0..1 (<0 = sem corte), w flash
};

// v pela rotacao inversa do quaternion q (mundo -> espaco do osso)
float3 ghost_qinv(float4 q, float3 v)
{
    float3 u = -q.xyz;
    float3 t = 2.0 * cross(u, v);
    return v + q.w * t + cross(u, t);
}

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float2 s01 = (pos.xy - h_vp.xy) * h_vp.zw;
    float2 ndc = float2(s01.x * 2.0 - 1.0, 1.0 - s01.y * 2.0);
    float3 ray = h_ray_c.xyz + ndc.x * h_ray_x.xyz + ndc.y * h_ray_y.xyz;
    float depth = max(pos.w, 1e-3);
    float3 P = ray * depth;
    float3 V = normalize(-ray);
    float3 n = cross(ddx(P), ddy(P));
    float nl = length(n);
    n = nl > 1e-20 ? n / nl : V;
    n = dot(n, V) < 0.0 ? -n : n;
    float3 ray_vm = h_ray_c.xyz + a_vm.w * (ndc.x * h_ray_x.xyz + ndc.y * h_ray_y.xyz);
    float3 V_vm = normalize(-ray_vm);
    float3 P_vm = ray_vm * depth;
    float3 n_vm = cross(ddx(P_vm), ddy(P_vm));
    float nvl = length(n_vm);
    n_vm = nvl > 1e-20 ? n_vm / nvl : V_vm;
    n_vm = dot(n_vm, V_vm) < 0.0 ? -n_vm : n_vm;

    float3 W = a_eye.xyz + P;
    int best = -1;
    float best_d = 64.0 * 64.0;
    int count = (int)a_eye.w;
    [loop] for (int i = 0; i < count; ++i)
    {
        float3 dv = W - (a_obj[i].xyz + float3(0.0, 0.0, 36.0));
        float dd = dot(dv, dv);
        if (dd < best_d) { best_d = dd; best = i; }
    }

    float hp = 1.0;
    float top = 72.0;
    float flash = 0.0;
    float h = -1.0;
    float4 fillc = h_def;
    float ndv;
    // 1a pessoa: a arma fica perto da ancora do proprio player -> e' viewmodel (cheio)
    bool vm = a_vmi.x > 0.5 && depth < a_vmi.y;
    if (best >= 0 && vm && a_hp[best].w > 0.5) best = -1;
    [branch] if (best >= 0)
    {
        h = W.z - a_obj[best].z;
        hp = a_hp[best].x;
        top = a_hp[best].y;
        flash = a_hp[best].z;
        fillc = a_col[best];
        ndv = saturate(dot(n, V));
    }
    else
    {
        ndv = vm ? saturate(dot(n_vm, V_vm)) : saturate(dot(n, V));
    }

    float rim = pow(1.0 - ndv, 2.2);
    float cut = top * hp;
    // tamanho do pixel no mundo: corte sem serrilhado em qualquer distancia
    float px = max(depth * length(h_ray_y.xyz) * 2.0 * h_vp.w, 0.05);
    float filled = best >= 0 ? saturate((cut - h) / px + 0.5) : 1.0;
    bool cutting = best >= 0;
    // arma 1a pessoa: municao/recarga ao longo do comprimento (coronha enche primeiro)
    [branch] if (best < 0 && vm && a_wpn.z >= 0.0)
    {
        float3 lp = ghost_qinv(a_vmq, a_eye.xyz + P_vm - a_vm.xyz);
        h = lp.x;
        cut = lerp(a_wpn.x, a_wpn.y, a_wpn.z);
        px = max(depth * length(h_ray_y.xyz) * a_vm.w * 2.0 * h_vp.w, 0.02);
        filled = saturate((cut - h) / px + 0.5);
        hp = a_wpn.z;
        flash = a_wpn.w;
        cutting = true;
    }
    float3 base = lerp(h_empty.rgb, fillc.rgb, filled);
    float alpha = lerp(lerp(0.10, 0.45, filled), 1.0, rim) * lerp(h_empty.a, fillc.a, filled);
    float3 col = base * (0.7 + 1.6 * rim);
    // linha do corte: acesa, mais forte logo apos o hit
    float band = (cutting && hp > 0.001 && hp < 0.999) ? saturate(1.0 - abs(h - cut) / max(best >= 0 ? 1.2 : 0.5, px * 1.5)) : 0.0;
    band *= 0.55 + 0.45 * flash;
    col = lerp(col, (fillc.rgb * 0.5 + 0.5) * 2.5, band);
    alpha = max(alpha, band * 0.95);
    // a parte que acabou de esvaziar pisca branco e apaga
    col += h_empty.rgb * flash * (1.0 - filled) * 0.6;
    return float4(col, saturate(alpha));
}
)";

        struct ghost_constants
        {
            float vp[ 4 ];
            float ray_c[ 4 ];
            float ray_x[ 4 ];
            float ray_y[ 4 ];
            float empty[ 4 ];
            float def[ 4 ];
        };
        static_assert( sizeof( ghost_constants ) == 6 * 16 );

        struct fill_constants
        {
            float vp[ 4 ];
            float ray_c[ 4 ];
            float ray_x[ 4 ];
            float ray_y[ 4 ];
            float p[ 4 ];
            float flow[ 4 ];
            float p2[ 4 ];
            float edge[ 4 ];
        };
        static_assert( sizeof( fill_constants ) == 8 * 16 );

        struct anchor_constants
        {
            float eye[ 4 ];
            float vm[ 4 ];
            float vmq[ 4 ];
            float vmi[ 4 ];
            float obj[ k_fill_anchors ][ 4 ];
            // ghost hp (o fill nao declara: cbuffer maior que o declarado e' valido)
            float hp[ k_fill_anchors ][ 4 ];                  // x vida mostrada 0..1, y topo, z flash, w local
            float col[ k_fill_anchors ][ 4 ];                 // rgb linear da vida, a opacidade
            float wpn[ 4 ];                                   // arma 1a pessoa: x0, x1, municao (<0 = sem), flash
        };
        static_assert( sizeof( anchor_constants ) == ( 5 + 3 * k_fill_anchors ) * 16 );
        constexpr UINT k_anchor_cb_slot{ 12 };
        constexpr UINT k_fill_cb_slot{ 13 };
        constexpr UINT k_fill_srv_slot{ 60 };
        constexpr UINT k_fill_smp_slot{ 15 };

        struct materials_state
        {
            std::atomic<bool> enabled{};                      // algum preset usa marcador
            std::array<material_slot, sm::k_slot_count> slots{};
            std::array<ID3D11PixelShader*, std::size( sky_embedded::k_packs )> programs{};
            std::array<bool, std::size( sky_embedded::k_packs )> program_failed{};
            std::array<srv_cache_entry, 4096> cache{};
            std::uint64_t cache_frame{};
            ID3D11Buffer* cb{};
            unsigned sec_swaps{};
            unsigned sec_renders{};
            std::chrono::steady_clock::time_point next_log{};
            bool logged_first{};

            // ── fill (render thread) ──
            ID3D11PixelShader* fill_ps{};
            bool fill_tried{};
            ID3D11Buffer* fill_cb{};
            ID3D11SamplerState* fill_smp{};
            int fill_marker{ -1 };                            // slot do marcador ligado no PS agora
            UINT fill_reg{ 0xffffffffu };                     // registrador t# onde ele esta
            bool fill_srgb{};
            const void* fill_owner_ps{};                      // PS do 1o draw com o marcador (guarda)
            bool fill_swapped{};
            ID3D11PixelShader* fill_saved_ps{};
            ID3D11Buffer* fill_saved_cb{};
            ID3D11ShaderResourceView* fill_saved_srv{};
            ID3D11SamplerState* fill_saved_smp{};
            ID3D11Buffer* fill_saved_anchor_cb{};
            ID3D11Buffer* anchor_cb{};
            anchor_constants anchors{};
            bool anchors_dirty{};
            float rays[ 3 ][ 4 ]{};                           // ray_c/x/y do frame
            bool rays_ok{};
            std::array<std::atomic<std::int64_t>, sm::k_slot_count> fill_block_ms{};
            float flow_time{};
            unsigned sec_fills{};
            bool logged_fill{};

            // ── ghost hp (render thread) ──
            ID3D11PixelShader* ghost_ps{};
            ID3D11Buffer* ghost_cb{};
            bool ghost_bound{};                               // marcador do ghost ligado agora
            UINT ghost_reg{ 0xffffffffu };
            const void* ghost_owner_ps{};
            float ghost_empty[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
            float ghost_def[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
            unsigned sec_ghost{};
            bool logged_ghost{};
        } g_mat{};

        std::int64_t steady_ms( )
        {
            return std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
        }

        // ── ancoras do fill fixo (Present, 1x por frame) ──
        std::uintptr_t anchor_lookup( std::uint32_t handle )
        {
            return ( handle && handle != 0xffffffffu ) ? systems::g_entities.lookup( handle ) : 0;
        }

        // arma de 1a pessoa: osso do C_CS2HudModelWeapon (a entidade fica no olho; a arma e'
        // desenhada pelos ossos). O corpo e' skinado no osso 1 "weapon_offset" (filho do
        // "weapon", raio 0 = sem vertice); a animacao de tiro/recarga mexe o weapon_offset
        // em relacao ao weapon — na pistola o coice e' grande e o corte ancorado no osso 0
        // ficava pra tras e voltava. Bind do osso 1 = osso 0 (pos 0, identidade) em todas
        // as armas, entao os limites do ghost_weapon_bounds valem igual. Dual Berettas:
        // osso 1 e' weapon_hand_l (20 u ao lado) -> fica no 0.
        struct vm_bone
        {
            math::vector3 position{};
            float scale{};
            float q[ 4 ]{};
        };
        static_assert( sizeof( vm_bone ) == 0x20 );

        std::uint16_t active_weapon_def( std::uintptr_t pawn )
        {
            const auto services = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ).value_or( 0 );
            const auto weapon = services ? anchor_lookup( memory::safe_read<std::uint32_t>( services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) ).value_or( 0 ) ) : 0;
            if ( !weapon ) return 0;
            return memory::safe_read<std::uint16_t>( weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash )
                                                     + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 );
        }

        bool valid_vm_bone( const std::optional<vm_bone>& b )
        {
            if ( !b || !std::isfinite( b->position.x ) || !std::isfinite( b->position.y ) || !std::isfinite( b->position.z ) ) return false;
            if ( b->position.x == 0.0f && b->position.y == 0.0f && b->position.z == 0.0f ) return false;
            const auto len = b->q[ 0 ] * b->q[ 0 ] + b->q[ 1 ] * b->q[ 1 ] + b->q[ 2 ] * b->q[ 2 ] + b->q[ 3 ] * b->q[ 3 ];
            return len > 0.5f && len < 1.5f;
        }

        bool viewmodel_point( vm_bone& out )
        {
            const auto local = systems::g_local.get( );
            if ( !local.pawn || !local.is_alive ) return false;
            constexpr std::uint16_t k_def_elite{ 2 };
            const bool use_offset = active_weapon_def( local.pawn ) != k_def_elite;
            const auto arms = anchor_lookup( memory::safe_read<std::uint32_t>( local.pawn + SCHEMA( "C_CSPlayerPawn", "m_hHudModelArms"_hash ) ).value_or( 0 ) );
            if ( !arms ) return false;
            const auto node = memory::safe_read<std::uintptr_t>( arms + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
            if ( !node ) return false;
            auto child = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pChild"_hash ) ).value_or( 0 );
            for ( int guard = 0; child > 0x10000 && guard < 64; ++guard )
            {
                const auto owner = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
                const auto name = owner > 0x10000 ? systems::g_entities.get_schema_name( owner ) : nullptr;
                if ( name && fnv1a::runtime_hash( name ) == "C_CS2HudModelWeapon"_hash )
                {
                    const auto wnode = memory::safe_read<std::uintptr_t>( owner + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
                    const auto cache = wnode ? memory::safe_read<std::uintptr_t>( wnode + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + 0x80 ).value_or( 0 ) : 0;
                    const auto root = cache ? memory::safe_read<vm_bone>( cache ) : std::nullopt;
                    if ( valid_vm_bone( root ) )
                    {
                        out = *root;
                        // osso 1 so se estiver colado no 0 (o coice afasta poucas unidades)
                        const auto body = use_offset ? memory::safe_read<vm_bone>( cache + sizeof( vm_bone ) ) : std::nullopt;
                        if ( valid_vm_bone( body ) )
                        {
                            const auto d = body->position - root->position;
                            if ( d.x * d.x + d.y * d.y + d.z * d.z < 12.0f * 12.0f ) out = *body;
                        }
                        return true;
                    }
                }
                child = memory::safe_read<std::uintptr_t>( child + SCHEMA( "CGameSceneNode", "m_pNextSibling"_hash ) ).value_or( 0 );
            }
            return false;
        }

        // cor do layer que usa o ghost hp nessa config (primary > secondary > overlay)
        bool ghost_layer_color( const settings::esp::chams_config& c, float out[ 4 ] )
        {
            using ids = settings::esp::cham_ids;
            for ( const auto* l : { &c.primary, &c.secondary, &c.overlay } )
            {
                if ( !l->enabled.value || settings::esp::to_visible_cham( l->material.value ) != ids::ghost_hp ) continue;
                const xdraw::color& v = l->color.value;
                out[ 0 ] = srgb_to_linear( v.r / 255.0f );
                out[ 1 ] = srgb_to_linear( v.g / 255.0f );
                out[ 2 ] = srgb_to_linear( v.b / 255.0f );
                out[ 3 ] = v.a / 255.0f;
                return true;
            }
            return false;
        }

        // vida mostrada por pawn: desce suave (nao salta) + flash no hit
        struct ghost_track
        {
            std::uintptr_t pawn{};
            float shown{ 1.0f };
            int last{ -1 };
            float flash{};
            std::uint64_t seen{};
        };
        std::array<ghost_track, 64> g_ghost_tracks{};

        ghost_track& ghost_track_for( std::uintptr_t pawn, std::uint64_t frame )
        {
            ghost_track* free_slot = nullptr;
            ghost_track* oldest = &g_ghost_tracks[ 0 ];
            for ( auto& t : g_ghost_tracks )
            {
                if ( t.pawn == pawn ) return t;
                if ( !t.pawn || frame - t.seen > 600 ) { if ( !free_slot ) free_slot = &t; continue; }
                if ( t.seen < oldest->seen ) oldest = &t;
            }
            auto& t = free_slot ? *free_slot : *oldest;
            t = {};
            t.pawn = pawn;
            return t;
        }

        // ghost hp na arma de 1a pessoa: nivel = municao no pente; recarregando sobe ate
        // cheio no tempo da recarga (fim = m_nNextPrimaryAttackTick, so networkado pro dono).
        struct ghost_weapon_state
        {
            std::uintptr_t weapon{};
            bool reloading{};
            float start_level{};
            std::chrono::steady_clock::time_point start{};
            float duration{ 2.5f };
            float shown{ -1.0f };
            float flash{};
            int last_clip{ -1 };
        } g_ghost_weapon{};

        void ghost_weapon_level( std::uintptr_t pawn, std::uintptr_t controller, float dt, float out[ 4 ] )
        {
            out[ 2 ] = -1.0f;
            auto& st = g_ghost_weapon;
            std::uintptr_t weapon{};
            if ( const auto services = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) ).value_or( 0 ) )
                weapon = anchor_lookup( memory::safe_read<std::uint32_t>( services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) ).value_or( 0 ) );
            const auto vdata = weapon ? memory::safe_read<std::uintptr_t>( weapon + SCHEMA( "C_BaseEntity", "m_nSubclassID"_hash ) + 0x8 ).value_or( 0 ) : 0;
            const int max_clip = vdata ? memory::safe_read<int>( vdata + SCHEMA( "CBasePlayerWeaponVData", "m_iMaxClip1"_hash ) ).value_or( 0 ) : 0;
            if ( !weapon || max_clip <= 0 || max_clip > 1000 )
            {
                st = {};
                return;
            }
            const auto def = memory::safe_read<std::uint16_t>( weapon + SCHEMA( "C_EconEntity", "m_AttributeManager"_hash ) + SCHEMA( "C_AttributeContainer", "m_Item"_hash )
                                                              + SCHEMA( "C_EconItemView", "m_iItemDefinitionIndex"_hash ) ).value_or( 0 );
            const int clip = std::clamp( memory::safe_read<int>( weapon + SCHEMA( "C_BasePlayerWeapon", "m_iClip1"_hash ) ).value_or( max_clip ), 0, max_clip );
            const bool in_reload = memory::safe_read<bool>( weapon + SCHEMA( "C_CSWeaponBase", "m_bInReload"_hash ) ).value_or( false );
            const float clip_level = static_cast< float >( clip ) / static_cast< float >( max_clip );
            const auto now = std::chrono::steady_clock::now( );
            if ( weapon != st.weapon )
            {
                st = {};
                st.weapon = weapon;
                st.shown = clip_level;
                st.last_clip = clip;
                diag::writef( diag::level::info, "[ghost hp] weapon def %u clip %d/%d bounds %s", def, clip, max_clip,
                              ghost_weapon_bounds::find( def ) ? "table" : "fallback" );
            }
            if ( in_reload && !st.reloading )
            {
                st.reloading = true;
                st.start = now;
                st.start_level = st.shown;
                st.duration = 2.5f;
                const int tick_base = controller ? memory::safe_read<int>( controller + SCHEMA( "CBasePlayerController", "m_nTickBase"_hash ) ).value_or( 0 ) : 0;
                const int next_tick = memory::safe_read<int>( weapon + SCHEMA( "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"_hash ) ).value_or( 0 );
                if ( tick_base > 0 && next_tick > tick_base )
                {
                    const float r = static_cast< float >( next_tick - tick_base ) * cstypes::tick_interval;
                    if ( r >= 0.3f && r <= 6.0f ) st.duration = r;
                }
            }
            else if ( !in_reload && st.reloading )
            {
                st.reloading = false;
                if ( clip > st.last_clip ) st.flash = 1.0f;   // recarga completou
            }
            if ( !st.reloading && clip < st.last_clip ) st.flash = std::max( st.flash, 0.6f );
            st.last_clip = clip;

            float target = clip_level;
            if ( st.reloading )
            {
                const float t = std::clamp( std::chrono::duration<float>( now - st.start ).count( ) / st.duration, 0.0f, 1.0f );
                target = st.start_level + ( 1.0f - st.start_level ) * t;
            }
            st.shown += ( target - st.shown ) * std::min( 1.0f, dt * ( st.reloading ? 20.0f : 12.0f ) );
            st.flash = std::max( 0.0f, st.flash - dt * 2.5f );

            const auto* b = ghost_weapon_bounds::find( def );
            out[ 0 ] = b ? b->x0 : -15.0f;   // sem entrada (AUG / modelo novo): rifle medio
            out[ 1 ] = b ? b->x1 : 24.0f;
            out[ 2 ] = std::clamp( st.shown, 0.0f, 1.0f );
            out[ 3 ] = st.flash;
        }

        void update_anchors( )
        {
            anchor_constants a{};
            if ( !g_mat.rays_ok || !systems::g_view.has_camera( ) ) return;
            // olho da MESMA world->clip dos raios: M[0,1,3] * (eye, 1) = 0 -> eye = -inv * t
            // (g_view.origin( ) vinha de outro instante: andar com WASD deslizava a textura)
            {
                const auto m = systems::g_view.matrix( );
                const float t0 = m[ 0 ][ 3 ], t1 = m[ 1 ][ 3 ], t2 = m[ 3 ][ 3 ];
                for ( int i = 0; i < 3; ++i )
                    a.eye[ i ] = -( g_mat.rays[ 1 ][ i ] * t0 + g_mat.rays[ 2 ][ i ] * t1 + g_mat.rays[ 0 ][ i ] * t2 );
                if ( !std::isfinite( a.eye[ 0 ] ) || !std::isfinite( a.eye[ 1 ] ) || !std::isfinite( a.eye[ 2 ] ) ) return;
            }
            int count = 0;
            float dt = 0.0f;
            {
                static std::chrono::steady_clock::time_point last{};
                const auto now = std::chrono::steady_clock::now( );
                if ( last.time_since_epoch( ).count( ) ) dt = std::clamp( std::chrono::duration<float>( now - last ).count( ), 0.0f, 0.25f );
                last = now;
            }
            const auto local = systems::g_local.get( );
            const auto& chams_cfg = settings::g_esp.m_player.m_chams;
            float def[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
            if ( !ghost_layer_color( settings::g_esp.m_viewmodel.weapon, def ) )
                ghost_layer_color( settings::g_esp.m_viewmodel.arms, def );
            std::memcpy( g_mat.ghost_def, def, sizeof( def ) );
            for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::player ) )
            {
                if ( count >= k_fill_anchors ) break;
                const auto pawn = anchor_lookup( memory::safe_read<std::uint32_t>( e.ptr + SCHEMA( "CCSPlayerController", "m_hPlayerPawn"_hash ) ).value_or( 0 ) );
                if ( !pawn ) continue;
                const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
                if ( !node ) continue;
                const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
                const auto angles = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_angAbsRotation"_hash ) );
                if ( !origin || !angles || !std::isfinite( origin->x ) || ( origin->x == 0.0f && origin->y == 0.0f && origin->z == 0.0f ) ) continue;
                const int idx = count++;
                auto& o = a.obj[ idx ];
                o[ 0 ] = origin->x;
                o[ 1 ] = origin->y;
                o[ 2 ] = origin->z;
                o[ 3 ] = angles->y * std::numbers::pi_v<float> / 180.0f;

                // ghost hp: vida (suavizada), topo pela altura do olho (agachado encolhe), cor do layer
                const int health = std::clamp( memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 100 ), 0, 100 );
                const int team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
                const float eye_z = memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) ).value_or( math::vector3{ 0.0f, 0.0f, 64.0f } ).z;
                auto& t = ghost_track_for( pawn, g.frame );
                t.seen = g.frame;
                if ( t.last < 0 ) t.shown = health / 100.0f;
                else if ( health < t.last ) t.flash = 1.0f;
                t.last = health;
                t.shown += ( health / 100.0f - t.shown ) * std::min( 1.0f, dt * 7.0f );
                t.flash = std::max( 0.0f, t.flash - dt * 2.2f );
                a.hp[ idx ][ 0 ] = std::clamp( t.shown, 0.0f, 1.0f );
                a.hp[ idx ][ 1 ] = std::isfinite( eye_z ) ? std::clamp( eye_z + 8.0f, 36.0f, 80.0f ) : 72.0f;
                a.hp[ idx ][ 2 ] = t.flash;
                const bool dead = health <= 0;
                const bool is_local = pawn == local.pawn;
                a.hp[ idx ][ 3 ] = is_local ? 1.0f : 0.0f;
                const auto& cfg = is_local ? ( dead ? chams_cfg.local_ragdoll : chams_cfg.local )
                                : local.is_this_other_team( team ) ? ( dead ? chams_cfg.enemy_ragdoll : chams_cfg.enemy )
                                : ( dead ? chams_cfg.team_ragdoll : chams_cfg.team );
                if ( !ghost_layer_color( cfg, a.col[ idx ] ) )
                    std::memcpy( a.col[ idx ], def, sizeof( def ) );
            }
            a.eye[ 3 ] = static_cast< float >( count );

            // arma 1a pessoa: osso raiz (posicao + rotacao) + escala do raio pelo FOV do viewmodel.
            // |ray_y| = tan(meio FOV vertical) da camera; viewmodel_fov e' horizontal em 4:3
            // (convencao Source) -> vertical = tan(fov/2) * 3/4.
            float k = 1.0f;
            {
                float vm_fov = 68.0f;
                if ( addresses::globals::cvar )
                    if ( const auto cv = addresses::globals::cvar->find( "viewmodel_fov"_hash ) )
                        if ( std::isfinite( cv->m_value.fl ) && cv->m_value.fl > 1.0f && cv->m_value.fl < 179.0f )
                            vm_fov = cv->m_value.fl;
                const float ry = std::sqrt( g_mat.rays[ 2 ][ 0 ] * g_mat.rays[ 2 ][ 0 ] + g_mat.rays[ 2 ][ 1 ] * g_mat.rays[ 2 ][ 1 ]
                                          + g_mat.rays[ 2 ][ 2 ] * g_mat.rays[ 2 ][ 2 ] );
                if ( ry > 1e-4f )
                    k = std::tan( vm_fov * std::numbers::pi_v<float> / 360.0f ) * 0.75f / ry;
                if ( !std::isfinite( k ) || k < 0.2f || k > 5.0f ) k = 1.0f;
                static float logged_k{ -1.0f };
                if ( std::fabs( logged_k - k ) > 0.01f )
                {
                    logged_k = k;
                    diag::writef( diag::level::info, "[shader materials] viewmodel ray scale %.3f (viewmodel_fov %.1f, camera tan %.3f)", k, vm_fov, ry );
                }
            }
            vm_bone vb{};
            if ( viewmodel_point( vb ) )
            {
                a.vm[ 0 ] = vb.position.x;
                a.vm[ 1 ] = vb.position.y;
                a.vm[ 2 ] = vb.position.z;
                for ( int i = 0; i < 4; ++i ) a.vmq[ i ] = vb.q[ i ];
                a.vmi[ 0 ] = 1.0f;
            }
            a.vm[ 3 ] = k;
            a.vmi[ 1 ] = 48.0f;
            a.wpn[ 2 ] = -1.0f;
            if ( a.vmi[ 0 ] > 0.5f && local.is_alive && local.pawn )
                ghost_weapon_level( local.pawn, local.controller, dt, a.wpn );
            g_mat.anchors = a;
            g_mat.anchors_dirty = true;
        }

        // compila o PS do fill uma vez (shader minusculo: ms, sem loop)
        void ensure_fill( )
        {
            if ( g_mat.fill_tried || !g.device ) return;
            g_mat.fill_tried = true;
            // 2026-10-12: so GetModuleHandle (ver nota em k_worker.compile acima).
            auto dll = manual_resolver::get_module( L"d3dcompiler_47.dll" );
            const auto compile = dll ? reinterpret_cast< decltype( &D3DCompile ) >( manual_resolver::get_proc( dll, "D3DCompile" ) ) : nullptr;
            ID3DBlob* code{};
            ID3DBlob* errors{};
            bool ok = compile && SUCCEEDED( compile( k_fill_hlsl, sizeof( k_fill_hlsl ) - 1, "amphs_fill", nullptr, nullptr, "main", "ps_5_0",
                                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) && code;
            ok = ok && SUCCEEDED( g.device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &g_mat.fill_ps ) );
            if ( ok )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = sizeof( fill_constants );
                D3D11_SAMPLER_DESC sd{};
                sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                ok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g_mat.fill_cb ) )
                  && SUCCEEDED( g.device->CreateSamplerState( &sd, &g_mat.fill_smp ) );
                bd.ByteWidth = sizeof( anchor_constants );
                ok = ok && SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g_mat.anchor_cb ) );
            }
            if ( !ok )
            {
                safe_release( g_mat.fill_ps );
                safe_release( g_mat.fill_cb );
                safe_release( g_mat.fill_smp );
                safe_release( g_mat.anchor_cb );
            }
            diag::writef( ok ? diag::level::info : diag::level::warning, "[shader materials] fill PS %s%s%s", ok ? "ready" : "FAILED",
                          errors ? ": " : "", errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
            safe_release( code );
            safe_release( errors );

            // ghost hp: mesmo cb de ancoras (b12), cb proprio no b13
            if ( ok )
            {
                bool gok = SUCCEEDED( compile( k_ghost_hlsl, sizeof( k_ghost_hlsl ) - 1, "amphs_ghost_hp", nullptr, nullptr, "main", "ps_5_0",
                                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) && code;
                gok = gok && SUCCEEDED( g.device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &g_mat.ghost_ps ) );
                if ( gok )
                {
                    D3D11_BUFFER_DESC bd{};
                    bd.Usage = D3D11_USAGE_DYNAMIC;
                    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    bd.ByteWidth = sizeof( ghost_constants );
                    gok = SUCCEEDED( g.device->CreateBuffer( &bd, nullptr, &g_mat.ghost_cb ) );
                }
                if ( !gok )
                {
                    safe_release( g_mat.ghost_ps );
                    safe_release( g_mat.ghost_cb );
                }
                diag::writef( gok ? diag::level::info : diag::level::warning, "[ghost hp] PS %s%s%s", gok ? "ready" : "FAILED",
                              errors ? ": " : "", errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "" );
                safe_release( code );
                safe_release( errors );
            }
        }

        void fill_restore( ID3D11DeviceContext* context )
        {
            if ( !g_mat.fill_swapped ) return;
            context->PSSetShader( g_mat.fill_saved_ps, nullptr, 0 );
            context->PSSetConstantBuffers( k_fill_cb_slot, 1, &g_mat.fill_saved_cb );
            context->PSSetShaderResources( k_fill_srv_slot, 1, &g_mat.fill_saved_srv );
            context->PSSetSamplers( k_fill_smp_slot, 1, &g_mat.fill_saved_smp );
            context->PSSetConstantBuffers( k_anchor_cb_slot, 1, &g_mat.fill_saved_anchor_cb );
            safe_release( g_mat.fill_saved_anchor_cb );
            safe_release( g_mat.fill_saved_ps );
            safe_release( g_mat.fill_saved_cb );
            safe_release( g_mat.fill_saved_srv );
            safe_release( g_mat.fill_saved_smp );
            g_mat.fill_swapped = false;
        }

        // Draw com marcador ligado: troca o PS pelo do fill (ajuste "fill" do shader).
        void fill_before_draw( ID3D11DeviceContext* context )
        {
            const int k = g_mat.fill_marker;
            if ( k < 0 || k >= sm::k_slot_count || !g_mat.fill_ps || g_mat.fill_swapped || g.swapped || g.window || context != g.immediate )
                return;
            auto& s = g_mat.slots[ k ];
            if ( !s.rendered ) return;
            const auto tune = settings::g_shader_tunes.tunes.get( k );
            if ( !tune.fill || steady_ms( ) < g_mat.fill_block_ms[ k ].load( std::memory_order_relaxed ) ) return;
            const bool sky = !sm::k_slots[ k ].square;
            const bool pinned = tune.fill_mode == 1;
            if ( !g_mat.rays_ok ) return;           // normal/contorno precisam do raio da camera

            // guarda: o marcador fica no registrador ate alguem trocar; draw com OUTRO PS
            // (outro material que nao religou o t#) nao e' nosso
            ID3D11PixelShader* current{};
            context->PSGetShader( &current, nullptr, nullptr );
            if ( !current ) return;
            if ( !g_mat.fill_owner_ps ) g_mat.fill_owner_ps = current;
            if ( current != g_mat.fill_owner_ps )
            {
                safe_release( current );
                g_mat.fill_marker = -1;
                return;
            }

            D3D11_VIEWPORT vp{};
            UINT vpn = 1;
            context->RSGetViewports( &vpn, &vp );
            if ( !vpn || vp.Width < 1.0f || vp.Height < 1.0f )
            {
                safe_release( current );
                return;
            }
            fill_constants fc{};
            fc.vp[ 0 ] = vp.TopLeftX;
            fc.vp[ 1 ] = vp.TopLeftY;
            fc.vp[ 2 ] = 1.0f / vp.Width;
            fc.vp[ 3 ] = 1.0f / vp.Height;
            std::memcpy( fc.ray_c, g_mat.rays[ 0 ], sizeof( fc.ray_c ) );
            std::memcpy( fc.ray_x, g_mat.rays[ 1 ], sizeof( fc.ray_x ) );
            std::memcpy( fc.ray_y, g_mat.rays[ 2 ], sizeof( fc.ray_y ) );
            const auto rad = std::clamp( tune.rotation, -180.0f, 180.0f ) * std::numbers::pi_v<float> / 180.0f;
            const auto frad = tune.flow_angle * std::numbers::pi_v<float> / 180.0f;
            const auto flow = std::clamp( tune.flow, 0.0f, 2.0f ) * g_mat.flow_time;
            fc.p[ 0 ] = pinned ? 1.0f : 0.0f;
            // fixo: escala 1 = textura cobre ~1/2 (ceu) ou ~1/3 (fx) da altura da tela
            fc.p[ 1 ] = ( sky ? 1.5f : 3.0f ) * std::clamp( tune.scale, 0.25f, 8.0f );
            fc.p[ 2 ] = rad;
            fc.p[ 3 ] = vp.Width / vp.Height;
            fc.flow[ 0 ] = pinned ? std::cos( frad ) * flow : flow * 0.05f;
            fc.flow[ 1 ] = pinned ? std::sin( frad ) * flow : 0.0f;
            fc.p2[ 0 ] = std::clamp( tune.offset_x, -1.0f, 1.0f );
            fc.p2[ 1 ] = std::clamp( tune.offset_y, -1.0f, 1.0f );
            fc.p2[ 2 ] = std::clamp( tune.edge, 0.0f, 2.0f );
            fc.p2[ 3 ] = std::clamp( tune.detail, 0.0f, 1.0f );
            for ( int i = 0; i < 3; ++i )
                fc.edge[ i ] = srgb_to_linear( static_cast< float >( ( tune.edge_color >> ( 8 * i ) ) & 0xFF ) / 255.0f );
            if ( !write_buffer( context, g_mat.fill_cb, &fc, sizeof( fc ) ) )
            {
                safe_release( current );
                return;
            }

            g_mat.fill_saved_ps = current; // referencia do PSGetShader
            context->PSGetConstantBuffers( k_fill_cb_slot, 1, &g_mat.fill_saved_cb );
            context->PSGetShaderResources( k_fill_srv_slot, 1, &g_mat.fill_saved_srv );
            context->PSGetSamplers( k_fill_smp_slot, 1, &g_mat.fill_saved_smp );
            context->PSGetConstantBuffers( k_anchor_cb_slot, 1, &g_mat.fill_saved_anchor_cb );
            g_mat.fill_swapped = true;
            if ( g_mat.anchors_dirty && write_buffer( context, g_mat.anchor_cb, &g_mat.anchors, sizeof( g_mat.anchors ) ) )
                g_mat.anchors_dirty = false;

            ID3D11ShaderResourceView* srv = s.srv_srgb;
            context->PSSetShader( g_mat.fill_ps, nullptr, 0 );
            context->PSSetConstantBuffers( k_fill_cb_slot, 1, &g_mat.fill_cb );
            context->PSSetShaderResources( k_fill_srv_slot, 1, &srv );
            context->PSSetSamplers( k_fill_smp_slot, 1, &g_mat.fill_smp );
            context->PSSetConstantBuffers( k_anchor_cb_slot, 1, &g_mat.anchor_cb );
            s.last_used = g.frame ? g.frame : 1;
            ++g_mat.sec_fills;
            if ( !g_mat.logged_fill )
            {
                g_mat.logged_fill = true;
                diag::writef( diag::level::info, "[shader materials] first fill draw: slot %d (%s) %s, viewport %.0fx%.0f", k, sm::k_slots[ k ].label,
                              pinned ? "pinned" : "camera", vp.Width, vp.Height );
            }
        }

        // Draw com o marcador do ghost hp: PS do ghost (b13 proprio + ancoras b12). Salva/
        // restaura pelo mesmo caminho do fill (fill_swapped / fill_restore).
        void ghost_before_draw( ID3D11DeviceContext* context )
        {
            if ( !g_mat.ghost_bound || !g_mat.ghost_ps || !g_mat.ghost_cb || !g_mat.anchor_cb || g_mat.fill_swapped || g.swapped || g.window
                 || context != g.immediate || !g_mat.rays_ok )
                return;
            ID3D11PixelShader* current{};
            context->PSGetShader( &current, nullptr, nullptr );
            if ( !current ) return;
            if ( !g_mat.ghost_owner_ps ) g_mat.ghost_owner_ps = current;
            if ( current != g_mat.ghost_owner_ps )
            {
                safe_release( current );
                g_mat.ghost_bound = false;
                return;
            }
            D3D11_VIEWPORT vp{};
            UINT vpn = 1;
            context->RSGetViewports( &vpn, &vp );
            if ( !vpn || vp.Width < 1.0f || vp.Height < 1.0f )
            {
                safe_release( current );
                return;
            }
            ghost_constants gc{};
            gc.vp[ 0 ] = vp.TopLeftX;
            gc.vp[ 1 ] = vp.TopLeftY;
            gc.vp[ 2 ] = 1.0f / vp.Width;
            gc.vp[ 3 ] = 1.0f / vp.Height;
            std::memcpy( gc.ray_c, g_mat.rays[ 0 ], sizeof( gc.ray_c ) );
            std::memcpy( gc.ray_x, g_mat.rays[ 1 ], sizeof( gc.ray_x ) );
            std::memcpy( gc.ray_y, g_mat.rays[ 2 ], sizeof( gc.ray_y ) );
            std::memcpy( gc.empty, g_mat.ghost_empty, sizeof( gc.empty ) );
            std::memcpy( gc.def, g_mat.ghost_def, sizeof( gc.def ) );
            if ( !write_buffer( context, g_mat.ghost_cb, &gc, sizeof( gc ) ) )
            {
                safe_release( current );
                return;
            }

            g_mat.fill_saved_ps = current; // referencia do PSGetShader
            context->PSGetConstantBuffers( k_fill_cb_slot, 1, &g_mat.fill_saved_cb );
            context->PSGetShaderResources( k_fill_srv_slot, 1, &g_mat.fill_saved_srv );
            context->PSGetSamplers( k_fill_smp_slot, 1, &g_mat.fill_saved_smp );
            context->PSGetConstantBuffers( k_anchor_cb_slot, 1, &g_mat.fill_saved_anchor_cb );
            g_mat.fill_swapped = true;
            if ( g_mat.anchors_dirty && write_buffer( context, g_mat.anchor_cb, &g_mat.anchors, sizeof( g_mat.anchors ) ) )
                g_mat.anchors_dirty = false;

            context->PSSetShader( g_mat.ghost_ps, nullptr, 0 );
            context->PSSetConstantBuffers( k_fill_cb_slot, 1, &g_mat.ghost_cb );
            context->PSSetConstantBuffers( k_anchor_cb_slot, 1, &g_mat.anchor_cb );
            ++g_mat.sec_ghost;
            if ( !g_mat.logged_ghost )
            {
                g_mat.logged_ghost = true;
                diag::writef( diag::level::info, "[ghost hp] first draw swapped: %d anchors, viewport %.0fx%.0f",
                              static_cast< int >( g_mat.anchors.eye[ 3 ] ), vp.Width, vp.Height );
            }
        }

        void release_material_slot( material_slot& s )
        {
            safe_release( s.srv_unorm );
            safe_release( s.srv_srgb );
            safe_release( s.rtv );
            safe_release( s.tex );
            s.rendered = false;
        }

        // Marcador? Classifica pelo recurso (sem assumir nada do SRV alem disso).
        int classify_marker( ID3D11ShaderResourceView* view, bool& srgb )
        {
            ID3D11Resource* res{};
            view->GetResource( &res );
            if ( !res ) return -1;
            ID3D11Texture2D* tex{};
            int slot = -1;
            if ( SUCCEEDED( res->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &tex ) ) ) && tex )
            {
                D3D11_TEXTURE2D_DESC d{};
                tex->GetDesc( &d );
                const bool rgba8 = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
                const int k = static_cast< int >( d.Height ) - sm::k_marker_h0;
                if ( rgba8 && d.Width == k_ghost_marker_w && d.Height == k_ghost_marker_h && d.MipLevels == 1 && d.ArraySize == 1
                     && d.SampleDesc.Count == 1 )
                {
                    slot = k_ghost_marker;
                }
                else if ( rgba8 && d.Width == features::esp::aura::k_marker_w && d.Height == features::esp::aura::k_marker_h && d.MipLevels == 1
                          && d.ArraySize == 1 && d.SampleDesc.Count == 1 )
                {
                    slot = k_aura_marker;
                }
                else if ( rgba8 && d.Width == static_cast< UINT >( sm::k_marker_w ) && d.MipLevels == 1 && d.ArraySize == 1
                     && d.SampleDesc.Count == 1 && k >= 0 && k < sm::k_slot_count )
                {
                    slot = k;
                    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
                    view->GetDesc( &sv );
                    srgb = sv.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                }
                tex->Release( );
            }
            res->Release( );
            return slot;
        }

        ID3D11PixelShader* material_program( int pack )
        {
            if ( pack < 0 || pack >= static_cast< int >( std::size( sky_embedded::k_packs ) ) ) return nullptr;
            if ( g_mat.programs[ pack ] || g_mat.program_failed[ pack ] ) return g_mat.programs[ pack ];
            const auto& e = sky_embedded::k_packs[ pack ];
            std::vector<char> code( e.tex_raw );
            bool ok = true;
            if ( sky_embedded::k_compressed )
                ok = LZ4_decompress_safe( reinterpret_cast< const char* >( e.tex ), code.data( ), static_cast< int >( e.tex_size ),
                                          static_cast< int >( e.tex_raw ) ) == static_cast< int >( e.tex_raw );
            else if ( e.tex_size == e.tex_raw ) std::memcpy( code.data( ), e.tex, e.tex_raw );
            else ok = false;
            ok = ok && SUCCEEDED( g.device->CreatePixelShader( code.data( ), code.size( ), nullptr, &g_mat.programs[ pack ] ) );
            if ( !ok )
            {
                g_mat.program_failed[ pack ] = true;
                diag::writef( diag::level::warning, "[shader materials] pack %s: texture program unusable", e.file );
            }
            return g_mat.programs[ pack ];
        }

        bool ensure_material_slot( material_slot& s, bool square )
        {
            if ( s.tex ) return true;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = k_tex_w;
            td.Height = square ? k_tex_w : k_tex_h;
            td.MipLevels = 0;                                  // cadeia completa
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if ( FAILED( g.device->CreateTexture2D( &td, nullptr, &s.tex ) ) ) return false;
            D3D11_RENDER_TARGET_VIEW_DESC rv{};
            rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = static_cast< UINT >( -1 );
            sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            bool ok = SUCCEEDED( g.device->CreateRenderTargetView( s.tex, &rv, &s.rtv ) )
                   && SUCCEEDED( g.device->CreateShaderResourceView( s.tex, &sv, &s.srv_srgb ) );
            sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            ok = ok && SUCCEEDED( g.device->CreateShaderResourceView( s.tex, &sv, &s.srv_unorm ) );
            if ( !ok ) release_material_slot( s );
            return ok;
        }

        // Present: renderiza os slots em uso (marcador ligado nos ultimos ~2 s).
        void materials_present( ID3D11DeviceContext* context )
        {
            if ( !g_mat.enabled.load( std::memory_order_relaxed ) || !g.objects_ok ) return;
            ensure_fill( );
            g_mat.fill_marker = -1;
            g_mat.fill_owner_ps = nullptr;
            g_mat.ghost_bound = false;
            g_mat.ghost_owner_ps = nullptr;
            {
                sky_constants rc{};
                g_mat.rays_ok = camera_rays( rc );
                std::memcpy( g_mat.rays[ 0 ], rc.ray_c, sizeof( g_mat.rays[ 0 ] ) );
                std::memcpy( g_mat.rays[ 1 ], rc.ray_x, sizeof( g_mat.rays[ 1 ] ) );
                std::memcpy( g_mat.rays[ 2 ], rc.ray_y, sizeof( g_mat.rays[ 2 ] ) );
                static float last_real{ -1.0f };
                const auto dt = last_real < 0.0f ? 0.0f : std::clamp( g.real_time - last_real, 0.0f, 0.25f );
                last_real = g.real_time;
                g_mat.flow_time = std::fmod( g_mat.flow_time + dt, 3600.0f );
            }
            if ( g_mat.fill_ps )
                update_anchors( );
            if ( !g_mat.cb )
            {
                D3D11_BUFFER_DESC bd{};
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                bd.ByteWidth = sizeof( sky_constants );
                if ( FAILED( g.device->CreateBuffer( &bd, nullptr, &g_mat.cb ) ) ) return;
            }
            // Ponteiro de SRV reaproveitado pelo motor depois de soltar: cache zera a cada ~1 s.
            if ( g.frame - g_mat.cache_frame > 120 )
            {
                g_mat.cache = {};
                g_mat.cache_frame = g.frame;
            }

            const auto now = std::chrono::steady_clock::now( );
            saved_state saved{};
            bool state_saved = false;
            for ( int k = 0; k < sm::k_slot_count; ++k )
            {
                auto& s = g_mat.slots[ k ];
                if ( !s.last_used || g.frame - s.last_used > k_slot_idle_frames ) continue;
                if ( s.rendered && std::chrono::duration<float>( now - s.last_render ).count( ) < 1.0f / k_tex_rate ) continue;
                const auto& info = sm::k_slots[ k ];
                ID3D11PixelShader* ps = material_program( info.pack );
                if ( !ps || !ensure_material_slot( s, info.square ) ) continue;
                const UINT th = info.square ? k_tex_w : k_tex_h;
                if ( !state_saved )
                {
                    save( context, saved );
                    state_saved = true;
                }
                // ajuste do shader (engrenagem do seletor de material do chams)
                const auto tune = settings::g_shader_tunes.tunes.get( k );
                const auto dt = s.last_real < 0.0f ? 0.0f : std::clamp( g.real_time - s.last_real, 0.0f, 1.0f );
                s.last_real = g.real_time;
                s.time = std::fmod( s.time + dt * std::clamp( tune.speed, 0.0f, 4.0f ), 3600.0f );
                const auto unpack = [ ]( std::uint32_t v, float* out )
                {
                    for ( int i = 0; i < 4; ++i ) out[ i ] = static_cast< float >( ( v >> ( 8 * i ) ) & 0xFF ) / 255.0f;
                };
                sky_constants c{};
                c.param[ 0 ] = static_cast< float >( info.sky );
                for ( int i = 1; i < k_max_params; ++i ) c.param[ i ] = 0.5f;
                unpack( tune.light, c.primary );
                unpack( tune.dark, c.secondary );
                c.frame[ 0 ] = c.frame[ 1 ] = 1024.0f;
                c.frame[ 2 ] = 1.0f / 1024.0f;
                c.sky[ 0 ] = s.time;
                c.sky[ 1 ] = info.exposure * std::clamp( tune.intensity, 0.0f, 3.0f );
                c.vp[ 2 ] = 1.0f / static_cast< float >( k_tex_w );
                c.vp[ 3 ] = 1.0f / static_cast< float >( th );
                c.rot0[ 0 ] = c.rot1[ 1 ] = c.rot2[ 2 ] = 1.0f;
                if ( !write_buffer( context, g_mat.cb, &c, sizeof( c ) ) ) continue;
                ID3D11ShaderResourceView* nulls[ 2 ]{};
                context->PSSetShaderResources( 0, 2, nulls );
                context->PSSetShader( ps, nullptr, 0 );
                context->PSSetConstantBuffers( 0, 1, &g_mat.cb );
                fullscreen( context, s.rtv, static_cast< float >( k_tex_w ), static_cast< float >( th ) );
                context->OMSetRenderTargets( 0, nullptr, nullptr );
                context->GenerateMips( s.srv_srgb );
                s.rendered = true;
                s.last_render = now;
                ++g_mat.sec_renders;
            }
            if ( state_saved ) restore( context, saved );

            if ( now >= g_mat.next_log )
            {
                if ( g_mat.next_log.time_since_epoch( ).count( ) && ( g_mat.sec_swaps || g_mat.sec_renders ) )
                    diag::writef( diag::level::info, "[shader materials] 5s: swaps=%u renders=%u fills=%u", g_mat.sec_swaps, g_mat.sec_renders, g_mat.sec_fills );
                g_mat.sec_swaps = g_mat.sec_renders = g_mat.sec_fills = 0;
                g_mat.next_log = now + std::chrono::seconds( 5 );
            }
        }

        void set3( float* o, float a, float b, float c ) { o[ 0 ] = a; o[ 1 ] = b; o[ 2 ] = c; }

        // Cor do menu (sRGB) -> linear * mul em o[0..2]; alfa em o[3] se `alpha`.
        void color_to( float* o, const config::col& col, float mul = 1.0f, bool alpha = false )
        {
            const auto v = col.value.to_float( );
            for ( int i = 0; i < 3; ++i ) o[ i ] = srgb_to_linear( v[ i ] ) * mul;
            if ( alpha ) o[ 3 ] = v[ 3 ];
        }

        // Live sky (popup "custom skies"): constantes live_* do sky_common.hlsli.
        // Camada desligada = campos zerados (o shader pula pelo zero). Cores de
        // nuvem/astro sao as do tint do mapa (cloud_color/sun_color, so rgb);
        // skybox_color tinge o gradiente da base.
        void fill_live( sky_constants& k, float dt )
        {
            auto& c = cfg( );
            constexpr float deg = std::numbers::pi_v<float> / 180.0f;
            std::memset( k.live_base, 0, sizeof( float ) * 4 * 16 );
            if ( !c.live_on( ) ) return;

            k.live_base[ 0 ] = c.shader_sky.value ? 0.0f : 1.0f;   // sem shader sky: base = gradiente
            k.live_base[ 1 ] = 1.0f;
            float tint[ 4 ]{};
            color_to( tint, c.skybox_color );
            color_to( k.live_top, c.live_sky_top );
            color_to( k.live_bottom, c.live_sky_bottom );
            for ( int i = 0; i < 3; ++i )
            {
                k.live_top[ i ] *= tint[ i ];
                k.live_bottom[ i ] *= tint[ i ];
            }

            // vento/evolucao acumulados em tempo real (pausa junto com o resto em travada)
            const float drift = clampf( c.live_cloud_drift.value, -360.0f, 360.0f, 45.0f ) * deg;
            const float speed = clampf( c.live_cloud_speed.value, 0.0f, 10.0f, 1.0f );
            g.live_wind[ 0 ] = std::fmod( g.live_wind[ 0 ] + std::cos( drift ) * speed * 0.05f * dt, 4096.0f );
            g.live_wind[ 1 ] = std::fmod( g.live_wind[ 1 ] + std::sin( drift ) * speed * 0.05f * dt, 4096.0f );
            g.live_evolve = std::fmod( g.live_evolve + speed * 0.012f * dt, 4096.0f );
            g.live_aurora_t = std::fmod( g.live_aurora_t + clampf( c.live_aurora_speed.value, 0.0f, 10.0f, 1.0f ) * dt, 3600.0f );

            if ( c.live_clouds.value )
            {
                k.live_cloud[ 0 ] = clampf( c.live_cloud_cover.value, 0.0f, 1.0f, 0.45f );
                k.live_cloud[ 1 ] = 1.6f / clampf( c.live_cloud_size.value, 0.1f, 8.0f, 1.0f );
                color_to( k.live_cloud_col, c.cloud_color );
                k.live_cloud_col[ 3 ] = clampf( c.live_cloud_opacity.value, 0.0f, 1.0f, 1.0f );
                k.live_cloud2[ 0 ] = clampf( c.live_cloud_softness.value, 0.0f, 1.0f, 0.35f );
                k.live_cloud2[ 1 ] = clampf( c.live_cloud_brightness.value, 0.0f, 4.0f, 1.0f );
                k.live_cloud2[ 2 ] = clampf( c.live_cloud_horizon.value, 0.0f, 1.0f, 0.3f );
            }
            k.live_cloud[ 2 ] = g.live_wind[ 0 ];
            k.live_cloud[ 3 ] = g.live_wind[ 1 ];
            k.live_cloud2[ 3 ] = g.live_evolve;
            k.live_misc[ 1 ] = static_cast< float >( std::clamp( c.live_cloud_style.value, 0, 2 ) );
            k.live_misc[ 2 ] = drift;

            k.live_storm[ 2 ] = g.real_time;
            if ( c.live_storm.value )
            {
                k.live_storm[ 0 ] = clampf( c.live_storm_flashes.value, 0.0f, 5.0f, 0.4f );
                k.live_storm[ 1 ] = clampf( c.live_storm_power.value, 0.0f, 8.0f, 1.0f );
                k.live_storm[ 3 ] = clampf( c.live_storm_darkness.value, 0.0f, 1.0f, 0.6f );
                k.live_misc[ 0 ] = c.live_storm_bolts.value ? 1.0f : 0.0f;
                // tempestade fecha o ceu: nuvens extras mesmo com "clouds" desligado
                k.live_misc[ 3 ] = 0.15f + 0.35f * k.live_storm[ 3 ];
                if ( !c.live_clouds.value )
                {
                    k.live_cloud[ 1 ] = 1.6f;
                    set3( k.live_cloud_col, 0.8f, 0.82f, 0.86f );
                    k.live_cloud_col[ 3 ] = 1.0f;
                    k.live_cloud2[ 0 ] = 0.45f;
                    k.live_cloud2[ 1 ] = 1.0f;
                    k.live_cloud2[ 2 ] = 0.3f;
                }
            }

            // direcao do astro sempre preenchida (arco-iris usa mesmo com o astro escondido).
            // "match map light": onde esta a luz real do mapa; sem sol visto, cai no custom.
            float map_dir[ 3 ]{};
            if ( c.live_orb_position.value == 0 && g_scene.sun_world_dir( map_dir ) )
            {
                const float len = std::sqrt( map_dir[ 0 ] * map_dir[ 0 ] + map_dir[ 1 ] * map_dir[ 1 ] + map_dir[ 2 ] * map_dir[ 2 ] );
                set3( k.live_orb, map_dir[ 0 ] / len, map_dir[ 1 ] / len, map_dir[ 2 ] / len );
            }
            else
            {
                const float oh = clampf( c.live_orb_height.value, -90.0f, 90.0f, 35.0f ) * deg;
                const float oa = clampf( c.live_orb_direction.value, -360.0f, 360.0f, 120.0f ) * deg;
                set3( k.live_orb, std::cos( oh ) * std::cos( oa ), std::cos( oh ) * std::sin( oa ), std::sin( oh ) );
            }
            if ( c.live_orb.value )
            {
                k.live_orb[ 3 ] = 0.03f * clampf( c.live_orb_size.value, 0.1f, 10.0f, 1.0f );
                color_to( k.live_orb_col, c.sun_color, clampf( c.live_orb_brightness.value, 0.0f, 50.0f, 6.0f ) );
                k.live_orb_col[ 3 ] = clampf( c.live_orb_glow.value, 0.0f, 4.0f, 0.6f );
                k.live_orb2[ 0 ] = static_cast< float >( std::clamp( c.live_orb_style.value, 0, 2 ) );
                k.live_orb2[ 1 ] = clampf( c.live_orb_phase.value, 0.0f, 1.0f, 0.5f );
            }

            if ( c.live_aurora.value )
            {
                k.live_aurora[ 0 ] = clampf( c.live_aurora_strength.value, 0.0f, 8.0f, 1.0f );
                k.live_aurora[ 2 ] = clampf( c.live_aurora_height.value, 0.1f, 5.0f, 1.0f );
                k.live_aurora[ 3 ] = clampf( c.live_aurora_wave.value, 0.0f, 4.0f, 1.0f );
                color_to( k.live_aurora_a, c.live_aurora_color_a );
                color_to( k.live_aurora_b, c.live_aurora_color_b );
            }
            k.live_aurora[ 1 ] = g.live_aurora_t * 8.0f;

            if ( c.live_meteors.value ) k.live_fx[ 0 ] = clampf( c.live_meteor_rate.value, 0.01f, 10.0f, 0.5f );
            if ( c.live_stars.value ) k.live_fx[ 1 ] = clampf( c.live_stars_amount.value, 0.0f, 1.0f, 0.6f );
            if ( c.live_horizon.value )
            {
                k.live_fx[ 2 ] = clampf( c.live_horizon_glow.value, 0.0f, 4.0f, 1.0f );
                color_to( k.live_fx_col, c.live_horizon_color );
                k.live_fx_col[ 3 ] = clampf( c.live_haze.value, 0.0f, 1.0f, 0.0f );
            }
            if ( c.live_rainbow.value ) k.live_fx[ 3 ] = clampf( c.live_rainbow_strength.value, 0.0f, 2.0f, 0.6f );
        }

        // Tempo continuo pros materiais mesmo com o shader sky desligado.
        void advance_real_time( )
        {
            static std::chrono::steady_clock::time_point last{};
            const auto now = std::chrono::steady_clock::now( );
            float dt = last.time_since_epoch( ).count( ) ? std::chrono::duration<float>( now - last ).count( ) : 0.0f;
            last = now;
            if ( !( dt > 0.0f && dt < 0.25f ) ) dt = 0.0f;
            g.real_time += dt;
            if ( g.real_time > 7200.0f ) g.real_time -= 7200.0f;
        }

    } // namespace

    // ── Present ──────────────────────────────────────────────────────────────

    void on_present( ID3D11Device* device, ID3D11DeviceContext* context )
    {
        ++g.frame;
        // Janela do frame anterior nunca vaza (callback de fim perdido).
        g.window = false;
        if ( g.swapped && context ) restore_swap( context );

        advance_real_time( );
        if ( g_mat.enabled.load( std::memory_order_relaxed ) && device && context && ensure_objects( device, context ) )
            materials_present( context );

        auto& c = cfg( );
        // Config antiga com o "animated skybox" (aposentado) ligado: liga o shader
        // sky no pack amphs skies, no ceu de mesmo nome do set que estava escolhido.
        if constexpr ( k_animated_skybox_retired )
        {
            if ( c.animated_skybox.value )
            {
                std::string old_name{};
                const auto& sets = g_scene.get_anim_skyboxes( );
                const int idx = c.selected_anim_skybox.value;
                if ( idx >= 0 && idx < static_cast< int >( sets.size( ) ) ) old_name = sets[ idx ].display_name;
                c.animated_skybox.value = false;
                c.shader_sky.value = true;
                c.shader_sky_pack.value = "amphs_skies";
                sync_params( );
                if ( const auto* p = selected( ); p && p->key == "amphs_skies" )
                {
                    const auto lower = [ ]( std::string s ) { for ( auto& ch : s ) ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) ); return s; };
                    for ( std::size_t i = 0; i < p->sky_names.size( ); ++i )
                        if ( !old_name.empty( ) && lower( p->sky_names[ i ] ) == lower( old_name ) ) param_values( )[ 0 ] = static_cast< float >( i );
                    sync_params( );
                }
                diag::writef( diag::level::info, "[sky shader] animated skybox retired: migrated \"%s\" to shader sky", old_name.c_str( ) );
            }
        }
        g.enabled = c.shader_sky.value || c.live_on( );
        sync_params( );
        const auto* pack = selected( );
        if ( !g.enabled || !pack || !device || !context )
        {
            g.layer_hooks = g.want_screen = false;
            return;
        }
        g.draw_hooks = true;   // hooks de draw ficam instalados dali pra frente
        if ( !ensure_objects( device, context ) )
        {
            set_status( "error: D3D objects", true );
            g.layer_hooks = g.want_screen = false;
            return;
        }

        update_program( *pack );
        g.draw_timer.create( device );
        g.cube_timer.create( device );
        g.draw_timer.poll( context );
        g.cube_timer.poll( context );

        // So realtime (2026-10-09, opcao saiu do menu): config antiga em cached e'
        // ignorada. O caminho do cubemap continua no codigo, desligado.
        g.quality = 0;
        // So o ceu do mapa (2026-10-09): o caminho de tela pintava por cima de
        // particulas e custava caro — usuario mandou tirar. shader_sky_path da
        // config fica ignorado; o codigo do caminho de tela continua, desligado.
        g.path = 1;
        g.resolution = resolution_for( *pack );
        g.animated = pack->animated;

        // Tempo: pausa em travadas (> 250 ms), volta em 2 h (precisao do float).
        const auto now = std::chrono::steady_clock::now( );
        float dt = g.last.time_since_epoch( ).count( ) ? std::chrono::duration<float>( now - g.last ).count( ) : 0.0f;
        g.last = now;
        if ( !( dt > 0.0f && dt < 0.25f ) ) dt = 0.0f;
        // real_time anda em advance_real_time( ) (materiais usam com o ceu desligado).
        if ( g.animated )
        {
            g.time += dt * clampf( c.shader_sky_speed.value, 0.0f, 10.0f, 1.0f );
            if ( g.time > 7200.0f ) g.time -= 7200.0f;
        }
        else
        {
            g.time = 0.0f;
        }

        // Constantes que nao dependem da camera (camera entra no ponto do draw).
        auto& k = g.c;
        const float* values = param_values( );
        for ( int i = 0; i < k_max_params; ++i ) k.param[ i ] = std::isfinite( values[ i ] ) ? values[ i ] : 0.0f;
        const auto p = c.shader_sky_primary.value.to_float( );
        const auto s = c.shader_sky_secondary.value.to_float( );
        for ( int i = 0; i < 3; ++i )
        {
            k.primary[ i ] = srgb_to_linear( p[ i ] );
            k.secondary[ i ] = srgb_to_linear( s[ i ] );
        }
        k.primary[ 3 ] = p[ 3 ];
        k.secondary[ 3 ] = s[ 3 ];
        const float res = static_cast< float >( g.resolution );
        k.frame[ 0 ] = k.frame[ 1 ] = res;
        k.frame[ 2 ] = 1.0f / res;
        k.frame[ 3 ] = static_cast< float >( g.frame % 100000 );
        k.sky[ 0 ] = g.time;
        k.sky[ 1 ] = clampf( c.shader_sky_brightness.value, 0.0f, 64.0f, 1.0f );
        // Live sky: ceu parado (nada gira; nuvens andam com o vento, nao com o domo).
        const float spin = c.live_on( ) ? 0.0f : clampf( c.shader_sky_spin.value, -90.0f, 90.0f, 0.0f );
        fill_rotation( k, clampf( c.shader_sky_rotation.value, -360.0f, 360.0f, 0.0f ) + spin * g.real_time,
                       clampf( c.shader_sky_tilt.value, -90.0f, 90.0f, 0.0f ) );
        fill_live( k, dt );
        g.cb_dirty = true;

        if ( g.quality == 1 ) update_cube( context );

        const bool ready = active_ps( ) != nullptr;
        const bool engine_seen = g.last_engine_frame != 0 && g.frame - g.last_engine_frame <= 30;
        g.layer_hooks = ready && g.path != 2;
        g.want_screen = ready && systems::g_view.has_camera( ) && !misc::performance::postfx_disabled( )
                     && ( g.path == 2 || ( g.path == 0 && !engine_seen ) );
        if ( g.want_screen ) postfx_depth::request( );
        ++g.sec_frames;
        compose_status( engine_seen );
        log_second( engine_seen );
    }

    bool wants_present_pass( ) { return g.enabled && g.want_screen; }

    void apply_present_pass( ID3D11Device* device, ID3D11DeviceContext* context,
                             ID3D11RenderTargetView* rtv, ID3D11Texture2D* back_buffer )
    {
        if ( !wants_present_pass( ) || !device || !context || !rtv || !back_buffer || !g.objects_ok ) return;
        ID3D11PixelShader* ps = active_ps( );
        if ( !ps ) return;
        if ( !postfx_depth::prepare( device, context, back_buffer ) || !postfx_depth::has_depth( ) ) return;

        D3D11_TEXTURE2D_DESC bd{};
        back_buffer->GetDesc( &bd );
        if ( bd.SampleDesc.Count != 1 ) return;
        if ( !g.sky_tex || g.screen_desc.Width != bd.Width || g.screen_desc.Height != bd.Height || g.screen_desc.Format != bd.Format )
        {
            release_screen( );
            D3D11_TEXTURE2D_DESC td{};
            td.Width = bd.Width;
            td.Height = bd.Height;
            td.MipLevels = td.ArraySize = 1;
            td.SampleDesc.Count = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            bool ok = SUCCEEDED( device->CreateTexture2D( &td, nullptr, &g.sky_tex ) )
                   && SUCCEEDED( device->CreateRenderTargetView( g.sky_tex, nullptr, &g.sky_rtv ) )
                   && SUCCEEDED( device->CreateShaderResourceView( g.sky_tex, nullptr, &g.sky_srv ) );
            td.Format = bd.Format;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ok = ok && SUCCEEDED( device->CreateTexture2D( &td, nullptr, &g.copy_tex ) );
            // Backbuffer TYPELESS/SRGB: SRV no formato UNORM equivalente.
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            switch ( bd.Format )
            {
            case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; break;
            case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM; break;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS: sv.Format = DXGI_FORMAT_R10G10B10A2_UNORM; break;
            default: sv.Format = bd.Format; break;
            }
            ok = ok && SUCCEEDED( device->CreateShaderResourceView( g.copy_tex, &sv, &g.copy_srv ) );
            if ( !ok )
            {
                release_screen( );
                return;
            }
            g.screen_desc = bd;
        }

        sky_constants k = g.c;
        if ( !camera_rays( k ) ) return;
        k.vp[ 0 ] = k.vp[ 1 ] = 0.0f;
        k.vp[ 2 ] = 1.0f / static_cast< float >( bd.Width );
        k.vp[ 3 ] = 1.0f / static_cast< float >( bd.Height );
        k.sky[ 2 ] = 1.0f;
        k.sky[ 3 ] = postfx_depth::constants( ).state[ 2 ];
        if ( !write_buffer( context, g.cb, &k, sizeof( k ) ) ) return;
        g.cb_dirty = true;
        const composite_constants cc{ 1.0f, 0.0f, 0.0f, 0.0f };
        if ( !write_buffer( context, g.composite_cb, &cc, sizeof( cc ) ) ) return;

        context->CopyResource( g.copy_tex, back_buffer );
        if ( !postfx_depth::bind( context ) ) return;
        g.draw_timer.begin( context );

        // 1) ceu HDR so nos pixels de ceu (t4 = profundidade linear do postfx_depth).
        context->PSSetShader( ps, nullptr, 0 );
        context->PSSetConstantBuffers( 0, 1, &g.cb );
        ID3D11ShaderResourceView* srv0[ 2 ]{ g.quality == 1 ? g.cube_srv : nullptr, nullptr };
        context->PSSetShaderResources( 0, 2, srv0 );
        context->PSSetSamplers( 0, 1, &g.linear );
        fullscreen( context, g.sky_rtv, static_cast< float >( bd.Width ), static_cast< float >( bd.Height ) );

        // 2) composicao no backbuffer (mascara de HUD + tonemap).
        context->OMSetRenderTargets( 0, nullptr, nullptr );
        ID3D11ShaderResourceView* srv1[ 2 ]{ g.copy_srv, g.sky_srv };
        context->PSSetShader( g.ps_composite, nullptr, 0 );
        context->PSSetConstantBuffers( 0, 1, &g.composite_cb );
        context->PSSetShaderResources( 0, 2, srv1 );
        fullscreen( context, rtv, static_cast< float >( bd.Width ), static_cast< float >( bd.Height ) );

        ID3D11ShaderResourceView* nulls[ 2 ]{};
        context->PSSetShaderResources( 0, 2, nulls );
        g.draw_timer.end( context );
        postfx_depth::unbind( context );
        ++g.sec_screen;
    }

    // ── janela do ceu do motor (render thread) ────────────────────────────────

    bool wants_layer_hooks( ) { return g.enabled && g.layer_hooks; }

    void on_sky_layer_begin( )
    {
        if ( !g.enabled || !g.layer_hooks || g.path == 2 || !g.objects_ok ) return;
        if ( !camera_rays( g.c ) ) return;
        g.c.sky[ 2 ] = 0.0f;
        g.c.sky[ 3 ] = 0.0f;
        g.cb_dirty = true;
        g.window = true;
        g.window_rt = nullptr;
        g.window_vs = nullptr;
        g.window_draws = 0;
        ++g.sec_windows;
    }

    void on_sky_layer_end( ) { g.window = false; }

    bool wants_draw_hooks( ) { return g.draw_hooks || g_mat.fill_ps; }

    void on_before_draw( ID3D11DeviceContext* context )
    {
        ghost_before_draw( context );
        if ( !g_mat.fill_swapped ) fill_before_draw( context );
        if ( g_mat.fill_swapped ) return;
        if ( !g.window || g.swapped || context != g.immediate ) return;
        ID3D11PixelShader* ps = active_ps( );
        if ( !ps ) return;

        // Janela vazada (fim perdido): draw em outro alvo ou com outro VS que o
        // do ceu ja nao e' ceu -> fecha a janela e desenha o original.
        const void* draw_rt{};
        const void* draw_vs{};
        {
            ID3D11RenderTargetView* rtv{};
            context->OMGetRenderTargets( 1, &rtv, nullptr );
            if ( rtv )
            {
                ID3D11Resource* res{};
                rtv->GetResource( &res );
                draw_rt = res;
                safe_release( res );
                rtv->Release( );
            }
            ID3D11VertexShader* vs{};
            context->VSGetShader( &vs, nullptr, nullptr );
            draw_vs = vs;
            safe_release( vs );
        }
        if ( !draw_rt || g.window_draws >= k_max_window_draws
             || ( g.window_draws && ( draw_rt != g.window_rt || draw_vs != g.window_vs ) ) )
        {
            g.window = false;
            ++g.sec_leaks;
            return;
        }
        if ( !g.window_draws )
        {
            g.window_rt = draw_rt;
            g.window_vs = draw_vs;
        }
        ++g.window_draws;

        D3D11_VIEWPORT vp{};
        UINT count = 1;
        context->RSGetViewports( &count, &vp );
        if ( !count || vp.Width < 1.0f || vp.Height < 1.0f ) return;
        const float vpc[ 4 ]{ vp.TopLeftX, vp.TopLeftY, 1.0f / vp.Width, 1.0f / vp.Height };
        if ( g.cb_dirty || std::memcmp( vpc, g.cb_vp, sizeof( vpc ) ) != 0 )
        {
            std::memcpy( g.c.vp, vpc, sizeof( vpc ) );
            std::memcpy( g.cb_vp, vpc, sizeof( vpc ) );
            if ( !write_buffer( context, g.cb, &g.c, sizeof( g.c ) ) ) return;
            g.cb_dirty = false;
        }

        context->PSGetShader( &g.saved_ps, nullptr, nullptr );
        context->PSGetConstantBuffers( 0, 1, &g.saved_cb );
        context->PSGetShaderResources( 0, 1, &g.saved_srv );
        context->PSGetSamplers( 0, 1, &g.saved_smp );
        context->OMGetBlendState( &g.saved_blend, g.saved_factor, &g.saved_mask );
        g.swapped = true;

        context->PSSetShader( ps, nullptr, 0 );
        context->PSSetConstantBuffers( 0, 1, &g.cb );
        if ( g.quality == 1 )
        {
            context->PSSetShaderResources( 0, 1, &g.cube_srv );
            context->PSSetSamplers( 0, 1, &g.linear );
        }
        // Opaco: o ceu e' a ultima palavra no pixel (sprite de sol/lua com blend
        // aditivo do mapa nao soma o nosso ceu duas vezes).
        const FLOAT zero[ 4 ]{};
        context->OMSetBlendState( g.opaque, zero, 0xffffffff );
        if ( g.timed_frame != g.frame )
        {
            g.timed_frame = g.frame;
            g.draw_timer.begin( context );
            g.timing_draw = true;
        }

        ++g.sec_draws;
        g.last_engine_frame = g.frame;
        if ( !g.sec_rt.Width || !g.logged_first_draw )
        {
            ID3D11RenderTargetView* rt{};
            context->OMGetRenderTargets( 1, &rt, nullptr );
            if ( rt )
            {
                ID3D11Resource* res{};
                rt->GetResource( &res );
                ID3D11Texture2D* tex{};
                if ( res && SUCCEEDED( res->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &tex ) ) ) && tex )
                {
                    tex->GetDesc( &g.sec_rt );
                    tex->Release( );
                }
                safe_release( res );
                rt->Release( );
            }
            g.sec_vp = vp;
            if ( !g.logged_first_draw )
            {
                g.logged_first_draw = true;
                diag::writef( diag::level::info, "[sky shader] first engine sky draw swapped: rt %ux%u %s x%u, viewport %.0fx%.0f depth [%.2f, %.2f]",
                              g.sec_rt.Width, g.sec_rt.Height, rt_format_name( g.sec_rt.Format ), g.sec_rt.SampleDesc.Count,
                              vp.Width, vp.Height, vp.MinDepth, vp.MaxDepth );
            }
        }
    }

    void on_after_draw( ID3D11DeviceContext* context )
    {
        if ( g_mat.fill_swapped && context == g.immediate )
        {
            fill_restore( context );
            return;
        }
        if ( !g.swapped || context != g.immediate ) return;
        if ( g.timing_draw )
        {
            g.draw_timer.end( context );
            g.timing_draw = false;
        }
        restore_swap( context );
    }

    void on_resize( )
    {
        release_screen( );
    }

    void shutdown( )
    {
        {
            std::scoped_lock lock( g_worker.mtx );
            g_worker.stop = true;
            g_worker.jobs.clear( );
        }
        g_worker.cv.notify_all( );
        if ( g_worker.thread.joinable( ) ) g_worker.thread.join( );
        g.window = false;
        if ( g.swapped && g.immediate ) restore_swap( g.immediate );
        release_program( );
        release_cube( );
        release_screen( );
        g.draw_timer.release( );
        g.cube_timer.release( );
        g_mat.enabled.store( false );
        if ( g_mat.fill_swapped && g.immediate ) fill_restore( g.immediate );
        safe_release( g_mat.fill_ps );
        safe_release( g_mat.fill_cb );
        safe_release( g_mat.fill_smp );
        safe_release( g_mat.anchor_cb );
        safe_release( g_mat.ghost_ps );
        safe_release( g_mat.ghost_cb );
        g_mat.ghost_bound = false;
        g_mat.fill_tried = false;
        for ( auto& sl : g_mat.slots ) release_material_slot( sl );
        for ( auto*& p : g_mat.programs ) safe_release( p );
        safe_release( g_mat.cb );
        safe_release( g.cb );
        safe_release( g.composite_cb );
        safe_release( g.vs );
        safe_release( g.ps_cube );
        safe_release( g.ps_composite );
        safe_release( g.linear );
        safe_release( g.opaque );
        safe_release( g.raster );
        g.objects_ok = false;
    }

    // ── shader materials ─────────────────────────────────────────────────────

    void enable_shader_materials( )
    {
        if ( !g_mat.enabled.exchange( true ) )
            diag::writef( diag::level::info, "[shader materials] enabled (%d slots)", sm::k_slot_count );
    }

    bool wants_srv_hook( ) { return g_mat.enabled.load( std::memory_order_relaxed ); }

    ID3D11ShaderResourceView* live_texture( int slot )
    {
        if ( slot < 0 || slot >= sm::k_slot_count ) return nullptr;
        enable_shader_materials( );
        auto& s = g_mat.slots[ slot ];
        s.last_used = std::max<std::uint64_t>( g.frame, 1 );
        return s.rendered ? s.srv_unorm : nullptr;
    }

    bool remap_shader_resources( ID3D11DeviceContext* context, UINT start, UINT count,
                                 ID3D11ShaderResourceView* const* in, ID3D11ShaderResourceView** out )
    {
        if ( !g_mat.enabled.load( std::memory_order_relaxed ) || !in || !count || count > D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT
             || context != g.immediate || !g.immediate )
            return false;
        // fill: registrador do marcador reescrito -> o marcador saiu (o loop religa se veio de novo)
        if ( g_mat.fill_reg >= start && g_mat.fill_reg < start + count )
            g_mat.fill_marker = -1;
        if ( g_mat.ghost_reg >= start && g_mat.ghost_reg < start + count )
            g_mat.ghost_bound = false;
        features::esp::aura::on_ps_resources( start, count );
        bool any = false;
        for ( UINT i = 0; i < count; ++i )
        {
            auto* v = in[ i ];
            out[ i ] = v;
            if ( !v ) continue;
            const auto key = reinterpret_cast< std::uintptr_t >( v );
            auto& e = g_mat.cache[ ( key >> 4 ^ key >> 16 ) & ( g_mat.cache.size( ) - 1 ) ];
            int slot;
            bool srgb = e.srgb;
            if ( e.srv == v && e.slot == -1 ) continue;        // caminho quente: nao e' marcador
            // Marcador (ou SRV novo): confere o recurso de novo — ponteiro de SRV
            // reaproveitado nunca vira marcador falso.
            slot = classify_marker( v, srgb );
            e = { v, slot, srgb };
            if ( slot == k_ghost_marker )
            {
                // ghost hp: o SRV fica (o PS dele nao amostra textura); so marca o draw
                g_mat.ghost_bound = true;
                g_mat.ghost_reg = start + i;
                g_mat.ghost_owner_ps = nullptr;
                continue;
            }
            if ( slot == k_aura_marker )
            {
                // aura: o draw vai pra mascara dela (o SRV fica, o PS da mascara nao amostra)
                features::esp::aura::on_marker_bound( start + i );
                continue;
            }
            if ( slot < 0 ) continue;
            auto& s = g_mat.slots[ slot ];
            s.last_used = g.frame ? g.frame : 1;
            if ( !s.rendered ) continue;                       // 1o frame: marcador (cinza) ate a textura sair
            out[ i ] = srgb ? s.srv_srgb : s.srv_unorm;
            any = true;
            g_mat.fill_marker = slot;
            g_mat.fill_reg = start + i;
            g_mat.fill_srgb = srgb;
            g_mat.fill_owner_ps = nullptr;
            ++g_mat.sec_swaps;
            if ( !g_mat.logged_first )
            {
                g_mat.logged_first = true;
                diag::writef( diag::level::info, "[shader materials] first marker swap: slot %d (%s), %s view", slot, sm::k_slots[ slot ].label, srgb ? "srgb" : "unorm" );
            }
        }
        return any;
    }

    void on_level_shutdown( )
    {
        g_mat.cache = {};
        g_mat.fill_marker = -1;
        g_mat.ghost_bound = false;
        g_ghost_tracks = {};
    }

    void block_fill( int slot )
    {
        if ( slot < 0 || slot >= sm::k_slot_count ) return;
        g_mat.fill_block_ms[ slot ].store( steady_ms( ) + 500, std::memory_order_relaxed );
    }

} // namespace features::world::sky_shader
