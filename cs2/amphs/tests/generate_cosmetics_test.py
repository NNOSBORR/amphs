"""Exercise production attribute writes with a local, bounded engine fixture."""
from pathlib import Path
import sys
root = Path(__file__).resolve().parent.parent
source = (Path(sys.argv[1]) if len(sys.argv)>1 else root/'project/core/features/changer/impl/cosmetics.cpp').read_text(encoding='utf-8')
body = source[source.index('namespace features::changer::cosmetics {'):source.index('\n\tvoid add_keychain_entity')]
body = body.replace('memory::', 'fixture_memory::')
guns = (root/'project/core/features/changer/impl/guns.cpp').read_text(encoding='utf-8')
decision = guns[guns.index('\t\t\tconst auto material_change ='):guns.index('\n\n\t\t\t// Every actual rebuild')]
decision = decision.replace('std::chrono::steady_clock::now( )', 'now')
wrapper = '\nbool live_rebuild(features::changer::material_refresh& refresh, std::chrono::steady_clock::time_point now, bool first_apply, bool paint_wiped, bool cosmetics_ok, bool identity_ok=true, bool paint_ok=true, bool material_lost=false) {\n' + decision + '\nreturn do_rebuild;\n}\n'
out = root/'build-clangcl/tests/cosmetics_under_test.inc'
out.parent.mkdir(exist_ok=True, parents=True)
handle_block = guns[guns.index('\t\tif ( handles != this->m_weapon_handles )'):guns.index('\n\n\t\tfor ( const auto handle : handles )')]
reconcile = '\ntemplate<class State> void reconcile_handles(State& state, const std::vector<std::uint32_t>& handles) {\n' + handle_block.replace('this->', 'state.') + '\n}\n'
out.write_text(body+'\n}\n'+wrapper+reconcile,encoding='utf-8')
