#pragma once
// Leitura crua da lista de layers de uma CSceneView (scenesystem, build
// 2026-10-07, RE em ida_work/cs2_20261007/translucent_hook.md). Sem SEH e
// sem alocacao: roda em THREAD DE JOB dentro do CRenderBatchList::Begin, e so
// depois que o layout foi validado no Present (scene_layers.cpp, safe_read).
#include <cstdint>
#include <cstring>

namespace features::world::scene_layers::walk {

    struct layout
    {
        std::uintptr_t layer_name{ 0x4B8 };   // char[64] inline (conferido no codigo do Begin)
        std::uintptr_t layer_type{ 0x2C };    // 0 draw-list, 1/2 procedural, 3 label, 4 gpu-cull
        std::uintptr_t layer_flags{ 0x48 };   // LAYERFLAGS u64
        std::uintptr_t list_mem{ 0x3484 };    // u32, & 0x7FFFFFFF != 0 => tem memoria
        std::uintptr_t list_base{ 0x3488 };   // elementos de 16 B: +0 CSceneLayer*, +0xA proximo (u16)
        std::uintptr_t list_head{ 0x3490 };   // u16, 0xFFFF = fim
        std::uintptr_t list_count{ 0x3496 };  // u16
        std::uintptr_t elem_next{ 0xA };
        std::uintptr_t elem_size{ 16 };
    };

    inline bool name_eq( const char* s, const char* lit )
    {
        return std::memcmp( s, lit, std::strlen( lit ) + 1 ) == 0;   // nomes sao char[64] inline
    }

    // Ancora A: ultimo opaco antes do fogo do molotov. B (fallback, vem depois):
    // rotulo que o CS2 poe antes de fumaca/particulas/translucidos.
    inline bool is_anchor( const char* n )
    {
        return name_eq( n, "Characters AlphaTest Forward" ) || name_eq( n, "label: BeforeTranslucent" );
    }

    // +1 = layer depois da ancora, -1 = ancora ou antes, 0 = nao achou.
    // Laco com teto (512) e indice validado; so derefs que o motor faz igual.
    inline int classify( std::uintptr_t view, std::uintptr_t layer, const layout& L )
    {
        if ( !( *reinterpret_cast< const std::uint32_t* >( view + L.list_mem ) & 0x7FFFFFFFu ) ) return 0;
        const auto base = *reinterpret_cast< const std::uintptr_t* >( view + L.list_base );
        const auto count = *reinterpret_cast< const std::uint16_t* >( view + L.list_count );
        auto idx = *reinterpret_cast< const std::uint16_t* >( view + L.list_head );
        bool after = false;
        for ( int guard = 0; base && idx != 0xFFFF && idx < 4096 && guard <= count && guard < 512; ++guard )
        {
            const auto e = base + L.elem_size * idx;
            const auto l = *reinterpret_cast< const std::uintptr_t* >( e );
            if ( l == layer ) return after ? 1 : -1;
            if ( l && !after && is_anchor( reinterpret_cast< const char* >( l + L.layer_name ) ) ) after = true;
            idx = *reinterpret_cast< const std::uint16_t* >( e + L.elem_next );
        }
        return 0;
    }

    // Layers que desenham o ceu 2D: "Skybox" na view principal, "Sky" na
    // Csgo3DSkyboxView (strings do client.dll, build 2026-10-08).
    inline bool is_sky_layer( const char* n )
    {
        return name_eq( n, "Sky" ) || name_eq( n, "Skybox" );
    }

    // Shader sky: 2 = a propria layer e' de ceu, 1 = vem depois de uma layer de
    // ceu na lista da view, 0 = antes / nao achou. Mesmas regras do classify.
    inline int classify_sky( std::uintptr_t view, std::uintptr_t layer, const layout& L )
    {
        if ( is_sky_layer( reinterpret_cast< const char* >( layer + L.layer_name ) ) ) return 2;
        if ( !( *reinterpret_cast< const std::uint32_t* >( view + L.list_mem ) & 0x7FFFFFFFu ) ) return 0;
        const auto base = *reinterpret_cast< const std::uintptr_t* >( view + L.list_base );
        const auto count = *reinterpret_cast< const std::uint16_t* >( view + L.list_count );
        auto idx = *reinterpret_cast< const std::uint16_t* >( view + L.list_head );
        bool after = false;
        for ( int guard = 0; base && idx != 0xFFFF && idx < 4096 && guard <= count && guard < 512; ++guard )
        {
            const auto e = base + L.elem_size * idx;
            const auto l = *reinterpret_cast< const std::uintptr_t* >( e );
            if ( l == layer ) return after ? 1 : 0;
            if ( l && !after && is_sky_layer( reinterpret_cast< const char* >( l + L.layer_name ) ) ) after = true;
            idx = *reinterpret_cast< const std::uint16_t* >( e + L.elem_next );
        }
        return 0;
    }

} // namespace features::world::scene_layers::walk
