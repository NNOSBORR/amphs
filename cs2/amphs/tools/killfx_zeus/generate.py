"""Custom kill effects, group "zeus" (misc > kill effects > custom). Read tools/killfx_common/CONTRACT.md.

  zeus strike   (root killfx_zeus_strike_v1)   three branching lightning strikes from ~560 u above,
                impact flashes, sky flash, ground shockwave rings, lichtenberg burn + scorch,
                sparks bouncing on the floor, ground crawler arcs, crackling arcs on the body,
                electric motes, ozone smoke, flickering body glow.
  orbital laser (root killfx_orbital_laser_v1)  charge (targeting beam, rotating reticle, converging
                streaks, growing core) -> thick ion beam (glow + scrolling energy + white core,
                helix strands) -> shockwave, molten pool + burning ring, flames, embers, debris,
                heat haze, smoke.

Internal control points (children set their own copies, never CP0..CP5):
  CP6 / CP7 = start / end of the lightning snapshots and of the sequential beam paths
  (C_OP_SetSingleControlPointPosition, offsets relative to CP0).

Every texture is drawn here (numpy + Pillow); only beam_generic_2 (core pak01) and
materials/cable/lightning.vmat (both from the chicken lightning recipe) are stock.
"""
import math
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'killfx_common'))
import numpy as np  # noqa: E402
from PIL import Image, ImageDraw, ImageFilter  # noqa: E402

import pfx  # noqa: E402
from pfx import R, SS, count, cp_comp, grid, init_float, lit, rand, smoothstep, vcomp, vec  # noqa: E402

GROUP = 'zeus'
TEXDIR = f'materials/particles/amphs_killfx_{GROUP}'
ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
ALPHA = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
GROUND = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}
SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CURRENT = 'PARTICLE_SET_SCALE_CURRENT_VALUE'
F_LIFE, F_RADIUS, F_ROLL, F_ROLL_SPEED, F_COLOR, F_ALPHA, F_SEED = 1, 3, 4, 5, 6, 7, 17
AGE_N = 'PF_TYPE_PARTICLE_AGE_NORMALIZED'
STOCK_GLOW_BEAM = 'materials/particle/beam_generic_2.vtex'      # core pak01, chicken lightning recipe
STOCK_LIGHTNING_CABLE = 'materials/cable/lightning.vmat'


def tex(name):
    return f'{TEXDIR}/{name}.vtex'


def name(part):
    return f'killfx_{GROUP}_{part}_v1'


# ------------------------------------------------------------------ inputs
def T(t):
    """Timeline value (emitter start / duration) scaled by the duration slider CP3.x."""
    return cp_comp(3, 0, t)


def f_remap(kind, in0, in1, out0, out1):
    return {'m_nType': kind, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(in0), 'm_flInput1': float(in1),
            'm_flOutput0': float(out0), 'm_flOutput1': float(out1), 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}


def f_curve(kind, pts):
    """Hermite curve through (x, y) points with flat tangents (no overshoot)."""
    xs, ys = [float(p[0]) for p in pts], [float(p[1]) for p in pts]
    return {'m_nType': kind, 'm_nMapType': 'PF_MAP_TYPE_CURVE', 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED',
            'm_flInput0': xs[0], 'm_flInput1': xs[-1], 'm_flOutput0': xs[0], 'm_flOutput1': xs[-1],
            'm_Curve': {
                'm_spline': [{'x': x, 'y': y, 'm_flSlopeIncoming': 0.0, 'm_flSlopeOutgoing': 0.0} for x, y in zip(xs, ys)],
                'm_tangents': [{'m_nIncomingTangent': 'CURVE_TANGENT_FREE', 'm_nOutgoingTangent': 'CURVE_TANGENT_FREE'}
                               for _ in xs],
                'm_vDomainMins': [xs[0], min(ys)], 'm_vDomainMaxs': [xs[-1], max(ys)]}}


def f_noise(lo, hi, rate):
    """Per-particle noise (seeded by field 17, see SEED) - flicker that differs per particle."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': 1.0,
            'm_vecNoiseOffsetRate': [float(x) for x in rate], 'm_flNoiseOffset': 0.0,
            'm_nNoiseInputVectorAttribute': F_SEED}


def r_vary(lo, hi):
    """Random that is re-rolled on every evaluation (collection level: every frame)."""
    d = rand(lo, hi)
    d['m_nRandomMode'] = 'PF_RANDOM_MODE_VARYING'
    return d


def by_number(n0, n1, v0, v1):
    """Particle index n0..n1 -> v0..v1 (clamped); sequential paths start at index 0."""
    return f_remap('PF_TYPE_PARTICLE_NUMBER', n0, n1, v0, v1)


# ------------------------------------------------------------------ ops
def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def white_hot(lerp):
    """After TINT: color = mix(tint, white, lerp) - white hot cores that cool down to the tint."""
    return {'_class': 'C_OP_SetVec', 'm_nOutputField': F_COLOR, 'm_InputValue': vec([1, 1, 1]), 'm_Lerp': lerp}


def mix_color(rgb, amount):
    """After TINT: color = mix(tint, rgb, amount) (smoke keeps a hint of the tint)."""
    return {'_class': 'C_OP_SetVec', 'm_nOutputField': F_COLOR, 'm_InputValue': vec(rgb), 'm_Lerp': lit(amount)}


def brightness(curve):
    """color *= curve (embers cooling down)."""
    return {'_class': 'C_OP_SetVec', 'm_nOutputField': F_COLOR, 'm_InputValue': vcomp(curve, curve, curve),
            'm_nSetMethod': SCALE_CURRENT}


def alpha_curve(pts, method=None):
    return set_float(F_ALPHA, f_curve(AGE_N, pts), method)


def fade_out(fraction):
    """alpha *= 1 -> 0 over the last `fraction` of the life (stacks on any alpha written before)."""
    return set_float(F_ALPHA, f_remap(AGE_N, 1 - fraction, 1, 1, 0), SCALE_CURRENT)


def fade_in(fraction):
    return set_float(F_ALPHA, f_remap(AGE_N, 0, fraction, 0, 1), SCALE_CURRENT)


def radius_curve(pts):
    return set_float(F_RADIUS, f_curve(AGE_N, pts), SCALE_INITIAL)


def grow(start, end, bias=0.5, t0=0.0, t1=1.0):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': float(start), 'm_flEndScale': float(end),
            'm_flBias': float(bias), 'm_flStartTime': float(t0), 'm_flEndTime': float(t1)}


def move(gravity=(0, 0, 0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(gravity), 'm_fDrag': lit(drag)}


def twinkle(rate, f0, f1):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': F_ALPHA, 'm_RateMin': -float(rate), 'm_RateMax': float(rate),
            'm_FrequencyMin': float(f0), 'm_FrequencyMax': float(f1)}


def turbulence(amount, scale=0.6):
    return {'_class': 'C_OP_TurbulenceForce', 'm_flNoiseCoordScale0': scale, 'm_flNoiseCoordScale1': scale * 3,
            'm_vecNoiseAmount0': [amount, amount, amount * 1.5], 'm_vecNoiseAmount1': [amount * .4] * 3}


def swirl(deg_per_s):
    return {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': vec([0, 0, 1]),
            'm_flRotRate': lit(deg_per_s), 'm_TransformInput': {'m_nControlPoint': 0}}


# First alpha op of a frame when only SCALE_CURRENT fades follow: alpha = initial alpha
# (otherwise the SCALE_CURRENT fades would compound frame after frame).
ALPHA_RESET = set_float(F_ALPHA, lit(1.0), SCALE_INITIAL)
FLOOR = {'_class': 'C_OP_PlanarConstraint', 'm_PointOnPlane': [0.0, 0.0, 1.0], 'm_PlaneNormal': [0.0, 0.0, 1.0]}
DECAY = {'_class': 'C_OP_Decay'}
SPIN = {'_class': 'C_OP_SpinUpdate'}
TINT = pfx.TINT


def set_cp(cp, x, y, z, once=False):
    """CP<cp> = CP0 + (x, y, z) every frame (float inputs)."""
    d = {'_class': 'C_OP_SetSingleControlPointPosition', 'm_nCP1': cp, 'm_vecCP1Pos': vcomp(x, y, z)}
    if once:
        d['m_bSetOnce'] = True
    return d


# ------------------------------------------------------------------ emitters
def burst(n, start=0.0, scaled=True):
    d = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n) if scaled else lit(n)}
    if start:
        d['m_flStartTime'] = T(start)
    return d


def stream(rate, start, duration, scaled=True):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': count(rate) if scaled else lit(rate),
            'm_flStartTime': T(start), 'm_flEmissionDuration': T(duration)}


def snapshot_burst(start):
    d = {'_class': 'C_OP_InstantaneousEmitter', 'm_nSnapshotControlPoint': 0}
    if start:
        d['m_flStartTime'] = T(start)
    return d


# ------------------------------------------------------------------ initializers
def at(lo, hi=None):
    hi = hi if hi is not None else lo
    return {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec(lo), 'm_vecMax': vec(hi)}


def sphere(r0, r1, speed=None, bias=None, bias_abs=None):
    d = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_fRadiusMin': float(r0), 'm_fRadiusMax': float(r1)}
    if speed:
        d['m_fSpeedMin'], d['m_fSpeedMax'] = float(speed[0]), float(speed[1])
    if bias:
        d['m_vecDistanceBias'] = vec(bias)
    if bias_abs:
        d['m_vecDistanceBiasAbs'] = [float(c) for c in bias_abs]
    return d


def offset(lo, hi=None):
    hi = hi if hi is not None else lo
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [float(c) for c in lo], 'm_OffsetMax': [float(c) for c in hi]}


def velocity(lo, hi):
    return {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(lo),
            'm_LocalCoordinateSystemSpeedMax': vec(hi)}


def color(lo, hi=None):
    hi = hi or lo
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(lo) + [255], 'm_ColorMax': list(hi) + [255]}


def life_all(seconds):
    """Same lifetime for every particle of the emission (ropes must die as one piece)."""
    return [{'_class': 'C_INIT_InitFloatCollection', 'm_InputValue': lit(seconds), 'm_nOutputField': F_LIFE},
            init_float(F_LIFE, cp_comp(3, 0), SCALE_INITIAL)]


def path(n, start_cp=7, end_cp=6):
    return {'_class': 'C_INIT_CreateSequentialPathV2', 'm_flNumToAssign': lit(n),
            'm_PathParams': {'m_nStartControlPointNumber': start_cp, 'm_nEndControlPointNumber': end_cp}}


SEED = {'_class': 'C_INIT_InitVec', 'm_nOutputField': F_SEED,
        'm_InputValue': {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [0.0, 0.0, 0.0],
                         'm_vRandomMax': [997.0, 997.0, 997.0]}}
ROLL = init_float(F_ROLL, rand(0, 360))


# ------------------------------------------------------------------ renderers
def sprite(texture, scale=1.0, overbright=1.0, alpha=1.0, blend=ADD, **extra):
    return pfx.sprites(tex(texture) if '/' not in texture else texture, blend, radius=cp_comp(2, 0, scale),
                       alpha=alpha, overbright=overbright, **extra)


def rope(texture, scale, overbright, alpha=1.0, vworld=100.0, vscroll=0.0, tess=0, bloom=False, **extra):
    r = {'_class': 'C_OP_RenderRopes',
         'm_vecTexturesInput': [{'m_hTexture': R(tex(texture) if '/' not in texture else texture)}],
         'm_nOutputBlendMode': ADD,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright), 'm_flRadiusScale': cp_comp(2, 0, scale),
         'm_nMinTesselation': tess, 'm_nMaxTesselation': tess,
         'm_flTextureVWorldSize': lit(vworld), 'm_flTextureVScrollRate': lit(vscroll)}
    if alpha != 1.0:
        r['m_flAlphaScale'] = lit(alpha)
    if bloom:
        r['m_bOnlyRenderInEffectsBloomPass'] = True
    r.update(extra)
    return r


def cables(scale=0.25):
    return {'_class': 'C_OP_RenderCables', 'm_flRadiusScale': cp_comp(2, 0, scale),
            'm_hMaterial': R(STOCK_LIGHTNING_CABLE), 'm_flTextureRepeatsPerSegment': lit(0.0),
            'm_nMinTesselation': 0, 'm_nMaxTesselation': 0, 'm_nRoundness': 0}


def trails(texture, scale=1.0, overbright=1.0, max_length=24.0, min_length=1.0):
    return {'_class': 'C_OP_RenderTrails',
            'm_vecTexturesInput': [{'m_hTexture': R(tex(texture))}],
            'm_nOutputBlendMode': ADD,
            'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
            'm_flOverbrightFactor': lit(overbright), 'm_flRadiusScale': cp_comp(2, 0, scale),
            'm_flMinLength': float(min_length), 'm_flMaxLength': float(max_length), 'm_flLengthFadeInTime': 0.0}


def dark_layer(texture, scale=1.0, alpha=1.0, **extra):
    """Alpha-blended near-black layer (scorch) drawn from a tinted particle: the color scale kills the tint."""
    return sprite(texture, scale, 1.0, alpha, ALPHA,
                  m_vecColorScale={'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [0.035, 0.03, 0.03]}, **extra)


def system(max_particles, emitters, initializers, operators, renderers, children=(), pre=None,
           box=(260.0, -64.0, 700.0), constraints=None, forces=None):
    d = pfx.system(max_particles, emitters, initializers, operators, renderers, children,
                   m_BoundingBoxMin=[-box[0], -box[0], box[1]], m_BoundingBoxMax=[box[0], box[0], box[2]])
    if pre:
        d['m_PreEmissionOperators'] = pre
    if constraints:
        d['m_Constraints'] = constraints
    if forces:
        d['m_ForceGenerators'] = forces
    return d


# ================================================================== ZEUS STRIKE
STRIKES = (0.0, 0.11, 0.24)      # the three strikes (x CP3.x)
SKY_Z = 560.0


def lightning(starts, life, cp_start, cp_end, segments, offset_amt, split, r0, r1, renderers, alpha_pts,
              hot, vary=False, max_particles=600, box=(260.0, -64.0, 700.0)):
    """Procedural branching bolt (C_OP_LightningSnapshotGenerator, Valve chicken lightning recipe).
    cp_start / cp_end: ((x lo, hi), (y lo, hi), (z lo, hi)) relative to CP0.
    vary=True re-rolls both points every frame (arcs: each burst is a new pair of points)."""
    rnd = r_vary if vary else rand
    pre = [set_cp(6, *[rnd(*a) if a[0] != a[1] else lit(a[0]) for a in cp_start], once=not vary),
           set_cp(7, *[rnd(*a) if a[0] != a[1] else lit(a[0]) for a in cp_end], once=not vary),
           {'_class': 'C_OP_LightningSnapshotGenerator', 'm_nCPStartPnt': 6, 'm_nCPEndPnt': 7,
            'm_flSegments': lit(segments), 'm_flOffset': lit(offset_amt), 'm_flSplitRate': lit(split),
            'm_flRadiusStart': lit(r0), 'm_flRadiusEnd': lit(r1), 'm_flBranchTwist': lit(0.0)}]
    return system(max_particles, [snapshot_burst(s) for s in starts],
                  [{'_class': 'C_INIT_InitFromCPSnapshot', 'm_nLocalSpaceCP': -1},
                   {'_class': 'C_INIT_InitFromCPSnapshot', 'm_nAttributeToWrite': F_RADIUS},
                   *life_all(life)],
                  [DECAY, alpha_curve(alpha_pts), TINT, white_hot(lit(hot))],
                  renderers, pre=pre, box=box)


def bolt_renderers(glow=3.2, core=1.1):
    return [rope(STOCK_GLOW_BEAM, glow, 2.0, alpha=0.42, vworld=200.0),
            rope('zeus_bolt', core, 7.0, vworld=90.0, vscroll=-30.0),
            # Valve's bloom-only layer (chicken lightning streak) - the HDR halo
            rope(STOCK_GLOW_BEAM, 1.0, 18.0, vworld=200.0, vscroll=-20.0, bloom=True,
                 m_bUseScalarForTextureCoordinate=True, m_nScalarFieldForTextureCoordinate=18),
            cables(0.25)]


def zeus_bolt(start, life, sky_spread, segments, offset_amt, split, r0, r1, alpha_pts, glow=3.2, core=1.1):
    return lightning([start], life,
                     ((-sky_spread, sky_spread), (-sky_spread, sky_spread), (SKY_Z - 30, SKY_Z + 40)),
                     ((-5, 5), (-5, 5), (16, 22)),
                     segments, offset_amt, split, r0, r1, bolt_renderers(glow, core), alpha_pts, 0.3)


def zeus_strike():
    # Root: impact flash at the body for each strike (flare + big soft glow), white-hot -> tint.
    return system(12, [burst(1, s, scaled=False) for s in STRIKES],
                  [at([0, 0, 16]), *pfx.life(rand(0.2, 0.26)), init_float(F_RADIUS, rand(80, 100)), ROLL],
                  [DECAY, grow(0.35, 1.25, 0.25), alpha_curve([(0, 1), (0.25, 0.8), (1, 0)]), TINT,
                   white_hot(f_remap(AGE_N, 0, 0.6, 0.9, 0.2))],
                  [sprite('zeus_glow', 2.6, 2.0, 0.5), sprite('zeus_flare', 1.0, 3.5)],
                  children=[name(p) for p in ('bolt_a', 'bolt_b', 'bolt_c', 'skyflash', 'groundflash', 'ring',
                                              'ground', 'sparks', 'arcs_ground_a', 'arcs_ground_b',
                                              'arcs_body_a', 'arcs_body_b', 'motes', 'smoke', 'bodyglow')])


def zeus_skyflash():
    # Cloud flash above each strike.
    return system(6, [burst(1, s, scaled=False) for s in STRIKES],
                  [at([0, 0, SKY_Z + 20]), *pfx.life(rand(0.2, 0.26)), init_float(F_RADIUS, rand(260, 340)), ROLL],
                  [DECAY, alpha_curve([(0, 1), (0.15, 0.55), (0.3, 0.9), (1, 0)]), TINT, white_hot(lit(0.25))],
                  [sprite('zeus_glow', 1.0, 1.6, 0.42)])


def zeus_groundflash():
    # Floor lit up around the impact (flat on the ground).
    return system(6, [burst(1, s, scaled=False) for s in STRIKES],
                  [at([0, 0, 2.5]), *pfx.life(rand(0.3, 0.38)), init_float(F_RADIUS, rand(170, 220))],
                  [DECAY, alpha_curve([(0, 1), (0.3, 0.6), (1, 0)]), TINT, white_hot(lit(0.35))],
                  [sprite('zeus_glow', 1.0, 2.0, 0.7, **GROUND)])


def zeus_ring():
    # Electric shockwave rings flat on the ground: 2 on the first strike, 1 on each restrike.
    return system(10, [burst(2, 0, scaled=False), burst(1, STRIKES[1], scaled=False), burst(1, STRIKES[2], scaled=False)],
                  [at([0, 0, 3]), *pfx.life(rand(0.42, 0.7)), init_float(F_RADIUS, rand(170, 270)), ROLL,
                   init_float(F_ALPHA, rand(0.75, 1.0))],
                  [DECAY, grow(0.04, 1.0, 0.78), ALPHA_RESET, fade_out(0.6), TINT, white_hot(f_remap(AGE_N, 0, 0.5, 0.7, 0.1))],
                  [sprite('zeus_ring', 1.0, 2.6, **GROUND)])


def zeus_ground():
    # Lichtenberg burn figure (glowing, cools down) over a soot scorch: one particle, the dark
    # layer is drawn first so it never darkens the glow.
    return system(2, [burst(1, 0, scaled=False)],
                  [at([0, 0, 1.5]), *pfx.life(lit(3.4)), init_float(F_RADIUS, rand(100, 115)), ROLL],
                  [DECAY, ALPHA_RESET, fade_in(0.01), fade_out(0.3), TINT, white_hot(f_remap(AGE_N, 0, 0.12, 1.0, 0.0)),
                   brightness(f_curve(AGE_N, [(0, 1.3), (0.08, 1.0), (0.3, 0.5), (0.65, 0.16), (1, 0)]))],
                  [dark_layer('zeus_scorch', 1.0, 0.9, **GROUND),
                   sprite('zeus_lichtenberg', 1.05, 3.0, **GROUND)])


def sparks(bursts, center_z, speed, up, gravity, life, max_length=30.0, hot=0.35):
    return system(int(sum(n for n, _ in bursts) * 2.6) + 8, [burst(n, s) for n, s in bursts],
                  [sphere(0, 6, speed=speed), offset([0, 0, center_z]), velocity([-30, -30, up[0]], [30, 30, up[1]]),
                   pfx.speed_scale(), *pfx.life(rand(*life)), init_float(F_RADIUS, rand(0.8, 2.0))],
                  [move((0, 0, -gravity), 0.03), DECAY, grow(1.0, 0.35), ALPHA_RESET, fade_out(0.45), twinkle(5.0, 8, 20),
                   TINT, white_hot(f_remap(AGE_N, 0, hot, 1.0, 0.0))],
                  [trails('fx_dot', 1.0, 5.0, max_length=max_length)],
                  constraints=[FLOOR])


def zeus_sparks():
    return sparks([(170, 0.0), (65, STRIKES[1]), (65, STRIKES[2])], 14, (150, 520), (60, 260), 750, (0.35, 1.1))


GROUND_ARC = dict(cp_start=((-6, 6), (-6, 6), (3, 3)), cp_end=((-150, 150), (-150, 150), (1, 6)),
                  segments=7, offset_amt=34, split=0.4, r0=3.6, r1=0.8)


def arc_renderers(glow=3.0, core=1.2, glow_alpha=0.5, fade=None):
    """fade=(t0, t1, end): renderer alpha x 1 -> end between t0 and t1 s of the system's age."""
    rs = [rope(STOCK_GLOW_BEAM, glow, 1.6, alpha=glow_alpha, vworld=120.0),
          rope('zeus_bolt', core, 6.0, vworld=60.0, vscroll=-30.0)]
    if fade:
        for r, a in zip(rs, (glow_alpha, 1.0)):
            r['m_flAlphaScale'] = f_remap('PF_TYPE_COLLECTION_AGE', fade[0], fade[1], a, a * fade[2])
    return rs


def zeus_arcs_ground(phase):
    # Crawler arcs racing over the floor away from the impact; two interleaved systems so
    # the bursts of one system never overlap in time (ropes of one burst stay separate).
    times = [phase + 0.07 * i for i in range(8)]
    return lightning(times, 0.062, alpha_pts=[(0, 1), (0.5, 0.7), (1, 0)], hot=0.35, vary=True,
                     renderers=arc_renderers(), max_particles=300, **GROUND_ARC)


def zeus_arcs_body(phase):
    # Crackling arcs over the body for ~2 s after the strike (bursts every 0.1 s per system).
    times = [phase + 0.1 * i for i in range(21)]
    return lightning(times, 0.068, ((-24, 24), (-24, 24), (2, 44)), ((-24, 24), (-24, 24), (2, 44)),
                     5, 12, 0.3, 2.4, 0.6, arc_renderers(2.8, 1.0, 0.45, fade=(1.0, 2.4, 0.35)),
                     [(0, 1), (0.6, 0.6), (1, 0)], 0.4, vary=True, max_particles=200)


def zeus_motes():
    return system(160, [stream(32, 0.12, 1.7)],
                  [sphere(0, 42, bias=[1, 1, 0.4]), offset([0, 0, 2], [0, 0, 32]),
                   velocity([-12, -12, 15], [12, 12, 55]), pfx.speed_scale(),
                   *pfx.life(rand(0.8, 1.6)), init_float(F_RADIUS, rand(1.4, 3.2)), ROLL],
                  [move((0, 0, 6), 0.05), DECAY, ALPHA_RESET, fade_in(0.15), fade_out(0.5), twinkle(7.0, 6, 16),
                   TINT, white_hot(lit(0.3))],
                  [sprite('zeus_mote', 1.0, 4.0)],
                  forces=[turbulence(40)])


def zeus_smoke():
    return system(60, [burst(20, 0.05)],
                  [sphere(0, 30, bias=[1, 1, 0.3]), offset([0, 0, 6], [0, 0, 26]),
                   velocity([-14, -14, 18], [14, 14, 48]), pfx.speed_scale(),
                   *pfx.life(rand(1.6, 2.6)), init_float(F_RADIUS, rand(18, 30)), ROLL,
                   init_float(F_ROLL_SPEED, rand(-0.6, 0.6)), init_float(F_ALPHA, rand(0.18, 0.32))],
                  [move((0, 0, 8), 0.08), SPIN, DECAY, grow(1.0, 2.6, 0.35), ALPHA_RESET, fade_in(0.15), fade_out(0.6),
                   TINT, mix_color([0.22, 0.23, 0.26], 0.85)],
                  [sprite('zeus_smoke', 1.0, 1.0, blend=ALPHA)])


def zeus_bodyglow():
    # Flickering electric glow on the body + on the floor under it while the arcs crackle.
    return system(2, [burst(1, 0.15, scaled=False)],
                  [at([0, 0, 18]), SEED, *pfx.life(lit(2.15)), init_float(F_RADIUS, lit(62))],
                  [DECAY, set_float(F_ALPHA, f_noise(0.15, 0.75, (9, 7, 5))), fade_in(0.04), fade_out(0.3),
                   TINT, white_hot(lit(0.15))],
                  [sprite('zeus_glow', 1.0, 2.0, 0.6), sprite('zeus_glow', 1.7, 1.6, 0.35, **GROUND)])


ZEUS = {
    'killfx_zeus_strike_v1': zeus_strike,
    name('bolt_a'): lambda: zeus_bolt(STRIKES[0], 0.44, 90, 11, 200, 0.32, 10.0, 2.5,
                                      [(0, 1), (0.07, 0.3), (0.14, 1), (0.26, 0.5), (0.36, 0.95), (0.5, 0.35),
                                       (0.62, 0.7), (0.8, 0.2), (1, 0)], glow=3.4, core=1.2),
    name('bolt_b'): lambda: zeus_bolt(STRIKES[1], 0.30, 120, 10, 170, 0.25, 7.0, 2.0,
                                      [(0, 1), (0.12, 0.35), (0.25, 0.9), (0.5, 0.4), (0.7, 0.6), (1, 0)]),
    name('bolt_c'): lambda: zeus_bolt(STRIKES[2], 0.36, 110, 10, 185, 0.3, 8.0, 2.0,
                                      [(0, 1), (0.1, 0.4), (0.2, 1), (0.4, 0.45), (0.55, 0.8), (1, 0)]),
    name('skyflash'): zeus_skyflash,
    name('groundflash'): zeus_groundflash,
    name('ring'): zeus_ring,
    name('ground'): zeus_ground,
    name('sparks'): zeus_sparks,
    name('arcs_ground_a'): lambda: zeus_arcs_ground(0.0),
    name('arcs_ground_b'): lambda: zeus_arcs_ground(0.035),
    name('arcs_body_a'): lambda: zeus_arcs_body(0.18),
    name('arcs_body_b'): lambda: zeus_arcs_body(0.23),
    name('motes'): zeus_motes,
    name('smoke'): zeus_smoke,
    name('bodyglow'): zeus_bodyglow,
}


# ================================================================== ORBITAL LASER
FIRE = 0.55          # beam hits (x CP3.x)
BEAM_LIFE = 1.05
BEAM_TOP = 1600.0
TALL = (320.0, -64.0, BEAM_TOP + 100.0)


def laser_name(part):
    return name(f'laser_{part}')


def orbital_laser():
    # Root: charge core at the impact point, grows and pulses until the beam fires.
    return system(2, [burst(1, 0, scaled=False)],
                  [at([0, 0, 8]), *pfx.life(lit(FIRE + 0.08)), init_float(F_RADIUS, lit(64)), ROLL],
                  [DECAY, grow(0.15, 1.0, 0.3),
                   alpha_curve([(0, 0.15), (0.2, 0.5), (0.3, 0.3), (0.45, 0.7), (0.55, 0.45), (0.7, 0.85),
                                (0.8, 0.6), (0.9, 1), (1, 1)]),
                   TINT, white_hot(f_remap(AGE_N, 0.6, 1.0, 0.1, 0.9))],
                  [sprite('zeus_glow', 2.0, 2.0, 0.6), sprite('zeus_flare', 0.8, 3.0),
                   sprite('zeus_glow', 2.4, 1.6, 0.5, **GROUND)],
                  children=[laser_name(p) for p in ('target', 'reticle', 'converge', 'beam', 'spiral', 'impact',
                                                    'shock', 'ground', 'flames', 'embers', 'debris', 'heat',
                                                    'smoke')],
                  box=TALL)


def beam_cps():
    return [set_cp(7, lit(0), lit(0), lit(-6)), set_cp(6, lit(0), lit(0), lit(BEAM_TOP))]


def laser_target():
    # Thin flickering targeting beam from the sky during the charge.
    n = 14
    return system(n, [burst(n, 0.02, scaled=False)],
                  [path(n), *life_all(FIRE + 0.04), init_float(F_RADIUS, lit(2.4)),
                   init_float(F_ALPHA, by_number(7, n - 1, 1, 0))],
                  [DECAY, grow(0.6, 1.7, 0.6),
                   alpha_curve([(0, 0), (0.08, 0.9), (0.15, 0.3), (0.25, 1), (0.35, 0.5), (0.5, 1), (0.6, 0.7),
                                (0.8, 1), (0.93, 1), (1, 0)], SCALE_INITIAL),
                   TINT, white_hot(lit(0.3))],
                  [rope('laser_core', 1.0, 6.0, vworld=400.0), rope('laser_glow', 6.0, 1.5, alpha=0.35, vworld=400.0)],
                  pre=beam_cps(), box=TALL)


def laser_reticle():
    # Two counter-rotating targeting reticles on the floor closing in on the target.
    return system(2, [burst(2, 0, scaled=False)],
                  [at([0, 0, 2.5]), *pfx.life(lit(FIRE + 0.05)), init_float(F_RADIUS, by_number(0, 1, 135, 85)),
                   init_float(F_ROLL_SPEED, by_number(0, 1, 2.2, -3.2)), ROLL],
                  [DECAY, SPIN, grow(1.25, 0.4, 0.6), set_float(F_ALPHA, by_number(0, 1, 1.0, 0.75)),
                   fade_in(0.12), fade_out(0.1), twinkle(3.0, 10, 18), TINT, white_hot(lit(0.2))],
                  [sprite('laser_reticle', 1.0, 2.6, **GROUND)])


def laser_converge():
    # Energy streaks spiralling in to the target point.
    return system(360, [stream(220, 0.0, FIRE - 0.05)],
                  [sphere(140, 220, speed=(-330, -250), bias_abs=[0, 0, 1]), offset([0, 0, 6]),
                   *pfx.life(rand(0.48, 0.6)), init_float(F_RADIUS, rand(1.2, 2.4))],
                  [move(), swirl(160), DECAY, ALPHA_RESET, fade_in(0.2), fade_out(0.2), TINT,
                   white_hot(f_remap(AGE_N, 0.5, 1.0, 0.0, 0.8))],
                  [trails('fx_dot', 1.0, 4.0, max_length=40.0)])


def laser_beam():
    # The ion beam: rope from the floor to the sky, opens fast, holds with a wobble, narrows and dies.
    n = 18
    return system(n, [burst(n, FIRE, scaled=False)],
                  [path(n), SEED, *life_all(BEAM_LIFE), init_float(F_RADIUS, lit(28)),
                   init_float(F_ALPHA, by_number(12, n - 1, 1, 0))],
                  [DECAY,
                   radius_curve([(0, 0.15), (0.06, 1.3), (0.12, 1.0), (0.72, 1.0), (0.88, 0.35), (1, 0.04)]),
                   set_float(F_RADIUS, f_noise(0.86, 1.1, (6, 5, 4)), SCALE_CURRENT),
                   alpha_curve([(0, 1), (0.85, 1), (1, 0)], SCALE_INITIAL),
                   TINT, white_hot(f_remap(AGE_N, 0, 0.1, 0.8, 0.0))],
                  [rope('laser_glow', 2.7, 1.5, alpha=0.42, vworld=900.0),
                   rope('laser_energy', 1.0, 3.0, vworld=350.0, vscroll=-1500.0),
                   rope('laser_core', 0.38, 9.0, vworld=900.0),
                   rope('laser_glow', 1.4, 10.0, vworld=900.0, bloom=True)],
                  pre=beam_cps(), box=TALL)


def laser_spiral():
    # Helix strands racing down around the beam.
    return system(290, [stream(190, FIRE + 0.04, BEAM_LIFE - 0.25)],
                  [sphere(32, 40, bias=[1, 1, 0]), offset([0, 0, 20], [0, 0, 760]),
                   velocity([0, 0, -700], [0, 0, -520]), pfx.speed_scale(),
                   *pfx.life(rand(0.35, 0.55)), init_float(F_RADIUS, rand(1.6, 2.8))],
                  [move(), swirl(560), DECAY, ALPHA_RESET, fade_in(0.15), fade_out(0.35), TINT, white_hot(lit(0.35))],
                  [trails('fx_dot', 1.0, 3.5, max_length=60.0)],
                  box=TALL)


def laser_impact():
    # Flickering white-hot core where the beam hits the floor.
    return system(40, [stream(42, FIRE, BEAM_LIFE - 0.12, scaled=False)],
                  [at([-4, -4, 6], [4, 4, 12]), *pfx.life(rand(0.12, 0.2)), init_float(F_RADIUS, rand(70, 110)), ROLL],
                  [DECAY, grow(0.6, 1.2), ALPHA_RESET, fade_out(0.6), TINT, white_hot(lit(0.6))],
                  [sprite('zeus_flare', 1.0, 3.0), sprite('zeus_glow', 2.2, 1.8, 0.35),
                   sprite('zeus_glow', 3.0, 1.5, 0.22, **GROUND)])


def laser_shock():
    return system(8, [burst(2, FIRE, scaled=False), burst(1, FIRE + 0.07, scaled=False),
                      burst(1, FIRE + BEAM_LIFE - 0.1, scaled=False)],
                  [at([0, 0, 3]), *pfx.life(rand(0.45, 0.7)), init_float(F_RADIUS, rand(220, 320)), ROLL,
                   init_float(F_ALPHA, rand(0.75, 1.0))],
                  [DECAY, grow(0.05, 1.0, 0.78), ALPHA_RESET, fade_out(0.6), TINT, white_hot(f_remap(AGE_N, 0, 0.5, 0.7, 0.1))],
                  [sprite('laser_shock', 1.0, 2.4, **GROUND)])


def laser_ground():
    # Molten pool + burning ring over a scorch; white-hot while the beam is on, then cools down.
    life = 3.0
    hot_end = (BEAM_LIFE + 0.05) / life
    return system(2, [burst(1, FIRE, scaled=False)],
                  [at([0, 0, 1.5]), *pfx.life(lit(life)), init_float(F_RADIUS, lit(100)), ROLL,
                   init_float(F_ROLL_SPEED, lit(0.25))],
                  [DECAY, SPIN, grow(0.3, 1.0, 0.75, 0.0, 0.08), ALPHA_RESET, fade_in(0.01), fade_out(0.3), TINT,
                   white_hot(f_remap(AGE_N, 0, hot_end, 0.85, 0.0)),
                   brightness(f_curve(AGE_N, [(0, 1.2), (hot_end, 1.0), (hot_end + 0.15, 0.5), (0.8, 0.15), (1, 0)]))],
                  [dark_layer('zeus_scorch', 1.3, 0.92, **GROUND),
                   sprite('laser_melt', 1.0, 3.0, **GROUND),
                   sprite('laser_burnring', 1.25, 3.0, **GROUND)])


def laser_flames():
    # Flames licking up along the burning ring.
    return system(360, [stream(140, FIRE + 0.03, 1.85)],
                  [sphere(88, 104, bias=[1, 1, 0]), offset([0, 0, 0], [0, 0, 6]),
                   velocity([-10, -10, 50], [10, 10, 120]), pfx.speed_scale(),
                   *pfx.life(rand(0.35, 0.75)), init_float(F_RADIUS, rand(10, 20)), init_float(F_ROLL, rand(-0.2, 0.2))],
                  [move((0, 0, 60), 0.05), DECAY, grow(1.0, 0.25, 0.45), ALPHA_RESET, fade_in(0.1), fade_out(0.5), TINT,
                   white_hot(f_remap(AGE_N, 0, 0.3, 0.7, 0.0))],
                  [sprite('laser_fire', 1.0, 2.5)])


def laser_embers():
    return system(380, [stream(90, FIRE + 0.05, 1.6)],
                  [sphere(0, 110, bias=[1, 1, 0]), offset([0, 0, 2]),
                   velocity([-20, -20, 70], [20, 20, 190]), pfx.speed_scale(),
                   *pfx.life(rand(0.9, 1.6)), init_float(F_RADIUS, rand(0.8, 1.8))],
                  [move((0, 0, 20), 0.04), DECAY, ALPHA_RESET, fade_in(0.1), fade_out(0.5), twinkle(5.0, 6, 14), TINT,
                   white_hot(lit(0.25))],
                  [trails('fx_dot', 1.0, 4.0, max_length=10.0)],
                  forces=[turbulence(60)])


def laser_debris():
    return sparks([(150, FIRE)], 8, (200, 600), (80, 300), 650, (0.4, 1.2), max_length=36.0, hot=0.5)


def laser_heat():
    # Heat haze (refraction, normal map) over the burning floor.
    return system(40, [stream(8, FIRE, 1.4)],
                  [sphere(0, 60, bias=[1, 1, 0]), offset([0, 0, 10], [0, 0, 40]), velocity([0, 0, 20], [0, 0, 50]),
                   *pfx.life(rand(1.2, 1.8)), init_float(F_RADIUS, rand(40, 70)), ROLL],
                  [move(), DECAY, grow(0.8, 1.4), ALPHA_RESET, fade_in(0.3), fade_out(0.5)],
                  [{'_class': 'C_OP_RenderSprites', 'm_vecTexturesInput': [{'m_hTexture': R(tex('laser_haze_nrm'))}],
                    'm_bRefract': True, 'm_flRefractAmount': lit(0.05), 'm_nRefractBlurRadius': 0,
                    'm_nRefractBlurType': 'BLURFILTER_BOX', 'm_bGammaCorrectVertexColors': False,
                    'm_flRadiusScale': pfx.SIZE}])


def laser_smoke():
    return system(90, [stream(30, FIRE + 0.4, 0.7)],
                  [sphere(0, 80, bias=[1, 1, 0.2]), offset([0, 0, 6], [0, 0, 24]),
                   velocity([-12, -12, 25], [12, 12, 60]), pfx.speed_scale(),
                   *pfx.life(rand(1.4, 2.2)), init_float(F_RADIUS, rand(22, 34)), ROLL,
                   init_float(F_ROLL_SPEED, rand(-0.5, 0.5)), init_float(F_ALPHA, rand(0.2, 0.34))],
                  [move((0, 0, 10), 0.06), SPIN, DECAY, grow(1.0, 2.3, 0.35), ALPHA_RESET, fade_in(0.2), fade_out(0.6),
                   TINT, mix_color([0.13, 0.12, 0.115], 0.88)],
                  [sprite('zeus_smoke', 1.0, 1.0, blend=ALPHA)])


LASER = {
    'killfx_orbital_laser_v1': orbital_laser,
    laser_name('target'): laser_target,
    laser_name('reticle'): laser_reticle,
    laser_name('converge'): laser_converge,
    laser_name('beam'): laser_beam,
    laser_name('spiral'): laser_spiral,
    laser_name('impact'): laser_impact,
    laser_name('shock'): laser_shock,
    laser_name('ground'): laser_ground,
    laser_name('flames'): laser_flames,
    laser_name('embers'): laser_embers,
    laser_name('debris'): laser_debris,
    laser_name('heat'): laser_heat,
    laser_name('smoke'): laser_smoke,
}

SYSTEMS = {**ZEUS, **LASER}


# ================================================================== textures
def polar(size):
    x, y = grid(size)
    dx, dy = x * 2 - 1, y * 2 - 1
    return dx, dy, np.hypot(dx, dy), np.arctan2(dy, dx)


def angular_noise(theta, kmin, kmax, seed, falloff=0.8):
    rng = np.random.default_rng(seed)
    out = np.zeros_like(theta)
    for k in range(kmin, kmax + 1):
        out += np.cos(k * theta + rng.uniform(0, math.tau)) * k ** -falloff * rng.uniform(0.5, 1.0)
    return out / (np.abs(out).max() + 1e-6)


def periodic_noise(n, fx, fy, seed):
    """Tileable (both axes) band-limited noise in 0..1; fx / fy = frequency radius in cycles per tile."""
    rng = np.random.default_rng(seed)
    k = np.fft.fftfreq(n) * n
    kx, ky = np.meshgrid(k, k)
    spectrum = np.exp(-((kx / fx) ** 2 + (ky / fy) ** 2)) * (rng.normal(size=(n, n)) + 1j * rng.normal(size=(n, n)))
    spectrum[0, 0] = 0
    f = np.real(np.fft.ifft2(spectrum))
    f = (f - f.min()) / (f.max() - f.min() + 1e-9)
    return f.astype(np.float32)


def blur(a, radius):
    img = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8), 'L').filter(ImageFilter.GaussianBlur(radius))
    return np.asarray(img, np.float32) / 255.0


WHITE = (1.0, 1.0, 1.0)


def draw_glow(p, size=128):
    _, _, r, _ = polar(size)
    a = 0.65 * np.exp(-(r / 0.36) ** 2) + 0.35 * np.exp(-r / 0.16)
    pfx.save(p, WHITE, a * smoothstep(1.0, 0.85, r), size)


def draw_flare(p, size=128):
    dx, dy, r, th = polar(size)
    rng = np.random.default_rng(5)
    a = np.exp(-(r / 0.07) ** 2) + 0.45 * np.exp(-r / 0.2)
    rays = np.zeros_like(r)
    for i in range(14):
        ang = (i / 4) * math.pi / 2 if i < 4 else rng.uniform(0, math.tau)
        width = 0.012 if i < 4 else rng.uniform(0.006, 0.012)
        length = 0.95 if i < 4 else rng.uniform(0.3, 0.7)
        along = dx * math.cos(ang) + dy * math.sin(ang)
        perp = -dx * math.sin(ang) + dy * math.cos(ang)
        rays += np.exp(-(perp / (width * (1 + 2 * np.abs(along)))) ** 2) * np.exp(-np.abs(along) / (length * 0.35)) * \
            (1.0 if i < 4 else 0.5)
    a = np.clip(a + 0.8 * rays, 0, 1) * smoothstep(1.0, 0.8, r)
    pfx.save(p, WHITE, a, size)


def draw_dot(p, size=64):
    _, _, r, _ = polar(size)
    a = np.exp(-(r / 0.35) ** 2) * 0.7 + np.exp(-(r / 0.15) ** 2) * 0.5
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(1.0, 0.8, r), size)


def draw_mote(p, size=64):
    dx, dy, r, _ = polar(size)
    core = np.exp(-(r / 0.1) ** 2)
    glow = np.exp(-(r / 0.35) ** 2) * 0.35
    rays = (np.exp(-(dx / 0.03) ** 2) * np.exp(-np.abs(dy) / 0.4) + np.exp(-(dy / 0.03) ** 2) * np.exp(-np.abs(dx) / 0.4))
    diag = (np.exp(-((dx - dy) / 0.04) ** 2) + np.exp(-((dx + dy) / 0.04) ** 2)) * np.exp(-r / 0.22) * 0.4
    pfx.save(p, WHITE, np.clip(core + glow + 0.9 * rays + diag, 0, 1) * smoothstep(1.0, 0.85, r), size)


def draw_ring(p, size=256):
    # Electric shockwave: jagged bright ring, crackling brightness along it, soft inner wake.
    _, _, r, th = polar(size)
    R0 = 0.8
    d = r - (R0 + 0.022 * angular_noise(th, 6, 18, 1) + 0.008 * angular_noise(th, 30, 80, 2))
    bright = 0.55 + 0.45 * (0.5 + 0.5 * angular_noise(th, 3, 12, 3))
    crackle = 0.5 + 0.5 * angular_noise(th, 40, 120, 4, 0.3)
    ring = np.exp(-(d / 0.012) ** 2) * (0.75 + 0.25 * crackle)
    halo = np.exp(-(d / 0.055) ** 2) * 0.4
    wake = np.where(d < 0, np.exp(d / 0.18), 0) * 0.25 * (0.6 + 0.4 * crackle)
    # thin filaments shooting out of the ring
    fil = np.where(d > 0, np.exp(-d / 0.05), 0) * np.clip(angular_noise(th, 60, 140, 5, 0.2), 0, 1) ** 3 * 0.8
    a = np.clip((ring + halo + wake + fil) * bright, 0, 1) * smoothstep(1.0, 0.94, r)
    pfx.save(p, WHITE, a, size)


def draw_shock(p, size=256):
    _, _, r, th = polar(size)
    R0 = 0.84
    d = r - R0 - 0.01 * angular_noise(th, 4, 10, 9)
    ring = np.exp(-(d / 0.022) ** 2)
    outer = np.exp(-(d / 0.06) ** 2) * 0.35
    wake = np.where(d < 0, np.exp(d / 0.26), 0) * 0.32 * (0.75 + 0.25 * angular_noise(th, 20, 60, 10))
    a = np.clip(ring + outer + wake, 0, 1) * smoothstep(1.0, 0.95, r)
    pfx.save(p, WHITE, a, size)


def lichtenberg_segments(seed):
    rng = np.random.default_rng(seed)
    segs = []

    def walk(x, y, ang, length, width, depth):
        while length > 0 and width > 0.6:
            step = rng.uniform(0.012, 0.028)
            radial = math.atan2(y, x) if (x or y) else ang
            ang += rng.normal(0, 0.45)
            ang += 0.32 * math.atan2(math.sin(radial - ang), math.cos(radial - ang))
            nx, ny = x + step * math.cos(ang), y + step * math.sin(ang)
            if math.hypot(nx, ny) > 0.94:
                break
            segs.append((x, y, nx, ny, width))
            x, y = nx, ny
            length -= step
            width *= 0.982
            if depth < 6 and rng.random() < 0.15:
                walk(x, y, ang + rng.choice([-1, 1]) * rng.uniform(0.35, 1.1), length * rng.uniform(0.3, 0.75),
                     width * 0.62, depth + 1)

    n = 9
    for i in range(n):
        walk(0.0, 0.0, i / n * math.tau + rng.uniform(-0.25, 0.25), rng.uniform(1.3, 1.9), 15.0, 0)
    return segs


def draw_lichtenberg(p, size=512):
    n = size * SS
    img = Image.new('L', (n, n), 0)
    draw = ImageDraw.Draw(img)
    for x0, y0, x1, y1, w in lichtenberg_segments(7):
        c = lambda v: (v * 0.5 + 0.5) * n  # noqa: E731
        draw.line([(c(x0), c(y0)), (c(x1), c(y1))], fill=int(min(255, 140 + w * 9)), width=max(1, int(round(w))))
    core = np.asarray(img, np.float32) / 255.0
    _, _, r, _ = polar(size)
    a = core + 1.4 * blur(core, 14) + 0.9 * blur(core, 48) + 0.55 * np.exp(-(r / 0.16) ** 2)
    a = np.clip(a, 0, 1) * smoothstep(1.0, 0.9, r)
    pfx.save(p, WHITE, a, size)


def draw_scorch(p, size=256):
    n = size * SS
    _, _, r, th = polar(size)
    noise = pfx.fbm(n, 31, base=4, octaves=5)
    streak = 0.5 + 0.5 * angular_noise(th, 18, 70, 12, 0.5)
    a = smoothstep(1.0, 0.25, r + (noise - 0.5) * 0.55 + (streak - 0.5) * 0.25 * r)
    a *= 0.55 + 0.45 * noise
    a = np.clip(a * (0.75 + 0.35 * smoothstep(0.7, 0.0, r)), 0, 1) * smoothstep(1.0, 0.92, r)
    pfx.save(p, (1.0, 1.0, 1.0), a, size)


def draw_smoke(p, size=128):
    n = size * SS
    _, _, r, _ = polar(size)
    n1 = pfx.fbm(n, 41, base=3, octaves=5)
    n2 = pfx.fbm(n, 43, base=5, octaves=4)
    a = smoothstep(1.0, 0.15, r + (n1 - 0.5) * 0.9) * (0.4 + 0.6 * smoothstep(0.25, 0.8, n2))
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(1.0, 0.9, r), size)


def draw_bolt(p, size=128):
    # Rope texture: U across the rope (x), V along it (y, tileable).
    n = size * SS
    x, _ = grid(size)
    var = periodic_noise(n, 2.0, 6.0, 51)
    u = np.abs(x - 0.5)
    core = np.exp(-(u / 0.07) ** 2)
    halo = np.exp(-(u / 0.22) ** 2) * (0.25 + 0.3 * var)
    pfx.save(p, WHITE, np.clip(core + halo, 0, 1) * smoothstep(0.5, 0.42, u), size)


def draw_laser_core(p, size=64):
    x, _ = grid(size)
    u = np.abs(x - 0.5)
    a = np.exp(-(u / 0.16) ** 2) * 0.85 + np.exp(-(u / 0.06) ** 2) * 0.4
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(0.5, 0.4, u), size)


def draw_laser_glow(p, size=64):
    x, _ = grid(size)
    u = np.abs(x - 0.5)
    a = 0.75 * np.exp(-(u / 0.22) ** 2) + 0.35 * np.exp(-u / 0.08)
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(0.5, 0.35, u), size)


def draw_laser_energy(p, size=256):
    # Streaky plasma band (streaks run along the beam), tileable along V.
    n = size * SS
    x, _ = grid(size)
    u = np.abs(x - 0.5)
    streak = periodic_noise(n, 10.0, 1.5, 61)
    fine = periodic_noise(n, 24.0, 3.0, 62)
    band = smoothstep(0.5, 0.22, u)
    a = band * (0.2 + 0.8 * np.clip(streak * 1.25 - 0.15, 0, 1) ** 1.6 * (0.6 + 0.4 * fine)) + \
        0.5 * np.exp(-(u / 0.1) ** 2)
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(0.5, 0.44, u), size)


def draw_reticle(p, size=256):
    dx, dy, r, th = polar(size)
    deg = (np.degrees(th) + 360) % 360
    px = 2.0 / (size * SS)
    lines = np.zeros_like(r)
    # outer ring with 4 gaps at the diagonals
    gap = np.abs(((deg - 45) % 90) - 45) > 12
    lines += np.exp(-((r - 0.88) / 0.012) ** 2) * gap
    # dashed inner ring
    lines += np.exp(-((r - 0.62) / 0.008) ** 2) * (np.sin(th * 24) > -0.1)
    # 24 ticks, longer every 90 degrees
    tick_ang = np.abs(((deg + 7.5) % 15) - 7.5)
    major = np.abs(((deg + 45) % 90) - 45) < 3
    tick_len = np.where(major, 0.12, 0.06)
    lines += (tick_ang * np.pi / 180 * r < 0.006) * (r > 0.80 - tick_len) * (r < 0.80)
    # inward pointers on the cardinal axes
    for ang in (0, 90, 180, 270):
        a = math.radians(ang)
        along = dx * math.cos(a) + dy * math.sin(a)
        perp = np.abs(-dx * math.sin(a) + dy * math.cos(a))
        lines += (along > 0.92) * (along < 0.99) * (perp < (along - 0.92) * 0.8)
    # crosshair with a hole in the middle + center ring
    lines += (np.abs(dy) < 0.006) * (np.abs(dx) > 0.12) * (np.abs(dx) < 0.45)
    lines += (np.abs(dx) < 0.006) * (np.abs(dy) > 0.12) * (np.abs(dy) < 0.45)
    lines += np.exp(-((r - 0.07) / 0.008) ** 2)
    lines = np.clip(lines, 0, 1)
    a = np.clip(lines + 0.6 * blur(lines, 10) + 0.08 * np.exp(-(r / 0.5) ** 2), 0, 1) * smoothstep(1.0, 0.97, r)
    del px
    pfx.save(p, WHITE, a, size)


def draw_burnring(p, size=256):
    n = size * SS
    _, _, r, th = polar(size)
    R0 = 0.74
    noise = pfx.fbm(n, 71, base=5, octaves=5)
    tongues = np.clip(angular_noise(th, 14, 50, 72, 0.6), 0, 1)
    d = r - R0
    width = 0.06 + 0.03 * noise
    ring = np.exp(-(d / width) ** 2)
    out = np.where(d > 0, smoothstep(0.05 + 0.18 * tongues, 0.0, d), 0) * (0.4 + 0.6 * noise)
    inner = np.where(d < 0, np.exp(d / 0.09), 0) * 0.45
    a = (ring * (0.55 + 0.45 * noise) + 0.8 * out + inner) * (0.7 + 0.3 * noise)
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(1.0, 0.94, r), size)


def draw_melt(p, size=256):
    # Molten crater: hot center + glowing crack network (voronoi edges).
    n = size * SS
    dx, dy, r, _ = polar(size)
    rng = np.random.default_rng(81)
    pts = []
    while len(pts) < 60:                       # blue-noise cells (no sliver cells)
        a_, r_ = rng.uniform(0, math.tau), math.sqrt(rng.uniform(0, 1)) * 0.98
        q = (math.cos(a_) * r_, math.sin(a_) * r_)
        if all(math.hypot(q[0] - o[0], q[1] - o[1]) > 0.17 for o in pts):
            pts.append(q)
        if rng.random() < 0.002:
            break
    pts = np.array(pts)
    d = np.sqrt((dx[..., None] - pts[:, 0]) ** 2 + (dy[..., None] - pts[:, 1]) ** 2)
    d.sort(axis=-1)
    edge = np.exp(-((d[..., 1] - d[..., 0]) / 0.018) ** 2)
    noise = pfx.fbm(n, 82, base=4, octaves=4)
    center = np.exp(-(r / 0.42) ** 2)
    a = (0.7 * center + 0.85 * edge * smoothstep(0.9, 0.2, r)) * (0.65 + 0.35 * noise)
    pfx.save(p, WHITE, np.clip(a, 0, 1) * smoothstep(1.0, 0.85, r), size)


def draw_fire(p, size=128):
    # Flame lick: soft blob at the bottom that narrows into a wavy tip (y grows downward).
    n = size * SS
    x, y = grid(size)
    noise = pfx.fbm(n, 91, base=4, octaves=5)
    wob = pfx.fbm(n, 92, base=2, octaves=3) - 0.5
    s = np.clip((y - 0.08) / 0.62, 0, 1)                 # 0 at the tip, 1 at the base
    xx = x - 0.5 - wob * 0.18 * (1 - s)
    width = 0.05 + 0.2 * s ** 0.8
    a = np.exp(-(xx / width) ** 2 - np.clip((y - 0.68) / 0.16, 0, None) ** 2)
    a *= smoothstep(0.04, 0.3, y)
    a *= 0.5 + 0.5 * noise
    a = np.clip(a * 1.25, 0, 1) * smoothstep(0.5, 0.42, np.abs(x - 0.5)) * smoothstep(1.0, 0.92, y)
    pfx.save(p, WHITE, a, size)


def draw_haze_nrm(p, size=128):
    # Tangent-space normal map for the refract renderer (R = +x, G = +y down, alpha = strength).
    n = size * SS
    _, _, r, _ = polar(size)
    h = pfx.fbm(n, 101, base=3, octaves=4)
    window = smoothstep(1.0, 0.3, r)
    gy, gx = np.gradient(h * window)
    k = 6.0 * n / 128
    nx, ny = -gx * k, -gy * k
    nz = np.ones_like(nx)
    ln = np.sqrt(nx ** 2 + ny ** 2 + nz ** 2)
    rgb = np.dstack([nx / ln * 0.5 + 0.5, ny / ln * 0.5 + 0.5, nz / ln * 0.5 + 0.5])
    pfx.save(p, rgb, window, size)


TEXTURES = {
    'zeus_glow': (draw_glow, 128),
    'zeus_flare': (draw_flare, 128),
    'zeus_ring': (draw_ring, 256),
    'zeus_lichtenberg': (draw_lichtenberg, 512),
    'zeus_scorch': (draw_scorch, 256),
    'zeus_smoke': (draw_smoke, 128),
    'zeus_mote': (draw_mote, 64),
    'zeus_bolt': (draw_bolt, 128),
    'fx_dot': (draw_dot, 64),
    'laser_core': (draw_laser_core, 64),
    'laser_glow': (draw_laser_glow, 64),
    'laser_energy': (draw_laser_energy, 256),
    'laser_reticle': (draw_reticle, 256),
    'laser_shock': (draw_shock, 256),
    'laser_burnring': (draw_burnring, 256),
    'laser_melt': (draw_melt, 256),
    'laser_fire': (draw_fire, 128),
    'laser_haze_nrm': (draw_haze_nrm, 128),
}


class _Vtex(str):
    """pfx.VTEX with a Box mip chain (thin rings alias without mips) and linear colour space
    for the normal map. pfx.run formats VTEX % {...} per texture."""

    def __mod__(self, values):
        values = dict(values)
        if '_nrm' in values['src']:
            values['space'] = 'linear'
        return str.__mod__(str(self).replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"'), values)


pfx.VTEX = _Vtex(pfx.VTEX)

if __name__ == '__main__':
    pfx.run(GROUP, __file__, SYSTEMS, TEXTURES)
