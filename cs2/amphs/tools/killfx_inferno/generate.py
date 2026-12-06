"""Inferno kill effects (misc > kill effects > custom): "hell portal" and "meteor".

Read tools/killfx_common/CONTRACT.md first (CP0 death origin, CP1 tint, CP2 size/density,
CP3 duration/speed, CP4 killer eye).

hell portal  (killfx_inferno_portal_v1, ~3 s + embers)
  root      = the rune circle: one ground-aligned particle (WORLD_Z_ALIGNED) that opens fast,
              turns slowly (roll speed = CP3.y), flickers and collapses at the end.
  children  = counter-rotating pentagram sigil, the lava pool (black abyss + glowing veins),
              lava bubbles, an ignition "fuse" racing around the ring (C_INIT_RingWave),
              the eruption burst, continuous flame tongues on the ring, embers, ash,
              floating rune glyphs, dark smoke, heat haze (refract) and the closing flash
              (flash + spark fountain).
  Ring / sigil / lava / glyph / ember colors follow CP1. The flames follow CP1 too: they use a
  procedural white flame sheet drawn with a high overbright, so the dim edges show the tint and
  the dense core clips toward yellow-white (looks like real fire with the default red-orange,
  and stays coherent with any custom color).

meteor  (killfx_inferno_meteor_v1, fall 0.75 s + ~3.3 s aftermath)
  root      = the meteor head. A pre-emission op parks CP6 on CP0 and turns it toward the
              killer (CP4, 2D); the head spawns in CP6 local space at (-120, 520, 560) (a bit
              behind the victim, off to the side of the killer's view, high up) with velocity
              -offset/0.75 in the same frame, so it always lands on CP0 at exactly 0.75 s
              whatever the orientation turns out to be.
  children  = ground target glow, fire/smoke/spark trails (from the parent particle), and the
              impact set (child delay 0.75 s): flash + fireball + fire column, glowing debris
              chunks with fire trails, spark burst, ground shockwave + dust ring, refract shock,
              scorched crater with molten cracks, crater embers and smoke.
  Fire follows CP1 (desaturated stock fire sheets + procedural textures, overbright);
  smoke, dust and the rock bodies keep fixed colors.
"""
from pathlib import Path
import math
import sys

import numpy as np
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import pfx  # noqa: E402
from pfx import lit, rand, cp_comp, vec, vcomp, init_float, life, speed_scale, count, child, system  # noqa: E402

G = 'inferno'
TEX = f'materials/particles/amphs_killfx_{G}'

# ---------------------------------------------------------------- stock textures (verified in pak01)
GLOW = 'materials/particle/particle_glow_05.vtex'
SMOKE = 'materials/particle/smoke1/smoke1.vtex'                                   # 16 sequences
FIRE_DESAT = 'materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex'      # 4 sequences
FIRE_BURST = 'materials/particle/fire/fire_burst/fire_burst.vtex'                 # 2 sequences
SPARKS = 'materials/particle/sparks/sparks.vtex'
WARP = 'materials/particle/warp5_explosion.vtex'


def t(name):
    return f'{TEX}/{name}.vtex'


# ---------------------------------------------------------------- particle building blocks
F_POS, F_LIFE, F_RADIUS, F_ROLL, F_ROLL_SPEED, F_COLOR, F_ALPHA, F_SEQ, F_TRAIL = 0, 1, 3, 4, 5, 6, 7, 9, 10
ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
ALPHA = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
FLAT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}
SOFT = {'m_nFeatheringMode': 'PARTICLE_DEPTH_FEATHERING_ON_OPTIONAL'}
FIT = {'m_nAnimationType': 'ANIMATION_TYPE_FIT_LIFETIME', 'm_flAnimationRate': 1.0}
NO_ANIM = {'m_flAnimationRate': 0.0}
TINT = pfx.TINT
DECAY = {'_class': 'C_OP_Decay'}
SPIN = {'_class': 'C_OP_SpinUpdate'}
# per-renderer tint (multiplies the particle color by CP1/255 for this renderer only)
TINT_SCALE = vcomp(cp_comp(1, 0, 1 / 255), cp_comp(1, 1, 1 / 255), cp_comp(1, 2, 1 / 255))


def D(base):
    """Timeline value (emitter start / duration) scaled by the duration slider CP3.x."""
    return cp_comp(3, 0, base)


def S(base):
    """Distance scaled by the size slider CP2.x."""
    return cp_comp(2, 0, base)


def burst(n, start=None):
    e = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n)}
    if start is not None:
        e['m_flStartTime'] = start
    return e


def one(start=None):
    e = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(1)}
    if start is not None:
        e['m_flStartTime'] = start
    return e


def stream(rate, start, duration):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': count(rate),
            'm_flStartTime': start, 'm_flEmissionDuration': duration}


def at(z=0.0, cp=0):
    return {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec([0, 0, z]), 'm_vecMax': vec([0, 0, z]),
            'm_nControlPointNumber': cp}


def box(lo, hi):
    return {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec(lo), 'm_vecMax': vec(hi)}


def disk(r_min, r_max, z=0.0, flat=True, speed=None):
    """Points on a horizontal disk/ring around CP0 (radii in units, scaled by the size slider)."""
    d = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_fRadiusMin': S(r_min), 'm_fRadiusMax': S(r_max),
         'm_vecDistanceBias': [1.0, 1.0, 0.0 if flat else 1.0]}
    if speed is not None:
        d['m_fSpeedMin'], d['m_fSpeedMax'] = lit(speed[0]), lit(speed[1])
    out = [d]
    if z:
        out.append(offset([0, 0, z], [0, 0, z]))
    return out


def offset(lo, hi):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': vec(lo), 'm_OffsetMax': vec(hi)}


def velocity(lo, hi, cp=0):
    d = {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(lo),
         'm_LocalCoordinateSystemSpeedMax': vec(hi)}
    if cp:
        d['m_nControlPointNumber'] = cp
    return d


def from_parent(vel_scale=0.0):
    return {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': float(vel_scale),
            'm_bRandomDistribution': True}


def seq(lo, hi):
    return {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': lo, 'm_nSequenceMax': hi}


def color(rgb):
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(rgb), 'm_ColorMax': list(rgb)}


def move(gravity=(0, 0, 0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(gravity), 'm_fDrag': lit(drag)}


def radius(s0, s1, t0=0.0, t1=1.0, bias=0.5):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': float(t0), 'm_flEndTime': float(t1),
            'm_flStartScale': float(s0), 'm_flEndScale': float(s1), 'm_flBias': float(bias)}


def fade(fin, fout):
    ops = []
    if fin:
        ops.append({'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': float(fin)})
    if fout:
        ops.append({'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': float(fout)})
    return ops


def flicker(rate, f0, f1, field=F_ALPHA):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': field, 'm_RateMin': -rate, 'm_RateMax': rate,
            'm_FrequencyMin': float(f0), 'm_FrequencyMax': float(f1)}


def wobble(rate, f0, f1):
    """Sideways drift of rising particles (position oscillation, like soulfx)."""
    return {'_class': 'C_OP_OscillateVector', 'm_nField': F_POS,
            'm_RateMin': [-rate, -rate, 0.0], 'm_RateMax': [rate, rate, 0.0],
            'm_FrequencyMin': [f0, f0, 1.0], 'm_FrequencyMax': [f1, f1, 1.0]}


def spr(texture, blend=ADD, radius_scale=1.0, alpha=1.0, overbright=1.0, **extra):
    return pfx.sprites(texture, blend=blend, radius=S(radius_scale), alpha=alpha, overbright=overbright, **extra)


def trails(texture, overbright, max_length, radius_scale=1.0, **extra):
    r = {'_class': 'C_OP_RenderTrails',
         'm_vecTexturesInput': [{'m_hTexture': pfx.R(texture)}],
         'm_nOutputBlendMode': ADD,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': S(radius_scale),
         'm_flMaxLength': float(max_length), 'm_flLengthFadeInTime': 0.05}
    r.update(extra)
    return r


def refract(texture, amount, radius_scale=1.0):
    # Valve heat distortion recipe (explosion_c4_distort: warp5 normal map + m_bRefract),
    # same field set as tools/skyfx_cosmic refract_renderer.
    return {'_class': 'C_OP_RenderSprites',
            'm_vecTexturesInput': [{'m_hTexture': pfx.R(texture)}],
            'm_bRefract': True, 'm_flRefractAmount': lit(amount),
            'm_nRefractBlurRadius': 0, 'm_nRefractBlurType': 'BLURFILTER_BOX',
            'm_bGammaCorrectVertexColors': False,
            'm_flRadiusScale': S(radius_scale), 'm_flAnimationRate': 0.0}


# =============================================================================== HELL PORTAL
RING_R = 62.0       # rune circle radius (u); flames burn on it
PORTAL_LIFE = 3.0   # ring lifetime at duration 1
CLOSE_T0 = 0.82     # normalized time the ring starts collapsing (2.46 s)
CLOSE_FLASH = 2.86  # s: closing flash / spark fountain
PORTAL_BOX = 170.0
PORTAL_CHILDREN = ['killfx_inferno_portal_sigil_v1', 'killfx_inferno_portal_lava_v1',
                   'killfx_inferno_portal_bubbles_v1', 'killfx_inferno_portal_fuse_v1',
                   'killfx_inferno_portal_erupt_v1', 'killfx_inferno_portal_flames_v1',
                   'killfx_inferno_portal_embers_v1', 'killfx_inferno_portal_ash_v1',
                   'killfx_inferno_portal_runes_v1', 'killfx_inferno_portal_smoke_v1',
                   'killfx_inferno_portal_haze_v1', 'killfx_inferno_portal_close_v1']


def open_close(overshoot=1.08):
    """Radius timeline shared by the ground layers: snap open, settle, hold, collapse."""
    return [radius(0.04, overshoot, 0.0, 0.1, 0.78),
            radius(overshoot, 1.0, 0.1, 0.17, 0.5),
            radius(1.0, 0.0, CLOSE_T0, 1.0, 0.32)]


def portal():
    return system(1, [one()],
        [at(2.5), *life(PORTAL_LIFE),
         init_float(F_RADIUS, lit(RING_R * 1.18)),          # texture's outer circle sits at 0.955 r
         init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, cp_comp(3, 1, 0.55))],    # turns ~32 deg/s at speed 1
        [SPIN, *open_close(),
         *fade(0.04, 0.08), flicker(6.0, 4.0, 9.0), TINT, DECAY],
        [spr(GLOW, radius_scale=1.55, alpha=0.55, overbright=2.0, **FLAT),
         spr(t('inferno_rune_ring'), overbright=3.2, **FLAT),
         spr(t('inferno_rune_ring'), radius_scale=1.0, alpha=0.35, overbright=6.0,
             m_bOnlyRenderInEffectsBloomPass=True, **FLAT)],
        children=PORTAL_CHILDREN, box=PORTAL_BOX)


def portal_sigil():
    return system(1, [one()],
        [at(3.0), *life(PORTAL_LIFE),
         init_float(F_RADIUS, lit(RING_R * 0.74)),
         init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, cp_comp(3, 1, -0.95))],   # counter-rotates
        [SPIN, *open_close(1.15), *fade(0.07, 0.08), flicker(4.0, 2.5, 6.0), TINT, DECAY],
        [spr(t('inferno_sigil'), overbright=2.6, **FLAT)], box=PORTAL_BOX)


def portal_lava():
    # three slowly counter-turning layers of veins over a black abyss
    return system(3, [burst(3)],
        [at(1.5), *life(PORTAL_LIFE),
         init_float(F_RADIUS, rand(RING_R * 0.84, RING_R * 0.9)),
         init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-0.35, 0.35)),
         init_float(F_ALPHA, rand(0.6, 0.9))],
        [SPIN, *open_close(), *fade(0.06, 0.1), flicker(1.2, 1.5, 4.0), TINT, DECAY],
        [spr(t('inferno_abyss'), blend=ALPHA, radius_scale=0.8, alpha=0.6, **FLAT),
         spr(t('inferno_lava'), overbright=2.4, **FLAT),
         spr(GLOW, radius_scale=0.9, alpha=0.18, overbright=2.0, **FLAT)], box=PORTAL_BOX)


def portal_bubbles():
    # molten bubbles swelling and popping inside the pool
    return system(int(40 * 2.5), [stream(26, D(0.3), D(2.1))],
        [*disk(0, RING_R * 0.8, 2.0), *life(rand(0.45, 0.9)),
         init_float(F_RADIUS, rand(3.0, 7.5)), init_float(F_ALPHA, rand(0.5, 1.0))],
        [radius(0.2, 1.4, 0.0, 0.85, 0.6), radius(1.4, 2.2, 0.85, 1.0),
         *fade(0.2, 0.18), TINT, DECAY],
        [spr(t('inferno_ember'), overbright=4.0, **FLAT),
         spr(GLOW, radius_scale=2.2, alpha=0.3, overbright=2.0, **FLAT)], box=PORTAL_BOX)


def portal_fuse():
    # ignition racing once around the circle (even ring distribution, one orbit per burst)
    ring = {'_class': 'C_INIT_RingWave', 'm_flParticlesPerOrbit': lit(70.0),
            'm_flInitialRadius': S(RING_R), 'm_flThickness': lit(0.0),
            'm_flInitialSpeedMin': lit(0.0), 'm_flInitialSpeedMax': lit(0.0),
            'm_bEvenDistribution': True, 'm_bXYVelocityOnly': True}
    return system(int(70 * 2.5), [stream(240, lit(0.0), D(0.29))],
        [ring, offset([0, 0, 2], [0, 0, 6]), *life(rand(0.35, 0.6)),
         init_float(F_RADIUS, rand(9, 16)), init_float(F_ROLL, rand(-0.25, 0.25)),
         velocity([0, 0, 50], [0, 0, 120]), speed_scale()],
        [move((0, 0, 60), 0.15), radius(0.5, 1.6, 0, 1, 0.65), *fade(0.05, 0.4), TINT, DECAY],
        [spr(t('inferno_flame'), overbright=3.4, **FIT),
         spr(GLOW, radius_scale=1.8, alpha=0.35, overbright=3.0)], box=PORTAL_BOX)


def portal_erupt():
    # the portal bursts open: a crown of tall flames shooting up from the ring
    return system(int(44 * 2.5), [burst(44, D(0.22))],
        [*disk(RING_R * 0.9, RING_R, 4.0), *life(rand(0.6, 0.95)),
         init_float(F_RADIUS, rand(20, 32)), init_float(F_ROLL, rand(-0.2, 0.2)),
         velocity([-25, -25, 230], [25, 25, 420]), speed_scale()],
        [move((0, 0, 40), 0.12), radius(0.45, 1.7, 0, 1, 0.7), *fade(0.04, 0.45), TINT, DECAY],
        [spr(t('inferno_flame'), overbright=3.0, **FIT, **SOFT),
         spr(GLOW, radius_scale=1.4, alpha=0.22, overbright=2.0)], box=PORTAL_BOX)


def portal_flames():
    # continuous flame tongues licking up along the ring
    return system(int(100 * 2.5), [stream(135, D(0.26), D(2.25))],
        [*disk(RING_R * 0.88, RING_R * 1.02, 3.0), *life(rand(0.42, 0.78)),
         init_float(F_RADIUS, rand(10, 19)), init_float(F_ROLL, rand(-0.18, 0.18)),
         init_float(F_ALPHA, rand(0.55, 0.9)),
         velocity([-8, -8, 70], [8, 8, 150]), speed_scale()],
        [move((0, 0, 60), 0.08), radius(0.55, 1.35, 0, 1, 0.6), *fade(0.08, 0.35), TINT, DECAY],
        [spr(t('inferno_flame'), overbright=2.7, **FIT, **SOFT)], box=PORTAL_BOX)


def portal_embers():
    return system(int(130 * 2.5), [stream(80, D(0.25), D(2.4))],
        [*disk(0, RING_R * 1.05, 4.0), *life(rand(0.9, 1.6)),
         init_float(F_RADIUS, rand(0.9, 2.3)), init_float(F_ALPHA, rand(0.6, 1.0)),
         velocity([-18, -18, 45], [18, 18, 130]), speed_scale()],
        [move((0, 0, 20), 0.03), wobble(40.0, 0.6, 1.6), radius(1.0, 0.3, 0.5, 1.0),
         *fade(0.08, 0.4), flicker(12.0, 5.0, 12.0), TINT, DECAY],
        [spr(t('inferno_ember'), overbright=5.0),
         spr(GLOW, radius_scale=3.2, alpha=0.25, overbright=2.0)], box=PORTAL_BOX)


def portal_ash():
    return system(int(60 * 2.5), [stream(30, D(0.4), D(2.0))],
        [*disk(0, RING_R * 1.1, 6.0), *life(rand(1.3, 1.8)),
         init_float(F_RADIUS, rand(1.6, 3.4)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-4, 4)), init_float(F_ALPHA, rand(0.55, 0.9)),
         velocity([-10, -10, 35], [10, 10, 80]), speed_scale()],
        [move((0, 0, 10), 0.04), wobble(55.0, 0.4, 1.1), SPIN, *fade(0.15, 0.4), DECAY],
        [spr(t('inferno_ash'), blend=ALPHA)], box=PORTAL_BOX)


def portal_runes():
    # glyphs lifting off the circle, morphing through the rune sheet as they rise
    return system(int(26 * 2.5), [stream(13, D(0.45), D(1.9))],
        [*disk(RING_R * 0.75, RING_R * 0.95, 8.0), *life(rand(1.2, 1.9)),
         init_float(F_RADIUS, rand(5, 8)), init_float(F_ROLL, rand(-0.3, 0.3)),
         velocity([-6, -6, 22], [6, 6, 45]), speed_scale()],
        [move((0, 0, 0), 0.03), wobble(18.0, 0.5, 1.0), radius(0.6, 1.1, 0, 0.3),
         *fade(0.2, 0.45), flicker(3.0, 7.0, 13.0), TINT, DECAY],
        [spr(t('inferno_glyphs'), overbright=3.0, m_flAnimationRate=5.0, m_bAnimateInFPS=True),
         spr(GLOW, radius_scale=2.0, alpha=0.2, overbright=2.0)], box=PORTAL_BOX)


def portal_smoke():
    return system(int(36 * 2.5), [stream(16, D(0.45), D(2.0))],
        [*disk(RING_R * 0.4, RING_R * 1.0, 40.0), *life(rand(1.4, 1.8)),
         seq(0, 15), init_float(F_RADIUS, rand(20, 34)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-0.4, 0.4)), init_float(F_ALPHA, rand(0.25, 0.45)),
         color((38, 26, 24)),
         velocity([-12, -12, 45], [12, 12, 85]), speed_scale()],
        [move((0, 0, 8), 0.03), SPIN, radius(0.7, 2.2, 0, 1, 0.4), *fade(0.25, 0.5), DECAY],
        [spr(SMOKE, blend=ALPHA, **NO_ANIM, **SOFT)], box=PORTAL_BOX)


def portal_haze():
    return system(int(14 * 2.5), [stream(9, D(0.35), D(2.2))],
        [*disk(0, RING_R * 0.85, 20.0), *life(rand(0.9, 1.3)),
         init_float(F_RADIUS, rand(30, 48)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-0.8, 0.8)),
         velocity([0, 0, 50], [0, 0, 90]), speed_scale()],
        [move((0, 0, 0), 0.03), SPIN, radius(0.6, 1.3), *fade(0.3, 0.4), DECAY],
        [refract(WARP, 0.035)], box=PORTAL_BOX)


def portal_close():
    # the circle snaps shut: white-hot flash in the middle and a fountain of sparks
    return system(int(70 * 2.5),
        [burst(60, D(CLOSE_FLASH))],
        [*disk(0, 10, 8.0), *life(rand(0.5, 1.0)),
         init_float(F_RADIUS, rand(1.2, 2.4)),
         init_float(F_TRAIL, rand(0.05, 0.1)),
         velocity([-120, -120, 200], [120, 120, 450]), speed_scale()],
        [move((0, 0, -480), 0.02), *fade(0.0, 0.4), TINT, DECAY],
        [trails(SPARKS, 5.0, 60.0, m_flRadiusTaper=0.3)],
        children=['killfx_inferno_portal_flash_v1'], box=PORTAL_BOX)


def portal_flash():
    return system(2, [one(D(CLOSE_FLASH - 0.04))],
        [at(14.0), *life(0.42), init_float(F_RADIUS, lit(78.0))],
        [radius(0.2, 1.2, 0, 0.25, 0.8), radius(1.2, 0.4, 0.25, 1.0), *fade(0.0, 0.85), TINT, DECAY],
        [spr(GLOW, overbright=4.0),
         spr(t('inferno_shock_ring'), radius_scale=0.8, overbright=3.0, **FLAT)], box=PORTAL_BOX)


# =============================================================================== METEOR
FALL = 0.75                                 # fixed fall time (impact children are delayed by it)
START = (-120.0, 520.0, 560.0)              # CP6 local: x toward the killer, y sideways, z up
FALL_V = [-c / FALL for c in START]
METEOR_BOX = 620.0
CP_AIM = 6                                  # private CP: CP0 position, facing the killer in 2D
IMPACT = ['killfx_inferno_meteor_flash_v1', 'killfx_inferno_meteor_fireball_v1',
          'killfx_inferno_meteor_column_v1', 'killfx_inferno_meteor_debris_v1',
          'killfx_inferno_meteor_sparks_v1', 'killfx_inferno_meteor_shock_v1',
          'killfx_inferno_meteor_dust_v1', 'killfx_inferno_meteor_warp_v1',
          'killfx_inferno_meteor_crater_v1', 'killfx_inferno_meteor_embers_v1',
          'killfx_inferno_meteor_smoke_v1']


def meteor():
    aim = [{'_class': 'C_OP_SetSingleControlPointPosition', 'm_nCP1': CP_AIM, 'm_vecCP1Pos': vec([0, 0, 0])},
           {'_class': 'C_OP_SetCPOrientationToPointAtCP', 'm_nInputCP': 4, 'm_nOutputCP': CP_AIM,
            'm_b2DOrientation': True, 'm_bAvoidSingularity': True}]
    spawn = {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec(START), 'm_vecMax': vec(START),
             'm_nControlPointNumber': CP_AIM, 'm_bLocalSpace': True}
    return system(1, [one()],
        [spawn, velocity(FALL_V, FALL_V, cp=CP_AIM),
         init_float(F_LIFE, lit(FALL)),                  # fixed: must die on the ground
         init_float(F_RADIUS, lit(26.0)), init_float(F_TRAIL, lit(0.16))],
        [move(), *fade(0.08, 0.0), flicker(8.0, 9.0, 16.0), TINT, DECAY],
        [spr(GLOW, radius_scale=4.2, alpha=0.55, overbright=2.5),
         trails(GLOW, 4.0, 260.0, radius_scale=1.5, m_flRadiusTaper=0.2),
         spr(t('inferno_meteor_core'), overbright=4.0)],
        children=['killfx_inferno_meteor_mark_v1', 'killfx_inferno_meteor_trail_fire_v1',
                  'killfx_inferno_meteor_trail_smoke_v1', 'killfx_inferno_meteor_trail_sparks_v1',
                  *[child(c, FALL) for c in IMPACT]],
        box=METEOR_BOX, m_PreEmissionOperators=aim)


def meteor_mark():
    # heat spot on the ground under the incoming meteor (grows until the impact)
    return system(1, [one()],
        [at(2.0), init_float(F_LIFE, lit(FALL + 0.06)), init_float(F_RADIUS, lit(70.0)),
         init_float(F_ROLL, rand(0, 6.283))],
        [radius(0.25, 1.0, 0, 1, 0.35), *fade(0.9, 0.0), TINT, DECAY],
        [spr(t('inferno_crater'), alpha=0.55, overbright=2.0, **FLAT),
         spr(GLOW, radius_scale=1.3, alpha=0.4, overbright=2.0, **FLAT)], box=METEOR_BOX)


def meteor_trail_fire():
    return system(int(140 * 2.5), [stream(360, lit(0.0), lit(FALL))],
        [from_parent(0.06), offset([-7, -7, -7], [7, 7, 7]), *life(rand(0.22, 0.42)),
         seq(0, 3), init_float(F_RADIUS, rand(16, 30)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-2, 2)), init_float(F_ALPHA, rand(0.7, 1.0))],
        [move((0, 0, 40), 0.8), SPIN, radius(0.9, 2.1, 0, 1, 0.6), *fade(0.05, 0.5), TINT, DECAY],
        [spr(FIRE_DESAT, overbright=3.2, **FIT)], box=METEOR_BOX)


def meteor_trail_smoke():
    return system(int(80 * 2.5), [stream(110, lit(0.02), lit(FALL - 0.02))],
        [from_parent(0.0), offset([-6, -6, -6], [6, 6, 6]), *life(rand(1.2, 1.8)),
         seq(0, 15), init_float(F_RADIUS, rand(16, 26)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-0.6, 0.6)), init_float(F_ALPHA, rand(0.35, 0.6)),
         color((46, 40, 38)), velocity([-10, -10, -4], [10, 10, 16])],
        [move((0, 0, 10), 0.6), SPIN, radius(0.6, 2.8, 0, 1, 0.35), *fade(0.1, 0.55), DECAY],
        [spr(SMOKE, blend=ALPHA, **NO_ANIM)], box=METEOR_BOX)


def meteor_trail_sparks():
    return system(int(80 * 2.5), [stream(150, lit(0.0), lit(FALL))],
        [from_parent(0.15), *life(rand(0.3, 0.6)),
         init_float(F_RADIUS, rand(1.0, 2.0)), init_float(F_TRAIL, rand(0.04, 0.08)),
         velocity([-110, -110, -60], [110, 110, 90]), speed_scale()],
        [move((0, 0, -400), 0.05), *fade(0.0, 0.4), TINT, DECAY],
        [trails(SPARKS, 4.0, 50.0)], box=METEOR_BOX)


def meteor_flash():
    return system(2, [one()],
        [at(24.0), *life(0.32), init_float(F_RADIUS, lit(230.0))],
        [radius(0.3, 1.0, 0, 0.2, 0.8), *fade(0.0, 0.8), TINT, DECAY],
        [spr(GLOW, overbright=5.0),
         spr(t('inferno_meteor_core'), radius_scale=0.45, overbright=6.0)], box=METEOR_BOX)


def meteor_fireball():
    # fat rolling fire plume blowing out and up from the impact
    return system(int(22 * 2.5), [burst(20)],
        [*disk(0, 22, 18.0, flat=False), *life(rand(0.55, 1.0)),
         seq(0, 1), init_float(F_RADIUS, rand(42, 70)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-1.2, 1.2)),
         velocity([-260, -260, 60], [260, 260, 330]), speed_scale()],
        [move((0, 0, 140), 0.15), SPIN, radius(0.5, 1.6, 0, 1, 0.7), *fade(0.03, 0.5), TINT, DECAY],
        [spr(FIRE_BURST, overbright=3.0, **FIT, **SOFT),
         spr(FIRE_DESAT, radius_scale=0.7, overbright=3.5, **FIT)], box=METEOR_BOX)


def meteor_column():
    # vertical jet of flame shooting out of the crater
    return system(int(24 * 2.5), [burst(22)],
        [*disk(0, 14, 6.0), *life(rand(0.5, 0.9)),
         init_float(F_RADIUS, rand(24, 40)), init_float(F_ROLL, rand(-0.2, 0.2)),
         velocity([-40, -40, 380], [40, 40, 760]), speed_scale()],
        [move((0, 0, 0), 0.1), radius(0.5, 1.8, 0, 1, 0.65), *fade(0.03, 0.5), TINT, DECAY],
        [spr(t('inferno_flame'), overbright=3.2, **FIT, **SOFT),
         spr(GLOW, radius_scale=1.3, alpha=0.2, overbright=2.0)], box=METEOR_BOX)


def meteor_debris():
    # glowing rock chunks thrown out with gravity; each one leaves a fire trail (child)
    return system(int(34 * 2.5), [burst(34)],
        [*disk(0, 16, 14.0, flat=False), *life(rand(0.75, 1.15)),
         init_float(F_RADIUS, rand(3.0, 7.5)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-9, 9)),
         velocity([-300, -300, 300], [300, 300, 560]), speed_scale()],
        [move((0, 0, -820), 0.04), SPIN, *fade(0.0, 0.3), DECAY],
        [spr(t('inferno_rock'), blend=ALPHA),
         spr(t('inferno_rock_glow'), overbright=3.0, m_vecColorScale=TINT_SCALE),
         spr(GLOW, radius_scale=3.0, alpha=0.4, overbright=2.0, m_vecColorScale=TINT_SCALE)],
        children=['killfx_inferno_meteor_debris_trail_v1'], box=METEOR_BOX)


def meteor_debris_trail():
    return system(int(110 * 2.5), [stream(260, lit(0.0), D(1.1))],
        [from_parent(0.05), *life(rand(0.18, 0.36)),
         seq(0, 3), init_float(F_RADIUS, rand(4, 8)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ALPHA, rand(0.6, 1.0))],
        [move((0, 0, 30), 0.5), radius(1.0, 2.2, 0, 1, 0.6), *fade(0.05, 0.5), TINT, DECAY],
        [spr(FIRE_DESAT, overbright=3.0, **FIT)], box=METEOR_BOX)


def meteor_sparks():
    return system(int(120 * 2.5), [burst(120)],
        [*disk(0, 10, 6.0, flat=False), *life(rand(0.4, 0.95)),
         init_float(F_RADIUS, rand(1.0, 2.2)), init_float(F_TRAIL, rand(0.04, 0.09)),
         velocity([-520, -520, 120], [520, 520, 760]), speed_scale()],
        [move((0, 0, -600), 0.03), *fade(0.0, 0.35), TINT, DECAY],
        [trails(SPARKS, 5.0, 90.0, m_flRadiusTaper=0.3)], box=METEOR_BOX)


def meteor_shock():
    # two expanding ground rings (fast thin + slower wide)
    return system(2, [burst(2)],
        [at(3.0), *life(rand(0.42, 0.6)), init_float(F_RADIUS, rand(200, 280)),
         init_float(F_ROLL, rand(0, 6.283))],
        [radius(0.06, 1.0, 0, 1, 0.82), *fade(0.0, 0.7), TINT, DECAY],
        [spr(t('inferno_shock_ring'), overbright=3.5, **FLAT)], box=METEOR_BOX)


def meteor_dust():
    # dirt / smoke skirt racing outward along the ground
    return system(int(40 * 2.5), [burst(40)],
        [*disk(6, 12, 8.0, speed=(320, 520)), *life(rand(0.8, 1.3)),
         seq(0, 15), init_float(F_RADIUS, rand(18, 30)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-1, 1)), init_float(F_ALPHA, rand(0.3, 0.5)),
         color((88, 74, 64)), velocity([0, 0, 10], [0, 0, 45]), speed_scale()],
        [move((0, 0, 0), 0.1), SPIN, radius(0.5, 2.4, 0, 1, 0.65), *fade(0.03, 0.6), DECAY],
        [spr(SMOKE, blend=ALPHA, **NO_ANIM, **SOFT)], box=METEOR_BOX)


def meteor_warp():
    return system(2, [one()],
        [at(30.0), *life(0.45), init_float(F_RADIUS, lit(230.0)), init_float(F_ROLL, rand(0, 6.283))],
        [radius(0.1, 1.0, 0, 1, 0.8), *fade(0.0, 0.7), DECAY],
        [refract(WARP, 0.08)], box=METEOR_BOX)


def meteor_crater():
    # scorched ground + molten cracks that cool down (alpha) over ~2.6 s
    return system(1, [one()],
        [at(2.0), *life(2.6), init_float(F_RADIUS, lit(86.0)), init_float(F_ROLL, rand(0, 6.283))],
        [radius(0.3, 1.0, 0, 0.06, 0.8), *fade(0.0, 0.62), flicker(3.0, 2.0, 5.0), TINT, DECAY],
        [spr(t('inferno_scorch'), blend=ALPHA, radius_scale=1.15, **FLAT),
         spr(t('inferno_crater'), overbright=3.0, **FLAT),
         spr(GLOW, radius_scale=0.8, alpha=0.35, overbright=2.0, **FLAT)], box=METEOR_BOX)


def meteor_embers():
    return system(int(70 * 2.5), [stream(48, lit(0.05), D(1.7))],
        [*disk(0, 52, 4.0), *life(rand(0.8, 1.4)),
         init_float(F_RADIUS, rand(0.9, 2.2)), init_float(F_ALPHA, rand(0.6, 1.0)),
         velocity([-16, -16, 40], [16, 16, 120]), speed_scale()],
        [move((0, 0, 18), 0.03), wobble(36.0, 0.6, 1.6), radius(1.0, 0.3, 0.5, 1.0),
         *fade(0.08, 0.4), flicker(12.0, 5.0, 12.0), TINT, DECAY],
        [spr(t('inferno_ember'), overbright=5.0),
         spr(GLOW, radius_scale=3.2, alpha=0.25, overbright=2.0)], box=METEOR_BOX)


def meteor_smoke():
    return system(int(26 * 2.5), [stream(13, lit(0.15), D(1.4))],
        [*disk(0, 40, 26.0), *life(rand(1.4, 1.8)),
         seq(0, 15), init_float(F_RADIUS, rand(22, 36)), init_float(F_ROLL, rand(0, 6.283)),
         init_float(F_ROLL_SPEED, rand(-0.4, 0.4)), init_float(F_ALPHA, rand(0.3, 0.5)),
         color((40, 34, 32)), velocity([-10, -10, 40], [10, 10, 80]), speed_scale()],
        [move((0, 0, 8), 0.03), SPIN, radius(0.6, 2.4, 0, 1, 0.4), *fade(0.2, 0.5), DECAY],
        [spr(SMOKE, blend=ALPHA, **NO_ANIM, **SOFT)], box=METEOR_BOX)


SYSTEMS = {
    'killfx_inferno_portal_v1': portal,
    'killfx_inferno_portal_sigil_v1': portal_sigil,
    'killfx_inferno_portal_lava_v1': portal_lava,
    'killfx_inferno_portal_bubbles_v1': portal_bubbles,
    'killfx_inferno_portal_fuse_v1': portal_fuse,
    'killfx_inferno_portal_erupt_v1': portal_erupt,
    'killfx_inferno_portal_flames_v1': portal_flames,
    'killfx_inferno_portal_embers_v1': portal_embers,
    'killfx_inferno_portal_ash_v1': portal_ash,
    'killfx_inferno_portal_runes_v1': portal_runes,
    'killfx_inferno_portal_smoke_v1': portal_smoke,
    'killfx_inferno_portal_haze_v1': portal_haze,
    'killfx_inferno_portal_close_v1': portal_close,
    'killfx_inferno_portal_flash_v1': portal_flash,
    'killfx_inferno_meteor_v1': meteor,
    'killfx_inferno_meteor_mark_v1': meteor_mark,
    'killfx_inferno_meteor_trail_fire_v1': meteor_trail_fire,
    'killfx_inferno_meteor_trail_smoke_v1': meteor_trail_smoke,
    'killfx_inferno_meteor_trail_sparks_v1': meteor_trail_sparks,
    'killfx_inferno_meteor_flash_v1': meteor_flash,
    'killfx_inferno_meteor_fireball_v1': meteor_fireball,
    'killfx_inferno_meteor_column_v1': meteor_column,
    'killfx_inferno_meteor_debris_v1': meteor_debris,
    'killfx_inferno_meteor_debris_trail_v1': meteor_debris_trail,
    'killfx_inferno_meteor_sparks_v1': meteor_sparks,
    'killfx_inferno_meteor_shock_v1': meteor_shock,
    'killfx_inferno_meteor_dust_v1': meteor_dust,
    'killfx_inferno_meteor_warp_v1': meteor_warp,
    'killfx_inferno_meteor_crater_v1': meteor_crater,
    'killfx_inferno_meteor_embers_v1': meteor_embers,
    'killfx_inferno_meteor_smoke_v1': meteor_smoke,
}


# =============================================================================== procedural art
SS = pfx.SS
smoothstep, fbm = pfx.smoothstep, pfx.fbm


def centered(size):
    x, y = pfx.grid(size)
    return (x - 0.5) * 2.0, (y - 0.5) * 2.0          # -1..1, y grows downward


def seg_dist(px, py, ax, ay, bx, by, sx=1.0, sy=1.0):
    """Distance from points to segment(s) a-b; sx/sy scale the axes (anisotropic metric)."""
    vx, vy = bx - ax, by - ay
    tt = np.clip(((px - ax) * vx * sx * sx + (py - ay) * vy * sy * sy) /
                 (vx * vx * sx * sx + vy * vy * sy * sy + 1e-9), 0.0, 1.0)
    return np.hypot((px - ax - tt * vx) * sx, (py - ay - tt * vy) * sy)


def blur(a, radius_px):
    img = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8), 'L')
    return np.asarray(img.filter(ImageFilter.GaussianBlur(radius_px)), np.float32) / 255.0


def periodic_noise(n, cells, seed):
    """Value noise that tiles in both axes (period n)."""
    rng = np.random.default_rng(seed)
    small = (rng.random((cells, cells)) * 255).astype(np.uint8)
    tiled = np.tile(small, (3, 3))
    big = np.asarray(Image.fromarray(tiled, 'L').resize((3 * n, 3 * n), Image.BICUBIC), np.float32) / 255.0
    return big[n:2 * n, n:2 * n]


def periodic_fbm(n, seed, base=4, octaves=4):
    out, amp, total = np.zeros((n, n), np.float32), 1.0, 0.0
    for o in range(octaves):
        out += amp * periodic_noise(n, base << o, seed + 31 * o)
        total += amp
        amp *= 0.5
    return out / total


def angular_noise(theta, octaves, seed, base=6):
    rng = np.random.default_rng(seed)
    out = np.zeros_like(theta)
    for o in range(octaves):
        k = base << o
        for _ in range(3):
            kk = k + int(rng.integers(0, 3))
            out += np.sin(kk * theta + rng.random() * math.tau) / (1.5 ** o)
    return out / np.max(np.abs(out))


LATTICE = [(u, v) for v in (0.15, 0.5, 0.85) for u in (0.2, 0.5, 0.8)]


def random_glyph(rng):
    """3..5 strokes between neighbouring 3x3 lattice nodes (+ optional dot), in a 0..1 cell."""
    strokes = []
    node = int(rng.integers(0, 9))
    for _ in range(int(rng.integers(3, 6))):
        cu, cv = node % 3, node // 3
        nbrs = [(cu + du) + 3 * (cv + dv) for du in (-1, 0, 1) for dv in (-1, 0, 1)
                if (du or dv) and 0 <= cu + du < 3 and 0 <= cv + dv < 3]
        nxt = int(rng.choice(nbrs))
        strokes.append((*LATTICE[node], *LATTICE[nxt]))
        node = nxt if rng.random() < 0.75 else int(rng.integers(0, 9))
    dot = LATTICE[int(rng.integers(0, 9))] if rng.random() < 0.4 else None
    return strokes, dot


def draw_rune_ring(path, size=512):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)

    def circle(r0, w):
        return np.exp(-((r - r0) / w) ** 2)

    lines = np.maximum.reduce([circle(0.955, 0.007), circle(0.925, 0.004),
                               circle(0.70, 0.007), circle(0.665, 0.0035)])
    # tick marks between the two outer circles
    ticks = (np.abs(((th / math.tau * 120) % 1.0) - 0.5) > 0.44) * smoothstep(0.928, 0.932, r) * smoothstep(0.952, 0.948, r)
    lines = np.maximum(lines, ticks * 0.9)

    # glyph band (polar cells)
    n_cells, r0, r1 = 20, 0.725, 0.885
    rng = np.random.default_rng(666)
    glyphs = [random_glyph(rng) for _ in range(n_cells)]
    band = (r > r0 - 0.03) & (r < r1 + 0.03)
    tn = (th[band] / math.tau) % 1.0 * n_cells
    k = np.floor(tn).astype(int)
    u = tn - k
    v = (r[band] - r0) / (r1 - r0)
    v = 1.0 - v                                                # glyph tops face outward
    cell_w = math.tau * 0.805 / n_cells
    sx, sy = cell_w * 0.78, (r1 - r0)
    best = np.full(u.shape, 9.0, np.float32)
    max_s = max(len(g[0]) for g in glyphs)
    for j in range(max_s):
        seg = np.array([g[0][j] if j < len(g[0]) else (9, 9, 9, 9) for g in glyphs], np.float32)
        a = seg[k]
        best = np.minimum(best, seg_dist(u, v, a[:, 0], a[:, 1], a[:, 2], a[:, 3], sx, sy))
    dots = np.array([g[1] if g[1] else (9, 9) for g in glyphs], np.float32)[k]
    best = np.minimum(best, np.abs(np.hypot((u - dots[:, 0]) * sx, (v - dots[:, 1]) * sy) - 0.012))
    # separators: small diamonds between cells
    sep = np.hypot(np.minimum(u, 1 - u) * cell_w, (v - 0.5) * (r1 - r0) * 0.6)
    glyph = np.zeros_like(r)
    glyph[band] = np.maximum(np.exp(-(best / 0.0095) ** 2), smoothstep(0.012, 0.006, sep))
    strokes = np.maximum(lines, glyph)

    halo = blur(strokes, 8) * 1.1 + blur(strokes, 30) * 0.9
    burn = 0.55 + 0.45 * (0.5 + 0.5 * angular_noise(th, 4, 9))
    fill = 0.10 * smoothstep(0.64, 0.68, r) * smoothstep(0.97, 0.94, r)
    alpha = np.clip(strokes + (halo + fill) * burn, 0, 1) * smoothstep(1.0, 0.985, r)
    pfx.save(path, (1.0, 1.0, 1.0), alpha, size)


def draw_sigil(path, size=512):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    w = 0.009
    lines = np.maximum(np.exp(-((r - 0.95) / w) ** 2), np.exp(-((r - 0.905) / 0.005) ** 2))
    lines = np.maximum(lines, np.exp(-((r - 0.33) / 0.006) ** 2))
    pts = [(0.905 * math.cos(math.radians(-90 + 72 * i)), 0.905 * math.sin(math.radians(-90 + 72 * i))) for i in range(5)]
    for i in range(5):
        a, b = pts[i], pts[(i + 2) % 5]
        lines = np.maximum(lines, np.exp(-(seg_dist(X, Y, a[0], a[1], b[0], b[1]) / w) ** 2))
        # small circles at the star points
        lines = np.maximum(lines, np.exp(-((np.hypot(X - a[0], Y - a[1]) - 0.07) / 0.006) ** 2))
    # inner inverted triangle
    tri = [(0.33 * math.cos(math.radians(90 + 120 * i)), 0.33 * math.sin(math.radians(90 + 120 * i))) for i in range(3)]
    for i in range(3):
        a, b = tri[i], tri[(i + 1) % 3]
        lines = np.maximum(lines, 0.85 * np.exp(-(seg_dist(X, Y, a[0], a[1], b[0], b[1]) / 0.006) ** 2))
    # radial spokes between the outer circles
    spokes = (np.abs(((th / math.tau * 40) % 1.0) - 0.5) > 0.46) * smoothstep(0.91, 0.915, r) * smoothstep(0.945, 0.94, r)
    lines = np.maximum(lines, spokes * 0.8)
    halo = blur(lines, 8) * 1.2 + blur(lines, 26) * 0.8
    core = 0.25 * np.exp(-(r / 0.25) ** 2)
    alpha = np.clip(lines + halo + core, 0, 1) * smoothstep(1.0, 0.97, r)
    pfx.save(path, (1.0, 1.0, 1.0), alpha, size)


def draw_lava(path, size=256):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    n = size * SS
    n1, n2 = fbm(n, 101, base=4, octaves=5), fbm(n, 202, base=7, octaves=4)
    ridge = (1.0 - np.abs(2 * n1 - 1)) ** 7
    ridge2 = (1.0 - np.abs(2 * n2 - 1)) ** 9
    veins = np.clip(ridge * 1.1 + ridge2 * 0.7, 0, 1)
    hot = np.exp(-(r / 0.55) ** 2)
    edge = smoothstep(1.0, 0.72, r)
    rim = np.exp(-((r - 0.88) / 0.08) ** 2) * 0.55
    lum = (0.18 * hot + 0.95 * veins * (0.4 + 0.6 * hot) + 0.12 * fbm(n, 303, 3, 3)) * edge + rim * edge
    pfx.save(path, (1.0, 1.0, 1.0), np.clip(lum, 0, 1), size)


def draw_abyss(path, size=128):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    pfx.save(path, (0.0, 0.0, 0.0), smoothstep(1.0, 0.55, r) * 0.96, size)


def draw_ember(path, size=64):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    a = np.exp(-(r / 0.16) ** 2) + 0.45 * np.exp(-(r / 0.45) ** 2)
    pfx.save(path, (1.0, 1.0, 1.0), np.clip(a, 0, 1) * smoothstep(1.0, 0.85, r), size)


def draw_ash(path, size=64):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    edge = 0.66 + 0.1 * angular_noise(th, 3, 77, base=3)
    a = smoothstep(edge, edge - 0.08, r) * 0.95
    shade = 0.07 + 0.10 * fbm(size * SS, 78, 3, 3)
    rim = np.exp(-((r - edge + 0.05) / 0.05) ** 2) * 0.12
    rgb = np.dstack([shade + rim * 1.2, shade * 0.92 + rim * 0.5, shade * 0.88 + rim * 0.3])
    pfx.save(path, rgb, a, size)


def aniso_noise(n, cx, cy, seed):
    """Tileable value noise with cx x cy cells (cy < cx = vertically stretched streaks)."""
    rng = np.random.default_rng(seed)
    small = (rng.random((cy, cx)) * 255).astype(np.uint8)
    big = np.asarray(Image.fromarray(np.tile(small, (3, 3)), 'L').resize((3 * n, 3 * n), Image.BICUBIC),
                     np.float32) / 255.0
    return big[n:2 * n, n:2 * n]


def aniso_fbm(n, cx, cy, seed, octaves=4):
    out, amp, total = np.zeros((n, n), np.float32), 1.0, 0.0
    for o in range(octaves):
        out += amp * aniso_noise(n, cx << o, cy << o, seed + 31 * o)
        total += amp
        amp *= 0.5
    return out / total


def pin_corners(a):
    """resourcecompiler crops every sheet frame to its non-transparent bounds; a 2/255 alpha in
    the four corners keeps all frames full-square and aligned (invisible in game)."""
    a = a.copy()
    k = SS
    for ys in (slice(0, k), slice(-k, None)):
        for xs in (slice(0, k), slice(-k, None)):
            a[ys, xs] = np.maximum(a[ys, xs], 2.0 / 255.0)
    return a


def draw_flame_frames(directory, frames=16, size=128):
    """One flame tongue over its life (played with ANIMATION_TYPE_FIT_LIFETIME): kindles, licks
    up with ragged tongues (tileable noise scrolling upward), then breaks apart and dims.
    White luminance in alpha: the particle color (CP1 tint) x overbright gives the fire colors."""
    n = size * SS
    x, y = pfx.grid(size)
    X, Yb = (x - 0.5) * 2.0, 1.0 - y
    sway_n = aniso_fbm(n, 2, 2, 601)
    tongue_n = aniso_fbm(n, 6, 3, 602)
    names = []
    for i in range(frames):
        p = i / (frames - 1)
        na = np.roll(sway_n, int(p * n * 0.9), axis=0)
        nb = np.roll(tongue_n, int(p * n * 1.6), axis=0)
        h = 0.5 + 0.42 * smoothstep(0, 0.3, p) - 0.12 * smoothstep(0.7, 1, p)
        tt = (Yb - 0.03) / h
        tc = np.clip(tt, 0, 1.3)
        xw = X + (na - 0.5) * 1.25 * tc ** 1.3
        bulb = np.hypot(xw / 0.32, (tt - 0.13) / 0.15)
        w = np.maximum(0.40 * np.clip(1 - tt, 0, 1) ** 0.75 * smoothstep(-0.15, 0.15, tt), 1e-3)
        body = np.maximum(smoothstep(1.0, 0.5, bulb), smoothstep(w, w * 0.3, np.abs(xw)) * (tt > 0.08))
        thr = 0.16 + 0.72 * tc + 0.35 * smoothstep(0.6, 1, p)
        dens = body * smoothstep(thr - 0.12, thr + 0.08, nb + 0.3 * (1 - tc))
        core = smoothstep(w * 0.55 + 0.04, 0.0, np.abs(xw)) * np.clip(1 - tt, 0, 1) ** 1.4 * smoothstep(-0.12, 0.08, tt)
        lum = np.clip(0.5 * dens + 0.6 * core * dens, 0, 1) * (1 - 0.6 * smoothstep(0.75, 1, p))
        lum *= smoothstep(0, 0.04, Yb) * smoothstep(1, 0.95, Yb) * smoothstep(1, 0.92, np.abs(X))
        name = f'inferno_flame_f{i:02}.png'
        pfx.save(directory / name, (1.0, 1.0, 1.0), pin_corners(lum), size)
        names.append(name)
    return names


def draw_glyph_frames(directory, frames=8, size=64):
    x, y = pfx.grid(size)
    rng = np.random.default_rng(1313)
    names = []
    for i in range(frames):
        strokes, dot = random_glyph(rng)
        u, v = (x - 0.5) / 0.8 + 0.5, (y - 0.5) / 0.8 + 0.5
        d = np.full_like(x, 9.0)
        for s in strokes:
            d = np.minimum(d, seg_dist(u, v, *s))
        if dot:
            d = np.minimum(d, np.abs(np.hypot(u - dot[0], v - dot[1]) - 0.06))
        line = np.exp(-(d / 0.035) ** 2)
        halo = blur(line, 5) * 1.2
        a = np.clip(line + halo, 0, 1) * smoothstep(0.5, 0.42, np.maximum(np.abs(x - 0.5), np.abs(y - 0.5)))
        name = f'inferno_glyphs_f{i:02}.png'
        pfx.save(directory / name, (1.0, 1.0, 1.0), pin_corners(a), size)
        names.append(name)
    return names


def draw_shock_ring(path, size=256):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    r0 = 0.86
    inner = np.where(r < r0, np.exp(-(r0 - r) / 0.10), 0.0)
    outer = np.exp(-((r - r0) / 0.025) ** 2)
    var = 0.65 + 0.35 * (0.5 + 0.5 * angular_noise(th, 4, 55, base=5))
    a = np.clip((0.55 * inner + outer) * var, 0, 1) * smoothstep(1.0, 0.95, r)
    pfx.save(path, (1.0, 1.0, 1.0), a, size)


def draw_scorch(path, size=256):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    n = fbm(size * SS, 909, 4, 5)
    blot = smoothstep(0.92, 0.35, r + (n - 0.5) * 0.55)
    rays = (0.5 + 0.5 * angular_noise(th, 3, 910, base=9)) ** 3 * smoothstep(1.0, 0.5, r) * 0.6
    a = np.clip(blot * (0.8 + 0.2 * n) + rays * (0.6 + 0.4 * n), 0, 0.92) * smoothstep(1.0, 0.93, r)
    shade = 0.03 + 0.05 * n
    rgb = np.dstack([shade * 1.15, shade, shade * 0.9])
    pfx.save(path, rgb, a, size)


def draw_crater(path, size=256):
    X, Y = centered(size)
    r = np.hypot(X, Y) + 1e-6
    rng = np.random.default_rng(4242)
    n = fbm(size * SS, 4343, 5, 4)
    cracks = np.zeros_like(r)

    def crack(x0, y0, ang, length, width, steps=6):
        """Jagged polyline crack from (x0,y0): segments turning randomly, tapering."""
        nonlocal cracks
        x, y = x0, y0
        for i in range(steps):
            ang += rng.normal(0, 0.35)
            l = length / steps
            x1, y1 = x + l * math.cos(ang), y + l * math.sin(ang)
            w = width * (1 - 0.8 * i / steps)
            cracks = np.maximum(cracks, np.exp(-(seg_dist(X, Y, x, y, x1, y1) / w) ** 2) * (1 - 0.6 * i / steps))
            x, y = x1, y1
        return x, y

    for k in range(12):
        a0 = k / 12 * math.tau + rng.normal(0, 0.18)
        r0 = 0.16
        length = 0.45 + 0.4 * rng.random()
        crack(r0 * math.cos(a0), r0 * math.sin(a0), a0, length, 0.022)
        if rng.random() < 0.7:                           # side branch
            rb = r0 + length * (0.3 + 0.3 * rng.random())
            crack(rb * math.cos(a0), rb * math.sin(a0), a0 + rng.choice([-0.8, 0.8]), length * 0.4, 0.014, 3)
    veins = (1 - np.abs(2 * n - 1)) ** 10 * smoothstep(0.5, 0.12, r)
    core = np.exp(-(r / 0.2) ** 2) * (0.75 + 0.25 * n)
    lum = np.clip(core + 0.95 * cracks * (0.7 + 0.3 * n) + 0.6 * veins, 0, 1) * smoothstep(1.0, 0.9, r)
    pfx.save(path, (1.0, 1.0, 1.0), lum, size)


def rock_mask(size, seed):
    """Faceted chunk silhouette (random 7-gon) rasterized at the supersampled size, plus a
    soft distance-to-edge proxy (1 inside far from the edge, 0 on the edge)."""
    n = size * SS
    rng = np.random.default_rng(seed)
    ang = np.sort(rng.random(7) * math.tau)
    rad = 0.55 + 0.33 * rng.random(7)
    pts = [(n / 2 + n / 2 * rr * math.cos(aa), n / 2 + n / 2 * rr * math.sin(aa)) for aa, rr in zip(ang, rad)]
    img = Image.new('L', (n, n), 0)
    from PIL import ImageDraw
    ImageDraw.Draw(img).polygon(pts, fill=255)
    mask = np.asarray(img, np.float32) / 255.0
    inner = np.asarray(img.filter(ImageFilter.GaussianBlur(n * 0.06)), np.float32) / 255.0
    return mask, np.clip((inner - 0.5) * 2.0, 0, 1) * mask


def draw_rock(path, size=64):
    X, Y = centered(size)
    mask, inner = rock_mask(size, 7070)
    n = fbm(size * SS, 7071, 3, 3)
    light = 0.07 + 0.12 * n + 0.07 * np.clip(-X - Y, -1, 1) * inner
    rgb = np.dstack([light * 1.1, light * 0.95, light * 0.85])
    pfx.save(path, rgb, mask, size)


def draw_rock_glow(path, size=64):
    mask, inner = rock_mask(size, 7070)
    n = fbm(size * SS, 7072, 3, 4)
    cracks = (1 - np.abs(2 * n - 1)) ** 8 * mask
    rim = mask * (1 - inner) ** 3 * 0.8
    pfx.save(path, (1.0, 1.0, 1.0), np.clip(cracks + rim, 0, 1), size)


def draw_meteor_core(path, size=128):
    X, Y = centered(size)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    lick = 0.5 + 0.5 * angular_noise(th, 4, 1717, base=5)
    corona = np.exp(-np.maximum(r - 0.28, 0) / (0.12 + 0.2 * lick)) * smoothstep(0.98, 0.8, r)
    core = np.exp(-(r / 0.26) ** 4)
    n = fbm(size * SS, 1718, 4, 3)
    a = np.clip(core + 0.75 * corona * (0.6 + 0.4 * n), 0, 1)
    pfx.save(path, (1.0, 1.0, 1.0), a, size)


TEXTURES = {
    'inferno_rune_ring': (draw_rune_ring, 512),
    'inferno_sigil': (draw_sigil, 512),
    'inferno_lava': (draw_lava, 256),
    'inferno_abyss': (draw_abyss, 128),
    'inferno_ember': (draw_ember, 64),
    'inferno_ash': (draw_ash, 64),
    'inferno_shock_ring': (draw_shock_ring, 256),
    'inferno_scorch': (draw_scorch, 256),
    'inferno_crater': (draw_crater, 256),
    'inferno_rock': (draw_rock, 64),
    'inferno_rock_glow': (draw_rock_glow, 64),
    'inferno_meteor_core': (draw_meteor_core, 128),
}
SHEETS = {
    'inferno_flame': (draw_flame_frames, 1024, 0.05),
    'inferno_glyphs': (draw_glyph_frames, 512, 0.2),
}

if __name__ == '__main__':
    pfx.run(G, __file__, SYSTEMS, TEXTURES, SHEETS)
