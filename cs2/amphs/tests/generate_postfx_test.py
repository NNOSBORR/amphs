from pathlib import Path
root = Path(__file__).resolve().parent.parent
out = root / "build-clangcl/tests"
out.mkdir(parents=True, exist_ok=True)
header = (root / "project/core/features/world/world.hpp").read_text(encoding="utf-8")
# kill_wave + screen_fx + postfx: the passes read kill/screen snapshots, so
# their declarations come along. Their game-thread methods are not compiled;
# the fixture gets inert get() stubs (no kill, no edge effect active).
start = header.index("    class kill_wave")
end = header.index("    class smoke", start)
stubs = (
    "    inline kill_wave::snapshot kill_wave::get( ) const { return {}; }\n"
    "    inline screen_fx::snapshot screen_fx::get( ) const { return {}; }\n"
    "    inline kill_wave g_kill_wave{};\n"
    "    inline screen_fx g_screen_fx{};\n"
)
# Camera off by default (apply_kill bails, postfx_depth::prepare fails => no
# depth); the depth scenarios switch it on with a synthetic matrix.
view_stub = (
    "namespace systems {\n"
    "    struct postfx_view_stub {\n"
    "        bool cam{};\n"
    "        std::array<std::array<float, 4>, 4> mtx{};\n"
    "        bool has_camera( ) const { return cam; }\n"
    "        std::array<std::array<float, 4>, 4> matrix( ) const { return mtx; }\n"
    "        math::vector3 angles( ) const { return {}; }\n"
    "    };\n"
    "    inline postfx_view_stub g_view{};\n"
    "    // Lens rain react (on_frame_stage): sem local => idle.\n"
    "    struct postfx_local_stub { std::uintptr_t view_pawn( ) const { return 0; } };\n"
    "    struct postfx_locals_stub { postfx_local_stub get( ) const { return {}; } };\n"
    "    inline postfx_locals_stub g_local{};\n"
    "}\n"
    "#define SCHEMA( class_name, field_hash ) std::uintptr_t{ 0 }\n"
)
# Expose timing only to the fixture; GPU code and resource lifecycle are intact.
(out / "postfx_class.inc").write_text(
    "#include <utilities/math/math.hpp>\n" + view_stub +
    "namespace features::world {\n" + header[start:end].replace("private:", "public:") + stubs + "}\n",
    encoding="utf-8")
source = (root / "project/core/features/world/impl/postfx.cpp").read_text(encoding="utf-8")
source = source.replace("#include <core/settings.hpp>", "")
source = source.replace("#include <core/systems/systems.hpp>", "")
source = source.replace("#include <core/features/features.hpp>", "")
source = source.replace('#include "../world.hpp"', '#include "postfx_class.inc"')
source = source.replace('#include "postfx/', '#include "core/features/world/impl/postfx/')
(out / "postfx_under_test.inc").write_text(source, encoding="utf-8")
# Production postfx_depth.cpp in the same TU (postfx::apply calls into it).
# AMPHS_POSTFX_DEPTH_TEST skips its pch/settings/systems includes; the vertex
# shader .inc is already in from postfx.cpp (fxc headers have no guard).
depth = (root / "project/core/features/world/impl/postfx_depth.cpp").read_text(encoding="utf-8")
depth = depth.replace('#include "postfx/postfx_vs.inc"', "")
depth = depth.replace('#include "postfx/', '#include "core/features/world/impl/postfx/')
(out / "postfx_depth_under_test.inc").write_text(depth, encoding="utf-8")
