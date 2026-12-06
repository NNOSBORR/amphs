# Gargantua 2 — attribution and adaptation

Based on **Gargantua 2** by **AIandDesign**, published 2026-09-05:
https://www.shadertoy.com/view/NfVXDd

Author: https://www.shadertoy.com/user/AIandDesign

No separate license was present in the inspected Buffer A or Image source. The ShaderToy default is **CC BY-NC-SA 3.0 Unported**, as stated at https://www.shadertoy.com/terms (checked 2026-09-05).

License: https://creativecommons.org/licenses/by-nc-sa/3.0/
Legal code: https://creativecommons.org/licenses/by-nc-sa/3.0/legalcode

The adapted `gargantua2.hlsl`, `gargantua2_post.hlsl` and their generated `anim_gargantua` assets retain CC BY-NC-SA 3.0. Preserve this attribution, identify modifications and retain the same license when sharing the adaptation. Commercial use requires separate permission. The user confirmed personal/non-commercial use. No endorsement is implied; unrelated project code is not relicensed by this notice.

Changes made 2026-09-05: ported GLSL to HLSL; replaced the perspective-only camera with a fixed 360-degree Z-up panorama at 45 degrees elevation; retained reference inclination and roll; changed camera distance to 16; replaced unbounded animation with periodic flow, twinkle and subtle stellar distortion; omitted screen-space foreground planets; replaced planar bloom with spherical sampling and longitude wrapping; left display encoding to the existing sRGB exporter and omitted temporal film grain. The reference's geometric ray integration, layered emission, material structure and filmic appearance are retained.

The bloom is additionally attenuated inside the central shadow to preserve a dark silhouette while retaining the unmodified foreground disc emission.

The result is a skybox with volumetric perspective when looking around, not traversable geometry or positional parallax. The older independent `blackhole.hlsl` remains available and unchanged.

Rebuild with `tools/skyrender/make_gargantua2.ps1` (defaults: 120 frames, 4096x2048). This replaces the installed Gargantua slot. The generic renderer now accepts optional `-post file.hlsl`; the post pass reads linear HDR with mipmaps from texture register t0 and sampler s0. Single-pass generation remains supported. For an isolated preview, define `GARGANTUA_PREVIEW` in both shader passes.
