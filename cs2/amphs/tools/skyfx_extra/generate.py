"""Author the "extra" sky objects layers: nebula, comet, planets, constellations,
satellites (+ airplane), distant storm, sun (+ textures).

Own pipeline (addon amphs_skyfx_extra, header resources/particles/skyfx_extra.hpp),
separate from tools/worldfx, tools/skyfx_cosmic and tools/skyfx_light.

Outputs (under content/):
  particles/embedded/sky_nebula_v1.vpcf            object - gas (add) + dust lanes (alpha), 2 cross-fading variants
  particles/embedded/sky_nebula_stars_v1.vpcf      child  - stars embedded in the nebula
  particles/embedded/sky_comet_v1.vpcf             object - head / coma
  particles/embedded/sky_comet_tail_v1.vpcf        child  - dust + ion tail, 2 cross-fading variants (shimmer)
  particles/embedded/sky_planets_v1.vpcf           object - 3 small planets in a loose line (one system)
  particles/embedded/sky_constellations_v1.vpcf    dome   - figure lines (trails between baked endpoints)
  particles/embedded/sky_constellations_stars_v1.vpcf child - the figures' stars
  particles/embedded/sky_satellites_v1.vpcf        dome   - satellites crossing on baked tangent tracks
  particles/embedded/sky_satellites_plane_v1.vpcf  child  - occasional airplane with nav/strobe lights
  particles/embedded/sky_storm_v1.vpcf             object - far cumulonimbus silhouette + in-cloud flashes
  particles/embedded/sky_sun_v1.vpcf               object - disc + halo
  particles/embedded/sky_sun_rays_v1.vpcf          child  - corona rays, 2 cross-fading variants
  materials/particles/amphs_skyfx_extra/*.{png,vtex,mks}

Control point contract (runtime: features/world/impl/sky_objects.cpp):
  CP0 = position. Dome layers: eye + (0,0,height); particles are position-locked to it.
        Object layers: eye + dir(azimuth, elevation) * distance.
  CP1 = RGB 0..255, multiplies the baked colours (white = designed look).
  CP2 = x density 0..2, y simulation speed multiplier.
  CP3 = x dome radius / object distance (world units; runtime: ~85% of the far plane).
        Every position and size scales with it, so the angular look is the same.
  CP4 = x size scale, y alpha 0..1.

Static-sky rules (user feedback + sky_objects_types.hpp): particles ON CP0 are re-pinned
to CP0 every step (PIN), fixed offsets are rewritten as CP0 + offset * CP3 every step
(pin_offset), only scattered/moving particles use PositionLock (start/end 100/101 =
never releases). Fixed things never move; satellites/planes ride a baked straight track
that stays between 0.92R and 1.1R from CP0 (never near the eye, never past the far
plane margin the runtime leaves). Animation is limited to slow alpha cross-fades, tiny
roll oscillations (no accumulating spin except the sun rays) and short storm flashes.

PLANETS_AZIMUTH must match the "planets" row of features/world/sky_objects_types.hpp:
the line the planets sit on is baked tangent to that direction.

Draw order: renderers of ONE system draw in list order. Anything alpha blended that must
sit under/over something else lives in the same system (nebula dust over the gas, the
storm flashes over the cloud: one system, two renderers, sheet sequences pick which
particle each renderer actually draws - the other sequences are empty 4x4 frames).

All renderers: depth tested, fog disabled, infinite bounds, huge draw distance.
"""
from pathlib import Path
import math
import numpy as np
from PIL import Image
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEX_DIR = 'materials/particles/amphs_skyfx_extra'
EMB = 'particles/embedded'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
REF = 6000.0  # sizes are authored for CP3.x == REF and scale linearly with CP3.x

PLANETS_AZIMUTH = 290.0   # degrees, == descriptor azimuth of the "planets" row

# particle attribute indices
XYZ, LIFE, PREV_XYZ, RADIUS, ROLL, ROLL_SPEED, COLOR, ALPHA = 0, 1, 2, 3, 4, 5, 6, 7
SEQUENCE, TRAIL_LENGTH, SEED_VEC, SCRATCH_VEC = 9, 10, 15, 17

SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CURRENT = 'PARTICLE_SET_SCALE_CURRENT_VALUE'
ADD_INITIAL = 'PARTICLE_SET_ADD_TO_INITIAL_VALUE'
ADD_CURRENT = 'PARTICLE_SET_ADD_TO_CURRENT_VALUE'
NUMBER = 'PF_TYPE_PARTICLE_NUMBER'


# ---------------------------------------------------------------- inputs
def f_lit(v):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(v)}


def f_rand(a, b):
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(a), 'm_flRandomMax': float(b)}


def f_cp(cp, comp, mult=1.0):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp, 'm_nVectorComponent': comp,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}


def f_remap(kind, in0, in1, out0, out1, **extra):
    d = {'m_nType': kind, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(in0), 'm_flInput1': float(in1),
         'm_flOutput0': float(out0), 'm_flOutput1': float(out1), 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}
    d.update(extra)
    return d


def f_number(mult):
    return {'m_nType': NUMBER, 'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}


def f_noise(lo, hi, rate, offset=0.0, attr=SEED_VEC):
    """Coherent noise of a per-particle seed vector (not of the position, which rides CP0)."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': 1.0,
            'm_vecNoiseOffsetRate': [float(x) for x in rate], 'm_flNoiseOffset': float(offset),
            'm_nNoiseInputVectorAttribute': attr}


def f_curve(source, xs, ys, slopes, looped=False):
    """Hermite curve with explicit slopes (FREE tangents: the slopes are exactly ours)."""
    x0, x1 = float(xs[0]), float(xs[-1])
    lo, hi = float(min(ys)), float(max(ys))
    if hi - lo < 1e-6:
        hi = lo + 1e-3
    return {'m_nType': source, 'm_nMapType': 'PF_MAP_TYPE_CURVE',
            'm_nInputMode': 'PF_INPUT_MODE_LOOPED' if looped else 'PF_INPUT_MODE_CLAMPED',
            'm_flInput0': x0, 'm_flInput1': x1, 'm_flOutput0': x0, 'm_flOutput1': x1,
            'm_Curve': {
                'm_spline': [{'x': float(x), 'y': float(y), 'm_flSlopeIncoming': float(s), 'm_flSlopeOutgoing': float(s)}
                             for x, y, s in zip(xs, ys, slopes)],
                'm_tangents': [{'m_nIncomingTangent': 'CURVE_TANGENT_FREE', 'm_nOutgoingTangent': 'CURVE_TANGENT_FREE'}
                               for _ in xs],
                'm_vDomainMins': [x0, lo], 'm_vDomainMaxs': [x1, hi]}}


def f_table(values, looped=False, source=NUMBER):
    """Per-index lookup: value k at input k (flat Hermite knots -> exact at integers).
    Looped tables repeat every len(values) particles."""
    values = [float(v) for v in values]
    if looped:
        values = values + [values[0]]
    if len(values) == 1:
        values = values * 2
    xs = list(range(len(values)))
    return f_curve(source, xs, values, [0.0] * len(xs), looped=looped)


def v_lit(x, y, z):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(x), float(y), float(z)]}


def v_rand(lo, hi):
    return {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [float(x) for x in lo],
            'm_vRandomMax': [float(x) for x in hi]}


def v_components(x, y, z):
    return {'m_nType': 'PVEC_TYPE_FLOAT_COMPONENTS', 'm_FloatComponentX': x, 'm_FloatComponentY': y,
            'm_FloatComponentZ': z}


def v_cp_value(cp):
    return {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': cp}


def v_cp3(kx, ky, kz):
    """(CP3.x * kx, CP3.x * ky, CP3.x * kz) - a vector proportional to the dome radius."""
    return v_components(f_cp(3, 0, kx), f_cp(3, 0, ky), f_cp(3, 0, kz))


def v_table(vectors, looped=False):
    """Per-index vector lookup (see f_table)."""
    return v_components(*(f_table([v[i] for v in vectors], looped) for i in range(3)))


# ---------------------------------------------------------------- functions
def init_float(field, value, method=None):
    d = {'_class': 'C_INIT_InitFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def init_vec(field, value, method=None):
    d = {'_class': 'C_INIT_InitVec', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def set_vec(field, value, method=None):
    d = {'_class': 'C_OP_SetVec', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def init_color(lo, hi=None):
    hi = hi or lo
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(lo) + [255], 'm_ColorMax': list(hi) + [255]}


def place(unit_offset, radius_scale=1.0):
    """XYZ and PREV_XYZ = CP0 + unit_offset * CP3.x * radius_scale (no implicit velocity)."""
    ops = []
    for field in (XYZ, PREV_XYZ):
        ops += [init_vec(field, unit_offset),
                init_vec(field, v_cp3(radius_scale, radius_scale, radius_scale), SCALE_INITIAL),
                init_vec(field, v_cp_value(0), ADD_INITIAL)]
    return ops


def scale_radius():
    return init_float(RADIUS, f_cp(3, 0, 1.0 / REF), SCALE_INITIAL)


AT_CP0 = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_lit(0)}
SEED = init_vec(SEED_VEC, v_rand([0, 0, 0], [997, 997, 997]))
SIM_RATE = {'_class': 'C_OP_SetSimulationRate',
            'm_flSimulationScale': {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': 2,
                                    'm_nVectorComponent': 1}}
# PositionLock fades the lock out between m_flStartTime and m_flEndTime of the NORMALIZED
# particle age; the defaults (1/1) unlock particles without a lifetime after 1 s (the
# 10-06 "swimming" bug). 100/101 = locked for the whole life. Only used for particles
# scattered around CP0 (nebula stars, moving satellites/planes).
LOCK = {'_class': 'C_OP_PositionLock', 'm_TransformInput': {'m_nControlPoint': 0}, 'm_flJumpThreshold': 1.0e9,
        'm_flStartTime_min': 100.0, 'm_flStartTime_max': 100.0,
        'm_flEndTime_min': 101.0, 'm_flEndTime_max': 101.0}
# Particles ON CP0 (object layers): position rewritten from CP0 every step (XYZ + PREV_XYZ),
# rigid, independent of the lock, CP history and the CP2.y simulation rate.
PIN = [{'_class': 'C_OP_SetVec', 'm_nOutputField': field,
        'm_InputValue': {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': 0, 'm_vCPValueScale': [1.0, 1.0, 1.0]}}
       for field in (XYZ, PREV_XYZ)]


def pin_offset(unit_offset):
    """Fixed offsets from CP0: XYZ = PREV_XYZ = CP0 + unit_offset * CP3.x, rewritten every step."""
    ops = []
    for field in (XYZ, PREV_XYZ):
        ops += [set_vec(field, unit_offset),
                set_vec(field, v_cp3(1, 1, 1), SCALE_CURRENT),
                set_vec(field, v_cp_value(0), ADD_CURRENT)]
    return ops
TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': COLOR,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0], 'm_nSetMethod': SCALE_INITIAL}
SPIN = {'_class': 'C_OP_SpinUpdate'}
MOVE = {'_class': 'C_OP_BasicMovement'}
DECAY = {'_class': 'C_OP_Decay'}
DENSITY_BRIGHTNESS = set_float(ALPHA, f_cp(2, 0, 1.0), SCALE_CURRENT)


def fade_in(seconds):
    # First alpha op of the frame: rewrites from the initial value (never compounds).
    return set_float(ALPHA, f_remap('PF_TYPE_PARTICLE_AGE', 0, seconds, 0, 1), SCALE_INITIAL)


def fade_in_out(seconds_in, fraction_out):
    return [fade_in(seconds_in),
            set_float(ALPHA, f_remap('PF_TYPE_PARTICLE_AGE_NORMALIZED', 1 - fraction_out, 1, 1, 0), SCALE_CURRENT)]


def roll_wobble(amplitude, rate, offset):
    """Roll = initial roll + slow bounded noise: drift that never accumulates."""
    return set_float(ROLL, f_noise(-amplitude, amplitude, (rate, rate * 0.7, 0.0), offset), ADD_INITIAL)


def emit_fixed(count):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_lit(count), 'm_flStartTime': f_lit(0.05)}


def emit_burst(count_at_1x):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_cp(2, 0, count_at_1x),
            'm_flStartTime': f_lit(0.05)}


def emit_rate(rate_at_1x, start=0.05):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': f_cp(2, 0, rate_at_1x), 'm_flStartTime': f_lit(start)}


ALPHA_BLEND = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
ADD_BLEND = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'


def renderer(texture, blend=ADD_BLEND, radius=1.0, alpha=1.0, overbright=1.0, cls='C_OP_RenderSprites', **extra):
    d = {'_class': cls,
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(tex(texture))}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': f_lit(1.0),
         'm_flDiffuseAmount': f_lit(0.0),
         'm_flOverbrightFactor': f_lit(overbright),
         'm_flRadiusScale': f_cp(4, 0, radius),
         'm_flAlphaScale': f_cp(4, 1, alpha),
         'm_nFogType': 'PARTICLE_FOG_DISABLED',
         'm_flMaxSize': 1.0e4, 'm_flStartFadeSize': 1.0e4, 'm_flEndFadeSize': 1.0e4,
         'm_bDisableZBuffering': False}
    if cls == 'C_OP_RenderSprites':
        d['m_flAnimationRate'] = 0.0
    d.update(extra)
    return d


def system(max_particles, emitters, initializers, operators, renderers, children=None):
    d = {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
         'm_nMaxParticles': max_particles,
         'm_BoundingBoxMin': [-16384.0, -16384.0, -16384.0],
         'm_BoundingBoxMax': [16384.0, 16384.0, 16384.0],
         'm_bInfiniteBounds': True,
         'm_flMaxDrawDistance': 200000.0,
         'm_flNoDrawTimeToGoToSleep': 1.0e6,
         'm_bShouldSort': False,
         'm_PreEmissionOperators': [SIM_RATE],
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    if children:
        d['m_Children'] = [{'m_ChildRef': kv3.Resource(f'{EMB}/{c}.vpcf')} for c in children]
    return d


def tex(name):
    return f'{TEX_DIR}/{name}.vtex'


# ---------------------------------------------------------------- sky geometry helpers
def sky_dir(az_deg, el_deg):
    az, el = math.radians(az_deg), math.radians(el_deg)
    return np.array([math.cos(el) * math.cos(az), math.cos(el) * math.sin(az), math.sin(el)])


def tangent_basis(c):
    """Viewer-right and viewer-up at sky direction c (Z up; right = c x Z)."""
    right = np.cross(c, [0.0, 0.0, 1.0])
    right /= np.linalg.norm(right)
    up = np.cross(right, c)
    return right, up


# ---------------------------------------------------------------- nebula (object)
NEB_QUAD = 0.26 * REF


def sky_nebula():
    # Two particles = two gas variants (sheet sequences 0/1) cross-fading slowly; the same
    # particles draw the dust lanes (second renderer, alpha blended) ON TOP of all the gas.
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(NEB_QUAD)), scale_radius(),
         init_float(ROLL, f_table([0.0, 0.12])),
         init_float(SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(4.0),
         set_float(ALPHA, f_noise(0.62, 1.0, (0.035, 0.025, 0.0)), SCALE_CURRENT),   # slow glow pulse
         roll_wobble(0.035, 0.01, 11.0),                                            # +-2 deg drift, bounded
         TINT],
        [renderer('nebula_gas', overbright=1.25),
         renderer('nebula_dust', blend=ALPHA_BLEND, alpha=0.7)],
        children=['sky_nebula_stars_v1'])


def sky_nebula_stars():
    count = 26
    return system(64,
        [emit_burst(count)],
        [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0.0), 'm_fRadiusMax': f_cp(3, 0, 0.12)},
         SEED,
         init_float(RADIUS, f_rand(8, 22)), scale_radius(),
         init_float(ALPHA, f_rand(0.4, 1.0)),
         init_color((200, 212, 255), (255, 236, 220))],
        [LOCK, fade_in(5.0),
         set_float(ALPHA, f_noise(0.5, 1.0, (0.3, 0.22, 0.27)), SCALE_CURRENT),
         TINT],
        [renderer('extra_dot', overbright=1.6)])


# ---------------------------------------------------------------- comet (object)
COMET_QUAD = 0.21 * REF
COMET_HEAD = (-0.55, 0.5)                                   # texture coords, x right, y DOWN
COMET_AXIS = np.array([1.0, -1.05]) / np.linalg.norm([1.0, -1.05])   # anti-sun: towards upper right


def sky_comet():
    return system(1,
        [emit_fixed(1)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(COMET_QUAD)), scale_radius(),
         init_float(ROLL, f_lit(0.0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(3.0),
         set_float(ALPHA, f_noise(0.85, 1.0, (0.12, 0.09, 0.0)), SCALE_CURRENT),
         TINT],
        [renderer('comet_head', overbright=1.8)],
        children=['sky_comet_tail_v1'])


def sky_comet_tail():
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(COMET_QUAD)), scale_radius(),
         init_float(ROLL, f_lit(0.0)),
         init_float(SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(4.0),
         set_float(ALPHA, f_noise(0.5, 1.0, (0.08, 0.055, 0.0)), SCALE_CURRENT),    # tail shimmer (cross-fade)
         DENSITY_BRIGHTNESS,
         TINT],
        [renderer('comet_tail', overbright=1.4)])


# ---------------------------------------------------------------- planets (object)
PLANET_QUADS = [0.020, 0.026, 0.017]           # frame quad radius / R per planet (disc = 0.42 of it)


def planet_offsets():
    right, _ = tangent_basis(sky_dir(PLANETS_AZIMUTH, 0.0))
    z = np.array([0.0, 0.0, 1.0])
    return [-0.105 * right + 0.024 * z, np.zeros(3), 0.088 * right - 0.017 * z]


def sky_planets():
    return system(3,
        [emit_fixed(3)],
        [AT_CP0, SEED,
         *place(v_table(planet_offsets()), 1.0),
         init_float(ROLL, f_lit(0.0)),
         init_float(RADIUS, f_table([q * REF for q in PLANET_QUADS])), scale_radius(),
         init_float(SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*pin_offset(v_table(planet_offsets())), fade_in(3.0),
         set_float(ALPHA, f_noise(0.86, 1.0, (0.22, 0.17, 0.0)), SCALE_CURRENT),     # slight twinkle
         TINT],
        [renderer('planets', blend=ALPHA_BLEND)])


# ---------------------------------------------------------------- constellations (dome)
# Stick figures, local degrees (x right, y up, as seen looking at the figure).
# stars: (x, y, size class 1..3, colour) ; lines: index pairs.
W = (228, 234, 255)
FIGURES = [
    # name, azimuth, elevation, scale, rotation (deg), stars, lines
    ('big dipper', 20, 50, 1.0, -15,
     [(0, 0, 2, W), (5.5, 2.0, 2, W), (10, 3.0, 2, W), (14, 3.2, 3, W), (15, -1.5, 2, W), (22, -1.0, 2, W),
      (21.5, 4.5, 1, (255, 236, 205))],
     [(0, 1), (1, 2), (2, 3), (3, 4), (4, 5), (5, 6), (6, 3)]),
    ('cassiopeia', 100, 42, 1.1, 10,
     [(0, 0, 2, W), (4, -3.5, 1, (255, 225, 195)), (8, -1.2, 2, W), (11.5, -4.5, 2, W), (15.5, -1.0, 3, W)],
     [(0, 1), (1, 2), (2, 3), (3, 4)]),
    ('orion', 165, 34, 1.0, 0,
     [(-5, 8, 1, (255, 185, 135)), (4, 7, 2, (205, 220, 255)), (-1.6, 0, 2, W), (0, 0.5, 2, W), (1.6, 1.1, 2, W),
      (-3.8, -8.5, 2, (210, 222, 255)), (5, -8, 1, (185, 205, 255)), (-0.3, 11.5, 3, W)],
     [(0, 7), (7, 1), (0, 2), (1, 4), (2, 3), (3, 4), (2, 5), (4, 6)]),
    ('cygnus', 215, 60, 1.0, 20,
     [(0, 11, 1, W), (0, 3.5, 2, (255, 240, 220)), (0, -3.5, 3, W), (0, -11, 2, (255, 215, 160)),
      (-7, 1.5, 2, W), (-11, -1.5, 3, W), (6.5, 5.5, 3, W), (10, 8.5, 3, W)],
     [(0, 1), (1, 2), (2, 3), (1, 4), (4, 5), (1, 6), (6, 7)]),
    ('lyra', 258, 40, 1.35, -10,
     [(0, 4, 1, (215, 228, 255)), (2.2, 5.6, 3, W), (1.6, 2.4, 3, W), (2.8, -1.8, 3, W), (0.2, -3.2, 2, W),
      (-1.0, 0.8, 3, W)],
     [(0, 1), (0, 2), (2, 3), (3, 4), (4, 5), (5, 2)]),
    ('leo', 300, 32, 1.0, 5,
     [(8, 0, 1, (215, 228, 255)), (7.5, 4, 3, W), (9, 7.5, 2, (255, 228, 190)), (8.5, 10.5, 3, W), (11, 12, 3, W),
      (13, 10, 3, W), (-1, 3, 3, W), (-1.5, 6.5, 2, W), (-9, 4.5, 2, W)],
     [(0, 1), (1, 2), (2, 3), (3, 4), (4, 5), (2, 7), (7, 8), (8, 6), (6, 0)]),
    ('scorpius', 345, 27, 1.0, 15,
     [(0, 0, 1, (255, 150, 110)), (2, 1.8, 3, W), (4.5, 4, 2, W), (5, 6.8, 2, W), (5.5, 2, 3, W), (-1, -2.5, 3, W),
      (-2.5, -5.5, 2, (255, 225, 190)), (-3, -9, 3, W), (-2.5, -12, 3, W), (-0.5, -14.5, 3, W), (2.5, -15.5, 2, W),
      (5, -14.5, 3, W), (6.5, -12.5, 2, W), (7.5, -10.5, 2, (215, 228, 255))],
     [(0, 1), (1, 2), (2, 3), (2, 4), (0, 5), (5, 6), (6, 7), (7, 8), (8, 9), (9, 10), (10, 11), (11, 12), (12, 13)]),
]
CONST_RADIUS = 0.94                 # fraction of CP3
STAR_SIZES = {1: 24.0, 2: 16.0, 3: 11.0}   # radius at REF
LINE_GAP_DEG = 0.75


def constellation_tables():
    stars, segments = [], []         # stars: (unit pos, size, colour); segments: (start, end, figure)
    for fig_index, (_, az, el, scale, rot, fstars, lines) in enumerate(FIGURES):
        c = sky_dir(az, el)
        right, up = tangent_basis(c)
        cr, sr = math.cos(math.radians(rot)), math.sin(math.radians(rot))
        cx = sum(s[0] for s in fstars) / len(fstars)
        cy = sum(s[1] for s in fstars) / len(fstars)
        pts = []
        for x, y, cls, col in fstars:
            x, y = (x - cx) * scale, (y - cy) * scale
            x, y = x * cr - y * sr, x * sr + y * cr
            p = c + math.tan(math.radians(x)) * right + math.tan(math.radians(y)) * up
            p /= np.linalg.norm(p)
            pts.append(p)
            stars.append((p * CONST_RADIUS, STAR_SIZES[cls], col))
        for i, j in lines:
            a, b = pts[i], pts[j]
            ang = math.degrees(math.acos(float(np.clip(a @ b, -1, 1))))
            g = min(LINE_GAP_DEG, 0.28 * ang) / ang
            segments.append(((a + (b - a) * g) * CONST_RADIUS, (b - (b - a) * g) * CONST_RADIUS, fig_index))
    return stars, segments


def sky_constellations():
    _, segments = constellation_tables()
    n = len(segments)
    starts = [s[0] for s in segments]
    ends = [s[1] for s in segments]
    figure_seed = [s[2] * 13.7 + 3.1 for s in segments]   # same seed per figure -> the figure fades as a whole
    return system(n,
        [emit_fixed(n)],
        [AT_CP0,
         *place(v_table(starts), 1.0),
         init_vec(SEED_VEC, v_components(f_table(figure_seed), f_lit(5.0), f_lit(0.0))),
         init_float(RADIUS, f_lit(5.5)), scale_radius(),
         init_float(ALPHA, f_lit(0.5)),
         init_float(TRAIL_LENGTH, f_lit(1.0)),            # trail spans 100% of pos -> attribute 17
         init_color((176, 200, 255))],
        [*pin_offset(v_table(starts)),
         fade_in(5.0),
         set_float(ALPHA, f_noise(0.12, 1.0, (0.022, 0.0, 0.0)), SCALE_CURRENT),    # figures fade in/out gently
         DENSITY_BRIGHTNESS,
         # the other end lives in attribute 17 (renderer m_nPrevPntSource): CP0 + end * R,
         # rebuilt every frame so it rides CP0 exactly like the locked start.
         set_vec(SCRATCH_VEC, v_table(ends)),
         set_vec(SCRATCH_VEC, v_cp3(1, 1, 1), SCALE_CURRENT),
         set_vec(SCRATCH_VEC, v_cp_value(0), ADD_CURRENT),
         TINT],
        [renderer('extra_line', cls='C_OP_RenderTrails', overbright=1.0,
                  m_nPrevPntSource=SCRATCH_VEC,
                  m_flMinLength=0.0, m_flMaxLength=1.0e5, m_flLengthFadeInTime=0.0,
                  m_flRadiusTaper=f_lit(1.0))],
        children=['sky_constellations_stars_v1'])


def sky_constellations_stars():
    stars, _ = constellation_tables()
    n = len(stars)
    return system(n,
        [emit_fixed(n)],
        [AT_CP0, SEED,
         *place(v_table([s[0] for s in stars]), 1.0),
         init_float(RADIUS, f_table([s[1] for s in stars])), scale_radius(),
         init_float(ALPHA, f_lit(1.0)),
         init_vec(COLOR, v_table([[c / 255.0 for c in s[2]] for s in stars]))],
        [*pin_offset(v_table([s[0] for s in stars])), fade_in(4.0),
         set_float(ALPHA, f_noise(0.7, 1.0, (0.3, 0.24, 0.2)), SCALE_CURRENT),      # subtle twinkle
         TINT],
        [renderer('extra_dot', overbright=1.7)])


# ---------------------------------------------------------------- satellites (dome)
def tracks(count, seed, el_range, tilt_deg, half_len, life, radius, horizontal):
    """Straight tracks tangent to the sky sphere at a midpoint M (radius `radius`): start
    S = M - L t, velocity 2 L t / T. Distance from CP0 stays in [radius, radius*sqrt(1+L^2)]
    -> never near the eye. Returns (start unit offsets, velocity in R/s, lifetimes)."""
    rng = np.random.default_rng(seed)
    starts, vels, lifes = [], [], []
    while len(starts) < count:
        m = sky_dir(rng.uniform(0, 360), rng.uniform(*el_range))
        right, up = tangent_basis(m)
        if horizontal:
            psi = math.radians(rng.uniform(-tilt_deg, tilt_deg)) + (math.pi if rng.random() < 0.5 else 0.0)
        else:
            psi = rng.uniform(0, math.tau)
        t = math.cos(psi) * right + math.sin(psi) * up
        L = rng.uniform(*half_len)
        T = rng.uniform(*life)
        s, e = (m - L * t) * radius, (m + L * t) * radius
        el_s = math.degrees(math.asin(s[2] / np.linalg.norm(s)))
        el_e = math.degrees(math.asin(e[2] / np.linalg.norm(e)))
        if min(el_s, el_e) < 3.0:
            continue
        starts.append(s)
        vels.append(2 * L * t * radius / T)
        lifes.append(T)
    return starts, vels, lifes


SAT_TRACKS = 16
PLANE_TRACKS = 8


def sky_satellites():
    starts, vels, lifes = tracks(SAT_TRACKS, 0x5A7E, (22, 78), 0, (0.42, 0.58), (48, 70), 0.95, False)
    mean_life = sum(lifes) / len(lifes)
    return system(16,
        [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_cp(2, 0, 2.0), 'm_flStartTime': f_lit(0.05)},
         emit_rate(3.0 / mean_life, 0.5)],
        [AT_CP0, SEED,
         *place(v_table(starts, looped=True), 1.0),
         {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': f_lit(0.0), 'm_fSpeedMax': f_lit(0.0),
          'm_LocalCoordinateSystemSpeedMin': v_table(vels, looped=True),
          'm_LocalCoordinateSystemSpeedMax': v_table(vels, looped=True)},
         {'_class': 'C_INIT_ScaleVelocity', 'm_vecScale': v_cp3(1, 1, 1)},
         init_float(LIFE, f_table(lifes, looped=True)),
         init_float(RADIUS, f_rand(7, 10)), scale_radius(),
         init_float(ALPHA, f_rand(0.6, 1.0)),
         init_color((225, 232, 255), (255, 246, 232))],
        [MOVE, LOCK, DECAY,
         *fade_in_out(5.0, 0.18),                       # rises out of / sinks into the earth's shadow
         set_float(ALPHA, f_noise(0.72, 1.0, (0.25, 0.2, 0.15)), SCALE_CURRENT),
         TINT],
        [renderer('extra_dot', overbright=1.5)],
        children=['sky_satellites_plane_v1'])


def sky_satellites_plane():
    starts, vels, lifes = tracks(PLANE_TRACKS, 0xA1E0, (9, 20), 12, (0.42, 0.5), (38, 48), 0.92, True)
    return system(4,
        [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_lit(1), 'm_flStartTime': f_lit(2.0)},
         emit_rate(1.0 / 50.0, 2.5)],
        [AT_CP0,
         *place(v_table(starts, looped=True), 1.0),
         {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': f_lit(0.0), 'm_fSpeedMax': f_lit(0.0),
          'm_LocalCoordinateSystemSpeedMin': v_table(vels, looped=True),
          'm_LocalCoordinateSystemSpeedMax': v_table(vels, looped=True)},
         {'_class': 'C_INIT_ScaleVelocity', 'm_vecScale': v_cp3(1, 1, 1)},
         init_float(LIFE, f_table(lifes, looped=True)),
         init_float(RADIUS, f_lit(36.0)), scale_radius(),
         init_float(ROLL, f_lit(0.0)),
         init_float(ALPHA, f_lit(1.0)),
         init_color((255, 255, 255))],
        [MOVE, LOCK, DECAY,
         *fade_in_out(4.0, 0.12),
         TINT],
        [renderer('extra_plane', overbright=1.6,
                  m_flAnimationRate=10.0, m_bAnimateInFPS=True)])


# ---------------------------------------------------------------- distant storm (object)
STORM_QUAD = 0.2 * REF
STORM_BASE_Y = -0.52        # cloud base, texture units (y up); the default elevation (7 deg)
                            # puts it right at the horizon with STORM_QUAD ~11.3 deg


def sky_storm():
    # Particle 0 = the cloud (sequence 0, lives ~forever); later particles = flashes
    # (sequence 1..4, short). Renderer 1 (alpha) only has a frame for sequence 0, renderer 2
    # (additive) only for 1..4 -> one system, flashes always drawn over the cloud.
    nr = lambda a, b: f_remap(NUMBER, 0, 1, a, b)     # particle 0 -> a, every flash -> b
    return system(16,
        [emit_fixed(1), emit_rate(0.55, 1.5)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(STORM_QUAD)), scale_radius(),
         init_float(ROLL, f_lit(0.0)),
         init_float(SEQUENCE, f_rand(1.0, 3.98)), init_float(SEQUENCE, nr(0, 1), SCALE_INITIAL),
         init_float(LIFE, f_rand(0.3, 0.75)), init_float(LIFE, nr(1.0e6, 0), ADD_INITIAL),
         init_float(ALPHA, f_rand(0.35, 1.0)), init_float(ALPHA, nr(0, 1), SCALE_INITIAL),
         init_float(ALPHA, nr(1, 0), ADD_INITIAL),
         init_color((255, 255, 255))],
        [*PIN, DECAY,
         # lightning: instant strike, re-strokes, decay. Normalized age of the cloud stays ~0
         # (life 1e6 s) -> the curve's first value (1) keeps it solid.
         set_float(ALPHA, f_curve('PF_TYPE_PARTICLE_AGE_NORMALIZED',
                                  [0.0, 0.12, 0.27, 0.4, 0.58, 0.78, 1.0],
                                  [1.0, 0.22, 0.85, 0.18, 0.45, 0.08, 0.0],
                                  [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]), SCALE_INITIAL),
         TINT],
        [renderer('storm_cloud', blend=ALPHA_BLEND),
         renderer('storm_flash', overbright=1.8)])


# ---------------------------------------------------------------- sun (object)
SUN_QUAD = 0.1 * REF
SUN_DISC = 0.3             # disc radius, fraction of SUN_QUAD
SUN_RAYS = 2.0             # rays quad relative to SUN_QUAD


def sky_sun():
    return system(1,
        [emit_fixed(1)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(SUN_QUAD)), scale_radius(),
         init_float(ROLL, f_lit(0.0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(3.0),
         set_float(ALPHA, f_noise(0.93, 1.0, (0.08, 0.06, 0.0)), SCALE_CURRENT),
         TINT],
        [renderer('sun_halo', radius=2.6, alpha=0.55),
         renderer('sun_disc', overbright=2.2)],
        children=['sky_sun_rays_v1'])


def sky_sun_rays():
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(RADIUS, f_lit(SUN_QUAD * SUN_RAYS)), scale_radius(),
         init_float(ROLL, f_table([0.0, 0.2])),
         init_float(ROLL_SPEED, f_table([0.0035, -0.0025])),   # ~0.2 deg/s, opposite ways
         init_float(SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*PIN, SPIN, fade_in(4.0),
         set_float(ALPHA, f_noise(0.45, 1.0, (0.07, 0.05, 0.0)), SCALE_CURRENT),
         DENSITY_BRIGHTNESS,
         TINT],
        [renderer('sun_rays', overbright=1.3, alpha=0.7)])


# ================================================================ textures
def grid(n, m=None):
    """x right, y DOWN (image rows), both -1..1 at the texel edges."""
    m = m or n
    y, x = np.mgrid[0:m, 0:n].astype(np.float64)
    return (x + 0.5) / n * 2 - 1, (y + 0.5) / m * 2 - 1


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def vnoise(x, y, freq, seed):
    """Smooth value noise at arbitrary coords (x, y in ~-1..1 scaled by freq)."""
    rng = np.random.default_rng(seed)
    size = 64
    lat = rng.random((size, size))
    u, v = (x + 4.0) * freq * 0.5, (y + 4.0) * freq * 0.5
    i, j = np.floor(u).astype(int), np.floor(v).astype(int)
    fu, fv = u - i, v - j
    fu, fv = fu * fu * (3 - 2 * fu), fv * fv * (3 - 2 * fv)
    i0, j0, i1, j1 = i % size, j % size, (i + 1) % size, (j + 1) % size
    a = lat[j0, i0] * (1 - fu) + lat[j0, i1] * fu
    b = lat[j1, i0] * (1 - fu) + lat[j1, i1] * fu
    return a * (1 - fv) + b * fv


def fbm(x, y, octaves=5, base=3.0, persistence=0.5, seed=0):
    out = np.zeros_like(x)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        out += amp * vnoise(x, y, base * 2 ** o, seed * 101 + o)
        total += amp
        amp *= persistence
    return out / total


def ridged(n):
    return 1.0 - np.abs(2.0 * n - 1.0)


def finish(rgb, lum):
    """Additive textures: colour normalised to its peak channel, brightness in alpha."""
    rgb = np.broadcast_to(rgb, lum.shape + (3,)) if np.ndim(rgb) == 1 else rgb
    peak = np.max(rgb, axis=2, keepdims=True)
    return rgb / np.maximum(peak, 1e-4), np.clip(lum, 0, 1)


def additive(layers, shape):
    """Sum of (colour, intensity) layers -> (rgb, alpha) for an additive sprite."""
    acc = np.zeros(shape + (3,))
    for col, inten in layers:
        acc += np.asarray(col, float) * inten[..., None]
    lum = acc.max(axis=2)
    rgb = acc / np.maximum(lum, 1e-5)[..., None]
    rgb[lum < 1e-5] = 1.0
    return rgb, np.clip(lum, 0, 1)


def lerp_color(c0, c1, t):
    c0, c1 = np.array(c0, float), np.array(c1, float)
    return c0 + (c1 - c0) * np.clip(t, 0, 1)[..., None]


def over(dst_rgb, dst_a, src_rgb, src_a):
    a = src_a + dst_a * (1 - src_a)
    rgb = (src_rgb * src_a[..., None] + dst_rgb * (dst_a * (1 - src_a))[..., None]) / np.maximum(a, 1e-5)[..., None]
    return rgb, a


def quad_edge(x, y, inner=0.86):
    return smoothstep(1.0, inner, np.maximum(np.abs(x), np.abs(y)))


# ---------------------------------------------------------------- small shared textures
def tex_dot(n=64):
    x, y = grid(n)
    r = np.hypot(x, y)
    lum = (np.exp(-(r / 0.12) ** 2) + 0.3 * np.exp(-(r / 0.38) ** 2)) * smoothstep(1.0, 0.8, r)
    return finish(np.array([1.0, 1.0, 1.0]), lum)


def tex_line(w=32, h=128):
    """Trail texture: U across the line, V along it. Soft core, soft ends."""
    u = (np.arange(w) + 0.5) / w
    v = (np.arange(h) + 0.5) / h
    across = np.exp(-((u - 0.5) / 0.16) ** 2) + 0.25 * np.exp(-((u - 0.5) / 0.32) ** 2)
    across *= smoothstep(0.0, 0.12, np.minimum(u, 1 - u))
    along = smoothstep(0.0, 0.12, np.minimum(v, 1 - v))
    lum = np.outer(along, across)
    return np.ones((h, w, 3)), np.clip(lum / lum.max(), 0, 1)


def plane_frame(i, n=64):
    """Airplane at night: red (left) / green (right) nav lights, double white strobe on
    the wingtips (frames 0 and 2), red beacon (frame 5), dim body light. 10 frames @ 10 fps."""
    x, y = grid(n)

    def light(px, py, scale):
        d = np.hypot(x - px, y - py)
        return scale * (np.exp(-(d / 0.05) ** 2) + 0.35 * np.exp(-(d / 0.14) ** 2))

    layers = [((1.0, 0.18, 0.12), light(-0.42, 0.0, 0.9)),
              ((0.2, 1.0, 0.35), light(0.42, 0.0, 0.9)),
              ((1.0, 0.95, 0.85), light(0.0, 0.03, 0.22))]
    if i in (0, 2):
        layers += [((1.0, 1.0, 1.0), light(-0.44, 0.0, 1.3)), ((1.0, 1.0, 1.0), light(0.44, 0.0, 1.3))]
    if i == 5:
        layers += [((1.0, 0.12, 0.08), light(0.0, 0.08, 1.2))]
    return additive(layers, x.shape)


# ---------------------------------------------------------------- nebula textures
def nebula_fields(n, seed):
    x, y = grid(n)
    a = math.radians(25.0)
    xr, yr = x * math.cos(a) + y * math.sin(a), -x * math.sin(a) + y * math.cos(a)
    shape_noise = fbm(x, y, 4, 2.0, 0.55, seed=7)                 # shared envelope (same in both variants)
    rr = np.hypot(xr / 0.92, yr / 0.62) + 0.42 * (shape_noise - 0.5)
    env = smoothstep(1.0, 0.18, rr) * smoothstep(1.0, 0.82, np.hypot(x, y))
    q0 = fbm(x, y, 4, 2.5, 0.5, seed=seed + 1)
    q1 = fbm(x + 5.2, y + 1.3, 4, 2.5, 0.5, seed=seed + 2)
    wx, wy = x + 0.55 * (q0 - 0.5), y + 0.55 * (q1 - 0.5)
    dens = fbm(wx, wy, 6, 3.0, 0.55, seed=seed + 3)
    fil = ridged(fbm(wx * 1.3, wy * 1.3, 5, 4.0, 0.5, seed=seed + 4)) ** 3
    tone = fbm(wx, wy, 3, 1.5, 0.5, seed=seed + 5)
    return x, y, rr, env, dens, fil, tone, (wx, wy)


def tex_nebula_gas(seed, n=256):
    x, y, rr, env, dens, fil, tone, _ = nebula_fields(n, seed)
    d = np.clip((dens - 0.3) / 0.5, 0, 1)
    lum = env * (0.18 + 0.82 * d ** 1.5) * (0.55 + 0.6 * fil)
    lum += 0.45 * env * np.exp(-(rr / 0.35) ** 2) * d
    t = np.clip(rr * 0.95 + 0.5 * (tone - 0.5), 0, 1)
    core, mid, out = (1.0, 0.5, 0.78), (0.62, 0.38, 1.0), (0.25, 0.78, 1.0)
    rgb = np.where((t < 0.5)[..., None], lerp_color(core, mid, t / 0.5), lerp_color(mid, out, (t - 0.5) / 0.5))
    hot = np.clip(fil * 1.6 - 0.5, 0, 1) * np.exp(-(rr / 0.45) ** 2)
    rgb = rgb * (1 - hot[..., None]) + np.array([1.0, 0.72, 0.48]) * hot[..., None]
    return finish(rgb, np.clip(lum * 0.95, 0, 1))


def tex_nebula_dust(seed, n=256):
    x, y, rr, env, dens, fil, tone, (wx, wy) = nebula_fields(n, seed)
    lanes = ridged(fbm(wx * 0.9 + 3.0, wy * 0.9, 5, 3.0, 0.55, seed=seed + 9))
    alpha = env * np.clip((lanes - 0.62) * 3.2, 0, 1) * smoothstep(0.95, 0.35, rr) * 0.85
    rgb = np.zeros((n, n, 3)) + np.array([0.035, 0.025, 0.045])
    return rgb, alpha


# ---------------------------------------------------------------- comet textures
def comet_coords(n):
    x, y = grid(n)
    dx, dy = x - COMET_HEAD[0], y - COMET_HEAD[1]
    u = COMET_AXIS
    perp = np.array([-u[1], u[0]])
    s = dx * u[0] + dy * u[1]
    t = dx * perp[0] + dy * perp[1]
    return x, y, s, t, np.hypot(dx, dy)


def tex_comet_head(n=256):
    x, y, s, t, d = comet_coords(n)
    nucleus = np.exp(-(d / 0.015) ** 2)
    coma = 0.6 * np.exp(-(d / 0.075) ** 2) + 0.25 * np.exp(-d / 0.16)
    coma *= 1.0 + 0.35 * smoothstep(-0.02, 0.1, s)               # coma swept a bit into the tail
    edge = quad_edge(x, y)
    return additive([((1.0, 1.0, 1.0), nucleus * edge), ((0.72, 1.0, 0.86), coma * edge)], x.shape)


def tex_comet_tail(seed, n=256):
    x, y, s, t, d = comet_coords(n)
    rng = np.random.default_rng(900 + seed)
    ramp = smoothstep(-0.01, 0.07, s)
    # ion tail: straight, narrow, blue, diverging striations
    wi = 0.008 + 0.04 * np.maximum(s, 0)
    phi = t / (np.maximum(s, 0) + 0.04)
    streak = np.zeros_like(phi)
    for k in range(3, 18):
        streak += rng.normal() / k ** 0.6 * np.sin(k * phi * 3.0 + rng.random() * math.tau)
    streak = (streak - streak.min()) / (streak.max() - streak.min() + 1e-9)
    knots = 0.8 + 0.2 * np.sin(s * (11 + 4 * rng.random()) + rng.random() * math.tau)
    ion = np.exp(-(t / wi) ** 2) * np.exp(-np.maximum(s, 0) / 0.95) * ramp * (0.45 + 0.75 * streak) * knots
    # dust tail: curved, broad, warm, synchronic bands
    tc = t - 0.32 * np.maximum(s, 0) ** 2
    wd = 0.02 + 0.24 * np.maximum(s, 0)
    bands = 0.85 + 0.15 * np.sin(s * (9 + 3 * rng.random()) + tc * 22 + rng.random() * math.tau)
    dust = np.exp(-(tc / wd) ** 2) * np.exp(-np.maximum(s, 0) / 0.72) * ramp * bands
    dust *= 0.7 + 0.3 * fbm(x, y, 4, 3.0, 0.5, seed=950 + seed)
    edge = quad_edge(x, y, 0.8)
    return additive([((1.0, 0.92, 0.78), 0.95 * dust * edge), ((0.55, 0.76, 1.0), 0.55 * ion * edge)], x.shape)


# ---------------------------------------------------------------- planet textures
PL_DISC = 0.42
PLANET_STYLES = [
    # albedo, dark spots, atmosphere/halo colour, banded, ring
    dict(albedo=(0.85, 0.44, 0.27), spots=(0.52, 0.27, 0.19), atm=(1.0, 0.68, 0.5), bands=0.0, ring=False, cap=True),
    dict(albedo=(0.45, 0.8, 0.9), spots=(0.36, 0.66, 0.8), atm=(0.62, 0.9, 1.0), bands=0.05, ring=False, cap=False),
    dict(albedo=(0.95, 0.84, 0.6), spots=(0.8, 0.66, 0.44), atm=(1.0, 0.92, 0.7), bands=0.12, ring=True, cap=False),
]


def tex_planet(style, seed, n=128):
    x, y = grid(n)
    X, Y = x / PL_DISC, -y / PL_DISC
    rho = np.hypot(X, Y)
    on = rho < 1.0
    Z = np.sqrt(np.clip(1 - rho ** 2, 0, 1))
    L = np.array([-0.55, 0.45, 0.7]); L /= np.linalg.norm(L)
    lam = np.clip(X * L[0] + Y * L[1] + Z * L[2], 0, 1)
    spots = fbm(X * 0.7, Y * 0.7, 5, 3.0, 0.55, seed=seed)
    albedo = lerp_color(style['albedo'], style['spots'], np.clip((spots - 0.45) * 2.5, 0, 1))
    if style['bands']:
        b = np.sin(Y * 11.0 + 1.5 * (fbm(X, Y, 3, 2.0, 0.5, seed=seed + 1) - 0.5) * 3) * 0.5 + 0.5
        albedo = albedo * (1 - style['bands'] + style['bands'] * 2 * b)[..., None]
    if style['cap']:
        cap = smoothstep(0.78, 0.86, Y)
        albedo = albedo * (1 - cap[..., None]) + np.array([0.97, 0.95, 0.93]) * cap[..., None]
    shade = 0.03 + 0.97 * lam ** 0.8
    limb = 0.72 + 0.28 * Z ** 0.5
    disc_rgb = albedo * (shade * limb)[..., None]
    disc_a = smoothstep(1.0, 1.0 - 2.5 / (n * PL_DISC / 2), rho)
    # soft atmosphere halo, brighter on the lit side (alpha blended: tints the sky towards it)
    lit2d = np.clip(0.45 + 0.55 * (X * L[0] + Y * L[1]) / np.maximum(rho, 1e-4), 0, 1)
    halo_a = 0.38 * np.exp(-np.maximum(rho - 1.0, 0) / 0.16) * lit2d * (rho >= 0.98) * smoothstep(0.98, 0.8, np.hypot(x, y))
    halo_rgb = np.zeros((n, n, 3)) + np.array(style['atm'])
    rgb, a = halo_rgb, halo_a
    ring_front = ring_back = None
    if style['ring']:
        roll = math.radians(-20.0)
        xr, yr = X * math.cos(roll) + Y * math.sin(roll), -X * math.sin(roll) + Y * math.cos(roll)
        re = np.hypot(xr, yr / 0.3)
        tr = (re - 1.45) / (2.0 - 1.45)
        prof = np.where((tr > 0) & (tr < 1), 0.75 * (0.65 + 0.35 * np.sin(tr * 17.0)) * smoothstep(0, 0.06, tr) *
                        smoothstep(1, 0.92, tr), 0.0)
        ring_col = np.zeros((n, n, 3)) + np.array([0.86, 0.78, 0.62])
        front = prof * (yr < 0)
        back = prof * (yr >= 0) * (1 - disc_a)
        rgb, a = over(rgb, a, ring_col, back)
        ring_front = (ring_col, front)
    rgb, a = over(rgb, a, disc_rgb, disc_a)
    if ring_front is not None:
        rgb, a = over(rgb, a, *ring_front)
    return np.clip(rgb, 0, 1), np.clip(a, 0, 1)


# ---------------------------------------------------------------- storm textures
def storm_density(n):
    """Signed-ish distance field (texture units, > 0 inside) of a cumulonimbus: wide tower on a
    flat base, flat anvil spreading downwind (right) with a thin fibrous edge, small
    overshooting top, stepped congestus towers on the flanks."""
    x, y = grid(n)
    X, Y = x, -y
    yb = STORM_BASE_Y

    def tower(c, hw, top, taper=0.0):
        t = np.clip((Y - yb) / (top - yb), 0, 1)
        w = hw * (1 - taper * t) * np.sqrt(np.clip(1 - t ** 6, 0, 1))      # rounded top
        return np.minimum(w - np.abs(X - c), Y - yb)

    main = np.minimum(tower(-0.1 + 0.04 * (Y - yb), 0.31, 0.95, 0.12), 0.62 - Y)
    cxa, xl, xr = -0.08, -0.6, 0.9
    u = np.where(X > cxa, (X - cxa) / (xr - cxa), (X - cxa) / (xl - cxa))
    under = 0.4 + 0.25 * u ** 2
    top = 0.74 - 0.05 * u ** 2
    anvil = np.minimum(np.minimum(xr - X, X - xl), np.minimum(top - Y, Y - under))
    over = 0.085 - np.hypot((X + 0.08) / 1.3, Y - 0.735)
    D = np.maximum(np.maximum(main, anvil), over)
    for c, hw, t in [(-0.5, 0.14, -0.06), (-0.71, 0.1, -0.27), (0.4, 0.11, -0.22), (0.57, 0.07, -0.36)]:
        D = np.maximum(D, tower(c, hw, t))
    # cauliflower: union of puffs scattered just inside the outline (round on the towers,
    # flattened / stretched along the anvil = fibrous edge)
    rng = np.random.default_rng(0x570A)
    rows, cols = np.nonzero((D > 0.0) & (D < 0.11))
    pick = rng.choice(len(rows), 420, replace=False)
    puffs = np.full_like(X, -1.0)
    for k in pick:
        px, py = X[rows[k], cols[k]], Y[rows[k], cols[k]]
        if py > 0.38:   # anvil
            r, sx, sy = rng.uniform(0.03, 0.07), rng.uniform(2.0, 3.5), rng.uniform(0.45, 0.7)
        else:
            r, sx, sy = rng.uniform(0.035, 0.095), 1.0, rng.uniform(0.85, 1.05)
        puffs = np.maximum(puffs, r - np.hypot((X - px) / sx, (Y - py) / sy))
    D = np.maximum(D - 0.045, puffs)
    billow = fbm(X, Y, 4, 9.0, 0.5, seed=31)
    D = D + 0.03 * (billow - 0.5) + 0.012 * (fbm(X, Y, 3, 26.0, 0.5, seed=32) - 0.5)
    D = np.minimum(D, Y - yb + 0.004 * (billow - 0.5))                      # flat base
    return x, y, X, Y, D


def blur(a, px):
    """Separable gaussian blur (sigma px), edge-clamped."""
    r = int(math.ceil(px * 3))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / px) ** 2)
    k /= k.sum()
    pad = np.pad(a, r, mode='edge')
    tmp = sum(k[i] * pad[:, i:i + a.shape[1]] for i in range(2 * r + 1))
    return sum(k[i] * tmp[i:i + a.shape[0], :] for i in range(2 * r + 1))


def storm_mask(n):
    x, y, X, Y, D = storm_density(n)
    mask = smoothstep(0.0, 0.03, D)
    mask = np.maximum(mask, smoothstep(0.55, 0.8, blur(mask, n / 128)))   # close pin holes between puffs
    return x, y, X, Y, D, mask


def tex_storm_cloud(n=256):
    x, y, X, Y, D, mask = storm_mask(n)
    alpha = mask * 0.95
    # rain shaft under the tower (soft, streaky, fading downwards)
    streak = 0.7 + 0.3 * vnoise(X * 6.0, Y * 0.3, 8.0, 41)
    rain = 0.3 * np.exp(-((X + 0.12) / 0.24) ** 2) * smoothstep(-0.95, STORM_BASE_Y, Y) *         (Y < STORM_BASE_Y + 0.01) * streak
    alpha = np.maximum(alpha, rain) * quad_edge(x, y, 0.9)
    h = np.clip((Y - STORM_BASE_Y) / 1.26, 0, 1)
    rgb = lerp_color((0.08, 0.09, 0.12), (0.25, 0.25, 0.31), h)
    rgb *= (0.84 + 0.32 * fbm(X, Y, 5, 5.0, 0.55, seed=35))[..., None]
    # rim light only on the OUTER silhouette (gradient of the blurred mask), from the upper right
    soft = blur(mask, n / 64)
    gr, gc = np.gradient(soft)                 # rows go DOWN: outward normal = (+dcol? no) -grad
    nx, ny = -gc, gr
    nl = np.hypot(nx, ny) + 1e-9
    edge = np.clip(nl * n / 6.0, 0, 1)
    lit = np.clip((nx * 0.55 + ny * 0.83) / nl, 0, 1) * edge
    rgb = rgb + lit[..., None] * np.array([0.4, 0.29, 0.26]) * (0.35 + 0.65 * h)[..., None]
    return np.clip(rgb, 0, 1), np.clip(alpha, 0, 1)


def crawler(points, X, Y, seed):
    rng = np.random.default_rng(seed)
    pts = [np.array(points[0], float)]
    for p in points[1:]:
        a, b = pts[-1], np.array(p, float)
        for k in range(1, 7):
            q = a + (b - a) * k / 6 + rng.normal(0, 0.025, 2)
            pts.append(q)
    dist = np.full_like(X, 9.0)
    for a, b in zip(pts[:-1], pts[1:]):
        ab = b - a
        t = np.clip(((X - a[0]) * ab[0] + (Y - a[1]) * ab[1]) / (ab @ ab), 0, 1)
        dist = np.minimum(dist, np.hypot(X - a[0] - t * ab[0], Y - a[1] - t * ab[1]))
    return np.exp(-(dist / 0.006) ** 2) + 0.3 * np.exp(-(dist / 0.022) ** 2)


def tex_storm_flash(variant, n=256):
    x, y, X, Y, D, mask = storm_mask(n)
    inside = blur(mask, n / 40) ** 2 * mask
    centre, sigma = [((-0.05, 0.02), 0.24), ((0.36, 0.56), 0.26), ((-0.22, -0.28), 0.2)][variant]
    dd = (X - centre[0]) ** 2 + (Y - centre[1]) ** 2
    detail = 0.35 + 0.65 * np.clip((fbm(X, Y, 4, 6.0, 0.5, seed=60 + variant) - 0.3) * 2.5, 0, 1)
    lum = inside * (np.exp(-dd / sigma ** 2) * detail + 0.25 * np.exp(-dd / (2.5 * sigma) ** 2))
    layers = [((0.82, 0.86, 1.0), lum * 0.75)]
    if variant == 1:     # anvil crawler: a branchy in-cloud discharge, never reaching the ground
        line = crawler([(-0.25, 0.55), (0.15, 0.62), (0.4, 0.55), (0.68, 0.6)], X, Y, 77)
        line += 0.7 * crawler([(0.15, 0.62), (0.28, 0.5), (0.36, 0.44)], X, Y, 78)
        layers.append(((0.92, 0.9, 1.0), line * smoothstep(0.01, 0.05, D) * 0.9))
    edge = quad_edge(x, y, 0.9)
    return additive([(c, i * edge) for c, i in layers], x.shape)


# ---------------------------------------------------------------- sun textures
def tex_sun_disc(n=256):
    x, y = grid(n)
    r = np.hypot(x, y)
    rs = SUN_DISC
    mu = np.sqrt(np.clip(1 - (r / rs) ** 2, 0, 1))
    disc = smoothstep(rs + 0.008, rs - 0.008, r) * (0.8 + 0.2 * mu)
    corona = (0.6 * np.exp(-np.maximum(r - rs, 0) / 0.05) * (r > rs * 0.98) + 0.25 * np.exp(-(r / 0.6) ** 2))
    edge = smoothstep(1.0, 0.8, r)
    return additive([((1.0, 0.97, 0.9), disc * edge), ((1.0, 0.8, 0.52), corona * edge)], x.shape)


def tex_sun_halo(n=128):
    x, y = grid(n)
    r = np.hypot(x, y)
    lum = (0.55 * np.exp(-(r / 0.3) ** 2) + 0.45 * np.exp(-r / 0.22)) * smoothstep(1.0, 0.7, r)
    return finish(np.array([1.0, 0.85, 0.62]), lum)


def tex_sun_rays(seed, n=256):
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    rin = SUN_DISC / SUN_RAYS
    rng = np.random.default_rng(700 + seed)
    lum = np.zeros_like(r)
    main = 16
    angles = [k * math.tau / main + rng.normal() * 0.04 + seed * math.pi / main for k in range(main)]
    angles += list(rng.random(22) * math.tau)
    for i, a in enumerate(angles):
        major = i < main
        length = (0.75 if (major and i % 2 == 0) else 0.45 if major else 0.3) * (0.75 + 0.25 * rng.random())
        width = (0.012 if major else 0.006) * (0.7 + 0.6 * rng.random())
        perp = r * np.abs(np.sin(th - a))
        along = np.cos(th - a) > 0
        lum += along * np.exp(-(perp / (width * (0.35 + r))) ** 2) * np.exp(-(r - rin) / (length * 0.45)) * \
            (1.0 if major else 0.5)
    lum += 0.2 * np.exp(-(r - rin) / 0.08)
    lum *= smoothstep(rin * 0.95, rin * 1.35, r) * smoothstep(1.0, 0.72, r)
    return finish(np.array([1.0, 0.9, 0.7]), np.clip(lum, 0, 1))


# ---------------------------------------------------------------- texture output
EMPTY = None   # an empty 4x4 frame (sequence exists, draws nothing)

# name: (sequences, max dimension, loop). A sequence = list of frame generators (or EMPTY).
TEXTURES = {
    'extra_dot': ([[tex_dot]], 64, False),
    'extra_line': ([[tex_line]], 128, False),
    'extra_plane': ([[(lambda i=i: plane_frame(i)) for i in range(10)]], 256, True),
    'nebula_gas': ([[lambda: tex_nebula_gas(100)], [lambda: tex_nebula_gas(200)]], 512, False),
    'nebula_dust': ([[lambda: tex_nebula_dust(100)], [lambda: tex_nebula_dust(200)]], 512, False),
    'comet_head': ([[tex_comet_head]], 256, False),
    'comet_tail': ([[lambda: tex_comet_tail(0)], [lambda: tex_comet_tail(1)]], 512, False),
    'planets': ([[lambda i=i: tex_planet(PLANET_STYLES[i], 400 + i)] for i in range(3)], 512, False),
    # sequence 0 = the cloud particle, 1..4 = flash particles (4 = copy of 1: survives a
    # rounding sequence lookup of the 1.0..3.98 random value)
    'storm_cloud': ([[tex_storm_cloud], [EMPTY], [EMPTY], [EMPTY], [EMPTY]], 512, False),
    'storm_flash': ([[EMPTY], [lambda: tex_storm_flash(0)], [lambda: tex_storm_flash(1)],
                     [lambda: tex_storm_flash(2)], [lambda: tex_storm_flash(0)]], 1024, False),
    'sun_disc': ([[tex_sun_disc]], 256, False),
    'sun_halo': ([[tex_sun_halo]], 128, False),
    'sun_rays': ([[lambda: tex_sun_rays(0)], [lambda: tex_sun_rays(1)]], 512, False),
}


def save_rgba(path, rgb, alpha):
    rgb = np.clip(rgb, 0, 1)
    alpha = np.clip(alpha, 0, 1)
    data = np.dstack([rgb, alpha[..., None]])
    Image.fromarray((data * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)


def write_textures():
    out = CONTENT / TEX_DIR
    out.mkdir(parents=True, exist_ok=True)
    template = (ROOT / '../../assets/amphs-badge.vtex').resolve().read_text(encoding='utf-8-sig')
    save_rgba(out / 'extra_empty.png', np.zeros((4, 4, 3)), np.zeros((4, 4)))
    for name, (sequences, dim, loop) in TEXTURES.items():
        if len(sequences) == 1 and len(sequences[0]) == 1:
            rgb, alpha = sequences[0][0]()
            save_rgba(out / f'{name}.png', rgb, alpha)
            source = f'{TEX_DIR}/{name}.png'
        else:
            lines = []
            for si, frames in enumerate(sequences):
                lines.append(f'sequence {si}')
                if loop:
                    lines.append('loop')
                for fi, gen in enumerate(frames):
                    if gen is EMPTY:
                        lines.append('frame extra_empty.png 1')
                        continue
                    rgb, alpha = gen()
                    file = f'{name}_s{si}_f{fi:02}.png'
                    save_rgba(out / file, rgb, alpha)
                    lines.append(f'frame {file} {0.1 if loop else 1}')
            (out / f'{name}.mks').write_text('\n'.join(lines) + '\n', encoding='utf-8')
            source = f'{TEX_DIR}/{name}.mks'
        vtex = (template.replace('panorama/images/icons/amphs/badge-v2.png', source)
                        .replace('"m_nOutputMaxDimension" "int" "64"', f'"m_nOutputMaxDimension" "int" "{dim}"')
                        .replace('"m_outputFormat" "string" "RGBA8888"', '"m_outputFormat" "string" "DXT5"')
                        # Box-filtered mips: these sprites get minified (size slider, distance).
                        .replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"'))
        assert source in vtex and f'"{dim}"' in vtex and '"DXT5"' in vtex and '"Box"' in vtex
        (out / f'{name}.vtex').write_text(vtex, encoding='utf-8')


SYSTEMS = {
    'sky_nebula_v1': sky_nebula, 'sky_nebula_stars_v1': sky_nebula_stars,
    'sky_comet_v1': sky_comet, 'sky_comet_tail_v1': sky_comet_tail,
    'sky_planets_v1': sky_planets,
    'sky_constellations_v1': sky_constellations, 'sky_constellations_stars_v1': sky_constellations_stars,
    'sky_satellites_v1': sky_satellites, 'sky_satellites_plane_v1': sky_satellites_plane,
    'sky_storm_v1': sky_storm,
    'sky_sun_v1': sky_sun, 'sky_sun_rays_v1': sky_sun_rays,
}


def main():
    particles = CONTENT / EMB
    particles.mkdir(parents=True, exist_ok=True)
    write_textures()
    for name, build in SYSTEMS.items():
        (particles / f'{name}.vpcf').write_text(HEADER + kv3.dumps(build()) + '\n', encoding='utf-8')
    stars, segments = constellation_tables()
    print(f'constellations: {len(stars)} stars, {len(segments)} lines')
    print('Generated extra sky layers:', ', '.join(SYSTEMS))


if __name__ == '__main__':
    main()
