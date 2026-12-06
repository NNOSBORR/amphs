"""Rain with real ground impact: splash crown + bouncing droplets + ripple rings
where each drop dies, plus a low ground mist around the player.

Separate from tools/worldfx (own addon amphs_rainfx, own header
resources/particles/rainfx.hpp): worldfx.hpp stays byte-identical.

The parent is the same rain as worldfx/content/particles/embedded/rain_controlled.vpcf
(copied 1:1, only m_Children added) so every existing control keeps working:
  CP0 transform (origin + wind tilt), CP1 RGB 0..255, CP2 (quantity, sim rate, collision),
  CP3 gravity, CP4.x size.
New, read only by the children (they inherit the parent's control points):
  CP5 = (splash amount, ripple amount, mist amount), each 0..2; 0 = that layer off.

Impact recipe = Valve's particles/environment/water_drip_area_01 + water_drip_splash_01:
the child emits from KILLED parent particles (the rain's WorldTraceConstraint kills the
drop on contact), then PositionPlaceOnGround with a short trace and miss = kill, so drops
that expire in mid-air never splash.

Outputs (under content/):
  particles/embedded/rain_fx_v3.vpcf          parent (rain) + 4 children
  particles/embedded/rain_splash_v3.vpcf      crown splash (game water_splash sheet)
  particles/embedded/rain_droplets_v3.vpcf    droplets thrown up by the impact
  particles/embedded/rain_ripple_v3.vpcf      expanding ring lying on the ground
  particles/embedded/rain_mist_v3.vpcf        soft ground mist near the player
  materials/particles/amphs_rainfx/ripple.vtex (+ png)
  particles/embedded/rain_fx_v4.vpcf          v4 parent (in use since 2026-10-28, see "v4" below)
  particles/embedded/rain_{drip,ripple,mist}_v4.vpcf
"""
from pathlib import Path
import numpy as np
from PIL import Image
import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEX_DIR = 'materials/particles/amphs_rainfx'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
RAIN_SOURCE = ROOT / '../worldfx/content/particles/embedded/rain_controlled.vpcf'

# particle attributes
XYZ, LIFE, RADIUS, ROLL, ROLL_SPEED, COLOR, ALPHA, TRAIL_LENGTH = 0, 1, 3, 4, 5, 6, 7, 10
SCALE_INITIAL = 'PARTICLE_SET_SCALE_INITIAL_VALUE'

# Splashes far away are sub-pixel: only simulate them around the player (CP0).
IMPACT_RANGE = 1100.0


# ---------------------------------------------------------------- inputs
def lit(v):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(v)}


def rand(a, b):
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(a), 'm_flRandomMax': float(b)}


def cp(cp_index, comp, mult=1.0):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp_index,
            'm_nVectorComponent': comp, 'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}


def cp_remap(cp_index, comp, in0, in1, out0, out1):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp_index,
            'm_nVectorComponent': comp, 'm_nMapType': 'PF_MAP_TYPE_REMAP',
            'm_flInput0': float(in0), 'm_flInput1': float(in1),
            'm_flOutput0': float(out0), 'm_flOutput1': float(out1),
            'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}


def age_remap(out0, out1, in0=0.0, in1=1.0):
    return {'m_nType': 'PF_TYPE_PARTICLE_AGE_NORMALIZED', 'm_nMapType': 'PF_MAP_TYPE_REMAP',
            'm_flInput0': float(in0), 'm_flInput1': float(in1),
            'm_flOutput0': float(out0), 'm_flOutput1': float(out1),
            'm_nInputMode': 'PF_INPUT_MODE_CLAMPED'}


def vec(x, y, z):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(x), float(y), float(z)]}


# ---------------------------------------------------------------- functions
def init_float(field, value, method=None):
    d = {'_class': 'C_INIT_InitFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


def set_float(field, value, method=None):
    d = {'_class': 'C_OP_SetFloat', 'm_InputValue': value, 'm_nOutputField': field}
    if method:
        d['m_nSetMethod'] = method
    return d


SIM_RATE = {'_class': 'C_OP_SetSimulationRate', 'm_flSimulationScale': cp(2, 1)}
TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': COLOR,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}
NEAR_PLAYER = {'_class': 'C_INIT_DistanceCull', 'm_nControlPoint': 0, 'm_flDistance': lit(IMPACT_RANGE)}


def on_impact(count):
    """Emit `count` particles at every killed rain drop (Valve water_drip_splash recipe)."""
    return {'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': count,
            'm_flInitFromKilledParentParticles': 1.0,
            'm_nEventType': 'PARTICLE_EVENT_TYPE_MASK_KILLED',
            'm_nMaxEmittedPerFrame': 600}


def from_drop(lift, offset):
    """Start where the drop died; snap to the surface below it or die (mid-air expiry)."""
    return [{'_class': 'C_INIT_InitFromParentKilled', 'm_nAttributeToCopy': XYZ},
            NEAR_PLAYER,
            {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [0.0, 0.0, float(lift)],
             'm_OffsetMax': [0.0, 0.0, float(lift)]},
            {'_class': 'C_INIT_PositionPlaceOnGround', 'm_flOffset': lit(offset),
             'm_flMaxTraceLength': lit(lift + 22.0), 'm_CollisionGroupName': 'DEBRIS',
             'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC',
             'm_nTraceMissBehavior': 'PARTICLE_TRACE_MISS_BEHAVIOR_KILL'}]


# CP6 = player eye + EYE_LIFT straight up (weather.cpp, rain only). Impacts above eye level
# can never be seen on a real surface (the surface itself hides them from below), so the
# only ones that show are drops that died on INVISIBLE geometry -- player clips over
# walls, the sky ceiling -- and leave rings floating in the sky. Vertical-only distance
# to CP6 (m_vecDistanceScale z) = EYE_LIFT - height above eye: fades out 8..24 u above.
EYE_CP, EYE_LIFT = 6, 10000.0


def below_eye(field):
    return {'_class': 'C_INIT_DistanceToCPInit', 'm_nFieldOutput': field, 'm_nStartCP': EYE_CP,
            'm_flInputMin': lit(EYE_LIFT - 24.0), 'm_flInputMax': lit(EYE_LIFT - 8.0),
            'm_flOutputMin': lit(0.0), 'm_flOutputMax': lit(1.0),
            'm_nSetMethod': SCALE_INITIAL, 'm_bActiveRange': False,
            'm_vecDistanceScale': [0.0, 0.0, 1.0]}


HIDE_ABOVE_EYE = [below_eye(ALPHA), below_eye(RADIUS)]


def sprites(texture, blend, radius_scale, alpha_scale, **extra):
    d = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flRadiusScale': cp(4, 0, radius_scale),
         'm_flAlphaScale': alpha_scale,
         'm_flSelfIllumAmount': lit(0.2),
         'm_flDiffuseAmount': lit(0.9),
         'm_bSaturateColorPreAlphaBlend': False,
         'm_nFogType': 'PARTICLE_FOG_ENABLED'}
    d.update(extra)
    return d


def system(max_particles, emitters, initializers, operators, renderers):
    return {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
            'm_nMaxParticles': max_particles,
            'm_PreEmissionOperators': [SIM_RATE],
            'm_Emitters': emitters, 'm_Initializers': initializers,
            'm_Operators': operators, 'm_Renderers': renderers}


# ---------------------------------------------------------------- children
def rain_splash():
    """Small crown splash: the game's own animated water splash sheet, upright."""
    return system(
        5000,
        # any splash amount > 0 emits one crown per drop; the amount scales size/alpha
        [on_impact(cp_remap(5, 0, 0.0, 0.02, 0.0, 1.0))],
        [*from_drop(4.0, 0.3),
         init_float(LIFE, rand(0.22, 0.34)),
         init_float(RADIUS, rand(3.2, 6.0)),
         init_float(RADIUS, cp_remap(5, 0, 0.0, 2.0, 0.6, 1.6), SCALE_INITIAL),
         init_float(ROLL, rand(-12.0, 12.0)),
         init_float(ALPHA, rand(0.55, 0.85)),
         *HIDE_ABOVE_EYE],
        [{'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.6, 'm_flEndScale': 1.35, 'm_flBias': 0.7},
         {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.45},
         TINT],
        [sprites('materials/particle/water_splash/water_splash.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
                 1.0, cp_remap(5, 0, 0.0, 1.0, 0.0, 0.9),
                 m_nOrientationType='PARTICLE_ORIENTATION_SCREEN_Z_ALIGNED',
                 m_nAnimationType='ANIMATION_TYPE_FIT_LIFETIME', m_flAnimationRate=1.0,
                 m_flOverbrightFactor=lit(2.0),
                 m_nFeatheringMode='PARTICLE_DEPTH_FEATHERING_ON_OPTIONAL',
                 m_flFeatheringMaxDist=lit(2.0))])


def rain_droplets():
    """Tiny droplets thrown up and out by the impact, falling back under gravity."""
    return system(
        9000,
        # amount 1 -> 3 droplets per drop, 2 -> 6
        [on_impact(cp_remap(5, 0, 0.0, 2.0, 0.0, 6.0))],
        [*from_drop(3.0, 1.0),
         init_float(LIFE, rand(0.25, 0.45)),
         init_float(RADIUS, rand(0.35, 0.7)),
         init_float(ALPHA, rand(0.5, 0.9)),
         {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(-38, -38, 45),
          'm_LocalCoordinateSystemSpeedMax': vec(38, 38, 95)},
         init_float(TRAIL_LENGTH, lit(0.05)),
         *HIDE_ABOVE_EYE],
        [{'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec(0, 0, -520), 'm_fDrag': 0.04},
         {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.35},
         TINT],
        [{'_class': 'C_OP_RenderTrails',
          'm_vecTexturesInput': [{'m_hTexture': kv3.Resource('materials/particle/water_drop.vtex')}],
          'm_nOutputBlendMode': 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
          'm_flRadiusScale': cp(4, 0, 1.0),
          'm_flAlphaScale': cp_remap(5, 0, 0.0, 1.0, 0.0, 1.0),
          'm_flSelfIllumAmount': lit(0.6),
          'm_flDiffuseAmount': lit(0.8),
          'm_flOverbrightFactor': lit(1.6),
          'm_bSaturateColorPreAlphaBlend': False,
          'm_flMinLength': 1.5, 'm_flMaxLength': 6.0,
          'm_nFogType': 'PARTICLE_FOG_ENABLED'}])


def rain_ripple():
    """Expanding ring lying flat where the drop hit (wet floor / puddle look)."""
    return system(
        5000,
        [on_impact(cp_remap(5, 1, 0.0, 0.02, 0.0, 1.0))],
        [*from_drop(4.0, 0.9),
         init_float(LIFE, rand(0.55, 0.9)),
         init_float(RADIUS, rand(5.0, 9.5)),
         init_float(RADIUS, cp_remap(5, 1, 0.0, 2.0, 0.7, 1.5), SCALE_INITIAL),
         init_float(ROLL, rand(0.0, 360.0)),
         init_float(ALPHA, rand(0.6, 1.0)),
         *HIDE_ABOVE_EYE],
        [{'_class': 'C_OP_Decay'},
         # ring grows fast, then slows (bias), like a real ripple
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.12, 'm_flEndScale': 1.0, 'm_flBias': 0.78},
         set_float(ALPHA, age_remap(1.0, 0.0, 0.15, 1.0), SCALE_INITIAL),
         TINT],
        [sprites(f'{TEX_DIR}/ripple.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
                 1.0, cp_remap(5, 1, 0.0, 1.0, 0.0, 0.55),
                 m_nOrientationType='PARTICLE_ORIENTATION_WORLD_Z_ALIGNED',
                 m_flOverbrightFactor=lit(1.3),
                 # coplanar with the floor: depth feathering would fade it out entirely
                 m_nFeatheringMode='PARTICLE_DEPTH_FEATHERING_OFF')])


def rain_mist():
    """Low, slow ground mist / rain haze around the player."""
    return system(
        420,
        [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp(5, 2, 16.0)}],
        [{'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec(-950, -950, -40),
          'm_vecMax': vec(950, 950, 120)},
         # never a sprite in the camera's face
         {'_class': 'C_INIT_DistanceCull', 'm_nControlPoint': 0, 'm_flDistance': lit(170.0),
          'm_bCullInside': True},
         {'_class': 'C_INIT_PositionPlaceOnGround', 'm_flOffset': rand(18.0, 46.0),
          'm_flMaxTraceLength': lit(520.0), 'm_CollisionGroupName': 'DEBRIS',
          'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC',
          'm_nTraceMissBehavior': 'PARTICLE_TRACE_MISS_BEHAVIOR_KILL'},
         init_float(LIFE, rand(6.0, 10.0)),
         init_float(RADIUS, rand(120.0, 240.0)),
         init_float(ROLL, rand(0.0, 360.0)),
         init_float(ROLL_SPEED, rand(-0.08, 0.08)),
         init_float(ALPHA, rand(0.05, 0.11)),
         {'_class': 'C_INIT_RandomSequence', 'm_nSequenceMin': 0, 'm_nSequenceMax': 15},
         {'_class': 'C_INIT_VelocityRandom', 'm_LocalCoordinateSystemSpeedMin': vec(-9, -9, -1),
          'm_LocalCoordinateSystemSpeedMax': vec(9, 9, 2)}],
        [{'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_BasicMovement', 'm_fDrag': 0.02},
         {'_class': 'C_OP_SpinUpdate'},
         {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.3},
         {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.35},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.85, 'm_flEndScale': 1.15},
         # far from the player the haze fades, so the box edge never shows
         {'_class': 'C_OP_DistanceCull', 'm_nControlPoint': 0, 'm_flDistance': lit(1250.0)}],
        [sprites('materials/particle/smoke1/smoke1.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA',
                 1.0, cp_remap(5, 2, 0.0, 2.0, 0.0, 2.0),
                 m_flAnimationRate=0.0,
                 m_flSelfIllumAmount=lit(0.35),
                 m_flDiffuseAmount=lit(0.75),
                 m_vecColorScale={'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [0.82, 0.85, 0.9]},
                 m_nFeatheringMode='PARTICLE_DEPTH_FEATHERING_ON_REQUIRED',
                 m_flFeatheringMaxDist=lit(60.0),
                 m_flMaxSize=lit(1.0e4), m_flStartFadeSize=lit(1.0e4), m_flEndFadeSize=lit(1.0e4))])


CHILDREN = {'rain_splash_v3': rain_splash, 'rain_droplets_v3': rain_droplets,
            'rain_ripple_v3': rain_ripple, 'rain_mist_v3': rain_mist}


# ---------------------------------------------------------------- v4 (2026-10-28)
# Same design as the neverwin rain (RE'd 10-28, rebuilt here from the operator list, no
# foreign blob): drops are born HIGH above the player in three rings and fall under a
# CP-driven, wind-tilted gravity, so the player never stands inside a box of streaks.
# Control points (weather.cpp, rain only):
#   CP0 transform = player origin (identity rotation: the wind now tilts CP3, not CP0)
#   CP1 RGB 0..255           CP3 gravity vector (z = -(speed..), x/y = wind tilt)
#   CP4 = (alpha 0..255, drop size 20..100, speed 10..100 -> trail length)
#   CP5 = (splash, ripples, mist) 0..2      CP6 = eye + EYE_LIFT (impacts above eye die)
#   CP7 = glow RGB 0..255    CP8 = (wind sway 0..1, glow alpha 0..255, -)
#   CP10 = emit rate of the (inner, middle, outer) ring, particles/s
RINGS = ((0.0, 450.0), (450.0, 850.0), (850.0, 1350.0))
VISIBLE_NEAR = {'m_nCPin': 0, 'm_flInputMin': 1.0, 'm_flDistanceInputMin': 750.0,
                'm_flDistanceInputMax': 1250.0, 'm_flAlphaScaleMin': 1.0, 'm_flAlphaScaleMax': 0.0}
GLOW_COLOR = {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': 7,
              'm_vCPValueScale': [1.0 / 255.0] * 3}
SPLASH_SHEET = ('materials/particle/water_explosion_splash_01/water_explosion_splash_01_only_surface/'
                'water_explosion_splash_01_only_surface.vtex')


def killed_on_collision():
    return {'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': lit(1.0),
            'm_bInitFromKilledParentParticles': True,
            'm_nEventType': 'PARTICLE_EVENT_TYPE_MASK_KILLED_ON_COLLISION'}


def copy_killed(attribute):
    return {'_class': 'C_INIT_InitFromParentKilled', 'm_nAttributeToCopy': attribute,
            'm_nEventType': 'PARTICLE_EVENT_TYPE_MASK_KILLED_ON_COLLISION'}


def v4_system(max_particles, emitters, initializers, operators, renderers, **extra):
    d = {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
         'm_nMaxParticles': max_particles,
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    d.update(extra)
    return d


def v4_sprite(texture, alpha, **extra):
    d = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource(texture)}],
         'm_flAlphaScale': alpha,
         'VisibilityInputs': dict(VISIBLE_NEAR),
         'm_nFogType': 'PARTICLE_FOG_ENABLED'}
    d.update(extra)
    return d


def v4_glow_sprite(texture, alpha_max, **extra):
    """Additive copy tinted by CP7, strength = CP8.y (0 = glow off)."""
    return v4_sprite(texture, cp_remap(8, 1, 0.0, 255.0, 0.0, alpha_max),
                     m_nOutputBlendMode='PARTICLE_OUTPUT_BLEND_MODE_ADD',
                     m_nColorBlendType='PARTICLE_COLOR_BLEND_REPLACE',
                     m_vecColorScale=dict(GLOW_COLOR),
                     m_flSelfIllumAmount=cp_remap(8, 1, 0.0, 255.0, 0.0, 3.0), **extra)


def rain_drip_v4():
    """Flat splash crown where each drop hit (only real collisions, never mid-air expiry)."""
    common = dict(m_flCenterYOffset=lit(1.0), m_flAnimationRate=1.0,
                  m_nAnimationType='ANIMATION_TYPE_FIT_LIFETIME', m_flDiffuseAmount=lit(0.25))
    return v4_system(
        400,
        [killed_on_collision()],
        [copy_killed(XYZ),
         init_float(LIFE, rand(0.38, 0.54)),
         init_float(RADIUS, cp_remap(4, 1, 20.0, 100.0, 3.3, 8.8)),
         init_float(ROLL, rand(0.0, 30.0)),
         {'_class': 'C_INIT_RandomYawFlip'},
         init_float(12, rand(0.0, 20.0)),
         init_float(ALPHA, rand(0.5, 1.0)),
         copy_killed(COLOR),
         *HIDE_ABOVE_EYE],
        [{'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.0, 'm_flEndScale': 4.0},
         {'_class': 'C_OP_FadeOut', 'm_flFadeBias': 0.65, 'm_flFadeOutTimeMin': 0.18, 'm_flFadeOutTimeMax': 0.38}],
        [v4_sprite(SPLASH_SHEET, cp_remap(5, 0, 0.0, 1.0, 0.0, 0.94),
                   m_nOutputBlendMode='PARTICLE_OUTPUT_BLEND_MODE_ADD', **common),
         v4_glow_sprite(SPLASH_SHEET, 0.22, **common)])


def rain_ripple_v4():
    """Refractive ring (bends the floor like a real puddle ripple) + optional glow ring."""
    return v4_system(
        400,
        [killed_on_collision()],
        [copy_killed(XYZ),
         init_float(LIFE, rand(0.42, 0.62)),
         init_float(RADIUS, cp_remap(4, 1, 20.0, 100.0, 3.0, 8.0)),
         init_float(ALPHA, rand(0.22, 0.5)),
         init_float(ROLL, rand(0.0, 360.0)),
         copy_killed(COLOR),
         *HIDE_ABOVE_EYE],
        [{'_class': 'C_OP_Decay'},
         {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.0, 'm_flEndScale': 1.5, 'm_flBias': 0.75},
         {'_class': 'C_OP_FadeOut', 'm_flFadeBias': 0.65, 'm_flFadeOutTimeMin': 0.2, 'm_flFadeOutTimeMax': 0.4}],
        [v4_sprite('materials/particle/warp_ripple3_normal.vtex', cp_remap(5, 1, 0.0, 1.0, 0.0, 0.82),
                   m_bRefract=True, m_flRefractAmount=-0.18, m_bGammaCorrectVertexColors=False,
                   m_nOrientationType='PARTICLE_ORIENTATION_WORLD_Z_ALIGNED'),
         v4_glow_sprite(SPLASH_SHEET, 0.18, m_nOrientationType='PARTICLE_ORIENTATION_WORLD_Z_ALIGNED',
                        m_flOverbrightFactor=lit(1.15))],
        m_flMaxDrawDistance=1300.0)


def rain_mist_v4():
    """rain_mist_v3 without the CP4 radius scale (CP4.x is alpha in v4)."""
    data = rain_mist()
    data.pop('m_PreEmissionOperators', None)
    data['m_Renderers'][0]['m_flRadiusScale'] = lit(1.0)
    return data


def rain_trails(radius_max, alpha, **extra):
    d = {'_class': 'C_OP_RenderTrails',
         'm_vecTexturesInput': [{'m_hTexture': kv3.Resource('materials/particle/water_drop.vtex')}],
         'm_flRadiusScale': cp_remap(4, 1, 20.0, 100.0, radius_max * 0.104, radius_max),
         'm_flAlphaScale': alpha,
         'm_nFogType': 'PARTICLE_FOG_ENABLED',
         'm_flMinLength': 18.0, 'm_flMaxLength': 95.0}
    d.update(extra)
    return d


CHILDREN_V4 = {'rain_drip_v4': rain_drip_v4, 'rain_ripple_v4': rain_ripple_v4, 'rain_mist_v4': rain_mist_v4}


def rain_parent_v4():
    return v4_system(
        2600,
        [{'_class': 'C_OP_ContinuousEmitter', 'm_flEmitRate': cp(10, i), 'm_nEmitterIndex': i}
         for i in range(3)],
        [*({'_class': 'C_INIT_CreateWithinSphereTransform', 'm_fRadiusMin': r0, 'm_fRadiusMax': r1,
            'm_vecDistanceBias': [1.0, 1.0, 0.0], 'm_nAssociatedEmitterIndex': i}
           for i, (r0, r1) in enumerate(RINGS)),
         {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [0.0, 0.0, 1000.0],
          'm_OffsetMax': [0.0, 0.0, 1250.0]},
         init_float(RADIUS, rand(1.1, 2.2)),
         init_float(LIFE, rand(3.0, 3.3))],
        [{'_class': 'C_OP_BasicMovement',
          'm_Gravity': {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': 3}},
         TINT,
         {'_class': 'C_OP_FadeAndKill'},
         {'_class': 'C_OP_OscillateVector', 'm_flOpStrength': cp(8, 0),
          'm_bNormalizeToStopTime': True, 'm_flOpStartFadeInTime': 0.1, 'm_flOpEndFadeInTime': 0.55,
          'm_RateMin': [-0.14, -0.1, 0.0], 'm_RateMax': [0.14, 0.1, 0.0],
          'm_FrequencyMin': [0.45, 0.6, 0.0], 'm_FrequencyMax': [1.25, 1.55, 0.0]},
         # faster rain = longer streaks
         {'_class': 'C_OP_RemapCPtoScalar', 'm_nCPInput': 4, 'm_nField': 2, 'm_nFieldOutput': TRAIL_LENGTH,
          'm_flInputMin': 10.0, 'm_flInputMax': 100.0, 'm_flOutputMin': 7.0, 'm_flOutputMax': 70.0}],
        [rain_trails(6.25, cp_remap(4, 0, 0.0, 255.0, 0.0, 0.42),
                     m_flSelfIllumAmount=cp_remap(8, 1, 0.0, 200.0, 0.0, 2.0)),
         rain_trails(5.4, cp_remap(8, 1, 0.0, 255.0, 0.0, 0.12),
                     m_nColorBlendType='PARTICLE_COLOR_BLEND_REPLACE',
                     m_nOutputBlendMode='PARTICLE_OUTPUT_BLEND_MODE_ADD',
                     m_vecHeadColorScale=dict(GLOW_COLOR), m_vecTailColorScale=dict(GLOW_COLOR),
                     m_flSelfIllumAmount=cp_remap(8, 1, 0.0, 255.0, 0.0, 3.0),
                     m_flOverbrightFactor=lit(1.15))],
        m_Constraints=[{'_class': 'C_OP_WorldTraceConstraint', 'm_bKillonContact': True,
                        'm_CollisionGroupName': 'DEBRIS',
                        'm_nCollisionModeMin': 'COLLISION_MODE_PER_PARTICLE_TRACE',
                        'm_nTraceSet': 'PARTICLE_TRACE_SET_STATIC_AND_KEYFRAMED'}],
        m_Children=[{'m_ChildRef': kv3.Resource(f'particles/embedded/{name}.vpcf')} for name in CHILDREN_V4])


def rain_parent():
    data = kv3.loads(RAIN_SOURCE.read_text(encoding='utf-8'))
    assert data.get('m_nMaxParticles') == 10500, 'rain_controlled baseline changed'
    data['m_Children'] = [{'m_ChildRef': kv3.Resource(f'particles/embedded/{name}.vpcf')} for name in CHILDREN]
    return data


# ---------------------------------------------------------------- textures
def tex_ripple(n=128):
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    r = np.hypot((x + 0.5) / n * 2 - 1, (y + 0.5) / n * 2 - 1)
    ring = np.exp(-((r - 0.86) / 0.055) ** 2)            # leading wave
    inner = 0.38 * np.exp(-((r - 0.64) / 0.05) ** 2)     # trailing wave
    film = 0.06 * np.clip(1 - r / 0.86, 0, 1)            # faint wet disc inside
    alpha = np.clip((ring + inner + film) * np.clip((1 - r) / 0.06, 0, 1), 0, 1)
    rgb = np.ones((n, n, 3))
    data = np.dstack([rgb, alpha[..., None]])
    return Image.fromarray((data * 255 + 0.5).astype(np.uint8), 'RGBA')


def write_textures():
    out = CONTENT / TEX_DIR
    out.mkdir(parents=True, exist_ok=True)
    template = (ROOT / '../../assets/amphs-badge.vtex').resolve().read_text(encoding='utf-8-sig')
    tex_ripple().save(out / 'ripple.png')
    vtex = (template.replace('panorama/images/icons/amphs/badge-v2.png', f'{TEX_DIR}/ripple.png')
                    .replace('"m_nOutputMaxDimension" "int" "64"', '"m_nOutputMaxDimension" "int" "128"')
                    .replace('"m_outputFormat" "string" "RGBA8888"', '"m_outputFormat" "string" "DXT5"')
                    .replace('"m_algorithm" "string" ""', '"m_algorithm" "string" "Box"'))
    assert f'{TEX_DIR}/ripple.png' in vtex and '"128"' in vtex and '"DXT5"' in vtex and '"Box"' in vtex
    (out / 'ripple.vtex').write_text(vtex, encoding='utf-8')


def main():
    particles = CONTENT / 'particles/embedded'
    particles.mkdir(parents=True, exist_ok=True)
    write_textures()
    systems = {'rain_fx_v3': rain_parent(), **{name: build() for name, build in CHILDREN.items()},
               'rain_fx_v4': rain_parent_v4(), **{name: build() for name, build in CHILDREN_V4.items()}}
    for name, data in systems.items():
        (particles / f'{name}.vpcf').write_text(HEADER + kv3.dumps(data) + '\n', encoding='utf-8')
    print('Generated rain fx:', ', '.join(systems))


if __name__ == '__main__':
    main()
