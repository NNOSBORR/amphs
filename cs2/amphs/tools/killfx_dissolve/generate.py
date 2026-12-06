"""Custom kill effects, group `dissolve` (misc > kill effects > custom). Read ../killfx_common/CONTRACT.md.

  disintegrate  killfx_dissolve_ash_v1     Thanos snap: the corpse crumbles into ash bottom -> top
  glitch        killfx_dissolve_glitch_v1  digital death: body breaks into flickering RGB-split pixels

Both are BOUND effects that emit from the victim's skinned body surface. Recipe = Valve's own
zeus ash effect (particles/blood_impact/impact_taser_bodyfx_ashes.vpcf) and our soul fade:
the stock character snapshot character_taser_bodyfx.vsnap (1440 points laid over the shared
CS2 character skeleton, bind pose z -1..78) is loaded on a CP and skinned to the bound pawn.

Control points (C++ must provide):
  CP0 = entity binding to the victim pawn (same call as soul fade: attach type 1, no attachment)
        -> skinning entity (C_INIT_InitSkinnedPositionFromCPSnapshot m_nControlPointNumber = 0)
  CP6 = ALSO entity-bound to the victim pawn. It hosts the snapshot (m_nSnapshotControlPoint = 6).
        Soul fade binds its snapshot CP (CP1) too, so we mirror that on CP6 to keep CP1 free.
  CP1 = tint, CP2 = (size, density), CP3 = (duration, speed), CP4 = killer eye, CP5 = 0 (contract).
  CP4 matters: the ash wind blows AWAY from the killer.

Menu / C++ table data:
  disintegrate  root killfx_dissolve_ash_v1     life_ms 3700  default tint (255, 128, 48) ember orange
  glitch        root killfx_dissolve_glitch_v1  life_ms 2200  default tint (0, 230, 255) cyan
                (magenta / blue chromatic fringes and the datamosh blocks are fixed colours)

Body-relative timing: every particle reads its own BIND-POSE position from the snapshot
(C_INIT_InitFromCPSnapshot attribute 0 -> scratch vec 17). Its z (0..76) is pose independent, so
the ash sweep runs feet -> head along the body even when the ragdoll is lying on the floor.
Particles are created at t=0, stay glued to the skin (C_OP_MovementSkinnedPositionFromCPSnapshot,
interpolation 1) and invisible until their release time, then peel off. Init and movement read
the snapshot SEQUENTIALLY (default, m_bRandom false) so index i is the same vertex in every op.

Particle attribute slots used as scratch (CS2 particles.dll attribute table):
  17 scratch vec   bind-pose position     30 scratch vec 2  (0,0,bind z) band key (glitch)
  18 scratch f1    appear / release time  26 scratch f2     normalized post-release age u
  27 scratch f3    seconds since release  10 trail length, 12 yaw, 20 pitch, 5 roll speed:
  unused by screen-aligned sprites without SpinUpdate -> extra scratch floats.
"""
from pathlib import Path
import math
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import pfx  # noqa: E402
from pfx import R, lit, rand, cp_comp, vec, vcomp, init_float, life, TINT, sprites, system, child, count  # noqa: E402

TEX = 'materials/particles/amphs_killfx_dissolve'
SNAPSHOT = 'particles/characters/models/shared/character_fx/character_taser_bodyfx.vsnap'
SNAP_CP = 6
SNAP_POINTS = 1440
CHEST_POINT = 269            # snapshot vertex on the sternum (bind pose 5.5, 0.9, 51.5)
SCALE = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
ADD = 'PARTICLE_SET_ADD_TO_INITIAL_VALUE'

# ------------------------------------------------------------------ float input helpers
def pfloat(attr, **kw):
    d = {'m_nType': 'PF_TYPE_PARTICLE_FLOAT', 'm_nScalarAttribute': attr}
    d.update(kw)
    return d


def pinit(attr):
    return {'m_nType': 'PF_TYPE_PARTICLE_INITIAL_FLOAT', 'm_nScalarAttribute': attr}


def vcompf(attr, comp):
    return {'m_nType': 'PF_TYPE_PARTICLE_VECTOR_COMPONENT', 'm_nVectorAttribute': attr, 'm_nVectorComponent': comp}


def age():
    return {'m_nType': 'PF_TYPE_PARTICLE_AGE'}


def remap(inp, i0, i1, o0, o1):
    d = dict(inp)
    d.update({'m_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(i0), 'm_flInput1': float(i1),
              'm_flOutput0': float(o0), 'm_flOutput1': float(o1)})
    return d


def notched(inp, lo, hi, inside, outside):
    """Step function: inside [lo, hi] -> inside, else outside."""
    d = dict(inp)
    d.update({'m_nMapType': 'PF_MAP_TYPE_NOTCHED', 'm_flNotchedRangeMin': float(lo), 'm_flNotchedRangeMax': float(hi),
              'm_flNotchedOutputInside': float(inside), 'm_flNotchedOutputOutside': float(outside)})
    return d


def noise(attr, scale, rate):
    """Perlin noise 0..1 sampled at vector attribute `attr`, scrolled over time by `rate`."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nNoiseInputVectorAttribute': attr,
            'm_flNoiseScale': float(scale), 'm_vecNoiseOffsetRate': [float(c) for c in rate],
            'm_flNoiseOutputMin': 0.0, 'm_flNoiseOutputMax': 1.0}


def expr(op, a, b, out):
    """Per-frame field[out] = a <op> b (C_OP_SetAttributeToScalarExpression)."""
    return {'_class': 'C_OP_SetAttributeToScalarExpression', 'm_nExpression': f'SCALAR_EXPRESSION_{op}',
            'm_flInput1': a, 'm_flInput2': b, 'm_nOutputField': out}


def scale_color(f):
    """field 6 *= (f, f, f) - placed after TINT."""
    return {'_class': 'C_OP_SetVec', 'm_nOutputField': 6, 'm_nSetMethod': 'PARTICLE_SET_SCALE_CURRENT_VALUE',
            'm_InputValue': vcomp(f, f, f)}


# ------------------------------------------------------------------ snapshot building blocks
def snap_system(max_particles, emitters, initializers, operators, renderers, **extra):
    return system(max_particles, emitters, initializers, operators, renderers,
                  m_hSnapshot=R(SNAPSHOT), m_nSnapshotControlPoint=SNAP_CP, **extra)


def skin_init(random=False, start=None):
    d = {'_class': 'C_INIT_InitSkinnedPositionFromCPSnapshot',
         'm_nSnapshotControlPointNumber': SNAP_CP, 'm_nControlPointNumber': 0,
         'm_flBoneVelocity': 1.0, 'm_flBoneVelocityMax': 200.0}
    if random:
        d['m_bRandom'] = True
    if start is not None:
        d['m_nSnapShotStartPoint'] = start
    return d


def bind_pose_init():
    """field 17 = raw (bind pose) snapshot position of the same vertex."""
    return {'_class': 'C_INIT_InitFromCPSnapshot', 'm_nControlPointNumber': SNAP_CP,
            'm_nAttributeToRead': 0, 'm_nAttributeToWrite': 17}


def skin_follow(interp):
    return {'_class': 'C_OP_MovementSkinnedPositionFromCPSnapshot',
            'm_nSnapshotControlPointNumber': SNAP_CP, 'm_nControlPointNumber': 0,
            'm_flInterpolation': interp}


def instant(n):
    return [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n)}]


def burst_timeline(sweep, jitter, post_life):
    """Release time (field 18) = bind z mapped feet->head over `sweep` s + jitter, x CP3.x.
    Lifetime = release + post_life (x CP3.x)."""
    return [
        init_float(18, remap(vcompf(17, 2), 0.0, 76.0, 0.0, sweep)),
        init_float(18, rand(0.0, jitter), ADD),
        init_float(18, cp_comp(3, 0), SCALE),
        *life(post_life),
        init_float(1, pfloat(18), ADD),
    ]


def release_clock():
    """27 = seconds since release, 26 = normalized post-release age u (<0 before release)."""
    return [
        expr('SUBTRACT', age(), pfloat(18), 27),
        expr('SUBTRACT', pfloat(1), pfloat(18), 26),
        expr('DIVIDE', pfloat(27), pfloat(26), 26),
    ]


def ash_forces(lift_wind=1.0, curl=1.0):
    return [
        {'_class': 'C_OP_CurlNoiseForce', 'm_nNoiseType': 'PARTICLE_DIR_NOISE_CURL',
         'm_vecNoiseFreq': [0.024, 0.022, 0.026], 'm_vecNoiseScale': [70.0 * curl, 70.0 * curl, 45.0 * curl],
         'm_vecOffsetRate': [3.0, 4.0, 6.0]},
        # wind blowing the ash AWAY from the killer (CP4), horizontal only, constant strength
        {'_class': 'C_OP_AttractToControlPoint', 'm_vecComponentScale': [1.0, 1.0, 0.0],
         'm_fForceAmount': cp_comp(3, 1, -95.0 * lift_wind), 'm_fFalloffPower': 0.0,
         'm_TransformInput': {'m_nType': 'PT_TYPE_CONTROL_POINT', 'm_nControlPoint': 4}},
        {'_class': 'C_OP_TurbulenceForce', 'm_flNoiseCoordScale0': 0.06, 'm_flNoiseCoordScale1': 0.2,
         'm_vecNoiseAmount0': [22.0 * curl, 22.0 * curl, 14.0 * curl], 'm_vecNoiseAmount1': [8.0, 8.0, 8.0]},
    ]


SWEEP = 1.55
JITTER = 0.22


# ------------------------------------------------------------------ disintegrate
def ash():
    """Hero layer: dark ash flakes peel off the body feet -> head, glow tint-hot for a moment, cool to
    tinted charcoal and blow away from the killer while tumbling."""
    n = 720
    return snap_system(
        int(n * 2.5) + 8, instant(n),
        [skin_init(), bind_pose_init(), *burst_timeline(SWEEP, JITTER, rand(1.0, 1.65)),
         init_float(3, rand(0.8, 2.3)),
         init_float(4, rand(0, 360)), init_float(5, rand(-3.5, 3.5)),
         init_float(12, rand(0.09, 0.22)),                      # charcoal brightness
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 15}],
        [*release_clock(),
         {'_class': 'C_OP_BasicMovement', 'm_Gravity': vcomp(lit(0), lit(0), cp_comp(3, 1, 34.0)), 'm_fDrag': lit(0.05)},
         skin_follow(remap(pfloat(27), 0.0, 0.14, 1.0, 0.0)),
         {'_class': 'C_OP_SpinUpdate'},
         expr('MUL', remap(pfloat(26), 0.0, 0.04, 0.0, 1.0), remap(pfloat(26), 0.5, 1.0, 1.0, 0.0), 7),
         expr('MUL', pinit(3), remap(pfloat(26), 0.0, 1.0, 1.0, 0.4), 3),
         # heat: 1 at release -> charcoal (field 12) over the first quarter of the drift
         expr('MAX', remap(pfloat(26), 0.0, 0.22, 1.0, 0.0), pfloat(12), 20),
         TINT,
         scale_color(pfloat(20)),
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_flakes.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA', overbright=1.6)],
        children=['killfx_dissolve_ash_embers_v1', 'killfx_dissolve_ash_dust_v1',
                  'killfx_dissolve_ash_fall_v1', 'killfx_dissolve_ash_motes_v1'],
        m_ForceGenerators=ash_forces())


def ash_embers():
    """Burning front: hot tinted points crawl over the skin just BEFORE their vertex releases,
    then flick off upward and die quickly. Same sequential vertices as the first flakes."""
    n = 420
    return snap_system(
        int(n * 2.5) + 8, instant(n),
        [skin_init(), bind_pose_init(), *burst_timeline(SWEEP, JITTER, rand(0.3, 0.7)),
         init_float(3, rand(0.45, 1.1))],
        [*release_clock(),
         {'_class': 'C_OP_BasicMovement', 'm_Gravity': vcomp(lit(0), lit(0), cp_comp(3, 1, 75.0)), 'm_fDrag': lit(0.07)},
         skin_follow(remap(pfloat(27), 0.0, 0.1, 1.0, 0.0)),
         expr('MUL', remap(pfloat(27), -0.24, -0.04, 0.0, 1.0), remap(pfloat(26), 0.2, 1.0, 1.0, 0.0), 7),
         expr('MUL', pinit(3), remap(pfloat(26), 0.0, 1.0, 1.3, 0.25), 3),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_glow.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', radius=cp_comp(2, 0, 4.0),
                 alpha=0.22, overbright=1.5),
         sprites(f'{TEX}/ash_ember.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=3.2)],
        m_ForceGenerators=ash_forces(1.1, 1.3))


def ash_dust():
    """Soft dark dust clouds released along the sweep - gives the crumble volume."""
    n = 90
    return snap_system(
        int(n * 2.5) + 4, instant(n),
        [skin_init(), bind_pose_init(), *burst_timeline(SWEEP, JITTER, rand(1.1, 1.8)),
         init_float(3, rand(4.0, 7.0)),
         init_float(4, rand(0, 360)), init_float(5, rand(-0.6, 0.6))],
        [*release_clock(),
         {'_class': 'C_OP_BasicMovement', 'm_Gravity': vcomp(lit(0), lit(0), cp_comp(3, 1, 18.0)), 'm_fDrag': lit(0.06)},
         skin_follow(remap(pfloat(27), 0.0, 0.2, 1.0, 0.0)),
         {'_class': 'C_OP_SpinUpdate'},
         expr('MUL', remap(pfloat(26), 0.0, 0.15, 0.0, 0.32), remap(pfloat(26), 0.4, 1.0, 1.0, 0.0), 7),
         expr('MUL', pinit(3), remap(pfloat(26), 0.0, 1.0, 0.7, 2.9), 3),
         TINT,
         scale_color(lit(0.3)),
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_dust.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA')],
        m_ForceGenerators=ash_forces(0.7, 0.8))


def ash_fall():
    """Heavy flakes that drop instead of flying: they settle on the floor into a small ash pile."""
    n = 140
    return snap_system(
        int(n * 2.5) + 4, instant(n),
        [skin_init(), bind_pose_init(), *burst_timeline(SWEEP, JITTER, rand(1.3, 1.9)),
         init_float(3, rand(0.9, 2.0)),
         init_float(4, rand(0, 360)), init_float(5, rand(-2.5, 2.5)),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 15}],
        [*release_clock(),
         {'_class': 'C_OP_BasicMovement', 'm_Gravity': vcomp(lit(0), lit(0), cp_comp(3, 1, -260.0)), 'm_fDrag': lit(0.04)},
         skin_follow(remap(pfloat(27), 0.0, 0.1, 1.0, 0.0)),
         {'_class': 'C_OP_SpinUpdate'},
         expr('MUL', remap(pfloat(26), 0.0, 0.04, 0.0, 1.0), remap(pfloat(26), 0.7, 1.0, 1.0, 0.0), 7),
         expr('MAX', remap(pfloat(26), 0.0, 0.15, 1.0, 0.0), lit(0.12), 20),
         TINT,
         scale_color(pfloat(20)),
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_flakes.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA', overbright=1.4)],
        m_ForceGenerators=[{'_class': 'C_OP_TurbulenceForce', 'm_flNoiseCoordScale0': 0.1, 'm_flNoiseCoordScale1': 0.3,
                            'm_vecNoiseAmount0': [40.0, 40.0, 10.0], 'm_vecNoiseAmount1': [10.0, 10.0, 4.0]}],
        m_Constraints=[{'_class': 'C_OP_WorldTraceConstraint',
                        'm_nCollisionMode': 'COLLISION_MODE_PER_PARTICLE_TRACE',
                        'm_nCollisionModeMin': 'COLLISION_MODE_PER_PARTICLE_TRACE',
                        'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC', 'm_CollisionGroupName': 'DEBRIS',
                        'm_bWorldOnly': True, 'm_flBounceAmount': lit(0.05), 'm_flSlideAmount': lit(0.15)}])


def ash_motes():
    """Bright tinted specks that keep rising off the body while it crumbles (continuous, random vertices)."""
    rate = 40
    return snap_system(
        int(rate * 1.8 * 2.5 * 1.2) + 8,
        [{'_class': 'C_OP_ContinuousEmitter', 'm_flStartTime': lit(0.1),
          'm_flEmissionDuration': cp_comp(3, 0, SWEEP), 'm_flEmitRate': count(rate)}],
        [skin_init(random=True), *life(rand(0.9, 1.6)),
         init_float(3, rand(0.5, 1.2)),
         {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec([-10, -10, 18]),
          'm_LocalCoordinateSystemSpeedMax': vec([10, 10, 45])},
         pfx.speed_scale()],
        [{'_class': 'C_OP_BasicMovement', 'm_Gravity': vcomp(lit(0), lit(0), cp_comp(3, 1, 30.0)), 'm_fDrag': lit(0.03)},
         {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.12},
         {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.45},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 1.0, 'm_flEndScale': 0.3},
         {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -7.0, 'm_RateMax': 7.0,
          'm_FrequencyMin': 3.0, 'm_FrequencyMax': 9.0},
         TINT,
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_spark.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=3.0)],
        m_ForceGenerators=ash_forces(0.8, 1.0))


# ------------------------------------------------------------------ glitch
def glitch():
    """Body pixels: square voxels appear on the skin at random times, flicker, whole horizontal
    slices (bind-pose height bands) shift sideways in steps, then they snap off - ~60% drop with
    gravity and land, the rest slide sideways band by band - and blink out. Tinted main square +
    fixed magenta/blue chromatic split drawn by a second renderer (animated fringe sheet)."""
    n = 950
    return snap_system(
        int(n * 2.5) + 8, instant(n),
        [skin_init(), bind_pose_init(),
         {'_class': 'C_INIT_InitVec', 'm_nOutputField': 30, 'm_InputValue': vcomp(lit(0), lit(0), vcompf(17, 2))},
         init_float(18, rand(0.0, 0.5)), init_float(18, cp_comp(3, 0), SCALE),           # appear time
         init_float(26, rand(0.3, 0.7)),                                                   # hold, head first
         init_float(26, remap(vcompf(17, 2), 0.0, 76.0, 0.3, 0.0), ADD),
         init_float(26, cp_comp(3, 0), SCALE),
         init_float(26, pfloat(18), ADD),                                                  # release time
         *life(rand(0.25, 0.6)), init_float(1, pfloat(26), ADD),
         init_float(3, notched(rand(0.0, 1.0), 0.0, 0.7, 1.4, 2.5)),
         init_float(10, rand(0.0, 1.0)),                                                   # behaviour pick
         init_float(12, notched(rand(0.0, 1.0), 0.0, 0.14, 2.4, 1.0))],                    # hot pixels
        [expr('SUBTRACT', age(), pfloat(26), 27),
         {'_class': 'C_OP_BasicMovement', 'm_fDrag': lit(0.03)},
         skin_follow(remap(pfloat(27), 0.0, 0.03, 1.0, 0.0)),
         # stepped slice shift (whole height band) and per-pixel jitter, only while glued
         expr('MUL', notched(noise(30, 0.13, [0, 0, 32]), 0.64, 1.0, 5.0, 0.0),
              remap(pfloat(27), -0.1, -0.08, 1.0, 0.0), 20),
         expr('MUL', notched(noise(17, 0.45, [0, 0, 55]), 0.7, 1.0, 2.2, 0.0),
              remap(pfloat(27), -0.1, -0.08, 1.0, 0.0), 5),
         {'_class': 'C_OP_SetVec', 'm_nOutputField': 0, 'm_nSetMethod': 'PARTICLE_SET_ADD_TO_CURRENT_VALUE',
          'm_InputValue': vcomp(pfloat(20), pfloat(5), lit(0))},
         # visible after its appear time, ~20% flicker-off
         expr('GT', age(), pfloat(18), 7),
         expr('MUL', pfloat(7), notched(noise(17, 0.3, [0, 0, 90]), 0.0, 0.24, 0.0, 1.0), 7),
         TINT,
         scale_color(pfloat(12)),
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/glitch_pixel.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA', overbright=2.0),
         sprites(f'{TEX}/glitch_fringe.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=1.8,
                 m_nColorBlendType='PARTICLE_COLOR_BLEND_REPLACE',
                 m_vecColorScale={'m_nType': 'PVEC_TYPE_LITERAL_COLOR', 'm_LiteralColor': [255, 255, 255]},
                 m_flAnimationRate=14.0, m_bAnimateInFPS=True)],
        children=['killfx_dissolve_glitch_slices_v1', 'killfx_dissolve_glitch_blocks_v1',
                  'killfx_dissolve_glitch_crt_v1'],
        m_ForceGenerators=[
            # fallers (behaviour < 0.6): gravity
            {'_class': 'C_OP_PerParticleForce', 'm_flForceScale': notched(pfloat(10), 0.0, 0.6, 1.0, 0.0),
             'm_vForce': vcomp(lit(0), lit(0), cp_comp(3, 1, -600.0)), 'm_nCP': 0},
            # sliders: the whole height band slides one way or the other
            {'_class': 'C_OP_PerParticleForce', 'm_flForceScale': notched(pfloat(10), 0.6, 1.0, 1.0, 0.0),
             'm_vForce': vcomp(notched(noise(30, 0.13, [0, 0, 0]), 0.5, 1.0, 340.0, -340.0), lit(0), lit(25.0)),
             'm_nCP': 0}],
        m_Constraints=[{'_class': 'C_OP_WorldTraceConstraint',
                        'm_nCollisionMode': 'COLLISION_MODE_PER_PARTICLE_TRACE',
                        'm_nCollisionModeMin': 'COLLISION_MODE_PER_PARTICLE_TRACE',
                        'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC', 'm_CollisionGroupName': 'DEBRIS',
                        'm_bWorldOnly': True, 'm_flBounceAmount': lit(0.25), 'm_flSlideAmount': lit(0.6)}])


def glitch_slices():
    """Scanline tears: thin tinted horizontal bars flashing across the body, sliding sideways."""
    rate = 55
    return snap_system(
        int(rate * 0.25 * 2.5) + 16,
        [{'_class': 'C_OP_ContinuousEmitter', 'm_flStartTime': lit(0.05),
          'm_flEmissionDuration': cp_comp(3, 0, 1.25), 'm_flEmitRate': count(rate)}],
        [skin_init(random=True), *life(rand(0.05, 0.2)),
         init_float(3, rand(9.0, 18.0)), init_float(7, rand(0.45, 0.9)),
         {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [-7.0, -7.0, -1.0], 'm_OffsetMax': [7.0, 7.0, 1.0]},
         {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec([-170, -170, 0]),
          'm_LocalCoordinateSystemSpeedMax': vec([170, 170, 0])},
         pfx.speed_scale(),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 3}],
        [{'_class': 'C_OP_BasicMovement'},
         expr('MUL', pinit(7), notched(noise(0, 0.2, [0, 0, 120]), 0.0, 0.3, 0.0, 1.0), 7),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/glitch_bar.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=1.7)])


def glitch_blocks():
    """Datamosh blocks: fixed-colour RGB-misregistered rectangles popping on the body."""
    rate = 24
    return snap_system(
        int(rate * 0.2 * 2.5) + 12,
        [{'_class': 'C_OP_ContinuousEmitter', 'm_flStartTime': lit(0.0),
          'm_flEmissionDuration': cp_comp(3, 0, 1.1), 'm_flEmitRate': count(rate)}],
        [skin_init(random=True), *life(rand(0.04, 0.16)),
         init_float(3, rand(3.0, 8.0)), init_float(7, rand(0.6, 1.0)),
         {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [-3.0, -3.0, -2.0], 'm_OffsetMax': [3.0, 3.0, 2.0]},
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 5}],
        [{'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/glitch_block.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=1.6)])


def glitch_crt():
    """Finale: CRT power-off - a tinted horizontal line flares on the chest and collapses to a dot."""
    return snap_system(
        4,
        [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(1), 'm_flStartTime': cp_comp(3, 0, 1.25)}],
        [skin_init(start=CHEST_POINT), *life(lit(0.42)), init_float(3, lit(30.0))],
        [{'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': 0.0, 'm_flEndTime': 0.18,
          'm_flStartScale': 0.25, 'm_flEndScale': 1.2, 'm_flBias': 0.75},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': 0.18, 'm_flEndTime': 1.0,
          'm_flStartScale': 1.2, 'm_flEndScale': 0.03, 'm_flBias': 0.35},
         {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.15},
         TINT,
         {'_class': 'C_OP_Decay'}],
        [sprites(f'{TEX}/ash_glow.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', radius=cp_comp(2, 0, 0.45),
                 alpha=0.6, overbright=2.0),
         sprites(f'{TEX}/glitch_crt.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=3.5)])


# ------------------------------------------------------------------ textures
SS = pfx.SS


def _poly_mask(n, pts):
    img = Image.new('L', (n, n), 0)
    ImageDraw.Draw(img).polygon([(x * n, y * n) for x, y in pts], fill=255)
    return np.asarray(img, np.float32) / 255.0


def draw_flakes(directory, frames=16, size=64):
    """16 irregular ash flakes, one per sequence (chained into one .mks via the frame string)."""
    rng = np.random.default_rng(7)
    x, y = pfx.grid(size)
    n = size * SS
    names = []
    for k in range(frames):
        verts = int(rng.integers(5, 10))
        ang = np.sort(rng.uniform(0, math.tau, verts))
        rad = rng.uniform(0.22, 0.44, verts)
        squash = rng.uniform(0.45, 1.0)
        rot = rng.uniform(0, math.tau)
        pts = []
        for a, r in zip(ang, rad):
            px, py = math.cos(a) * r, math.sin(a) * r * squash
            pts.append((0.5 + px * math.cos(rot) - py * math.sin(rot), 0.5 + px * math.sin(rot) + py * math.cos(rot)))
        mask = _poly_mask(n, pts)
        # chew the edge with noise so it reads as crumbled, not polygonal
        nz = pfx.fbm(n, 100 + k, base=8, octaves=4)
        # blurred mask = distance-ish field; thresholding it against noise chews the edge
        soft = np.asarray(Image.fromarray((mask * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(n * 0.035)),
                          np.float32) / 255.0
        alpha = pfx.smoothstep(0.45, 0.52, soft + (nz - 0.5) * 0.9)
        if rng.random() < 0.35:   # some flakes get a burnt-through hole
            hx, hy = rng.uniform(0.42, 0.58, 2)
            hole = np.hypot(x - hx, y - hy) + (pfx.fbm(n, 500 + k, base=10, octaves=2) - 0.5) * 0.08
            alpha *= pfx.smoothstep(0.035, 0.06, hole)
        shade = 0.62 + 0.38 * pfx.fbm(n, 300 + k, base=4, octaves=3)
        edge = (1 - pfx.smoothstep(0.5, 0.75, soft)) * 0.25    # slightly lighter crumbled rim
        g = np.clip(shade + edge, 0, 1)
        rgb = np.stack([g, g * 0.97, g * 0.94], -1)
        name = f'ash_flake_{k:02}.png'
        pfx.save(directory / name, rgb, alpha, size)
        names.append(name)
    return names


def multi_sequence(names, spf=1):
    """pfx.run writes 'sequence 0 / loop / frame <f> <spf>' per entry; one chained entry makes every
    png its own sequence (picked per particle with C_INIT_RandomSequence)."""
    parts = [names[0]]
    for i, nm in enumerate(names[1:], 1):
        parts.append(f' {spf}\nsequence {i}\nloop\nframe {nm}')
    return [''.join(parts)]


def draw_ember(path, size=32):
    x, y = pfx.grid(size)
    r = np.hypot(x - 0.5, y - 0.5)
    a = np.clip(np.exp(-(r / 0.09) ** 2) + 0.35 * np.exp(-(r / 0.22) ** 2), 0, 1) * pfx.smoothstep(0.5, 0.4, r)
    pfx.save(path, (1.0, 1.0, 1.0), a, size)


def draw_glow(path, size=64):
    x, y = pfx.grid(size)
    r = np.hypot(x - 0.5, y - 0.5) * 2
    a = np.clip(1 - r, 0, 1) ** 2.2
    pfx.save(path, (1.0, 1.0, 1.0), a, size)


def draw_dust(path, size=64):
    x, y = pfx.grid(size)
    n = size * SS
    nz = pfx.fbm(n, 41, base=3, octaves=5)
    r = np.hypot(x - 0.5, y - 0.5) * 2
    shape = pfx.smoothstep(1.0, 0.1, r + (nz - 0.5) * 1.1)
    a = shape * (0.3 + 0.7 * pfx.smoothstep(0.3, 0.75, nz))
    g = 0.75 + 0.25 * nz
    pfx.save(path, np.stack([g, g * 0.96, g * 0.92], -1), a, size)


def draw_spark(path, size=32):
    x, y = pfx.grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    a = (np.exp(-(r / 0.06) ** 2) + 0.3 * np.exp(-(r / 0.16) ** 2)
         + 0.8 * (np.exp(-(dx / 0.018) ** 2) * np.exp(-np.abs(dy) / 0.13) + np.exp(-(dy / 0.018) ** 2) * np.exp(-np.abs(dx) / 0.13)))
    pfx.save(path, (1.0, 1.0, 1.0), np.clip(a, 0, 1) * pfx.smoothstep(0.5, 0.42, r), size)


# glitch pixel: square 0.25..0.75 of the sprite (aligned to the 32 px grid) - fringe sheet uses the same box
PX0, PX1 = 0.25, 0.75


def _box(x, y, x0, x1, y0, y1):
    return ((x >= x0) & (x < x1) & (y >= y0) & (y < y1)).astype(np.float32)


def draw_pixel(path, size=32):
    x, y = pfx.grid(size)
    sq = _box(x, y, PX0, PX1, PX0, PX1)
    inner = _box(x, y, PX0 + 1 / 16, PX1 - 1 / 16, PX0 + 1 / 16, PX1 - 1 / 16)
    rows = (np.floor(y * size) % 2 == 0).astype(np.float32)
    g = np.where(inner > 0, 0.8 + 0.08 * rows, 1.0)
    pfx.save(path, np.stack([g, g, g], -1), sq, size)


FRINGE_FRAMES = [(4, 4, 0, 0), (6, 2, 0, 1), (1, 1, 0, 0), (2, 7, 1, 0),
                 (5, 5, 0, 0), (0, 3, 0, 0), (8, 0, -1, 0), (3, 3, 0, -1)]   # (left px, right px, left dy, right dy) @32


def draw_fringe_frames(directory, size=32):
    x, y = pfx.grid(size)
    main = _box(x, y, PX0, PX1, PX0, PX1)
    names = []
    for i, (dl, dr, yl, yr) in enumerate(FRINGE_FRAMES):
        left = _box(x, y, PX0 - dl / size, PX1 - dl / size, PX0 + yl / size, PX1 + yl / size) * (1 - main)
        right = _box(x, y, PX0 + dr / size, PX1 + dr / size, PX0 + yr / size, PX1 + yr / size) * (1 - main)
        mag = np.array([1.0, 0.0, 0.75], np.float32)
        blu = np.array([0.15, 0.45, 1.0], np.float32)
        a = np.clip(left + right, 0, 1)
        rgb = (left[..., None] * mag + right[..., None] * blu) / np.maximum(a, 1e-3)[..., None]
        name = f'glitch_fringe_{i:02}.png'
        pfx.save(directory / name, rgb, a * 0.9, size)
        names.append(name)
    return names


def draw_bar_frames(directory, size=64):
    rng = np.random.default_rng(21)
    x, y = pfx.grid(size)
    names = []
    for k in range(4):
        h = rng.uniform(0.035, 0.07)
        band = pfx.smoothstep(h, h * 0.6, np.abs(y - 0.5))
        segs = np.zeros_like(x)
        edges = np.sort(rng.uniform(0, 1, 9))
        for j in range(0, len(edges) - 1):
            if rng.random() < 0.72:
                segs += _box(x, y, edges[j], edges[j + 1], 0, 1) * rng.uniform(0.45, 1.0)
        side = pfx.smoothstep(0.0, 0.06, x) * pfx.smoothstep(1.0, 0.94, x)
        thin = pfx.smoothstep(0.012, 0.004, np.abs(y - 0.5 - rng.choice([-1, 1]) * rng.uniform(0.1, 0.18))) * 0.45
        a = np.clip(band * segs + thin * (segs > 0), 0, 1) * side
        name = f'glitch_bar_{k:02}.png'
        pfx.save(directory / name, (1.0, 1.0, 1.0), a, size)
        names.append(name)
    return names


def draw_block_frames(directory, size=32):
    rng = np.random.default_rng(5)
    x, y = pfx.grid(size)
    names = []
    for k in range(6):
        w, h = rng.uniform(0.3, 0.8), rng.uniform(0.15, 0.55)
        x0, y0 = 0.5 - w / 2, 0.5 - h / 2
        d = rng.integers(1, 4) / size * 2
        r = _box(x, y, x0 - d, x0 + w - d, y0, y0 + h)
        g = _box(x, y, x0, x0 + w, y0 + (d if k % 2 else 0), y0 + h + (d if k % 2 else 0))
        b = _box(x, y, x0 + d, x0 + w + d, y0, y0 + h)
        stripes = 0.55 + 0.45 * (np.floor(y * size / 2) % 2)
        rgb = np.stack([r, g, b], -1) * stripes[..., None]
        a = np.clip(rgb.max(-1), 0, 1)
        rgb = rgb / np.maximum(a, 1e-3)[..., None]
        name = f'glitch_block_{k:02}.png'
        pfx.save(directory / name, rgb, a, size)
        names.append(name)
    return names


def draw_crt(path, size=64):
    x, y = pfx.grid(size)
    dy, dx = y - 0.5, x - 0.5
    line = np.exp(-(dy / 0.018) ** 2) * pfx.smoothstep(0.5, 0.3, np.abs(dx))
    halo = np.exp(-(dy / 0.07) ** 2) * pfx.smoothstep(0.5, 0.1, np.abs(dx)) * 0.35
    dot = np.exp(-((dx / 0.05) ** 2 + (dy / 0.05) ** 2))
    pfx.save(path, (1.0, 1.0, 1.0), np.clip(line + halo + dot, 0, 1), size)


SYSTEMS = {
    'killfx_dissolve_ash_v1': ash,
    'killfx_dissolve_ash_embers_v1': ash_embers,
    'killfx_dissolve_ash_dust_v1': ash_dust,
    'killfx_dissolve_ash_fall_v1': ash_fall,
    'killfx_dissolve_ash_motes_v1': ash_motes,
    'killfx_dissolve_glitch_v1': glitch,
    'killfx_dissolve_glitch_slices_v1': glitch_slices,
    'killfx_dissolve_glitch_blocks_v1': glitch_blocks,
    'killfx_dissolve_glitch_crt_v1': glitch_crt,
}
TEXTURES = {
    'ash_ember': (draw_ember, 32),
    'ash_glow': (draw_glow, 64),
    'ash_dust': (draw_dust, 64),
    'ash_spark': (draw_spark, 32),
    'glitch_pixel': (draw_pixel, 32),
    'glitch_crt': (draw_crt, 64),
}
SHEETS = {
    'ash_flakes': (lambda d: multi_sequence(draw_flakes(d)), 512, 1),
    'glitch_fringe': (draw_fringe_frames, 256, 0.07),
    'glitch_bar': (lambda d: multi_sequence(draw_bar_frames(d)), 256, 1),
    'glitch_block': (lambda d: multi_sequence(draw_block_frames(d)), 256, 1),
}

if __name__ == '__main__':
    pfx.run('dissolve', __file__, SYSTEMS, TEXTURES, SHEETS)
