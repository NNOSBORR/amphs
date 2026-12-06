"""Author the "sky objects" particle layers and their procedural textures.

Separate from generate.py so the existing world effects stay byte-identical.
Outputs (under content/):
  particles/embedded/sky_{stars,meteors,aurora,aurora_band1,aurora_band2,moon,clouds,galaxy}_v1.vpcf
  materials/particles/amphs_sky_v1/sky_{star,glow,moon,aurora,galaxy}.{png,vtex}

Control point contract (shared by every layer, runtime codes against it):
  CP0 = position. Dome layers: camera eye + vertical offset, particles spawn
        around it and are position-locked to it. Object layers (moon, galaxy):
        the object's centre, particles locked to it.
  CP1 = RGB tint 0..255 (multiplies the baked natural tint; white = default).
  CP2 = x density multiplier 0..2, y simulation speed multiplier.
  CP3 = x dome radius / object distance (world units, ~3000..12000).
  CP4 = x size scale, y alpha 0..1.
"""
from pathlib import Path
import math
import numpy as np
from PIL import Image, ImageFilter
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEX_DIR = 'materials/particles/amphs_sky_v1'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
REF_RADIUS = 6000.0  # sizes below are authored for CP3.x == 6000 and scale linearly with it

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

def f_noise(lo, hi, rate, offset=0.0, attr=17, scale=1.0):
    # Noise sampled from a per-particle seed vector (field 17) with scale 1, so the
    # animation speed is the same whether the offset rate is in world or noise units
    # and it does not change while the player (and therefore CP0) moves.
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': float(scale),
            'm_vecNoiseOffsetRate': [float(x) for x in rate], 'm_flNoiseOffset': float(offset),
            'm_nNoiseInputVectorAttribute': attr}

def v_lit(x, y, z):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(x), float(y), float(z)]}

def v_rand(lo, hi):
    return {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [float(x) for x in lo], 'm_vRandomMax': [float(x) for x in hi]}

def v_components(x, y, z):
    return {'m_nType': 'PVEC_TYPE_FLOAT_COMPONENTS', 'm_FloatComponentX': x, 'm_FloatComponentY': y, 'm_FloatComponentZ': z}

# ---------------------------------------------------------------- functions
SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CURRENT = 'PARTICLE_SET_SCALE_CURRENT_VALUE'

def init_float(field, value, method=None):
    d = {'_class': 'C_INIT_InitFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method: d['m_nSetMethod'] = method
    return d

def init_vec(field, value):
    return {'_class': 'C_INIT_InitVec', 'm_InputValue': value, 'm_nOutputField': field}

def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method: d['m_nSetMethod'] = method
    return d

def init_color(lo, hi):
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(lo) + [255], 'm_ColorMax': list(hi) + [255]}

def scale_radius_by_dome():
    # radius *= CP3.x / 6000 so the angular size is independent of the dome radius.
    return init_float(3, f_cp(3, 0, 1.0 / REF_RADIUS), SCALE_INITIAL)

def sphere(rmin, rmax, flatten=1.0):
    d = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
         'm_fRadiusMin': f_cp(3, 0, rmin), 'm_fRadiusMax': f_cp(3, 0, rmax),
         'm_vecDistanceBiasAbs': [0.0, 0.0, 1.0]}  # upper hemisphere only
    if flatten != 1.0:
        d['m_vecDistanceBias'] = v_lit(1.0, 1.0, flatten)
    return d

SEED = init_vec(17, v_rand([0, 0, 0], [997, 997, 997]))  # per-particle noise seed
# CP2.y drives the simulation rate 1:1 (as generate.py), clamped to [0.05, 20] so a
# speed of 0 cannot freeze emission forever (nothing would ever spawn).
SIM_RATE = {'_class': 'C_OP_SetSimulationRate',
            'm_flSimulationScale': f_remap('PF_TYPE_CONTROL_POINT_COMPONENT', 0.05, 20.0, 0.05, 20.0,
                                           m_nControlPoint=2, m_nVectorComponent=1)}
# PositionLock fades the lock out between m_flStartTime and m_flEndTime of the
# NORMALIZED particle age (Valve vpcfs use 0..1 and 2.0 for "never"); the defaults
# are 1/1, so a particle without a lifetime initializer (default lifespan 1 s, never
# decays) was UNLOCKED one second after spawning and stayed fixed in the world
# while CP0 followed the camera -> moon/aurora/cosmic objects swam when walking.
# Fade window far past age 1 = locked for the whole life.
LOCK = {'_class': 'C_OP_PositionLock', 'm_TransformInput': {'m_nControlPoint': 0}, 'm_flJumpThreshold': 1.0e9,
        'm_flStartTime_min': 100.0, 'm_flStartTime_max': 100.0,
        'm_flEndTime_min': 101.0, 'm_flEndTime_max': 101.0}
# Single particle sitting ON CP0 (moon, galaxy disc): position written from CP0 on
# every simulation step instead of a relative lock -> rigid, no history/age/sim-rate
# dependence (XYZ and PREV_XYZ, so nothing interpolates between old and new spots).
PIN = [{'_class': 'C_OP_SetVec', 'm_nOutputField': field,
        'm_InputValue': {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': 0, 'm_vCPValueScale': [1.0, 1.0, 1.0]}}
       for field in (0, 2)]
TINT ={'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': 6,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0], 'm_nSetMethod': SCALE_INITIAL}

def fade_in_out(fade_in, fade_out_fraction):
    """Alpha = initial * ramp-in(age seconds) * ramp-out(normalized age)."""
    return [set_float(7, f_remap('PF_TYPE_PARTICLE_AGE', 0, fade_in, 0, 1), SCALE_INITIAL),
            set_float(7, f_remap('PF_TYPE_PARTICLE_AGE_NORMALIZED', 1 - fade_out_fraction, 1, 1, 0), SCALE_CURRENT)]

def rotate_z(deg_per_s):
    return {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': v_lit(0, 0, 1),
            'm_flRotRate': f_lit(deg_per_s), 'm_TransformInput': {'m_nControlPoint': 0}}

def emit_burst(count_at_1x):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_cp(2, 0, count_at_1x),
            'm_flStartTime': f_lit(0.05)}

def emit_fixed(count):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_lit(count), 'm_flStartTime': f_lit(0.05)}

def emit_rate(rate_at_1x):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': f_cp(2, 0, rate_at_1x), 'm_flStartTime': f_lit(0.05)}

def renderer(cls, texture, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD', radius=1.0, alpha=1.0, **extra):
    d = {'_class': cls,
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': f_lit(1.0),
         'm_flDiffuseAmount': f_lit(0.0),
         'm_flRadiusScale': f_cp(4, 0, radius),
         'm_flAlphaScale': f_cp(4, 1, alpha),
         'm_nFogType': 'PARTICLE_FOG_DISABLED',
         # depth test stays ON: world geometry always hides a sky layer
         'm_bDisableZBuffering': False}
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
         'm_PreEmissionOperators': [SIM_RATE],
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    if children:
        d['m_Children'] = [{'m_ChildRef': kv3.Resource(c)} for c in children]
    return d

BIG_SPRITE = {'m_flMaxSize': f_lit(1.0e4), 'm_flStartFadeSize': f_lit(1.0e4), 'm_flEndFadeSize': f_lit(1.0e4)}

def tex(name):
    return f'{TEX_DIR}/{name}.vtex'

# ---------------------------------------------------------------- layers
def sky_stars():
    population, life = 650, (40.0, 80.0)  # steady population at density 1
    return system(1500,
        [emit_burst(population), emit_rate(population / (sum(life) / 2))],
        [sphere(0.965, 1.0), SEED,
         init_float(1, f_rand(*life)),
         init_float(3, f_rand(11, 26)), scale_radius_by_dome(),
         init_float(7, f_rand(0.3, 1.0)),
         init_color((185, 205, 255), (255, 236, 205))],
        [LOCK, {'_class': 'C_OP_Decay'},
         *fade_in_out(5.0, 0.1),
         set_float(7, f_noise(0.12, 1.0, (0.55, 0.4, 0.7)), SCALE_CURRENT),          # twinkle
         set_float(3, f_noise(0.7, 1.18, (0.45, 0.6, 0.35), 41.0), SCALE_INITIAL),   # size shimmer
         TINT],
        [renderer('C_OP_RenderSprites', tex('sky_star'), m_flOverbrightFactor=f_lit(1.6))])

def sky_meteors():
    return system(24,
        [emit_rate(0.45)],
        [sphere(0.8, 0.95, 0.8),
         init_float(1, f_rand(0.7, 1.4)),
         init_float(3, f_rand(9, 15)), scale_radius_by_dome(),
         init_float(10, f_rand(0.16, 0.28)),  # trail length (seconds of travel)
         {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': f_cp(3, 0, 0.3), 'm_fSpeedMax': f_cp(3, 0, 0.55),
          'm_LocalCoordinateSystemSpeedMin': v_lit(0, 0, -320), 'm_LocalCoordinateSystemSpeedMax': v_lit(0, 0, -60)},
         init_color((190, 220, 255), (255, 248, 230))],
        [{'_class': 'C_OP_BasicMovement'}, LOCK,
         {'_class': 'C_OP_FadeAndKill', 'm_flStartFadeInTime': 0.0, 'm_flEndFadeInTime': 0.12,
          'm_flStartFadeOutTime': 0.55, 'm_flEndFadeOutTime': 1.0, 'm_flStartAlpha': 1.0, 'm_flEndAlpha': 0.0},
         TINT],
        [renderer('C_OP_RenderTrails', tex('sky_star'), m_flOverbrightFactor=f_lit(2.0),
                  m_flMinLength=0.0, m_flMaxLength=6000.0, m_flLengthFadeInTime=0.08,
                  m_flRadiusTaper=f_lit(0.35), m_flTailAlphaScale=f_lit(0.1)),
         renderer('C_OP_RenderSprites', tex('sky_star'), radius=1.7, m_flOverbrightFactor=f_lit(2.5))])

AURORA_NODES = 40

def aurora_curtain(yaw, elevation, tilt, rot, color, gate, seed, child=None):
    el = math.radians(elevation)
    ring = {'_class': 'C_INIT_RingWave', 'm_TransformInput': {'m_nControlPoint': 0},
            'm_flParticlesPerOrbit': f_lit(96), 'm_flInitialRadius': f_cp(3, 0, 0.93 * math.cos(el)),
            'm_flThickness': f_lit(0), 'm_flInitialSpeedMin': f_lit(0), 'm_flInitialSpeedMax': f_lit(0),
            'm_flYaw': f_lit(yaw), 'm_flPitch': f_lit(tilt), 'm_bEvenDistribution': True}
    # Height above CP0 scales with the dome; a smooth static wave along the curtain
    # comes from index-coherent noise (seed.x = node index * 0.11).
    lift = {'_class': 'C_INIT_PositionOffset',
            'm_OffsetMin': v_components(f_lit(0), f_lit(0), f_cp(3, 0, 0.93 * math.sin(el))),
            'm_OffsetMax': v_components(f_lit(0), f_lit(0), f_cp(3, 0, 0.93 * math.sin(el)))}
    wave = {'_class': 'C_INIT_PositionOffset',
            'm_OffsetMin': v_components(f_lit(0), f_lit(0), f_noise(-420, 420, (0, 0, 0), seed + 3.0)),
            'm_OffsetMax': v_components(f_lit(0), f_lit(0), f_noise(-420, 420, (0, 0, 0), seed + 3.0))}
    node_seed = init_vec(17, v_components({'m_nType': 'PF_TYPE_PARTICLE_NUMBER', 'm_nMapType': 'PF_MAP_TYPE_MULT',
                                           'm_flMultFactor': 0.11}, f_lit(seed), f_lit(0)))
    density = f_remap('PF_TYPE_CONTROL_POINT_COMPONENT', gate[0], gate[1], 0, 1, m_nControlPoint=2, m_nVectorComponent=0)
    nn = 'PF_TYPE_PARTICLE_NUMBER_NORMALIZED'
    return system(AURORA_NODES,
        [emit_fixed(AURORA_NODES)],
        [node_seed, ring, lift, wave,
         init_float(3, f_lit(0.11 * REF_RADIUS)), scale_radius_by_dome(),
         init_float(7, f_remap(nn, 0.0, 0.2, 0, 1)),                    # taper the curtain ends
         init_float(7, f_remap(nn, 0.8, 1.0, 1, 0), SCALE_INITIAL),
         init_color(color, color)],
        [LOCK, rotate_z(rot),
         set_float(3, f_noise(0.55, 1.3, (0.09, 0.05, 0.0), 11.0), SCALE_INITIAL),   # curtain height ripples
         set_float(7, f_noise(0.25, 1.0, (0.13, 0.07, 0.0), 23.0), SCALE_INITIAL),   # brightness waves
         set_float(7, f_remap('PF_TYPE_PARTICLE_AGE', 0, 4, 0, 1), SCALE_CURRENT),   # fade in
         set_float(7, density, SCALE_CURRENT),                                       # density gate (live)
         TINT],
        [renderer('C_OP_RenderRopes', tex('sky_aurora'), m_flOverbrightFactor=f_lit(1.6),
                  m_nMinTesselation=2, m_nMaxTesselation=6,
                  m_flTextureVWorldSize=f_lit(1400.0), m_flTextureVScrollRate=f_lit(-35.0))],
        children=child)

def sky_aurora():
    return {
        'sky_aurora_v1': aurora_curtain(200, 34, 6, 0.8, (90, 255, 160), (0.0, 0.6), 0.0,
                                        child=['particles/embedded/sky_aurora_band1_v1.vpcf',
                                               'particles/embedded/sky_aurora_band2_v1.vpcf']),
        'sky_aurora_band1_v1': aurora_curtain(230, 24, -5, 0.6, (110, 255, 215), (0.35, 1.0), 7.0),
        'sky_aurora_band2_v1': aurora_curtain(165, 46, 9, 1.0, (190, 140, 255), (1.0, 1.8), 13.0),
    }

def sky_moon():
    moon_radius = 0.07 * REF_RADIUS  # ~4 degrees, stylised big moon
    return system(1,
        [emit_fixed(1)],
        [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_lit(0)},
         init_float(3, f_lit(moon_radius)), scale_radius_by_dome(),
         init_float(4, f_lit(0)), SEED,
         init_color((255, 250, 236), (255, 250, 236))],
        [*PIN,
         set_float(7, f_remap('PF_TYPE_PARTICLE_AGE', 0, 2, 0, 1)),
         TINT],
        [renderer('C_OP_RenderSprites', tex('sky_glow'), radius=3.4, alpha=0.32, **BIG_SPRITE),
         renderer('C_OP_RenderSprites', tex('sky_glow'), radius=1.6, alpha=0.4, **BIG_SPRITE),
         renderer('C_OP_RenderSprites', tex('sky_moon'), blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA',
                  m_flOverbrightFactor=f_lit(1.35), **BIG_SPRITE)])

def sky_clouds():
    population, life = 34, (45.0, 75.0)
    return system(80,
        [emit_burst(population * 0.8), emit_rate(population / (sum(life) / 2))],
        [sphere(0.78, 0.94, 0.45), SEED,
         init_float(1, f_rand(*life)),
         init_float(3, f_rand(650, 1250)), scale_radius_by_dome(),
         init_float(4, f_rand(0, 360)),
         init_float(5, f_rand(-0.6, 0.6)),
         init_float(7, f_rand(0.22, 0.42)),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 15},
         init_color((222, 228, 240), (250, 250, 255))],
        [LOCK, rotate_z(0.7), {'_class': 'C_OP_SpinUpdate'}, {'_class': 'C_OP_Decay'},
         *fade_in_out(8.0, 0.15),
         set_float(3, f_noise(0.9, 1.12, (0.03, 0.02, 0.04)), SCALE_INITIAL),  # slow billow
         TINT],
        [renderer('C_OP_RenderSprites', 'materials/particle/smoke1/smoke1.vtex',
                  blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', m_flAnimationRate=0.0, **BIG_SPRITE)])

def sky_galaxy():
    # Sparkle points: a uniform ball around CP0 projects to a centrally concentrated
    # disc from any view direction; the spiral itself is the child disc sprite.
    return system(420,
        [emit_burst(220), emit_rate(220 / 30.0)],
        [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_cp(3, 0, 0.13)},
         SEED,
         init_float(1, f_rand(20, 40)),
         init_float(3, f_rand(14, 30)), scale_radius_by_dome(),
         init_float(7, f_rand(0.35, 1.0)),
         init_color((170, 195, 255), (255, 225, 245))],
        [LOCK, {'_class': 'C_OP_Decay'},
         *fade_in_out(3.0, 0.15),
         set_float(7, f_noise(0.1, 1.0, (0.6, 0.45, 0.5)), SCALE_CURRENT),
         TINT],
        [renderer('C_OP_RenderSprites', tex('sky_star'), m_flOverbrightFactor=f_lit(1.5))],
        children=['particles/embedded/sky_galaxy_disc_v1.vpcf'])


def sky_galaxy_disc():
    # One screen-facing spiral sprite (procedural texture) slowly rolling, with a core glow.
    return system(1,
        [emit_fixed(1)],
        [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_lit(0)},
         SEED,
         init_float(3, f_lit(0.16 * REF_RADIUS)), scale_radius_by_dome(),
         init_float(4, f_rand(0, 360)),
         init_color((255, 245, 240), (255, 245, 240))],
        [*PIN,
         {'_class': 'C_OP_Spin', 'm_nSpinRateDegrees': 2, 'm_nSpinRateMinDegrees': 2},
         set_float(7, f_remap('PF_TYPE_PARTICLE_AGE', 0, 3, 0, 1)),
         set_float(7, f_noise(0.8, 1.0, (0.08, 0.05, 0.0)), SCALE_CURRENT),  # slow breathing
         TINT],
        [renderer('C_OP_RenderSprites', tex('sky_glow'), radius=0.45, alpha=0.55, **BIG_SPRITE),
         renderer('C_OP_RenderSprites', tex('sky_galaxy'), m_flOverbrightFactor=f_lit(1.4), **BIG_SPRITE)])

# ---------------------------------------------------------------- textures
RNG = np.random.default_rng(0x5C7)

def grid(n):
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    x = (x + 0.5) / n * 2 - 1
    y = (y + 0.5) / n * 2 - 1
    return x, y

def fbm(n, octaves, base=4, persistence=0.5, seed=0):
    rng = np.random.default_rng(seed)
    out = np.zeros((n, n))
    amp, total = 1.0, 0.0
    for o in range(octaves):
        cells = base * 2 ** o
        noise = rng.random((cells, cells)).astype(np.float32)
        img = Image.fromarray((noise * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC)
        out += amp * (np.asarray(img, dtype=np.float64) / 255.0)
        total += amp
        amp *= persistence
    return out / total

def save_rgba(path, rgb, alpha):
    rgb = np.clip(rgb, 0, 1)
    alpha = np.clip(alpha, 0, 1)
    data = np.dstack([rgb, alpha[..., None]]) if rgb.ndim == 3 else np.dstack([rgb, rgb, rgb, alpha])
    Image.fromarray((data * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)

def tex_star(n=64):
    x, y = grid(n)
    r = np.hypot(x, y)
    core = np.exp(-(r / 0.16) ** 2)
    halo = 0.25 * np.exp(-(r / 0.4) ** 2)
    glint = 0.2 * (np.exp(-(y / 0.035) ** 2) + np.exp(-(x / 0.035) ** 2)) * np.exp(-r / 0.22)
    alpha = (core + halo + glint) * np.clip((1 - r) / 0.15, 0, 1)
    return np.ones((n, n, 3)), alpha

def tex_glow(n=128):
    x, y = grid(n)
    r = np.hypot(x, y)
    alpha = (0.8 * np.exp(-(r / 0.32) ** 2) + 0.2 * np.exp(-(r / 0.65) ** 2)) * np.clip((1 - r) / 0.25, 0, 1)
    return np.ones((n, n, 3)), alpha

def tex_moon(n=256):
    x, y = grid(n)
    disc_r = 0.94
    u, v = x / disc_r, y / disc_r
    rho = np.hypot(u, v)
    inside = rho < 1
    mu = np.sqrt(np.clip(1 - rho ** 2, 0, 1))
    # height field: craters with bowl + raised rim, power-law sizes
    h = np.zeros((n, n))
    for _ in range(55):
        cr = 0.02 + 0.16 * RNG.random() ** 3.5
        a, d = RNG.random() * math.tau, math.sqrt(RNG.random()) * 0.98
        cx, cy = d * math.cos(a), d * math.sin(a)
        dist = np.hypot(u - cx, v - cy) / cr
        bowl = np.where(dist < 1, -(1 - dist ** 2), 0.0)
        rim = 0.25 * np.exp(-((dist - 1.0) / 0.2) ** 2)
        h += (bowl + rim) * cr * 0.35
    h += (fbm(n, 5, 6, 0.55, seed=11) - 0.5) * 0.04
    gy, gx = np.gradient(h, 2.0 / n)
    # sphere normal perturbed by the height field, light mostly frontal from upper-left
    nx, ny, nz = u - gx * 0.6, v - gy * 0.6, mu + 1e-3
    norm = np.sqrt(nx ** 2 + ny ** 2 + nz ** 2)
    light = np.array([-0.35, -0.3, 0.89]); light /= np.linalg.norm(light)
    lambert = np.clip((nx * light[0] + ny * light[1] + nz * light[2]) / norm, 0, 1)
    maria = fbm(n, 4, 3, 0.5, seed=5)
    maria = np.clip((maria - 0.46) * 2.6, 0, 1)
    albedo = 0.9 - 0.4 * maria + (fbm(n, 6, 8, 0.6, seed=9) - 0.5) * 0.12
    shade = albedo * (0.5 + 0.55 * lambert) * (0.72 + 0.28 * mu ** 0.5)
    rgb = np.dstack([shade * 1.0, shade * 0.975, shade * 0.93])
    edge = np.clip((1 - rho) * n * disc_r / 2.5, 0, 1)
    alpha = np.where(inside, edge, 0.0)
    return rgb, alpha

def tex_aurora(w=128, h=256):
    u = (np.arange(w) + 0.5) / w           # across the curtain (rope width)
    v = (np.arange(h) + 0.5) / h           # along the curtain (tiles)
    # tileable vertical rays along v
    rays = np.zeros(h)
    for k in range(5, 61):
        rays += RNG.normal() / k ** 0.6 * np.sin(math.tau * k * v + RNG.random() * math.tau)
    rays = (rays - rays.min()) / (rays.max() - rays.min())
    rays = 0.35 + 0.65 * rays ** 1.4
    across = np.exp(-((u - 0.5) / 0.2) ** 2) * np.clip(np.minimum(u, 1 - u) / 0.12, 0, 1)
    core = np.exp(-((u - 0.5) / 0.07) ** 2)
    alpha = np.outer(rays, across) * (0.65 + 0.35 * np.outer(np.ones(h), core))
    green = np.array([0.42, 1.0, 0.62]); violet = np.array([0.78, 0.45, 1.0])
    t = np.clip(np.abs(u - 0.5) / 0.45, 0, 1) ** 1.5
    row = green[None, :] * (1 - t[:, None]) + violet[None, :] * t[:, None]
    rgb = np.broadcast_to(row[None, :, :], (h, w, 3)).copy()
    return rgb, alpha

def tex_galaxy(n=256):
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    theta = np.arctan2(y, x)
    pitch = math.radians(16)
    arm_phase = np.log(r / 0.05) / math.tan(pitch)
    clump = fbm(n, 6, 6, 0.55, seed=21)
    arms = np.zeros((n, n))
    for k in range(2):
        d = np.angle(np.exp(1j * (theta - arm_phase + k * math.pi)))
        width = 0.5 + 0.35 * r
        arms += np.exp(-(d / width) ** 2)
    arms *= np.clip((r - 0.06) / 0.15, 0, 1) * np.clip((0.95 - r) / 0.35, 0, 1)
    arms *= 0.45 + 0.9 * clump
    dust = np.clip(1 - 0.55 * np.exp(-((np.angle(np.exp(1j * (theta - arm_phase + 0.45))) ) / 0.18) ** 2)
                   * np.clip((r - 0.1) / 0.2, 0, 1) * np.clip((0.8 - r) / 0.3, 0, 1), 0, 1)
    bulge = 1.1 * np.exp(-(r / 0.09) ** 2) + 0.35 * np.exp(-(r / 0.28) ** 2)
    stars = np.zeros((n, n))
    for _ in range(900):
        a, d = RNG.random() * math.tau, RNG.random() ** 0.7 * 0.9
        px, py = int((d * math.cos(a) + 1) / 2 * n), int((d * math.sin(a) + 1) / 2 * n)
        stars[py % n, px % n] += RNG.random() ** 2 * 1.2
    stars = np.asarray(Image.fromarray((np.clip(stars, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.6)), dtype=np.float64) / 255 * 2.2
    stars *= np.clip(arms * 1.4 + 0.15, 0, 1)
    knots = np.clip((clump - 0.62) * 6, 0, 1) * arms
    haze = 0.22 * np.exp(-(r / 0.45) ** 2)
    lum = (arms * 0.55 * dust + bulge + haze + stars + 0.35 * knots) * np.clip((1 - r) / 0.2, 0, 1)
    core_c = np.array([1.0, 0.86, 0.66]); arm_c = np.array([0.62, 0.74, 1.0]); knot_c = np.array([1.0, 0.5, 0.78])
    wb = np.clip(bulge / (bulge + arms * 0.6 + 1e-4), 0, 1)
    rgb = core_c * wb[..., None] + arm_c * (1 - wb[..., None])
    kw = np.clip(knots * 1.5, 0, 0.7)[..., None]
    rgb = rgb * (1 - kw) + knot_c * kw
    peak = np.max(rgb, axis=2, keepdims=True)
    rgb = rgb / np.maximum(peak, 1e-4)
    alpha = np.clip(lum, 0, 1)
    return rgb, alpha

TEXTURES = {  # name: (generator, max dimension, output format)
    'sky_star': (tex_star, 64, 'RGBA8888'),
    'sky_glow': (tex_glow, 128, 'DXT5'),
    'sky_moon': (tex_moon, 256, 'DXT5'),
    'sky_aurora': (tex_aurora, 256, 'DXT5'),
    'sky_galaxy': (tex_galaxy, 256, 'DXT5'),
}

def write_textures():
    out = CONTENT / TEX_DIR
    out.mkdir(parents=True, exist_ok=True)
    template = (ROOT / '../../assets/amphs-badge.vtex').resolve().read_text(encoding='utf-8-sig')
    for name, (gen, dim, fmt) in TEXTURES.items():
        rgb, alpha = gen()
        save_rgba(out / f'{name}.png', rgb, alpha)
        vtex = (template.replace('panorama/images/icons/amphs/badge-v2.png', f'{TEX_DIR}/{name}.png')
                        .replace('"m_nOutputMaxDimension" "int" "64"', f'"m_nOutputMaxDimension" "int" "{dim}"')
                        .replace('"m_outputFormat" "string" "RGBA8888"', f'"m_outputFormat" "string" "{fmt}"')
                        .replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"'))  # full mip chain
        assert f'{TEX_DIR}/{name}.png' in vtex and f'"{dim}"' in vtex and f'"{fmt}"' in vtex and '"Box"' in vtex
        (out / f'{name}.vtex').write_text(vtex, encoding='utf-8')

def main():
    particles = CONTENT / 'particles/embedded'
    particles.mkdir(parents=True, exist_ok=True)
    write_textures()
    systems = {'sky_stars_v1': sky_stars(), 'sky_meteors_v1': sky_meteors(), **sky_aurora(),
               'sky_moon_v1': sky_moon(), 'sky_clouds_v1': sky_clouds(),
               'sky_galaxy_v1': sky_galaxy(), 'sky_galaxy_disc_v1': sky_galaxy_disc()}
    for name, data in systems.items():
        (particles / f'{name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
    print('Generated sky layers:', ', '.join(systems))

if __name__ == '__main__':
    main()
