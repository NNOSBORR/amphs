"""Custom kill effects, group "nature" (misc > kill effects > custom). Read ../killfx_common/CONTRACT.md.

  killfx_nature_ice_v1     "ice prison"  - crystal spikes burst out of the ground in an expanding ring,
                                           frost spreads on the floor, cold mist swirls, then at ~1.55 s
                                           the prison SHATTERS into tumbling, bouncing, glinting shards.
  killfx_nature_petals_v1  "petal storm" - a sakura tornado spirals up from the body, bursts at ~1.62 s
                                           and the petals drift down with a slow swirl; pink glow motes.

Timeline control: CP3.x scales every lifetime / emitter start. Two systems use "die at a fixed time"
lifetimes (life = T * CP3.x - collection age, see life_until) so every crystal / column petal ends exactly
when the shatter / burst children take over from their positions (C_INIT_CreateFromParentParticles).

Every texture is drawn here procedurally (numpy). Variant sprites (crystals, shards, petals) are
multi-sequence sheets picked with C_INIT_RandomSequence.
"""
from pathlib import Path
import math
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import pfx  # noqa: E402
from pfx import (lit, rand, cp_comp, vec, vcomp, SIZE, count, init_float, life, speed_scale, TINT,  # noqa: E402
                 sprites, system, child, grid, smoothstep, fbm, save, SS)

TEX = 'materials/particles/amphs_killfx_nature'


def tex(name):
    return f'{TEX}/{name}.vtex'


# =============================================================================================== helpers
def remap(kind, i0, i1, o0, o1, **extra):
    d = {'m_nType': kind, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(i0), 'm_flInput1': float(i1),
         'm_flOutput0': float(o0), 'm_flOutput1': float(o1), 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}
    d.update(extra)
    return d


def at(t):
    """Emitter start time t seconds at duration 1.0 (scaled by CP3.x)."""
    return cp_comp(3, 0, t) if t else lit(0.0)


def burst(n, t=0.0):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n), 'm_flStartTime': at(t)}


def burst_fixed(n, t=0.0):
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(n), 'm_flStartTime': at(t)}


def stream(rate, t0, dur):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': count(rate), 'm_flStartTime': at(t0),
            'm_flEmissionDuration': cp_comp(3, 0, dur)}


def life_until(t_end):
    """Lifetime so the particle dies at t_end * CP3.x regardless of when it was emitted:
    life = CP3.x * t_end, then + (-collection age). Same CP3.x scaling contract as pfx.life."""
    return [init_float(1, cp_comp(3, 0, t_end)),
            init_float(1, remap('PF_TYPE_COLLECTION_AGE', 0, 100, 0, -100), 'PARTICLE_SET_ADD_TO_INITIAL_VALUE')]


def disc(rmin, rmax, speed=(0.0, 0.0), scale_with_size=True):
    """Spawn on a horizontal ring band around CP0 (sphere flattened to XY), optional outward speed."""
    f = (lambda r: cp_comp(2, 0, r)) if scale_with_size else lit
    return {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
            'm_fRadiusMin': f(rmin), 'm_fRadiusMax': f(rmax), 'm_vecDistanceBias': [1.0, 1.0, 0.0],
            'm_fSpeedMin': lit(speed[0]), 'm_fSpeedMax': lit(speed[1])}


def offset(lo, hi):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [float(v) for v in lo], 'm_OffsetMax': [float(v) for v in hi]}


def offset_z_size(z0, z1):
    """Vertical offset scaled with the size slider (CP2.x)."""
    return {'_class': 'C_INIT_PositionOffset',
            'm_OffsetMin': vcomp(lit(0), lit(0), cp_comp(2, 0, z0)), 'm_OffsetMax': vcomp(lit(0), lit(0), cp_comp(2, 0, z1))}


def vel(lo, hi):
    return {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(lo),
            'm_LocalCoordinateSystemSpeedMax': vec(hi)}


def radial(smin, smax, scale=(1.0, 1.0, 0.0)):
    return {'_class': 'C_INIT_VelocityRadialRandom', 'm_nControlPointNumber': 0, 'm_fSpeedMin': float(smin),
            'm_fSpeedMax': float(smax), 'm_vecLocalCoordinateSystemSpeedScale': [float(v) for v in scale]}


def from_parent(vel_scale=0.0):
    return {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': float(vel_scale),
            'm_bRandomDistribution': True}


def seq(n):
    return {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': n - 1, 'm_bShuffle': True}


RANDOM_NORMAL = {'_class': 'C_INIT_InitVec', 'm_nOutputField': 21, 'm_bNormalizedOutput': True,
                 'm_InputValue': {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [-1.0, -1.0, -1.0],
                                  'm_vRandomMax': [1.0, 1.0, 1.0]}}


def move(gravity=0.0, drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec([0, 0, gravity]), 'm_fDrag': lit(drag)}


def radius_ramp(t0, t1, s0, s1, bias=0.5):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': float(t0), 'm_flEndTime': float(t1),
            'm_flStartScale': float(s0), 'm_flEndScale': float(s1), 'm_flBias': float(bias)}


def fades(fin, fout):
    ops = []
    if fin:
        ops.append({'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': float(fin)})
    if fout:
        ops.append({'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': float(fout)})
    return ops


def twinkle(lo=4.0, hi=11.0, rate=9.0):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -rate, 'm_RateMax': rate,
            'm_FrequencyMin': lo, 'm_FrequencyMax': hi}


def spin_z(rate):
    """Rotate particle positions around CP0's vertical axis (deg/s, collection-level float input)."""
    return {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': vec([0, 0, 1]),
            'm_flRotRate': rate, 'm_TransformInput': {'m_nControlPoint': 0}, 'm_bLocalSpace': False}


def tumble(rmin, rmax, speed_gate=None):
    """Spin the particle normal (field 21) around a random axis -> 3D flutter for normal-aligned sprites."""
    d = {'_class': 'C_OP_RotateVector', 'm_nFieldOutput': 21, 'm_vecRotAxisMin': [-1.0, -1.0, -1.0],
         'm_vecRotAxisMax': [1.0, 1.0, 1.0], 'm_flRotRateMin': float(rmin), 'm_flRotRateMax': float(rmax)}
    if speed_gate:  # stop tumbling once the particle comes to rest
        d['m_flScale'] = remap('PF_TYPE_PARTICLE_SPEED', speed_gate[0], speed_gate[1], 0, 1)
    return d


DECAY = {'_class': 'C_OP_Decay'}
SPIN = {'_class': 'C_OP_SpinUpdate'}
NORMAL_ALIGNED = {'m_nOrientationType': 'PARTICLE_ORIENTATION_ALIGN_TO_PARTICLE_NORMAL'}
UPRIGHT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_SCREEN_Z_ALIGNED'}
FLAT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}
ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
ALPHA = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
HALF = 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD'
SEQ_FIXED = {'m_flAnimationRate': 0.0}

GROUND_COLLIDE = {'_class': 'C_OP_WorldTraceConstraint',
                  'm_nCollisionMode': 'COLLISION_MODE_PER_FRAME_PLANESET',
                  'm_nCollisionModeMin': 'COLLISION_MODE_PER_FRAME_PLANESET',
                  'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC', 'm_CollisionGroupName': 'DEBRIS', 'm_bWorldOnly': True,
                  'm_flBounceAmount': rand(0.25, 0.5), 'm_flSlideAmount': lit(0.35), 'm_flRandomDirScale': lit(0.25),
                  'm_bDecayBounce': True, 'm_bSetNormal': True, 'm_flStopSpeed': lit(18.0)}

ICE_SHATTER = 1.55     # crystals die / shards spawn (s at duration 1.0)
ICE_BREAK = 1.53       # shard emitters fire just before the crystals vanish (parents still alive)
PETAL_BURST = 1.62     # top burst spawns from the column petals
PETAL_COLUMN_END = 1.67


# =============================================================================================== ICE
def ice_crystals():
    """ROOT. Crystal spikes in an expanding ring (4 waves), grow from 0, swell, vanish at the shatter."""
    waves = [burst(10, 0.0), burst(9, 0.06), burst(9, 0.12), burst(8, 0.18)]
    ring_min = remap('PF_TYPE_COLLECTION_AGE', 0, 0.18, 3, 30)
    ring_max = remap('PF_TYPE_COLLECTION_AGE', 0, 0.18, 13, 44)
    return system(100, waves, [
        {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
         'm_fRadiusMin': ring_min, 'm_fRadiusMax': ring_max, 'm_vecDistanceBias': [1.0, 1.0, 0.0]},
        offset([0, 0, -1.5], [0, 0, -1.5]),
        *life_until(ICE_SHATTER),
        init_float(3, rand(40, 62)),
        # inner crystals tall, outer ones short
        {'_class': 'C_INIT_DistanceToCPInit', 'm_nFieldOutput': 3, 'm_nStartCP': 0, 'm_flInputMin': 4.0,
         'm_flInputMax': 44.0, 'm_flOutputMin': 1.3, 'm_flOutputMax': 0.55,
         'm_nSetMethod': 'PARTICLE_SET_SCALE_INITIAL_VALUE'},
        init_float(4, rand(-15, 15)),          # lean (rotates around the base = sprite centre)
        init_float(7, rand(0.88, 1.0)),
        seq(4),
    ], [
        radius_ramp(0.0, 0.09, 0.0, 1.12, 0.8),      # snap out of the ground
        radius_ramp(0.09, 0.16, 1.12, 1.0, 0.5),     # settle
        radius_ramp(0.9, 1.0, 1.0, 1.07, 0.3),       # strain before the shatter
        *fades(0.0, 0.02),
        TINT, DECAY,
    ], [
        sprites(tex('ice_crystal'), ALPHA, **UPRIGHT, **SEQ_FIXED),
        sprites(tex('ice_crystal'), ADD, alpha=0.38, overbright=2.2, **UPRIGHT, **SEQ_FIXED),
    ], children=['killfx_nature_ice_frost_v1', 'killfx_nature_ice_ring_v1', 'killfx_nature_ice_flash_v1',
                 'killfx_nature_ice_aura_v1', 'killfx_nature_ice_mist_v1', 'killfx_nature_ice_glints_v1',
                 'killfx_nature_ice_motes_v1', 'killfx_nature_ice_shards_v1', 'killfx_nature_ice_chunks_v1',
                 'killfx_nature_ice_dust_v1', 'killfx_nature_ice_burst_v1'], box=160.0)


def ice_frost():
    """Frost spreading on the floor: two flat dendrite decals growing from 0, gone at the end."""
    return system(4, [burst_fixed(2)], [
        offset([0, 0, 1.2], [0, 0, 1.6]),
        *life(rand(2.85, 3.0)),
        init_float(3, rand(62, 96)),
        init_float(4, rand(0, 360)),
        init_float(7, rand(0.55, 0.85)),
    ], [
        radius_ramp(0.0, 0.13, 0.0, 1.0, 0.78),
        *fades(0.0, 0.22),
        TINT, DECAY,
    ], [
        sprites(tex('ice_frost'), ALPHA, alpha=0.9, **FLAT),
        sprites(tex('ice_frost'), ADD, alpha=0.35, overbright=1.8, **FLAT),
    ])


def ice_ring():
    """Flat shockwave ring on the floor: once at the freeze, once at the shatter."""
    return system(4, [burst_fixed(1, 0.0), burst_fixed(1, ICE_BREAK + 0.02)], [
        offset([0, 0, 2], [0, 0, 2]),
        *life(lit(0.5)),
        init_float(3, lit(130)),
        init_float(4, rand(0, 360)),
    ], [
        radius_ramp(0.0, 1.0, 0.06, 1.0, 0.8),
        *fades(0.0, 0.7),
        TINT, DECAY,
    ], [sprites(tex('nature_ring'), ADD, overbright=2.4, **FLAT)])


def ice_flash():
    """Bright cold flash at the freeze and a bigger one at the shatter."""
    return system(6, [burst_fixed(1, 0.0), burst_fixed(2, ICE_BREAK + 0.02)], [
        offset([0, 0, 34], [0, 0, 40]),
        *life(rand(0.2, 0.3)),
        init_float(3, rand(60, 105)),
        init_float(7, rand(0.6, 0.85)),
    ], [
        radius_ramp(0.0, 0.25, 0.5, 1.0, 0.8),
        *fades(0.0, 0.85),
        TINT, DECAY,
    ], [sprites(tex('nature_glow'), ADD, overbright=3.0)])


def ice_aura():
    """Soft cold glow inside the prison while it stands."""
    return system(2, [burst_fixed(1, 0.05)], [
        offset([0, 0, 30], [0, 0, 30]),
        *life(lit(ICE_SHATTER - 0.05)),
        init_float(3, lit(80)),
        init_float(7, lit(0.32)),
    ], [
        radius_ramp(0.0, 0.2, 0.3, 1.0, 0.7),
        {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -0.6, 'm_RateMax': 0.6,
         'm_FrequencyMin': 1.5, 'm_FrequencyMax': 2.5},
        *fades(0.15, 0.05),
        TINT, DECAY,
    ], [sprites(tex('nature_glow'), ADD, overbright=1.6)])


def ice_mist():
    """Cold mist swirling around the base during the freeze."""
    return system(140, [stream(36, 0.0, 1.45)], [
        disc(10, 42),
        offset([0, 0, 0], [0, 0, 16]),
        *life(rand(1.0, 1.5)),
        init_float(3, rand(14, 26)),
        init_float(4, rand(0, 360)),
        init_float(5, rand(-0.6, 0.6)),
        init_float(7, rand(0.22, 0.4)),
        vel([-4, -4, 4], [4, 4, 16]),
        speed_scale(),
    ], [
        move(0, 0.02),
        spin_z(lit(75)),
        SPIN,
        radius_ramp(0.0, 1.0, 0.6, 1.8, 0.4),
        *fades(0.25, 0.45),
        TINT, DECAY,
    ], [sprites(tex('nature_mist'), HALF, overbright=1.2)])


def ice_glints():
    """Star glints popping on the crystal surfaces while they stand (untinted white)."""
    return system(60, [stream(26, 0.18, 1.3)], [
        from_parent(),
        offset([-4, -4, 6], [4, 4, 58]),
        *life(rand(0.22, 0.45)),
        init_float(3, rand(3.5, 8)),
        init_float(4, rand(0, 360)),
    ], [
        radius_ramp(0.0, 0.35, 0.0, 1.0, 0.8),
        radius_ramp(0.35, 1.0, 1.0, 0.0, 0.4),
        DECAY,
    ], [sprites(tex('nature_glint'), ADD, overbright=3.2)])


def ice_motes():
    """Tiny frost motes rising in the cold air around the prison."""
    return system(120, [stream(34, 0.0, 1.5)], [
        disc(0, 48),
        offset([0, 0, 2], [0, 0, 70]),
        *life(rand(0.8, 1.4)),
        init_float(3, rand(0.9, 2.2)),
        init_float(7, rand(0.6, 1.0)),
        vel([-6, -6, 6], [6, 6, 22]),
        speed_scale(),
    ], [
        move(0, 0.02),
        spin_z(lit(50)),
        *fades(0.15, 0.4),
        twinkle(),
        TINT, DECAY,
    ], [sprites(tex('nature_mote'), ADD, overbright=2.4)])


def _shards(n, rmin, rmax, speed, up, grav, tumble_rate, lifetime, max_particles, z_hi=72):
    return system(max_particles, [burst(n, ICE_BREAK)], [
        from_parent(),
        offset([-5, -5, 2], [5, 5, z_hi]),
        *life(rand(*lifetime)),
        init_float(3, rand(rmin, rmax)),
        init_float(4, rand(0, 360)),
        init_float(7, rand(0.8, 1.0)),
        RANDOM_NORMAL,
        seq(4),
        radial(speed[0], speed[1], (1.0, 1.0, 0.4)),
        vel([-50, -50, up[0]], [50, 50, up[1]]),
        speed_scale(),
    ], [
        move(grav, 0.012),
        tumble(*tumble_rate, speed_gate=(12, 70)),
        radius_ramp(0.72, 1.0, 1.0, 0.35, 0.5),      # melt away
        *fades(0.0, 0.3),
        TINT, DECAY,
    ], [
        sprites(tex('ice_shard'), ALPHA, **NORMAL_ALIGNED, **SEQ_FIXED),
        sprites(tex('ice_shard'), ADD, alpha=0.55, overbright=2.6, **NORMAL_ALIGNED, **SEQ_FIXED),
    ], box=300.0, m_Constraints=[GROUND_COLLIDE])


def ice_shards():
    """The shatter: hundreds of glass-like shards from the crystals, tumbling, bouncing on the floor."""
    return _shards(240, 1.6, 5.5, (150, 400), (60, 280), -650, (600, 1700), (0.95, 1.5), 640)


def ice_chunks():
    """A few heavy chunks: slower, bigger, bounce harder."""
    return _shards(30, 6.5, 12.0, (80, 220), (80, 220), -720, (250, 800), (1.1, 1.5), 90, z_hi=60)


def ice_dust():
    """Diamond dust glitter blown out by the shatter (untinted white, twinkling)."""
    return system(560, [burst(210, ICE_BREAK)], [
        from_parent(),
        offset([-6, -6, 2], [6, 6, 70]),
        *life(rand(0.7, 1.55)),
        init_float(3, rand(0.8, 2.4)),
        init_float(4, rand(0, 360)),
        init_float(7, rand(0.7, 1.0)),
        radial(60, 300, (1.0, 1.0, 0.5)),
        vel([-40, -40, 20], [40, 40, 200]),
        speed_scale(),
    ], [
        move(-110, 0.07),
        *fades(0.0, 0.45),
        twinkle(5.0, 13.0, 10.0),
        DECAY,
    ], [sprites(tex('nature_glint'), ADD, overbright=2.8)], box=300.0)


def ice_burst():
    """Cold vapour puff where the prison stood."""
    return system(70, [burst(24, ICE_BREAK)], [
        from_parent(),
        offset([-6, -6, 4], [6, 6, 50]),
        *life(rand(0.9, 1.45)),
        init_float(3, rand(14, 26)),
        init_float(4, rand(0, 360)),
        init_float(5, rand(-0.8, 0.8)),
        init_float(7, rand(0.3, 0.5)),
        radial(30, 110, (1.0, 1.0, 0.3)),
        vel([-10, -10, 4], [10, 10, 40]),
        speed_scale(),
    ], [
        move(4, 0.09),
        SPIN,
        radius_ramp(0.0, 1.0, 0.7, 2.3, 0.35),
        *fades(0.06, 0.6),
        TINT, DECAY,
    ], [sprites(tex('nature_mist'), HALF, overbright=1.25)], box=220.0)


# =============================================================================================== PETALS
PETAL_RENDER = [
    sprites(tex('petal'), ALPHA, **NORMAL_ALIGNED, **SEQ_FIXED),
    sprites(tex('petal'), ADD, alpha=0.16, overbright=1.6, **NORMAL_ALIGNED, **SEQ_FIXED),
]


def petal_common(radius=(3.2, 5.6)):
    return [init_float(3, rand(*radius)), init_float(4, rand(0, 360)), init_float(5, rand(-4, 4)),
            init_float(7, rand(0.88, 1.0)), RANDOM_NORMAL, seq(4)]


def petal_column():
    """ROOT. Petals spiral up a widening funnel around CP0 (spin-up 260 -> 480 deg/s); every column
    petal dies at PETAL_COLUMN_END while the burst child re-spawns them from their positions."""
    return system(1100, [stream(260, 0.0, 1.55)], [
        disc(5, 22, speed=(10, 30)),
        offset([0, 0, 0], [0, 0, 10]),
        {'_class': 'C_INIT_VelocityRandom',
         'm_LocalCoordinateSystemSpeedMin': vcomp(lit(-6), lit(-6), cp_comp(2, 0, 95)),
         'm_LocalCoordinateSystemSpeedMax': vcomp(lit(6), lit(6), cp_comp(2, 0, 165))},
        speed_scale(),
        *life_until(PETAL_COLUMN_END),
        *petal_common(),
    ], [
        move(-10, 0.008),
        spin_z(remap('PF_TYPE_COLLECTION_AGE', 0, 1.4, 260, 480)),
        tumble(250, 720),
        SPIN,
        radius_ramp(0.0, 0.12, 0.25, 1.0, 0.7),
        *fades(0.06, 0.03),
        TINT, DECAY,
    ], PETAL_RENDER, children=['killfx_nature_petals_burst_v1', 'killfx_nature_petals_gust_v1',
                               'killfx_nature_petals_motes_v1', 'killfx_nature_petals_wind_v1',
                               'killfx_nature_petals_ground_v1', 'killfx_nature_petals_bloom_v1'], box=200.0)


def petal_burst():
    """The column bursts: petals re-spawn on the column petals, blow outward, then drift down swaying."""
    return system(900, [burst(340, PETAL_BURST)], [
        from_parent(0.3),
        radial(70, 230, (1.0, 1.0, 0.0)),
        vel([-35, -35, 10], [35, 35, 120]),
        speed_scale(),
        *life(rand(2.0, 2.45)),
        *petal_common(),
    ], [
        move(-48, 0.045),
        spin_z(remap('PF_TYPE_COLLECTION_AGE', PETAL_BURST, 3.6, 150, 15)),
        tumble(160, 520),
        SPIN,
        *fades(0.03, 0.3),
        TINT, DECAY,
    ], PETAL_RENDER, box=320.0, m_ForceGenerators=[
        {'_class': 'C_OP_CurlNoiseForce', 'm_nNoiseType': 'PARTICLE_DIR_NOISE_CURL',
         'm_vecNoiseFreq': [0.03, 0.03, 0.035], 'm_vecNoiseScale': [75.0, 75.0, 35.0],
         'm_vecOffsetRate': [0.6, 0.8, 0.5]},
    ])


def petal_gust():
    """Instant gust at the kill: petals thrown off the ground around the body."""
    return system(110, [burst(40, 0.0)], [
        disc(4, 16),
        offset([0, 0, 2], [0, 0, 30]),
        radial(110, 260, (1.0, 1.0, 0.0)),
        vel([-20, -20, 40], [20, 20, 150]),
        speed_scale(),
        *life(rand(1.1, 1.7)),
        *petal_common((2.8, 5.0)),
    ], [
        move(-60, 0.05),
        tumble(250, 700),
        SPIN,
        *fades(0.04, 0.35),
        TINT, DECAY,
    ], PETAL_RENDER, box=260.0)


def petal_motes():
    """Soft pink glow motes orbiting the storm, lingering through the fall."""
    return system(220, [stream(42, 0.0, 2.5)], [
        disc(8, 95),
        offset_z_size(6, 230),
        *life(rand(0.9, 1.5)),
        init_float(3, rand(1.4, 3.6)),
        init_float(7, rand(0.55, 0.95)),
        vel([-8, -8, 6], [8, 8, 22]),
        speed_scale(),
    ], [
        move(0, 0.02),
        spin_z(remap('PF_TYPE_COLLECTION_AGE', 0, 3.5, 160, 30)),
        *fades(0.2, 0.4),
        twinkle(3.0, 8.0, 7.0),
        TINT, DECAY,
    ], [sprites(tex('nature_mote'), ADD, overbright=2.2)], box=280.0)


def petal_wind():
    """Bright wind streaks rising with the vortex."""
    return system(60, [stream(22, 0.0, 1.5)], [
        disc(16, 44, speed=(12, 30)),
        offset([0, 0, 4], [0, 0, 120]),
        vel([-6, -6, 60], [6, 6, 120]),
        speed_scale(),
        *life(rand(0.4, 0.65)),
        init_float(3, rand(0.9, 1.7)),
        init_float(10, rand(0.12, 0.2)),
        init_float(7, rand(0.35, 0.6)),
    ], [
        move(0, 0.0),
        spin_z(remap('PF_TYPE_COLLECTION_AGE', 0, 1.4, 260, 480)),
        *fades(0.2, 0.4),
        TINT, DECAY,
    ], [{'_class': 'C_OP_RenderTrails', 'm_vecTexturesInput': [{'m_hTexture': pfx.R(tex('nature_glow'))}],
         'm_nOutputBlendMode': ADD, 'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(1.8), 'm_flRadiusScale': SIZE, 'm_flMaxLength': 70.0,
         'm_flLengthFadeInTime': 0.08, 'm_flRadiusTaper': lit(0.4), 'm_flTailAlphaScale': lit(0.1)}],
        box=200.0)


def petal_ground():
    """Flat pink swirl + glow under the vortex, and a ring wave at the kill."""
    return system(4, [burst_fixed(2, 0.0)], [
        offset([0, 0, 1.3], [0, 0, 1.6]),
        *life(rand(1.85, 2.0)),
        init_float(3, rand(70, 90)),
        init_float(4, rand(0, 360)),
        init_float(7, rand(0.45, 0.6)),
    ], [
        radius_ramp(0.0, 0.15, 0.0, 1.0, 0.8),
        {'_class': 'C_OP_Spin', 'm_nSpinRateDegrees': 240},
        *fades(0.0, 0.3),
        TINT, DECAY,
    ], [
        sprites(tex('nature_swirl'), ADD, overbright=1.8, **FLAT),
    ], children=['killfx_nature_petals_ring_v1'])


def petal_ring():
    return system(2, [burst_fixed(1, 0.0)], [
        offset([0, 0, 2], [0, 0, 2]),
        *life(lit(0.55)),
        init_float(3, lit(120)),
        init_float(4, rand(0, 360)),
    ], [
        radius_ramp(0.0, 1.0, 0.05, 1.0, 0.8),
        *fades(0.0, 0.7),
        TINT, DECAY,
    ], [sprites(tex('nature_ring'), ADD, overbright=2.0, **FLAT)])


def petal_bloom():
    """Soft glow bloom high in the column when it bursts."""
    return system(4, [burst_fixed(2, PETAL_BURST)], [
        offset_z_size(150, 175),
        *life(rand(0.45, 0.65)),
        init_float(3, rand(70, 130)),
        init_float(7, rand(0.4, 0.6)),
    ], [
        radius_ramp(0.0, 0.4, 0.4, 1.0, 0.8),
        *fades(0.05, 0.75),
        TINT, DECAY,
    ], [sprites(tex('nature_glow'), ADD, overbright=2.0)], box=280.0)


SYSTEMS = {
    'killfx_nature_ice_v1': ice_crystals,
    'killfx_nature_ice_frost_v1': ice_frost,
    'killfx_nature_ice_ring_v1': ice_ring,
    'killfx_nature_ice_flash_v1': ice_flash,
    'killfx_nature_ice_aura_v1': ice_aura,
    'killfx_nature_ice_mist_v1': ice_mist,
    'killfx_nature_ice_glints_v1': ice_glints,
    'killfx_nature_ice_motes_v1': ice_motes,
    'killfx_nature_ice_shards_v1': ice_shards,
    'killfx_nature_ice_chunks_v1': ice_chunks,
    'killfx_nature_ice_dust_v1': ice_dust,
    'killfx_nature_ice_burst_v1': ice_burst,
    'killfx_nature_petals_v1': petal_column,
    'killfx_nature_petals_burst_v1': petal_burst,
    'killfx_nature_petals_gust_v1': petal_gust,
    'killfx_nature_petals_motes_v1': petal_motes,
    'killfx_nature_petals_wind_v1': petal_wind,
    'killfx_nature_petals_ground_v1': petal_ground,
    'killfx_nature_petals_ring_v1': petal_ring,
    'killfx_nature_petals_bloom_v1': petal_bloom,
}


# =============================================================================================== art
def over(dst, src):
    """Painter's 'over' for (rgb, alpha) layers with grayscale/colour rgb arrays."""
    (dr, da), (sr, sa) = dst, src
    a = sa + da * (1 - sa)
    w = np.maximum(a, 1e-5)[..., None] if dr.ndim == 3 else np.maximum(a, 1e-5)
    sa_, da_ = (sa[..., None], da[..., None]) if dr.ndim == 3 else (sa, da)
    r = (sr * sa_ + dr * da_ * (1 - sa_)) / w
    return r, a


def streaks(n, seed, vertical=True):
    """fbm stretched along one axis (frosted interior streaks)."""
    base = fbm(n, seed, base=3, octaves=5)
    img = Image.fromarray((base * 255).astype(np.uint8))
    small = img.resize((n // 5, n) if vertical else (n, n // 5))
    return np.asarray(small.resize((n, n), Image.BICUBIC), np.float32) / 255.0


def crystal_layer(x, y, base, tip, hw0, shoulder, noise, rng):
    bx, by = base
    tx, ty = tip
    L = math.hypot(tx - bx, ty - by)
    ux, uy = (tx - bx) / L, (ty - by) / L
    px, py = x - bx, y - by
    u = (px * ux + py * uy) / L
    s = px * -uy + py * ux
    hw = hw0 * np.where(u < shoulder, 1.0 - 0.1 * u / shoulder, 0.9 * np.clip(1.0 - u, 0, 1) / (1.0 - shoulder))
    v = s / np.maximum(hw, 1e-5)
    inside = ((u >= 0) & (u <= 1) & (np.abs(v) <= 1)).astype(np.float32)
    d_edge = (1.0 - np.abs(v)) * hw
    a1, a2 = rng.uniform(-0.45, -0.15), rng.uniform(0.3, 0.55)          # facet ridges
    shade = np.where(v < a1, 1.0, np.where(v < a2, 0.72, 0.46)) + 0.14 * u
    ridge = np.exp(-(((v - a1) * hw) / 0.004) ** 2) + 0.7 * np.exp(-(((v - a2) * hw) / 0.0035) ** 2)
    rim = np.exp(-(d_edge / 0.006) ** 2)
    frost = smoothstep(0.32, 0.0, u)
    tipg = np.exp(-((1.0 - u) / 0.08) ** 2)
    cracks = np.zeros_like(u)
    for _ in range(2):
        c0, c1 = rng.uniform(-0.8, 0.8), rng.uniform(-1.6, 1.6)
        uc = rng.uniform(0.15, 0.75)
        seg = (np.abs(u - uc) < rng.uniform(0.1, 0.25))
        cracks += np.exp(-(((v - (c0 + c1 * (u - uc))) * hw) / 0.0028) ** 2) * seg
    rgb = np.clip(shade * (0.82 + 0.25 * noise) + 0.55 * rim + 0.35 * ridge + 0.25 * frost + 0.5 * tipg + 0.4 * cracks, 0, 1)
    a = np.clip(0.6 + 0.3 * frost + 0.16 * noise + 0.5 * rim + 0.3 * ridge + 0.25 * cracks + 0.1 * u, 0, 1) * inside
    return rgb, a


CRYSTALS = [
    # (base, tip, half width, shoulder) back-to-front
    [((0.43, 0.5), (0.31, 0.2), 0.045, 0.6), ((0.58, 0.5), (0.68, 0.25), 0.04, 0.6), ((0.5, 0.5), (0.5, 0.03), 0.082, 0.62)],
    [((0.42, 0.5), (0.35, 0.29), 0.036, 0.55), ((0.5, 0.5), (0.54, 0.02), 0.06, 0.72)],
    [((0.4, 0.5), (0.32, 0.37), 0.032, 0.5), ((0.6, 0.5), (0.71, 0.32), 0.042, 0.55), ((0.5, 0.5), (0.5, 0.15), 0.1, 0.55)],
    [((0.49, 0.5), (0.4, 0.07), 0.052, 0.65), ((0.52, 0.5), (0.62, 0.1), 0.048, 0.65), ((0.5, 0.5), (0.5, 0.2), 0.062, 0.55)],
]


def draw_crystal_frames(directory, size=256):
    x, y = grid(size)
    names = []
    for i, layers in enumerate(CRYSTALS):
        rng = np.random.default_rng(100 + i)
        noise = streaks(size * SS, 40 + i)
        acc = (np.zeros_like(x), np.zeros_like(x))
        for base, tip, hw, sh in layers:
            acc = over(acc, crystal_layer(x, y, base, tip, hw, sh, noise, rng))
        rgb, a = acc
        name = f'ice_crystal_s{i}.png'
        save(directory / name, np.repeat(rgb[..., None], 3, axis=-1), a, size)
        names.append(name)
    return names


def draw_shard_frames(directory, size=64):
    x, y = grid(size)
    names = []
    for i in range(4):
        rng = np.random.default_rng(300 + i)
        n = int(rng.integers(4, 7))
        ang = np.sort(rng.uniform(0, math.tau, n))
        ang += np.linspace(0, 0.5, n) * 0          # keep sorted
        rad = rng.uniform(0.26, 0.46, n)
        stretch, rot = rng.uniform(0.45, 0.8), rng.uniform(0, math.tau)
        vx = 0.5 + np.cos(ang) * rad * stretch
        vy = 0.5 + np.sin(ang) * rad
        cr, sr = math.cos(rot), math.sin(rot)
        vx, vy = 0.5 + (vx - 0.5) * cr - (vy - 0.5) * sr, 0.5 + (vx - 0.5) * sr + (vy - 0.5) * cr
        inside = np.ones_like(x, bool)
        dist = np.full_like(x, 9.0)
        for k in range(n):
            ax, ay, bx, by = vx[k], vy[k], vx[(k + 1) % n], vy[(k + 1) % n]
            ex, ey = bx - ax, by - ay
            el = math.hypot(ex, ey)
            side = ((x - ax) * ey - (y - ay) * ex) / el      # >0 outside for CCW order in y-down space
            inside &= side <= 0
            dist = np.minimum(dist, np.abs(side))
        apx, apy = 0.5 + rng.uniform(-0.08, 0.08), 0.5 + rng.uniform(-0.08, 0.08)
        theta = np.arctan2(y - apy, x - apx)
        va = np.arctan2(vy - apy, vx - apx)
        sector = np.zeros_like(x, int)
        for k in range(n):
            sector += (np.mod(theta - va[k], math.tau) < np.mod(va[(k + 1) % n] - va[k], math.tau) + 1e-9) * 0
        # facet shade by angular sector between consecutive vertices
        shades = rng.uniform(0.5, 1.0, n)
        rel = np.mod(theta - va[0], math.tau)
        bounds = np.mod(va - va[0], math.tau)
        idx = np.searchsorted(np.sort(bounds), rel, side='right') - 1
        shade = shades[np.clip(idx, 0, n - 1)]
        ridge = np.zeros_like(x)
        for k in range(n):
            d = np.abs(np.sin(theta - va[k])) * np.hypot(x - apx, y - apy)
            ridge += np.exp(-(d / 0.012) ** 2) * (np.cos(theta - va[k]) > 0)
        rim = np.exp(-(dist / 0.02) ** 2)
        rgb = np.clip(shade + 0.6 * rim + 0.35 * ridge, 0, 1)
        a = inside * np.clip(0.72 + 0.4 * rim + 0.2 * ridge, 0, 1)
        name = f'ice_shard_s{i}.png'
        save(directory / name, np.repeat(rgb[..., None], 3, axis=-1), a, size)
        names.append(name)
    return names


def draw_frost(path, size=256):
    x, y = grid(size)
    n = size * SS
    rng = np.random.default_rng(7)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    lines = np.zeros_like(x)
    segs = []

    def branch(px, py, ang, length, width, depth):
        steps = 5
        for s in range(steps):
            ang += rng.uniform(-0.12, 0.12)
            qx, qy = px + math.cos(ang) * length / steps, py + math.sin(ang) * length / steps
            segs.append((px, py, qx, qy, width))
            if depth > 0 and s >= 1 and rng.random() < 0.8:
                for sgn in (-1, 1):
                    if rng.random() < 0.75:
                        branch(qx, qy, ang + sgn * math.radians(60 + rng.uniform(-8, 8)),
                               length * rng.uniform(0.25, 0.42), width * 0.7, depth - 1)
            px, py = qx, qy
            width *= 0.9

    arms = 11
    for k in range(arms):
        a = k * math.tau / arms + rng.uniform(-0.15, 0.15)
        branch(0.5, 0.5, a, rng.uniform(0.36, 0.47), 0.0055, 2)
    # rasterize segments in a coarse bbox to stay fast
    for (ax, ay, bx, by, w) in segs:
        x0, x1 = max(min(ax, bx) - 4 * w, 0), min(max(ax, bx) + 4 * w, 1)
        y0, y1 = max(min(ay, by) - 4 * w, 0), min(max(ay, by) + 4 * w, 1)
        i0, i1 = int(y0 * n), int(math.ceil(y1 * n))
        j0, j1 = int(x0 * n), int(math.ceil(x1 * n))
        if i1 <= i0 or j1 <= j0:
            continue
        sx, sy = x[i0:i1, j0:j1], y[i0:i1, j0:j1]
        ex, ey = bx - ax, by - ay
        t = np.clip(((sx - ax) * ex + (sy - ay) * ey) / max(ex * ex + ey * ey, 1e-9), 0, 1)
        d = np.hypot(sx - ax - t * ex, sy - ay - t * ey)
        lines[i0:i1, j0:j1] = np.maximum(lines[i0:i1, j0:j1], np.exp(-(d / w) ** 2))
    noise = fbm(n, 9, base=5, octaves=5)
    edge = smoothstep(0.5, 0.3, r + (noise - 0.5) * 0.16)
    mottle = smoothstep(0.35, 0.75, noise) * smoothstep(0.48, 0.05, r)
    fine = smoothstep(0.55, 0.9, fbm(n, 13, base=24, octaves=3))
    a = np.clip(0.95 * lines + 0.35 * mottle + 0.25 * fine * edge + 0.3 * np.exp(-(r / 0.1) ** 2), 0, 1) * edge
    rgb = np.clip(0.8 + 0.2 * lines + 0.1 * noise, 0, 1)
    save(path, np.repeat(rgb[..., None], 3, axis=-1), a, size)


def draw_glint(path, size=64):
    x, y = grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    core = np.exp(-(r / 0.04) ** 2)
    glow = np.exp(-(r / 0.15) ** 2) * 0.3
    rays = (np.exp(-(dx / 0.01) ** 2) * np.exp(-np.abs(dy) / 0.17) +
            np.exp(-(dy / 0.01) ** 2) * np.exp(-np.abs(dx) / 0.17))
    diag = (np.exp(-((dx - dy) / 0.013) ** 2) + np.exp(-((dx + dy) / 0.013) ** 2)) * np.exp(-r / 0.08) * 0.4
    a = np.clip(core + glow + rays + diag, 0, 1) * smoothstep(0.5, 0.42, r)
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_mote(path, size=64):
    x, y = grid(size)
    r = np.hypot(x - 0.5, y - 0.5)
    a = np.clip(np.exp(-(r / 0.07) ** 2) + 0.45 * np.exp(-(r / 0.22) ** 2), 0, 1) * smoothstep(0.5, 0.4, r)
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_glow(path, size=64):
    x, y = grid(size)
    r = np.hypot(x - 0.5, y - 0.5) * 2
    a = np.clip(np.exp(-(r / 0.42) ** 2) * 0.8 + np.exp(-(r / 0.12) ** 2) * 0.4, 0, 1) * smoothstep(1.0, 0.85, r)
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_mist(path, size=128):
    x, y = grid(size)
    n = fbm(size * SS, 23, base=3, octaves=5)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    shape = smoothstep(0.95, 0.1, r + (n - 0.5) * 0.55)
    a = shape * (0.3 + 0.7 * smoothstep(0.3, 0.8, n)) * 0.85
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_ring(path, size=256):
    x, y = grid(size)
    r = np.hypot(x - 0.5, y - 0.5) * 2
    n = fbm(size * SS, 31, base=6, octaves=4)
    ring = np.exp(-((r - 0.86) / 0.035) ** 2)
    inner = np.exp(-((r - 0.86) / 0.18) ** 2) * (r < 0.86) * 0.35
    a = np.clip((ring + inner) * (0.55 + 0.6 * n), 0, 1) * smoothstep(1.0, 0.95, r)
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_swirl(path, size=256):
    x, y = grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy) * 2
    th = np.arctan2(dy, dx)
    n = fbm(size * SS, 51, base=5, octaves=4)
    arms = (0.5 + 0.5 * np.cos(3 * th + 7.5 * r + (n - 0.5) * 1.2)) ** 3
    a = np.clip(arms * smoothstep(1.0, 0.25, r) * smoothstep(0.0, 0.18, r) * 0.75
                + 0.35 * np.exp(-(r / 0.45) ** 2), 0, 1) * smoothstep(1.0, 0.9, r)
    save(path, (1.0, 1.0, 1.0), a, size)


PETALS = [  # (half width, curl, bend, top, notch depth)
    (0.30, 0.0, 0.0, 0.94, 0.09),
    (0.24, 0.28, 0.06, 0.95, 0.08),
    (0.34, -0.1, -0.03, 0.84, 0.1),
    (0.27, -0.3, -0.08, 0.92, 0.07),
]


def draw_petal_frames(directory, size=128):
    x, y = grid(size)
    names = []
    for i, (w, curl, bend, top, nd) in enumerate(PETALS):
        base_y = 0.92
        T = (base_y - y) / (base_y - (1 - top) * 0.5 - 0.04)          # 0 at base, ~1 at top
        xc = (x - 0.5) - bend * (T - 0.5) ** 2 * 4 * (T > 0)
        side = np.where(xc < 0, 1.0 + curl * 0.5, 1.0 - curl * 0.5)
        X = xc / (w * side)
        f = 0.38 + 0.62 * np.clip(T, 0, 1) ** 0.8                     # narrow at the base
        e = (X / f) ** 2 + ((T - 0.56) / 0.47) ** 2                    # egg-shaped body
        inside = e <= 1.0
        notch = (T > 1.03 - nd * (1 - np.abs(X) / 0.24)) & (np.abs(X) < 0.24)
        inside &= ~notch
        inside &= T >= 0.0
        edge = np.clip(1.0 - e, 0, 1)
        shade = 0.66 + 0.34 * smoothstep(0.0, 0.62, T)                # deeper at the base, white tip
        shade += 0.06 * np.exp(-(X / 0.05) ** 2) * (T < 0.8)          # centre crease highlight
        veins = 0.05 * np.cos(np.arctan2(xc, np.maximum(T, 1e-3) * 0.6) * 26)
        shade += veins * smoothstep(0.1, 0.5, T)
        shade -= 0.12 * np.exp(-(edge / 0.06) ** 2)                    # darker rim so the outline reads
        shade += curl * 0.18 * np.clip(X, -1, 1)                       # curled side catches light
        shade = np.clip(shade, 0, 1)
        rgb = np.stack([shade, shade * 0.97, shade * 0.985], axis=-1)
        a = inside * (0.9 + 0.08 * smoothstep(0.0, 0.25, edge))
        name = f'petal_s{i}.png'
        save(directory / name, rgb, a, size)
        names.append(name)
    return names


def multi_sequence(draw_frames):
    """pfx.run writes 'sequence 0 / loop / frame <f> <spf>' per returned name; fold the names into one
    entry so every frame becomes its own single-frame sequence (picked by C_INIT_RandomSequence)."""
    def wrapped(directory):
        names = draw_frames(directory)
        body = names[0]
        for k, nm in enumerate(names[1:], start=1):
            body += f' 1\nsequence {k}\nframe {nm}'
        return [body]
    return wrapped


TEXTURES = {
    'ice_frost': (draw_frost, 256),
    'nature_glint': (draw_glint, 64),
    'nature_mote': (draw_mote, 64),
    'nature_glow': (draw_glow, 64),
    'nature_mist': (draw_mist, 128),
    'nature_ring': (draw_ring, 256),
    'nature_swirl': (draw_swirl, 256),
}
SHEETS = {
    'ice_crystal': (multi_sequence(draw_crystal_frames), 512, 1),
    'ice_shard': (multi_sequence(draw_shard_frames), 128, 1),
    'petal': (multi_sequence(draw_petal_frames), 256, 1),
}

if __name__ == '__main__':
    pfx.run('nature', __file__, SYSTEMS, TEXTURES, SHEETS)
