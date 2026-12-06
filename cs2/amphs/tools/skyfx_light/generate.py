"""Author the "sky objects" light/day layers: birds, rainbow, light shafts (+ textures).

Separate from tools/worldfx (its own content dir, addon amphs_skyfx_light and header
resources/particles/skyfx_light.hpp), so the other sky layers stay untouched.

Outputs (under content/):
  particles/embedded/sky_birds_v1.vpcf        dome   - flocks of flapping birds
  particles/embedded/sky_rainbow_v1.vpcf      object - primary bow (rope), child below
  particles/embedded/sky_rainbow2_v1.vpcf     object - faint secondary bow (child)
  particles/embedded/sky_lightshafts_v1.vpcf  dome   - crepuscular light beams (trails)
  materials/particles/amphs_skyfx_light/{birds,shaft,rainbow,rainbow2}.vtex (+ png / mks)

Control point contract (runtime: features/world/impl/sky_objects.cpp):
  CP0 = position. Dome layers: eye + (0,0,height); particles are position-locked to it.
        Object layer (rainbow): eye + dir(azimuth, elevation) * distance.
  CP1 = RGB 0..255. Birds/shafts: the colour itself. Rainbow: multiplies the spectrum.
  CP2 = x density 0..2, y simulation speed multiplier.
  CP3 = x dome radius / object distance (world units). Every position and size scales
        with it, so the angular look is the same for any distance and nothing passes
        the far plane the runtime fits CP3 into.
  CP4 = x size scale, y alpha 0..1.

RAINBOW_AZIMUTH / RAINBOW_ELEVATION must match the "rainbow" row of
features/world/sky_objects_types.hpp (azimuth + default height): the bow's cone is
baked around that direction. Changing them = regenerate + rebuild.

All renderers: depth tested, fog disabled, infinite bounds, huge draw distance.
"""
from pathlib import Path
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEX_DIR = 'materials/particles/amphs_skyfx_light'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
REF = 6000.0  # sizes are authored for CP3.x == REF and scale linearly with CP3.x

RAINBOW_AZIMUTH = 60.0    # degrees, world yaw of the bow (== descriptor azimuth)
RAINBOW_ELEVATION = 8.0   # degrees, default "height" of the rainbow row

# particle attribute indices
XYZ, LIFE, PREV_XYZ, RADIUS, ROLL, ROLL_SPEED, COLOR, ALPHA = 0, 1, 2, 3, 4, 5, 6, 7
TRAIL_LENGTH, SEED_VEC, SCRATCH_VEC = 10, 15, 17

SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CURRENT = 'PARTICLE_SET_SCALE_CURRENT_VALUE'
ADD_INITIAL = 'PARTICLE_SET_ADD_TO_INITIAL_VALUE'
ADD_CURRENT = 'PARTICLE_SET_ADD_TO_CURRENT_VALUE'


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


def f_noise(lo, hi, rate, offset=0.0, attr=SEED_VEC, scale=1.0):
    """Coherent noise of a per-particle seed vector (not of the position, which rides CP0)."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': float(scale),
            'm_vecNoiseOffsetRate': [float(x) for x in rate], 'm_flNoiseOffset': float(offset),
            'm_nNoiseInputVectorAttribute': attr}


def f_curve(source, xs, ys, slopes, looped=False):
    """Hermite curve with explicit slopes (FREE tangents: the slopes are exactly ours)."""
    x0, x1 = float(xs[0]), float(xs[-1])
    return {'m_nType': source, 'm_nMapType': 'PF_MAP_TYPE_CURVE',
            'm_nInputMode': 'PF_INPUT_MODE_LOOPED' if looped else 'PF_INPUT_MODE_CLAMPED',
            'm_flInput0': x0, 'm_flInput1': x1, 'm_flOutput0': x0, 'm_flOutput1': x1,
            'm_Curve': {
                'm_spline': [{'x': float(x), 'y': float(y), 'm_flSlopeIncoming': float(s), 'm_flSlopeOutgoing': float(s)}
                             for x, y, s in zip(xs, ys, slopes)],
                'm_tangents': [{'m_nIncomingTangent': 'CURVE_TANGENT_FREE', 'm_nOutgoingTangent': 'CURVE_TANGENT_FREE'}
                               for _ in xs],
                'm_vDomainMins': [x0, float(min(ys))], 'm_vDomainMaxs': [x1, float(max(ys))]}}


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


def v_attr(attr):
    return {'m_nType': 'PVEC_TYPE_PARTICLE_VECTOR', 'm_nVectorAttribute': attr}


def v_cp3(kx, ky, kz):
    """(CP3.x * kx, CP3.x * ky, CP3.x * kz) - a vector proportional to the dome radius."""
    return v_components(f_cp(3, 0, kx), f_cp(3, 0, ky), f_cp(3, 0, kz))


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


def place(unit_offset, radius_scale):
    """XYZ and PREV_XYZ = CP0 + unit_offset * CP3.x * radius_scale (no implicit velocity)."""
    ops = []
    for field in (XYZ, PREV_XYZ):
        ops += [init_vec(field, unit_offset),
                init_vec(field, v_cp3(radius_scale, radius_scale, radius_scale), SCALE_INITIAL),
                init_vec(field, v_cp_value(0), ADD_INITIAL)]
    return ops


def scale_radius_by_dome():
    return init_float(RADIUS, f_cp(3, 0, 1.0 / REF), SCALE_INITIAL)


def center_on_cp0():
    return {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
            'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_lit(0)}


SIM_RATE = {'_class': 'C_OP_SetSimulationRate',
            'm_flSimulationScale': {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': 2,
                                    'm_nVectorComponent': 1}}
# PositionLock fades the lock out between m_flStartTime and m_flEndTime of the
# NORMALIZED particle age (Valve vpcfs use 0..1 and 2.0 for "never"); the defaults
# are 1/1, so a particle without a lifetime initializer (default lifespan 1 s, never
# decays) was UNLOCKED one second after spawning and stayed fixed in the world
# while CP0 followed the camera -> moon/aurora/cosmic objects swam when walking.
# Fade window far past age 1 = locked for the whole life.
LOCK = {'_class': 'C_OP_PositionLock', 'm_TransformInput': {'m_nControlPoint': 0}, 'm_flJumpThreshold': 1.0e9,
        'm_flStartTime_min': 100.0, 'm_flStartTime_max': 100.0,
        'm_flEndTime_min': 101.0, 'm_flEndTime_max': 101.0}
COLOR_FROM_CP1 = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': COLOR,
                  'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}
TINT_BY_CP1 = dict(COLOR_FROM_CP1, m_nSetMethod=SCALE_INITIAL)


def fade_in_out(fade_in_seconds, fade_out_fraction):
    return [set_float(ALPHA, f_remap('PF_TYPE_PARTICLE_AGE', 0, fade_in_seconds, 0, 1), SCALE_INITIAL),
            set_float(ALPHA, f_remap('PF_TYPE_PARTICLE_AGE_NORMALIZED', 1 - fade_out_fraction, 1, 1, 0), SCALE_CURRENT)]


def renderer(cls, texture, blend, radius=1.0, alpha=1.0, **extra):
    d = {'_class': cls,
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': f_lit(1.0),
         'm_flDiffuseAmount': f_lit(0.0),
         'm_flRadiusScale': f_cp(4, 0, radius),
         'm_flAlphaScale': f_cp(4, 1, alpha),
         'm_nFogType': 'PARTICLE_FOG_DISABLED',
         'm_flMaxSize': 1.0e4, 'm_flStartFadeSize': 1.0e4, 'm_flEndFadeSize': 1.0e4,
         # depth test stays ON: world geometry always hides a sky layer
         'm_bDisableZBuffering': False}
    d.update(extra)
    return d


def system(max_particles, emitters, initializers, operators, renderers, children=None, forces=None):
    d = {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
         'm_nMaxParticles': max_particles,
         'm_BoundingBoxMin': [-16384.0, -16384.0, -16384.0],
         'm_BoundingBoxMax': [16384.0, 16384.0, 16384.0],
         'm_bInfiniteBounds': True,
         'm_flMaxDrawDistance': 200000.0,
         'm_flNoDrawTimeToGoToSleep': 1.0e6,
         'm_PreEmissionOperators': [SIM_RATE],
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    if forces:
        d['m_ForceGenerators'] = forces
    if children:
        d['m_Children'] = [{'m_ChildRef': kv3.Resource(c)} for c in children]
    return d


def tex(name):
    return f'{TEX_DIR}/{name}.vtex'


# ---------------------------------------------------------------- birds
FLOCK_PERIOD = 8.0     # one flock every 8 s (emitter active ~7% of each period)
FLOCKS = 12            # flock parameters repeat every 96 s
FLOCK_WINDOW = 0.07    # fraction of the period the emitter runs (~0.56 s)


def flock_table():
    """Per-flock spawn direction (unit-ish, xy on the horizon + z lift) and flight heading
    (xy unit, mostly tangential so flocks cross the sky instead of flying into the far plane)."""
    rng = np.random.default_rng(0xB1D5)
    rows = []
    phi = rng.random() * math.tau
    for k in range(FLOCKS):
        phi += math.radians(95 + 60 * rng.random())     # spread around the horizon
        lift = 0.22 + 0.55 * rng.random()                # 12..37 deg above the horizon
        side = 1 if k % 2 == 0 else -1                   # alternate crossing direction
        heading = phi + side * math.radians(90) + math.radians(rng.uniform(-30, 30))
        speed = 0.8 + 0.45 * rng.random()
        climb = rng.uniform(-0.05, 0.08)
        rows.append(((math.cos(phi), math.sin(phi), lift),
                     (math.cos(heading) * speed, math.sin(heading) * speed, climb)))
    return rows


def flock_curve(values):
    """Collection-age curve, looped over FLOCKS * FLOCK_PERIOD: holds values[k] around
    t = k * FLOCK_PERIOD (from -1.5 s to +2.5 s, so a phase offset of the emitter window
    does not matter) and eases between flocks (slope 0 everywhere = no overshoot)."""
    total = FLOCKS * FLOCK_PERIOD
    xs, ys = [0.0, 2.5], [values[0], values[0]]
    for k in range(1, FLOCKS):
        t = k * FLOCK_PERIOD
        xs += [t - 1.5, t + 2.5]
        ys += [values[k], values[k]]
    xs += [total - 1.5, total]
    ys += [values[0], values[0]]
    return f_curve('PF_TYPE_COLLECTION_AGE', xs, ys, [0.0] * len(xs), looped=True)


def sky_birds():
    table = flock_table()
    spawn = v_components(*(flock_curve([row[0][i] for row in table]) for i in range(3)))
    heading = v_components(*(flock_curve([row[1][i] for row in table]) for i in range(3)))
    emitter = {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': f_cp(2, 0, 28.0),
               # Valve's periodic emitters (ambient leaf/snow gusts): operator fade times are
               # fractions of m_flOpFadeOscillatePeriod -> one ~0.56 s burst every 8 s = a flock.
               'm_flOpStartFadeInTime': 0.0, 'm_flOpEndFadeInTime': 0.0,
               'm_flOpStartFadeOutTime': FLOCK_WINDOW, 'm_flOpEndFadeOutTime': FLOCK_WINDOW,
               'm_flOpFadeOscillatePeriod': FLOCK_PERIOD}
    return system(192,
        [emitter],
        [center_on_cp0(),
         # flock centre inside the dome (0.72R..0.9R with the lift), every bird of a burst
         # reads the same curve value; with ~0.56R of flight it stays under ~1.06R
         *place(spawn, 0.72),
         # loose formation around the centre
         {'_class': 'C_INIT_PositionOffset',
          'm_OffsetMin': v_cp3(-0.03, -0.03, -0.007), 'm_OffsetMax': v_cp3(0.03, 0.03, 0.007)},
         # shared heading + a little per-bird scatter, then speed proportional to the dome
         {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': f_lit(0.0), 'm_fSpeedMax': f_lit(0.05),
          'm_LocalCoordinateSystemSpeedMin': heading, 'm_LocalCoordinateSystemSpeedMax': heading},
         {'_class': 'C_INIT_ScaleVelocity', 'm_vecScale': v_cp3(0.016, 0.016, 0.016)},
         init_float(LIFE, f_rand(32, 38)),
         init_float(RADIUS, f_rand(0.0062 * REF, 0.0088 * REF)), scale_radius_by_dome(),
         init_float(ROLL, f_rand(-9, 9)),
         init_float(ALPHA, f_lit(1.0))],
        [{'_class': 'C_OP_BasicMovement'}, LOCK, {'_class': 'C_OP_Decay'},
         # wobble inside the flock (bobbing / small lateral drift)
         {'_class': 'C_OP_OscillateVector', 'm_nField': XYZ,
          'm_RateMin': [-14.0, -14.0, -22.0], 'm_RateMax': [14.0, 14.0, 22.0],
          'm_FrequencyMin': [0.15, 0.15, 0.35], 'm_FrequencyMax': [0.45, 0.45, 0.9]},
         *fade_in_out(2.5, 0.14),
         COLOR_FROM_CP1],
        [renderer('C_OP_RenderSprites', tex('birds'), 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA',
                  m_flAnimationRate=20.0, m_bAnimateInFPS=True, m_bBlendFramesSeq0=True)])


# ---------------------------------------------------------------- rainbow
RAINBOW_NODES = 64


def rainbow_arc(cone_deg, theta0, theta1, axis_elev=-12.0):
    """Unit offsets (relative to CP0, in units of CP3.x) of points on a circle of angular
    radius cone_deg around an anti-solar axis at elevation axis_elev, azimuth
    RAINBOW_AZIMUTH. Every point sits ON the dome (distance R from the eye), CP0 being the
    runtime's object position eye + R*dir(azimuth, RAINBOW_ELEVATION)."""
    az, el, ce = map(math.radians, (RAINBOW_AZIMUTH, axis_elev, cone_deg))
    axis = np.array([math.cos(el) * math.cos(az), math.cos(el) * math.sin(az), math.sin(el)])
    right = np.array([-math.sin(az), math.cos(az), 0.0])
    up = np.cross(axis, right)   # +z for a horizontal axis
    e0 = math.radians(RAINBOW_ELEVATION)
    cp0 = np.array([math.cos(e0) * math.cos(az), math.cos(e0) * math.sin(az), math.sin(e0)])

    def point(theta):
        return math.cos(ce) * axis + math.sin(ce) * (math.cos(theta) * right + math.sin(theta) * up) - cp0

    def deriv(theta):  # d point / d u, u in [0, 1] -> theta in [theta0, theta1]
        dt = math.radians(theta1 - theta0)
        return math.sin(ce) * (-math.sin(theta) * right + math.cos(theta) * up) * dt

    samples = 33
    us = [i / (samples - 1) for i in range(samples)]
    thetas = [math.radians(theta0 + (theta1 - theta0) * u) for u in us]
    pts = [point(t) for t in thetas]
    ders = [deriv(t) for t in thetas]
    comps = [f_curve('PF_TYPE_PARTICLE_NUMBER_NORMALIZED', us, [p[i] for p in pts], [d[i] for d in ders])
             for i in range(3)]
    return v_components(*comps)


def rainbow_bow(cone_deg, texture, width, alpha, density_gate, shimmer_seed, children=None):
    nn = 'PF_TYPE_PARTICLE_NUMBER_NORMALIZED'
    return system(RAINBOW_NODES,
        [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_lit(RAINBOW_NODES),
          'm_flStartTime': f_lit(0.05)}],
        [center_on_cp0(),
         *place(rainbow_arc(cone_deg, -4.0, 184.0), 1.0),
         # coherent along the arc: seed.x grows with the node index
         init_vec(SEED_VEC, v_components({'m_nType': 'PF_TYPE_PARTICLE_NUMBER', 'm_nMapType': 'PF_MAP_TYPE_MULT',
                                          'm_flMultFactor': 0.09}, f_lit(shimmer_seed), f_lit(0))),
         init_float(RADIUS, f_lit(width * REF)), scale_radius_by_dome(),
         init_float(ALPHA, f_lit(alpha)),
         # soft ends of the bow
         init_float(ALPHA, f_remap(nn, 0.0, 0.16, 0, 1), SCALE_INITIAL),
         init_float(ALPHA, f_remap(nn, 0.84, 0.98, 1, 0), SCALE_INITIAL),
         {'_class': 'C_INIT_RandomColor', 'm_ColorMin': [255, 255, 255, 255], 'm_ColorMax': [255, 255, 255, 255]}],
        [LOCK,
         set_float(ALPHA, f_noise(0.62, 1.0, (0.11, 0.07, 0.0)), SCALE_INITIAL),       # shimmer along the arc
         set_float(ALPHA, f_remap('PF_TYPE_PARTICLE_AGE', 0, 4, 0, 1), SCALE_CURRENT),  # fade in
         set_float(ALPHA, f_remap('PF_TYPE_CONTROL_POINT_COMPONENT', density_gate[0], density_gate[1], 0, 1,
                                  m_nControlPoint=2, m_nVectorComponent=0), SCALE_CURRENT),
         TINT_BY_CP1],
        [renderer('C_OP_RenderRopes', tex(texture), 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA',
                  m_flOverbrightFactor=f_lit(1.0),
                  m_nMinTesselation=2, m_nMaxTesselation=4,
                  m_flTextureVWorldSize=f_lit(1.0e5), m_flTextureVScrollRate=f_lit(0.0),
                  m_nFeatheringMode='PARTICLE_DEPTH_FEATHERING_ON_OPTIONAL', m_flFeatheringMaxDist=f_lit(400.0))],
        children=children)


def sky_rainbow():
    return {
        'sky_rainbow_v1': rainbow_bow(41.5, 'rainbow', 0.022, 0.85, (0.0, 0.7), 0.0,
                                      children=['particles/embedded/sky_rainbow2_v1.vpcf']),
        # secondary bow: 51 deg, reversed colours, fainter, only from density ~0.6 up
        'sky_rainbow2_v1': rainbow_bow(51.0, 'rainbow2', 0.03, 0.32, (0.55, 1.3), 17.0),
    }


# ---------------------------------------------------------------- light shafts
SHAFT_DIR = np.array([0.32, 0.18, 1.0]) / np.linalg.norm([0.32, 0.18, 1.0])  # towards the "sun"
SHAFT_LENGTH = 0.56  # * CP3.x


def sky_lightshafts():
    population, life = 9, (16.0, 26.0)
    top = SHAFT_DIR * SHAFT_LENGTH
    return system(28,
        [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_cp(2, 0, population),
          'm_flStartTime': f_lit(0.05)},
         {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': f_cp(2, 0, population / (sum(life) / 2)),
          'm_flStartTime': f_lit(0.05)}],
        [# bottom of the beam: flat ring around the eye, a little above CP0
         {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_cp(3, 0, 0.2), 'm_fRadiusMax': f_cp(3, 0, 0.5),
          'm_vecDistanceBias': v_lit(1.0, 1.0, 0.0)},
         {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': v_cp3(0, 0, 0.02), 'm_OffsetMax': v_cp3(0, 0, 0.1)},
         init_vec(SEED_VEC, v_rand([0, 0, 0], [997, 997, 997])),
         init_float(LIFE, f_rand(*life)),
         init_float(RADIUS, f_rand(0.028 * REF, 0.06 * REF)), scale_radius_by_dome(),
         init_float(ALPHA, f_rand(0.35, 0.75)),
         init_float(TRAIL_LENGTH, f_lit(1.0))],   # trail spans 100% of pos -> attribute 17
        [LOCK, {'_class': 'C_OP_Decay'},
         *fade_in_out(0.25 * sum(life) / 2, 0.3),
         set_float(ALPHA, f_noise(0.45, 1.0, (0.05, 0.04, 0.03)), SCALE_CURRENT),      # slow breathing
         # the top end lives in attribute 17 (renderer m_nPrevPntSource): rebuilt every
         # frame from the locked bottom, so it rides CP0 too, plus a slow sway.
         set_vec(SCRATCH_VEC, v_attr(XYZ)),
         set_vec(SCRATCH_VEC, v_cp3(*top), ADD_CURRENT),
         set_vec(SCRATCH_VEC, v_components(f_noise(-0.012 * REF, 0.012 * REF, (0.03, 0.02, 0.0), 5.0),
                                           f_noise(-0.012 * REF, 0.012 * REF, (0.02, 0.03, 0.0), 9.0),
                                           f_lit(0.0)), ADD_CURRENT),
         COLOR_FROM_CP1],
        [renderer('C_OP_RenderTrails', tex('shaft'), 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
                  m_flOverbrightFactor=f_lit(1.0),
                  m_nPrevPntSource=SCRATCH_VEC,
                  m_flMinLength=0.0, m_flMaxLength=1.0e5, m_flLengthFadeInTime=0.0,
                  m_flRadiusTaper=f_lit(1.35),   # wider towards the sky end
                  m_nFeatheringMode='PARTICLE_DEPTH_FEATHERING_ON_OPTIONAL', m_flFeatheringMaxDist=f_lit(500.0))])


# ---------------------------------------------------------------- textures
def save_rgba(path, rgb, alpha):
    rgb = np.clip(rgb, 0, 1)
    alpha = np.clip(alpha, 0, 1)
    data = np.dstack([rgb, alpha[..., None]])
    Image.fromarray((data * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)


def catmull(points, n):
    pts = [points[0]] + list(points) + [points[-1]]
    out = []
    for i in range(1, len(pts) - 2):
        p0, p1, p2, p3 = map(np.array, pts[i - 1:i + 3])
        for j in range(n):
            t = j / n
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                              + (-p0 + 3 * p1 - 3 * p2 + p3) * t ** 3))
    out.append(np.array(pts[-2]))
    return out


def bird_frame(a1, a2, size=64, ss=4):
    """White bird silhouette seen from below/behind (symmetric, so it reads for any heading).
    a1 = upper wing angle, a2 = forearm angle (radians, + = up)."""
    n = size * ss
    img = Image.new('L', (n, n), 0)
    d = ImageDraw.Draw(img)
    c = n / 2
    s = n * 0.47

    def px(x, y):  # unit coords, +y up
        return (c + x * s, c + 0.08 * s - y * s)

    for side in (1, -1):
        sh = np.array([0.045, 0.0])
        el = sh + 0.42 * np.array([math.cos(a1), math.sin(a1)])
        tp = el + 0.50 * np.array([math.cos(a2), math.sin(a2)])
        spine = catmull([sh, (sh + el) / 2 + np.array([0, 0.02]), el, (el + tp) / 2, tp], 8)
        lead, trail = [], []
        for i, p in enumerate(spine):
            t = i / (len(spine) - 1)
            q = spine[min(i + 1, len(spine) - 1)] - spine[max(i - 1, 0)]
            q = q / (np.linalg.norm(q) + 1e-9)
            nrm = np.array([-q[1], q[0]])
            if nrm[1] < 0:
                nrm = -nrm
            chord = 0.18 * (1 - t) ** 0.8 + 0.016          # broad inner wing, pointed tip
            sweep = 0.05 * t * t                            # tips swept back a bit
            lead.append(p + nrm * 0.022 * (1 - t))
            trail.append(p - nrm * chord - np.array([0, sweep]))
        poly = lead + trail[::-1]
        d.polygon([px(side * p[0], p[1]) for p in poly], fill=255)
    # body, head, tail
    d.ellipse([px(-0.065, 0.06), px(0.065, -0.13)], fill=255)
    d.ellipse([px(-0.045, 0.14), px(0.045, 0.05)], fill=255)
    d.polygon([px(-0.035, -0.1), px(0.035, -0.1), px(0.075, -0.27), px(0.0, -0.23), px(-0.075, -0.27)], fill=255)
    img = img.filter(ImageFilter.GaussianBlur(ss * 0.35)).resize((size, size), Image.LANCZOS)
    alpha = np.asarray(img, dtype=np.float64) / 255.0
    return np.ones((size, size, 3)), alpha


def write_bird_sheet(out, template):
    frames = []
    for i in range(8):                       # one flap, ~2.5 Hz at 20 fps
        ph = math.tau * i / 8
        a1 = 0.55 * math.sin(ph) + 0.05
        a2 = a1 + 0.5 * math.sin(ph - 0.9)
        frames.append(bird_frame(a1, a2))
    glide = bird_frame(0.1, 0.02)            # short glide, then the loop restarts
    frames += [glide] * 4
    names = []
    for i, (rgb, alpha) in enumerate(frames):
        name = f'birds_f{i:02}'
        save_rgba(out / f'{name}.png', rgb, alpha)
        names.append(f'frame {name}.png 0.05')
    (out / 'birds.mks').write_text('sequence 0\nloop\n' + '\n'.join(names) + '\n', encoding='utf-8')
    vtex = vtex_from_template(template, f'{TEX_DIR}/birds.mks', 1024, 'DXT5')
    # Birds are drawn at ~10-40 px: mips (Box) keep the far silhouettes from sparkling.
    vtex = vtex.replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"')
    assert '"Box"' in vtex
    (out / 'birds.vtex').write_text(vtex, encoding='utf-8')


def tex_shaft(w=64, h=256):
    """U across the beam, V along it (trail renderers map V along the length): a soft
    core with a few internal rays, fading out at both ends (orientation independent)."""
    u = (np.arange(w) + 0.5) / w
    v = (np.arange(h) + 0.5) / h
    rng = np.random.default_rng(0x5AF7)
    across = np.exp(-((u - 0.5) / 0.23) ** 2) * np.clip(np.minimum(u, 1 - u) / 0.1, 0, 1)
    rays = np.ones(w) * 0.55
    for _ in range(5):
        cx, sw, a = rng.uniform(0.25, 0.75), rng.uniform(0.03, 0.07), rng.uniform(0.25, 0.5)
        rays += a * np.exp(-((u - cx) / sw) ** 2)
    across = across * rays
    across /= across.max()
    along = np.clip(v / 0.3, 0, 1) ** 1.6 * np.clip((1 - v) / 0.35, 0, 1) ** 1.3
    flicker = 1 + 0.08 * np.sin(v * math.tau * 3.0)
    alpha = np.outer(along * flicker, across)
    alpha /= alpha.max()
    return np.ones((h, w, 3)), alpha


SPECTRUM = [(0.00, (1.00, 0.16, 0.14)), (0.17, (1.00, 0.52, 0.10)), (0.33, (1.00, 0.93, 0.25)),
            (0.50, (0.30, 0.95, 0.35)), (0.67, (0.25, 0.60, 1.00)), (0.83, (0.38, 0.30, 1.00)),
            (1.00, (0.62, 0.30, 0.95))]


def tex_rainbow(reverse=False, w=128, h=16):
    """U across the band = spectrum (red outside for the primary), constant along V."""
    u = (np.arange(w) + 0.5) / w
    t = np.clip((u - 0.14) / 0.72, 0, 1)
    if reverse:
        t = 1 - t
    xs = [p for p, _ in SPECTRUM]
    rgb_row = np.stack([np.interp(t, xs, [c[i] for _, c in SPECTRUM]) for i in range(3)], axis=1)
    band = np.exp(-((u - 0.5) / 0.3) ** 4)                       # flat-topped band, soft edges
    inner = (1 - u) if reverse else u                            # faint brighter sky inside the bow
    haze = 0.18 * np.exp(-((inner - 0.92) / 0.08) ** 2)
    alpha_row = np.clip(band * 0.95 + haze, 0, 1)
    rgb_row = rgb_row * band[:, None] + np.ones(3)[None, :] * (1 - band[:, None])
    rgb = np.broadcast_to(rgb_row[None, :, :], (h, w, 3)).copy()
    alpha = np.broadcast_to(alpha_row[None, :], (h, w)).copy()
    return rgb, alpha


def vtex_from_template(template, file_name, dim, fmt):
    vtex = (template.replace('panorama/images/icons/amphs/badge-v2.png', file_name)
                    .replace('"m_nOutputMaxDimension" "int" "64"', f'"m_nOutputMaxDimension" "int" "{dim}"')
                    .replace('"m_outputFormat" "string" "RGBA8888"', f'"m_outputFormat" "string" "{fmt}"'))
    assert file_name in vtex and f'"{dim}"' in vtex and f'"{fmt}"' in vtex
    return vtex


def write_textures():
    out = CONTENT / TEX_DIR
    out.mkdir(parents=True, exist_ok=True)
    template = (ROOT / '../../assets/amphs-badge.vtex').resolve().read_text(encoding='utf-8-sig')
    write_bird_sheet(out, template)
    for name, (gen, dim) in {'shaft': (tex_shaft, 256),
                             'rainbow': (lambda: tex_rainbow(False), 128),
                             'rainbow2': (lambda: tex_rainbow(True), 128)}.items():
        rgb, alpha = gen()
        save_rgba(out / f'{name}.png', rgb, alpha)
        (out / f'{name}.vtex').write_text(vtex_from_template(template, f'{TEX_DIR}/{name}.png', dim, 'DXT5'),
                                          encoding='utf-8')


def main():
    particles = CONTENT / 'particles/embedded'
    particles.mkdir(parents=True, exist_ok=True)
    write_textures()
    systems = {'sky_birds_v1': sky_birds(), **sky_rainbow(), 'sky_lightshafts_v1': sky_lightshafts()}
    for name, data in systems.items():
        (particles / f'{name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
    print('Generated sky light layers:', ', '.join(systems))


if __name__ == '__main__':
    main()
