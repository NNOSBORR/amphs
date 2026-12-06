@echo off
:: Regera os .inc a partir dos .hlsl. Rodar sempre que editar um shader.
:: Nao ha' hook automatico — pra manter o build zero-dependency.

setlocal enabledelayedexpansion
set "HERE=%~dp0"
set "FXC="

for /d %%V in ("%ProgramFiles(x86)%\Windows Kits\10\bin\10.*") do (
    if exist "%%V\x64\fxc.exe" set "FXC=%%V\x64\fxc.exe"
)

if not defined FXC (
    echo [build_shaders] fxc.exe nao encontrado no WinSDK.
    exit /b 1
)

echo [build_shaders] usando "%FXC%"

"%FXC%" /nologo /T vs_4_0 /E main /Fh "%HERE%postfx_vs.inc"       /Vn g_postfx_vs_bytecode       "%HERE%postfx_vs.hlsl"       || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_motion.inc" /Vn g_postfx_ps_motion_bytecode "%HERE%postfx_ps_motion.hlsl" || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_chroma.inc" /Vn g_postfx_ps_chroma_bytecode "%HERE%postfx_ps_chroma.hlsl" || exit /b 1
:: Mascara "so mundo" (motion/chroma). Inclui postfx_depth.hlsli.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_world_mask.inc" /Vn g_postfx_ps_world_mask_bytecode "%HERE%postfx_ps_world_mask.hlsl" || exit /b 1

"%FXC%" /nologo /T ps_4_0 /E ps_main /Fh "%HERE%postfx_ps_rain.inc" /Vn g_postfx_ps_rain_bytecode "%HERE%postfx_ps_rain.hlsl" || exit /b 1

"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_rays.inc" /Vn g_postfx_ps_rays_bytecode "%HERE%postfx_ps_rays.hlsl" || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_rays_source.inc" /Vn g_postfx_ps_rays_source_bytecode "%HERE%postfx_ps_rays_source.hlsl" || exit /b 1

:: Look passes (incluem postfx_common.hlsli — o fxc resolve relativo ao .hlsl).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_nvg.inc"         /Vn g_postfx_ps_nvg_bytecode         "%HERE%postfx_ps_nvg.hlsl"         || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_thermal.inc"     /Vn g_postfx_ps_thermal_bytecode     "%HERE%postfx_ps_thermal.hlsl"     || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_crt.inc"         /Vn g_postfx_ps_crt_bytecode         "%HERE%postfx_ps_crt.hlsl"         || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_psychedelic.inc" /Vn g_postfx_ps_psychedelic_bytecode "%HERE%postfx_ps_psychedelic.hlsl" || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_grade.inc"       /Vn g_postfx_ps_grade_bytecode       "%HERE%postfx_ps_grade.hlsl"       || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_kill.inc"        /Vn g_postfx_ps_kill_bytecode        "%HERE%postfx_ps_kill.hlsl"        || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_screen.inc"      /Vn g_postfx_ps_screen_bytecode      "%HERE%postfx_ps_screen.hlsl"      || exit /b 1
:: Graphics enhancer (gfx_down/gfx_blur = cadeia meia-res, gfx = combine).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_gfx_down.inc"    /Vn g_postfx_ps_gfx_down_bytecode    "%HERE%postfx_ps_gfx_down.hlsl"    || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_gfx_blur.inc"    /Vn g_postfx_ps_gfx_blur_bytecode    "%HERE%postfx_ps_gfx_blur.hlsl"    || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_gfx.inc"         /Vn g_postfx_ps_gfx_bytecode         "%HERE%postfx_ps_gfx.hlsl"         || exit /b 1
:: SSAO do modo grafico (meia-res + blur bilateral; incluem postfx_depth.hlsli).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_gfx_ao.inc"      /Vn g_postfx_ps_gfx_ao_bytecode      "%HERE%postfx_ps_gfx_ao.hlsl"      || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_gfx_ao_blur.inc" /Vn g_postfx_ps_gfx_ao_blur_bytecode "%HERE%postfx_ps_gfx_ao_blur.hlsl" || exit /b 1
:: Profundidade da cena (postfx_depth.cpp): resolve cru->linear (+ variante MSAA),
:: puddles, snow cover e debug. Incluem postfx_depth.hlsli / postfx_surface.hlsli.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_depth_resolve.inc"    /Vn g_postfx_ps_depth_resolve_bytecode    "%HERE%postfx_ps_depth_resolve.hlsl" || exit /b 1
"%FXC%" /nologo /T ps_4_1 /E main /D DEPTH_MSAA=1 /Fh "%HERE%postfx_ps_depth_resolve_ms.inc" /Vn g_postfx_ps_depth_resolve_ms_bytecode "%HERE%postfx_ps_depth_resolve.hlsl" || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_puddles.inc"          /Vn g_postfx_ps_puddles_bytecode          "%HERE%postfx_ps_puddles.hlsl"       || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_snow.inc"             /Vn g_postfx_ps_snow_bytecode             "%HERE%postfx_ps_snow.hlsl"          || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_depth_debug.inc"      /Vn g_postfx_ps_depth_debug_bytecode      "%HERE%postfx_ps_depth_debug.hlsl"   || exit /b 1
:: Estatistica da mascara de HUD (escolha da copia pre-HUD + UI grande aberta).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_hud_stats.inc"        /Vn g_postfx_ps_hud_stats_bytecode        "%HERE%postfx_ps_hud_stats.hlsl"     || exit /b 1
:: Grade de amostras cruas pra calibrar o modelo de profundidade na CPU.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_depth_probe.inc"      /Vn g_postfx_ps_depth_probe_bytecode      "%HERE%postfx_ps_depth_probe.hlsl"   || exit /b 1
"%FXC%" /nologo /T ps_4_1 /E main /D DEPTH_MSAA=1 /Fh "%HERE%postfx_ps_depth_probe_ms.inc" /Vn g_postfx_ps_depth_probe_ms_bytecode "%HERE%postfx_ps_depth_probe.hlsl" || exit /b 1
:: Neve no topo de props, NO MEIO do frame (antes dos translucidos).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_snow_objects.inc"     /Vn g_postfx_ps_snow_objects_bytecode     "%HERE%postfx_ps_snow_objects.hlsl"  || exit /b 1
:: Deep snow (deep_snow.cpp): malha 3D de neve no mesmo ponto do frame.
"%FXC%" /nologo /T vs_4_0 /E main /Fh "%HERE%postfx_vs_deep_snow.inc"        /Vn g_postfx_vs_deep_snow_bytecode        "%HERE%postfx_vs_deep_snow.hlsl"     || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_deep_snow.inc"        /Vn g_postfx_ps_deep_snow_bytecode        "%HERE%postfx_ps_deep_snow.hlsl"     || exit /b 1
:: Exposicao suavizada no tempo (RT 1x1) lida pelos dois passes de neve.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_exposure.inc"         /Vn g_postfx_ps_exposure_bytecode         "%HERE%postfx_ps_exposure.hlsl"      || exit /b 1
:: Puddles v2 (11-13): pocas com reflexo no MEIO do frame, em cima do chao molhado.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_puddles_mid.inc"      /Vn g_postfx_ps_puddles_mid_bytecode      "%HERE%postfx_ps_puddles_mid.hlsl"   || exit /b 1
:: Shader sky (sky_shader.cpp): cubemap amostrado na troca do PS do ceu do motor +
:: composicao do caminho de tela. Os packs em si compilam em runtime (D3DCompile).
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_sky_cube.inc"         /Vn g_postfx_ps_sky_cube_bytecode         "%HERE%postfx_ps_sky_cube.hlsl"      || exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_sky_composite.inc"    /Vn g_postfx_ps_sky_composite_bytecode    "%HERE%postfx_ps_sky_composite.hlsl" || exit /b 1
:: Night lights (night_lights.cpp): lampadas alem das 32 dlights do motor, no pass do meio do frame.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_night_lights.inc"     /Vn g_postfx_ps_night_lights_bytecode     "%HERE%postfx_ps_night_lights.hlsl"  || exit /b 1
:: Flashlight (flashlight.cpp): cone de luz da camera, mesmo pass do meio do frame.
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%HERE%postfx_ps_flashlight.inc"       /Vn g_postfx_ps_flashlight_bytecode       "%HERE%postfx_ps_flashlight.hlsl"    || exit /b 1
:: Prelude/entradas e packs embutidos (sky_embedded.inc).
python "%HERE%..\..\..\..\..\..\tools\skyshader\embed.py" || exit /b 1
echo [build_shaders] OK
endlocal
