"""Author the "reaper" group of custom kill effects (misc > kill effects > custom).

Read tools/killfx_common/CONTRACT.md first (CP0 victim feet, CP1 tint, CP2 size/density,
CP3 duration/speed, CP4 killer eye). Every system scales its lifetimes and timeline by CP3.x,
its counts by CP2.y and its renderer radius by CP2.x.

1. reaper  (root killfx_reaper_scythe_v1, default colour sickly green 140,255,90)
   A hooded reaper (9-frame sheet: scythe raised -> wind-up -> smeared swing -> follow-through,
   fitted to its lifetime with per-frame display times) materialises over the body in dark
   smoke, eyes and blade edge burning in the tint. At SWING_AT (~0.8 s) a crescent slash and a
   spark burst cut through the body, the ground cracks open (glowing fissures on a black pool,
   dark mist crawling out), shadow tendrils grow out of the floor, and the victim's pale soul
   (6-frame sheet, screaming, arms up) pops out, struggles and is dragged down into the ground
   through a dark smoke vortex.
2. flaming skull  (root killfx_reaper_skull_v1, default colour hellfire orange 255,110,25)
   A fire ring + flame eruption at the body, then a laughing skull (8-frame jaw cackle, bone
   colour, untinted) rises ~150 u wrapped in a 12-frame flame crown and burning eyes (a child
   that copies the skull particle's position/radius/roll every frame), shedding stock fire
   tongues, embers and smoke; at the top it swells and bursts into a flash, a fire ball,
   ember streaks and smoke.

Textures are drawn procedurally in art_reaper.py / art_skull.py. Stock pak01 textures used:
  materials/particle/particle_glow_05.vtex, materials/particle/beam_hotwhite.vtex,
  materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex (4 sequences x ~32 frames,
  white so it takes the tint).

Sheet timing: pfx.run writes every sheet frame with one display time. The reaper and tendril
sheets need uneven times (a long hold, a fast swing), so their frame list is passed as ONE
entry that already contains 'name time\\nframe name ...' lines; pfx.run appends the last
frame's time. With ANIMATION_TYPE_FIT_LIFETIME the times are relative weights.
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'killfx_common'))
sys.path.insert(0, str(HERE))
import pfx  # noqa: E402
from pfx import lit, rand, cp_comp, vec, vcomp, count, speed_scale, TINT, SIZE, init_float, system  # noqa: E402
import art_reaper as AR  # noqa: E402
import art_skull as AS  # noqa: E402

GROUP = 'reaper'
TEX = f'materials/particles/amphs_killfx_{GROUP}'
GLOW = 'materials/particle/particle_glow_05.vtex'
BEAM = 'materials/particle/beam_hotwhite.vtex'
FIRE = 'materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex'

ADD = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
ALPHA = 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
HALF = 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD'
UPRIGHT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_SCREEN_Z_ALIGNED'}     # billboard locked to world up
FLAT = {'m_nOrientationType': 'PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'}         # lies on the ground
# Lifetime-fitted sheets: no frame blending (pfx.run marks every sheet 'loop', so blending would
# fade the last pose back into the first one while the particle dies).
FIT = {'m_nAnimationType': 'ANIMATION_TYPE_FIT_LIFETIME', 'm_flAnimationRate': 1.0, 'm_bBlendFramesSeq0': False}
FIT_STOCK = {'m_nAnimationType': 'ANIMATION_TYPE_FIT_LIFETIME', 'm_flAnimationRate': 1.0}

REAPER_COLOR = (140, 255, 90)
SKULL_COLOR = (255, 110, 25)


def life(value):
    """pfx.life (lifetime scaled by CP3.x) accepting plain seconds too."""
    return pfx.life(lit(value) if isinstance(value, (int, float)) else value)


def T(name):
    return f'{TEX}/{name}.vtex'


def D(base):
    """Timeline value (emitter start / duration) scaled by the duration slider."""
    return cp_comp(3, 0, base)


def S(base):
    return cp_comp(2, 0, base)


def R(base):
    """Renderer radius scale = CP2.x size slider * base."""
    return cp_comp(2, 0, base)


def anim_fps(fps):
    return {'m_flAnimationRate': float(fps), 'm_bAnimateInFPS': True, 'm_bBlendFramesSeq0': True}


def at(z, spread=(0.0, 0.0, 0.0), scale_z=False):
    """Born in a box at CP0 + (0, 0, z) +- spread. scale_z: the height follows the size slider
    (hero sprites keep their feet on the ground at any size)."""
    def zv(v):
        return S(v) if scale_z else lit(v)
    return {'_class': 'C_INIT_CreateWithinBox',
            'm_vecMin': vcomp(lit(-spread[0]), lit(-spread[1]), zv(z - spread[2])),
            'm_vecMax': vcomp(lit(spread[0]), lit(spread[1]), zv(z + spread[2]))}


def ring(r0, r1, z0=0.0, z1=0.0):
    """Born on a flat ring around CP0 (radius r0..r1), lifted z0..z1."""
    return [{'_class': 'C_INIT_CreateWithinSphereTransform', 'm_TransformInput': {'m_nControlPoint': 0},
             'm_fRadiusMin': lit(r0), 'm_fRadiusMax': lit(r1), 'm_vecDistanceBias': [1.0, 1.0, 0.0]},
            {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': vec([0, 0, z0]), 'm_OffsetMax': vec([0, 0, z1])}]


def from_parent(vel_scale=0.0):
    return {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': float(vel_scale), 'm_bRandomDistribution': True}


def offset(lo, hi):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': vec(lo), 'm_OffsetMax': vec(hi)}


def velocity(lo, hi):
    return {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(lo),
            'm_LocalCoordinateSystemSpeedMax': vec(hi)}


def burst_velocity(lo, hi, bias=None):
    """Random direction, speed lo..hi (optionally + a constant bias vector)."""
    v = {'_class': 'C_INIT_VelocityRandom', 'm_fSpeedMin': lit(lo), 'm_fSpeedMax': lit(hi)}
    if bias:
        v['m_LocalCoordinateSystemSpeedMin'] = vec(bias)
        v['m_LocalCoordinateSystemSpeedMax'] = vec(bias)
    return v


def color(rgb):
    return {'_class': 'C_INIT_RandomColor', 'm_ColorMin': list(rgb) + [255], 'm_ColorMax': list(rgb) + [255]}


def move(gravity=(0, 0, 0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(gravity), 'm_fDrag': lit(drag)}


def radius_curve(start, end, t0=0.0, t1=1.0, bias=0.5):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': float(t0), 'm_flEndTime': float(t1),
            'm_flStartScale': float(start), 'm_flEndScale': float(end), 'm_flBias': float(bias)}


def fades(fin, fout):
    return [{'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': float(fin)},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': float(fout)}]


def flicker(rate, f0, f1, field=7):
    return {'_class': 'C_OP_OscillateScalar', 'm_nField': field, 'm_RateMin': -rate, 'm_RateMax': rate,
            'm_FrequencyMin': float(f0), 'm_FrequencyMax': float(f1)}


def wobble(rate, f0, f1, z=0.0):
    return {'_class': 'C_OP_OscillateVector', 'm_nField': 0, 'm_RateMin': [-rate, -rate, -z], 'm_RateMax': [rate, rate, z],
            'm_FrequencyMin': [f0, f0, f0], 'm_FrequencyMax': [f1, f1, f1]}


def inherit(field, scale=1.0):
    return {'_class': 'C_OP_InheritFromParentParticles', 'm_nFieldOutput': field, 'm_flScale': float(scale),
            'm_nIncrement': 1, 'm_bRandomDistribution': False}


SPIN = {'_class': 'C_OP_SpinUpdate'}
DECAY = {'_class': 'C_OP_Decay'}


def roll(lo=0.0, hi=6.283, spin=0.0):
    out = [init_float(4, rand(lo, hi))]
    if spin:
        out.append(init_float(5, rand(-spin, spin)))
    return out


def instant(n, start=None):
    e = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count(n)}
    if start is not None:
        e['m_flStartTime'] = start
    return e


def one(start=None):
    """Exactly one particle (hero sprites ignore the density slider)."""
    e = {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(1)}
    if start is not None:
        e['m_flStartTime'] = start
    return e


def stream(rate, start, duration):
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': count(rate), 'm_flStartTime': D(start),
            'm_flEmissionDuration': D(duration)}


def trails(texture, overbright, lo=2.0, hi=20.0, radius=None):
    return {'_class': 'C_OP_RenderTrails', 'm_vecTexturesInput': [{'m_hTexture': pfx.R(texture)}],
            'm_nOutputBlendMode': ADD, 'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
            'm_flOverbrightFactor': lit(overbright), 'm_flMinLength': float(lo), 'm_flMaxLength': float(hi),
            'm_flRadiusScale': radius if radius is not None else SIZE}


def sprites(texture, blend=ADD, radius=None, alpha=1.0, overbright=1.0, **extra):
    return pfx.sprites(texture, blend, radius=radius, alpha=alpha, overbright=overbright, **extra)


# =========================================================================== 1. reaper
REAPER_Z, REAPER_R = 62.0, 58.0
SWING = AR.SWING_AT                       # s at duration 1: the blade crosses the body
SOUL_AT = SWING + 0.06
REAPER_KIDS = ('pool', 'cracks', 'mist', 'shroud', 'motes', 'slash', 'sparks', 'soul', 'tendrils',
               'tendrils_m', 'vortex')


def rname(part):
    return f'killfx_reaper_{part}_v1'


def reaper_root():
    body = sprites(T('reaper_body'), ALPHA, radius=SIZE, overbright=2.0, **UPRIGHT, **FIT)
    bloom = sprites(T('reaper_body'), ADD, radius=SIZE, alpha=0.55, overbright=1.6, **UPRIGHT, **FIT)
    eyes = sprites(T('reaper_eyes'), ADD, radius=SIZE, overbright=3.0, **UPRIGHT)
    return system(
        1,
        [one()],
        [at(REAPER_Z, scale_z=True), *life(AR.REAPER_LIFE), init_float(3, lit(REAPER_R)), init_float(7, lit(1.0))],
        [move(),
         wobble(5.0, 0.35, 0.55, z=4.0),
         radius_curve(0.86, 1.0, 0.0, 0.14, 0.7),
         *fades(0.12, 0.2),
         TINT, DECAY],
        [body, bloom, eyes],
        children=[rname(k) for k in REAPER_KIDS], box=220.0)


def reaper_pool():
    # black pool that spreads under the body (two layered discs, slow counter spin)
    return system(
        8,
        [instant(2)],
        [at(1.2), *life(rand(2.9, 3.1)), init_float(3, rand(62, 74)), init_float(7, lit(0.92)),
         *roll(0, 6.283, 0.25), color((0, 0, 0))],
        [SPIN, radius_curve(0.15, 1.0, 0.0, 0.25, 0.75), *fades(0.06, 0.25), DECAY],
        [sprites(T('reaper_pool'), ALPHA, **FLAT)])


def reaper_cracks():
    # glowing fissures open in the pool when the blade lands
    return system(
        2,
        [one(D(SWING))],
        [at(1.8), *life(2.0), init_float(3, lit(56)), init_float(7, lit(1.0)), *roll(0, 6.283)],
        [radius_curve(0.25, 1.0, 0.0, 0.12, 0.8), *fades(0.03, 0.4), flicker(2.2, 2.0, 5.0), TINT, DECAY],
        [sprites(T('reaper_cracks'), ADD, overbright=2.6, **FLAT),
         sprites(GLOW, ADD, radius=R(1.1), alpha=0.25, overbright=1.5, **FLAT)])


def dark_smoke(alpha=0.5, overbright=1.0):
    return sprites(T('reaper_smoke'), ALPHA, alpha=alpha, overbright=overbright)


def reaper_mist():
    # dark mist crawling out over the floor
    return system(
        160,
        [instant(10), stream(24, 0.05, 1.7)],
        [*ring(4, 26, 3, 12), *life(rand(1.2, 1.7)), init_float(3, rand(12, 20)), init_float(7, rand(0.35, 0.6)),
         *roll(0, 6.283, 0.4), color((10, 12, 10)),
         velocity([-26, -26, 0], [26, 26, 5]), speed_scale()],
        [move(drag=0.04), SPIN, radius_curve(0.7, 2.3, bias=0.35), *fades(0.15, 0.55), DECAY],
        [dark_smoke(0.75)])


def reaper_shroud():
    # smoke the reaper materialises from, then tatters trailing off its robe
    return system(
        192,
        [instant(14), stream(24, 0.1, 2.0)],
        [at(28, (14, 14, 26)), *life(rand(0.8, 1.3)), init_float(3, rand(10, 17)),
         init_float(7, rand(0.3, 0.55)), *roll(0, 6.283, 0.6), color((8, 9, 8)),
         velocity([-14, -14, 4], [14, 14, 22]), speed_scale()],
        [move((0, 0, 8), 0.05), SPIN, radius_curve(0.6, 2.0, bias=0.35), *fades(0.2, 0.55), DECAY],
        [dark_smoke(0.7)])


def reaper_motes():
    # tinted spirit embers drifting up around the reaper
    return system(
        192,
        [stream(34, 0.15, 2.0)],
        [*ring(6, 34, 0, 70), *life(rand(0.9, 1.4)), init_float(3, rand(1.0, 2.4)), init_float(7, rand(0.6, 1.0)),
         velocity([-8, -8, 12], [8, 8, 34]), speed_scale()],
        [move((0, 0, 6), 0.03), wobble(10, 0.6, 1.4),
         radius_curve(1.0, 0.3), *fades(0.15, 0.5), flicker(8, 4, 11), TINT, DECAY],
        [sprites(T('reaper_mote'), ADD, overbright=3.0)])


def reaper_slash():
    # crescent along the blade's arc, drawn in the reaper framing: same centre/radius as the
    # reaper so it overlays the swing; hot core + wider bloom echo
    return system(
        2,
        [one(D(SWING - 0.03))],
        [at(REAPER_Z, scale_z=True), *life(0.36), init_float(3, lit(REAPER_R)), init_float(7, lit(1.0))],
        [radius_curve(0.96, 1.08, 0.0, 1.0, 0.3), *fades(0.03, 0.7), TINT, DECAY],
        [sprites(T('reaper_slash'), ADD, overbright=3.4, **UPRIGHT),
         sprites(T('reaper_slash'), ADD, radius=R(1.05), alpha=0.35, overbright=2.0, **UPRIGHT)])


def reaper_sparks():
    return system(
        128,
        [instant(46, D(SWING))],
        [at(28, (10, 10, 10)), *life(rand(0.3, 0.65)), init_float(3, rand(0.8, 1.8)), init_float(7, lit(1.0)),
         burst_velocity(120, 340, (0, 0, 60)), speed_scale()],
        [move((0, 0, -520), 0.03), radius_curve(1.0, 0.2), *fades(0.0, 0.4), TINT, DECAY],
        [trails(BEAM, 3.0, 2.0, 22.0), sprites(T('reaper_mote'), ADD, radius=R(1.2), overbright=2.0, alpha=0.6)])


def reaper_soul():
    # the victim's pale soul: torn out, struggles, dragged down through the floor
    return system(
        1,
        [one(D(SOUL_AT))],
        [at(22), *life(1.45), init_float(3, lit(20)), init_float(7, lit(1.0)), color((215, 235, 255)),
         velocity([0, 0, 58], [0, 0, 62])],
        [move((0, 0, -150)), wobble(70, 2.2, 3.4),
         radius_curve(0.45, 1.0, 0.0, 0.18, 0.7), radius_curve(1.0, 0.75, 0.55, 1.0),
         *fades(0.07, 0.2), DECAY],
        [sprites(GLOW, ADD, radius=R(2.3), alpha=0.3, overbright=1.4),
         sprites(T('reaper_soul'), HALF, overbright=1.45, **UPRIGHT, **anim_fps(11))],
        children=[rname('soul_smoke'), rname('soul_shards')])


def reaper_soul_smoke():
    # black smoke clinging to the soul, sucked downward
    return system(
        128,
        [stream(40, SOUL_AT + 0.03, 1.4)],
        [from_parent(0.3), offset([-9, -9, -14], [9, 9, 6]), *life(rand(0.45, 0.85)), init_float(3, rand(6, 11)),
         init_float(7, rand(0.45, 0.75)), *roll(0, 6.283, 1.0), color((6, 7, 6)),
         velocity([-10, -10, -55], [10, 10, -18])],
        [move(drag=0.04), SPIN, radius_curve(0.6, 2.4, bias=0.35), *fades(0.12, 0.5), DECAY],
        [dark_smoke(0.85)])


def reaper_soul_shards():
    # pale shreds torn off the soul as it is pulled under
    return system(
        96,
        [stream(30, SOUL_AT + 0.05, 1.3)],
        [from_parent(0.0), offset([-10, -10, -10], [10, 10, 14]), *life(rand(0.4, 0.8)), init_float(3, rand(0.9, 2.0)),
         init_float(7, rand(0.6, 1.0)), color((200, 225, 255)), velocity([-12, -12, 14], [12, 12, 46])],
        [move((0, 0, 10), 0.03), radius_curve(1.0, 0.2), *fades(0.1, 0.5), flicker(6, 5, 12), DECAY],
        [sprites(T('reaper_mote'), ADD, overbright=2.4)])


def reaper_tendrils(mirror):
    sheet = 'reaper_tendril_m' if mirror else 'reaper_tendril'
    return system(
        12,
        [instant(4, D(SOUL_AT + 0.05 + (0.06 if mirror else 0.0)))],
        [*ring(9, 22), *life(rand(AR.TENDRIL_LIFE * 0.95, AR.TENDRIL_LIFE * 1.05)), init_float(3, rand(36, 46)),
         init_float(7, lit(1.0)), *roll(-0.28, 0.28)],
        [radius_curve(0.12, 1.0, 0.0, 0.2, 0.75), radius_curve(1.0, 0.0, 0.72, 1.0, 0.6),
         *fades(0.05, 0.08), TINT, DECAY],
        [sprites(T(sheet), ALPHA, overbright=2.0, **UPRIGHT, **FIT)])


def reaper_vortex():
    # dark whirlpool of smoke circling the pool and sinking while the soul is dragged down
    return system(
        128,
        [stream(34, SOUL_AT + 0.1, 1.2)],
        [*ring(16, 34, 4, 26), *life(rand(0.8, 1.1)), init_float(3, rand(8, 13)), init_float(7, rand(0.35, 0.6)),
         *roll(0, 6.283, 0.8), color((8, 9, 8))],
        [{'_class': 'C_OP_MovementRotateParticleAroundAxis', 'm_vecRotAxis': vec([0, 0, 1]), 'm_flRotRate': lit(260.0),
          'm_TransformInput': {'m_nControlPoint': 0}},
         move((0, 0, -30), 0.02), SPIN, radius_curve(1.0, 0.4), *fades(0.2, 0.4), DECAY],
        [dark_smoke(0.8)])


# =========================================================================== 2. flaming skull
SKULL_Z, SKULL_R = 34.0, 22.0
SKULL_LIFE = 2.35
BURST_AT = 2.22
SKULL_KIDS = ('skull_fire', 'skull_embers', 'skull_smoke', 'skull_burst', 'skull_blast',
              'skull_flash', 'skull_burst_smoke', 'skull_erupt', 'skull_erupt_sparks', 'skull_ring', 'skull_scorch')


def skull_root():
    return system(
        1,
        [one()],
        [at(SKULL_Z), *life(SKULL_LIFE), init_float(3, lit(SKULL_R)), init_float(7, lit(1.0)), color((255, 255, 255)),
         init_float(4, lit(0.0)), velocity([0, 0, 226], [0, 0, 232]), speed_scale()],
        # drag eases the rise to a hover ~150 u up.
        # 10-06: the old version crashed CS2 (DEP fault in particles.dll) - its only
        # unique ops were C_OP_ConstrainDistance here and C_OP_InheritFromParentParticles
        # in a separate crown child. Both are gone: the crown/eyes/glow are now extra
        # renderers on this same particle, tinted per renderer (the bone stays white).
        [move(drag=0.05),
         wobble(9, 0.7, 1.1),
         flicker(0.55, 0.8, 1.0, field=4),                  # slight rocking roll
         radius_curve(0.3, 1.0, 0.0, 0.10, 0.7), radius_curve(1.0, 1.35, 0.9, 1.0, 0.5),
         *fades(0.05, 0.04), DECAY],
        [sprites(GLOW, ADD, radius=R(3.2), alpha=0.32, overbright=1.6, m_vecColorScale=TINT_SCALE),
         sprites(T('skull_laugh'), ALPHA, overbright=1.15, **anim_fps(12)),
         sprites(T('skull_crown'), ADD, radius=R(AS.CROWN_SCALE), overbright=2.6, m_vecColorScale=TINT_SCALE, **anim_fps(16)),
         sprites(T('skull_eyes'), ADD, overbright=3.2, m_vecColorScale=TINT_SCALE)],
        children=[rname(k) for k in SKULL_KIDS], box=220.0)


# Per-renderer tint (CP1 / 255), same as tools/killfx_inferno.
TINT_SCALE = vcomp(cp_comp(1, 0, 1 / 255), cp_comp(1, 1, 1 / 255), cp_comp(1, 2, 1 / 255))


def skull_crown():
    # glued to the skull: copies its position / radius / roll every frame
    return system(
        2,
        [one(lit(0.03))],
        [from_parent(0.0), *life(SKULL_LIFE), init_float(3, lit(SKULL_R)), init_float(7, lit(1.0))],
        [inherit(0), inherit(3), inherit(4), *fades(0.03, 0.04), flicker(1.6, 6.0, 11.0), TINT, DECAY],
        [sprites(GLOW, ADD, radius=R(3.2), alpha=0.32, overbright=1.6),
         sprites(T('skull_crown'), ADD, radius=R(AS.CROWN_SCALE), overbright=2.6, **anim_fps(16)),
         sprites(T('skull_eyes'), ADD, overbright=3.2)])


def fire_sprites(alpha=0.8, overbright=3.0, radius=None):
    return sprites(FIRE, ADD, radius=radius, alpha=alpha, overbright=overbright, **FIT_STOCK)


def skull_fire():
    # stock flame tongues licking off the skull (4 sequences of the desat fire sheet)
    return system(
        256,
        [stream(100, 0.05, SKULL_LIFE - 0.08)],
        [from_parent(0.45), offset([-9, -9, -4], [9, 9, 14]), *life(rand(0.32, 0.55)), init_float(3, rand(9, 15)),
         init_float(7, rand(0.6, 0.95)), *roll(-0.4, 0.4, 0.8),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 3},
         velocity([-14, -14, 40], [14, 14, 95])],
        [move((0, 0, 70), 0.05), SPIN, radius_curve(1.0, 0.45), *fades(0.12, 0.5), TINT, DECAY],
        [fire_sprites()])


def skull_embers():
    return system(
        256,
        [stream(60, 0.08, SKULL_LIFE - 0.1)],
        [from_parent(0.25), offset([-10, -10, -6], [10, 10, 12]), *life(rand(0.6, 1.2)), init_float(3, rand(1.0, 2.4)),
         init_float(7, rand(0.7, 1.0)), velocity([-38, -38, -10], [38, 38, 55]), speed_scale()],
        [move((0, 0, -70), 0.03), wobble(14, 1.0, 2.5), radius_curve(1.0, 0.25), *fades(0.05, 0.45),
         flicker(7, 5, 13), TINT, DECAY],
        [sprites(T('reaper_mote'), ADD, overbright=3.2)])


def skull_smoke():
    return system(
        128,
        [stream(22, 0.12, SKULL_LIFE - 0.1)],
        [from_parent(0.15), offset([-6, -6, 10], [6, 6, 22]), *life(rand(0.8, 1.2)), init_float(3, rand(8, 13)),
         init_float(7, rand(0.25, 0.45)), *roll(0, 6.283, 0.7), color((26, 22, 20)),
         velocity([-8, -8, 12], [8, 8, 34])],
        [move((0, 0, 10), 0.04), SPIN, radius_curve(0.6, 2.6, bias=0.35), *fades(0.15, 0.55), DECAY],
        [dark_smoke(0.7)])


def skull_burst():
    # ember streaks thrown out when the skull explodes
    return system(
        256,
        [instant(95, D(BURST_AT))],
        [from_parent(0.0), *life(rand(0.6, 1.3)), init_float(3, rand(1.2, 2.8)), init_float(7, lit(1.0)),
         burst_velocity(140, 400, (0, 0, 70)), speed_scale()],
        [move((0, 0, -300), 0.035), radius_curve(1.0, 0.2), *fades(0.0, 0.45), flicker(5, 6, 14), TINT, DECAY],
        [trails(BEAM, 3.2, 2.0, 26.0), sprites(T('reaper_mote'), ADD, radius=R(1.4), overbright=2.2, alpha=0.7)])


def skull_blast():
    # fire ball where the skull was
    return system(
        48,
        [instant(18, D(BURST_AT))],
        [from_parent(0.0), offset([-6, -6, -6], [6, 6, 6]), *life(rand(0.45, 0.8)), init_float(3, rand(16, 26)),
         init_float(7, rand(0.7, 1.0)), *roll(0, 6.283, 1.2),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 3},
         burst_velocity(40, 120, (0, 0, 30)), speed_scale()],
        [move((0, 0, 40), 0.06), SPIN, radius_curve(0.6, 1.7, bias=0.3), *fades(0.05, 0.55), TINT, DECAY],
        [fire_sprites(0.9, 3.4)])


def skull_flash():
    # flash + a ghost of the laughing skull blown outward
    return system(
        2,
        [one(D(BURST_AT + 0.02))],
        [from_parent(0.0), *life(0.42), init_float(3, lit(SKULL_R)), init_float(7, lit(1.0))],
        [radius_curve(1.2, 2.6, 0.0, 1.0, 0.3), *fades(0.0, 0.75), TINT, DECAY],
        [sprites(GLOW, ADD, radius=R(4.0), overbright=3.0, alpha=0.8),
         sprites(T('skull_laugh'), ADD, overbright=2.2, alpha=0.6, **anim_fps(12))])


def skull_burst_smoke():
    return system(
        32,
        [instant(10, D(BURST_AT + 0.04))],
        [from_parent(0.0), offset([-8, -8, -6], [8, 8, 10]), *life(rand(0.9, 1.3)), init_float(3, rand(14, 22)),
         init_float(7, rand(0.3, 0.5)), *roll(0, 6.283, 0.6), color((24, 21, 19)),
         burst_velocity(25, 70, (0, 0, 18)), speed_scale()],
        [move((0, 0, 8), 0.05), SPIN, radius_curve(0.6, 2.4, bias=0.35), *fades(0.12, 0.6), DECAY],
        [dark_smoke(0.7)])


def skull_erupt():
    # flames bursting out of the body as the skull tears free
    return system(
        48,
        [instant(16)],
        [*ring(0, 16, 0, 16), *life(rand(0.4, 0.75)), init_float(3, rand(12, 20)), init_float(7, rand(0.7, 1.0)),
         *roll(-0.5, 0.5, 1.0), {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 3},
         velocity([-30, -30, 70], [30, 30, 170]), speed_scale()],
        [move((0, 0, 40), 0.06), SPIN, radius_curve(0.7, 1.3, bias=0.4), *fades(0.06, 0.55), TINT, DECAY],
        [fire_sprites(0.9, 3.2)])


def skull_erupt_sparks():
    return system(
        96,
        [instant(34)],
        [*ring(0, 10, 4, 18), *life(rand(0.4, 0.9)), init_float(3, rand(0.9, 2.0)), init_float(7, lit(1.0)),
         velocity([-90, -90, 120], [90, 90, 320]), speed_scale()],
        [move((0, 0, -480), 0.03), radius_curve(1.0, 0.3), *fades(0.0, 0.4), TINT, DECAY],
        [trails(BEAM, 3.0, 2.0, 18.0)])


def skull_ring():
    return system(
        2,
        [one()],
        [at(2.0), *life(0.6), init_float(3, lit(70)), init_float(7, lit(1.0)), *roll(0, 6.283, 1.5)],
        [SPIN, radius_curve(0.12, 1.0, 0.0, 1.0, 0.3), *fades(0.0, 0.6), TINT, DECAY],
        [sprites(T('skull_ring'), ADD, overbright=3.0, **FLAT)])


def skull_scorch():
    return system(
        2,
        [one()],
        [at(1.0), *life(2.8), init_float(3, lit(46)), init_float(7, lit(0.8)), *roll(0, 6.283), color((0, 0, 0))],
        [radius_curve(0.3, 1.0, 0.0, 0.15, 0.7), *fades(0.05, 0.35), DECAY],
        [sprites(T('reaper_pool'), ALPHA, **FLAT)])


# =========================================================================== tables
def timed(names, times):
    """One mks entry carrying per-frame display times (see module docstring)."""
    lines = [f'{names[0]} {times[0]:.3f}'] + [f'frame {n} {t:.3f}' for n, t in zip(names[1:-1], times[1:-1])]
    return lines and ['\n'.join(lines) + f'\nframe {names[-1]}']


def sheet_reaper(d):
    return timed(AR.reaper_frames(d), [p[4] for p in AR.REAPER_POSES])


def sheet_tendril(d):
    return timed(AR.tendril_frames(d), [p[4] for p in AR.TENDRIL_POSES])


def sheet_tendril_m(d):
    return timed(AR.tendril_frames_m(d), [p[4] for p in AR.TENDRIL_POSES])


SYSTEMS = {
    rname('scythe'): reaper_root,
    rname('pool'): reaper_pool,
    rname('cracks'): reaper_cracks,
    rname('mist'): reaper_mist,
    rname('shroud'): reaper_shroud,
    rname('motes'): reaper_motes,
    rname('slash'): reaper_slash,
    rname('sparks'): reaper_sparks,
    rname('soul'): reaper_soul,
    rname('soul_smoke'): reaper_soul_smoke,
    rname('soul_shards'): reaper_soul_shards,
    rname('tendrils'): lambda: reaper_tendrils(False),
    rname('tendrils_m'): lambda: reaper_tendrils(True),
    rname('vortex'): reaper_vortex,
    rname('skull'): skull_root,
    rname('skull_fire'): skull_fire,
    rname('skull_embers'): skull_embers,
    rname('skull_smoke'): skull_smoke,
    rname('skull_burst'): skull_burst,
    rname('skull_blast'): skull_blast,
    rname('skull_flash'): skull_flash,
    rname('skull_burst_smoke'): skull_burst_smoke,
    rname('skull_erupt'): skull_erupt,
    rname('skull_erupt_sparks'): skull_erupt_sparks,
    rname('skull_ring'): skull_ring,
    rname('skull_scorch'): skull_scorch,
}

TEXTURES = {
    'reaper_eyes': (lambda p: AR.draw_reaper_eyes(p), 128),
    'reaper_slash': (lambda p: AR.draw_slash(p), 256),
    'reaper_pool': (lambda p: AR.draw_pool(p), 128),
    'reaper_cracks': (lambda p: AR.draw_cracks(p), 256),
    'reaper_smoke': (lambda p: AR.draw_smoke(p), 128),
    'reaper_mote': (lambda p: AR.draw_mote(p), 64),
    'skull_eyes': (lambda p: AS.draw_skull_eyes(p), 128),
    'skull_ring': (lambda p: AS.draw_fire_ring(p), 128),
}

SHEETS = {
    'reaper_body': (sheet_reaper, 1024, AR.REAPER_POSES[-1][4]),
    'reaper_soul': (AR.soul_frames, 512, 0.09),
    'reaper_tendril': (sheet_tendril, 512, AR.TENDRIL_POSES[-1][4]),
    'reaper_tendril_m': (sheet_tendril_m, 512, AR.TENDRIL_POSES[-1][4]),
    'skull_laugh': (AS.skull_frames, 512, 0.08),
    'skull_crown': (AS.crown_frames, 512, 0.06),
}

ROOTS = {'reaper': rname('scythe'), 'flaming skull': rname('skull')}


def _fmax(v):
    """Upper bound of a float input at duration = speed = size = density = 1."""
    t = v.get('m_nType')
    if t == 'PF_TYPE_LITERAL':
        return v['m_flLiteralValue']
    if t == 'PF_TYPE_RANDOM_UNIFORM':
        return v['m_flRandomMax']
    if t == 'PF_TYPE_CONTROL_POINT_COMPONENT':
        return v.get('m_flMultFactor', 1.0)
    return 0.0


def end_time(name, systems=None):
    """Seconds (duration 1.0) until the last particle of `name` and its children dies."""
    d = (systems or SYSTEMS)[name]()
    life_max = max([_fmax(i['m_InputValue']) for i in d['m_Initializers']
                    if i['_class'] == 'C_INIT_InitFloat' and i['m_nOutputField'] == 1 and 'm_nSetMethod' not in i] or [0])
    emit_end = 0.0
    for e in d['m_Emitters']:
        start = _fmax(e['m_flStartTime']) if 'm_flStartTime' in e else 0.0
        dur = _fmax(e['m_flEmissionDuration']) if 'm_flEmissionDuration' in e else 0.0
        emit_end = max(emit_end, start + dur)
    end = emit_end + life_max
    for c in d.get('m_Children', []):
        cname = str(c['m_ChildRef']).split('/')[-1][:-5]
        end = max(end, end_time(cname, systems))
    return end


if __name__ == '__main__':
    pfx.run(GROUP, __file__, SYSTEMS, TEXTURES, SHEETS)
    for menu, root in ROOTS.items():
        print(f'[{GROUP}] {menu}: root {root}, authored length {end_time(root):.2f} s at duration 1.0')
