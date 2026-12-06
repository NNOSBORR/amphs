"""Author the bullet tracer style particles (World > bullet tracers > style).

Every style shares the control point contract used by impacts::play_bullet_tracer:
  CP0 = eye position (path start)    CP1 = impact (path end)
  CP2 = RGB color 0..255             CP3.x = lifetime in seconds
  CP4.x = width multiplier (1.0 = default). CP4 MUST be set, an unset CP reads 0.
Only stock pak01 textures are referenced, so nothing besides the vpcf is embedded.
The index order of STYLES is persisted in configs: append, never reorder.
A style may be (parent, [children]): the children are written as tracer_<style>_c<N>.vpcf,
referenced by the parent's m_Children (they read the parent's CPs) and embedded too (embed.py).
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'worldfx'))
import kv3  # noqa: E402

HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource


def lit(value):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(value)}


def width(base):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': 4, 'm_nVectorComponent': 0,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(base)}


def rope(texture, radius, overbright, illum, vworld, vscroll, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD',
         bloom_only=False, through_walls=True, tess=(4, 8), alpha=None):
    r = {'_class': 'C_OP_RenderRopes',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_nMinTesselation': tess[0], 'm_nMaxTesselation': tess[1],
         'm_flTextureVWorldSize': lit(vworld), 'm_flTextureVScrollRate': lit(vscroll),
         'm_flSelfIllumAmount': lit(illum), 'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': width(radius)}
    if bloom_only:
        r['m_bOnlyRenderInEffectsBloomPass'] = True
    if through_walls:
        r['m_bDisableZBuffering'] = True
    if alpha is not None:
        r['m_flAlphaScale'] = lit(alpha)
    return r


def sprites(texture, radius, overbright, through_walls=True):
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
         'm_flSelfIllumAmount': lit(1.0), 'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': width(radius)}
    if through_walls:
        r['m_bDisableZBuffering'] = True
    return r


def oscillate(rate, freq_min, freq_max):
    return {'_class': 'C_OP_OscillateVector', 'm_RateMin': [-rate] * 3, 'm_RateMax': [rate] * 3,
            'm_FrequencyMin': [freq_min] * 3, 'm_FrequencyMax': [freq_max] * 3}


def system(points, renderers, operators=(), initializers=(), fade_out=0.6, fade_in=0.1):
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': points, 'm_flConstantLifespan': 0.0,
        'm_Emitters': [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(points)}],
        'm_Initializers': [
            {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 3, 'm_InputValue': lit(3.0)},
            {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 1, 'm_InputValue': {
                'm_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nMapType': 'PF_MAP_TYPE_REMAP',
                'm_nControlPoint': 3, 'm_nVectorComponent': 0,
                'm_flInput0': 0.25, 'm_flInput1': 10.0, 'm_flOutput0': 0.25, 'm_flOutput1': 10.0}},
            {'_class': 'C_INIT_CreateSequentialPathV2', 'm_flNumToAssign': lit(points),
             'm_PathParams': {'m_nEndControlPointNumber': 1}},
            *initializers],
        'm_Operators': [
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': fade_out},
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': fade_in},
            {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 2, 'm_nFieldOutput': 6,
             'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]},
            *operators,
            {'_class': 'C_OP_Decay'}],
        'm_Renderers': list(renderers),
    }


def jitter(amount):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [-amount] * 3, 'm_OffsetMax': [amount] * 3}


def rand(field, low, high):
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field,
            'm_InputValue': {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(low), 'm_flRandomMax': float(high)}}


def vec(values):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(v) for v in values]}


def star_sprites(texture, radius, overbright, alpha=1.0, sequence=None):
    r = sprites(texture, radius, overbright)
    r['m_flDiffuseAmount'] = lit(0.0)
    r['m_vecTexturesInput'][0]['m_TextureControls'] = {'m_bClampUVs': True}
    if alpha != 1.0:
        r['m_flAlphaScale'] = lit(alpha)
    if sequence is not None:
        r['m_nSequenceOverride'] = lit(sequence)
    return r


def stars_child(points, radius, spin, drift, fall, renderers, twinkle=(6.0, 3, 9), spread=2.5):
    """Loose sparkles scattered along the shot (same CP contract, read from the parent):
    each one spins, twinkles, drifts out of the line and slowly falls while it fades."""
    return system(points, renderers, [
        {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec((0, 0, -fall)), 'm_fDrag': lit(.08)},
        {'_class': 'C_OP_SpinUpdate'},
        {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -twinkle[0], 'm_RateMax': twinkle[0],
         'm_FrequencyMin': float(twinkle[1]), 'm_FrequencyMax': float(twinkle[2])},
        {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 1.0, 'm_flEndScale': .35}], [
        jitter(spread),
        rand(3, *radius), rand(4, 0, 360), rand(5, -spin, spin), rand(7, .75, 1.0),
        {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec([-drift] * 3),
         'm_LocalCoordinateSystemSpeedMax': vec([drift] * 3)}],
        fade_out=.7, fade_in=.03)


# CS2's own star (particles/ui/xpshop/*): 2-sequence sheet, 0 = crisp 5-point star, 1 = soft star.
XP_STAR = 'materials/particle/ui/xp_star.vtex'
GLINT = 'materials/effects/yellowflare_color_tga_ae5d47d.vtex'  # 4-point glint of CS sparks

STYLES = [
    # 0 laser: the original tracer.vpcf, decompiled 1:1 (plus CP4 width).
    ('laser', system(8, [
        rope('materials/sprites/laserbeam.vtex', .15, 1.5, 5.0, 50, -125),
        rope('materials/particle/beam_energy_01.vtex', .75, 1.5, 7.5, 65, -125, bloom_only=True)],
        [oscillate(1.5, 6, 8)])),
    # 1 energy: crackling energy strands around a white hot core.
    ('energy', system(10, [
        rope('materials/particle/beam_hotwhite.vtex', .35, 2.0, 5.0, 60, -200),
        rope('materials/particle/beam_energy_contrast_01.vtex', 1.4, 2.5, 6.0, 90, -320),
        rope('materials/particle/beam_energy_01.vtex', 2.2, 1.5, 6.0, 120, 260, bloom_only=True)],
        [oscillate(2.5, 8, 12)])),
    # 2 lightning: jagged path (no tessellation smoothing) that keeps re-crackling.
    ('lightning', system(28, [
        rope('materials/particle/beam_hotwhite.vtex', .3, 4.0, 6.0, 40, 0, tess=(1, 1)),
        rope('materials/particle/tile/tile_electric_01.vtex', 1.6, 2.0, 6.0, 120, -400, tess=(1, 1)),
        rope('materials/particle/beam_energy_01.vtex', 2.4, 1.5, 7.0, 100, -200, bloom_only=True, tess=(1, 1))],
        [oscillate(70.0, 14, 22)], [jitter(7.0)], fade_out=.75, fade_in=.02)),
    # 3 plasma: wide flowing plasma tube.
    ('plasma', system(12, [
        rope('materials/particle/beam_hotwhite.vtex', .25, 2.0, 5.0, 60, -150),
        rope('materials/particle/tile/tile_noise_plasma.vtex', 1.5, 2.0, 5.0, 140, -260),
        rope('materials/particle/tile/tile_beam_hollow.vtex', 2.2, 1.2, 5.0, 180, 180, bloom_only=True)],
        [oscillate(4.0, 3, 5)])),
    # 4 wave: squiggly ribbon that scrolls along the shot.
    ('wave', system(12, [
        rope('materials/particle/tile/tile_beam_squigly.vtex', 1.2, 2.5, 5.0, 110, -380),
        rope('materials/particle/tile/tile_beam_hollow.vtex', 1.8, 1.2, 5.0, 150, 220, bloom_only=True)],
        [oscillate(3.0, 4, 6)])),
    # 5 smoke: short hot core plus a gray smoke trail that rises and spreads.
    ('smoke', system(24, [
        rope('materials/particle/beam_hotwhite.vtex', .2, 2.0, 4.0, 40, -200, alpha=.6),
        rope('materials/particle/beam_smoke_01.vtex', 2.6, 1.0, 0.0, 140, -20,
             blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', through_walls=False, alpha=.85)],
        [{'_class': 'C_OP_BasicMovement', 'm_Gravity': {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [0.0, 0.0, 6.0]},
          'm_fDrag': lit(.05)},
         oscillate(6.0, .6, 1.4),
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 1.0, 'm_flEndScale': 3.2}],
        [{'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': {'m_vLiteralValue': [-4, -4, 0]},
          'm_LocalCoordinateSystemSpeedMax': {'m_vLiteralValue': [4, 4, 6]}}],
        fade_out=.85, fade_in=.02)),
    # 6 fire: burning beam (texture is colored: leave the color white for natural fire).
    ('fire', system(14, [
        rope('materials/particle/beam_fire_01.vtex', 1.1, 2.0, 5.0, 90, -300),
        rope('materials/particle/flames/beam_flame.vtex', 1.8, 1.8, 5.0, 120, -450),
        rope('materials/particle/beam_energy_01.vtex', 2.0, 1.2, 5.0, 100, -200, bloom_only=True)],
        [oscillate(5.0, 5, 9)])),
    # 7 pearls: glowing beads strung on a faint thread.
    ('pearls', system(48, [
        rope('materials/particle/beam_hotwhite.vtex', .15, 1.5, 4.0, 40, 0, alpha=.35),
        sprites('materials/particle/particle_glow_05.vtex', 1.6, 3.0)],
        [oscillate(1.0, 2, 4)])),
    # 8 solid: crisp beam, no glow, no wobble.
    ('solid', system(4, [
        rope('materials/particle/beam_taser.vtex', .35, 1.5, 5.0, 50, 0)])),
    # 9 stars: thin glowing thread + CS2's 5-point stars spinning/twinkling along the shot, sprinkled
    # with 4-point glints (the look of the game's XP/MVP star particles).
    ('stars', (system(8, [
        rope('materials/particle/beam_hotwhite.vtex', .18, 1.5, 4.0, 40, -120, alpha=.8),
        rope('materials/particle/beam_energy_01.vtex', .9, 1.2, 5.0, 60, -120, bloom_only=True)],
        [oscillate(1.0, 4, 6)]), [
        stars_child(36, (1.6, 3.6), 220, 7.0, 10.0, [
            star_sprites('materials/particle/particle_glow_05.vtex', 2.2, 1.5, alpha=.35),
            star_sprites(XP_STAR, 1.0, 3.0, sequence=0)]),
        stars_child(60, (.5, 1.3), 90, 12.0, 4.0, [
            star_sprites(GLINT, 1.0, 4.0)], twinkle=(10.0, 8, 16), spread=4.0)])),
]


def build_effects():
    """(file name, data) in STYLES order (the C++ path table follows it), children after their parent."""
    out = []
    for name, data in STYLES:
        children = []
        if isinstance(data, tuple):
            data, children = data
            data['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/tracer_{name}_c{i}.vpcf')}
                                  for i in range(len(children))]
        out.append((name, data))
        out.extend((f'{name}_c{i}', child) for i, child in enumerate(children))
    return out


EFFECTS = build_effects()


def main():
    out = ROOT / 'content/particles/embedded'
    out.mkdir(parents=True, exist_ok=True)
    for name, data in EFFECTS:
        (out / f'tracer_{name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
    print('Generated', len(EFFECTS), 'tracer files:', ', '.join(n for n, _ in EFFECTS))


if __name__ == '__main__':
    main()
