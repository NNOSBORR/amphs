"""Custom kill effects, group "cosmic" (misc > kill effects > custom).

    python generate.py            write sources only (content/)
    python generate.py --build    compile + embed (killfx_cosmic.hpp) + decompile to build_check/

Contract: tools/killfx_common/CONTRACT.md (CP0 feet, CP1 tint, CP2 size/density, CP3 duration/speed).

black hole  (killfx_cosmic_blackhole_v1)
  t 0.00-0.30  a dark sphere opens at chest height (~40 u) with a refraction lens, a flat
               accretion disk (world-Z aligned) and a lensed photon ring around the shadow
  t 0.15-2.15  debris spirals in through forces (1/r attraction + twist, overdamped drag),
               glitter orbits in the disk plane, long streaks and 3D motes fall straight in
               (position driven by normalized age: exact arrival at the centre)
  t 1.94-2.20  everything collapses to a point
  t 2.20-3.70  pop: white flash, tinted bloom, horizontal shock rings (chest + ground),
               refraction shell, spark burst, drifting glitter
supernova   (killfx_cosmic_supernova_v1)
  t 0.00-0.45  light implodes: streaks + sparkles converge on the centre (age driven),
               contracting refraction ring, a gathering glow that turns white-hot
  t 0.45       blinding flash, star spikes, anamorphic streak, radial ray trails,
               horizontal shock rings, refraction shell
  t 0.45-3.05  shell of glowing gas + sparkles + ejecta filaments drifting out and fading,
               pulsing remnant at the centre
Every time in this file is "at duration 1.0": emitter start times / durations and lifetimes
are multiplied by CP3.x.
"""
from pathlib import Path
import math
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import pfx  # noqa: E402
from pfx import lit, rand, cp_comp, vec, vcomp, count, life, init_float, TINT, R  # noqa: E402

GROUP = 'cosmic'
TEX = f'materials/particles/amphs_killfx_{GROUP}'
CZ = 40.0  # effect centre above the victim's feet

# Normal maps (refraction) must stay linear; pfx writes every vtex as srgb, so patch the
# template per source (pfx.VTEX % {...} goes through __mod__).
class _Vtex(str):
    def __mod__(self, d):
        d = dict(d)
        if any(k in d['src'] for k in ('_lens', '_warp')):
            d['space'] = 'linear'
        return str.__mod__(self, d)


pfx.VTEX = _Vtex(pfx.VTEX)


# ====================================================================== inputs
def tex(name):
    return f'{TEX}/{name}.vtex'


def remap(kind, i0, i1, o0, o1, **extra):
    d = {'m_nType': kind, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_flInput0': float(i0), 'm_flInput1': float(i1),
         'm_flOutput0': float(o0), 'm_flOutput1': float(o1), 'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}
    d.update(extra)
    return d


def age(i0, i1, o0, o1):
    """Normalized particle age (0..1 over its life) remapped, clamped."""
    return remap('PF_TYPE_PARTICLE_AGE_NORMALIZED', i0, i1, o0, o1)


def by_number(v0, v1):
    """Particle 0 -> v0, particle 1 -> v1 (clamped)."""
    return remap('PF_TYPE_PARTICLE_NUMBER', 0, 1, v0, v1)


def cp0_z_plus(dz):
    # CP0.z + dz as a float input: identity remap over a huge range, offset by dz.
    return remap('PF_TYPE_CONTROL_POINT_COMPONENT', -100000, 100000, -100000 + dz, 100000 + dz,
                 m_nControlPoint=0, m_nVectorComponent=2)


# World-space effect centre (CP0 + (0,0,CZ)), independent of CP0's orientation.
CENTER = vcomp(cp_comp(0, 0), cp_comp(0, 1), cp0_z_plus(CZ))
SPAWN_POS = {'m_nType': 'PVEC_TYPE_PARTICLE_VECTOR', 'm_nVectorAttribute': 17, 'm_vVectorAttributeScale': [1.0, 1.0, 1.0]}
WHITE = vec([1, 1, 1])


# ====================================================================== emitters
def burst(n, start=0.0, scaled=True):
    e = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n) if scaled else lit(n)}
    if start:
        e['m_flStartTime'] = cp_comp(3, 0, start)
    return e


def stream(rate, start, duration):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': count(rate),
            'm_flStartTime': cp_comp(3, 0, start), 'm_flEmissionDuration': cp_comp(3, 0, duration)}


# ====================================================================== initializers
def sphere(rmin, rmax, bias=None, speed=None, dz=CZ):
    """Spawn in a (size-scaled) sphere shell around CP0, lifted to the effect centre.
    speed = radial (min, max) velocity, scaled afterwards by size and the speed slider."""
    d = {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
         'm_fRadiusMin': cp_comp(2, 0, rmin), 'm_fRadiusMax': cp_comp(2, 0, rmax)}
    if bias:
        d['m_vecDistanceBias'] = [float(b) for b in bias]
    if speed:
        d['m_fSpeedMin'] = lit(speed[0])
        d['m_fSpeedMax'] = lit(speed[1])
    out = [d]
    if dz:
        out.append({'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [0.0, 0.0, float(dz)],
                    'm_OffsetMax': [0.0, 0.0, float(dz)]})
    if speed:
        out += [{'_class': 'C_INIT_ScaleVelocity', 'm_vecScale': vcomp(cp_comp(2, 0), cp_comp(2, 0), cp_comp(2, 0))},
                pfx.speed_scale()]
    return out


def at_center(dz=CZ):
    return sphere(0, 0, dz=dz)


STORE_SPAWN = {'_class': 'C_INIT_InitVec', 'm_nOutputField': 17,
               'm_InputValue': {'m_nType': 'PVEC_TYPE_PARTICLE_VECTOR', 'm_nVectorAttribute': 0,
                                'm_vVectorAttributeScale': [1.0, 1.0, 1.0]}}


def radius(lo, hi=None):
    return init_float(3, lit(lo) if hi is None else rand(lo, hi))


def alpha(lo, hi=None):
    return init_float(7, lit(lo) if hi is None else rand(lo, hi))


def roll(spin_lo=None, spin_hi=None):
    out = [init_float(4, rand(0, 360))]
    if spin_lo is not None:
        out.append(init_float(5, rand(spin_lo, spin_hi)))
    return out


def trail_len(lo, hi):
    return init_float(10, rand(lo, hi))


# ====================================================================== operators
MOVE = {'_class': 'C_OP_BasicMovement'}
DECAY = {'_class': 'C_OP_Decay'}
SPIN = {'_class': 'C_OP_SpinUpdate'}


def move(drag=0.0, gravity=None):
    d = {'_class': 'C_OP_BasicMovement'}
    if drag:
        d['m_fDrag'] = lit(drag)
    if gravity:
        d['m_Gravity'] = vec(gravity)
    return d


def fade(fin, fout):
    out = []
    if fin:
        out.append({'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': float(fin)})
    if fout:
        out.append({'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': float(fout)})
    return out


def grow(s0, s1, t0=0.0, t1=1.0, bias=None):
    d = {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': float(t0), 'm_flEndTime': float(t1),
         'm_flStartScale': float(s0), 'm_flEndScale': float(s1)}
    if bias is not None:
        d['m_flBias'] = float(bias)
    return d


def set_vec(field, value, lerp=None, method=None):
    d = {'_class': 'C_OP_SetVec', 'm_nOutputField': field, 'm_InputValue': value}
    if lerp is not None:
        d['m_Lerp'] = lerp
    if method:
        d['m_nSetMethod'] = method
    return d


def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_nOutputField': field, 'm_InputValue': value}
    if method:
        d['m_nSetMethod'] = method
    return d


def whiten(a0, a1, w0, w1):
    """After TINT: blend the colour toward white over the normalized age window (hot core look)."""
    return set_vec(6, WHITE, lerp=age(a0, a1, w0, w1))


def alpha_ramp(a0, a1, o0, o1):
    return set_float(7, age(a0, a1, o0, o1), 'PARTICLE_SET_SCALE_CURRENT_VALUE')


def twinkle(rate=8.0, f0=4.0, f1=11.0):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -rate, 'm_RateMax': rate,
            'm_FrequencyMin': f0, 'm_FrequencyMax': f1}


def converge(power=2):
    """Position driven by normalized age: spawn (attr 17) -> CENTER with t^power easing.
    P = I; P = lerp(P, C, t); then (power-1) x P = lerp(P, I, 1-t)  =>  P = I + t^power (C - I)."""
    ops = [set_vec(0, SPAWN_POS), set_vec(0, CENTER, lerp=age(0, 1, 0, 1))]
    ops += [set_vec(0, SPAWN_POS, lerp=age(0, 1, 1, 0)) for _ in range(power - 1)]
    return ops


def cull_center(r):
    return {'_class': 'C_OP_DistanceCull', 'm_nControlPoint': 0, 'm_vecPointOffset': [0.0, 0.0, CZ],
            'm_flDistance': cp_comp(2, 0, r), 'm_bCullInside': True}


def rotate_z(deg_per_s):
    return {'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': vec([0, 0, 1]),
            'm_flRotRate': cp_comp(3, 1, deg_per_s), 'm_TransformInput': {'m_nControlPoint': 0}}


# ====================================================================== renderers
ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
FLAT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}


def spr(name, scale=1.0, overbright=1.0, alpha_=1.0, blend=ADD, **extra):
    return pfx.sprites(tex(name), blend=blend, radius=cp_comp(2, 0, scale), alpha=alpha_,
                       overbright=overbright, **extra)


def stock(path, scale=1.0, overbright=1.0, alpha_=1.0, blend=ADD, **extra):
    return pfx.sprites(path, blend=blend, radius=cp_comp(2, 0, scale), alpha=alpha_, overbright=overbright, **extra)


def refract(name, amount, scale=1.0):
    # Valve heat-distortion recipe (explosion_smokegrenade_refract / tools/skyfx_cosmic): a
    # tangent-space normal map read by m_bRefract; depth tested so walls still hide it.
    return {'_class': 'C_OP_RenderSprites',
            'm_vecTexturesInput': [{'m_hTexture': R(tex(name))}],
            'm_bRefract': True,
            'm_flRefractAmount': lit(amount),
            'm_nRefractBlurRadius': 0,
            'm_nRefractBlurType': 'BLURFILTER_BOX',
            'm_bGammaCorrectVertexColors': False,
            'm_flRadiusScale': cp_comp(2, 0, scale),
            'm_bDisableZBuffering': False}


def trails(name, overbright=2.5, scale=1.0, max_len=80.0, taper=0.35, tail_alpha=0.2):
    return {'_class': 'C_OP_RenderTrails',
            'm_vecTexturesInput': [{'m_hTexture': R(tex(name))}],
            'm_nOutputBlendMode': ADD,
            'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
            'm_flOverbrightFactor': lit(overbright),
            'm_flRadiusScale': cp_comp(2, 0, scale),
            'm_flMinLength': 0.0, 'm_flMaxLength': float(max_len), 'm_flLengthFadeInTime': 0.0,
            'm_flRadiusTaper': lit(taper), 'm_flTailAlphaScale': lit(tail_alpha)}


def system(maxp, emitters, inits, ops, renderers, children=(), forces=None, box=420.0):
    extra = {'m_ForceGenerators': forces} if forces else {}
    return pfx.system(maxp, emitters, inits, ops, renderers, children, box=box, **extra)


# ====================================================================== BLACK HOLE
BH_LIFE = 2.2          # hole open -> collapse (the pop starts here)
BH_R = 10.0            # shadow radius in units (size 1)
BH_LENS = 4.5          # lens / photon ring quad = 4.5 x shadow  -> shadow is 0.222 of the quad
BH_DISK = 6.2          # accretion disk quad
BH_SHADOW_FRAC = 1.0 / BH_LENS
BH_DISK_IN = 1.25 / BH_DISK   # disk inner edge just outside the shadow


def bh_core_ops(tinted):
    ops = [SPIN,
           grow(0.0, 1.0, 0.0, 0.14, bias=0.75),     # opens
           grow(1.0, 0.0, 0.88, 1.0, bias=0.3),      # collapses into a point
           DECAY]
    if tinted:
        ops.insert(-1, TINT)
    return ops


def bh_core_inits():
    return [*at_center(), *life(lit(BH_LIFE)), radius(BH_R),
            init_float(4, rand(0, 360)), init_float(5, cp_comp(3, 1, 1.5))]


def blackhole():
    return system(1, [burst(1, scaled=False)], bh_core_inits(), bh_core_ops(True), [
        refract('bh_lens', -0.45, BH_LENS),                         # gravitational lens
        spr('cos_glow', 7.5, overbright=1.6, alpha_=0.30),            # violet haze
        spr('bh_shadow', 1.0 / 0.92, blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA'),   # event horizon
        spr('bh_disk', BH_DISK, overbright=2.2, **FLAT),              # accretion disk, flat
        spr('bh_ring', BH_LENS, overbright=2.0),                      # lensed photon ring
    ], children=[
        'killfx_cosmic_bh_hot_v1', 'killfx_cosmic_bh_open_v1', 'killfx_cosmic_bh_swirl_v1',
        'killfx_cosmic_bh_glitter_v1', 'killfx_cosmic_bh_infall_v1', 'killfx_cosmic_bh_motes_v1',
        'killfx_cosmic_bh_popflash_v1', 'killfx_cosmic_bh_popglow_v1', 'killfx_cosmic_bh_popring_v1',
        'killfx_cosmic_bh_popshell_v1', 'killfx_cosmic_bh_popsparks_v1', 'killfx_cosmic_bh_popdust_v1',
    ])


def bh_hot():
    # White-hot layers that must not take the tint: inner disk rim + thin photon ring.
    return system(1, [burst(1, scaled=False)], bh_core_inits(), bh_core_ops(False), [
        spr('bh_disk_hot', BH_DISK, overbright=2.4, alpha_=0.85, **FLAT),
        spr('bh_ring_hot', BH_LENS, overbright=2.6, alpha_=0.9),
    ])


def bh_open():
    # Tear opening: a tinted ring + glow pulse that expands as the hole opens.
    return system(1, [burst(1, scaled=False)],
                  [*at_center(), *life(lit(0.45)), radius(55)],
                  [grow(0.1, 1.0, 0.0, 1.0, bias=0.8), *fade(0.0, 0.7), TINT, whiten(0, 0.3, 0.6, 0.0), DECAY],
                  [spr('cos_ring', 1.0, overbright=2.2, alpha_=0.9), spr('cos_glow', 0.7, overbright=1.5, alpha_=0.45)])


SWIRL_RATE = 230
def bh_swirl():
    # Debris spiralling into the hole. Overdamped motion (drag 0.3 ~ k 10.7/s): velocity
    # follows the force, so 1/r attraction + constant twist gives a log spiral whose radial
    # speed grows toward the centre. Killed when it reaches the shadow.
    return system(int(SWIRL_RATE * 1.05 * 2.5) + 40,
        [stream(SWIRL_RATE, 0.12, 1.05)],
        [*sphere(34, 92, bias=[1, 1, 0.1]), *life(rand(0.6, 1.0)),
         radius(1.1, 2.6), alpha(0.55, 1.0), trail_len(0.07, 0.15)],
        [move(drag=0.3),
         {'_class': 'C_OP_MaxVelocity', 'm_flMaxVelocity': lit(520.0)},
         cull_center(7.0),
         *fade(0.15, 0.25), TINT, whiten(0.45, 1.0, 0.0, 0.7), DECAY],
        [trails('cos_streak', overbright=2.6, max_len=42.0), spr('cos_dot', 0.9, overbright=2.2)],
        forces=[
            {'_class': 'C_OP_AttractToControlPoint', 'm_TransformInput': {'m_nControlPoint': 0},
             'm_vecComponentScale': [1.0, 1.0, 0.0],          # pull toward the vertical axis only
             'm_fForceAmount': cp_comp(3, 1, 36000.0), 'm_fFalloffPower': 1.0},
            {'_class': 'C_OP_TwistAroundAxis', 'm_nControlPointNumber': 0, 'm_TwistAxis': [0.0, 0.0, 1.0],
             'm_fForceAmount': 850.0},
        ])


def bh_glitter():
    # Glitter in the disk plane: rigid orbit around the axis + a slow 1/r sink.
    n = 120
    return system(int(n * 2.5) + 10,
        [burst(n, 0.08)],
        [*sphere(15, 64, bias=[1, 1, 0.04]), *life(rand(1.3, 2.05)),
         radius(0.7, 2.0), alpha(0.6, 1.0), *roll()],
        [move(drag=0.3), rotate_z(230.0), cull_center(8.0),
         *fade(0.12, 0.18), twinkle(7.0), TINT, whiten(0.0, 1.0, 0.25, 0.6), DECAY],
        [spr('cos_spark4', 1.0, overbright=2.6)],
        forces=[{'_class': 'C_OP_AttractToControlPoint', 'm_TransformInput': {'m_nControlPoint': 0},
                 'm_vecComponentScale': [1.0, 1.0, 0.0], 'm_fForceAmount': cp_comp(3, 1, 6000.0),
                 'm_fFalloffPower': 1.0}])


def bh_infall():
    # Long streaks of light falling straight in from far away (t^2: accelerating).
    rate = 85
    return system(int(rate * 0.7 * 2.5) + 20,
        [stream(rate, 0.15, 1.3)],
        [*sphere(95, 165, bias=[1, 1, 0.55]), STORE_SPAWN, *life(rand(0.45, 0.7)),
         radius(0.8, 1.7), alpha(0.6, 1.0), trail_len(0.06, 0.1)],
        [MOVE, *converge(2), *fade(0.3, 0.0), TINT, whiten(0.55, 1.0, 0.0, 0.8), DECAY],
        [trails('cos_streak', overbright=3.0, max_len=70.0, taper=0.25)])


def bh_motes():
    # 3D star dust drifting in, t^3 so it lingers out there and then plunges.
    rate = 75
    return system(int(rate * 1.5 * 2.5) + 20,
        [stream(rate, 0.05, 0.6)],
        [*sphere(45, 120, bias=[1, 1, 0.7]), STORE_SPAWN, *life(rand(1.0, 1.5)),
         radius(0.6, 1.5), alpha(0.5, 1.0), *roll()],
        [MOVE, *converge(3), *fade(0.2, 0.0), twinkle(6.0), TINT, whiten(0.6, 1.0, 0.0, 0.8), DECAY],
        [spr('cos_spark4', 1.0, overbright=2.4)])


# ---------------------------------------------------------------- pop (starts at BH_LIFE)
def bh_popflash():
    return system(1, [burst(1, BH_LIFE, scaled=False)],
                  [*at_center(), *life(lit(0.32)), radius(70)],
                  [grow(0.08, 1.0, 0.0, 0.3, bias=0.8), *fade(0.0, 0.75), DECAY],
                  [spr('cos_core', 1.0, overbright=4.0), spr('cos_glow', 1.7, overbright=2.0, alpha_=0.5)])


def bh_popglow():
    return system(1, [burst(1, BH_LIFE, scaled=False)],
                  [*at_center(), *life(lit(0.75)), radius(115)],
                  [grow(0.15, 1.0, 0.0, 0.5, bias=0.8), *fade(0.0, 0.8), TINT, DECAY],
                  [spr('cos_glow', 1.0, overbright=2.4, alpha_=0.8)])


def ring_pair(start, r_chest, r_ground, life_chest, life_ground):
    """Two flat shock rings: particle 0 at chest height, particle 1 just above the floor."""
    return ([burst(2, start, scaled=False)],
            [*at_center(dz=0.0),
             {'_class': 'C_INIT_PositionOffset',
              'm_OffsetMin': vcomp(lit(0), lit(0), by_number(CZ, 3.0)),
              'm_OffsetMax': vcomp(lit(0), lit(0), by_number(CZ, 3.0))},
             init_float(1, by_number(life_chest, life_ground)),
             init_float(1, cp_comp(3, 0), 'PARTICLE_SET_SCALE_INITIAL_VALUE'),
             init_float(3, by_number(r_chest, r_ground)),
             init_float(4, rand(0, 360))])


def bh_popring():
    em, inits = ring_pair(BH_LIFE, 150.0, 185.0, 0.75, 0.95)
    return system(2, em, inits,
                  [grow(0.03, 1.0, 0.0, 1.0, bias=0.85), *fade(0.0, 0.7), TINT, whiten(0.0, 0.25, 0.7, 0.0), DECAY],
                  [spr('cos_ring', 1.0, overbright=2.6, **FLAT)])


def bh_popshell():
    return system(1, [burst(1, BH_LIFE, scaled=False)],
                  [*at_center(), *life(lit(0.55)), radius(125)],
                  [grow(0.05, 1.0, 0.0, 1.0, bias=0.85), *fade(0.0, 0.6), TINT, DECAY],
                  [refract('shock_warp', -0.6, 1.0), spr('cos_ring', 1.0, overbright=1.8, alpha_=0.5)])


def bh_popsparks():
    n = 150
    return system(int(n * 2.5) + 10, [burst(n, BH_LIFE)],
                  [*sphere(0, 4, speed=(260, 640)), *life(rand(0.45, 0.9)),
                   radius(0.9, 2.0), trail_len(0.035, 0.075)],
                  [move(drag=0.12, gravity=[0, 0, -140]), *fade(0.0, 0.35), TINT,
                   whiten(0.0, 0.35, 0.9, 0.0), DECAY],
                  [trails('cos_streak', overbright=3.0, max_len=55.0, taper=0.3)])


def bh_popdust():
    n = 80
    return system(int(n * 2.5) + 10, [burst(n, BH_LIFE)],
                  [*sphere(2, 10, speed=(40, 170)), *life(rand(0.9, 1.5)),
                   radius(0.8, 2.0), alpha(0.6, 1.0), *roll()],
                  [move(drag=0.22, gravity=[0, 0, 12]), *fade(0.05, 0.4), twinkle(8.0), TINT,
                   whiten(0.0, 0.3, 0.6, 0.0), DECAY],
                  [spr('cos_spark4', 1.0, overbright=2.6)])


# ====================================================================== SUPERNOVA
SN_FLASH = 0.45


def supernova():
    # Gathering light at the centre: grows, brightens and turns white-hot until the flash.
    return system(1, [burst(1, scaled=False)],
                  [*at_center(), *life(lit(SN_FLASH)), radius(18), *roll(0.6, 0.6)],
                  [SPIN, grow(0.12, 1.0, 0.0, 1.0, bias=0.25), alpha_ramp(0.0, 1.0, 0.15, 1.0), TINT,
                   whiten(0.45, 1.0, 0.0, 0.9), DECAY],
                  [spr('cos_glow', 3.0, overbright=2.2, alpha_=0.8), spr('cos_core', 1.0, overbright=3.0),
                   spr('sn_star', 1.6, overbright=2.0, alpha_=0.55)],
                  children=[
                      'killfx_cosmic_sn_converge_v1', 'killfx_cosmic_sn_gather_v1', 'killfx_cosmic_sn_implode_v1',
                      'killfx_cosmic_sn_flash_v1', 'killfx_cosmic_sn_bloom_v1', 'killfx_cosmic_sn_star_v1',
                      'killfx_cosmic_sn_flare_v1', 'killfx_cosmic_sn_rays_v1', 'killfx_cosmic_sn_shock_v1',
                      'killfx_cosmic_sn_shell_v1', 'killfx_cosmic_sn_gas_v1', 'killfx_cosmic_sn_sparkle_v1',
                      'killfx_cosmic_sn_ejecta_v1', 'killfx_cosmic_sn_remnant_v1',
                  ])


def sn_converge():
    # Light streaks sucked into the point; every streak lands on the centre at or before the flash.
    n = 160
    return system(int(n * 2.5) + 10, [burst(n)],
                  [*sphere(70, 150, bias=[1, 1, 0.75]), STORE_SPAWN, *life(rand(0.3, SN_FLASH)),
                   radius(0.8, 1.8), alpha(0.6, 1.0), trail_len(0.05, 0.08)],
                  [MOVE, *converge(2), *fade(0.25, 0.0), TINT, whiten(0.5, 1.0, 0.0, 0.85), DECAY],
                  [trails('cos_streak', overbright=3.0, max_len=65.0, taper=0.25)])


def sn_gather():
    n = 90
    return system(int(n * 2.5) + 10, [burst(n)],
                  [*sphere(35, 100), STORE_SPAWN, *life(rand(0.25, SN_FLASH)),
                   radius(0.6, 1.6), alpha(0.5, 1.0), *roll()],
                  [MOVE, *converge(3), *fade(0.3, 0.0), twinkle(6.0), TINT, whiten(0.5, 1.0, 0.0, 0.8), DECAY],
                  [spr('cos_spark4', 1.0, overbright=2.6)])


def sn_implode():
    # Contracting refraction ring: space is pulled into the point.
    return system(1, [burst(1, scaled=False)],
                  [*at_center(), *life(lit(SN_FLASH)), radius(115)],
                  [grow(1.0, 0.03, 0.0, 1.0, bias=0.3), alpha_ramp(0.0, 0.6, 0.0, 1.0), TINT, DECAY],
                  [refract('shock_warp', -0.5, 1.0), spr('cos_ring', 1.0, overbright=1.8, alpha_=0.55)])


def sn_flash():
    return system(1, [burst(1, SN_FLASH, scaled=False)],
                  [*at_center(), *life(lit(0.42)), radius(95)],
                  [grow(0.1, 1.0, 0.0, 0.25, bias=0.8), *fade(0.0, 0.8), DECAY],
                  [spr('cos_core', 1.0, overbright=4.5), spr('cos_glow', 1.9, overbright=2.2, alpha_=0.55)])


def sn_bloom():
    return system(1, [burst(1, SN_FLASH, scaled=False)],
                  [*at_center(), *life(lit(0.95)), radius(165)],
                  [grow(0.15, 1.0, 0.0, 0.45, bias=0.8), *fade(0.0, 0.85), TINT, whiten(0.0, 0.3, 0.5, 0.0), DECAY],
                  [spr('cos_glow', 1.0, overbright=2.4, alpha_=0.85)])


def sn_star():
    # Star spikes: two crossed spike sprites at random rolls, slow counter-spin.
    return system(2, [burst(2, SN_FLASH, scaled=False)],
                  [*at_center(), init_float(1, by_number(0.6, 0.85)),
                   init_float(1, cp_comp(3, 0), 'PARTICLE_SET_SCALE_INITIAL_VALUE'),
                   init_float(3, by_number(150, 105)), init_float(4, rand(0, 360)),
                   init_float(5, by_number(0.35, -0.25))],
                  [SPIN, grow(0.25, 1.0, 0.0, 0.3, bias=0.8), *fade(0.0, 0.7), TINT, whiten(0.0, 0.5, 0.75, 0.2), DECAY],
                  [spr('sn_star', 1.0, overbright=3.0)])


def sn_flare():
    # Anamorphic horizontal streak (screen aligned, roll 0 = horizontal).
    return system(1, [burst(1, SN_FLASH, scaled=False)],
                  [*at_center(), *life(lit(0.65)), radius(240), init_float(4, lit(0))],
                  [grow(0.4, 1.0, 0.0, 0.4, bias=0.8), *fade(0.0, 0.75), TINT, whiten(0.0, 0.4, 0.6, 0.15), DECAY],
                  [spr('sn_flare', 1.0, overbright=2.6)])


def sn_rays():
    # Long thin rays of light shooting out of the flash.
    n = 56
    return system(int(n * 2.5) + 10, [burst(n, SN_FLASH)],
                  [*sphere(0, 3, speed=(950, 1700)), *life(rand(0.22, 0.45)),
                   radius(1.4, 3.2), trail_len(0.08, 0.15)],
                  [move(drag=0.06), *fade(0.0, 0.5), TINT, whiten(0.0, 0.5, 0.8, 0.2), DECAY],
                  [trails('cos_streak', overbright=3.2, max_len=230.0, taper=0.15, tail_alpha=0.05)])


def sn_shock():
    em, inits = ring_pair(SN_FLASH, 215.0, 260.0, 0.9, 1.2)
    return system(2, em, inits,
                  [grow(0.02, 1.0, 0.0, 1.0, bias=0.85), *fade(0.0, 0.7), TINT, whiten(0.0, 0.25, 0.75, 0.0), DECAY],
                  [spr('cos_ring', 1.0, overbright=2.8, **FLAT)])


def sn_shell():
    return system(1, [burst(1, SN_FLASH, scaled=False)],
                  [*at_center(), *life(lit(0.6)), radius(175)],
                  [grow(0.05, 1.0, 0.0, 1.0, bias=0.85), *fade(0.0, 0.6), TINT, DECAY],
                  [refract('shock_warp', -0.7, 1.0), spr('cos_ring', 1.0, overbright=1.6, alpha_=0.45)])


def sn_gas():
    # Spherical shell of glowing gas: same launch speed + drag -> puffs settle on a shell
    # (~70 u at size 1), billow, turn and fade.
    n = 72
    return system(int(n * 2.5) + 10, [burst(n, SN_FLASH)],
                  [*sphere(4, 12, speed=(180, 225)), *life(rand(1.7, 2.6)),
                   radius(13, 22), alpha(0.22, 0.42), *roll(-0.6, 0.6)],
                  [move(drag=0.09, gravity=[0, 0, 6]), SPIN, grow(0.5, 2.3, 0.0, 1.0, bias=0.35),
                   *fade(0.08, 0.55), TINT, whiten(0.0, 0.25, 0.55, 0.0), DECAY],
                  [spr('cos_cloud', 1.0, overbright=1.6)])


def sn_sparkle():
    n = 260
    return system(int(n * 2.5) + 10, [burst(n, SN_FLASH)],
                  [*sphere(2, 10, speed=(110, 320)), *life(rand(1.2, 2.5)),
                   radius(0.6, 1.9), alpha(0.6, 1.0), *roll()],
                  [move(drag=0.1, gravity=[0, 0, 4]), *fade(0.0, 0.4), twinkle(8.0, 3.0, 10.0), TINT,
                   whiten(0.0, 0.2, 0.8, 0.15), DECAY],
                  [spr('cos_spark4', 1.0, overbright=2.8)])


def sn_ejecta():
    n = 64
    return system(int(n * 2.5) + 10, [burst(n, SN_FLASH)],
                  [*sphere(2, 6, speed=(360, 680)), *life(rand(0.8, 1.4)),
                   radius(1.0, 2.2), alpha(0.7, 1.0), trail_len(0.1, 0.2)],
                  [move(drag=0.1), *fade(0.0, 0.45), TINT, whiten(0.0, 0.3, 0.7, 0.0), DECAY],
                  [trails('cos_streak', overbright=2.6, max_len=110.0, taper=0.3)])


def sn_remnant():
    # Pulsing remnant star left at the centre.
    return system(1, [burst(1, SN_FLASH, scaled=False)],
                  [*at_center(), *life(lit(2.3)), radius(12), init_float(4, rand(0, 360)),
                   init_float(5, cp_comp(3, 1, 0.9))],
                  [SPIN, grow(2.2, 1.0, 0.0, 0.2, bias=0.7), *fade(0.0, 0.5),
                   {'_class': 'C_OP_OscillateScalar', 'm_nField': 3, 'm_RateMin': -9.0, 'm_RateMax': 9.0,
                    'm_FrequencyMin': 5.0, 'm_FrequencyMax': 7.0},
                   TINT, whiten(0.0, 1.0, 0.65, 0.35), DECAY],
                  [spr('cos_core', 1.0, overbright=2.6), spr('sn_star', 2.6, overbright=1.8, alpha_=0.6)])


SYSTEMS = {
    'killfx_cosmic_blackhole_v1': blackhole,
    'killfx_cosmic_bh_hot_v1': bh_hot,
    'killfx_cosmic_bh_open_v1': bh_open,
    'killfx_cosmic_bh_swirl_v1': bh_swirl,
    'killfx_cosmic_bh_glitter_v1': bh_glitter,
    'killfx_cosmic_bh_infall_v1': bh_infall,
    'killfx_cosmic_bh_motes_v1': bh_motes,
    'killfx_cosmic_bh_popflash_v1': bh_popflash,
    'killfx_cosmic_bh_popglow_v1': bh_popglow,
    'killfx_cosmic_bh_popring_v1': bh_popring,
    'killfx_cosmic_bh_popshell_v1': bh_popshell,
    'killfx_cosmic_bh_popsparks_v1': bh_popsparks,
    'killfx_cosmic_bh_popdust_v1': bh_popdust,
    'killfx_cosmic_supernova_v1': supernova,
    'killfx_cosmic_sn_converge_v1': sn_converge,
    'killfx_cosmic_sn_gather_v1': sn_gather,
    'killfx_cosmic_sn_implode_v1': sn_implode,
    'killfx_cosmic_sn_flash_v1': sn_flash,
    'killfx_cosmic_sn_bloom_v1': sn_bloom,
    'killfx_cosmic_sn_star_v1': sn_star,
    'killfx_cosmic_sn_flare_v1': sn_flare,
    'killfx_cosmic_sn_rays_v1': sn_rays,
    'killfx_cosmic_sn_shock_v1': sn_shock,
    'killfx_cosmic_sn_shell_v1': sn_shell,
    'killfx_cosmic_sn_gas_v1': sn_gas,
    'killfx_cosmic_sn_sparkle_v1': sn_sparkle,
    'killfx_cosmic_sn_ejecta_v1': sn_ejecta,
    'killfx_cosmic_sn_remnant_v1': sn_remnant,
}


# ====================================================================== procedural art
SS = pfx.SS
smoothstep = pfx.smoothstep


def cgrid(size):
    """Centred coords at SS x size: x right, y DOWN (image rows), both -1..1."""
    x, y = pfx.grid(size)
    return x * 2 - 1, y * 2 - 1


def angular_noise(theta, kmin, kmax, seed, falloff=0.8):
    rng = np.random.default_rng(seed)
    out = np.zeros_like(theta)
    for k in range(kmin, kmax + 1):
        out += rng.normal() / k ** falloff * np.sin(k * theta + rng.random() * math.tau)
    return (out - out.min()) / (out.max() - out.min() + 1e-9)


def lerp_color(c0, c1, t):
    c0, c1 = np.array(c0, np.float32), np.array(c1, np.float32)
    return c0 + (c1 - c0) * np.clip(t, 0, 1)[..., None]


def add_tex(lum, rgb=(1.0, 1.0, 1.0)):
    """Additive sprite: colour normalised to its peak channel, brightness in alpha."""
    lum = np.clip(lum, 0, 1)
    if isinstance(rgb, tuple):
        return rgb, lum
    peak = np.max(rgb, axis=2, keepdims=True)
    return rgb / np.maximum(peak, 1e-4), lum


def saver(size, fn):
    def draw(path):
        rgb, a = fn(size)
        pfx.save(path, rgb, a, size)
    return draw


def raw_saver(size, fn):
    """Normal maps: box-filter rgb and alpha independently (no premultiply, flat outside)."""
    def draw(path):
        rgb, a = fn(size)
        rgb = np.asarray(rgb, np.float32).reshape(size, SS, size, SS, 3).mean(axis=(1, 3))
        a = np.asarray(a, np.float32).reshape(size, SS, size, SS).mean(axis=(1, 3))
        img = np.dstack([np.clip(rgb, 0, 1), np.clip(a, 0, 1)])
        Image.fromarray((img * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)
    return draw


def t_glow(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    return add_tex((0.62 * np.exp(-(r / 0.24) ** 2) + 0.38 * np.exp(-(r / 0.58) ** 2)) * smoothstep(1.0, 0.78, r))


def t_core(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    lum = np.exp(-(r / 0.06) ** 2) + 0.55 * np.exp(-(r / 0.17) ** 2) + 0.3 * np.exp(-(r / 0.45) ** 2)
    return add_tex(lum * smoothstep(1.0, 0.8, r))


def t_dot(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    return add_tex((np.exp(-(r / 0.14) ** 2) + 0.32 * np.exp(-(r / 0.4) ** 2)) * smoothstep(1.0, 0.8, r))


def t_spark4(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    core = np.exp(-(r / 0.09) ** 2)
    glow = 0.35 * np.exp(-(r / 0.32) ** 2)
    rays = (np.exp(-(x / 0.035) ** 2) * np.exp(-np.abs(y) / 0.36) +
            np.exp(-(y / 0.035) ** 2) * np.exp(-np.abs(x) / 0.36))
    diag = (np.exp(-((x - y) / 0.05) ** 2) + np.exp(-((x + y) / 0.05) ** 2)) * np.exp(-r / 0.2) * 0.4
    return add_tex((core + glow + 0.9 * rays + diag) * smoothstep(1.0, 0.85, r))


def t_streak(n):
    # Round, hot-cored: the trail renderer stretches it along the motion.
    x, y = cgrid(n)
    r = np.hypot(x, y)
    return add_tex((0.95 * np.exp(-(r / 0.2) ** 2) + 0.3 * np.exp(-(r / 0.5) ** 2)) * smoothstep(1.0, 0.82, r))


def t_ring(n):
    # Shock ring: crisp bright front, soft wake inside it, broken up slightly by noise.
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    r0 = 0.84
    front = np.exp(-((r - r0) / 0.022) ** 2)
    halo = 0.35 * np.exp(-((r - r0) / 0.07) ** 2)
    wake = 0.32 * np.exp(-np.clip(r0 - r, 0, None) / 0.16) * (r < r0)
    breakup = 0.72 + 0.28 * angular_noise(th, 3, 40, 7)
    streaks = 0.8 + 0.2 * angular_noise(th, 40, 120, 8, 0.4)
    lum = (front * breakup + halo + wake * streaks) * smoothstep(1.0, 0.92, r) * smoothstep(0.15, 0.45, r)
    return add_tex(lum)


def t_cloud(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    nn = pfx.fbm(n * SS, 41, base=3, octaves=5)
    shape = smoothstep(1.0, 0.1, r + (nn - 0.5) * 0.85)
    lum = shape * (0.35 + 0.65 * smoothstep(0.3, 0.8, nn))
    rgb = lerp_color((1.0, 1.0, 1.0), (0.85, 0.85, 0.9), r)
    return add_tex(lum * 0.9, rgb)


# ---- black hole (shadow = BH_SHADOW_FRAC of the lens/ring quads)
def t_bh_shadow(n):
    x, y = cgrid(n)
    r = np.hypot(x, y)
    return (0.0, 0.0, 0.0), smoothstep(0.95, 0.89, r)


def t_bh_lens(n):
    # Tangent-space normal map read by the refract renderer (encoding from skyfx_cosmic,
    # verified on Valve's warp5_explosion): R = +x, G = +y (DOWN), B = z, alpha = strength.
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    s = BH_SHADOW_FRAC
    m = np.clip(0.95 * (s + 0.02) / np.maximum(r, s), 0, 0.95)
    m *= smoothstep(0.0, s, r) * smoothstep(1.0, 0.45, r)
    nx, ny = x / r * m, y / r * m
    nz = np.sqrt(np.clip(1 - nx ** 2 - ny ** 2, 0, 1))
    rgb = np.dstack([nx * 0.5 + 0.5, ny * 0.5 + 0.5, nz * 0.5 + 0.5])
    return rgb, np.clip(m / 0.6, 0, 1) * smoothstep(1.0, 0.8, r)


def t_bh_disk(n):
    # Face-on accretion disk (laid flat): spiral streaks, ringlets, clumps, soft outer fade.
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    rin = BH_DISK_IN
    base = (rin / np.maximum(r, rin)) ** 1.4
    edge = smoothstep(rin - 0.015, rin + 0.02, r) * smoothstep(1.0, 0.6, r)
    spiral = th + 2.6 * np.log(r / rin)
    streak = 0.6 * angular_noise(spiral, 3, 34, 11) + 0.4 * angular_noise(spiral + 1.3, 8, 70, 12, 0.6)
    ringlets = 0.78 + 0.22 * np.sin(r * 150.0 + 2.0 * angular_noise(th, 2, 6, 13))
    clumps = 0.7 + 0.6 * pfx.fbm(n * SS, 14, base=6, octaves=5)
    lum = base * edge * (0.35 + 0.95 * streak ** 1.3) * ringlets * clumps
    lum += 0.6 * np.exp(-((r - rin - 0.015) / 0.02) ** 2)
    lum *= smoothstep(rin - 0.02, rin + 0.005, r)
    rgb = lerp_color((1.0, 1.0, 1.0), (0.82, 0.8, 1.0), (r - rin) / 0.6)
    return add_tex(1.0 - np.exp(-2.2 * lum), rgb)   # soft-clipped, brighter body


def t_bh_disk_hot(n):
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    rin = BH_DISK_IN
    rim = np.exp(-((r - rin - 0.012) / 0.014) ** 2)
    inner = np.exp(-np.clip(r - rin, 0, None) / 0.07) * smoothstep(rin - 0.01, rin + 0.01, r)
    flicker = 0.65 + 0.35 * angular_noise(th + 2.2 * np.log(r / rin), 4, 30, 21)
    return add_tex((0.9 * rim + 0.45 * inner * flicker) * smoothstep(1.0, 0.8, r))


def t_bh_ring(n):
    # Lensed image of the disk wrapped around the shadow + photon ring + haze (tinted).
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    s0 = BH_SHADOW_FRAC
    photon = np.exp(-((r - (s0 + 0.014)) / 0.01) ** 2)
    spiral = th + 3.2 * np.log(r / s0)
    streak = (0.55 * angular_noise(spiral, 5, 42, 3) + 0.45 * angular_noise(spiral + 0.7, 9, 60, 4, 0.6)) ** 1.5
    lensed = smoothstep(s0 + 0.004, s0 + 0.025, r) * np.exp(-(r - s0) / 0.1) * (0.35 + 0.95 * streak)
    doppler = 1.0 + 0.35 * np.cos(th + 0.4)
    haze = 0.16 * smoothstep(s0, s0 + 0.03, r) * np.exp(-(r - s0) / 0.32)
    lum = (0.8 * photon + 0.95 * lensed * doppler + haze) * smoothstep(1.0, 0.82, r)
    lum *= smoothstep(s0 - 0.01, s0 + 0.004, r)
    return add_tex(lum)


def t_bh_ring_hot(n):
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    s0 = BH_SHADOW_FRAC
    photon = np.exp(-((r - (s0 + 0.012)) / 0.006) ** 2) * (0.8 + 0.35 * np.cos(th + 0.4))
    return add_tex(photon * smoothstep(s0 - 0.01, s0 + 0.002, r))


# ---- supernova
def t_sn_star(n):
    # 4 long main spikes, 4 diagonal mid spikes, 12 thin random spikes, hot centre.
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    th = np.arctan2(y, x)
    rng = np.random.default_rng(0x5A)
    spikes = [(k * math.pi / 2, 1.0, 0.012, 1.0) for k in range(4)]
    spikes += [(math.pi / 4 + k * math.pi / 2, 0.55, 0.01, 0.6) for k in range(4)]
    spikes += [(rng.random() * math.tau, 0.25 + 0.35 * rng.random(), 0.006, 0.35 + 0.3 * rng.random()) for _ in range(12)]
    lum = np.zeros_like(r)
    for a, length, width, gain in spikes:
        along = x * math.cos(a) - y * math.sin(a)
        perp = x * math.sin(a) + y * math.cos(a)
        w = width * (0.4 + 1.6 * np.exp(-np.abs(along) / (0.25 * length)))   # wider at the root
        lum += gain * (along > 0) * np.exp(-(perp / w) ** 2) * np.exp(-np.clip(along, 0, None) / (0.38 * length))
    lum += np.exp(-(r / 0.05) ** 2) + 0.45 * np.exp(-(r / 0.16) ** 2) + 0.15 * np.exp(-(r / 0.45) ** 2)
    return add_tex(lum * smoothstep(1.0, 0.86, r))


def t_sn_flare(n):
    x, y = cgrid(n)
    ax = np.abs(x)
    core = np.exp(-(y / 0.02) ** 2) * (1 - ax) ** 1.4
    wide = 0.28 * np.exp(-(y / 0.08) ** 2) * (1 - ax) ** 2.5
    center = 0.5 * np.exp(-(np.hypot(x * 0.5, y) / 0.08) ** 2)
    lum = (core + wide + center) * smoothstep(1.0, 0.9, ax) * smoothstep(1.0, 0.85, np.abs(y))
    rgb = lerp_color((1.0, 1.0, 1.0), (0.85, 0.9, 1.0), ax)
    return add_tex(lum, rgb)


def t_shock_warp(n):
    # Ring-shaped ripple normal map: displaces a band around radius ~0.75.
    x, y = cgrid(n)
    r = np.hypot(x, y) + 1e-6
    r_in, r_out = 0.5, 0.97
    u = np.clip((r - r_in) / (r_out - r_in), 0, 1)
    band = (r > r_in) * (r < r_out)
    m = 0.85 * np.sin(u * math.tau) * np.sin(u * math.pi) * band
    nx, ny = x / r * m, y / r * m
    nz = np.sqrt(np.clip(1 - nx ** 2 - ny ** 2, 0, 1))
    rgb = np.dstack([nx * 0.5 + 0.5, ny * 0.5 + 0.5, nz * 0.5 + 0.5])
    return rgb, np.clip(np.abs(m) / 0.5, 0, 1) * band


TEXTURES = {
    'cos_glow': (saver(128, t_glow), 128),
    'cos_core': (saver(128, t_core), 128),
    'cos_dot': (saver(64, t_dot), 64),
    'cos_spark4': (saver(64, t_spark4), 64),
    'cos_streak': (saver(64, t_streak), 64),
    'cos_ring': (saver(256, t_ring), 256),
    'cos_cloud': (saver(128, t_cloud), 128),
    'bh_shadow': (saver(128, t_bh_shadow), 128),
    'bh_lens': (raw_saver(128, t_bh_lens), 128),
    'bh_disk': (saver(256, t_bh_disk), 256),
    'bh_disk_hot': (saver(256, t_bh_disk_hot), 256),
    'bh_ring': (saver(256, t_bh_ring), 256),
    'bh_ring_hot': (saver(256, t_bh_ring_hot), 256),
    'sn_star': (saver(256, t_sn_star), 256),
    'sn_flare': (saver(256, t_sn_flare), 256),
    'shock_warp': (raw_saver(128, t_shock_warp), 128),
}


if __name__ == '__main__':
    pfx.run(GROUP, __file__, SYSTEMS, TEXTURES)
