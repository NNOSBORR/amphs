"""`spirit` custom kill effects: soul harvest + swarm. Read tools/killfx_common/CONTRACT.md first.

    python generate.py            # writes content/ (vpcf + textures)
    python generate.py --build    # + compile, embed killfx_spirit.hpp, decompile to build_check/

SOUL HARVEST (root killfx_spirit_harvest_v1)
  root    7 souls (wisp-ghost sheet) burst out of the chest, orbit the body (rotate around CP0's
          z axis) and bob for ~0.6 s.
  flight  at 0.6*CP3.x one flight soul is created per hover soul (sequential CreateFromParentParticles)
          and flies a quadratic Bezier A -> C -> CP4 (killer eye) driven by NORMALIZED AGE, so the
          arrival time is the same at 100 u or 3000 u:
              D  = CP4 - A                          (A = spawn position, kept in field 17)
              C  = A + 0.22 D + 0.62 (D x r) + (0,0,70)   (r = per-soul random vector, field 15)
              Q0 = lerp(A, C, s)    Q1 = lerp(C, CP4, s)    pos = lerp(Q0, Q1, s)
          The D x r term makes the arc proportional to the distance (curves stay visible on screen
          for far kills). s(t) is an ease-in curve that reaches 1 at ~0.92 of the life. Previous
          position (field 2) is written by hand each frame so trails / sub-frame children work.
          Inside 36 u of the eye the soul's life is cut to ~0 (DistanceToTransform on field 1, active
          range) so C_OP_Decay kills it (DistanceCull at 28 u is only a fallback); that death spawns the
          absorb flash + sparks (InstantaneousEmitter m_flInitFromKilledParentParticles + C_INIT_InitFromParentKilled,
          same recipe as Valve's blood_impact_low_ground_decal_alt).
  radius follows the distance to CP4: x2.4 when the killer is far (readable at 3000 u), x0.6 close
  to the eye (no screen-filling blobs) and a x1.9 "pop" in the last 90 u.

SWARM (root killfx_spirit_swarm_v1)
  40 butterflies (8-frame flap sheet, near-white) burst outward/upward with curl-noise + random
  force + oscillation flutter, 130 firefly motes drifting around the body, pollen dust shed by the
  butterflies, a flash + mist at the release. ~4 s.
"""
import math
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'killfx_common'))
import pfx  # noqa: E402
import art  # noqa: E402
from pfx import lit, rand, cp_comp, vec, vrand, vcp, count, life, init_float, speed_scale, TINT, SIZE  # noqa: E402

TEX = 'materials/particles/amphs_killfx_spirit'
GLOW = 'materials/particle/particle_glow_05.vtex'    # stock pak01 (also used by tools/soulfx)
AGE_N = 'PF_TYPE_PARTICLE_AGE_NORMALIZED'
ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
HALF = 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD'
SCALE_INIT = 'PARTICLE_SET_SCALE_INITIAL_VALUE'
SCALE_CUR = 'PARTICLE_SET_SCALE_CURRENT_VALUE'


def tex(name):
    return f'{TEX}/{name}.vtex'


# ------------------------------------------------------------------ small builders
def remap(i0, i1, o0, o1, src=AGE_N):
    return {'m_nType': src, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(i0), 'm_flInput1': float(i1),
            'm_flOutput0': float(o0), 'm_flOutput1': float(o1), 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}


def curve(points, src=AGE_N):
    """Clamped spline curve, identity in/out remap over the curve domain (skinfx recipe)."""
    xs = [float(p[0]) for p in points]
    ys = [float(p[1]) for p in points]
    slopes = []
    for i in range(len(xs)):
        lo, hi = max(i - 1, 0), min(i + 1, len(xs) - 1)
        slopes.append((ys[hi] - ys[lo]) / (xs[hi] - xs[lo]))
    return {'m_nType': src, 'm_nMapType': 'PF_MAP_TYPE_CURVE', 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED',
            'm_flInput0': xs[0], 'm_flInput1': xs[-1], 'm_flOutput0': xs[0], 'm_flOutput1': xs[-1],
            'm_Curve': {
                'm_spline': [{'x': x, 'y': y, 'm_flSlopeIncoming': s, 'm_flSlopeOutgoing': s}
                             for x, y, s in zip(xs, ys, slopes)],
                'm_tangents': [{'m_nIncomingTangent': 'CURVE_TANGENT_SPLINE',
                                'm_nOutgoingTangent': 'CURVE_TANGENT_SPLINE'} for _ in xs],
                'm_vDomainMins': [xs[0], min(ys)], 'm_vDomainMaxs': [xs[-1], max(ys)]}}


def noise(lo, hi, rate, seed_field=17, scale=1.0):
    """Coherent noise sampled at a per-particle random seed vector (field 17), scrolling in time."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_nMapType': 'PF_MAP_TYPE_DIRECT',
            'm_flNoiseOutputMin': float(lo), 'm_flNoiseOutputMax': float(hi), 'm_flNoiseScale': float(scale),
            'm_vecNoiseOffsetRate': [rate, rate * 0.7, rate * 0.85], 'm_nNoiseInputVectorAttribute': seed_field}


def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def pvec(attr, scale=1.0):
    return {'m_nType': 'PVEC_TYPE_PARTICLE_VECTOR', 'm_nVectorAttribute': attr,
            'm_vVectorAttributeScale': [float(scale)] * 3}


def set_vec(field, value, lerp=None, method=None):
    d = {'_class': 'C_OP_SetVec', 'm_InputValue': value, 'm_nOutputField': field, 'm_Lerp': lerp or lit(1.0)}
    if method:
        d['m_nSetMethod'] = method
    return d


def vexpr(expr, a, b, out):
    return {'_class': 'C_OP_SetVectorAttributeToVectorExpression', 'm_nExpression': f'VECTOR_EXPRESSION_{expr}',
            'm_vInput1': a, 'm_vInput2': b, 'm_flLerp': lit(1.0), 'm_nOutputField': out,
            'm_nSetMethod': 'PARTICLE_SET_REPLACE_VALUE'}


def init_vec(field, value):
    return {'_class': 'C_INIT_InitVec', 'm_InputValue': value, 'm_nOutputField': field}


def dist4(field, d0, d1, o0, o1, method=SCALE_CUR):
    """field (radius/alpha) scaled by the distance to the killer's eye (CP4), clamped."""
    return {'_class': 'C_OP_DistanceToTransform', 'm_nFieldOutput': field,
            'm_flInputMin': lit(d0), 'm_flInputMax': lit(d1), 'm_flOutputMin': lit(o0), 'm_flOutputMax': lit(o1),
            'm_TransformStart': {'m_nControlPoint': 4}, 'm_nSetMethod': method,
            'm_vecComponentScale': vec([1, 1, 1])}


def far_scale(hi=2.2):
    """Bigger when the killer is far away so the effect still reads at 3000 u."""
    return dist4(3, 600, 2600, 1.0, hi)


def sphere(r0, r1, s0=0.0, s1=0.0, z0=0.0, z1=0.0, bias=(1, 1, 1), cp=0):
    return {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': cp},
            'm_fRadiusMin': lit(r0), 'm_fRadiusMax': lit(r1), 'm_vecDistanceBias': vec(bias),
            'm_fSpeedMin': lit(s0), 'm_fSpeedMax': lit(s1),
            'm_LocalCoordinateSystemSpeedMin': vec([0, 0, z0]), 'm_LocalCoordinateSystemSpeedMax': vec([0, 0, z1])}


def offset(lo, hi):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': vec(lo), 'm_OffsetMax': vec(hi)}


def from_parent(random=True, subframe=False, vel=0.0):
    d = {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': float(vel),
         'm_bRandomDistribution': random}
    if not random:
        d['m_flIncrement'] = 1.0
    if subframe:
        d['m_bSubFrame'] = True
    return d


def vel_random(lo, hi):
    return {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(lo),
            'm_LocalCoordinateSystemSpeedMax': vec(hi)}


def movement(gravity=(0, 0, 0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(gravity), 'm_fDrag': lit(drag)}


def instant(n, start=None):
    d = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': n}
    if start is not None:
        d['m_flStartTime'] = start
    return d


def continuous(rate, duration, start=None):
    d = {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': rate, 'm_flEmissionDuration': duration}
    if start is not None:
        d['m_flStartTime'] = start
    return d


def on_parent_killed(n):
    """Emit n particles at every parent particle death (Valve blood_impact recipe)."""
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(n),
            'm_flInitFromKilledParentParticles': 1.0, 'm_nEventType': 'PARTICLE_EVENT_TYPE_MASK_KILLED'}


def life_plus(base, extra):
    """life = base * CP3.x + extra (absolute seconds)."""
    return life(base) + [init_float(1, lit(extra), 'PARTICLE_SET_ADD_TO_INITIAL_VALUE')]


def fade(in_end=0.08, out_start=0.7):
    """Alpha envelope: first op rewrites alpha from its initial value every frame (no accumulation)."""
    ops = [set_float(7, remap(0.0, in_end, 0.0, 1.0), SCALE_INIT)] if in_end > 0 else \
          [set_float(7, lit(1.0), SCALE_INIT)]
    if out_start < 1.0:
        ops.append(set_float(7, remap(out_start, 1.0, 1.0, 0.0), SCALE_CUR))
    return ops


def whiten(amount):
    """Pull the tinted color toward white (hot cores) - place after TINT."""
    return set_vec(6, vec([1, 1, 1]), lerp=lit(amount))


def sheet(texture, rate, blend=ADD, radius=None, overbright=1.0, alpha=1.0):
    r = pfx.sprites(tex(texture), blend, radius=radius, overbright=overbright, alpha=alpha)
    r.update({'m_flAnimationRate': float(rate), 'm_bAnimateInFPS': True, 'm_bBlendFramesSeq0': True})
    return r


def glow(radius_mult, alpha, overbright=1.4):
    return pfx.sprites(GLOW, ADD, radius=cp_comp(2, 0, radius_mult), alpha=alpha, overbright=overbright)


def trails(texture, max_len, overbright=1.5, alpha=1.0, radius_mult=1.0, taper=0.2):
    return {'_class': 'C_OP_RenderTrails', 'm_vecTexturesInput': [{'m_hTexture': pfx.R(tex(texture))}],
            'm_nOutputBlendMode': ADD, 'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
            'm_flOverbrightFactor': lit(overbright), 'm_flAlphaScale': lit(alpha),
            'm_flRadiusScale': cp_comp(2, 0, radius_mult), 'm_flMaxLength': float(max_len),
            'm_flMinLength': 0.0, 'm_flLengthFadeInTime': 0.06, 'm_flRadiusTaper': lit(taper)}


INF = {'m_bInfiniteBounds': True}


# ================================================================== SOUL HARVEST
SOULS = 7                 # per density 1 (5..9 is the brief; density slider scales it)
HANDOFF = 0.6             # hover -> flight, * CP3.x
FLIGHT_LIFE = (1.15, 1.45)
TRAIL_START, TRAIL_LEN = 0.62, 1.25   # emission ~ until the last soul is absorbed
# ease-in: slow lift-off, fast dive into the killer; reaches 1 at 0.92 of the flight life
S = curve([(0.0, 0.0), (0.2, 0.035), (0.45, 0.19), (0.7, 0.52), (0.84, 0.82), (0.92, 1.0), (1.0, 1.0)])


def soul_radius_ops(grow=True):
    ops = [set_float(3, remap(0.0, 0.3, 0.25, 1.0), SCALE_INIT) if grow else dist4(3, 60, 500, 0.6, 1.0, SCALE_INIT)]
    if grow:
        ops.append(dist4(3, 60, 500, 0.6, 1.0))
    ops += [far_scale(2.4), dist4(3, 34, 90, 1.9, 1.0)]
    return ops


def harvest_root():
    return pfx.system(
        int(SOULS * 2.5) + 4,
        [instant(count(SOULS))],
        [sphere(2, 7, 80, 130, 40, 95),
         offset([0, 0, 30], [0, 0, 44]),
         speed_scale(),
         *life_plus(HANDOFF + 0.02, 0.08),
         init_float(3, rand(5.6, 7.0)),
         init_float(7, rand(0.85, 1.0))],
        [movement((0, 0, 8), 0.075),
         # orbit the body; slows down before the hand-off so the flight starts from (near) rest
         {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': vec([0, 0, 1]),
          'm_flRotRate': remap(0.25, 0.6, 230.0, 30.0, 'PF_TYPE_COLLECTION_AGE'),
          'm_TransformInput': {'m_nControlPoint': 0}},
         {'_class': 'C_OP_OscillateVector', 'm_nField': 0, 'm_RateMin': [-14.0, -14.0, -20.0],
          'm_RateMax': [14.0, 14.0, 20.0], 'm_FrequencyMin': [0.8, 0.8, 0.9], 'm_FrequencyMax': [1.6, 1.6, 1.8],
          'm_bProportional': False},
         *soul_radius_ops(),
         *fade(0.12, 0.86),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [glow(2.6, 0.32),
         sheet('spirit_soul', 10, overbright=1.7)],
        children=['killfx_spirit_harvest_burst_v1', 'killfx_spirit_harvest_mist_v1',
                  'killfx_spirit_harvest_rise_v1', 'killfx_spirit_harvest_wisps_v1',
                  'killfx_spirit_harvest_motes_v1', 'killfx_spirit_harvest_flight_v1'],
        box=160.0)


def harvest_flight():
    return pfx.system(
        int(SOULS * 2.5) + 4,
        [instant(count(SOULS), cp_comp(3, 0, HANDOFF))],
        [*life(rand(*FLIGHT_LIFE)),
         from_parent(random=False),
         init_vec(17, pvec(0)),                                         # A
         init_vec(15, vrand([-0.75, -0.75, -1.0], [0.75, 0.75, 1.0])),  # r (arc direction/amount)
         init_float(3, rand(5.6, 7.0)),
         init_float(7, rand(0.85, 1.0)),
         init_float(10, lit(0.05))],                                     # trail length (s of motion)
        [set_vec(2, pvec(0)),                                           # prev = last frame position
         vexpr('SUBTRACT', vcp(4), pvec(17), 21),                       # D
         vexpr('CROSSPRODUCT', pvec(21), pvec(15), 22),                        # D x r
         vexpr('ADD', pvec(21, 0.22), pvec(22, 0.62), 21),
         vexpr('ADD', pvec(21), pvec(17), 21),
         vexpr('ADD', pvec(21), vec([0, 0, 70]), 21),                   # C
         set_vec(0, pvec(17)),
         set_vec(0, pvec(21), lerp=S),                                  # Q0 = lerp(A, C, s)
         set_vec(22, pvec(21)),
         set_vec(22, vcp(4), lerp=S),                                   # Q1 = lerp(C, CP4, s)
         set_vec(0, pvec(22), lerp=S),                                  # B(s)
         *soul_radius_ops(grow=False),
         *fade(0.05, 1.0),
         dist4(7, 34, 62, 0.25, 1.0),
         TINT,
         # absorbed: inside 36 u of the eye the life is cut to ~0 so C_OP_Decay kills it (a decay death
         # is what Valve's killed-parent children are proven with); DistanceCull after it is a fallback
         {**dist4(1, 0, 36, 0.001, 0.001, 'PARTICLE_SET_REPLACE_VALUE'), 'm_bActiveRange': True},
         {'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_DistanceCull', 'm_nControlPoint': 4, 'm_flDistance': lit(28.0), 'm_bCullInside': True}],
        [trails('spirit_streak', 90, overbright=1.5, alpha=0.75, radius_mult=0.8),
         glow(2.6, 0.32),
         sheet('spirit_soul', 10, overbright=1.7)],
        children=['killfx_spirit_harvest_trail_v1', 'killfx_spirit_harvest_trailwisp_v1',
                  'killfx_spirit_harvest_absorb_v1', 'killfx_spirit_harvest_sparks_v1'],
        **INF)


def harvest_trail():
    """Dense glowing motes left along the flight path (sub-frame: no gaps at high speed)."""
    rate = 300
    return pfx.system(
        int(rate * 0.9 * 2.5) + 20,
        [continuous(count(rate), cp_comp(3, 0, TRAIL_LEN), cp_comp(3, 0, TRAIL_START))],
        [*life(rand(0.45, 0.9)),
         from_parent(subframe=True),
         offset([-2.5, -2.5, -2.5], [2.5, 2.5, 2.5]),
         init_float(3, rand(1.0, 2.4)),
         init_float(7, rand(0.6, 1.0)),
         init_float(4, rand(0, 360)),
         vel_random([-10, -10, -6], [10, 10, 14]),
         init_vec(17, vrand([0, 0, 0], [997, 997, 997]))],
        [movement((0, 0, 6), 0.04),
         set_float(3, remap(0.0, 1.0, 1.0, 0.15), SCALE_INIT),
         far_scale(2.2),
         dist4(3, 40, 260, 0.35, 1.0),
         *fade(0.0, 0.45),
         set_float(7, noise(0.25, 1.0, 2.5), SCALE_CUR),               # twinkle
         TINT, whiten(0.25),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_mote'), ADD, overbright=2.4)],
        **INF)


def harvest_trailwisp():
    """Soft ghost-tail mist along the path."""
    rate = 80
    return pfx.system(
        int(rate * 0.75 * 2.5) + 10,
        [continuous(count(rate), cp_comp(3, 0, TRAIL_LEN), cp_comp(3, 0, TRAIL_START))],
        [*life(rand(0.4, 0.75)),
         from_parent(subframe=True),
         init_float(3, rand(5.0, 9.0)),
         init_float(7, rand(0.22, 0.38)),
         init_float(4, rand(0, 360)),
         init_float(5, rand(-1.0, 1.0)),
         vel_random([-8, -8, -4], [8, 8, 10])],
        [movement((0, 0, 8), 0.05),
         {'_class': 'C_OP_SpinUpdate'},
         set_float(3, remap(0.0, 1.0, 0.6, 1.8), SCALE_INIT),
         far_scale(2.2),
         dist4(3, 40, 260, 0.3, 1.0),
         *fade(0.15, 0.4),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_wisp'), HALF, overbright=1.1)],
        **INF)


def harvest_absorb():
    """One flash per soul where it dies in front of the killer's eye."""
    return pfx.system(
        int(SOULS * 2.5) + 8,
        [on_parent_killed(1)],
        [{'_class': 'C_INIT_InitFromParentKilled', 'm_nAttributeToCopy': 0},
         *life(lit(0.24)),
         init_float(3, lit(7.0)),
         init_float(4, rand(0, 360))],
        [set_float(3, remap(0.0, 1.0, 0.45, 2.0), SCALE_INIT),
         set_float(7, remap(0.0, 1.0, 1.0, 0.0), SCALE_INIT),
         TINT, whiten(0.35),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_flash'), ADD, overbright=1.8, alpha=0.6)],
        **INF)


def harvest_sparks():
    """Sparks scattering from each absorbed soul."""
    per = 6
    return pfx.system(
        int(SOULS * 2.5) * per + 16,
        [on_parent_killed(per)],
        [{'_class': 'C_INIT_InitFromParentKilled', 'm_nAttributeToCopy': 0},
         {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': lit(60.0), 'm_fSpeedMax': lit(160.0)},
         *life(rand(0.3, 0.55)),
         init_float(3, rand(0.6, 1.1)),
         init_float(10, lit(0.06))],
        [movement((0, 0, -40), 0.06),
         set_float(3, remap(0.0, 1.0, 1.0, 0.2), SCALE_INIT),
         *fade(0.0, 0.3),
         TINT, whiten(0.3),
         {'_class': 'C_OP_Decay'}],
        [trails('spirit_streak', 14, overbright=2.2),
         pfx.sprites(tex('spirit_mote'), ADD, overbright=2.2, radius=cp_comp(2, 0, 2.0))],
        **INF)


def harvest_burst():
    """Release flash at the chest."""
    return pfx.system(
        4,
        [instant(lit(1))],
        [sphere(0, 0), offset([0, 0, 38], [0, 0, 38]),
         *life(lit(0.34)),
         init_float(3, lit(15.0))],
        [set_float(3, remap(0.0, 1.0, 0.5, 3.0), SCALE_INIT),
         far_scale(2.2),
         set_float(7, remap(0.0, 1.0, 1.0, 0.0), SCALE_INIT),
         TINT, whiten(0.3),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_flash'), ADD, overbright=1.8, alpha=0.85),
         glow(5.0, 0.4)])


def harvest_mist():
    """Ectoplasm puffs pushed out of the body with the souls."""
    n = 12
    return pfx.system(
        int(n * 2.5) + 4,
        [instant(count(n))],
        [sphere(4, 10, 40, 90, 0, 30), offset([0, 0, 18], [0, 0, 50]),
         speed_scale(),
         *life(rand(0.7, 1.1)),
         init_float(3, rand(9, 14)),
         init_float(7, rand(0.28, 0.42)),
         init_float(4, rand(0, 360)),
         init_float(5, rand(-1.2, 1.2))],
        [movement((0, 0, 10), 0.09),
         {'_class': 'C_OP_SpinUpdate'},
         set_float(3, remap(0.0, 1.0, 0.6, 2.4), SCALE_INIT),
         far_scale(2.0),
         *fade(0.08, 0.35),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_wisp'), HALF, overbright=1.1)])


def harvest_rise():
    """Spirit sparks shooting up out of the body at the release."""
    n = 18
    return pfx.system(
        int(n * 2.5) + 4,
        [instant(count(n))],
        [sphere(2, 9, 30, 90, 90, 230, bias=(1, 1, 0.3)), offset([0, 0, 20], [0, 0, 46]),
         speed_scale(),
         *life(rand(0.5, 0.95)),
         init_float(3, rand(0.9, 1.6)),
         init_float(10, lit(0.08))],
        [movement((0, 0, 30), 0.035),
         set_float(3, remap(0.0, 1.0, 1.0, 0.25), SCALE_INIT),
         far_scale(2.0),
         *fade(0.0, 0.4),
         TINT, whiten(0.3),
         {'_class': 'C_OP_Decay'}],
        [trails('spirit_streak', 26, overbright=2.0),
         pfx.sprites(tex('spirit_mote'), ADD, overbright=2.0, radius=cp_comp(2, 0, 2.2))])


def harvest_wisps():
    """Wispy tail behind the hovering souls."""
    rate = 70
    return pfx.system(
        int(rate * 0.85 * 2.5) + 8,
        [continuous(count(rate), cp_comp(3, 0, HANDOFF), lit(0.03))],
        [*life(rand(0.5, 0.85)),
         from_parent(subframe=True, vel=0.15),
         offset([-4, -4, -12], [4, 4, 2]),
         init_float(3, rand(5, 8)),
         init_float(7, rand(0.22, 0.4)),
         init_float(4, rand(0, 360)),
         init_float(5, rand(-0.8, 0.8)),
         vel_random([-6, -6, -4], [6, 6, 8])],
        [movement((0, 0, 6), 0.06),
         {'_class': 'C_OP_SpinUpdate'},
         set_float(3, remap(0.0, 1.0, 0.6, 2.0), SCALE_INIT),
         far_scale(2.2),
         *fade(0.18, 0.4),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_wisp'), HALF, overbright=1.1)])


def harvest_motes():
    """Twinkling motes orbiting the hovering souls."""
    rate = 55
    return pfx.system(
        int(rate * 0.9 * 2.5) + 8,
        [continuous(count(rate), cp_comp(3, 0, HANDOFF), lit(0.05))],
        [*life(rand(0.45, 0.9)),
         from_parent(vel=0.4),
         offset([-14, -14, -14], [14, 14, 16]),
         init_float(3, rand(1.2, 2.6)),
         init_float(7, rand(0.6, 1.0)),
         vel_random([-12, -12, -4], [12, 12, 18]),
         init_vec(17, vrand([0, 0, 0], [997, 997, 997]))],
        [movement((0, 0, 8), 0.04),
         set_float(3, remap(0.0, 1.0, 1.0, 0.2), SCALE_INIT),
         far_scale(2.2),
         *fade(0.1, 0.5),
         set_float(7, noise(0.2, 1.0, 3.0), SCALE_CUR),
         TINT, whiten(0.25),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_mote'), ADD, overbright=2.4)])


# ================================================================== SWARM
FLIES = 40
FIREFLIES = 130


def swarm_root():
    emit_window = 0.3   # literal: spreads the flap phases; count = rate * window stays = FLIES * density
    return pfx.system(
        int(FLIES * 2.5) + 6,
        [continuous(count(FLIES / emit_window), lit(emit_window))],
        [sphere(3, 12, 70, 170, 40, 150, bias=(1, 1, 0.6)),
         offset([0, 0, 26], [0, 0, 50]),
         speed_scale(),
         *life(rand(2.6, 3.7)),
         init_float(3, rand(4.5, 7.5)),
         init_float(7, rand(0.75, 1.0)),
         init_float(4, rand(-0.35, 0.35)),                               # small tilt (safe if radians or degrees)
         init_vec(22, vrand([0.8, 0.75, 0.9], [1.15, 1.2, 1.05]))],     # per-butterfly hue jitter
        [movement((0, 0, 22), 0.05),
         {'_class': 'C_OP_OscillateVector', 'm_nField': 0, 'm_RateMin': [-90.0, -90.0, -70.0],
          'm_RateMax': [90.0, 90.0, 80.0], 'm_FrequencyMin': [1.2, 1.2, 1.5], 'm_FrequencyMax': [3.2, 3.2, 3.6],
          'm_bProportional': False},
         {'_class': 'C_OP_OscillateScalar', 'm_nField': 4, 'm_RateMin': -3.0, 'm_RateMax': 3.0,
          'm_FrequencyMin': 1.0, 'm_FrequencyMax': 3.0, 'm_bProportional': False},
         set_float(3, remap(0.0, 0.08, 0.3, 1.0), SCALE_INIT),
         far_scale(1.8),
         *fade(0.05, 0.68),
         TINT,
         set_vec(6, pvec(22), method=SCALE_CUR),
         {'_class': 'C_OP_Decay'}],
        [glow(2.2, 0.28),
         sheet('swarm_fly', 40, overbright=2.0)],
        children=['killfx_spirit_swarm_fireflies_v1', 'killfx_spirit_swarm_dust_v1',
                  'killfx_spirit_swarm_flash_v1', 'killfx_spirit_swarm_mist_v1'],
        box=320.0,
        m_ForceGenerators=[
            {'_class': 'C_OP_CurlNoiseForce', 'm_nNoiseType': 'PARTICLE_DIR_NOISE_CURL',
             'm_vecNoiseFreq': vec([0.012, 0.012, 0.012]), 'm_vecNoiseScale': vec([160, 160, 110]),
             'm_vecOffsetRate': vec([0, 0, 30])},
            {'_class': 'C_OP_RandomForce', 'm_MinForce': [-200.0, -200.0, -110.0], 'm_MaxForce': [200.0, 200.0, 170.0]}])


def swarm_fireflies():
    window = 0.5
    return pfx.system(
        int(FIREFLIES * 2.5) + 10,
        [continuous(count(FIREFLIES / window), lit(window))],
        [sphere(6, 46, 10, 40, 5, 35, bias=(1, 1, 0.7)),
         offset([0, 0, 10], [0, 0, 60]),
         speed_scale(),
         *life(rand(2.4, 3.9)),
         init_float(3, rand(0.9, 2.0)),
         init_float(7, rand(0.6, 1.0)),
         init_vec(17, vrand([0, 0, 0], [997, 997, 997]))],
        [movement((0, 0, 6), 0.03),
         {'_class': 'C_OP_OscillateVector', 'm_nField': 0, 'm_RateMin': [-10.0, -10.0, -8.0],
          'm_RateMax': [10.0, 10.0, 8.0], 'm_FrequencyMin': [0.5, 0.5, 0.5], 'm_FrequencyMax': [1.5, 1.5, 1.5],
          'm_bProportional': False},
         set_float(3, remap(0.0, 0.1, 0.2, 1.0), SCALE_INIT),
         far_scale(2.0),
         *fade(0.08, 0.7),
         set_float(7, noise(0.12, 1.0, 1.6), SCALE_CUR),
         TINT, whiten(0.3),
         {'_class': 'C_OP_Decay'}],
        [glow(5.0, 0.2, 1.2),
         pfx.sprites(tex('spirit_mote'), ADD, overbright=2.6)],
        box=320.0,
        m_ForceGenerators=[
            {'_class': 'C_OP_CurlNoiseForce', 'm_nNoiseType': 'PARTICLE_DIR_NOISE_CURL',
             'm_vecNoiseFreq': vec([0.02, 0.02, 0.02]), 'm_vecNoiseScale': vec([40, 40, 30]),
             'm_vecOffsetRate': vec([0, 0, 12])}])


def swarm_dust():
    """Glitter shed by the butterflies."""
    rate = 120
    return pfx.system(
        int(rate * 1.0 * 2.5) + 10,
        [continuous(count(rate), cp_comp(3, 0, 3.0), lit(0.06))],
        [*life(rand(0.5, 1.0)),
         from_parent(vel=0.15),
         offset([-3, -3, -3], [3, 3, 3]),
         init_float(3, rand(0.5, 1.1)),
         init_float(7, rand(0.5, 1.0)),
         vel_random([-6, -6, -4], [6, 6, 4]),
         init_vec(17, vrand([0, 0, 0], [997, 997, 997]))],
        [movement((0, 0, -14), 0.05),
         set_float(3, remap(0.0, 1.0, 1.0, 0.3), SCALE_INIT),
         far_scale(2.0),
         *fade(0.05, 0.5),
         set_float(7, noise(0.15, 1.0, 4.0), SCALE_CUR),
         TINT, whiten(0.4),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_mote'), ADD, overbright=2.4)],
        box=320.0)


def swarm_flash():
    return pfx.system(
        4,
        [instant(lit(1))],
        [sphere(0, 0), offset([0, 0, 38], [0, 0, 38]),
         *life(lit(0.36)),
         init_float(3, lit(16.0))],
        [set_float(3, remap(0.0, 1.0, 0.5, 3.2), SCALE_INIT),
         far_scale(2.2),
         set_float(7, remap(0.0, 1.0, 1.0, 0.0), SCALE_INIT),
         TINT, whiten(0.35),
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_flash'), ADD, overbright=1.8, alpha=0.8),
         glow(5.5, 0.4)])


def swarm_mist():
    n = 10
    return pfx.system(
        int(n * 2.5) + 4,
        [instant(count(n))],
        [sphere(4, 12, 30, 80, 10, 40), offset([0, 0, 20], [0, 0, 52]),
         speed_scale(),
         *life(rand(0.8, 1.3)),
         init_float(3, rand(10, 15)),
         init_float(7, rand(0.22, 0.36)),
         init_float(4, rand(0, 360)),
         init_float(5, rand(-1.0, 1.0))],
        [movement((0, 0, 12), 0.08),
         {'_class': 'C_OP_SpinUpdate'},
         set_float(3, remap(0.0, 1.0, 0.6, 2.4), SCALE_INIT),
         far_scale(2.0),
         *fade(0.08, 0.35),
         TINT,
         {'_class': 'C_OP_Decay'}],
        [pfx.sprites(tex('spirit_wisp'), HALF, overbright=1.1)])


# ================================================================== registry
SYSTEMS = {
    'killfx_spirit_harvest_v1': harvest_root,
    'killfx_spirit_harvest_burst_v1': harvest_burst,
    'killfx_spirit_harvest_mist_v1': harvest_mist,
    'killfx_spirit_harvest_rise_v1': harvest_rise,
    'killfx_spirit_harvest_wisps_v1': harvest_wisps,
    'killfx_spirit_harvest_motes_v1': harvest_motes,
    'killfx_spirit_harvest_flight_v1': harvest_flight,
    'killfx_spirit_harvest_trail_v1': harvest_trail,
    'killfx_spirit_harvest_trailwisp_v1': harvest_trailwisp,
    'killfx_spirit_harvest_absorb_v1': harvest_absorb,
    'killfx_spirit_harvest_sparks_v1': harvest_sparks,
    'killfx_spirit_swarm_v1': swarm_root,
    'killfx_spirit_swarm_fireflies_v1': swarm_fireflies,
    'killfx_spirit_swarm_dust_v1': swarm_dust,
    'killfx_spirit_swarm_flash_v1': swarm_flash,
    'killfx_spirit_swarm_mist_v1': swarm_mist,
}

TEXTURES = {
    'spirit_mote': (art.draw_mote, 64),
    'spirit_wisp': (art.draw_wisp, 64),
    'spirit_streak': (art.draw_streak, 64),
    'spirit_flash': (art.draw_flash, 128),
}

SHEETS = {
    'spirit_soul': (art.draw_soul_frames, 1024, 0.1),
    'swarm_fly': (art.draw_butterfly_frames, 1024, 0.025),
}

if __name__ == '__main__':
    pfx.run('spirit', __file__, SYSTEMS, TEXTURES, SHEETS)
