cmake_minimum_required(VERSION 3.21)

# Build alternativo do amphs 2.0 (DLL) com clang-cl standalone (LLVM), para
# maquinas sem o toolset MSBuild "ClangCL" instalado no Visual Studio.
# Replica as flags do amphs.vcxproj.
#
#   -DAMPHS_DEV=OFF (padrao) -> configuracao Ship        -> amphs.dll
#   -DAMPHS_DEV=ON           -> configuracao Development -> amphs-dev.dll
#                                  (define DEV: logging de cada estagio da init
#                                   em amphs_init.log, sem MessageBox fatal)

project(amphs C CXX)

option(AMPHS_DEV "Build Development (define DEV, diagnosticos ligados)" OFF)
option(AMPHS_AUTOTEST "Ship build + in-game movement autotest (amphs-autotest.dll, never shipped)" OFF)
option(AMPHS_MINIDUMP "Ship build with only the minidump handler enabled (no /Od, no extra hooks)" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(AMPHS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(AMPHS_PROJECT "${AMPHS_ROOT}/project")

# WinRT stays in a normal, isolated process: the manually mapped DLL only reads POD.
add_executable(media_bridge "${AMPHS_ROOT}/tools/media_bridge/main.cpp")
set_property(TARGET media_bridge PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
target_compile_options(media_bridge PRIVATE /EHsc /O2)
target_link_libraries(media_bridge PRIVATE windowsapp)
set(MEDIA_EMBED "${CMAKE_CURRENT_BINARY_DIR}/generated/media_bridge_binary.hpp")
add_custom_command(OUTPUT "${MEDIA_EMBED}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=$<TARGET_FILE:media_bridge>" "-DOUTPUT=${MEDIA_EMBED}"
        -P "${AMPHS_ROOT}/tools/media_bridge/embed.cmake"
    DEPENDS media_bridge "${AMPHS_ROOT}/tools/media_bridge/embed.cmake")

file(GLOB_RECURSE AMPHS_SOURCES
    "${AMPHS_PROJECT}/*.cpp"
    "${AMPHS_PROJECT}/*.c"
)

# Lua 5.4 (external/lua) compilado como C (o GLOB acima ja pega os .c): erro de
# script = longjmp, que desempilha pelo mesmo caminho do __try/__except. NAO
# compilar como C++: throw C++ nao funciona na DLL manual-mapped
# (RtlPcToFileHeader nao acha o modulo, o ImageBase da exception sai 0 e o
# processo morre) — custou um crash em jogo em 2026-09-29.
file(GLOB AMPHS_LUA_SOURCES "${AMPHS_PROJECT}/external/lua/*.c")

add_library(cs2 SHARED ${AMPHS_SOURCES} "${MEDIA_EMBED}")
set_source_files_properties("${AMPHS_PROJECT}/core/features/movement/impl/recorder_map.cpp"
    PROPERTIES COMPILE_OPTIONS "/EHa")
# safe_read/safe_write/safe_string: com /EHsc o clang-cl nao cobre load inline
# dentro do __try (so chamadas) e a falta de pagina escapava — crash da init
# 2026-10-08 no stage econ. Toda copia protegida passa por memory.cpp.
set_source_files_properties("${AMPHS_PROJECT}/utilities/memory/memory.cpp"
    PROPERTIES COMPILE_OPTIONS "/EHa")
set(BADGE_EMBED "${CMAKE_CURRENT_BINARY_DIR}/generated/amphs_badge.hpp")
add_custom_command(OUTPUT "${BADGE_EMBED}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${AMPHS_ROOT}/assets/amphs-badge.vtex_c" "-DOUTPUT=${BADGE_EMBED}"
        -P "${AMPHS_ROOT}/tools/embed_badge.cmake"
    DEPENDS "${AMPHS_ROOT}/assets/amphs-badge.vtex_c" "${AMPHS_ROOT}/tools/embed_badge.cmake")
target_sources(cs2 PRIVATE "${BADGE_EMBED}")
# weed chams: textura embutida e gravada em csgo/materials/chams no load
# (antes ia solta e user sem o arquivo via o material sem folhas).
set(WEED_EMBED "${CMAKE_CURRENT_BINARY_DIR}/generated/amphs_weed.hpp")
add_custom_command(OUTPUT "${WEED_EMBED}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${AMPHS_ROOT}/assets/weed.vtex_c" "-DOUTPUT=${WEED_EMBED}" -DNAME=amphs_weed
        -P "${AMPHS_ROOT}/tools/embed_badge.cmake"
    DEPENDS "${AMPHS_ROOT}/assets/weed.vtex_c" "${AMPHS_ROOT}/tools/embed_badge.cmake")
target_sources(cs2 PRIVATE "${WEED_EMBED}")
# dissolve on death (2026-10-01): ruido tileavel (alpha equalizado) do dissolve
# de ragdoll; mesmo esquema do weed (assets/dissolve_noise.vtex_c, gerado por
# tools/make_dissolve_noise.py + resourcecompiler, gravado em csgo/materials/chams).
set(DISSOLVE_EMBED "${CMAKE_CURRENT_BINARY_DIR}/generated/amphs_dissolve_noise.hpp")
add_custom_command(OUTPUT "${DISSOLVE_EMBED}"
    COMMAND ${CMAKE_COMMAND} "-DINPUT=${AMPHS_ROOT}/assets/dissolve_noise.vtex_c" "-DOUTPUT=${DISSOLVE_EMBED}" -DNAME=amphs_dissolve_noise
        -P "${AMPHS_ROOT}/tools/embed_badge.cmake"
    DEPENDS "${AMPHS_ROOT}/assets/dissolve_noise.vtex_c" "${AMPHS_ROOT}/tools/embed_badge.cmake")
target_sources(cs2 PRIVATE "${DISSOLVE_EMBED}")
# galaxy (2026-10-07): nebulosa + estrelas 1024 com mips do preset "anim galaxy"
# (as tile_* do VPK sao 512 BC1 sem mips e pixelavam). Geradas por
# tools/make_galaxy_textures.py + resourcecompiler; gravadas em csgo/materials/chams/galaxy.
foreach(GALAXY_TEX galaxy_nebula_png_f5bc6f79 galaxy_stars_png_399b72c6)
    set(GALAXY_EMBED "${CMAKE_CURRENT_BINARY_DIR}/generated/amphs_${GALAXY_TEX}.hpp")
    add_custom_command(OUTPUT "${GALAXY_EMBED}"
        COMMAND ${CMAKE_COMMAND} "-DINPUT=${AMPHS_ROOT}/assets/galaxy/${GALAXY_TEX}.vtex_c" "-DOUTPUT=${GALAXY_EMBED}" -DNAME=amphs_${GALAXY_TEX}
            -P "${AMPHS_ROOT}/tools/embed_badge.cmake"
        DEPENDS "${AMPHS_ROOT}/assets/galaxy/${GALAXY_TEX}.vtex_c" "${AMPHS_ROOT}/tools/embed_badge.cmake")
    target_sources(cs2 PRIVATE "${GALAXY_EMBED}")
endforeach()
target_include_directories(cs2 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

target_include_directories(cs2 PRIVATE
    "${AMPHS_PROJECT}/external/phnt"
    "${AMPHS_PROJECT}"
)

target_compile_definitions(cs2 PRIVATE
    AMPHSCS2_EXPORTS
    _WINDOWS
    _USRDLL
    _CRT_SECURE_NO_WARNINGS
    # CharacterSet=Unicode do vcxproj. Os DOIS sao necessarios: phnt_windows.h
    # ja define UNICODE (API Win32 -> TCHAR=wchar_t), mas sem _UNICODE o
    # tchar.h mapeia _tcscat_s/_T() para as versoes ANSI e o stackwalker.cpp
    # nao compila.
    UNICODE
    _UNICODE
    $<$<BOOL:${AMPHS_DEV}>:DEV>
    $<$<NOT:$<BOOL:${AMPHS_DEV}>>:NDEBUG>
    $<$<BOOL:${AMPHS_MINIDUMP}>:AMPHS_ENABLE_MINIDUMP>
    $<$<BOOL:${AMPHS_AUTOTEST}>:AMPHS_AUTOTEST>
)

# /MT — RuntimeLibrary MultiThreaded (vcxproj linha 123)
set_property(TARGET cs2 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

target_compile_options(cs2 PRIVATE
    /W1                 # WarningLevel Level1
    /GS-                # BufferSecurityCheck false
    /Gy                 # FunctionLevelLinking
    /arch:AVX2          # EnableEnhancedInstructionSet AdvancedVectorExtensions2
    # Manual-map safety: a inicializacao thread-safe de statics locais (magic
    # statics) usa _Init_thread_epoch, que e uma variavel TLS ESTATICA do CRT.
    # Ela sozinha mantem o Thread Storage Directory vivo no PE, e TLS estatico
    # nao funciona em DLL manual-mapped (ver utilities/tls.hpp). Desligar zera
    # o TLS do modulo. Custo: statics locais deixam de ser thread-safe na
    # PRIMEIRA inicializacao.
    /Zc:threadSafeInit-
    # O Ship do vcxproj declara ExceptionHandling=false, mas config.hpp e
    # settings.hpp usam try/catch — com clang-cl isso exige /EHsc (o mesmo
    # que a configuracao Development do vcxproj ja usa).
    $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
    # Development = sem otimizacao (facilita ler stack traces do crash log)
    $<$<BOOL:${AMPHS_DEV}>:/Od>
    # So no DEV: diag.hpp faz switch(DWORD) com case EXCEPTION_ACCESS_VIOLATION
    # e afins. O phnt redefine essas macros como NTSTATUS (signed), entao o
    # valor negativo nao "cabe" no DWORD e o clang trata como erro de
    # narrowing. O bit pattern e o mesmo — so o tipo difere.
    $<$<OR:$<BOOL:${AMPHS_DEV}>,$<BOOL:${AMPHS_MINIDUMP}>>:-Wno-c++11-narrowing>
    $<$<NOT:$<BOOL:${AMPHS_DEV}>>:/O2>
    $<$<NOT:$<BOOL:${AMPHS_DEV}>>:/Oi>
)

# freetype estatico vindo do vcpkg (manifest mode -> vcpkg_installed)
set(VCPKG_INSTALLED "${AMPHS_ROOT}/vcpkg_installed/x64-windows-static")
target_include_directories(cs2 PRIVATE "${VCPKG_INSTALLED}/include")
target_link_directories(cs2 PRIVATE "${VCPKG_INSTALLED}/lib")

target_link_libraries(cs2 PRIVATE
    freetype
    Synchronization
    winhttp
)

# EntryPointSymbol "entry" + SubSystem Windows (vcxproj linhas 130-134)
# /PDBALTPATH:%_PDB%: strip the full source path from the PE DebugDirectory
# (otherwise the embedded path "C:\Users\mahir\source\repos\...\amphs.pdb"
# ends up in .rdata and is a flat static detection string for VAC).
target_link_options(cs2 PRIVATE
    /ENTRY:entry
    /SUBSYSTEM:WINDOWS
    /DEBUG
    /PDBALTPATH:%_PDB%
)

if(AMPHS_DEV)
    set(AMPHS_OUTPUT_NAME "amphs-dev")
elseif(AMPHS_AUTOTEST)
    set(AMPHS_OUTPUT_NAME "amphs-autotest")
else()
    set(AMPHS_OUTPUT_NAME "amphs")
endif()

set_target_properties(cs2 PROPERTIES
    OUTPUT_NAME "${AMPHS_OUTPUT_NAME}"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${AMPHS_ROOT}/../bin"
    LIBRARY_OUTPUT_DIRECTORY "${AMPHS_ROOT}/../bin"
)

# ─── MenuPreview ─────────────────────────────────────────────────────────────
# AmphsPreview.exe: janela standalone do menu. Configure com -DAMPHS_PREVIEW=ON.
# As fontes do preview vivem FORA de project/ de proposito: o GLOB_RECURSE
# acima varre project/ inteiro e as sugaria pra dentro da DLL.
option(AMPHS_PREVIEW "Build AmphsPreview.exe (menu standalone)" OFF)

if(AMPHS_PREVIEW)
    add_executable(preview
        "${MEDIA_EMBED}"
        "${AMPHS_PROJECT}/utilities/media/media.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/music_widget.cpp"
        "${AMPHS_ROOT}/preview/preview.cpp"
        "${AMPHS_ROOT}/preview/preview_stubs.cpp"
        "${AMPHS_ROOT}/preview/preview.rc"
        "${AMPHS_PROJECT}/core/rendering/impl/fonts.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/widgets.cpp"
        "${AMPHS_PROJECT}/core/features/esp/other/other.overlay.cpp"
        "${AMPHS_PROJECT}/core/features/misc/impl/economy.overlay.cpp"
        "${AMPHS_PROJECT}/core/features/misc/impl/damage_indicator.cpp"
        "${AMPHS_PROJECT}/core/features/esp/projectile/projectile.indicator.cpp"
        "${AMPHS_PROJECT}/core/features/esp/player/player.oof.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.core.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.theme.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.config.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.movement_record.cpp"
        "${AMPHS_PROJECT}/core/features/movement/impl/recorder.cpp"
        "${AMPHS_PROJECT}/core/features/movement/impl/recorder_feedback.cpp"
        "${AMPHS_PROJECT}/core/features/movement/impl/recorder_pose_share.cpp"
        "${AMPHS_PROJECT}/utilities/movement_cloud/movement_cloud.cpp"
        "${AMPHS_PROJECT}/utilities/grenade_cloud/grenade_cloud.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.list.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.input.cpp"
        "${AMPHS_PROJECT}/core/player_list.cpp"
        "${AMPHS_PROJECT}/core/player_reputation.cpp"
        "${AMPHS_PROJECT}/core/features/misc/impl/region_changer.cpp"
        "${AMPHS_PROJECT}/utilities/steam/impl/overlay.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.legitbot.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.humanizer.cpp"
        "${AMPHS_PROJECT}/core/features/combat/humanize/humanizer.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.player.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.world.cpp"
        "${AMPHS_PROJECT}/core/features/world/impl/atmosphere.cpp"
        "${AMPHS_PROJECT}/core/features/world/impl/deep_snow_level.cpp"
        "${AMPHS_PROJECT}/core/features/world/impl/sky_shader_packs.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.materials.cpp"
        "${AMPHS_PROJECT}/core/systems/impl/material_presets.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.skins.cpp"
        "${AMPHS_PROJECT}/core/features/changer/impl/sticker_images_library.cpp"
        "${AMPHS_PROJECT}/core/features/changer/impl/skin_paint.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.misc.cpp"
        "${AMPHS_PROJECT}/core/features/misc/impl/custom_pet.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.search.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/menu.lua.cpp"
        "${AMPHS_PROJECT}/core/rendering/impl/menu/lua_editor.cpp"
        "${AMPHS_PROJECT}/core/lua/impl/engine.cpp"
        "${AMPHS_PROJECT}/core/lua/impl/sandbox.cpp"
        "${AMPHS_PROJECT}/core/lua/impl/policy.cpp"
        "${AMPHS_PROJECT}/core/lua/impl/api_render.cpp"
        "${AMPHS_ROOT}/preview/preview_lua_game.cpp"
        ${AMPHS_LUA_SOURCES}
        "${AMPHS_PROJECT}/external/xdraw/xdraw.cpp"
        "${AMPHS_PROJECT}/external/xdraw/xui/xui.cpp"
        "${AMPHS_PROJECT}/external/lz4/lz4.c"
        "${AMPHS_PROJECT}/utilities/session/session.cpp"
    )

    target_include_directories(preview PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${AMPHS_PROJECT}/external/phnt"
        "${AMPHS_PROJECT}"
        "${AMPHS_ROOT}/preview"
        "${VCPKG_INSTALLED}/include"
    )

    target_compile_definitions(preview PRIVATE
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
        NDEBUG
        AMPHS_PREVIEW
    )

    set_property(TARGET preview PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

    target_compile_options(preview PRIVATE
        /W1
        /GS-
        /arch:AVX2
        $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
        /O2
    )

    target_link_directories(preview PRIVATE "${VCPKG_INSTALLED}/lib")

    target_link_libraries(preview PRIVATE
        freetype
        Synchronization
        winhttp
        d3d11
        dxgi
    )

    target_link_options(preview PRIVATE /SUBSYSTEM:WINDOWS)

    set_target_properties(preview PROPERTIES
        OUTPUT_NAME "AmphsPreview"
        RUNTIME_OUTPUT_DIRECTORY "${AMPHS_ROOT}/../bin"
    )
endif()
