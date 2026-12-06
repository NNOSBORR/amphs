"""Author the grenade trail particles (World > grenades > in flight > grenade trail).

One effect per live projectile, created by features/world/impl/nade_trail.cpp.
Every style (and its child systems) shares the same control point contract:
  CP0 = projectile position, moved every frame. Particles are born at CP0 and
        stay in WORLD space (no PositionLock), so the trail is left behind.
  CP1 = RGB color 0..255
  CP2 = (density, simulation speed, 0). density 0 stops emission: that is how a
        trail fades out naturally after the grenade is gone. speed must be 1.
  CP3.x = particle lifetime in seconds (trail length in time)
  CP4 = (size multiplier, alpha 0..1, 0)
Every CP above MUST be set by the C++ side: an unset CP reads 0 (invisible).
Only stock pak01 textures are referenced, so nothing besides the vpcf is embedded.
The index order of STYLES is persisted in configs: append, never reorder.
"""
from pathlib import Path
import copy
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
import kv3  # noqa: E402

HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource
VERSION = 'v1'


def lit(value):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(value)}


def cp(point, component, factor=None):
    value = {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': point, 'm_nVectorComponent': component}
    if factor is not None:
        value.update({'m_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(factor)})
    return value


def lifetime(scale=1.0, low=0.1, high=6.0):
    # CP3.x seconds, clamped; children use a fraction of it.
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 1, 'm_InputValue': {
        'm_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nMapType': 'PF_MAP_TYPE_REMAP',
        'm_nControlPoint': 3, 'm_nVectorComponent': 0,
        'm_flInput0': low, 'm_flInput1': high, 'm_flOutput0': low * scale, 'm_flOutput1': high * scale}}


def fixed_lifetime(low, high):
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 1,
            'm_InputValue': {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': low, 'm_flRandomMax': high}}


def radius(low, high=None):
    if high is None:
        return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 3, 'm_InputValue': lit(low)}
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': 3,
            'm_InputValue': {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': low, 'm_flRandomMax': high}}


def at_cp0(speed=None):
    init = {'_class': 'C_INIT_CreateWithinSphereTransform'}
    if speed:
        init['m_fSpeedMin'] = lit(speed[0])
        init['m_fSpeedMax'] = lit(speed[1])
    return init


def color_from_cp1():
    return {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': 6,
            'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}


def renderer_controls(r, size):
    # CP4.x scales every renderer's base radius, CP4.y is the global alpha.
    r['m_flRadiusScale'] = cp(4, 0, size)
    r['m_flAlphaScale'] = cp(4, 1)
    return r


def rope(texture, size, overbright, vworld=60.0, vscroll=0.0, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD',
         bloom_only=False, illum=1.0, tess=(2, 6)):
    r = {'_class': 'C_OP_RenderRopes',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_nMinTesselation': tess[0], 'm_nMaxTesselation': tess[1],
         'm_flTextureVWorldSize': lit(vworld), 'm_flTextureVScrollRate': lit(vscroll),
         'm_flSelfIllumAmount': lit(illum), 'm_flOverbrightFactor': lit(overbright)}
    if bloom_only:
        r['m_bOnlyRenderInEffectsBloomPass'] = True
    return renderer_controls(r, size)


def sprites(texture, size, overbright, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD'):
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': lit(1.0), 'm_flOverbrightFactor': lit(overbright)}
    return renderer_controls(r, size)


def streaks(texture, size, overbright, min_length=2.0, max_length=24.0):
    r = {'_class': 'C_OP_RenderTrails',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
         'm_flMinLength': min_length, 'm_flMaxLength': max_length,
         'm_flSelfIllumAmount': lit(1.0), 'm_flOverbrightFactor': lit(overbright)}
    return renderer_controls(r, size)


def system(rate, cap, renderers, initializers, operators=(), children=(), fade_out=.85, fade_in=0.0,
           taper=(1.0, 0.15)):
    ops = [] if any(o.get('_class') == 'C_OP_BasicMovement' for o in operators) else [{'_class': 'C_OP_BasicMovement'}]
    ops += list(operators)
    ops.append({'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': fade_out})
    if fade_in > 0:
        ops.append({'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': fade_in})
    if taper:
        ops.append({'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': taper[0], 'm_flEndScale': taper[1]})
    ops.append(color_from_cp1())
    ops.append({'_class': 'C_OP_Decay'})
    data = {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': cap, 'm_flConstantLifespan': 1.0,
        'm_PreEmissionOperators': [{'_class': 'C_OP_SetSimulationRate', 'm_flSimulationScale': cp(2, 1)}],
        # CP2.x = density: 0 stops emission, live particles finish their lifetime.
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp(2, 0, rate)}],
        'm_Initializers': list(initializers),
        'm_Operators': ops,
        'm_Renderers': list(renderers),
    }
    if children:
        data['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/{name}.vpcf')} for name in children]
    return data


def drift(gravity=(0.0, 0.0, 0.0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement',
            'm_Gravity': {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': list(gravity)},
            'm_fDrag': lit(drag)}


def velocity(low, high):
    return {'_class': 'C_INIT_VelocityRandom',
            'm_LocalCoordinateSystemSpeedMin': {'m_vLiteralValue': list(low)},
            'm_LocalCoordinateSystemSpeedMax': {'m_vLiteralValue': list(high)}}


def name(style, child=None):
    return f'nade_trail_{style}{"_" + child if child else ""}_{VERSION}'


# (style, {system name: definition}); the first entry of each dict is the root effect.
STYLES = [
    # 0 glow ribbon: tapered neon ribbon with a hot core and a soft bloom halo.
    ('glow', {
        name('glow'): system(110, 768, [
            rope('materials/particle/beam_hotwhite.vtex', 1.0, 2.5, vworld=40),
            rope('materials/sprites/laserbeam.vtex', 2.2, 1.6, vworld=80),
            rope('materials/particle/beam_energy_01.vtex', 4.5, 1.2, vworld=120, bloom_only=True)],
            [at_cp0(), lifetime(), radius(2.0)], taper=(1.0, 0.1)),
    }),
    # 1 smoke trail: rising, widening smoke ribbon over a faint hot core.
    ('smoke', {
        name('smoke'): system(80, 640, [
            rope('materials/particle/beam_hotwhite.vtex', .45, 1.5, vworld=40),
            rope('materials/particle/beam_smoke_01.vtex', 3.0, 1.0, vworld=140, vscroll=-10,
                 blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', illum=0.0)],
            [at_cp0(), lifetime(), radius(2.0), velocity([-6, -6, 0], [6, 6, 10])],
            [drift((0.0, 0.0, 14.0), .08),
             {'_class': 'C_OP_OscillateVector', 'm_RateMin': [-5.0] * 3, 'm_RateMax': [5.0] * 3,
              'm_FrequencyMin': [.5] * 3, 'm_FrequencyMax': [1.3] * 3}],
            fade_out=.9, fade_in=.04, taper=(0.6, 3.2)),
    }),
    # 2 sparks: thin hot ribbon throwing short gravity sparks behind the grenade.
    ('sparks', {
        name('sparks'): system(100, 640, [
            rope('materials/particle/beam_hotwhite.vtex', .7, 2.5, vworld=40),
            rope('materials/particle/beam_energy_01.vtex', 2.4, 1.0, vworld=100, bloom_only=True)],
            [at_cp0(), lifetime(.6), radius(2.0)], children=[name('sparks', 'child')], taper=(1.0, 0.1)),
        name('sparks', 'child'): system(70, 192, [
            streaks('materials/particle/beam_hotwhite.vtex', .5, 3.0, 2.0, 18.0),
            sprites('materials/particle/particle_glow_05.vtex', 1.0, 2.0)],
            [at_cp0((40.0, 150.0)), fixed_lifetime(.25, .6), radius(1.2, 2.4)],
            [drift((0.0, 0.0, -420.0), .6)], fade_out=.6, taper=(1.0, 0.3)),
    }),
    # 3 comet: wide tapered tail, glowing head that rides on the grenade.
    ('comet', {
        name('comet'): system(110, 768, [
            rope('materials/particle/beam_hotwhite.vtex', 1.4, 2.0, vworld=40),
            rope('materials/particle/tile/tile_beam_hollow.vtex', 4.0, 1.3, vworld=160, vscroll=-120),
            rope('materials/particle/beam_energy_01.vtex', 6.5, 1.0, vworld=120, bloom_only=True)],
            [at_cp0(), lifetime(), radius(2.0)], children=[name('comet', 'head')], fade_out=.95, taper=(1.0, 0.0)),
        # Very short-lived sprites: always sit on CP0, vanish ~0.1 s after emission stops.
        name('comet', 'head'): system(90, 32, [
            sprites('materials/particle/particle_glow_05.vtex', 1.0, 3.0)],
            [at_cp0(), fixed_lifetime(.06, .09), radius(9.0, 11.0)], fade_out=.5, taper=None),
    }),
]


XRAY = '_xray'


def xray(systems):
    """Through-walls copy of a style: every renderer skips the depth test and every
    child reference points at the xray copy of that child. Name: <system>_xray."""
    out = {}
    for system_name, data in systems.items():
        data = copy.deepcopy(data)
        for renderer in data['m_Renderers']:
            renderer['m_bDisableZBuffering'] = True
        for child in data.get('m_Children', ()):
            ref = str(child['m_ChildRef'])
            child['m_ChildRef'] = R(ref.removesuffix('.vpcf') + XRAY + '.vpcf')
        out[system_name + XRAY] = data
    return out


def all_systems():
    """Every system to compile/embed: normal styles first, then their xray copies."""
    for _, systems in STYLES:
        yield from systems.items()
    for _, systems in STYLES:
        yield from xray(systems).items()


def main():
    out = ROOT / 'content/particles/embedded'
    out.mkdir(parents=True, exist_ok=True)
    count = 0
    if True:
        for system_name, data in all_systems():
            (out / f'{system_name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
            count += 1
    print('Generated', len(STYLES), 'grenade trail styles (+ xray copies),', count, 'systems:', ', '.join(s for s, _ in STYLES))


if __name__ == '__main__':
    main()
