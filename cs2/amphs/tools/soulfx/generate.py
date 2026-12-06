"""Author the "soul rise" / "angel soul" kill effects (misc > kill effects).

Control point contract (impacts::play_kill_effect):
  CP0 = victim origin (feet)        CP1 = RGB tint 0..255 (shared by every child)
  CP2.x = ghost size multiplier (1.0 = default)
  CP3   = motion: (x) ghost lifetime in s, (y) initial rise speed u/s, (z) upward accel u/s^2.
          The menu's speed/height sliders are solved into these on the C++ side
          (killfx::soul_motion); the defaults 2.3 / 53 / 26 rise ~190 units.
  CP1/CP2/CP3 MUST be set: unset reads 0 (CP3.x = 0 kills the ghost on spawn).

Parent = one ghost particle that rises and fades at the top.
Children read the ghost position through C_INIT_CreateFromParentParticles:
  wisps    - continuous smoke puffs left behind the ghost (the trailing tail)
  sparkles - small twinkling stars around it
  burst    - one mist puff at the body when the soul leaves it
The angel variant only swaps the ghost sprite for an 8-frame sheet with a halo ring
and flapping wings; the children are shared.

Every texture is drawn here procedurally (numpy + Pillow); the soft glow layer uses
the stock materials/particle/particle_glow_05.vtex from pak01.
"""
from pathlib import Path
import math

import numpy as np
from PIL import Image

import kv3

ROOT = Path(__file__).resolve().parent
CONTENT = ROOT / 'content'
TEXDIR = 'materials/particles/amphs_soulfx'
HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource

VTEX = '''<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{
	"m_inputTextureArray" "element_array"
	[
		"CDmeInputTexture"
		{
			"m_name" "string" "SheetTexture"
			"m_fileName" "string" "%(src)s"
			"m_colorSpace" "string" "srgb"
			"m_typeString" "string" "2D"
			"m_imageProcessorArray" "element_array"
			[
			]
		}
	]
	"m_outputTypeString" "string" "2D"
	"m_outputFormat" "string" "%(fmt)s"
	"m_outputClearColor" "vector4" "0 0 0 0"
	"m_nOutputMinDimension" "int" "0"
	"m_nOutputMaxDimension" "int" "%(max)d"
	"m_textureOutputChannelArray" "element_array"
	[
		"CDmeTextureOutputChannel"
		{
			"m_inputTextureArray" "string_array"
			[
				"SheetTexture"
			]
			"m_srcChannels" "string" "rgba"
			"m_dstChannels" "string" "rgba"
			"m_mipAlgorithm" "CDmeImageProcessor"
			{
				"m_algorithm" "string" ""
				"m_stringArg" "string" ""
				"m_vFloat4Arg" "vector4" "0 0 0 0"
			}
			"m_outputColorSpace" "string" "srgb"
		}
	]
	"m_vClamp" "vector3" "0 0 0"
	"m_bNoLod" "bool" "1"
}
'''

# --------------------------------------------------------------------------- art
SS = 4  # supersampling factor; every sprite is drawn at SS x size and box-filtered down


def grid(size):
    n = size * SS
    c = (np.arange(n) + 0.5) / n
    return np.meshgrid(c, c)  # x, y in [0,1], y grows downward


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def value_noise(n, cells, seed):
    rng = np.random.default_rng(seed)
    small = (rng.random((cells, cells)) * 255).astype(np.uint8)
    return np.asarray(Image.fromarray(small, 'L').resize((n, n), Image.BICUBIC), dtype=np.float32) / 255.0


def fbm(n, seed, base=4, octaves=4):
    out = np.zeros((n, n), np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        out += amp * value_noise(n, base << o, seed + o * 17)
        total += amp
        amp *= 0.5
    return out / total


def smin(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0.0, 1.0)
    return b * (1 - h) + a * h - k * h * (1 - h)


def save(name, rgb, alpha, size):
    """rgb: (n,n,3) or scalar tuple, alpha (n,n) at SS resolution -> size x size png."""
    n = size * SS
    if isinstance(rgb, tuple):
        rgb = np.broadcast_to(np.array(rgb, np.float32), (n, n, 3))
    # Premultiply for the box filter, then un-premultiply (keeps edges from going dark).
    a = np.clip(alpha, 0, 1)[..., None]
    pre = np.concatenate([rgb * a, a], axis=-1).reshape(size, SS, size, SS, 4).mean(axis=(1, 3))
    out_a = pre[..., 3:4]
    out_rgb = np.where(out_a > 1e-4, pre[..., :3] / np.maximum(out_a, 1e-4), 1.0)
    img = np.concatenate([np.clip(out_rgb, 0, 1), out_a], axis=-1)
    Image.fromarray((img * 255 + 0.5).astype(np.uint8), 'RGBA').save(name)


def ghost_field(x, y, scale=1.0, cy=0.0):
    """Signed distance-ish field of a hooded ghost: round head, shoulders, wavy tail."""
    x = (x - 0.5) / scale + 0.5
    y = (y - 0.5 - cy) / scale + 0.5
    head = np.hypot(x - 0.5, (y - 0.215) * 1.05) - 0.112
    t = np.clip((y - 0.30) / 0.66, 0.0, 1.0)
    center = 0.5 + 0.055 * np.sin(t * 7.5 + 0.6) * t ** 1.1
    neck = 0.085 + (0.185 - 0.085) * smoothstep(0.29, 0.44, y)
    taper = (1.0 - smoothstep(0.42, 0.97, y)) ** 1.25
    half = np.where(y < 0.44, neck, 0.185 * taper + 0.006)
    body = np.abs(x - center) - half
    body = np.maximum(body, 0.30 - y)          # cap the top of the body at the neck
    body = np.maximum(body, y - 0.975)         # and the tip of the tail
    return smin(head, body, 0.045), y


def ghost_alpha(x, y, noise, scale=1.0, cy=0.0):
    d, gy = ghost_field(x, y, scale, cy)
    fill = smoothstep(0.022, -0.03, d)
    rim = np.exp(-((d + 0.006) / 0.02) ** 2)
    core = np.exp(-((x - 0.5) ** 2 + ((gy - 0.40) * 0.8) ** 2) / (2 * 0.085 ** 2))
    a = 0.42 * fill + 0.55 * rim * smoothstep(0.03, -0.01, d) + 0.35 * core * fill
    # wispy streaks dissolve the tail
    tail = smoothstep(0.55, 0.98, gy)
    a *= 1.0 - tail * (1.0 - smoothstep(0.32, 0.72, noise))
    # inner shimmer
    a *= 0.82 + 0.18 * noise
    # soft hollow eyes
    for ex in (0.455, 0.545):
        e = np.hypot((x - 0.5) / scale + 0.5 - ex, ((y - 0.5 - cy) / scale + 0.5 - 0.205) * 0.8)
        a *= 1.0 - 0.35 * smoothstep(0.024, 0.008, e)
    return np.clip(a, 0, 1)


def draw_ghost(path, size=128):
    x, y = grid(size)
    noise = fbm(size * SS, 11, base=3, octaves=5)
    # vertical streaks: stretch the noise along y
    streak = np.asarray(Image.fromarray((noise * 255).astype(np.uint8)).resize((size * SS // 3, size * SS)).resize((size * SS, size * SS), Image.BICUBIC), np.float32) / 255
    save(path, (1.0, 1.0, 1.0), ghost_alpha(x, y, streak), size)


def wing_alpha(x, y, side, flap):
    """Feathered wing fanned out from the shoulder; flap in [0,1] (1 = raised/open)."""
    sx, sy = 0.5 + side * 0.11, 0.42
    a = np.zeros_like(x)
    open_ = 0.55 + 0.45 * flap
    for i in range(6):
        # upper feathers are the longest; lowering the wing folds the fan down
        ang = math.radians(-22 + i * 18) * (0.5 + 0.5 * flap) + math.radians(-14 * (1 - flap))
        length = (0.20 + i * 0.026) * open_ + 0.04
        dx, dy = side * math.cos(ang), -math.sin(ang)
        px, py = x - sx, y - sy
        along = px * dx + py * dy
        across = -px * dy + py * dx
        w = 0.042 * (1.0 - 0.55 * np.clip(along / length, 0, 1)) + 0.006
        inside = (along > 0) * smoothstep(length, length - 0.05, along)
        feather = smoothstep(0.006, -0.008, np.abs(across) - w) * inside
        edge = np.exp(-((np.abs(across) - w) / 0.009) ** 2) * inside
        a = np.maximum(a, 0.42 * feather + 0.32 * edge)
    return a


def draw_angel_frames(directory, frames=8, size=128):
    x, y = grid(size)
    noise = fbm(size * SS, 11, base=3, octaves=5)
    streak = np.asarray(Image.fromarray((noise * 255).astype(np.uint8)).resize((size * SS // 3, size * SS)).resize((size * SS, size * SS), Image.BICUBIC), np.float32) / 255
    scale, cy = 0.78, 0.07
    body = ghost_alpha(x, y, streak, scale, cy)
    # halo ring above the head: thin gold ellipse with a soft glow
    hx, hy = 0.5, 0.5 + cy + (0.075 - 0.5) * scale
    ring = np.abs(np.hypot((x - hx) / 0.10, (y - hy) / 0.026) - 1.0)
    halo = np.clip(smoothstep(0.22, 0.0, ring) + 0.35 * np.exp(-(ring / 0.5) ** 2), 0, 1)
    names = []
    for i in range(frames):
        flap = 0.5 + 0.5 * math.cos(math.tau * i / frames)
        wings = np.maximum(wing_alpha(x, y, -1, flap), wing_alpha(x, y, 1, flap))
        wings *= 0.85 + 0.15 * streak
        alpha = np.clip(np.maximum(body, wings * 0.9) + 0.15 * wings * body, 0, 1)
        alpha = np.maximum(alpha, halo)
        gold = halo / np.maximum(alpha, 1e-3)
        rgb = np.stack([np.ones_like(x), 1.0 - 0.10 * gold, 1.0 - 0.42 * gold], axis=-1)
        name = f'soul_angel_f{i:02}.png'
        save(directory / name, rgb, alpha, size)
        names.append(name)
    return names


def draw_wisp(path, size=64):
    x, y = grid(size)
    n = fbm(size * SS, 23, base=3, octaves=4)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    shape = smoothstep(1.0, 0.15, r + (n - 0.5) * 0.9)
    a = shape * (0.35 + 0.65 * smoothstep(0.25, 0.8, n)) * 0.85
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_spark(path, size=64):
    x, y = grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    core = np.exp(-(r / 0.05) ** 2)
    glow = np.exp(-(r / 0.18) ** 2) * 0.35
    rays = (np.exp(-(dx / 0.012) ** 2) * np.exp(-(np.abs(dy) / 0.22)) +
            np.exp(-(dy / 0.012) ** 2) * np.exp(-(np.abs(dx) / 0.22)))
    diag = (np.exp(-((dx - dy) / 0.016) ** 2) + np.exp(-((dx + dy) / 0.016) ** 2)) * np.exp(-(r / 0.12)) * 0.35
    a = np.clip(core + glow + rays * 0.9 + diag, 0, 1) * smoothstep(0.5, 0.42, r)
    save(path, (1.0, 1.0, 1.0), a, size)


# ---------------------------------------------------------------------- particles
def lit(v):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(v)}


def rand(lo, hi):
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(lo), 'm_flRandomMax': float(hi)}


def vec(v):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(c) for c in v]}


def init_float(field, value):
    return {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field, 'm_InputValue': value}


def cp_comp(cp, comp, mult=1.0):
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp, 'm_nVectorComponent': comp,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}


def cp_scale(base):
    return cp_comp(2, 0, base)


def vec_z(z):
    """(0, 0, z) with a float-input z (same PVEC_TYPE_FLOAT_COMPONENTS as tools/skyfx_light)."""
    return {'m_nType': 'PVEC_TYPE_FLOAT_COMPONENTS', 'm_FloatComponentX': lit(0), 'm_FloatComponentY': lit(0),
            'm_FloatComponentZ': z}


TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': 6,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}


def sprites(texture, blend, radius=None, alpha=1.0, overbright=1.0, **extra):
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright)}
    if radius is not None:
        r['m_flRadiusScale'] = radius
    if alpha != 1.0:
        r['m_flAlphaScale'] = lit(alpha)
    r.update(extra)
    return r


CHILDREN = ('soul_rise_wisps_v1', 'soul_rise_sparkles_v1', 'soul_rise_burst_v1')
# Tall enough for the height slider's top (2.5 x 190 u) so the rise is not culled.
BOX_MIN, BOX_MAX = [-96.0, -96.0, -32.0], [96.0, 96.0, 520.0]


def ghost(texture, radius, animated):
    body = sprites(f'{TEXDIR}/{texture}.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD',
                   radius=cp_scale(1.0), overbright=1.35)
    if animated:
        body.update({'m_flAnimationRate': 12.0, 'm_bAnimateInFPS': True, 'm_bBlendFramesSeq0': True})
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
        'm_nMaxParticles': 1, 'm_flConstantRadius': float(radius),
        'm_BoundingBoxMin': BOX_MIN, 'm_BoundingBoxMax': BOX_MAX,
        'm_Emitters': [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(1)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec([0, 0, 22]), 'm_vecMax': vec([0, 0, 22])},
            init_float(1, cp_comp(3, 0)),
            init_float(3, lit(radius)),
            init_float(7, lit(0.92)),
            {'_class': 'C_INIT_VelocityRandom',
             'm_LocalCoordinateSystemSpeedMin': vec_z(cp_comp(3, 1, 0.95)),
             'm_LocalCoordinateSystemSpeedMax': vec_z(cp_comp(3, 1, 1.05))},
        ],
        'm_Operators': [
            # CP3.y u/s + CP3.z u/s^2: slowly accelerating like it is pulled up
            {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec_z(cp_comp(3, 2))},
            {'_class': 'C_OP_OscillateVector', 'm_nField': 0,
             'm_RateMin': [-26.0, -26.0, 0.0], 'm_RateMax': [26.0, 26.0, 0.0],
             'm_FrequencyMin': [0.45, 0.45, 1.0], 'm_FrequencyMax': [0.8, 0.8, 1.0]},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': 0.0, 'm_flEndTime': 0.3,
             'm_flStartScale': 0.45, 'm_flEndScale': 1.0, 'm_flBias': 0.7},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartTime': 0.3, 'm_flEndTime': 1.0,
             'm_flStartScale': 1.0, 'm_flEndScale': 1.3},
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.14},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.45},
            TINT,
            {'_class': 'C_OP_Decay'},
        ],
        'm_Renderers': [
            # soft halo glow behind the ghost (stock texture)
            sprites('materials/particle/particle_glow_05.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD',
                    radius=cp_scale(2.4), alpha=0.32, overbright=1.6),
            body,
        ],
        'm_Children': [{'m_ChildRef': R(f'particles/embedded/{c}.vpcf')} for c in CHILDREN],
    }


def wisps():
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12, 'm_nMaxParticles': 96,
        'm_BoundingBoxMin': BOX_MIN, 'm_BoundingBoxMax': BOX_MAX,
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flStartTime': lit(0.05),
                        'm_flEmissionDuration': cp_comp(3, 0, 0.83), 'm_flEmitRate': lit(44)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': 0.2, 'm_bRandomDistribution': True},
            {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [-7.0, -7.0, -16.0], 'm_OffsetMax': [7.0, 7.0, 2.0]},
            init_float(1, rand(0.7, 1.15)),
            init_float(3, rand(9, 16)),
            init_float(7, rand(0.22, 0.42)),
            init_float(4, rand(0, 360)),
            init_float(5, rand(-0.8, 0.8)),
            {'_class': 'C_INIT_VelocityRandom',
             'm_LocalCoordinateSystemSpeedMin': vec([-9, -9, -6]), 'm_LocalCoordinateSystemSpeedMax': vec([9, 9, 8])},
        ],
        'm_Operators': [
            {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec([0, 0, 6]), 'm_fDrag': lit(0.06)},
            {'_class': 'C_OP_SpinUpdate'},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.6, 'm_flEndScale': 2.1, 'm_flBias': 0.35},
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.2},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.65},
            TINT,
            {'_class': 'C_OP_Decay'},
        ],
        'm_Renderers': [sprites(f'{TEXDIR}/soul_wisp.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD', overbright=1.1)],
    }


def sparkles():
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12, 'm_nMaxParticles': 80,
        'm_BoundingBoxMin': BOX_MIN, 'm_BoundingBoxMax': BOX_MAX,
        'm_Emitters': [{'_class': 'C_OP_ContinuousEmitter', 'm_flStartTime': lit(0.08),
                        'm_flEmissionDuration': cp_comp(3, 0, 0.87), 'm_flEmitRate': lit(32)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateFromParentParticles', 'm_flVelocityScale': 0.45, 'm_bRandomDistribution': True},
            {'_class': 'C_INIT_PositionOffset', 'm_OffsetMin': [-17.0, -17.0, -18.0], 'm_OffsetMax': [17.0, 17.0, 22.0]},
            init_float(1, rand(0.5, 1.1)),
            init_float(3, rand(1.6, 3.4)),
            init_float(7, rand(0.7, 1.0)),
            init_float(4, rand(0, 360)),
            {'_class': 'C_INIT_VelocityRandom',
             'm_LocalCoordinateSystemSpeedMin': vec([-14, -14, -4]), 'm_LocalCoordinateSystemSpeedMax': vec([14, 14, 22])},
        ],
        'm_Operators': [
            {'_class': 'C_OP_BasicMovement', 'm_Gravity': vec([0, 0, 8]), 'm_fDrag': lit(0.04)},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 1.0, 'm_flEndScale': 0.25},
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.1},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.5},
            # twinkle after the fades so they do not overwrite it
            {'_class': 'C_OP_OscillateScalar', 'm_nField': 7, 'm_RateMin': -9.0, 'm_RateMax': 9.0,
             'm_FrequencyMin': 4.0, 'm_FrequencyMax': 11.0},
            TINT,
            {'_class': 'C_OP_Decay'},
        ],
        'm_Renderers': [sprites(f'{TEXDIR}/soul_spark.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_ADD', overbright=3.0)],
    }


def burst():
    return {
        '_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12, 'm_nMaxParticles': 14,
        'm_BoundingBoxMin': [-96.0, -96.0, -32.0], 'm_BoundingBoxMax': [96.0, 96.0, 128.0],
        'm_Emitters': [{'_class': 'C_OP_InstantaneousEmitter', 'm_nParticlesToEmit': lit(14)}],
        'm_Initializers': [
            {'_class': 'C_INIT_CreateWithinBox', 'm_vecMin': vec([-10, -10, 6]), 'm_vecMax': vec([10, 10, 26])},
            init_float(1, rand(0.6, 1.0)),
            init_float(3, rand(11, 19)),
            init_float(7, rand(0.25, 0.45)),
            init_float(4, rand(0, 360)),
            init_float(5, rand(-1.0, 1.0)),
            {'_class': 'C_INIT_VelocityRandom',
             'm_LocalCoordinateSystemSpeedMin': vec([-48, -48, 4]), 'm_LocalCoordinateSystemSpeedMax': vec([48, 48, 42])},
        ],
        'm_Operators': [
            {'_class': 'C_OP_BasicMovement', 'm_fDrag': lit(0.1)},
            {'_class': 'C_OP_SpinUpdate'},
            {'_class': 'C_OP_InterpolateRadius', 'm_flStartScale': 0.6, 'm_flEndScale': 2.3, 'm_flBias': 0.3},
            {'_class': 'C_OP_FadeInSimple', 'm_flFadeInTime': 0.08},
            {'_class': 'C_OP_FadeOutSimple', 'm_flFadeOutTime': 0.7},
            TINT,
            {'_class': 'C_OP_Decay'},
        ],
        'm_Renderers': [sprites(f'{TEXDIR}/soul_wisp.vtex', 'PARTICLE_OUTPUT_BLEND_MODE_HALF_BLEND_ADD', overbright=1.1)],
    }


SYSTEMS = {
    'soul_rise_v1': lambda: ghost('soul_ghost', 30, False),
    'soul_angel_v1': lambda: ghost('soul_angel', 40, True),
    'soul_rise_wisps_v1': wisps,
    'soul_rise_sparkles_v1': sparkles,
    'soul_rise_burst_v1': burst,
}
TEXTURES = ('soul_ghost', 'soul_angel', 'soul_wisp', 'soul_spark')


def main():
    tex = CONTENT / TEXDIR
    out = CONTENT / 'particles/embedded'
    tex.mkdir(parents=True, exist_ok=True)
    out.mkdir(parents=True, exist_ok=True)

    draw_ghost(tex / 'soul_ghost.png')
    draw_wisp(tex / 'soul_wisp.png')
    draw_spark(tex / 'soul_spark.png')
    frames = draw_angel_frames(tex)
    (tex / 'soul_angel.mks').write_text('sequence 0\nloop\n' + ''.join(f'frame {f} 0.05\n' for f in frames), encoding='utf-8')

    specs = {'soul_ghost': ('soul_ghost.png', 128), 'soul_angel': ('soul_angel.mks', 1024),
             'soul_wisp': ('soul_wisp.png', 64), 'soul_spark': ('soul_spark.png', 64)}
    for name, (src, size) in specs.items():
        (tex / f'{name}.vtex').write_text(VTEX % {'src': f'{TEXDIR}/{src}', 'fmt': 'DXT5', 'max': size}, encoding='utf-8')

    for name, build in SYSTEMS.items():
        (out / f'{name}.vpcf').write_text(HEADER + kv3.dumps(build()) + '\n', encoding='utf-8')
    print('Generated', len(SYSTEMS), 'soul particle systems and', len(specs), 'textures')


if __name__ == '__main__':
    main()
