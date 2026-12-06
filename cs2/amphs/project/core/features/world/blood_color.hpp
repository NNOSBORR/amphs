#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <utilities/math/math.hpp>

namespace hooking { struct mid_context; }

namespace features::world {

    // Blood color (world > effects > blood color).
    //
    // O sangue de mundo do CS2 sai do effect dispatch "csblood" (fx_cs_blood.cpp,
    // FX_CSBloodSpray, client sub_180D22040 em 2026-10-06): escolhe
    // particles/blood_impact/blood_impact_{high,med,low}.vpcf pelo dano (friendly =
    // tiro em aliado, poeira cinza, fica vanilla) e cria com o MESMO
    // particle_create_effect que o cheat usa. Esse create NAO pode ser hookado (o
    // PATTERN dele e resolvido por call site em varios lugares do cheat — armadilha
    // conhecida), entao sao 2 midhooks no proprio FX_CSBloodSpray
    // (pattern blood_spray_create):
    //   +0x00 `mov r8, rbx` antes do create: rbx = path; trocamos pela copia
    //         recoloravel (tools/bloodfx) quando ligado e o set ja carregou.
    //   +0x15 `mov edx, [rsp+70h]` depois do create: rax = particle manager,
    //         [rsp+70h] = indice do efeito; escrevemos a cor no CP16 (0..255).
    // As copias multiplicam o brilho original pelo CP16 (C_OP_RemapCPtoVector
    // scale initial), entao a cor e viva: rainbow regrava o CP16 dos efeitos
    // recentes todo frame. Decals no chao/parede sao filhos do mesmo efeito
    // (C_OP_RenderProjected) com material proprio cinza -> recoloridos junto.
    // Desligado (zero do blank profile) = nada e trocado, sangue 100% vanilla.
    class blood_color
    {
    public:
        void install( );          // thread de init (cheat::initialize)
        void on_frame_stage( );   // stage 7, sem gate: precache do set + rainbow vivo
        void release( );          // level shutdown

    private:
        static void __fastcall on_before_create( hooking::mid_context& ctx );
        static void __fastcall on_after_create( hooking::mid_context& ctx );

        [[nodiscard]] static math::vector3 current_color( );
        [[nodiscard]] static bool load_set( int set );
        // estado (sets carregados, swap pendente, efeitos recentes) fica no .cpp
    };

    inline blood_color g_blood_color{};

} // namespace features::world
