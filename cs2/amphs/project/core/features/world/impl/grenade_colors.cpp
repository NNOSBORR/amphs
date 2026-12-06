#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/diag.hpp>
#include <chrono>
#include <format>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <core/resources/particles/hefx.hpp>
#include <core/resources/particles/c4fx.hpp>
#include <array>
#include <span>
#include "../grenade_colors.hpp"

// Ver grenade_colors.hpp. RE (client.dll 2026-10-05):
// - C_Inferno vtable slot 249 = getter do nome do efeito (cmp [rcx+1A4Ch] /
//   lea molotov_groundfire / lea incendiary_groundfire / ret). Achado por
//   varredura: primeiro slot cujo inicio referencia a string da molotov.
// - O efeito criado fica num CUtlReference em +10B8h (ponteiro em +10C8h).
//   SetControlPoint do jogo: collection = [effect+20h]; vfunc 17 (cp, &vec).
// - Explosao da HE (client.dll 2026-10-08, RE 10-13): os vpcf so aparecem na
//   lista de precache da granada (sub_1807C1B20, sem xref de codigo) -> efeito
//   criado pela mensagem do particle manager do servidor, por resource id.

namespace features::world {

    namespace {

        constexpr std::uintptr_t k_inferno_effect_offset{ 0x10C8 };
        constexpr std::uintptr_t k_effect_collection_offset{ 0x20 };
        constexpr std::size_t k_set_control_point_index{ 17 };
        constexpr std::size_t k_first_slot{ 64 };
        constexpr std::size_t k_last_slot{ 512 };
        constexpr std::size_t k_getter_scan_bytes{ 0x30 };

        constexpr const char* k_stock_molotov{ "particles/inferno_fx/molotov_groundfire.vpcf" };
        constexpr const char* k_stock_incendiary{ "particles/inferno_fx/incendiary_groundfire.vpcf" };
        // tools/infernofx/generate.py: embedded_path() das duas raizes.
        constexpr const char* k_tint_molotov{ "particles/embedded/inferno_tint_molotov_groundfire_v1.vpcf" };
        constexpr const char* k_tint_incendiary{ "particles/embedded/inferno_tint_incendiary_groundfire_v1.vpcf" };

        template <typename... A>
        bool invoke( std::uintptr_t address, A... args )
        {
            if ( !address ) return false;
            __try { memory::call<void>( address, args... ); return true; }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        bool call_set_control_point( std::uintptr_t function, std::uintptr_t collection, int cp, const math::vector3* value )
        {
            __try
            {
                reinterpret_cast< void( __fastcall* )( std::uintptr_t, int, const math::vector3* ) >( function )( collection, cp, value );
                return true;
            }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        bool write_slot( std::uintptr_t slot, std::uintptr_t value )
        {
            DWORD old_protect{};
            if ( !VirtualProtect( reinterpret_cast< LPVOID >( slot ), sizeof( value ), PAGE_READWRITE, &old_protect ) )
            {
                return false;
            }
            const auto ok = memory::safe_write( slot, value );
            DWORD dummy{};
            VirtualProtect( reinterpret_cast< LPVOID >( slot ), sizeof( value ), old_protect, &dummy );
            return ok;
        }

        [[nodiscard]] bool string_equals( std::uintptr_t pointer, const char* expected )
        {
            char buffer[ 96 ]{};
            return pointer && memory::safe_string( reinterpret_cast< const char* >( pointer ), buffer, sizeof( buffer ) )
                && std::strcmp( buffer, expected ) == 0;
        }

        constexpr const char* k_smoke_material{ "materials/dev/smoke_volume.vmat" };
        constexpr std::uintptr_t k_precache_handle_offset{ 0x10 };

        // SEH folha: varre [begin, end) atras de needle (com NUL), devolve o endereco.
        std::uintptr_t scan_bytes( std::uintptr_t begin, std::uintptr_t end, const char* needle, std::size_t length )
        {
            __try
            {
                for ( auto p = begin; p + length <= end; ++p )
                {
                    if ( std::memcmp( reinterpret_cast< const void* >( p ), needle, length ) == 0
                        && ( p == begin || *reinterpret_cast< const char* >( p - 1 ) == '\0' ) )
                    {
                        return p;
                    }
                }
            }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { }
            return 0;
        }

        std::uintptr_t scan_qword( std::uintptr_t begin, std::uintptr_t end, std::uintptr_t value )
        {
            __try
            {
                for ( auto p = ( begin + 7 ) & ~std::uintptr_t{ 7 }; p + 8 <= end; p += 8 )
                {
                    if ( *reinterpret_cast< const std::uintptr_t* >( p ) == value )
                    {
                        return p;
                    }
                }
            }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { }
            return 0;
        }

        // Lista de precache estatica do client: { const char* nome; ?; CStrongHandle* handle; }.
        // Devolve o endereco do handle (o material e **handle).
        std::uintptr_t find_precache_handle_slot( const char* path )
        {
            const auto client = memory::get_module_base( xs( "client.dll" ) );
            if ( !client )
            {
                return 0;
            }
            const auto dos = reinterpret_cast< const IMAGE_DOS_HEADER* >( client );
            const auto nt = reinterpret_cast< const IMAGE_NT_HEADERS* >( client + dos->e_lfanew );
            const auto first = IMAGE_FIRST_SECTION( nt );
            const auto count = nt->FileHeader.NumberOfSections;
            const auto length = std::strlen( path ) + 1;

            std::uintptr_t string_va{};
            for ( auto i = 0; i < count && !string_va; ++i )
            {
                const auto& s = first[ i ];
                if ( ( s.Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA ) && !( s.Characteristics & IMAGE_SCN_MEM_WRITE ) )
                {
                    string_va = scan_bytes( client + s.VirtualAddress, client + s.VirtualAddress + s.Misc.VirtualSize, path, length );
                }
            }
            if ( !string_va )
            {
                return 0;
            }

            for ( auto i = 0; i < count; ++i )
            {
                const auto& s = first[ i ];
                if ( !( s.Characteristics & IMAGE_SCN_MEM_WRITE ) )
                {
                    continue;
                }
                const auto begin = client + s.VirtualAddress;
                const auto end = begin + s.Misc.VirtualSize;
                const auto entry = scan_qword( begin, end, string_va );
                if ( !entry )
                {
                    continue;
                }
                const auto slot = memory::safe_read<std::uintptr_t>( entry + k_precache_handle_offset ).value_or( 0 );
                if ( slot >= begin && slot < end )
                {
                    return slot;
                }
            }
            return 0;
        }

        // ---- copias tingiveis de vpcf stock (tools/hefx, tools/c4fx) ----
        namespace hefx = resources::particles::hefx;
        namespace c4fx = resources::particles::c4fx;

        // resource system (resourcesystem.dll, resource_system_load 2026-10-13):
        // [rax+198h] = status do nome (3 = carregado), [rax+278h] = binding do nome
        // (FindOrRegister, devolve o mesmo binding que o load usa). binding+0 = data.
        constexpr std::size_t k_rs_status_index{ 0x198 / 8 };
        constexpr std::size_t k_rs_binding_index{ 0x278 / 8 };
        constexpr int k_rs_loaded{ 3 };

        // fallbacks do dump 2026-07-20 (schema manda quando acha)
        constexpr std::uint32_t k_def_renderers_fallback{ 0xA0 };      // CParticleSystemDefinition::m_Renderers
        constexpr std::uint32_t k_sprite_color_scale_fallback{ 0x680 }; // CBaseRendererSource2::m_vecColorScale
        constexpr std::uint32_t k_light_color_scale_fallback{ 0x230 };  // C_OP_RenderStandardLight::m_vecColorScale
        constexpr std::uint32_t k_vec_literal_fallback{ 0x14 };         // CParticleVecInput::m_vLiteralValue (m_nType = -4)
        constexpr int k_max_renderers{ 64 };
        constexpr auto k_he_root_retry{ std::chrono::milliseconds( 500 ) };
        constexpr auto k_he_load_timeout{ std::chrono::seconds( 20 ) };


        struct path_buffer
        {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{ 0xc00000c8 };
            union { std::uintptr_t pointer; std::uint8_t data[ 0xc8 ]; } storage{};
            std::uintptr_t unknown3{}, unknown4{};
        };

        bool query_resource( std::uintptr_t resource_system, path_buffer* buffer, int& status, std::uintptr_t& binding )
        {
            __try
            {
                status = memory::call_vfunc<int>( resource_system, k_rs_status_index, buffer );
                binding = status ? memory::call_vfunc<std::uintptr_t>( resource_system, k_rs_binding_index, buffer, 0 ) : 0;
                return true;
            }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        // binding de um vpcf ja carregado; 0 = ainda nao carregou (ou falhou)
        [[nodiscard]] std::uintptr_t loaded_binding( const char* path, bool& fault )
        {
            const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
            if ( !init || !addresses::globals::resource_system )
            {
                fault = true;
                return 0;
            }
            path_buffer buffer{};
            if ( !invoke( init, &buffer, path ) )
            {
                fault = true;
                return 0;
            }
            buffer.unknown4 = 'fcpv';
            int status{};
            std::uintptr_t binding{};
            if ( !query_resource( addresses::globals::resource_system, &buffer, status, binding ) )
            {
                fault = true;
                return 0;
            }
            if ( status != k_rs_loaded || !binding || !memory::safe_read<std::uintptr_t>( binding ).value_or( 0 ) )
            {
                return 0;
            }
            return binding;
        }

        // ResourceBinding_t +0x20 = refcount do strong handle. O proprio client copia
        // handle com _InterlockedIncrement(binding+0x20) (sub_1809CB400) e so devolve
        // ao resource system quando chega a 0; e isso que segura o GC.
        constexpr std::uintptr_t k_binding_refcount{ 0x20 };

        bool binding_add_ref( std::uintptr_t binding )
        {
            __try { _InterlockedIncrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) ); return true; }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { return false; }
        }

        void binding_release_ref( std::uintptr_t binding )
        {
            // sem a notificacao do resource system no 0: no pior caso a copia (~5 KB)
            // fica carregada ate o proximo purge do mapa, nunca liberada em uso
            __try { _InterlockedDecrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) ); }
            __except ( EXCEPTION_EXECUTE_HANDLER ) { }
        }

        struct swap_offsets
        {
            std::uint32_t renderers{};
            std::uint32_t sprite_scale{};
            std::uint32_t light_scale{};
            std::uint32_t omni2_blend{}; // sem fallback: 0 = slots de omni2 ficam de fora
            std::uint32_t literal{};
        };

        [[nodiscard]] swap_offsets resolve_swap_offsets( )
        {
            const std::string module{ xs( "particles.dll" ) }; // xs() aponta pra temporario
            const auto particles = module.c_str( );
            const auto pick = [ ]( std::uint32_t found, std::uint32_t fallback ) { return found ? found : fallback; };
            auto literal = systems::schemas::lookup_in( particles, xs( "CParticleVecInput" ), "m_vLiteralValue"_hash );
            if ( !literal )
            {
                literal = systems::schemas::lookup_in( xs( "animationsystem.dll" ), xs( "CParticleVecInput" ), "m_vLiteralValue"_hash );
            }
            return {
                pick( systems::schemas::lookup_in( particles, xs( "CParticleSystemDefinition" ), "m_Renderers"_hash ), k_def_renderers_fallback ),
                pick( systems::schemas::lookup_in( particles, xs( "CBaseRendererSource2" ), "m_vecColorScale"_hash ), k_sprite_color_scale_fallback ),
                pick( systems::schemas::lookup_in( particles, xs( "C_OP_RenderStandardLight" ), "m_vecColorScale"_hash ), k_light_color_scale_fallback ),
                systems::schemas::lookup_in( particles, xs( "C_OP_RenderOmni2Light" ), "m_vColorBlend"_hash ),
                pick( literal, k_vec_literal_fallback ) };
        }

        swap_offsets s_swap_offsets{};

        // Troca do DATA de bindings stock de vpcf (binding+0 = CParticleSystemDefinition*)
        // pelo data de copias tingiveis embutidas (embedded_resource), com cor * brilho
        // escritos ao vivo no literal de cor de cada renderer tingido das copias.
        // Serve pra efeito criado pelo servidor (explosao da HE, tools/hefx) e pelo
        // client (luz do C4, tools/c4fx): todo mundo resolve pelo mesmo binding.
        class particle_swap
        {
        public:
            enum class kind : std::uint8_t { sprite = 0, standard_light = 1, omni2_light = 2 };
            struct slot
            {
                std::uint16_t system{};
                std::uint16_t renderer{};
                kind type{};
                float base{}; // literal compilado (sentinela antes da 1a escrita)
            };

            static constexpr std::size_t k_max_roots{ 8 };
            static constexpr std::size_t k_max_systems{ 64 };

            // copies[0..roots) = copias das raizes, mesma ordem
            constexpr particle_swap( const char* tag, std::span<const char* const> roots,
                std::span<const char* const> copies, std::span<const slot> slots )
                : m_tag{ tag }, m_roots{ roots }, m_copies{ copies }, m_slots{ slots }
            {
            }

            // game thread, todo frame
            void update( bool enabled, xdraw::color color, float brightness, float max_brightness );
            void release( );  // level shutdown: data stock de volta antes do mapa descarregar
            void shutdown( ); // unload

        private:
            bool resolve( ); // bindings + sentinelas; false = ainda carregando (ou faulted)
            void write_tint( xdraw::color color, float brightness );
            void restore( );
            void drop_refs( ); // strong refs das copias (so depois do restore)
            [[nodiscard]] std::uintptr_t literal_of( const slot& s, std::uintptr_t particles_base, std::uintptr_t particles_end ) const;

            const char* m_tag{};
            std::span<const char* const> m_roots{};
            std::span<const char* const> m_copies{};
            std::span<const slot> m_slots{};

            std::uintptr_t m_stock_binding[ k_max_roots ]{};
            std::uintptr_t m_stock_data[ k_max_roots ]{}; // data original (restaura)
            std::uintptr_t m_copy_binding[ k_max_systems ]{};
            std::uint32_t m_tint_key{ ~0u };
            std::chrono::steady_clock::time_point m_wait_since{};
            bool m_requested{}; // load das copias ja pedido neste mapa
            bool m_waiting{};
            bool m_resolved{};
            bool m_swapped{};
            bool m_faulted{};
        };

        // endereco do literal (float[3]) do vetor de cor de um slot; 0 = layout nao bate
        std::uintptr_t particle_swap::literal_of( const slot& s, std::uintptr_t particles_base, std::uintptr_t particles_end ) const
        {
            const auto field = s.type == kind::omni2_light ? s_swap_offsets.omni2_blend
                : s.type == kind::standard_light ? s_swap_offsets.light_scale : s_swap_offsets.sprite_scale;
            const auto definition = field ? memory::safe_read<std::uintptr_t>( this->m_copy_binding[ s.system ] ).value_or( 0 ) : 0;
            if ( !definition )
            {
                return 0;
            }
            const auto count = memory::safe_read<int>( definition + s_swap_offsets.renderers ).value_or( -1 );
            const auto items = memory::safe_read<std::uintptr_t>( definition + s_swap_offsets.renderers + 8 ).value_or( 0 );
            if ( count <= s.renderer || count > k_max_renderers || !items )
            {
                return 0;
            }
            const auto renderer = memory::safe_read<std::uintptr_t>( items + s.renderer * sizeof( std::uintptr_t ) ).value_or( 0 );
            const auto vtable = renderer ? memory::safe_read<std::uintptr_t>( renderer ).value_or( 0 ) : 0;
            if ( vtable < particles_base || vtable >= particles_end )
            {
                return 0;
            }
            return renderer + field + s_swap_offsets.literal;
        }

        bool particle_swap::resolve( )
        {
            bool fault{};
            for ( std::size_t i = 0; i < this->m_copies.size( ); ++i )
            {
                if ( !this->m_copy_binding[ i ] )
                {
                    // strong ref na hora: sem handle nenhum a copia tem refcount 0 e o GC do
                    // resource system purga em ~30 s, deixando o binding stock apontando pra
                    // memoria liberada (crash 10-13 08:14 em particles+0x38d9c)
                    const auto binding = loaded_binding( this->m_copies[ i ], fault );
                    if ( binding && binding_add_ref( binding ) )
                    {
                        this->m_copy_binding[ i ] = binding;
                    }
                }
                if ( fault )
                {
                    diag::writef( diag::level::error, "[grenade colors] %s resource query fault; %s color off", this->m_tag, this->m_tag );
                    this->m_faulted = true;
                    return false;
                }
                if ( !this->m_copy_binding[ i ] )
                {
                    return false; // copia ainda carregando
                }
            }

            if ( !s_swap_offsets.literal )
            {
                s_swap_offsets = resolve_swap_offsets( );
                diag::writef( diag::level::info, "[grenade colors] particle offsets renderers=%#x sprite=%#x light=%#x omni2=%#x literal=%#x",
                    s_swap_offsets.renderers, s_swap_offsets.sprite_scale, s_swap_offsets.light_scale,
                    s_swap_offsets.omni2_blend, s_swap_offsets.literal );
            }

            // sentinela: o literal compilado (base, base, base) com m_nType = PVEC_TYPE_LITERAL (0)
            const auto particles = memory::get_module_base( xs( "particles.dll" ) );
            const auto particles_end = particles ? particles + memory::get_module_size( particles ) : 0;
            std::size_t live{};
            for ( const auto& s : this->m_slots )
            {
                if ( s.type == kind::omni2_light && !s_swap_offsets.omni2_blend )
                {
                    continue; // schema sem o campo: a luz no chao fica sem tinta
                }
                const auto literal = this->literal_of( s, particles, particles_end );
                const auto type = literal ? memory::safe_read<std::int32_t>( literal - 4 ).value_or( -1 ) : -1;
                float value[ 3 ]{ -1.0f, -1.0f, -1.0f };
                for ( int c = 0; literal && c < 3; ++c )
                {
                    value[ c ] = memory::safe_read<float>( literal + c * sizeof( float ) ).value_or( -1.0f );
                }
                const auto matches = type == 0 && std::fabs( value[ 0 ] - s.base ) < 1e-3f
                    && std::fabs( value[ 1 ] - s.base ) < 1e-3f && std::fabs( value[ 2 ] - s.base ) < 1e-3f;
                if ( !matches )
                {
                    diag::writef( diag::level::error, "[grenade colors] %s layout mismatch %s renderer=%u kind=%d literal=%p type=%d value=(%.3f %.3f %.3f) base=%.3f; %s color off",
                        this->m_tag, this->m_copies[ s.system ], s.renderer, static_cast< int >( s.type ), reinterpret_cast< void* >( literal ), type,
                        value[ 0 ], value[ 1 ], value[ 2 ], s.base, this->m_tag );
                    this->m_faulted = true;
                    return false;
                }
                ++live;
            }

            diag::writef( diag::level::info, "[grenade colors] %s copies ready; systems=%zu tint slots=%zu/%zu",
                this->m_tag, this->m_copies.size( ), live, this->m_slots.size( ) );
            this->m_resolved = true;
            return true;
        }

        void particle_swap::write_tint( xdraw::color color, float brightness )
        {
            const auto b = static_cast< std::uint32_t >( std::lround( brightness * 20.0f ) ) & 255u;
            const auto key = static_cast< std::uint32_t >( color.r ) | ( static_cast< std::uint32_t >( color.g ) << 8 )
                | ( static_cast< std::uint32_t >( color.b ) << 16 ) | ( b << 24 );
            if ( key == this->m_tint_key )
            {
                return;
            }
            this->m_tint_key = key;

            const auto particles = memory::get_module_base( xs( "particles.dll" ) );
            const auto particles_end = particles ? particles + memory::get_module_size( particles ) : 0;
            const float tint[ 3 ]{ color.r / 255.0f * brightness, color.g / 255.0f * brightness, color.b / 255.0f * brightness };
            for ( const auto& s : this->m_slots )
            {
                const auto literal = this->literal_of( s, particles, particles_end );
                for ( int i = 0; literal && i < 3; ++i )
                {
                    (void) memory::safe_write( literal + i * sizeof( float ), s.base * tint[ i ] );
                }
            }
        }

        void particle_swap::drop_refs( )
        {
            // so depois do restore: nenhum binding stock aponta mais pro data das copias
            for ( auto& binding : this->m_copy_binding )
            {
                if ( binding )
                {
                    binding_release_ref( binding );
                    binding = 0;
                }
            }
        }

        void particle_swap::restore( )
        {
            for ( std::size_t i = 0; i < this->m_roots.size( ); ++i )
            {
                const auto stock = this->m_stock_binding[ i ];
                if ( stock && this->m_stock_data[ i ]
                    && memory::safe_read<std::uintptr_t>( stock ).value_or( 0 ) != this->m_stock_data[ i ] )
                {
                    (void) memory::safe_write( stock, this->m_stock_data[ i ] );
                }
                this->m_stock_binding[ i ] = 0;
                this->m_stock_data[ i ] = 0;
            }
            this->m_swapped = false;
        }

        void particle_swap::update( bool enabled, xdraw::color color, float brightness, float max_brightness )
        {
            if ( !enabled || this->m_faulted )
            {
                this->restore( );
                return;
            }
            if ( !systems::g_local.get( ).is_valid( ) )
            {
                return;
            }

            const auto now = std::chrono::steady_clock::now( );
            if ( !this->m_requested )
            {
                this->m_requested = true;
                this->m_wait_since = now;
                const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
                const auto load = PATTERN( patterns::resource_system_load );
                if ( !init || !load || !addresses::globals::resource_system )
                {
                    diag::writef( diag::level::error, "[grenade colors] resource loader unavailable; %s color off", this->m_tag );
                    this->m_faulted = true;
                    return;
                }
                for ( const auto path : this->m_copies )
                {
                    path_buffer buffer{};
                    if ( !invoke( init, &buffer, path ) )
                    {
                        this->m_faulted = true;
                        return;
                    }
                    buffer.unknown4 = 'fcpv';
                    if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) )
                    {
                        diag::writef( diag::level::error, "[grenade colors] %s resource load fault; path=%s", this->m_tag, path );
                        this->m_faulted = true;
                        return;
                    }
                }
            }

            if ( !this->m_resolved )
            {
                if ( !this->resolve( ) )
                {
                    if ( !this->m_faulted && now - this->m_wait_since > k_he_load_timeout )
                    {
                        diag::writef( diag::level::error, "[grenade colors] %s copies never finished loading; %s color off", this->m_tag, this->m_tag );
                        this->m_faulted = true;
                    }
                    return;
                }
            }

            // rede de seguranca: data de uma copia sumiu = stock de volta antes do proximo efeito
            for ( std::size_t i = 0; i < this->m_roots.size( ); ++i )
            {
                if ( this->m_stock_binding[ i ] && !memory::safe_read<std::uintptr_t>( this->m_copy_binding[ i ] ).value_or( 0 ) )
                {
                    diag::writef( diag::level::error, "[grenade colors] %s copy data vanished; root=%s; %s color off", this->m_tag, this->m_roots[ i ], this->m_tag );
                    this->restore( );
                    this->m_faulted = true;
                    return;
                }
            }

            this->write_tint( color, std::isfinite( brightness ) ? std::clamp( brightness, 0.1f, max_brightness ) : 1.0f );

            // raiz stock: o mapa precacheia, mas pode chegar depois; tenta de 500 em 500 ms
            if ( this->m_swapped || ( this->m_waiting && now - this->m_wait_since < k_he_root_retry ) )
            {
                return;
            }
            this->m_waiting = false;
            bool all{ true };
            for ( std::size_t i = 0; i < this->m_roots.size( ); ++i )
            {
                if ( this->m_stock_binding[ i ] )
                {
                    continue;
                }
                bool fault{};
                const auto stock = loaded_binding( this->m_roots[ i ], fault );
                const auto copy_data = memory::safe_read<std::uintptr_t>( this->m_copy_binding[ i ] ).value_or( 0 );
                const auto stock_data = stock ? memory::safe_read<std::uintptr_t>( stock ).value_or( 0 ) : 0;
                if ( fault || !stock_data || !copy_data || stock_data == copy_data )
                {
                    all = false;
                    continue;
                }
                if ( !memory::safe_write( stock, copy_data ) )
                {
                    diag::writef( diag::level::error, "[grenade colors] %s binding write failed; root=%s", this->m_tag, this->m_roots[ i ] );
                    this->restore( );
                    this->m_faulted = true;
                    return;
                }
                this->m_stock_binding[ i ] = stock;
                this->m_stock_data[ i ] = stock_data;
                diag::writef( diag::level::info, "[grenade colors] %s root swapped %s data %p -> %p",
                    this->m_tag, this->m_roots[ i ], reinterpret_cast< void* >( stock_data ), reinterpret_cast< void* >( copy_data ) );
            }
            if ( all )
            {
                this->m_swapped = true;
            }
            else
            {
                this->m_waiting = true;
                this->m_wait_since = now;
            }
        }

        void particle_swap::release( )
        {
            this->restore( );
            this->drop_refs( );
            this->m_tint_key = ~0u;
            this->m_requested = false;
            this->m_waiting = false;
            this->m_resolved = false;
            this->m_faulted = false;
        }

        void particle_swap::shutdown( )
        {
            this->restore( );
            this->drop_refs( );
        }

        template <typename E, std::size_t N>
        constexpr std::array<const char*, N> entry_paths( const E ( &entries )[ N ] )
        {
            std::array<const char*, N> out{};
            for ( std::size_t i = 0; i < N; ++i )
            {
                out[ i ] = entries[ i ].path;
            }
            return out;
        }

        constexpr auto k_he_copies = entry_paths( hefx::k_entries );
        constexpr auto k_he_slots = [ ]
        {
            std::array<particle_swap::slot, std::size( hefx::k_tint_slots )> out{};
            for ( std::size_t i = 0; i < out.size( ); ++i )
            {
                const auto& s = hefx::k_tint_slots[ i ];
                out[ i ] = { s.system, s.renderer, s.light ? particle_swap::kind::standard_light : particle_swap::kind::sprite, s.base };
            }
            return out;
        }( );

        constexpr auto k_c4_copies = entry_paths( c4fx::k_entries );
        constexpr auto k_c4_slots = [ ]
        {
            std::array<particle_swap::slot, std::size( c4fx::k_tint_slots )> out{};
            for ( std::size_t i = 0; i < out.size( ); ++i )
            {
                const auto& s = c4fx::k_tint_slots[ i ];
                out[ i ] = { s.system, s.renderer, static_cast< particle_swap::kind >( s.kind ), s.base };
            }
            return out;
        }( );

        static_assert( std::size( hefx::k_stock_roots ) <= particle_swap::k_max_roots && std::size( hefx::k_entries ) <= particle_swap::k_max_systems );
        static_assert( std::size( c4fx::k_stock_roots ) <= particle_swap::k_max_roots && std::size( c4fx::k_entries ) <= particle_swap::k_max_systems );

        // explosao da HE (servidor) e LED do C4 (planted + trigger, dropped, nas costas)
        particle_swap s_explosion{ "explosion", hefx::k_stock_roots, k_he_copies, k_he_slots };
        particle_swap s_bomb_light{ "bomb light", c4fx::k_stock_roots, k_c4_copies, k_c4_slots };

        [[nodiscard]] std::uint8_t channel( float value )
        {
            return static_cast< std::uint8_t >( std::clamp( value, 0.0f, 255.0f ) );
        }

    } // namespace

    // ------------------------------------------------------------------ smoke

    bool grenade_colors::compute_smoke_value( float* out ) const
    {
        const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_grenade_colors;
        if ( !cfg.smoke.value )
        {
            return false;
        }

        // alpha = quanto da cor entra sobre o branco neutro do shader
        const auto c = cfg.smoke_color.value;
        const auto strength = static_cast< float >( c.a ) / 255.0f;
        const float rgb[ 3 ]{ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
        for ( int i = 0; i < 3; ++i )
        {
            out[ i ] = 1.0f + ( rgb[ i ] - 1.0f ) * strength;
        }
        out[ 3 ] = 1.0f;
        return true;
    }

    void grenade_colors::smoke_render_begin( )
    {
        if ( this->compute_smoke_value( this->m_smoke_value ) )
        {
            this->m_in_smoke_render.get( ) = true;
        }
    }

    void grenade_colors::smoke_render_end( )
    {
        this->m_in_smoke_render.get( ) = false;
    }

    const float* grenade_colors::smoke_color_for( std::uint32_t hash )
    {
        if ( hash == k_smoke_color_hash || !this->m_in_smoke_render.get( ) )
        {
            return nullptr;
        }
        if ( !this->m_logged_draw_inject )
        {
            this->m_logged_draw_inject = true;
            diag::writef( diag::level::info, "[grenade colors] smoke color -> draw attributes (hash %08x) %.2f %.2f %.2f",
                hash, this->m_smoke_value[ 0 ], this->m_smoke_value[ 1 ], this->m_smoke_value[ 2 ] );
        }
        return this->m_smoke_value;
    }

    const float* grenade_colors::smoke_color_view( std::uint32_t hash )
    {
        if ( hash == k_smoke_color_hash || !this->compute_smoke_value( this->m_view_value ) )
        {
            return nullptr;
        }
        if ( !this->m_logged_view_inject )
        {
            this->m_logged_view_inject = true;
            diag::writef( diag::level::info, "[grenade colors] smoke color -> view attributes" );
        }
        return this->m_view_value;
    }

    // ------------------------------------------------------------------ fire

    const char* __fastcall grenade_colors::effect_name( std::uintptr_t inferno )
    {
        const auto name = s_original ? s_original( inferno ) : nullptr;
        if ( !s_swap_ready || !name )
        {
            return name;
        }
        if ( name == s_molotov_name )
        {
            return k_tint_molotov;
        }
        if ( name == s_incendiary_name )
        {
            return k_tint_incendiary;
        }
        return name;
    }

    bool grenade_colors::install( )
    {
        this->m_install_tried = true;

        const auto client = memory::get_module_base( xs( "client.dll" ) );
        const auto particles = memory::get_module_base( xs( "particles.dll" ) );
        if ( !client || !particles )
        {
            diag::writef( diag::level::error, "[grenade colors] modules missing client=%p particles=%p",
                reinterpret_cast< void* >( client ), reinterpret_cast< void* >( particles ) );
            return false;
        }
        const auto client_end = client + memory::get_module_size( client );
        this->m_particles_base = particles;
        this->m_particles_end = particles + memory::get_module_size( particles );

        const auto vtable = memory::find_vtable_by_rtti( client, xs( "C_Inferno" ) );
        if ( !vtable )
        {
            diag::writef( diag::level::error, "[grenade colors] C_Inferno vtable not found; fire color off" );
            return false;
        }

        const auto in_client = [ & ]( std::uintptr_t address ) { return address >= client && address < client_end; };

        for ( auto slot = k_first_slot; slot < k_last_slot; ++slot )
        {
            const auto entry = memory::safe_read<std::uintptr_t>( vtable + slot * sizeof( std::uintptr_t ) ).value_or( 0 );
            if ( !in_client( entry ) )
            {
                break; // fim da vtable
            }

            std::uint8_t code[ k_getter_scan_bytes + 7 ]{};
            for ( std::size_t i = 0; i < sizeof( code ); ++i )
            {
                code[ i ] = memory::safe_read<std::uint8_t>( entry + i ).value_or( 0xCC );
            }

            const char* molotov{};
            const char* incendiary{};
            for ( std::size_t i = 0; i < k_getter_scan_bytes; ++i )
            {
                // lea r64, [rip+disp32]
                if ( ( code[ i ] != 0x48 && code[ i ] != 0x4C ) || code[ i + 1 ] != 0x8D || ( code[ i + 2 ] & 0xC7 ) != 0x05 )
                {
                    continue;
                }
                std::int32_t disp{};
                std::memcpy( &disp, &code[ i + 3 ], sizeof( disp ) );
                const auto target = entry + i + 7 + static_cast< std::intptr_t >( disp );
                if ( !in_client( target ) )
                {
                    continue;
                }
                if ( string_equals( target, k_stock_molotov ) )
                {
                    molotov = reinterpret_cast< const char* >( target );
                }
                else if ( string_equals( target, k_stock_incendiary ) )
                {
                    incendiary = reinterpret_cast< const char* >( target );
                }
            }

            if ( !molotov )
            {
                continue;
            }

            s_molotov_name = molotov;
            s_incendiary_name = incendiary;
            s_slot = vtable + slot * sizeof( std::uintptr_t );
            s_original = reinterpret_cast< effect_name_fn >( entry );
            if ( !write_slot( s_slot, reinterpret_cast< std::uintptr_t >( &grenade_colors::effect_name ) ) )
            {
                diag::writef( diag::level::error, "[grenade colors] vtable write failed slot=%zu", slot );
                s_slot = 0;
                s_original = nullptr;
                return false;
            }
            diag::writef( diag::level::info, "[grenade colors] fire name slot=%zu incendiary=%s",
                slot, incendiary ? "yes" : "no" );
            return true;
        }

        diag::writef( diag::level::error, "[grenade colors] fire name getter not found in C_Inferno vtable" );
        return false;
    }

    bool grenade_colors::load_resources( )
    {
        const auto init = PATTERN( patterns::init_particle_path_buffer_alt );
        const auto load = PATTERN( patterns::resource_system_load );
        if ( !init || !load || !addresses::globals::resource_system )
        {
            diag::writef( diag::level::error, "[grenade colors] resource loader unavailable; fire color off" );
            return false;
        }

        for ( const auto* path : { k_tint_molotov, k_tint_incendiary } )
        {
            struct buffer_string
            {
                std::uint32_t unknown1{};
                std::uint32_t unknown2{ 0xc00000c8 };
                union { std::uintptr_t pointer; std::uint8_t data[ 0xc8 ]; } storage{};
                std::uintptr_t unknown3{}, unknown4{};
            } buffer{};

            if ( !invoke( init, &buffer, path ) )
            {
                diag::writef( diag::level::error, "[grenade colors] path init fault; path=%s", path );
                return false;
            }
            buffer.unknown4 = 'fcpv';
            if ( !invoke( load, addresses::globals::resource_system, &buffer, "" ) )
            {
                diag::writef( diag::level::error, "[grenade colors] resource load fault; path=%s", path );
                return false;
            }
        }
        diag::writef( diag::level::info, "[grenade colors] fire resources loaded" );
        return true;
    }

    void grenade_colors::push_fire_tint( )
    {
        const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_grenade_colors;
        const auto c = cfg.fire_color.value;
        const auto brightness = std::isfinite( cfg.fire_brightness.value ) ? std::clamp( cfg.fire_brightness.value, 0.2f, 4.0f ) : 1.6f;
        const math::vector3 tint{ c.r / 255.0f * brightness, c.g / 255.0f * brightness, c.b / 255.0f * brightness };

        for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
        {
            if ( e.schema_hash != "C_Inferno"_hash || !e.ptr )
            {
                continue;
            }

            const auto effect = memory::safe_read<std::uintptr_t>( e.ptr + k_inferno_effect_offset ).value_or( 0 );
            if ( !effect )
            {
                continue;
            }
            const auto collection = memory::safe_read<std::uintptr_t>( effect + k_effect_collection_offset ).value_or( 0 );
            const auto vtable = collection ? memory::safe_read<std::uintptr_t>( collection ).value_or( 0 ) : 0;
            const auto function = vtable ? memory::safe_read<std::uintptr_t>( vtable + k_set_control_point_index * sizeof( std::uintptr_t ) ).value_or( 0 ) : 0;
            const auto in_particles = [ this ]( std::uintptr_t a ) { return a >= this->m_particles_base && a < this->m_particles_end; };
            if ( !in_particles( vtable ) || !in_particles( function ) )
            {
                if ( !this->m_logged_effect )
                {
                    this->m_logged_effect = true;
                    diag::writef( diag::level::warning, "[grenade colors] inferno effect layout mismatch effect=%p collection=%p vtable=%p",
                        reinterpret_cast< void* >( effect ), reinterpret_cast< void* >( collection ), reinterpret_cast< void* >( vtable ) );
                }
                continue;
            }

            if ( !call_set_control_point( function, collection, k_fire_tint_cp, &tint ) )
            {
                diag::writef( diag::level::error, "[grenade colors] set control point fault; fire color suspended" );
                this->m_faulted = true;
                s_swap_ready = false;
                return;
            }
        }
    }

    // Copia do materials/dev/smoke_volume.vmat stock (Source2Viewer, 2026-10-07):
    // mesmos parametros, so o g_vSmokeColor muda. Se a Valve mexer no material,
    // atualizar aqui (log mostra o original ao achar o handle).
    // Mexer em g_flDensity/g_flNoiseMax/g_flRayStepLength aqui so encolhe ou
    // afina a nuvem (testado em jogo 10-13): a transparencia de verdade e' o
    // smoke_alpha (lerp em volta da MboitFinalPass).
    constexpr char k_smoke_vmat_head[ ] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "smoke_volume.vfx"
	g_bExtraSample = 1
	g_nShadowInterpolateRaySteps = 4
	g_nShadowQuality = 4
	g_flAmbientStrength = 0.6
	g_flAOEffectDistance = 16.0
	g_flAOEffectStrength = 0.06
	g_flBoilStrength = -0.3
	g_flCSMDepthBiasX10 = -0.012
	g_flDensity = 0.85
	g_flDirectStrength = 0.35
	g_flInteriorDarkening = 0.5
	g_flNoiseMax = 1.05
	g_flNoiseMin = 0.0
	g_flNoiseNormalStrength = 0.5
	g_flNoiseNormalStrengthDirect = 0.5
	g_flNoiseOffset = -0.95
	g_flNoisePower = 1.0
	g_flNoiseScaleHigh = 7.0
	g_flNoiseScaleLow = 3.0
	g_flNoiseSpeed = 1.5
	g_flNoiseStrengthHigh = 0.35
	g_flNoiseStrengthLow = 0.5
	g_flRayStepLength = 6.0
	g_flRimLightStrength = 0.25
	g_flSmokeNoiseStrength = 0.8
	g_flVolumeNormalBlend = 0.5
	g_flWispy = 0.0
	g_tSmokeNoiseTex = resource:"materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex"
)#";

    std::uintptr_t grenade_colors::smoke_handle_slot( )
    {
        if ( !this->m_smoke_lookup_tried )
        {
            this->m_smoke_lookup_tried = true;
            this->m_smoke_handle_slot = find_precache_handle_slot( k_smoke_material );
            diag::writef( this->m_smoke_handle_slot ? diag::level::info : diag::level::error,
                "[grenade colors] smoke material handle slot=%p", reinterpret_cast< void* >( this->m_smoke_handle_slot ) );
        }
        return this->m_smoke_handle_slot;
    }

    void grenade_colors::restore_smoke_material( )
    {
        if ( this->m_smoke_swapped && this->m_smoke_handle_slot && this->m_smoke_original_binding )
        {
            (void) memory::safe_write( this->m_smoke_handle_slot, this->m_smoke_original_binding );
        }
        this->m_smoke_swapped = false;
    }

    void grenade_colors::push_smoke_material( )
    {
        float value[ 4 ]{};
        if ( !this->compute_smoke_value( value ) || this->m_smoke_faulted )
        {
            this->restore_smoke_material( );
            return;
        }
        const auto slot = this->smoke_handle_slot( );
        if ( !slot )
        {
            return;
        }

        const auto current = memory::safe_read<std::uintptr_t>( slot ).value_or( 0 );
        if ( !current )
        {
            return;
        }
        if ( !this->m_smoke_swapped )
        {
            this->m_smoke_original_binding = current;
        }

        // cor quantizada em 8 bits: a chave do cache
        const auto q = [ ]( float v ) { return static_cast< std::uint32_t >( std::clamp( std::lround( v * 255.0f ), 0l, 255l ) ); };
        const auto key = q( value[ 0 ] ) | ( q( value[ 1 ] ) << 8 ) | ( q( value[ 2 ] ) << 16 );

        auto binding = std::uintptr_t{};
        if ( const auto it = this->m_smoke_variants.find( key ); it != this->m_smoke_variants.end( ) )
        {
            binding = it->second;
        }
        else
        {
            // arrastando o picker: so compila quando a cor parar 150 ms
            const auto now = std::chrono::steady_clock::now( );
            if ( key != this->m_smoke_pending_key )
            {
                this->m_smoke_pending_key = key;
                this->m_smoke_pending_since = now;
            }
            if ( now - this->m_smoke_pending_since < std::chrono::milliseconds( 150 ) || this->m_smoke_variants.size( ) >= 256 )
            {
                return; // fica com o material atual ate compilar
            }

            // shader faz SrgbGammaToLinear(g_vSmokeColor): mandar sRGB, igual ao wireframe
            const auto kv = std::format( "{}\tg_vSmokeColor = [{}, {}, {}, 0.0]\n}}\n", k_smoke_vmat_head,
                ( key & 255 ) / 255.0f, ( ( key >> 8 ) & 255 ) / 255.0f, ( ( key >> 16 ) & 255 ) / 255.0f );
            const auto name = std::format( "materials/dev/amphs_smoke_volume_{:06x}.vmat", key );
            cstypes::strong_handle handle{};
            const auto material = systems::materials::load( kv.c_str( ), name.c_str( ), &handle );
            if ( !material || !handle.binding )
            {
                diag::writef( diag::level::error, "[grenade colors] smoke material compile failed key=%06x; smoke color off", key );
                this->m_smoke_faulted = true;
                this->restore_smoke_material( );
                return;
            }
            binding = reinterpret_cast< std::uintptr_t >( handle.binding );
            this->m_smoke_variants.emplace( key, binding );
            diag::writef( diag::level::info, "[grenade colors] smoke material compiled key=%06x mat=%p", key, reinterpret_cast< void* >( material ) );
        }

        if ( current != binding && memory::safe_write( slot, binding ) )
        {
            this->m_smoke_swapped = true;
        }
    }

    void grenade_colors::on_frame_stage( )
    {
        this->push_smoke_material( );

        const auto& cfg = settings::g_esp.m_projectile.m_overlay.m_grenade_colors;
        s_explosion.update( cfg.explosion.value, cfg.explosion_color.value, cfg.explosion_brightness.value, 4.0f );
        const auto& other = settings::g_esp.m_other;
        s_bomb_light.update( other.bomb_light.value, other.bomb_light_color.value, other.bomb_light_brightness.value, 8.0f );

        if ( !cfg.fire.value || this->m_faulted )
        {
            s_swap_ready = false;
            return;
        }

        if ( !this->m_install_tried )
        {
            this->m_installed = this->install( );
        }
        if ( !this->m_installed || !systems::g_local.get( ).is_valid( ) )
        {
            s_swap_ready = false;
            return;
        }

        if ( !this->m_resources_loaded )
        {
            this->m_resources_loaded = this->load_resources( );
            if ( !this->m_resources_loaded )
            {
                this->m_faulted = true;
                return;
            }
        }

        s_swap_ready = true;
        this->push_fire_tint( );
    }

    void grenade_colors::release( )
    {
        // materiais criados morrem com o mapa: handle original de volta, cache limpo
        this->restore_smoke_material( );
        this->m_smoke_variants.clear( );
        this->m_smoke_pending_key = ~0u;
        this->m_smoke_faulted = false;
        // explosao / luz do C4: data stock de volta ANTES do resource system descarregar o mapa
        s_explosion.release( );
        s_bomb_light.release( );
        s_swap_ready = false;
        this->m_resources_loaded = false;
        this->m_faulted = false;
        this->m_logged_effect = false;
    }

    void grenade_colors::shutdown( )
    {
        this->restore_smoke_material( );
        s_explosion.shutdown( );
        s_bomb_light.shutdown( );
        s_swap_ready = false;
        if ( s_slot && s_original )
        {
            write_slot( s_slot, reinterpret_cast< std::uintptr_t >( s_original ) );
        }
        s_slot = 0;
    }

} // namespace features::world
