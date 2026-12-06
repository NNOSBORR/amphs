#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/security/thread_hide.hpp>
#include <core/systems/systems.hpp>
#include <protection/game_addresses.hpp>
#include "../rain_audio.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <xaudio2.h>

// Nada aqui linka contra mfplat/mfreadwrite/xaudio2/shlwapi: tudo por
// GetProcAddress (a DLL e manual-mapped) e GUIDs locais (sem mfuuid.lib).
// Sem excecao C++ em lugar nenhum; falha = log + feature calada.
namespace features::world::rain_audio {
    namespace {
        constexpr GUID k_mt_major_type{ 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
        constexpr GUID k_mt_subtype{ 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
        constexpr GUID k_mt_bits_per_sample{ 0xf2deb57f, 0x40fa, 0x4764, { 0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69 } };
        constexpr GUID k_bytestream_content_type{ 0xfc358289, 0x3cb6, 0x460c, { 0xa4, 0x24, 0xb6, 0x68, 0x12, 0x60, 0x37, 0x5a } };
        constexpr GUID k_media_audio{ 0x73647561, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
        constexpr GUID k_audio_pcm{ 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
        constexpr DWORD k_first_audio_stream = 0xfffffffd; // MF_SOURCE_READER_FIRST_AUDIO_STREAM

        constexpr const char* k_exterior = "sounds/ambient/common/water/rain_exterior";
        constexpr const char* k_interior = "sounds/ambient/common/water/rain_interior";

        struct pcm_clip {
            std::vector<std::int16_t> samples; // intercalado
            WAVEFORMATEX format{};
        };

        // ------------------------------------------------------------ estado
        // thread do jogo -> thread de audio
        std::atomic<bool> g_want{};
        std::atomic<bool> g_quit{};
        std::atomic<float> g_target_volume{};   // 0..1 (slider)
        std::atomic<float> g_target_interior{}; // 0..1 (fracao coberta)
        HANDLE g_thread{};
        bool g_failed{}; // so a thread do jogo le/escreve (a thread de audio usa g_dead)
        std::atomic<bool> g_dead{};

        // thread do jogo
        std::chrono::steady_clock::time_point g_next_trace{};
        float g_covered{};
        struct pending_thunder { double at{}; float volume{}; char path[ 80 ]{}; };
        std::array<pending_thunder, 4> g_thunder{};

        double now_seconds( ) {
            return std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
        }

        // ------------------------------------------------------------ pak01
        bool read_file_range( const std::wstring& file, std::uint64_t offset, std::uint32_t length, std::vector<std::uint8_t>& out ) {
            const HANDLE h = CreateFileW( file.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( h == INVALID_HANDLE_VALUE ) return false;
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>( offset );
            const auto base = out.size( );
            out.resize( base + length );
            DWORD read{};
            const bool ok = SetFilePointerEx( h, position, nullptr, FILE_BEGIN ) && ReadFile( h, out.data( ) + base, length, &read, nullptr ) && read == length;
            CloseHandle( h );
            if ( !ok ) out.resize( base );
            return ok;
        }

        std::wstring csgo_directory( ) {
            // client.dll mora em game\csgo\bin\win64\ -> game\csgo\.
            const HMODULE client = manual_resolver::get_module( L"client.dll" );
            if ( !client ) return {};
            wchar_t buffer[ MAX_PATH * 2 ]{};
            const DWORD n = static_cast<DWORD>( manual_resolver::module_file_name( client, buffer, std::size( buffer ) ) );
            if ( !n || n >= std::size( buffer ) ) return {};
            std::wstring path{ buffer, n };
            for ( int i = 0; i < 3; ++i ) { // tira client.dll, win64 e bin
                const auto slash = path.find_last_of( L"\\/" );
                if ( slash == std::wstring::npos ) return {};
                path.resize( slash );
            }
            return path + L"\\";
        }

        // Le varios arquivos de um vpk v2 de uma vez (a arvore tem ~6 MB).
        // `wanted` = caminhos sem extensao ("sounds/.../rain_exterior"), ext fixa vsnd_c.
        bool read_vpk_files( const std::wstring& csgo, const std::vector<std::string>& wanted, std::vector<std::vector<std::uint8_t>>& files ) {
            const std::wstring dir = csgo + L"pak01_dir.vpk";
            std::vector<std::uint8_t> header;
            if ( !read_file_range( dir, 0, 28, header ) ) return false;
            std::uint32_t sig{}, version{}, tree_size{};
            std::memcpy( &sig, header.data( ), 4 );
            std::memcpy( &version, header.data( ) + 4, 4 );
            std::memcpy( &tree_size, header.data( ) + 8, 4 );
            if ( sig != 0x55aa1234 || version != 2 || tree_size < 16 || tree_size > ( 64u << 20 ) ) return false;
            std::vector<std::uint8_t> tree;
            if ( !read_file_range( dir, 28, tree_size, tree ) ) return false;
            const std::uint64_t embedded_base = 28ull + tree_size;

            files.assign( wanted.size( ), {} );
            std::size_t found{}, p{};
            const auto read_string = [ & ]( std::string_view& out ) -> bool {
                const auto start = p;
                while ( p < tree.size( ) && tree[ p ] ) ++p;
                if ( p >= tree.size( ) ) return false;
                out = { reinterpret_cast<const char*>( tree.data( ) + start ), p - start };
                ++p;
                return true;
            };
            std::string_view ext, path, name;
            while ( read_string( ext ) && !ext.empty( ) ) {
                while ( read_string( path ) && !path.empty( ) ) {
                    while ( read_string( name ) && !name.empty( ) ) {
                        if ( p + 18 > tree.size( ) ) return false;
                        std::uint16_t preload{}, archive{};
                        std::uint32_t offset{}, length{};
                        std::memcpy( &preload, tree.data( ) + p + 4, 2 );
                        std::memcpy( &archive, tree.data( ) + p + 6, 2 );
                        std::memcpy( &offset, tree.data( ) + p + 8, 4 );
                        std::memcpy( &length, tree.data( ) + p + 12, 4 );
                        const auto preload_at = p + 18;
                        p = preload_at + preload;
                        if ( p > tree.size( ) ) return false;
                        if ( ext != "vsnd_c" ) continue;
                        for ( std::size_t i = 0; i < wanted.size( ); ++i ) {
                            const std::string_view w = wanted[ i ];
                            if ( !files[ i ].empty( ) || w.size( ) != path.size( ) + 1 + name.size( ) ) continue;
                            if ( w.substr( 0, path.size( ) ) != path || w[ path.size( ) ] != '/' || w.substr( path.size( ) + 1 ) != name ) continue;
                            if ( length > ( 32u << 20 ) ) return false;
                            auto& out = files[ i ];
                            out.assign( tree.begin( ) + preload_at, tree.begin( ) + preload_at + preload );
                            if ( length ) {
                                wchar_t archive_name[ 32 ]{};
                                std::swprintf( archive_name, std::size( archive_name ), L"pak01_%03u.vpk", static_cast<unsigned>( archive ) );
                                const bool ok = archive == 0x7fff
                                    ? read_file_range( dir, embedded_base + offset, length, out )
                                    : read_file_range( csgo + archive_name, offset, length, out );
                                if ( !ok ) { out.clear( ); return false; }
                            }
                            ++found;
                        }
                        if ( found == wanted.size( ) ) return true;
                    }
                }
            }
            return found == wanted.size( );
        }

        // ------------------------------------------------------------ MP3 -> PCM
        struct mf_api {
            HMODULE mfplat{}, mfreadwrite{}, shlwapi{};
            HRESULT( WINAPI* startup )( ULONG, DWORD ){};
            HRESULT( WINAPI* shutdown )( ){};
            HRESULT( WINAPI* create_media_type )( IMFMediaType** ){};
            HRESULT( WINAPI* bytestream_on_stream )( IStream*, IMFByteStream** ){};
            HRESULT( WINAPI* reader_from_bytestream )( IMFByteStream*, IMFAttributes*, IMFSourceReader** ){};
            HRESULT( WINAPI* wave_format_from_type )( IMFMediaType*, WAVEFORMATEX**, UINT32*, UINT32 ){};
            IStream*( WINAPI* mem_stream )( const BYTE*, UINT ){};
            bool load( ) {
                // Media Foundation + shlwapi are loaded on-demand via ntdll's
                // LdrLoadDll (routed through manual_resolver::ensure_loaded) so
                // amphs.dll's import table carries zero kernel32 Load/Get calls.
                mfplat = manual_resolver::ensure_loaded( L"mfplat.dll" );
                mfreadwrite = manual_resolver::ensure_loaded( L"mfreadwrite.dll" );
                shlwapi = manual_resolver::ensure_loaded( L"shlwapi.dll" );
                if ( !mfplat || !mfreadwrite || !shlwapi ) return false;
                startup = reinterpret_cast<decltype( startup )>( manual_resolver::get_proc( mfplat, "MFStartup" ) );
                shutdown = reinterpret_cast<decltype( shutdown )>( manual_resolver::get_proc( mfplat, "MFShutdown" ) );
                create_media_type = reinterpret_cast<decltype( create_media_type )>( manual_resolver::get_proc( mfplat, "MFCreateMediaType" ) );
                bytestream_on_stream = reinterpret_cast<decltype( bytestream_on_stream )>( manual_resolver::get_proc( mfplat, "MFCreateMFByteStreamOnStream" ) );
                wave_format_from_type = reinterpret_cast<decltype( wave_format_from_type )>( manual_resolver::get_proc( mfplat, "MFCreateWaveFormatExFromMFMediaType" ) );
                reader_from_bytestream = reinterpret_cast<decltype( reader_from_bytestream )>( manual_resolver::get_proc( mfreadwrite, "MFCreateSourceReaderFromByteStream" ) );
                mem_stream = reinterpret_cast<decltype( mem_stream )>( manual_resolver::get_proc( shlwapi, "SHCreateMemStream" ) );
                return startup && shutdown && create_media_type && bytestream_on_stream && wave_format_from_type && reader_from_bytestream && mem_stream;
            }
        };

        template <typename T> void release( T*& p ) { if ( p ) { p->Release( ); p = nullptr; } }

        // vsnd_c = header de recurso (u32 no inicio = tamanho do header) + MP3 cru.
        bool decode_vsnd( const mf_api& mf, const std::vector<std::uint8_t>& vsnd, pcm_clip& out ) {
            if ( vsnd.size( ) < 64 ) return false;
            std::uint32_t header{};
            std::memcpy( &header, vsnd.data( ), 4 );
            if ( header < 16 || header + 1024 > vsnd.size( ) ) return false;
            IStream* stream = mf.mem_stream( vsnd.data( ) + header, static_cast<UINT>( vsnd.size( ) - header ) );
            if ( !stream ) return false;
            IMFByteStream* bytes{};
            IMFSourceReader* reader{};
            IMFMediaType* type{};
            IMFMediaType* actual{};
            bool ok = SUCCEEDED( mf.bytestream_on_stream( stream, &bytes ) );
            if ( ok ) {
                IMFAttributes* attributes{};
                if ( SUCCEEDED( bytes->QueryInterface( IID_PPV_ARGS( &attributes ) ) ) ) {
                    attributes->SetString( k_bytestream_content_type, L"audio/mpeg" );
                    attributes->Release( );
                }
            }
            ok = ok && SUCCEEDED( mf.reader_from_bytestream( bytes, nullptr, &reader ) );
            ok = ok && SUCCEEDED( mf.create_media_type( &type ) );
            ok = ok && SUCCEEDED( type->SetGUID( k_mt_major_type, k_media_audio ) );
            ok = ok && SUCCEEDED( type->SetGUID( k_mt_subtype, k_audio_pcm ) );
            ok = ok && SUCCEEDED( type->SetUINT32( k_mt_bits_per_sample, 16 ) );
            ok = ok && SUCCEEDED( reader->SetStreamSelection( k_first_audio_stream, TRUE ) );
            ok = ok && SUCCEEDED( reader->SetCurrentMediaType( k_first_audio_stream, nullptr, type ) );
            ok = ok && SUCCEEDED( reader->GetCurrentMediaType( k_first_audio_stream, &actual ) );
            if ( ok ) {
                WAVEFORMATEX* format{};
                UINT32 size{};
                ok = SUCCEEDED( mf.wave_format_from_type( actual, &format, &size, 0 ) ) && format;
                if ( ok ) {
                    out.format = *format;
                    out.format.cbSize = 0;
                    out.format.wFormatTag = WAVE_FORMAT_PCM;
                    CoTaskMemFree( format );
                    ok = out.format.wBitsPerSample == 16 && out.format.nChannels >= 1 && out.format.nChannels <= 2 &&
                        out.format.nSamplesPerSec >= 8000 && out.format.nSamplesPerSec <= 96000;
                }
            }
            out.samples.clear( );
            while ( ok && !g_quit.load( std::memory_order_relaxed ) ) {
                DWORD flags{};
                IMFSample* sample{};
                if ( FAILED( reader->ReadSample( k_first_audio_stream, 0, nullptr, &flags, nullptr, &sample ) ) ) { ok = false; break; }
                if ( sample ) {
                    IMFMediaBuffer* buffer{};
                    if ( SUCCEEDED( sample->ConvertToContiguousBuffer( &buffer ) ) ) {
                        BYTE* data{};
                        DWORD length{};
                        if ( SUCCEEDED( buffer->Lock( &data, nullptr, &length ) ) ) {
                            const auto base = out.samples.size( );
                            out.samples.resize( base + length / 2 );
                            std::memcpy( out.samples.data( ) + base, data, ( length / 2 ) * 2 );
                            buffer->Unlock( );
                        }
                        buffer->Release( );
                    }
                    sample->Release( );
                }
                if ( flags & ( MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR ) ) break;
                if ( out.samples.size( ) > 24u * 1024 * 1024 ) break; // ~2 min estereo: teto de seguranca
            }
            release( actual );
            release( type );
            release( reader );
            release( bytes );
            stream->Release( );
            return ok && out.samples.size( ) > out.format.nSamplesPerSec;
        }

        // Emenda sem clique: o fim faz crossfade com o comeco e o loop comeca depois
        // da regiao usada (o MP3 tem padding no fim e atraso de encoder no inicio).
        void make_seamless( pcm_clip& clip ) {
            const std::size_t channels = clip.format.nChannels;
            const std::size_t frames = clip.samples.size( ) / channels;
            const std::size_t fade = std::min<std::size_t>( clip.format.nSamplesPerSec * 3 / 4, frames / 4 );
            if ( fade < 64 ) return;
            const std::size_t tail = frames - fade;
            for ( std::size_t i = 0; i < fade; ++i ) {
                const float t = static_cast<float>( i ) / static_cast<float>( fade );
                // equal power: o volume nao afunda no meio da emenda
                const float a = std::cos( t * 1.5707963f ), b = std::sin( t * 1.5707963f );
                for ( std::size_t c = 0; c < channels; ++c ) {
                    const float mixed = clip.samples[ ( tail + i ) * channels + c ] * a + clip.samples[ i * channels + c ] * b;
                    clip.samples[ ( tail + i ) * channels + c ] = static_cast<std::int16_t>( std::clamp( mixed, -32768.0f, 32767.0f ) );
                }
            }
            clip.samples.erase( clip.samples.begin( ), clip.samples.begin( ) + fade * channels );
        }

        // ------------------------------------------------------------ thread de audio
        bool foreground( ) {
            DWORD pid{};
            GetWindowThreadProcessId( GetForegroundWindow( ), &pid );
            return pid == GetCurrentProcessId( );
        }

        DWORD WINAPI audio_thread( LPVOID ) {
            // lpStartAddress aponta pra dentro da DLL manual-mapped: um stack
            // walk do VAC veria audio_thread como return address nao-mapeado.
            // ThreadHideFromDebugger esconde a TID do snapshot do toolhelp.
            security::hide_current_thread_from_debugger( );

            const bool com = SUCCEEDED( CoInitializeEx( nullptr, COINIT_MULTITHREADED ) );
            std::array<pcm_clip, 2> clips{};
            bool loaded{};
            IXAudio2* engine{};
            IXAudio2MasteringVoice* master{};
            std::array<IXAudio2SourceVoice*, 2> voices{};
            std::array<float, 2> gains{};
            HMODULE xaudio{};
            auto idle_since = std::chrono::steady_clock::now( );

            const auto close_device = [ & ] {
                for ( auto& v : voices ) if ( v ) { v->Stop( 0 ); v->DestroyVoice( ); v = nullptr; }
                if ( master ) { master->DestroyVoice( ); master = nullptr; }
                release( engine );
                gains = {};
            };

            while ( !g_quit.load( std::memory_order_acquire ) ) {
                const bool want = g_want.load( std::memory_order_acquire );
                if ( want && !loaded ) {
                    const auto csgo = csgo_directory( );
                    std::vector<std::vector<std::uint8_t>> files;
                    mf_api mf{};
                    const bool read = !csgo.empty( ) && read_vpk_files( csgo, { k_exterior, k_interior }, files );
                    const bool api = read && mf.load( ) && SUCCEEDED( mf.startup( MF_VERSION, MFSTARTUP_LITE ) );
                    bool decoded = api;
                    for ( std::size_t i = 0; decoded && i < clips.size( ); ++i )
                        decoded = decode_vsnd( mf, files[ i ], clips[ i ] );
                    if ( api ) mf.shutdown( );
                    if ( !decoded ) {
                        diag::writef( diag::level::warning, "[rain audio] load failed; vpk=%d mf=%d", read ? 1 : 0, api ? 1 : 0 );
                        g_dead.store( true, std::memory_order_release );
                        break;
                    }
                    for ( auto& clip : clips ) make_seamless( clip );
                    loaded = true;
                    diag::writef( diag::level::info, "[rain audio] decoded exterior %.1f s / interior %.1f s (%u Hz, %u ch)",
                        clips[ 0 ].samples.size( ) / double( clips[ 0 ].format.nSamplesPerSec * clips[ 0 ].format.nChannels ),
                        clips[ 1 ].samples.size( ) / double( clips[ 1 ].format.nSamplesPerSec * clips[ 1 ].format.nChannels ),
                        clips[ 0 ].format.nSamplesPerSec, clips[ 0 ].format.nChannels );
                }
                if ( want && loaded && !engine ) {
                    if ( !xaudio ) xaudio = manual_resolver::ensure_loaded( L"xaudio2_9.dll" );
                    using create_fn = HRESULT( WINAPI* )( IXAudio2**, UINT32, XAUDIO2_PROCESSOR );
                    const auto create = xaudio ? reinterpret_cast<create_fn>( manual_resolver::get_proc( xaudio, "XAudio2Create" ) ) : nullptr;
                    bool ok = create && SUCCEEDED( create( &engine, 0, XAUDIO2_DEFAULT_PROCESSOR ) );
                    ok = ok && SUCCEEDED( engine->CreateMasteringVoice( &master ) );
                    for ( std::size_t i = 0; ok && i < voices.size( ); ++i ) {
                        ok = SUCCEEDED( engine->CreateSourceVoice( &voices[ i ], &clips[ i ].format ) );
                        XAUDIO2_BUFFER buffer{};
                        buffer.AudioBytes = static_cast<UINT32>( clips[ i ].samples.size( ) * 2 );
                        buffer.pAudioData = reinterpret_cast<const BYTE*>( clips[ i ].samples.data( ) );
                        buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
                        ok = ok && SUCCEEDED( voices[ i ]->SetVolume( 0.0f ) ) && SUCCEEDED( voices[ i ]->SubmitSourceBuffer( &buffer ) ) &&
                            SUCCEEDED( voices[ i ]->Start( 0 ) );
                    }
                    if ( !ok ) {
                        close_device( );
                        diag::write( diag::level::warning, "[rain audio] xaudio2 unavailable" );
                        g_dead.store( true, std::memory_order_release );
                        break;
                    }
                    diag::write( diag::level::info, "[rain audio] playing" );
                }
                if ( engine ) {
                    // ~1.2 s pra chegar no alvo: liga/desliga e entrar/sair de teto sem degrau
                    const float volume = want && foreground( ) ? std::clamp( g_target_volume.load( std::memory_order_relaxed ), 0.0f, 1.0f ) : 0.0f;
                    const float inside = std::clamp( g_target_interior.load( std::memory_order_relaxed ), 0.0f, 1.0f );
                    const std::array<float, 2> target{ volume * ( 1.0f - inside ), volume * inside * 0.9f };
                    bool silent = true;
                    for ( std::size_t i = 0; i < voices.size( ); ++i ) {
                        gains[ i ] += ( target[ i ] - gains[ i ] ) * 0.06f;
                        if ( std::abs( target[ i ] - gains[ i ] ) < 0.002f ) gains[ i ] = target[ i ];
                        // volume perceptivo: o slider em 50% soa como metade
                        voices[ i ]->SetVolume( gains[ i ] * gains[ i ] );
                        silent &= gains[ i ] <= 0.0f;
                    }
                    if ( !silent || want ) idle_since = std::chrono::steady_clock::now( );
                    // desligado ha 3 s: solta o dispositivo (o XAudio2 mixa sem parar)
                    else if ( std::chrono::steady_clock::now( ) - idle_since > std::chrono::seconds( 3 ) ) close_device( );
                }
                Sleep( engine ? 25 : 120 );
            }
            close_device( );
            if ( com ) CoUninitialize( );
            return 0;
        }

        void ensure_thread( ) {
            if ( g_thread || g_failed ) return;
            g_quit.store( false, std::memory_order_release );
            g_thread = CreateThread( nullptr, 0, audio_thread, nullptr, 0, nullptr );
            if ( !g_thread ) {
                g_failed = true;
                diag::write( diag::level::warning, "[rain audio] thread creation failed" );
            }
        }

        // Fracao de 5 raios pra cima (centro + cruz de 56u) que batem em teto < 640u.
        // Mesma mascara/criterio do "ao ar livre" do surface_weather.
        float covered_fraction( const math::vector3& feet, std::uintptr_t pawn ) {
            constexpr std::uintptr_t k_mask = 0x1c3003;
            constexpr float k_length = 4096.0f, k_open = 640.0f, k_spread = 56.0f;
            constexpr float offsets[ 5 ][ 2 ]{ { 0, 0 }, { k_spread, 0 }, { -k_spread, 0 }, { 0, k_spread }, { 0, -k_spread } };
            int covered{}, total{};
            for ( const auto& o : offsets ) {
                const math::vector3 start{ feet.x + o[ 0 ], feet.y + o[ 1 ], feet.z + 60.0f };
                const math::vector3 end{ start.x, start.y, start.z + k_length };
                const auto result = systems::g_tracing.trace( start, end, pawn, k_mask );
                if ( !std::isfinite( result.fraction ) ) continue;
                ++total;
                if ( result.fraction < 0.999f && result.fraction * k_length < k_open ) ++covered;
            }
            return total ? static_cast<float>( covered ) / static_cast<float>( total ) : 0.0f;
        }

        void play_engine_sound( const char* path, float volume01 ) {
            const auto fn = PATTERN( patterns::play_sound );
            if ( !fn ) return;
            struct {
                char padding[ 1080 ];
                int argc;
                const char** argv;
            } args{};
            char volume[ 16 ];
            std::snprintf( volume, sizeof( volume ), "%.2f", std::clamp( volume01, 0.01f, 1.0f ) );
            const char* argv[ ]{ "playvol", path, volume };
            args.argc = 3;
            args.argv = argv;
            memory::call<void>( fn, 0.0f, &args );
        }
    }

    void update( bool active, float volume_percent, const math::vector3& feet, std::uintptr_t pawn ) {
        if ( !active ) { stop( ); return; }
        if ( g_dead.load( std::memory_order_acquire ) ) { g_failed = true; return; }
        ensure_thread( );
        if ( g_failed ) return;
        const float volume = std::isfinite( volume_percent ) ? std::clamp( volume_percent, 0.0f, 100.0f ) / 100.0f : 0.6f;
        g_target_volume.store( volume, std::memory_order_relaxed );
        const auto now = std::chrono::steady_clock::now( );
        if ( now >= g_next_trace && pawn ) {
            g_next_trace = now + std::chrono::milliseconds( 200 );
            g_covered = covered_fraction( feet, pawn );
            g_target_interior.store( g_covered, std::memory_order_relaxed );
        }
        g_want.store( true, std::memory_order_release );
    }

    void stop( ) {
        g_want.store( false, std::memory_order_release );
    }

    void on_lightning( std::uint64_t seed, float volume_percent, float intensity ) {
        const float volume = ( std::isfinite( volume_percent ) ? std::clamp( volume_percent, 0.0f, 100.0f ) / 100.0f : 0.8f ) *
            std::clamp( std::isfinite( intensity ) ? 0.55f + intensity * 0.3f : 0.85f, 0.4f, 1.0f );
        if ( volume <= 0.01f ) return;
        // Raio perto (atraso curto, estalo) ou longe (ronco atrasado): o som anda ~1 km em 3 s.
        const bool close = ( seed & 3 ) == 0;
        const double delay = close ? 0.25 + ( ( seed >> 8 ) & 255 ) / 255.0 * 0.6 : 1.1 + ( ( seed >> 8 ) & 255 ) / 255.0 * 2.2;
        const unsigned variant = static_cast<unsigned>( ( seed >> 20 ) % ( close ? 4 : 8 ) ) + 1;
        for ( auto& t : g_thunder ) {
            if ( t.at != 0.0 ) continue;
            t.at = now_seconds( ) + delay;
            t.volume = close ? volume : volume * 0.85f;
            std::snprintf( t.path, sizeof( t.path ), "sounds/ambient/common/thunder/thunder_%s_%02u", close ? "close" : "distant", variant );
            return;
        }
    }

    void tick_thunder( ) {
        const double now = now_seconds( );
        for ( auto& t : g_thunder ) {
            if ( t.at == 0.0 || now < t.at ) continue;
            // atrasado demais (alt-tab, load): descarta em vez de tocar fora de hora
            if ( now - t.at < 1.0 ) play_engine_sound( t.path, t.volume );
            t = {};
        }
    }

    void shutdown( ) {
        g_want.store( false, std::memory_order_release );
        g_quit.store( true, std::memory_order_release );
        if ( g_thread ) {
            WaitForSingleObject( g_thread, 3000 );
            CloseHandle( g_thread );
            g_thread = nullptr;
        }
        g_thunder = {};
    }
}
