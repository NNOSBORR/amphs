# Abstract Vortex — attribution and adaptation notice

Original shader: **Abstract Vortex**, by **Frostbyte_** (source header: "Shader by Frostbyte"), published 2026-01-06.

- Source: https://www.shadertoy.com/view/wcyBD3
- Author: https://www.shadertoy.com/user/Frostbyte_
- License declared in the source: **Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International (CC BY-NC-SA 4.0)**.
- License: https://creativecommons.org/licenses/by-nc-sa/4.0/
- Legal code: https://creativecommons.org/licenses/by-nc-sa/4.0/legalcode.en

The adapted `abstract_vortex.hlsl` and the resulting `anim_abstract_vortex` sky animation retain this same license. Do not use them commercially without separate permission from the relevant rights holders. Preserve attribution, identify changes, and retain the same license when sharing the adapted work. No endorsement is implied.

## Changes made on 2026-09-05

Ported the original volume-marching algorithm from GLSL to HLSL, preserving matrix multiplication conventions, the ten-step volume, dot noise, palette and ACES tone mapping. Initialized all accumulators explicitly. Replaced the perspective ray with an equirectangular 360-degree ray for the Source Z-up coordinate system, and elevated the tunnel axis to 55 degrees. Replaced unbounded time translation with a periodic camera path, rotation and turbulence for seamless flipbook playback.

Converted the original display-referred output to linear before the existing PNG exporter applies its sRGB encoding, preserving the source's contrast instead of applying gamma twice.

This is a skybox viewed from a fixed point: it has volumetric perspective as the view rotates, but is not traversable world geometry and has no positional parallax.

## Credits retained from the original page/source

- Influenced by Xor's **Surf 2**: https://www.shadertoy.com/view/3fKSzc
- Xor's **Dot Noise**: https://www.shadertoy.com/view/wfsyRX
- ACES tone mapping reference: https://www.shadertoy.com/view/Xc3yzM
- Forked from **Abstract Slime**: https://www.shadertoy.com/view/tcKczz
- Frostbyte_'s Abstract Series: https://www.shadertoy.com/playlist/D3VBDt

These notices apply to this shader adaptation and its generated assets; they do not purport to relicense unrelated project files.
