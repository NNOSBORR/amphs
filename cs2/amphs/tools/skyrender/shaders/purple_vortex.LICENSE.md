# Purple Vortex — approved composition, attribution and license

This version of `purple_vortex.hlsl` and the generated `anim_purple_vortex`
frames implement the purple preview approved by the user on 2026-09-05.
They are based on **Abstract Vortex**, by **Frostbyte_** ("Shader by Frostbyte"),
published 2026-01-06: https://www.shadertoy.com/view/wcyBD3

License: **CC BY-NC-SA 4.0 International**.
https://creativecommons.org/licenses/by-nc-sa/4.0/
https://creativecommons.org/licenses/by-nc-sa/4.0/legalcode.en

## Modifications

GLSL to HLSL; preserved ten-step volume, dot noise and ACES tone mapping;
explicit accumulator initialization; full-sphere Source Z-up sampling;
fixed tunnel axis at +65 degrees; periodic camera path, rotation and
turbulence for a closed loop. The approved luminance-based purple palette
is applied after ACES. Display-to-linear conversion compensates for the
PNG exporter's sRGB encoding. No camera tracking or dome magnification.

This is a panoramic sky with volumetric perspective, not traversable
geometry and not positional parallax.

## Original credits retained

- Xor's Surf 2: https://www.shadertoy.com/view/3fKSzc
- Xor's Dot Noise: https://www.shadertoy.com/view/wfsyRX
- ACES: https://www.shadertoy.com/view/Xc3yzM
- Original fork, Abstract Slime: https://www.shadertoy.com/view/tcKczz
- Frostbyte_'s Abstract Series: https://www.shadertoy.com/playlist/D3VBDt

Personal/non-commercial use was confirmed by the user. Preserve attribution,
modification notices and the same license when distributing adaptations.
Commercial use requires separate rights-holder permission.
No endorsement is implied. Unrelated project files are not relicensed.

## Previous version

The former implementation based on FTL's Purple Vortex (4l33RH, CC BY-NC-SA
3.0) has been replaced, not relicensed. Its original sources, textures and
license notices remain in the dated backup in D:\BK AMPHS.
