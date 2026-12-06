"""Author the player trail particles (misc > movement > player trail > type particles).

A trail the local player drops on the ground, like the "PlayerTrails" server plugin
(!particle N): aura, confetti, glitter, embers, leaves, orbs, dust, stars, snow.
One effect at a time, created by features/movement/impl/player_particles.cpp.
Every style (and its child systems) shares the same control point contract:
  CP0 = local player feet, moved every frame. Particles are born right at CP0 and
        stay in WORLD space (no PositionLock): walking leaves them behind as a trail.
  CP1 = RGB tint 0..255 (styles with their own colors ignore it, see the tinted flag)
  CP2 = (density, simulation speed, 0). The C++ side scales density with the player
        speed (1 = 250 u/s) so the spacing along the trail stays even; standing still
        sends 0 and nothing is emitted. speed must be 1.
  CP3.x = trail fade time in seconds (lifetimes below are fractions of it)
  CP4 = (size multiplier, alpha 0..1, spread multiplier)
Every CP above MUST be set by the C++ side: an unset CP reads 0 (invisible).
Only stock pak01 textures are referenced, so nothing besides the vpcf is embedded.
The index order of STYLES is persisted in configs: append, never reorder.
"""
from pathlib import Path
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'nadefx'))
import kv3  # noqa: E402

HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource
VERSION = 'v2'  # v1 (aura em volta do corpo) ainda pode estar carregado no mapa: nome novo

ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
ALPHA = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
FLAT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}
NORMAL_ALIGNED = {'m_nOrientationType': 'PARTICLE_ORIENTATION_ALIGN_TO_PARTICLE_NORMAL'}
SEQ_FIXED = {'m_flAnimationRate': 0.0}
# Fade a particle out as it covers more of the screen (fraction of screen height):
# first person, puffs born next to the eye would otherwise wash the view out.
NEAR_FADE = {'m_flStartFadeSize': 0.12, 'm_flEndFadeSize': 0.22}

GLOW = 'materials/particle/particle_glow_05.vtex'
HOT = 'materials/particle/beam_hotwhite.vtex'
SQUARE = 'materials/particle/glow_square_01.vtex'
STAR = 'materials/particle/ui/xp_star.vtex'
LEAF = 'materials/particle/leaf/greenleaf.vtex'
LEAF_DEAD = 'materials/particle/leaf/leafdead.vtex'
SNOW = 'materials/particle/snow.vtex'


# ------------------------------------------------------------------ inputs
def lit(v):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(v)}


def rand(lo, hi):
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(lo), 'm_flRandomMax': float(hi)}


def cp(point, component, factor=None):
    value = {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': point, 'm_nVectorComponent': component}
    if factor is not None:
        value.update({'m_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(factor)})
    return value


def vec(v):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(c) for c in v]}


# ------------------------------------------------------------------ initializers
def init_float(field, value, method=None):
    d = {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field, 'm_InputValue': value}
    if method:
        d['m_nSetMethod'] = method
    return d


def life(lo, hi):
    """Lifetime (field 1) as a fraction of the CP3.x trail fade time (seconds)."""
    return [init_float(1, rand(lo, hi)), init_float(1, cp(3, 0), 'PARTICLE_SET_SCALE_INITIAL_VALUE')]


def around(rmin, rmax, z0, z1):
    """Spawn in a horizontal disc at the feet (radius scaled by CP4.z spread), z0..z1 above the ground."""
    return [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
             'm_fRadiusMin': cp(4, 2, rmin), 'm_fRadiusMax': cp(4, 2, rmax), 'm_vecDistanceBias': [1.0, 1.0, 0.0]},
            {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [0.0, 0.0, float(z0)], 'm_OffsetMax': [0.0, 0.0, float(z1)]}]


def velocity(low, high):
    return {'_class': 'C_INIT_VelocityRandom',
            'm_LocalCoordinateSystemSpeedMin': vec(low), 'm_LocalCoordinateSystemSpeedMax': vec(high)}


def radius(lo, hi):
    return init_float(3, rand(lo, hi))


def alpha(lo, hi):
    return init_float(7, rand(lo, hi))


def roll(spin=None):
    out = [init_float(4, rand(0, 360))]
    if spin:
        out.append(init_float(5, rand(-spin, spin)))
    return out


RANDOM_NORMAL = {'_class': 'C_INIT_InitVec', 'm_nOutputField': 21, 'm_bNormalizedOutput': True,
                 'm_InputValue': {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [-1.0, -1.0, -1.0],
                                  'm_vRandomMax': [1.0, 1.0, 1.0]}}


def random_color(low, high):
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(low), 'm_ColorMax': list(high)}


# ------------------------------------------------------------------ operators
def move(gravity=0.0, drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec([0, 0, gravity]), 'm_fDrag': lit(drag)}


def fades(fade_in, fade_out):
    ops = []
    if fade_in:
        ops.append({'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': float(fade_in)})
    if fade_out:
        ops.append({'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': float(fade_out)})
    return ops


def taper(start, end):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': float(start), 'm_flEndScale': float(end)}


def twinkle(lo=4.0, hi=11.0, rate=9.0):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -rate, 'm_RateMax': rate,
            'm_FrequencyMin': lo, 'm_FrequencyMax': hi}


def wobble(rate=6.0, low=.4, high=1.2):
    return {'_class': 'C_OP_OscillateVector', 'm_RateMin': [-rate, -rate, -rate * .5], 'm_RateMax': [rate, rate, rate * .5],
            'm_FrequencyMin': [low] * 3, 'm_FrequencyMax': [high] * 3}


def tumble(lo, hi):
    """Spin the particle normal around a random axis: 3D flutter for normal-aligned sprites."""
    return {'_class': 'C_OP_RotateVector', 'm_nFieldOutput': 21, 'm_vecRotAxisMin': [-1.0, -1.0, -1.0],
            'm_vecRotAxisMax': [1.0, 1.0, 1.0], 'm_flRotRateMin': float(lo), 'm_flRotRateMax': float(hi)}


SPIN = {'_class': 'C_OP_SpinUpdate'}
DECAY = {'_class': 'C_OP_Decay'}
# Field 6 = color: CP1 0..255 -> 0..1 every frame.
TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': 6,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}


# ------------------------------------------------------------------ renderers
def sprites(texture, size=1.0, overbright=1.0, blend=ADD, opacity=1.0, **extra):
    """Self-illuminated sprites. CP4.x scales the radius, CP4.y the alpha."""
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': cp(4, 0, size), 'm_flAlphaScale': cp(4, 1, opacity), **NEAR_FADE}
    r.update(extra)
    return r


def streaks(texture, size, overbright, min_length=2.0, max_length=14.0):
    return {'_class': 'C_OP_RenderTrails',
            'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
            'm_nOutputBlendMode': ADD,
            'm_flMinLength': min_length, 'm_flMaxLength': max_length,
            'm_flSelfIllumAmount': lit(1.0), 'm_flOverbrightFactor': lit(overbright),
            'm_flRadiusScale': cp(4, 0, size), 'm_flAlphaScale': cp(4, 1), **NEAR_FADE}


def system(rate, cap, initializers, operators, renderers, tinted=True, children=()):
    ops = list(operators)
    if tinted:
        ops.append(TINT)
    ops.append(DECAY)
    data = {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': cap,
        'm_BoundingBoxMin': [-160.0, -160.0, -16.0], 'm_BoundingBoxMax': [160.0, 160.0, 160.0],
        'm_PreEmissionOperators': [{'_class': 'C_OP_SetSimulationRate', 'm_flSimulationScale': cp(2, 1)}],
        # CP2.x = density: 0 stops emission, live particles finish their lifetime.
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp(2, 0, rate)}],
        'm_Initializers': list(initializers),
        'm_Operators': ops,
        'm_Renderers': list(renderers),
    }
    if children:
        data['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/{child}.vpcf')} for child in children]
    return data


def name(style, child=None):
    return f'player_fx_{style}{"_" + child if child else ""}_{VERSION}'


# (style, tinted by CP1, {system name: definition}); the first entry of each dict is the root effect.
# Rates are particles/s at 250 u/s and density 1. Caps cover 1.6x speed for a 6 s fade time.
STYLES = [
    # 0 aura: soft glow puffs left on the ground, rising a little, with sparks climbing out.
    ('aura', True, {
        name('aura'): system(45, 900, [
            *around(0, 6, 2, 10), velocity([-2, -2, 3], [2, 2, 10]), *life(.7, 1.0), radius(5, 8), alpha(.35, .55)],
            [move(0, .05), *fades(.1, .5), taper(1.0, .45)],
            [sprites(GLOW, 1.0, 1.6)], children=[name('aura', 'spark')]),
        name('aura', 'spark'): system(30, 600, [
            *around(0, 8, 0, 12), velocity([-3, -3, 10], [3, 3, 30]), *life(.4, .8), radius(.8, 1.5)],
            [move(0, .04), *fades(.08, .4), twinkle()],
            [sprites(GLOW, 1.0, 3.0)]),
    }),
    # 1 confetti: neon squares popping out of the footsteps, flipping as they settle (own colors).
    ('confetti', False, {
        name('confetti'): system(30, 600, [
            *around(0, 6, 2, 8), velocity([-16, -16, 18], [16, 16, 46]), *life(.7, 1.0), radius(1.2, 1.8),
            *roll(), RANDOM_NORMAL, random_color([255, 40, 90], [80, 70, 255])],
            [move(-24, .07), tumble(220, 620), *fades(.05, .35)],
            [sprites(SQUARE, 1.0, 1.7, **NORMAL_ALIGNED)], tinted=False),
    }),
    # 2 glitter: tiny square sparkles twinkling along the path with a faint halo.
    ('glitter', True, {
        name('glitter'): system(60, 1200, [
            *around(0, 8, 1, 12), velocity([-3, -3, -1], [3, 3, 4]), *life(.5, 1.0), radius(.5, 1.1), *roll()],
            [move(0, .05), *fades(.08, .35), twinkle(5, 13, 11)],
            [sprites(SQUARE, .7, 2.6), sprites(GLOW, 1.8, 1.0, opacity=.35)]),
    }),
    # 3 embers: hot sparks kicked up from the footsteps, wobbling up, short streaks with a glow.
    ('embers', True, {
        name('embers'): system(40, 800, [
            *around(0, 5, 0, 4), velocity([-8, -8, 20], [8, 8, 55]), *life(.5, 1.0), radius(.9, 1.7)],
            [move(10, .04), wobble(12, .8, 2.0), *fades(.05, .4), taper(1.0, .2)],
            [streaks(HOT, .5, 3.0, 2.0, 10.0), sprites(GLOW, 1.8, 1.2, opacity=.5)]),
    }),
    # 4 leaves: leaves lying flat on the ground along the path (and a few dead ones; own colors).
    ('leaves', False, {
        name('leaves'): system(14, 300, [
            *around(0, 10, 1.5, 3), velocity([-10, -10, 0], [10, 10, 0]), *life(.8, 1.0), radius(2.4, 3.4), *roll()],
            [move(0, .12), *fades(.1, .35)],
            [sprites(LEAF, 1.0, 1.0, ALPHA, **FLAT, **SEQ_FIXED)], tinted=False,
            children=[name('leaves', 'dead')]),
        name('leaves', 'dead'): system(6, 160, [
            *around(0, 10, 1.5, 3), velocity([-10, -10, 0], [10, 10, 0]), *life(.8, 1.0), radius(2.2, 3.0), *roll()],
            [move(0, .12), *fades(.1, .35)],
            [sprites(LEAF_DEAD, 1.0, 1.0, ALPHA, **FLAT, **SEQ_FIXED)], tinted=False),
    }),
    # 5 orbs: soft bubbles of light left behind, floating up slowly, each with a hot core.
    ('orbs', True, {
        name('orbs'): system(16, 360, [
            *around(0, 6, 4, 14), velocity([-3, -3, 4], [3, 3, 14]), *life(.7, 1.0), radius(3.0, 5.0), alpha(.45, .7)],
            [move(0, .04), wobble(5, .3, .8), *fades(.2, .5)],
            [sprites(GLOW, 1.0, 1.4), sprites(GLOW, .35, 3.0)]),
    }),
    # 6 dust: little motes of light hovering low over the path.
    ('dust', True, {
        name('dust'): system(50, 1000, [
            *around(0, 10, 0, 10), velocity([-2, -2, 0], [2, 2, 4]), *life(.6, 1.0), radius(.35, .8), alpha(.4, .8)],
            [move(0, .05), wobble(3, .3, .9), twinkle(2, 6, 5), *fades(.2, .45)],
            [sprites(GLOW, 1.0, 2.0)]),
    }),
    # 7 stars: spinning stars popping out of the footsteps.
    ('stars', True, {
        name('stars'): system(18, 400, [
            *around(0, 6, 2, 10), velocity([-3, -3, 6], [3, 3, 20]), *life(.7, 1.0), radius(2.0, 3.0), *roll(2.5)],
            [move(0, .04), SPIN, *fades(.1, .4), taper(1.0, .4)],
            [sprites(STAR, 1.0, 2.0)]),
    }),
    # 8 snow: flakes kicked up from the footsteps, swaying back down.
    ('snow', True, {
        name('snow'): system(45, 900, [
            *around(0, 10, 0, 10), velocity([-6, -6, 6], [6, 6, 18]), *life(.7, 1.0), radius(.8, 1.5)],
            [move(-12, .05), wobble(6, .4, 1.0), *fades(.15, .4)],
            [sprites(SNOW, 1.0, 1.4)]),
    }),
]


def all_systems():
    for _, _, systems in STYLES:
        yield from systems.items()


def main():
    out = ROOT / 'content/particles/embedded'
    out.mkdir(parents=True, exist_ok=True)
    count = 0
    for system_name, data in all_systems():
        (out / f'{system_name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
        count += 1
    print('Generated', len(STYLES), 'player trail particle styles,', count, 'systems:', ', '.join(s for s, _, _ in STYLES))


if __name__ == '__main__':
    main()
