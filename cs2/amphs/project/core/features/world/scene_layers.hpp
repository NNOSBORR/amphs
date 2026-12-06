#pragma once
// Gatilho do motor pro object snow (neve no topo de props NO MEIO do frame):
// hook em CRenderBatchList::Begin (scenesystem) grava, no 1o batch de cada layer
// da view "Player 0" que vem DEPOIS da ancora ("Characters AlphaTest Forward";
// fallback "label: BeforeTranslucent"), um comando de callback de render thread
// (IRenderContext vfunc 142, opcode 0x8014). Na reproducao da display list
// (cmd_interpreter, render thread, immediate context) o callback roda o pass na
// ordem exata dos draws: antes de molotov/fumaca/particulas/translucidos.
// RE: C:\Users\mahir\ida_work\cs2_20261007\translucent_hook.md.
//
// Seguranca: a parte de thread de job (on_layer_begin) so roda depois que
// install( ) conferiu os offsets no codigo do Begin e a vtable do contexto de
// software, e depois que o Present validou o layout da lista de layers com
// leitura segura (SEH so na thread do Present). Qualquer falha => fica
// desligado e o object snow usa a heuristica de estado D3D (postfx_depth).

namespace features::world::scene_layers {

    // Thread de init: begin = alvo original do hook (antes de qualquer chamada).
    bool install( std::uintptr_t begin );
    // Thread de job, depois do Begin original, so com (flags & 3) != 0.
    void on_layer_begin( std::uintptr_t batch, std::uintptr_t view, std::uintptr_t layer );
    // Thread do Present (antes do postfx): valida layout, liga/desliga, status.
    void on_present( );
    // Shutdown: para de gravar e espera ~3 Presents (callbacks ja gravados).
    void shutdown_drain( );

} // namespace features::world::scene_layers
