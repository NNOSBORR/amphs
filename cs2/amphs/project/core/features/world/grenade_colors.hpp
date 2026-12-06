#pragma once
#include <chrono>
#include <cstdint>
#include <unordered_map>
#include <utilities/math/math.hpp>
#include <utilities/tls.hpp>

namespace features::world {

    // World > grenades: cor de verdade da smoke e do fogo, cada um com a sua.
    //
    // Smoke (v3, 10-07): o g_vSmokeColor sai do PROPRIO material
    // materials/dev/smoke_volume.vmat e e compilado no load (injecao em atributos
    // e escrita no KV do material rodaram em jogo e nao mudaram nada). O client
    // guarda esse material numa lista de precache estatica {nome, ?, &handle};
    // achamos o handle pelo ponteiro da string e trocamos o binding dele por uma
    // copia compilada com a cor (cache por cor, igual ao wireframe RGBA). Original
    // volta ao desligar, no level shutdown (copias morrem com o mapa) e no unload.
    //
    // Smoke v1: o shader do volume (smoke_volume.vfx) multiplica tudo por
    // g_vSmokeColor, que ele le dos atributos do draw (EVAL do hash
    // murmur2("g_vsmokecolor") = 0x0CC8476C, default 1,1,1). O render_smoke monta
    // esses atributos com set_shader_param (ja hookado): enquanto a thread esta
    // dentro do render_smoke, cada set_shader_param no mapa da smoke ganha o nosso
    // g_vSmokeColor junto, e o mapa da view (set_postprocess_vec) tambem, pro
    // compute do volume. Nada de entidade nem de buffer (o m_vSmokeColor da
    // entidade so vai pro cbuffer por smoke, que o shader nao usa como cor).
    //
    // Fogo: o C_Inferno escolhe o efeito por um virtual que devolve
    // "particles/inferno_fx/{molotov|incendiary}_groundfire.vpcf". A entrada desse
    // slot na vtable do C_Inferno passa a devolver a copia tingivel
    // (tools/infernofx, servida pelo service_read), com texturas dessaturadas e
    // cor = CP16. Todo frame (stage 7) o CP16 de cada C_Inferno recebe a cor.
    // Fogo que ja estava queimando quando ligou termina com o efeito original.
    //
    // Explosao da HE (10-13): nao sai de codigo do client. O servidor manda a
    // mensagem do particle manager com o resource id de
    // particles/explosions_fx/explosion_hegrenade_{brief|dirt|snow}.vpcf (ou
    // explosion_basic.vpcf no ar) e o client resolve pelo resource system. Entao
    // o DATA do binding stock (binding+0 = CParticleSystemDefinition*) passa a
    // apontar pra definicao da copia tingivel (tools/hefx), e a cor vai direto no
    // literal do m_vecColorScale dos renderers tingidos (sem CP: ninguem no
    // client sabe o indice do efeito criado pelo servidor). Data original volta
    // ao desligar, no level shutdown (antes do resource system descarregar) e no
    // unload. Explosao em curso termina com a cor que ja tinha.
    //
    // Luz do C4 (10-16, world > bomb & other > bomb light): mesma troca de binding
    // (particle_swap no .cpp) com as copias de tools/c4fx dos 4 c4_*light*.vpcf
    // (planted a cada bip + trigger, dropped, nas costas). As texturas sao cinza; a
    // cor stock vinha so do m_ConstantColor, que nas copias e branco, entao cor *
    // brilho vao no m_vecColorScale dos sprites e no m_vColorBlend da Omni2Light
    // (a luz no chao). Bip novo ja sai na cor; o que ja estava aceso termina stock.
    class grenade_colors
    {
    public:
        // murmur2("g_vsmokecolor", 0x31415926)
        static constexpr std::uint32_t k_smoke_color_hash{ 0x0CC8476Cu };
        static constexpr int k_fire_tint_cp{ 16 };

        // render thread (hook render_smoke / set_shader_param)
        void smoke_render_begin( );
        void smoke_render_end( );
        [[nodiscard]] const float* smoke_color_for( std::uint32_t hash );
        // mapa de atributos da view (set_postprocess_vec), qualquer thread
        [[nodiscard]] const float* smoke_color_view( std::uint32_t hash );

        // game thread
        void on_frame_stage( );
        void release( );   // level shutdown: resources morrem com o mapa
        void shutdown( );  // unload: devolve o slot original da vtable

    private:
        using effect_name_fn = const char*( __fastcall* )( std::uintptr_t );
        static const char* __fastcall effect_name( std::uintptr_t inferno );

        bool install( );
        void push_smoke_material( );
        void restore_smoke_material( );
        [[nodiscard]] std::uintptr_t smoke_handle_slot( );
        bool load_resources( );
        void push_fire_tint( );

        [[nodiscard]] bool compute_smoke_value( float* out ) const;

        alignas( 16 ) float m_smoke_value[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
        alignas( 16 ) float m_view_value[ 4 ]{ 1.0f, 1.0f, 1.0f, 1.0f };
        bool m_logged_draw_inject{};
        std::uintptr_t m_smoke_handle_slot{};
        std::uintptr_t m_smoke_original_binding{};
        std::unordered_map<std::uint32_t, std::uintptr_t> m_smoke_variants{}; // cor -> binding compilado
        std::uint32_t m_smoke_pending_key{ ~0u };
        std::chrono::steady_clock::time_point m_smoke_pending_since{};
        bool m_smoke_lookup_tried{};
        bool m_smoke_swapped{};
        bool m_smoke_faulted{};
        bool m_logged_view_inject{};
        utilities::tls_var<bool> m_in_smoke_render{};

        static inline effect_name_fn s_original{};
        static inline std::uintptr_t s_slot{};
        static inline const char* s_molotov_name{};
        static inline const char* s_incendiary_name{};
        static inline bool s_swap_ready{};

        std::uintptr_t m_particles_base{};
        std::uintptr_t m_particles_end{};
        bool m_install_tried{};
        bool m_installed{};
        bool m_resources_loaded{};
        bool m_faulted{};
        bool m_logged_effect{};
    };

    inline grenade_colors g_grenade_colors{};

} // namespace features::world
