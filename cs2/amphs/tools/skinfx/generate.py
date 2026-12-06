"""Author the skin particle effects (Skins > skin editor > particle fx).

Every style exists in two spawn modes (file skinfx_<style>_<mode>.vpcf):
  blade  - knives: born on CP6..CP29 = the blade OUTLINE (24 points, in order) measured offline
           (tools/skinfx/blade_points.py). Everything stays glued to the blade.
  muzzle - guns: born around CP1 = the muzzle (tools/skinfx/muzzle_points.py); fire, smoke and
           sparks are released into the air ("3D fire with physics").

The HUD weapon entity sits at the eye (the weapon is drawn by bones merged into the arms), so
features::changer::skin_effects places the CPs itself every frame from the weapon's bones:
  CP0 = anchor (blade bone / root bone transform; C_OP_PositionLock rides it)
  CP1 = muzzle (muzzle mode)
  CP2 = RGB color 0..255
  CP3.x = density multiplier, CP4.x = size multiplier. ALWAYS set: unset CP reads 0.
  CP6..CP29 = blade outline in order, pushed out of the edge; CP30..CP53 = points over the blade
All systems are view model effects (drawn with the viewmodel FOV, like muzzle flashes).
Sizes are in viewmodel units: a knife blade is ~6-8 units long.
Only stock pak01 textures are referenced. STYLES order is persisted: append, never reorder.
A style may return (parent, [children]) (with_children): the children are written as
skinfx_<style>_<mode>_c<N>.vpcf, referenced by the parent's m_Children, embedded too (embed.py
writes skinfx::k_entries, scanned by resources/particles/embedded.hpp) and read the parent's CPs.
Dynamic inputs (age_curve / looped / noise / notched / distance_init / gradient_color) are all
constructs Valve's own vpcfs use; after compiling, every authored field was checked to survive by
decompiling the vpcf_c (night/REPORT_styles.md).
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'worldfx'))
import kv3  # noqa: E402

HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource

LIFETIME, RADIUS, ROLL, ROLL_SPEED, COLOR, ALPHA = 1, 3, 4, 5, 6, 7
BLADE_FIRST_CP, BLADE_POINTS = 6, 24  # outline CP6..29
FILL_FIRST_CP = BLADE_FIRST_CP + BLADE_POINTS  # fill CP30..53
MODES = ('blade', 'muzzle')


def lit(value):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(value)}


def cp_mult(cp, base):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp, 'm_nVectorComponent': 0,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(base)}


def rand(field, low, high):
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field,
            'm_InputValue': {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(low), 'm_flRandomMax': float(high)}}


def vec(values):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(v) for v in values]}


def velocity(low, high):
    return {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(low),
            'm_LocalCoordinateSystemSpeedMax': vec(high)}


def jitter(amount):
    return {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': vec([-amount] * 3), 'm_OffsetMax': vec([amount] * 3)}


def movement(gravity=(0, 0, 0), drag=0.0):
    return {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(gravity), 'm_fDrag': lit(drag)}


def shrink(start, end):
    return {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': float(start), 'm_flEndScale': float(end)}


def sprites(texture, overbright, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD', fit_lifetime=False, alpha=None, radius=1.0,
            color_scale=None):
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': cp_mult(4, radius)}
    if fit_lifetime:
        r['m_nAnimationType'] = 'ANIMATION_TYPE_FIT_LIFETIME'
        r['m_flAnimationRate'] = 1.0
    if alpha is not None:
        r['m_flAlphaScale'] = alpha if isinstance(alpha, dict) else lit(alpha)
    if color_scale is not None:
        r['m_vecColorScale'] = vec(color_scale)
    return r


def trails(texture, overbright, length):
    return {'_class': 'C_OP_RenderTrails',
            'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
            'm_nOutputBlendMode': 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
            'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
            'm_flOverbrightFactor': lit(overbright),
            'm_flRadiusScale': cp_mult(4, 1.0),
            'm_flMaxLength': float(length), 'm_flLengthFadeInTime': 0.05}


def rope(texture, radius, overbright, vworld, vscroll, bloom_only=False, alpha=None,
         blend='PARTICLE_OUTPUT_BLEND_MODE_ADD', color_scale=None):
    """alpha: number or a float input (age_curve...); color_scale: RGB multiplier of the particle
    color for this renderer only (void: the same particles drawn as dark smoke and bright rim)."""
    r = {'_class': 'C_OP_RenderRopes',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_nMinTesselation': 3, 'm_nMaxTesselation': 6,
         'm_flTextureVWorldSize': lit(vworld), 'm_flTextureVScrollRate': lit(vscroll),
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': cp_mult(4, radius)}
    if bloom_only:
        r['m_bOnlyRenderInEffectsBloomPass'] = True
    if alpha is not None:
        r['m_flAlphaScale'] = alpha if isinstance(alpha, dict) else lit(alpha)
    if color_scale is not None:
        r['m_vecColorScale'] = vec(color_scale)
    return r


def lock(ride_cp, release):
    # Valve's first person weapon fx: locked to the weapon; with release=(start, end) the
    # lock fades out over the particle's age, so it is born on the weapon and then flies
    # on its own (trails when the weapon moves = the "physics" look).
    op = {'_class': 'C_OP_PositionLock', 'm_bLockRot': True,
          'm_TransformInput': {'m_nType': 'PT_TYPE_CONTROL_POINT', 'm_nControlPoint': ride_cp}}
    if release:
        op.update({'m_flStartTime_min': release[0], 'm_flStartTime_max': release[0] * 1.5,
                   'm_flEndTime_min': release[1], 'm_flEndTime_max': release[1] * 1.3})
    return op


def turbulence(amount, scale=0.35):
    return {'_class': 'C_OP_TurbulenceForce', 'm_flNoiseCoordScale0': scale, 'm_flNoiseCoordScale1': scale * 3,
            'm_vecNoiseAmount0': [amount, amount, amount * 1.5], 'm_vecNoiseAmount1': [amount * .4] * 3}


def color_ops():
    return {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 2, 'm_nFieldOutput': COLOR,
            'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}


def spawn(mode, spread, fill=False):
    """Position initializers + the CP the particles ride along with. fill=True also uses the
    points spread over the blade (the whole blade lights up), not only the outline."""
    if mode == 'blade':
        last = FILL_FIRST_CP + BLADE_POINTS - 1 if fill else BLADE_FIRST_CP + BLADE_POINTS - 1
        return [{'_class': 'C_INIT_CreateFromCPs', 'm_nIncrement': 1,
                 'm_nMinCP': BLADE_FIRST_CP, 'm_nMaxCP': last},
                jitter(spread)], 0
    return [{'_class': 'C_INIT_CreateFromCPs', 'm_nIncrement': 1, 'm_nMinCP': 1, 'm_nMaxCP': 1},
            jitter(spread * 1.5)], 1


def system(mode, cap, rate, life, radius, renderers, initializers=(), operators=(), alpha=(1.0, 1.0),
           fade_in=0.05, fade_out=0.35, spin=0.0, spread=0.3, release=None, turb=0.0, muzzle_grow=1.0, fill=False,
           color=True):
    scale = {'blade': 1.0, 'muzzle': 0.6}[mode]
    if mode == 'muzzle':
        radius = (radius[0] * muzzle_grow, radius[1] * muzzle_grow)
        life = (life[0] * muzzle_grow ** .5, life[1] * muzzle_grow ** .5)
    else:
        release, turb = None, 0.0  # knives: everything stays glued to the blade
    position, ride_cp = spawn(mode, spread, fill)
    data = {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': int(cap),
        'm_nViewModelEffect': 'INHERITABLE_BOOL_TRUE',
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp_mult(3, rate * scale)}],
        'm_Initializers': [
            *position,
            rand(LIFETIME, *life), rand(RADIUS, *radius), rand(ALPHA, *alpha),
            rand(ROLL, 0, 360), rand(ROLL_SPEED, -spin, spin),
            *initializers],
        'm_Operators': [
            # ride along with the weapon (same operator Valve's first person weapon fx use;
            # C_OP_MovementRigidAttachToCP made everything vanish in game)
            lock(ride_cp, release),
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': fade_in},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': fade_out},
            *([color_ops()] if color else []),
            {'_class': 'C_OP_SpinUpdate'},
            *operators,
            {'_class': 'C_OP_Decay'}],
        'm_Renderers': list(renderers),
    }
    if turb:
        data['m_ForceGenerators'] = [turbulence(turb)]
    return data


# ---- dynamic inputs (all used by Valve's own vpcfs; see REPORT_styles.md) -------------------------
SCRATCH_FLOAT = 18  # PARTICLE_ATTRIBUTE_SCRATCH_FLOAT
AGE = 'PF_TYPE_COLLECTION_AGE'  # seconds since the effect was created


def age_curve(points, source=AGE):
    """Looped curve over time: points = [(t, value), ...], first and last value equal so the loop
    is seamless; the period is the last t. In/out remap is the identity of the curve domain, so the
    result is the same whether the engine wraps the input on [Input0, Input1] or on the domain."""
    xs = [float(p[0]) for p in points]
    ys = [float(p[1]) for p in points]
    slopes = []
    for i in range(len(points)):
        if i == 0 or i == len(points) - 1:
            slopes.append(0.0)
        else:
            slopes.append((ys[i + 1] - ys[i - 1]) / (xs[i + 1] - xs[i - 1]))
    return {'m_nType': source, 'm_nMapType': 'PF_MAP_TYPE_CURVE', 'm_nInputMode': 'PF_INPUT_MODE_LOOPED',
            'm_flInput0': xs[0], 'm_flInput1': xs[-1], 'm_flOutput0': xs[0], 'm_flOutput1': xs[-1],
            'm_Curve': {
                'm_spline': [{'x': x, 'y': y, 'm_flSlopeIncoming': s, 'm_flSlopeOutgoing': s}
                             for x, y, s in zip(xs, ys, slopes)],
                'm_tangents': [{'m_nIncomingTangent': 'CURVE_TANGENT_SPLINE', 'm_nOutgoingTangent': 'CURVE_TANGENT_SPLINE'}
                               for _ in xs],
                'm_vDomainMins': [xs[0], min(ys)], 'm_vDomainMaxs': [xs[-1], max(ys)]}}


def looped(period, out0, out1, source=AGE, attribute=None):
    """Saw tooth: source in [0, period] -> [out0, out1], wrapping (Valve scrolls rope textures so)."""
    r = {'m_nType': source, 'm_nMapType': 'PF_MAP_TYPE_REMAP', 'm_nInputMode': 'PF_INPUT_MODE_LOOPED',
         'm_flInput0': 0.0, 'm_flInput1': float(period), 'm_flOutput0': float(out0), 'm_flOutput1': float(out1)}
    if attribute is not None:
        r['m_nScalarAttribute'] = attribute
    return r


def noise(low, high, scale, rate, octaves=1):
    """Coherent noise sampled at the particle position, scrolling with time (rate = units/s):
    neighbouring points share brightness, so flicker crawls along the edge instead of strobing."""
    return {'m_nType': 'PF_TYPE_PARTICLE_NOISE', 'm_flNoiseOutputMin': float(low), 'm_flNoiseOutputMax': float(high),
            'm_flNoiseScale': float(scale), 'm_vecNoiseOffsetRate': [float(rate), float(rate) * .7, float(rate) * 1.3],
            'm_nNoiseOctaves': int(octaves)}


def notched(inside_low, inside_high, outside=0.0, inside=1.0):
    """Random 0..1 per particle -> `inside` within [low, high], else `outside` (on/off segments)."""
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': 0.0, 'm_flRandomMax': 1.0,
            'm_nMapType': 'PF_MAP_TYPE_NOTCHED', 'm_flNotchedRangeMin': float(inside_low),
            'm_flNotchedRangeMax': float(inside_high), 'm_flNotchedOutputOutside': float(outside),
            'm_flNotchedOutputInside': float(inside)}


def init_float(field, value, method=None):
    op = {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field, 'm_InputValue': value}
    if method:
        op['m_nSetMethod'] = method
    return op


def set_float(field, value, method=None):
    op = {'_class': 'C_OP_SetFloat', 'm_nOutputField': field, 'm_InputValue': value}
    if method:
        op['m_nSetMethod'] = method
    return op


def distance_init(field, in_min, in_max, out_min, out_max, method=None):
    """Distance from CP0 (= origin of the blade's bone: the grip / blade pivot on every knife) mapped
    to a field at birth. Inputs may be dynamic (time), which is how scan sweeps the blade."""
    as_input = lambda v: v if isinstance(v, dict) else lit(v)
    op = {'_class': 'C_INIT_DistanceToCPInit', 'm_nFieldOutput': field,
          'm_flInputMin': as_input(in_min), 'm_flInputMax': as_input(in_max),
          'm_flOutputMin': as_input(out_min), 'm_flOutputMax': as_input(out_max)}
    if method:
        op['m_nSetMethod'] = method
    return op


def gradient_color(stops, interp):
    """Particle color from a gradient [(position, (r, g, b)), ...] indexed by a float input."""
    return {'_class': 'C_INIT_InitVec', 'm_nOutputField': COLOR,
            'm_InputValue': {'m_nType': 'PVEC_TYPE_FLOAT_INTERP_GRADIENT', 'm_FloatInterp': interp,
                             'm_flInterpInput0': 0.0, 'm_flInterpInput1': 1.0,
                             'm_Gradient': {'m_Stops': [{'m_flPosition': float(p), 'm_Color': [int(c[0]), int(c[1]), int(c[2]), 255]}
                                                        for p, c in stops]}}}


RAINBOW = [(0.0, (255, 40, 40)), (1 / 6, (255, 220, 30)), (2 / 6, (40, 255, 60)), (3 / 6, (30, 230, 255)),
           (4 / 6, (50, 70, 255)), (5 / 6, (235, 40, 255)), (1.0, (255, 40, 40))]


def strip(cap, rate, life, radius, renderers, initializers=(), operators=(), color=True, cps='outline'):
    """Knife blade strip: very short-lived particles born on the blade CPs IN ORDER and rebuilt every
    frame (same recipe as aura: a rope through consecutive particles runs along the outline and the
    CP29 -> CP6 step closes the loop). cps='all' = outline + fill points (sprite styles only: a rope
    through them would zig-zag across the blade)."""
    last = BLADE_FIRST_CP + BLADE_POINTS - 1 if cps == 'outline' else FILL_FIRST_CP + BLADE_POINTS - 1
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': int(cap),
        'm_nViewModelEffect': 'INHERITABLE_BOOL_TRUE',
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp_mult(3, rate)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateFromCPs', 'm_nIncrement': 1, 'm_nMinCP': BLADE_FIRST_CP, 'm_nMaxCP': last},
            rand(LIFETIME, life, life), rand(RADIUS, radius, radius), rand(ALPHA, 1, 1),
            *initializers],
        'm_Operators': [
            lock(0, None),
            *([color_ops()] if color else []),
            *operators,
            {'_class': 'C_OP_Decay'}],
        'm_Renderers': list(renderers),
    }


def with_children(parent, *children):
    """Parent + child systems (skinfx_<style>_<mode>_c<N>.vpcf, embedded too). Children read the
    parent's control points. The parent alone must already look right (it is the main layer)."""
    return parent, list(children)


# ---- new styles (8+) --------------------------------------------------------------------------------
GLOW05 = 'materials/particle/particle_glow_05.vtex'
GLOW01 = 'materials/particle/particle_glow_01.vtex'
HOTWHITE = 'materials/particle/beam_hotwhite.vtex'  # very thin bright center (8% of the width)
TASER = 'materials/particle/beam_taser.vtex'  # solid bright center (20% of the width)
ENERGY = 'materials/particle/beam_energy_01.vtex'
FIRE_DESAT = 'materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex'
WISP = 'materials/particle/smoke_wisp_breakup_01/smoke_wisp_breakup_01.vtex'


def plasma(mode):
    """Solid plasma edge: a THICK white-hot core with a colored plasma halo whose texture flows
    along the edge, brightness flickering (coherent noise per point + a jittery global curve).
    skin_effects forces the glow layer on (whole blade lit underneath), like aura."""
    flicker = age_curve([(0, .62), (.07, .9), (.13, .55), (.21, .82), (.3, .68), (.38, 1.0), (.47, .6), (.55, .62)])
    if mode == 'muzzle':
        return system(mode, 64, 320, (.05, .1), (.45, .9), [
            sprites(GLOW05, 5.0, alpha=flicker),
            sprites(GLOW01, 2.0, alpha=.22, radius=.7)],
            [init_float(ALPHA, noise(.45, 1, .6, 25))],
            alpha=(.6, 1.0), fade_in=.01, fade_out=.5, spread=.25)
    return strip(220, 2400, .04, .6, [
        rope(TASER, .7, 4.0, 40, 0, alpha=.9),
        rope('materials/particle/beam_lightrays_01.vtex', .9, 3.5, 3, -14, alpha=flicker),
        rope(ENERGY, 2.6, 1.5, 30, 20, bloom_only=True, alpha=.35)],
        [init_float(ALPHA, noise(.45, 1, .45, 22))])


def lightning(mode):
    """Crackling lightning edge (video effects 3/4): jagged bolt texture on a rope whose points are
    re-jittered every frame; ~30% of the points go dark, so the edge breaks into separate arcs that
    jump around. Overlapping loops (50 ms life) = several bolts at once."""
    if mode == 'muzzle':
        return system(mode, 48, 85, (.04, .08), (.5, .9), [
            sprites('materials/particle/electrical/electrical_arc03.vtex', 5.0),
            sprites(GLOW05, 3.0, alpha=.4, radius=.6)],
            alpha=(.7, 1.0), fade_in=.0, fade_out=.3, spin=0, spread=.3)
    return strip(260, 3200, .05, .55, [
        rope('materials/particle/beam_crack_01.vtex', .75, 6.0, 2.5, 0, alpha=1.0),
        rope(HOTWHITE, .12, 4.0, 40, 0, alpha=.7),
        rope(ENERGY, 1.8, 1.5, 30, 30, bloom_only=True, alpha=.3)],
        [jitter(.16), init_float(ALPHA, notched(.3, 1.0))])


def neon(mode):
    """Neon tube: a fine steady double line (white core + tight colored halo) hugging the outline,
    no flicker, no scroll. Cleaner/thinner than aura and without the lit blade underneath."""
    if mode == 'muzzle':
        return system(mode, 48, 260, (.06, .1), (.35, .55), [
            sprites(GLOW05, 3.0)], alpha=(.8, 1.0), fade_in=.0, fade_out=.4, spread=.08)
    return strip(170, 2400, .035, .5, [
        rope(TASER, .16, 3.0, 40, 0, alpha=.95),
        rope(HOTWHITE, .6, 2.2, 40, 0, alpha=.45),
        rope(HOTWHITE, 1.3, 1.5, 40, 0, bloom_only=True, alpha=.25)])


def pulse(mode):
    """Breathing aura: the outline line and a soft inner glow swell and fade on a 1.4 s cycle
    (radius scaled per particle, alpha by the renderers, both driven by the effect's age)."""
    breathe = age_curve([(0, .3), (.7, 1.0), (1.4, .3)])
    swell = set_float(RADIUS, age_curve([(0, .6), (.7, 1.25), (1.4, .6)]), 'PARTICLE_SET_SCALE_INITIAL_VALUE')
    if mode == 'muzzle':
        return system(mode, 64, 300, (.06, .12), (.5, .9), [
            sprites(GLOW05, 4.0, alpha=breathe)], [], [swell],
            alpha=(.6, .9), fade_in=.02, fade_out=.6, spread=.25)
    return strip(170, 2400, .035, .55, [
        rope(HOTWHITE, .16, 3.0, 40, 0, alpha=.6),
        rope(ENERGY, .9, 2.5, 30, -20, alpha=breathe),
        rope(ENERGY, 2.2, 1.5, 30, 25, bloom_only=True, alpha=breathe),
        sprites(GLOW01, 1.5, alpha=age_curve([(0, .02), (.7, .07), (1.4, .02)]), radius=1.6)],
        operators=[swell])


def scan(mode):
    """Scanner: a bright band sweeps from the grip to the tip in a loop (1.5 s) over the whole blade
    (outline + fill points), the rest of the blade stays faintly lit. The band = distance from CP0
    (origin of the blade's bone) compared against a radius that grows with the effect's age."""
    period, start, end, width, floor = 1.5, -2.0, 13.0, 1.5, .1
    ring = lambda offset: looped(period, start + offset, end + offset)
    band = [distance_init(ALPHA, ring(-width), ring(0), floor, 1.0),
            distance_init(ALPHA, ring(0), ring(width), 1.0, floor, 'PARTICLE_SET_SCALE_CURRENT_VALUE')]
    if mode == 'muzzle':
        sweep = age_curve([(0, .15), (.15, 1.0), (.5, .15), (.75, .15)])
        return system(mode, 64, 300, (.05, .1), (.45, .8), [
            sprites(GLOW05, 4.5, alpha=sweep)], alpha=(.7, 1.0), fade_in=.0, fade_out=.5, spread=.25)
    return strip(220, 2600, .05, .7, [
        sprites(GLOW01, 3.0, alpha=.5),
        sprites(GLOW05, 5.0, alpha=.6, radius=2.0)],
        band, cps='all')


def embers(mode):
    """Glowing embers peeling off the edge and floating up (short drift, they fade within ~1.5 u
    of the blade; locked to the knife so they never fly across the screen). Guns: released from
    the barrel with turbulence."""
    return system(mode, 90, 55, (.5, .9), (.06, .12), [
        sprites(GLOW05, 7.0, radius=3.5),
        trails('materials/particle/sparks/sparks.vtex', 4.0, .45)],
        [velocity((-.6, -.6, 1.0), (.6, .6, 3.2)), init_float(ALPHA, noise(.4, 1, .8, 3))],
        [movement((0, 0, 1.5), .4), shrink(1.0, .3)],
        alpha=(.6, 1.0), fade_in=.05, fade_out=.5, spread=.05,
        release=(.02, .12), turb=10, muzzle_grow=1.5)


def frost(mode):
    """Frost: thin icy crackled rim (parent) + cold mist sinking off the blade + twinkling ice
    crystals (children). Pick a light blue/white color."""
    mist = system(mode, 64, 70, (.5, .9), (.45, .8), [
        sprites(WISP, 1.5, alpha=.6)],
        [velocity((-.2, -.2, -.8), (.2, .2, -.2))],
        [shrink(.7, 1.5)],
        alpha=(.1, .2), fade_in=.2, fade_out=.6, spin=20, spread=.1, fill=True,
        release=(.05, .3), turb=4, muzzle_grow=1.6)
    crystals = system(mode, 48, 60, (.2, .45), (.2, .4), [
        sprites('materials/particle/particle_flares/particle_flare_007b.vtex', 6.0),
        sprites(GLOW05, 3.0, alpha=.4, radius=1.5)],
        [], [shrink(1.0, .1)],
        alpha=(.8, 1.0), fade_in=.05, fade_out=.5, spin=120, spread=.05, fill=True)
    if mode == 'muzzle':
        return with_children(mist, crystals)
    rim = strip(170, 2400, .035, .5, [
        rope(HOTWHITE, .1, 3.0, 40, 0, alpha=.85),
        rope('materials/particle/beam_crack_09.vtex', .55, 3.0, 3, 0, alpha=.35),
        rope(HOTWHITE, 1.0, 1.5, 40, 0, bloom_only=True, alpha=.25)])
    return with_children(rim, mist, crystals)


def void(mode):
    """Void: the blade wrapped in dark smoke with a bright colored rim (same particles drawn as
    dark alpha-blended smoke ropes first and an additive rim on top) + dark wisps rising (child)."""
    dark = (.05, .05, .05)
    wisps = system(mode, 64, 45, (.6, 1.0), (.5, .9), [
        sprites(WISP, 1.0, blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', alpha=.8, color_scale=(.04, .04, .04))],
        [velocity((-.3, -.3, .3), (.3, .3, .8))],
        [movement((0, 0, .5), .5), shrink(.6, 1.6)],
        alpha=(.3, .5), fade_in=.2, fade_out=.6, spin=25, spread=.12, fill=True,
        release=(.05, .3), turb=6, muzzle_grow=1.6)
    if mode == 'muzzle':
        core = system(mode, 48, 220, (.06, .1), (.3, .5), [
            sprites(GLOW05, 4.0)], alpha=(.7, 1.0), fade_in=.0, fade_out=.4, spread=.1)
        return with_children(core, wisps)
    rim = strip(200, 2400, .04, .55, [
        rope('materials/particle/beam_smoke_01.vtex', 2.0, 1.0, 5, 2, alpha=.85,
             blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', color_scale=dark),
        rope(HOTWHITE, .7, 1.0, 40, 0, alpha=.6, blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', color_scale=(.02, .02, .02)),
        rope(HOTWHITE, .1, 4.0, 40, 0, alpha=.9),
        rope(ENERGY, .4, 2.5, 30, -25, alpha=.35)])
    return with_children(rim, wisps)


def rainbow(mode):
    """Rainbow edge: hue along the blade (grip -> tip, ~1 full spectrum) walking over time; ignores
    the fx color. hue = distance from CP0 remapped into a scratch float whose range slides with the
    effect's age (looped every 100 s = exactly 80 hue cycles, so the wrap is seamless)."""
    if mode == 'muzzle':
        return system(mode, 64, 300, (.05, .1), (.45, .85), [
            sprites(GLOW05, 4.5)],
            [gradient_color(RAINBOW, looped(2.0, 0, 1))],
            alpha=(.6, 1.0), fade_in=.01, fade_out=.5, spread=.25, color=False)
    hue = [distance_init(SCRATCH_FLOAT, 0.0, 9.0, looped(100, 0, 80), looped(100, 1.1, 81.1)),
           gradient_color(RAINBOW, looped(1.0, 0, 1, source='PF_TYPE_PARTICLE_FLOAT', attribute=SCRATCH_FLOAT))]
    return strip(170, 2400, .035, .55, [
        rope(HOTWHITE, .16, 3.0, 40, 0, alpha=.7),
        rope(ENERGY, .85, 2.6, 30, -30, alpha=.45),
        rope(ENERGY, 2.0, 1.5, 30, 25, bloom_only=True, alpha=.3)],
        hue, color=False)


def inferno(mode):
    """Inferno edge: flame wisps crawling along the outline (scrolling flame rope + white-hot core)
    and fine flame tongues licking up from the edge (child). Guns: big turbulent flames."""
    licks = system(mode, 200, 260, (.14, .28), (.22, .45), [
        sprites(FIRE_DESAT, 5.0, fit_lifetime=True)],
        [velocity((-.4, -.4, 1.5), (.4, .4, 4.0))],
        [movement((0, 0, 6), .6), shrink(1.0, .3)],
        alpha=(.7, 1.0), fade_in=.02, fade_out=.4, spin=40, spread=.05,
        release=(.03, .15), turb=16, muzzle_grow=2.2)
    if mode == 'muzzle':
        return licks
    edge = strip(200, 2400, .04, .55, [
        rope('materials/particle/flames/beam_flame.vtex', 1.0, 3.0, 2.5, 14, alpha=.75),
        rope(HOTWHITE, .12, 3.5, 40, 0, alpha=.6),
        rope(ENERGY, 2.0, 1.5, 30, 20, bloom_only=True, alpha=.3)])
    return with_children(edge, licks)


def spikes(mode):
    """Serrated electric contour: a dense row of fine teeth on both sides of the edge crawling along
    it and flickering (symmetric jagged beam texture: a one-sided spike texture would point INTO the
    blade whenever the knife is seen from the other side) over a thin hot core. Unlike lightning:
    no jitter, no gaps - a continuous saw-tooth rim."""
    if mode == 'muzzle':
        return system(mode, 64, 60, (.12, .25), (.05, .1), [
            trails('materials/particle/sparks/sparks.vtex', 5.0, .8),
            sprites('materials/particle/electrical/electrical_arc02.vtex', 4.0, alpha=.6, radius=5.0)],
            [velocity((-6, -6, -2), (6, 6, 6))], [movement((0, 0, -20), .3)],
            fade_in=.0, fade_out=.3, spread=.1, release=(.0, .02), turb=4)
    return strip(220, 2600, .04, .55, [
        rope('materials/particle/beam_crack_02.vtex', .8, 5.0, 1.2, 40, alpha=.9),
        rope(HOTWHITE, .1, 4.0, 40, 0, alpha=.75),
        rope(ENERGY, 1.6, 1.5, 30, 30, bloom_only=True, alpha=.3)],
        [jitter(.04), init_float(ALPHA, noise(.25, 1, .7, 30))])


def aura(mode):
    """The reference video look: a continuous glowing line around the blade outline (hot white
    core + wide colored halo). skin_effects also turns the glow layer on with it, so the whole
    blade is lit underneath. The line is REBUILT every frame: very short-lived particles born
    on CP6..29 in order (consecutive particles = consecutive outline points, so the rope runs
    along the outline and the CP29 -> CP6 step closes the loop). Permanent particles drifted
    off the blade on fast moves (draw / inspect) and never came back."""
    if mode == 'muzzle':
        return system(mode, 48, 260, (.06, .12), (.5, .9), [
            sprites('materials/particle/particle_glow_05.vtex', 4.0)],
            alpha=(.5, .8), fade_in=.02, fade_out=.6, spread=.3)
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': 160,
        'm_nViewModelEffect': 'INHERITABLE_BOOL_TRUE',
        # ~one full outline per frame at 60-100 fps; CP3.x scales it like every style
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp_mult(3, 2400)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateFromCPs', 'm_nIncrement': 1,
             'm_nMinCP': BLADE_FIRST_CP, 'm_nMaxCP': BLADE_FIRST_CP + BLADE_POINTS - 1},
            rand(LIFETIME, .035, .035), rand(RADIUS, .55, .55), rand(ALPHA, 1, 1)],
        'm_Operators': [
            lock(0, None),
            color_ops(),
            {'_class': 'C_OP_Decay'}],
        'm_Renderers': [
            rope('materials/particle/beam_hotwhite.vtex', .16, 3.0, 40, 0, alpha=.5),
            rope('materials/particle/beam_energy_01.vtex', .8, 2.5, 30, -40, alpha=.35),
            rope('materials/particle/beam_energy_01.vtex', 2.0, 1.5, 30, 25, bloom_only=True, alpha=.3)],
    }


STYLES = [
    # 0 glow: dense, short-lived soft glow over the whole blade (outline + fill points).
    ('glow', lambda m: system(m, 160, 1100, (.06, .11), (.45, .8), [
        sprites('materials/particle/particle_glow_05.vtex', 4.0)],
        alpha=(.4, .7), fade_in=.02, fade_out=.6, spread=.12, fill=True)),
    # 1 flames: tinted fire licking off the blade edge; on guns it is released from the barrel and
    # rises with turbulence, trailing behind when the gun moves (desat texture takes the color).
    ('flames', lambda m: system(m, 128, 190, (.22, .4), (.4, .8), [
        sprites('materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex', 4.0, fit_lifetime=True)],
        [velocity((-.8, -.8, 2), (.8, .8, 6))],
        [movement((0, 0, 14), .8), shrink(1.0, .25)],
        alpha=(.7, 1.0), fade_in=.04, fade_out=.5, spin=60, spread=.12,
        release=(.04, .18), turb=18, muzzle_grow=1.8)),
    # 2 electric: short crackling arcs flickering over the blade (stay glued).
    ('electric', lambda m: system(m, 40, 70, (.04, .09), (.4, .85), [
        sprites('materials/particle/electrical/electrical_arc02.vtex', 4.0)],
        alpha=(.7, 1.0), fade_in=.0, fade_out=.3, spread=.15)),
    # 3 sparks: hot sparks thrown off the weapon, falling with gravity.
    ('sparks', lambda m: system(m, 64, 45, (.25, .55), (.05, .11), [
        trails('materials/particle/sparks/sparks.vtex', 4.0, 1.5)],
        [velocity((-8, -8, -1), (8, 8, 10))],
        [movement((0, 0, -35), .2)],
        fade_in=.0, fade_out=.4, spread=.1, release=(.0, .03), turb=6)),
    # 4 smoke: thin tinted wisps; on guns released from the barrel, drifting up with turbulence.
    ('smoke', lambda m: system(m, 64, 40, (.5, .9), (.4, .8), [
        sprites('materials/particle/smoke_wisp_breakup_01/smoke_wisp_breakup_01.vtex', 1.0,
                blend='PARTICLE_OUTPUT_BLEND_MODE_ALPHA', alpha=.5)],
        [velocity((-.4, -.4, 1), (.4, .4, 2.5))],
        [movement((0, 0, 3), .5), shrink(.6, 1.8)],
        alpha=(.3, .6), fade_in=.15, fade_out=.7, spin=25, spread=.15,
        release=(.05, .3), turb=8, muzzle_grow=1.6)),
    # 5 stars: sparse twinkling flares on the surface (stay glued).
    ('stars', lambda m: system(m, 32, 22, (.3, .6), (.25, .55), [
        sprites('materials/particle/particle_flares/particle_flare_007b.vtex', 3.0)],
        [velocity((-.3, -.3, 0), (.3, .3, .6))],
        [shrink(1.0, .2)],
        alpha=(.8, 1.0), fade_in=.12, fade_out=.5, spin=90, spread=.15)),
    # 6 aura: the reference video look (continuous glowing outline of the blade).
    ('aura', aura),
    # 7 rim: jagged white-hot flame rim hugging the blade OUTLINE only (reference photo: shadow
    # daggers with a serrated glowing edge just outside the blade). Many tiny, very short-lived
    # flame cards on the outline CPs, locked to the blade, color tinted.
    ('rim', lambda m: system(m, 220, 2600, (.05, .1), (.22, .42), [
        sprites('materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex', 6.0, fit_lifetime=True),
        sprites('materials/particle/particle_glow_05.vtex', 2.0, alpha=.35, radius=1.4)],
        alpha=(.8, 1.0), fade_in=.0, fade_out=.5, spin=200, spread=.06)),
    # 8..18 (2026-10-05 night): neon-blade looks of the reference videos, all glued to the blade CPs
    ('plasma', plasma),
    ('lightning', lightning),
    ('neon', neon),
    ('pulse', pulse),
    ('scan', scan),
    ('embers', embers),
    ('frost', frost),
    ('void', void),
    ('rainbow', rainbow),
    ('inferno', inferno),
    ('spikes', spikes),
]


# ---- knife trail (skin editor > knife trail, skin_effects.cpp "trail") ------------------------------
# A SEPARATE effect from the styles above (it runs together with any of them), own CP layout:
#   CP2 = RGB 0..255, CP3.x = emission gate 0..1 (C++: blade tip speed seen from the eye; 0 = still),
#   CP3.y = particle life in seconds (trail length), CP4.x = width (size x blade length / 9),
#   CP5 = EYE: bound PATTACH_ABSORIGIN_FOLLOW to the C_CS2HudModelWeapon, which sits at the eye.
#         Every trail particle rides it (C_OP_PositionLock): born on the blade, then kept still
#         relative to the camera, so the blade moves away from it = the trail. Riding the blade CP
#         (like the styles above) never leaves anything behind; riding nothing leaves the trail in
#         the world and it smears across the screen when the camera turns.
#   CP6..13 = blade center line guard -> tip (skin_effects_blade_spines.hpp), bound by the engine
#         like the outline (attachment + local offset), so they follow every knife animation.
# One rope per CP: a particle per frame (rate 1000/s capped at 1 per update) on that CP, so
# consecutive particles = consecutive blade positions and the rope runs along the blade's path.
TRAILS_EYE_CP, TRAIL_FIRST_CP, TRAIL_POINTS = 5, 6, 8
TRAIL_TIP_CP = TRAIL_FIRST_CP + TRAIL_POINTS - 1


def cp_component(cp, component, factor=1.0):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp, 'm_nVectorComponent': component,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(factor)}


def trail_rope(texture, radius, overbright, alpha, v_offset=None, bloom_only=False):
    """Rope for trails: V barely changes along the path (huge world size) and, with v_offset, sits
    on one row of the texture (0.5 of a round glow = soft falloff across the width, no banding)."""
    r = rope(texture, radius, overbright, 4000, 0, bloom_only=bloom_only, alpha=alpha)
    r['m_nMaxTesselation'] = 8
    if v_offset is not None:
        r['m_flTextureVOffset'] = lit(v_offset)
    return r


def trail_layer(cp, renderers, life=1.0, taper=0.2):
    """One rope following CP <cp> over the last CP3.y seconds, fading toward the tail."""
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': 256,
        'm_nViewModelEffect': 'INHERITABLE_BOOL_TRUE',
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp_mult(3, 1000), 'm_nLimitPerUpdate': 1}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateWithinSphereTransform', 'm_fRadiusMin': 0.0, 'm_fRadiusMax': 0.0,
             'm_TransformInput': {'m_nType': 'PT_TYPE_CONTROL_POINT', 'm_nControlPoint': cp}},
            init_float(LIFETIME, cp_component(3, 1, life)),
            rand(RADIUS, 1, 1), rand(ALPHA, 1, 1)],
        'm_Operators': [
            lock(TRAILS_EYE_CP, None),
            color_ops(),
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.95},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': 0.0, 'm_flEndTime': 1.0,
             'm_flStartScale': 1.0, 'm_flEndScale': float(taper)},
            # same life for every particle -> oldest dies first; keep the order or the rope scrambles
            {'_class': 'C_OP_Decay', 'm_bForcePreserveParticleOrder': True}],
        'm_Renderers': list(renderers),
    }


def trail_line():
    """Thin streak behind the blade tip: white-hot core + colored halo + bloom, tapered tail."""
    return trail_layer(TRAIL_TIP_CP, [
        trail_rope(HOTWHITE, .45, 3.0, .9),
        trail_rope(GLOW05, .9, 2.0, .45, v_offset=.5),
        trail_rope(GLOW05, 2.0, 1.2, .3, v_offset=.5, bloom_only=True)], taper=0.05)


def trail_slash():
    """The swept fan: one soft rope per center-line point, overlapping into a translucent sheet that
    gets denser toward the tip, plus a bright rim on the tip path (parent). Widths are in blade
    units (CP4.x scales by the knife): 8 points over ~0.88 of a 9 u blade = ~1.1 u apart."""
    rim = trail_layer(TRAIL_TIP_CP, [
        trail_rope(HOTWHITE, .5, 3.0, .85),
        trail_rope(GLOW05, 1.1, 2.0, .45, v_offset=.5),
        trail_rope(GLOW05, 2.2, 1.0, .25, v_offset=.5, bloom_only=True)], taper=0.15)
    fill = []
    for k in range(TRAIL_POINTS - 1):
        t = k / (TRAIL_POINTS - 2)  # 0 near the guard .. 1 just below the tip
        fill.append(trail_layer(TRAIL_FIRST_CP + k, [
            trail_rope(GLOW05, 1.0, 1.5, .08 + .22 * t * t, v_offset=.5)], life=.9, taper=.6))
    return with_children(rim, *fill)


# order is persisted (skin_effect "tr" = index + 1): append, never reorder
TRAILS = [
    ('line', trail_line),
    ('slash', trail_slash),
]


def build_effects():
    """(file name, data) for every compiled file: skinfx_<style>_<mode> in STYLES x MODES order (the
    C++ path table follows it), then each style's children skinfx_<style>_<mode>_c<N>; then the
    knife trails skinfx_trail_<name> (+ _c<N>)."""
    out = []
    for name, build in STYLES:
        for mode in MODES:
            data = build(mode)
            children = []
            if isinstance(data, tuple):
                data, children = data
                data['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/skinfx_{name}_{mode}_c{i}.vpcf')}
                                      for i in range(len(children))]
            out.append((f'{name}_{mode}', data))
            out.extend((f'{name}_{mode}_c{i}', child) for i, child in enumerate(children))
    for name, build in TRAILS:
        data = build()
        children = []
        if isinstance(data, tuple):
            data, children = data
            data['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/skinfx_trail_{name}_c{i}.vpcf')}
                                  for i in range(len(children))]
        out.append((f'trail_{name}', data))
        out.extend((f'trail_{name}_c{i}', child) for i, child in enumerate(children))
    return out


EFFECTS = build_effects()


def main():
    out = ROOT / 'content/particles/embedded'
    out.mkdir(parents=True, exist_ok=True)
    for name, data in EFFECTS:
        (out / f'skinfx_{name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
    print('Generated', len(EFFECTS), 'skin effects:', ', '.join(n for n, _ in EFFECTS))


if __name__ == '__main__':
    main()
