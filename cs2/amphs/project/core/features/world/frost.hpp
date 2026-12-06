#pragma once

// Frost (world > weather, "frost"): a geada NATIVA do CS2 (chegou no update de
// 2026-11-11) em players, maos/luvas, armas e galinhas. O jogo ja tem tudo —
// textura materials/dev/frost.vtex, estado por entidade (cresce ao ar livre,
// derrete debaixo de teto, o cano esquenta a cada tiro) — mas so liga em mapa
// com info_map_parameters "frostenabled".
//
// 2026-11-17 (CS2 1.41.9.8): as convars r_csgo_frost_* SAIRAM. A geada liga por
// mundo: CMapInfo -> WorldRendererMgr->SetFrostEnabled( world, m_bFrostEnabled )
// (vfunc 0x1C8; IsFrostEnabled = 0x1D0; CMapInfo::m_bFrostEnabled = +0x630).
// O amphs chama SetFrostEnabled( mundo do pawn local, true ) e devolve o padrao
// do mapa ao desligar (patterns::frost_world_setter). Tempos agora fixos no jogo.
// Build antigo (11-11..11-16): convar r_csgo_frost_force = 1, como antes.
//
// RE (client.dll de 2026-11-11, strings + disassembly):
//   r_csgo_frost_force            int   -1 mapa / 0 off / 1 on   (FCVAR_DEVELOPMENTONLY)
//   r_csgo_frost_grow_time        float 10 s ate cobrir tudo ao ar livre
//   r_csgo_frost_melt_time        float 10 s pra derreter debaixo de teto
//   r_csgo_frost_dry_time         float 20 s pro derretido secar
//   r_csgo_frost_indoor_distance  float 128 u andados sem ceu ate o frio sumir
//   r_csgo_frost_heat_*           calor do cano / pano do molotov (ficam no padrao)
// Atualizacao do estado: client.dll sub_C8F9E0( estado, entidade, origem ).
// "Ceu aberto" = sub_C8E870( entidade, origem ): trace 4096 u pra cima, mascara
// 0x1C100B; true = nao bateu ou bateu em ceu. "keep indoors" hooka esse teste e
// responde sempre true (patterns::frost_sky_test): a geada nao derrete nunca.
//
// Thread do jogo (frame stage 7). Originais guardados na 1a escrita e devolvidos
// ao desligar / no unload — so se ninguem mexeu na convar depois de nos.
namespace features::world::frost {

    void on_frame_stage( );
    void shutdown( );

    // Hook do teste de ceu (thread do jogo): true = responder "aberto" sem tracar.
    [[nodiscard]] bool force_sky_open( );

} // namespace features::world::frost
