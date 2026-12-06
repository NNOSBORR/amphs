"""Author the cosmic "sky objects" layers (black hole, ringed planet, eclipse).

Own pipeline, separate from tools/worldfx (whose sky layers are built by another
generator). Outputs under content/:
  particles/embedded/sky_blackhole_v1.vpcf        (+ _debris_v1 child)
  particles/embedded/sky_planet_v1.vpcf           (+ sky_planet_shimmer_v1 child)
  particles/embedded/sky_eclipse_v1.vpcf          (+ _corona_v1, _rays_v1 children)
  materials/particles/amphs_skyfx_cosmic/*.{png,vtex,mks}

Control point contract (same as every sky layer, see sky_objects_types.hpp):
  CP0 = object centre (eye + direction * distance); particles are locked to it.
  CP1 = RGB tint 0..255 (multiplies the baked colours).
  CP2 = x density 0..2, y simulation speed multiplier (C_OP_SetSimulationRate).
  CP3 = x object distance in world units (sizes scale with it -> constant angle).
  CP4 = x size scale, y alpha 0..1.

Draw order: renderers of ONE system draw in list order, so anything that must
cover something else (black hole shadow, planet disc, eclipse moon) lives in the
parent next to what it covers. Child systems only hold additive layers whose
textures are empty where the parent's opaque disc sits, so their order against
the parent does not matter.
"""
from pathlib import Path
import math
import numpy as np
from PIL import Image
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEX_DIR = 'materials/particles/amphs_skyfx_cosmic'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
REF_RADIUS = 6000.0  # sizes are authored for CP3.x == 6000 and scale linearly with it
EMB = 'particles/embedded'

# ---------------------------------------------------------------- particle inputs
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
    return {'m_nType': 'PF_TYPE_PARTICLE_NUMBER', 'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}

def f_by_number(v0, v1):
    """Particle 0 -> v0, particle 1 -> v1 (clamped)."""
    return f_remap('PF_TYPE_PARTICLE_NUMBER', 0, 1, v0, v1)

def f_noise(lo, hi, rate, offset=0.0, attr=17):
    # Per-particle seed vector (field 17) as noise input: speed independent of CP0 motion.
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': 1.0,
            'm_vecNoiseOffsetRate': [float(x) for x in rate], 'm_flNoiseOffset': float(offset),
            'm_nNoiseInputVectorAttribute': attr}

def v_lit(x, y, z):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(x), float(y), float(z)]}

def v_rand(lo, hi):
    return {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [float(x) for x in lo], 'm_vRandomMax': [float(x) for x in hi]}

# ---------------------------------------------------------------- functions
SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CURRENT = 'PARTICLE_SET_SCALE_CURRENT_VALUE'
F_RADIUS, F_ROLL, F_ROLL_SPEED, F_TINT, F_ALPHA, F_SEQUENCE, F_SEED = 3, 4, 5, 6, 7, 9, 17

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

def init_color(lo, hi=None):
    hi = hi or lo
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(lo) + [255], 'm_ColorMax': list(hi) + [255]}

def scale_radius_by_distance():
    # radius *= CP3.x / 6000 -> the angular size does not depend on the distance slider.
    return init_float(F_RADIUS, f_cp(3, 0, 1.0 / REF_RADIUS), SCALE_INITIAL)

AT_CP0 = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_lit(0), 'm_fRadiusMax': f_lit(0)}
SEED = init_vec(F_SEED, v_rand([0, 0, 0], [997, 997, 997]))
SIM_RATE = {'_class': 'C_OP_SetSimulationRate',
            'm_flSimulationScale': {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': 2, 'm_nVectorComponent': 1}}
# PositionLock fades the lock out between m_flStartTime and m_flEndTime of the
# NORMALIZED particle age (Valve vpcfs use 0..1 and 2.0 for "never"); the defaults
# are 1/1, so a particle without a lifetime initializer (default lifespan 1 s, never
# decays) was UNLOCKED one second after spawning and stayed fixed in the world
# while CP0 followed the camera -> moon/aurora/cosmic objects swam when walking.
# Fade window far past age 1 = locked for the whole life.
LOCK = {'_class': 'C_OP_PositionLock', 'm_TransformInput': {'m_nControlPoint': 0}, 'm_flJumpThreshold': 1.0e9,
        'm_flStartTime_min': 100.0, 'm_flStartTime_max': 100.0,
        'm_flEndTime_min': 101.0, 'm_flEndTime_max': 101.0}
# One particle ON CP0 (every parent + planet shimmer / eclipse corona / rays): the
# position is rewritten from CP0 each simulation step (XYZ + PREV_XYZ) -> rigid,
# independent of the lock's age fade, CP history and the CP2.y simulation rate.
PIN = [{'_class': 'C_OP_SetVec', 'm_nOutputField': field,
        'm_InputValue': {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': 0, 'm_vCPValueScale': [1.0, 1.0, 1.0]}}
       for field in (0, 2)]
TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': F_TINT,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0], 'm_nSetMethod': SCALE_INITIAL}
SPIN = {'_class': 'C_OP_SpinUpdate'}  # roll += roll speed (field 5, rad/s) * dt

def fade_in(seconds):
    # First alpha op of the frame: rewrites from the initial value (never compounds).
    return set_float(F_ALPHA, f_remap('PF_TYPE_PARTICLE_AGE', 0, seconds, 0, 1), SCALE_INITIAL)

def fade_in_out(seconds_in, fraction_out):
    return [fade_in(seconds_in),
            set_float(F_ALPHA, f_remap('PF_TYPE_PARTICLE_AGE_NORMALIZED', 1 - fraction_out, 1, 1, 0), SCALE_CURRENT)]

def rotate_z(deg_per_s):
    return {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': v_lit(0, 0, 1),
            'm_flRotRate': f_lit(deg_per_s), 'm_TransformInput': {'m_nControlPoint': 0}}

def emit_fixed(count):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_lit(count), 'm_flStartTime': f_lit(0.05)}

def emit_burst(count_at_1x):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': f_cp(2, 0, count_at_1x),
            'm_flStartTime': f_lit(0.05)}

def emit_rate(rate_at_1x):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': f_cp(2, 0, rate_at_1x), 'm_flStartTime': f_lit(0.05)}

BIG = {'m_flMaxSize': f_lit(1.0e4), 'm_flStartFadeSize': f_lit(1.0e4), 'm_flEndFadeSize': f_lit(1.0e4)}

def renderer(texture, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD', radius=1.0, alpha=1.0, overbright=1.0, **extra):
    d = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(tex(texture))}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': f_lit(1.0),
         'm_flDiffuseAmount': f_lit(0.0),
         'm_flOverbrightFactor': f_lit(overbright),
         'm_flRadiusScale': f_cp(4, 0, radius),
         'm_flAlphaScale': f_cp(4, 1, alpha),
         'm_flAnimationRate': 0.0,
         'm_nFogType': 'PARTICLE_FOG_DISABLED',
         # depth test stays ON: world geometry always hides a sky layer
         'm_bDisableZBuffering': False}
    d.update(BIG)
    d.update(extra)
    return d

def refract_renderer(texture, amount_per_density, radius=1.0):
    # Same renderer setup as Valve's heat distortion (explosion_smokegrenade_refract:
    # C_OP_RenderSprites + m_bRefract + a tangent-space normal map), but depth tested
    # (Valve disables Z there) so world geometry still hides the sky object.
    d = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(tex(texture))}],
         'm_bRefract': True,
         'm_flRefractAmount': f_cp(2, 0, amount_per_density),  # density slider = lens strength
         'm_nRefractBlurRadius': 0,
         'm_nRefractBlurType': 'BLURFILTER_BOX',
         'm_bGammaCorrectVertexColors': False,
         'm_flRadiusScale': f_cp(4, 0, radius),
         'm_flAlphaScale': f_cp(4, 1, 1.0),
         'm_flAnimationRate': 0.0,
         'm_nFogType': 'PARTICLE_FOG_DISABLED',
         # depth test stays ON: world geometry always hides a sky layer
         'm_bDisableZBuffering': False}
    d.update(BIG)
    return d

def system(max_particles, emitters, initializers, operators, renderers, children=None, sort=False):
    d = {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
         'm_nMaxParticles': max_particles,
         'm_BoundingBoxMin': [-16384.0, -16384.0, -16384.0],
         'm_BoundingBoxMax': [16384.0, 16384.0, 16384.0],
         'm_bInfiniteBounds': True,
         'm_flMaxDrawDistance': 200000.0,
         'm_flNoDrawTimeToGoToSleep': 1.0e6,
         'm_bShouldSort': sort,
         'm_PreEmissionOperators': [SIM_RATE],
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    if children:
        d['m_Children'] = [{'m_ChildRef': kv3.Resource(f'{EMB}/{c}.vpcf')} for c in children]
    return d

def tex(name):
    return f'{TEX_DIR}/{name}.vtex'

# ---------------------------------------------------------------- geometry (fractions of the quad radius)
BH_QUAD = 0.15 * REF_RADIUS      # black hole: lens / glow / ring quad radius (~8.5 deg)
BH_SHADOW = 0.22                 # shadow radius as a fraction of BH_QUAD
BH_DISK_QUAD = 1.25              # accretion disk quad relative to BH_QUAD
BH_DISK_IN = 0.30                # accretion disk inner edge (fraction of its own quad)
PL_QUAD = 0.13 * REF_RADIUS      # planet + rings quad radius
PL_R = 0.40                      # planet radius as a fraction of PL_QUAD
EC_QUAD = 0.16 * REF_RADIUS      # eclipse quad radius
EC_DISC = 0.25                   # moon disc radius as a fraction of EC_QUAD
EC_RAYS = 1.6                    # rays quad relative to EC_QUAD
DISC_TEX_R = 0.92                # radius of the opaque disc inside cosmic_disc

# ---------------------------------------------------------------- black hole
def sky_blackhole():
    # One particle, five renderers in draw order. The flat accretion disk is a
    # world-Z-aligned renderer of the SAME particle, drawn before the shadow, so the
    # shadow always hides the part of the disk that passes behind/through it and
    # the lensed ring is drawn on top. Its ellipse opens with the elevation slider
    # (we look up at a horizontal disk) and it turns with the particle's roll.
    return system(1,
        [emit_fixed(1)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(BH_QUAD)), scale_radius_by_distance(),
         init_float(F_ROLL, f_lit(0)),
         init_float(F_ROLL_SPEED, f_lit(0.16)),       # disk + lensed ring turn ~9 deg/s at speed 1
         init_color((255, 255, 255))],
        [*PIN, SPIN, fade_in(3.0),
         set_float(F_ALPHA, f_noise(0.85, 1.0, (0.12, 0.08, 0.0)), SCALE_CURRENT),  # accretion flicker
         TINT],
        [refract_renderer('bh_lens', -0.35),          # gravitational lens: bends the sky behind it
         renderer('cosmic_glow', alpha=0.22),
         renderer('bh_disk', radius=BH_DISK_QUAD, overbright=1.7,
                  m_nOrientationType='PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'),
         renderer('cosmic_disc', blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', radius=BH_SHADOW / DISC_TEX_R),
         renderer('bh_ring', overbright=2.0)],
        children=['sky_blackhole_debris_v1'])

def sky_blackhole_debris():
    population, life = 46, (6.0, 13.0)
    return system(110,
        [emit_burst(population), emit_rate(population / (sum(life) / 2))],
        [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
          'm_fRadiusMin': f_cp(3, 0, BH_QUAD * 0.36 / REF_RADIUS),
          'm_fRadiusMax': f_cp(3, 0, BH_QUAD * 0.95 / REF_RADIUS),
          'm_vecDistanceBias': [1.0, 1.0, 0.03]},     # flattened into the disk plane
         SEED,
         init_float(1, f_rand(*life)),
         init_float(F_RADIUS, f_rand(14, 42)), scale_radius_by_distance(),
         init_float(F_ALPHA, f_rand(0.35, 1.0)),
         init_color((255, 196, 140), (255, 246, 228))],
        [LOCK, rotate_z(11.0), {'_class': 'C_OP_Decay'},
         *fade_in_out(1.5, 0.3),
         set_float(F_ALPHA, f_noise(0.3, 1.0, (0.9, 0.6, 0.7)), SCALE_CURRENT),   # twinkle
         TINT],
        [renderer('cosmic_dot', overbright=2.0)])

# ---------------------------------------------------------------- ringed planet
def sky_planet():
    return system(1,
        [emit_fixed(1)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(PL_QUAD)), scale_radius_by_distance(),
         init_float(F_ROLL, f_lit(0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(3.0), TINT],
        [renderer('cosmic_glow', radius=PL_R * 1.75, alpha=0.22),          # atmosphere halo
         renderer('planet', blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', overbright=1.15)],
        children=['sky_planet_shimmer_v1'])

def sky_planet_shimmer():
    # Two sparkle variants (sheet sequences 0/1) cross-fading -> the ring glitters slowly.
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(PL_QUAD)), scale_radius_by_distance(),
         init_float(F_ROLL, f_lit(0)),
         init_float(F_SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(4.0),
         set_float(F_ALPHA, f_noise(0.0, 1.0, (0.07, 0.05, 0.0)), SCALE_CURRENT),
         set_float(F_ALPHA, f_cp(2, 0, 1.0), SCALE_CURRENT),                      # density slider = brightness
         TINT],
        [renderer('planet_sparkle', overbright=1.6, alpha=0.8)])

# ---------------------------------------------------------------- eclipse
def sky_eclipse():
    return system(1,
        [emit_fixed(1)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(EC_QUAD)), scale_radius_by_distance(),
         init_float(F_ROLL, f_lit(0)),
         init_color((255, 255, 255))],
        [*PIN, fade_in(3.0), TINT],
        [renderer('cosmic_glow', radius=1.5, alpha=0.32),                    # sky brightening
         renderer('cosmic_disc', blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', radius=EC_DISC / DISC_TEX_R),
         renderer('eclipse_ring', overbright=2.4)],                         # chromosphere, prominences, bead
        children=['sky_eclipse_corona_v1', 'sky_eclipse_rays_v1'])

def sky_eclipse_corona():
    # Two corona variants (sheet sequences 0/1), slow opposite drift, breathing.
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(EC_QUAD)), scale_radius_by_distance(),
         init_float(F_ROLL, f_by_number(0.0, 0.6)),
         init_float(F_ROLL_SPEED, f_by_number(0.012, -0.009)),
         init_float(F_SEQUENCE, f_number(1.0)),
         init_color((255, 255, 255))],
        [*PIN, SPIN, fade_in(3.0),
         set_float(F_ALPHA, f_noise(0.35, 1.0, (0.11, 0.07, 0.0)), SCALE_CURRENT),
         set_float(F_ALPHA, f_cp(2, 0, 1.0), SCALE_CURRENT),                      # density slider = brightness
         # pulse only outward: the corona never creeps inside the moon disc
         set_float(F_RADIUS, f_noise(1.0, 1.06, (0.09, 0.05, 0.0), 31.0), SCALE_INITIAL),
         TINT],
        [renderer('eclipse_corona', overbright=1.3, alpha=0.85)])

def sky_eclipse_rays():
    return system(2,
        [emit_fixed(2)],
        [AT_CP0, SEED,
         init_float(F_RADIUS, f_lit(EC_QUAD * EC_RAYS)), scale_radius_by_distance(),
         init_float(F_ROLL, f_by_number(0.0, 0.41)),
         init_float(F_ROLL_SPEED, f_by_number(0.006, -0.005)),
         init_color((255, 255, 255))],
        [*PIN, SPIN, fade_in(4.0),
         set_float(F_ALPHA, f_noise(0.15, 0.85, (0.16, 0.1, 0.0)), SCALE_CURRENT),
         set_float(F_ALPHA, f_cp(2, 0, 1.0), SCALE_CURRENT),                      # density slider = brightness
         set_float(F_RADIUS, f_noise(1.0, 1.08, (0.12, 0.08, 0.0), 17.0), SCALE_INITIAL),
         TINT],
        [renderer('eclipse_rays', overbright=1.4, alpha=0.6)])

# ---------------------------------------------------------------- texture helpers
RNG = np.random.default_rng(0xC05C)

def grid(n):
    # x right, y DOWN (image rows), both -1..1 at the texel edges
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    return (x + 0.5) / n * 2 - 1, (y + 0.5) / n * 2 - 1

def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)

def fbm(n, octaves, base=4, persistence=0.5, seed=0):
    rng = np.random.default_rng(seed)
    out = np.zeros((n, n))
    amp = total = 0.0
    amp = 1.0
    for o in range(octaves):
        cells = base * 2 ** o
        noise = rng.random((cells, cells)).astype(np.float32)
        img = Image.fromarray((noise * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC)
        out += amp * (np.asarray(img, dtype=np.float64) / 255.0)
        total += amp
        amp *= persistence
    return out / total

def angular_noise(theta, kmin, kmax, seed, falloff=0.8):
    """Periodic noise in theta, normalised to 0..1."""
    rng = np.random.default_rng(seed)
    out = np.zeros_like(theta)
    for k in range(kmin, kmax + 1):
        out += rng.normal() / k ** falloff * np.sin(k * theta + rng.random() * math.tau)
    return (out - out.min()) / (out.max() - out.min() + 1e-9)

def wrap(a):
    return np.angle(np.exp(1j * a))

def finish(rgb, lum):
    """Additive textures: colour normalised to its peak channel, brightness in alpha."""
    rgb = np.broadcast_to(rgb, lum.shape + (3,)) if np.ndim(rgb) == 1 else rgb
    peak = np.max(rgb, axis=2, keepdims=True)
    return rgb / np.maximum(peak, 1e-4), np.clip(lum, 0, 1)

def lerp_color(c0, c1, t):
    c0, c1 = np.array(c0, float), np.array(c1, float)
    return c0 + (c1 - c0) * np.clip(t, 0, 1)[..., None]

# ---------------------------------------------------------------- shared textures
def tex_glow(n=128):
    x, y = grid(n)
    r = np.hypot(x, y)
    lum = (0.7 * np.exp(-(r / 0.3) ** 2) + 0.3 * np.exp(-(r / 0.62) ** 2)) * smoothstep(1.0, 0.75, r)
    return finish(np.array([1.0, 1.0, 1.0]), lum)

def tex_dot(n=64):
    x, y = grid(n)
    r = np.hypot(x, y)
    lum = (np.exp(-(r / 0.12) ** 2) + 0.3 * np.exp(-(r / 0.38) ** 2)) * smoothstep(1.0, 0.8, r)
    return finish(np.array([1.0, 1.0, 1.0]), lum)

def tex_disc(n=128):
    # Opaque black disc of radius DISC_TEX_R with a ~2 px soft edge (alpha blended).
    x, y = grid(n)
    r = np.hypot(x, y)
    alpha = smoothstep(DISC_TEX_R + 0.03, DISC_TEX_R - 0.03, r)
    return np.zeros((n, n, 3)), alpha

# ---------------------------------------------------------------- black hole textures
def tex_bh_lens(n=128):
    # Tangent-space normal map read by the refract renderer. Encoding verified on
    # Valve's warp5_explosion: R = +x (right), G = +y (DOWN, image rows), B = z,
    # alpha = strength mask. Normals point radially outward, strongest just
    # outside the shadow and fading to flat at the quad edge (no seam).
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    m = np.clip(0.95 * (BH_SHADOW + 0.02) / np.maximum(r, BH_SHADOW), 0, 0.95)
    m *= smoothstep(0.0, BH_SHADOW, r) * smoothstep(1.0, 0.45, r)
    nx, ny = x / r * m, y / r * m
    nz = np.sqrt(np.clip(1 - nx ** 2 - ny ** 2, 0, 1))
    rgb = np.dstack([nx * 0.5 + 0.5, ny * 0.5 + 0.5, nz * 0.5 + 0.5])
    alpha = np.clip(m / 0.6, 0, 1) * smoothstep(1.0, 0.8, r)
    return rgb, alpha

def tex_bh_ring(n=256):
    # Photon ring + the lensed image of the disk wrapped around the shadow, with
    # log-spiral streaks (visible when the particle rolls) and mild Doppler asymmetry.
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    s0 = BH_SHADOW
    photon = np.exp(-((r - (s0 + 0.012)) / 0.007) ** 2)
    spiral = th + 3.2 * np.log(r / s0)
    streak = 0.55 * angular_noise(spiral, 5, 42, 3) + 0.45 * angular_noise(spiral * 1.0 + 0.7, 9, 60, 4, 0.6)
    streak = streak ** 1.6
    lensed = smoothstep(s0 + 0.004, s0 + 0.02, r) * np.exp(-(r - s0) / 0.085)
    lensed *= 0.35 + 0.95 * streak
    doppler = 1.0 + 0.3 * np.cos(th + 0.4)
    haze = 0.14 * smoothstep(s0, s0 + 0.03, r) * np.exp(-(r - s0) / 0.3)
    lum = (1.0 * photon + 0.95 * lensed * doppler + haze) * smoothstep(1.0, 0.82, r)
    lum *= smoothstep(s0 - 0.01, s0 + 0.004, r)
    rgb = lerp_color((1.0, 1.0, 1.0), (1.0, 0.86, 0.72), (r - s0) / 0.25)
    return finish(rgb, lum)

def tex_bh_disk(n=256):
    # Face-on accretion disk (laid flat in the world): hot inner edge, spiral
    # streaks, fine ringlets, soft outer fade.
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    rin = BH_DISK_IN
    base = (rin / np.maximum(r, rin)) ** 1.7
    edge = smoothstep(rin - 0.015, rin + 0.02, r) * smoothstep(1.0, 0.62, r)
    spiral = th + 2.4 * np.log(r / rin)
    streak = 0.6 * angular_noise(spiral, 3, 34, 11) + 0.4 * angular_noise(spiral + 1.3, 8, 70, 12, 0.6)
    ringlets = 0.82 + 0.18 * np.sin(r * 140.0 + 2.0 * angular_noise(th, 2, 6, 13))
    clumps = 0.75 + 0.5 * fbm(n, 5, 6, 0.55, seed=14)
    lum = base * edge * (0.4 + 0.9 * streak ** 1.3) * ringlets * clumps
    lum += 0.9 * np.exp(-((r - rin - 0.012) / 0.012) ** 2)   # bright inner rim
    lum = lum * smoothstep(rin - 0.02, rin + 0.005, r)
    rgb = lerp_color((1.0, 1.0, 1.0), (1.0, 0.8, 0.6), (r - rin) / 0.55)
    return finish(rgb, lum * 1.1)

# ---------------------------------------------------------------- planet textures
PL_RING_IN, PL_RING_OUT = 1.28, 2.32       # ring radii in planet radii
PL_TILT = math.radians(16.0)               # ring opening (minor/major ~ sin)
PL_ROLL = math.radians(-14.0)              # screen roll of the ring/axis

def ring_profile(rr, seed=21):
    """Ring opacity vs radius (planet radii): C, B, Cassini division, A, Encke gap, fine ringlets."""
    rng = np.random.default_rng(seed)
    t = (rr - PL_RING_IN) / (PL_RING_OUT - PL_RING_IN)
    op = np.where(t < 0.18, 0.25 + 0.3 * t / 0.18,                    # faint C ring
         np.where(t < 0.58, 0.85,                                   # dense B ring
         np.where(t < 0.64, 0.08,                                   # Cassini division
                  0.62)))                                           # A ring
    op = op * (1 - 0.85 * np.exp(-((t - 0.88) / 0.008) ** 2))       # Encke gap
    fine = np.zeros_like(t)
    for k in range(6, 70, 3):
        fine += rng.normal() / k ** 0.5 * np.sin(t * k * 2.3 + rng.random() * math.tau)
    fine = (fine - fine.min()) / (fine.max() - fine.min() + 1e-9)
    op = op * (0.72 + 0.4 * fine)
    op *= smoothstep(0.0, 0.02, t) * smoothstep(1.0, 0.97, t)
    return np.clip(op, 0, 1)

def planet_layers(n):
    """Return (planet rgba, ring-front rgba, ring-back rgba, ring visibility) for the composite."""
    x, y = grid(n)
    X, Y = x / PL_R, -y / PL_R                    # planet radii, Y up
    # ring/axis normal: tilted toward the viewer by PL_TILT, rolled by PL_ROLL
    nrm = np.array([-math.sin(PL_ROLL) * math.cos(PL_TILT), math.cos(PL_ROLL) * math.cos(PL_TILT), math.sin(PL_TILT)])
    light = np.array([-0.55, 0.35, 0.76]); light /= np.linalg.norm(light)

    rho2 = X ** 2 + Y ** 2
    on_planet = rho2 < 1.0
    Z = np.sqrt(np.clip(1 - rho2, 0, 1))
    # planet shading
    dot_n = X * nrm[0] + Y * nrm[1] + Z * nrm[2]                 # sin(latitude)
    lat = np.arcsin(np.clip(dot_n, -1, 1))
    # longitude-ish coordinate for turbulence: angle around the axis
    e1 = np.cross(nrm, [0.0, 0.0, 1.0]); e1 /= np.linalg.norm(e1)
    e2 = np.cross(nrm, e1)
    lon = np.arctan2(X * e2[0] + Y * e2[1] + Z * e2[2], X * e1[0] + Y * e1[1] + Z * e1[2])
    turb = fbm(n, 5, 5, 0.55, seed=31) - 0.5
    latw = lat + 0.05 * turb + 0.025 * np.sin(lon * 3.0 + lat * 9.0)
    bands = np.zeros_like(latw)
    rng = np.random.default_rng(32)
    for k in range(2, 22):
        bands += rng.normal() / k ** 0.7 * np.sin(latw * k * 2.6 + rng.random() * math.tau)
    bands = (bands - bands.min()) / (bands.max() - bands.min() + 1e-9)
    palette = [(0.93, 0.85, 0.66), (0.86, 0.72, 0.5), (0.97, 0.91, 0.76), (0.78, 0.6, 0.42), (0.9, 0.8, 0.62)]
    idx = bands * (len(palette) - 1)
    lo = np.floor(idx).astype(int).clip(0, len(palette) - 2)
    f = idx - lo
    pal = np.array(palette)
    albedo = pal[lo] * (1 - f[..., None]) + pal[lo + 1] * f[..., None]
    # polar hexagon-ish darkening + a storm oval
    albedo *= (1 - 0.18 * smoothstep(0.9, 1.35, np.abs(lat)))[..., None]
    storm = np.exp(-(((lat - 0.42) / 0.05) ** 2 + (wrap(lon - 0.9) / 0.16) ** 2))
    albedo = albedo * (1 - 0.3 * storm[..., None]) + np.array([1.0, 0.95, 0.85]) * 0.3 * storm[..., None]
    lam = np.clip(X * light[0] + Y * light[1] + Z * light[2], 0, 1)
    shade = 0.06 + 0.98 * lam ** 0.85
    limb = 0.75 + 0.25 * Z ** 0.4
    # ring shadow on the planet: follow the light from the surface to the ring plane
    ldotn = light @ nrm
    t = -dot_n / (ldotn if abs(ldotn) > 1e-4 else 1e-4)
    hx, hy, hz = X + t * light[0], Y + t * light[1], Z + t * light[2]
    hr = np.sqrt(hx ** 2 + hy ** 2 + hz ** 2)
    in_ring = (t > 0) & (hr > PL_RING_IN) & (hr < PL_RING_OUT)
    ring_shadow = np.where(in_ring, ring_profile(np.clip(hr, PL_RING_IN, PL_RING_OUT)), 0.0)
    shade = shade * (1 - 0.7 * ring_shadow)
    planet_rgb = albedo * (shade * limb)[..., None]
    # thin atmosphere rim on the lit limb
    rim = smoothstep(0.82, 1.0, np.sqrt(rho2)) * np.clip(lam * 1.6 + 0.15, 0, 1) * on_planet
    planet_rgb = planet_rgb + rim[..., None] * np.array([0.35, 0.3, 0.22])
    edge = smoothstep(1.0, 1.0 - 2.5 / (n * PL_R / 2), np.sqrt(rho2))
    planet_a = edge

    # ring: orthographic view ray (x, y, z) hits the ring plane at z_q
    zq = -(X * nrm[0] + Y * nrm[1]) / nrm[2]
    rr = np.sqrt(X ** 2 + Y ** 2 + zq ** 2)
    ring_op = ring_profile(np.clip(rr, PL_RING_IN, PL_RING_OUT)) * ((rr > PL_RING_IN) & (rr < PL_RING_OUT))
    # planet shadow on the ring (behind the planet as seen from the light)
    qx, qy, qz = X, Y, zq
    b = qx * light[0] + qy * light[1] + qz * light[2]
    c = qx ** 2 + qy ** 2 + qz ** 2 - 1.0
    disc = b * b - c
    shadowed = (disc > 0) & ((-b + np.sqrt(np.clip(disc, 0, None))) > 0) & (b < 0)
    ring_light = np.where(shadowed, 0.12, 1.0)
    tr = (rr - PL_RING_IN) / (PL_RING_OUT - PL_RING_IN)
    ring_col = lerp_color((0.78, 0.68, 0.55), (0.95, 0.9, 0.8), tr)
    ring_col = ring_col * (0.55 + 0.45 * ring_light)[..., None] * ring_light[..., None] ** 0.3
    in_front = zq > Z
    front = ring_op * np.where(on_planet, in_front, True)
    back = ring_op * np.where(on_planet, 0.0, 1.0)
    return (planet_rgb, planet_a), (ring_col, front), (ring_col, back), (rr, front + back * (1 - planet_a))

def over(dst_rgb, dst_a, src_rgb, src_a):
    a = src_a + dst_a * (1 - src_a)
    rgb = (src_rgb * src_a[..., None] + dst_rgb * (dst_a * (1 - src_a))[..., None]) / np.maximum(a, 1e-5)[..., None]
    return rgb, a

def tex_planet(n=512):
    (p_rgb, p_a), (f_rgb, f_a), (b_rgb, b_a), _ = planet_layers(n)
    rgb, a = b_rgb, b_a                       # back half of the ring
    rgb, a = over(rgb, a, p_rgb, p_a)         # planet covers it
    rgb, a = over(rgb, a, f_rgb, f_a)         # front half of the ring on top
    return np.clip(rgb, 0, 1), a

def tex_planet_sparkle(n=256, seed=0):
    # Glints only where the ring is visible (never on the planet face behind it).
    _, _, _, (rr, vis) = planet_layers(n)
    rng = np.random.default_rng(100 + seed)
    x, y = grid(n)
    th = np.arctan2(-y, x)
    sp = np.zeros((n, n))
    for _ in range(260):
        a = rng.random() * math.tau
        rad = PL_RING_IN + (PL_RING_OUT - PL_RING_IN) * rng.random()
        # sample point on the projected ellipse: find texels near (rad, a) in ring coords
        sp += np.exp(-(((rr - rad) / 0.02) ** 2 + (wrap(th - a) / 0.012) ** 2)) * rng.random() ** 1.5
    clump = fbm(n, 4, 6, 0.6, seed=200 + seed)
    lum = np.clip(sp, 0, 1) * 0.8 + 0.25 * np.clip((clump - 0.55) * 4, 0, 1)
    lum *= vis
    return finish(np.array([1.0, 0.97, 0.9]), lum)

# ---------------------------------------------------------------- eclipse textures
def tex_eclipse_corona(n=256, seed=0):
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    d = EC_DISC
    rng = np.random.default_rng(300 + seed)
    curve = th + 0.18 * (r - d) * (1 if seed == 0 else -1)
    streamers = np.zeros_like(r)
    for _ in range(7):
        c, w, a = rng.random() * math.tau, 0.08 + 0.25 * rng.random(), 0.5 + 0.5 * rng.random()
        streamers += a * np.exp(-(wrap(curve - c) / w) ** 2)
    streamers = np.clip(streamers, 0, 1.3)
    filaments = angular_noise(curve, 14, 90, 310 + seed, 0.5)
    expo = 3.6 - 1.9 * streamers
    lum = (d / np.maximum(r, d)) ** expo * (0.5 + 0.5 * filaments) * (0.8 + 0.4 * streamers)
    lum += 0.6 * np.exp(-(r - d) / 0.025)                      # bright inner corona
    lum *= smoothstep(d * 0.995, d * 1.03, r) * smoothstep(1.0, 0.72, r)
    rgb = lerp_color((1.0, 0.97, 0.92), (0.9, 0.95, 1.0), (r - d) / 0.4)
    return finish(rgb, lum)

def tex_eclipse_ring(n=256):
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    d = EC_DISC
    chromo = np.exp(-((r - d - 0.004) / 0.0055) ** 2) * (0.75 + 0.25 * angular_noise(th, 6, 40, 401))
    limb = 0.45 * np.exp(-np.maximum(r - d, 0) / 0.018) * smoothstep(d - 0.006, d + 0.002, r)
    prom = np.zeros_like(r)
    rng = np.random.default_rng(402)
    for _ in range(5):
        c = rng.random() * math.tau
        h = 0.02 + 0.025 * rng.random()
        prom += np.exp(-(wrap(th - c) / (0.05 + 0.06 * rng.random())) ** 2) * \
            np.exp(-((r - d - h * 0.5) / (h * 0.6)) ** 2) * (0.6 + 0.4 * rng.random())
    prom *= smoothstep(d - 0.002, d + 0.004, r)
    # "diamond ring" bead on the limb + a small cross flare
    bead_a = math.radians(-38.0)
    bx, by = (d + 0.004) * math.cos(bead_a), (d + 0.004) * math.sin(bead_a)
    db = np.hypot(x - bx, y - by)
    bead = np.exp(-(db / 0.011) ** 2) + 0.35 * np.exp(-db / 0.045)
    cross = (np.exp(-((y - by) / 0.0035) ** 2) * np.exp(-np.abs(x - bx) / 0.12) +
             np.exp(-((x - bx) / 0.0035) ** 2) * np.exp(-np.abs(y - by) / 0.09)) * 0.55
    white = chromo + limb + bead + cross
    lum = (white + prom) * smoothstep(1.0, 0.8, r)
    w = white / np.maximum(white + prom, 1e-5)
    rgb = lerp_color((1.0, 0.42, 0.55), (1.0, 0.97, 0.92), w)
    return finish(rgb, lum)

def tex_eclipse_rays(n=256):
    x, y = grid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    inner = EC_DISC / EC_RAYS
    rng = np.random.default_rng(501)
    lum = np.zeros_like(r)
    angles = [k * math.tau / 8 + rng.normal() * 0.05 for k in range(8)] + list(rng.random(6) * math.tau)
    for i, a in enumerate(angles):
        length = (0.75 if i < 8 else 0.4) * (0.7 + 0.3 * rng.random())
        width = 0.006 + 0.006 * rng.random()
        perp = r * np.abs(np.sin(th - a))
        along = np.cos(th - a) > 0
        lum += along * np.exp(-(perp / (width * (0.4 + r))) ** 2) * np.exp(-(r - inner) / (length * 0.45)) * \
            (1.0 if i < 8 else 0.55)
    lum += 0.25 * np.exp(-(r - inner) / 0.06)
    lum *= smoothstep(inner * 1.02, inner * 1.12, r) * smoothstep(1.0, 0.75, r)
    return finish(np.array([1.0, 0.97, 0.92]), lum)

# ---------------------------------------------------------------- texture output
# name: (generator(s), max dimension, output format, colour space)
TEXTURES = {
    'cosmic_glow': ([tex_glow], 128, 'DXT5', 'srgb'),
    'cosmic_dot': ([tex_dot], 64, 'RGBA8888', 'srgb'),
    'cosmic_disc': ([tex_disc], 128, 'DXT5', 'srgb'),
    'bh_lens': ([tex_bh_lens], 128, 'DXT5', 'linear'),
    'bh_ring': ([tex_bh_ring], 256, 'DXT5', 'srgb'),
    'bh_disk': ([tex_bh_disk], 256, 'DXT5', 'srgb'),
    'planet': ([tex_planet], 512, 'DXT5', 'srgb'),
    'planet_sparkle': ([lambda: tex_planet_sparkle(256, 0), lambda: tex_planet_sparkle(256, 1)], 512, 'DXT5', 'srgb'),
    'eclipse_corona': ([lambda: tex_eclipse_corona(256, 0), lambda: tex_eclipse_corona(256, 1)], 512, 'DXT5', 'srgb'),
    'eclipse_ring': ([tex_eclipse_ring], 256, 'DXT5', 'srgb'),
    'eclipse_rays': ([tex_eclipse_rays], 256, 'DXT5', 'srgb'),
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
    for name, (gens, dim, fmt, space) in TEXTURES.items():
        if len(gens) == 1:
            rgb, alpha = gens[0]()
            save_rgba(out / f'{name}.png', rgb, alpha)
            source = f'{TEX_DIR}/{name}.png'
        else:
            # Sheet: one sequence per variant, picked per particle through field 9.
            lines = []
            for i, gen in enumerate(gens):
                rgb, alpha = gen()
                save_rgba(out / f'{name}_s{i}.png', rgb, alpha)
                lines += [f'sequence {i}', f'frame {name}_s{i}.png 1']
            (out / f'{name}.mks').write_text('\n'.join(lines) + '\n', encoding='utf-8')
            source = f'{TEX_DIR}/{name}.mks'
        vtex = (template.replace('panorama/images/icons/amphs/badge-v2.png', source)
                        .replace('"m_nOutputMaxDimension" "int" "64"', f'"m_nOutputMaxDimension" "int" "{dim}"')
                        .replace('"m_outputFormat" "string" "RGBA8888"', f'"m_outputFormat" "string" "{fmt}"')
                        .replace('"string" "srgb"', f'"string" "{space}"')
                        # Box-filtered mip chain: these sprites get minified (size slider,
                        # far distance) and thin rings/rays alias without mips.
                        .replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"'))
        assert source in vtex and f'"{dim}"' in vtex and f'"{fmt}"' in vtex and '"Box"' in vtex
        (out / f'{name}.vtex').write_text(vtex, encoding='utf-8')

SYSTEMS = {
    'sky_blackhole_v1': sky_blackhole,
    'sky_blackhole_debris_v1': sky_blackhole_debris,
    'sky_planet_v1': sky_planet, 'sky_planet_shimmer_v1': sky_planet_shimmer,
    'sky_eclipse_v1': sky_eclipse, 'sky_eclipse_corona_v1': sky_eclipse_corona,
    'sky_eclipse_rays_v1': sky_eclipse_rays,
}

def main():
    particles = CONTENT / EMB
    particles.mkdir(parents=True, exist_ok=True)
    write_textures()
    for name, build in SYSTEMS.items():
        (particles / f'{name}.vpcf').write_text(HEADER + kv3.dumps(build()) + '\n', encoding='utf-8')
    print('Generated cosmic sky layers:', ', '.join(SYSTEMS))

if __name__ == '__main__':
    main()
