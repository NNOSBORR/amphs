from pathlib import Path
import re
import sys
import struct
import zlib
import zipfile

root = Path(__file__).resolve().parents[1]
out = root / 'build-clangcl/sky-tests'
out.mkdir(parents=True, exist_ok=True)
if '--render' in sys.argv:
    stem = 'weather_controls' if '--weather' in sys.argv else 'sky_controls'
    rgba = (out / (stem + '.rgba')).read_bytes()
    width, height = 600, 520
    assert len(rgba) == width * height * 4
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + rgba[y*width*4:(y+1)*width*4] for y in range(height))
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
    (out / (stem + '.png')).write_bytes(png + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
    print('Saved ' + stem + '.png')
    raise SystemExit(0)
source = (root / 'project/core/features/world/impl/scene.cpp').read_text(encoding='utf-8')
# Inject only the clock boundary, preserving production timing, tint and restoration.
source = source.replace('sky_lightning::current(', 'sky_lightning::intensity_at(lightning_test_seconds, ')
if '--before' in sys.argv:
    with zipfile.ZipFile(sys.argv[sys.argv.index('--before') + 1]) as backup:
        source = backup.read('scene.cpp').decode('utf-8-sig')
    # Signature adapter only: keep the old method body and failing PATTERN call.
    source = source.replace('on_sky_camera_pre (std::uintptr_t mesh_array, int mesh_count)',
                            'on_sky_camera_pre (std::uintptr_t mesh_array, int mesh_count, std::uintptr_t draw_target)')

# Use installed native bytes, not a synthetic successful layout guard.
native_path = Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\bin\win64\scenesystem.dll')
native = native_path.read_bytes()
matches = list(re.finditer(rb'\x45\x85\xc9\x0f\x8e....\x4c\x8b\xdc', native, re.DOTALL))
assert len(matches) == 1, 'Native sky entry must be unique'
entry = native[matches[0].start():matches[0].start()+256]
assert entry[0xC6:0xCA] == bytes.fromhex('48 8d 4f 30'), 'Native descriptor layout changed'
(out / 'sky_native.inc').write_text('static constexpr std::array<std::uint8_t,256> native_sky_draw{' +
                                   ','.join(str(x) for x in entry) + '};\n', encoding='utf-8')
names = ['reset_skybox_state', 'anim_stride', 'on_sky_camera_pre',
         'on_sky_camera_post', 'on_draw_skybox_array_pre', 'on_draw_skybox_array_post',
         'classify_material', 'on_draw_scene_object_array', 'on_draw_scene_object']
functions = []
for name in names:
    start = source.rfind('\n', 0, source.index('scene::' + name + ' (')) + 1
    end = source.index('\n\t}', start) + len('\n\t}')
    functions.append(source[start:end])
helpers = source[source.index('\t\tconstexpr std::array cloud_materials'):source.index('\t\t[[nodiscard]] std::filesystem::path find_skybox_directory')]
cache = source[source.index('\t\tstruct verdict_slot'):source.index('\t\t[[nodiscard]] bool is_safe_sky_texture_path')]
(out / 'sky_scene.inc').write_text('namespace features::world {\nnamespace {\n' + helpers + cache + '\n}\n' + '\n'.join(functions) + '\n}', encoding='utf-8')
menu = (root / 'project/core/rendering/impl/menu/menu.world.cpp').read_text(encoding='utf-8')
start = menu.index('xui::checkbox( "animated skybox"')
end = menu.index('xui::checkbox( "skybox color"', start)
body = menu[start:end]
assert 'memory##animsky' not in body
body = body.replace('xui::checkbox( "animated skybox", scene.skybox.animated_skybox );',
                    'xui::checkbox( "animated skybox", scene.skybox.animated_skybox ); capture_opener();')
body = re.sub(r'(xui::slider_float\( "([^"]+)"[^;]+;)',
              lambda m: m[1] + ' capture_control("' + m[2] + '");', body)
(out / 'sky_menu.inc').write_text(body, encoding='utf-8')
start = menu.index('xui::checkbox( "particles world"')
end = menu.index('xui::checkbox( "fog"', start)
body = menu[start:end].replace('xui::checkbox( "particles world", weather.enabled );',
    'xui::checkbox( "particles world", weather.enabled ); capture_opener("##weather_popup");')
body = re.sub(r'(xui::slider_float\( "([^"]+)"[^;]+;)',
    lambda m: m[1] + ' capture_control("' + m[2] + '");', body)
(out / 'weather_menu.inc').write_text(body, encoding='utf-8')
