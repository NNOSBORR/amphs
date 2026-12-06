"""Exercise the production lifecycle, settings and menu at their engine/UI boundaries."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
out = root / 'build-clangcl/local-accessories-tests'
out.mkdir(parents=True, exist_ok=True)
source = (root/'project/core/features/misc/impl/local_accessories.cpp').read_text(encoding='utf-8')
(out/'local_accessories_impl.inc').write_text(re.sub(r'^#include[^\n]*\n', '', source, flags=re.M), encoding='utf-8')
menu = (root/'project/core/rendering/impl/menu/menu.player.cpp').read_text(encoding='utf-8')
start = menu.index('\t\t\tif ( xui::begin_child( "##local_accessories"')
brace = menu.index('{', start)
depth, end = 1, brace + 1
while depth:
    depth += (menu[end] == '{') - (menu[end] == '}')
    end += 1
body = menu[start:end]
body = body.replace('xui::checkbox( "accessories", accessories.enabled );', 'xui::checkbox( "accessories", accessories.enabled ); capture("enabled");')
body = body.replace('fit_popup( "##local_hat_fit", accessories.hat_fit );', 'capture("hat"); fit_popup( "##local_hat_fit", accessories.hat_fit );')
body = body.replace('fit_popup( "##local_eyewear_fit", accessories.eyewear_fit );', 'capture("eyewear"); fit_popup( "##local_eyewear_fit", accessories.eyewear_fit );')
body = body.replace('xui::slider_float( "size", fit.scale, 0.25f, 3.0f, "%.2fx" );', 'xui::slider_float( "size", fit.scale, 0.25f, 3.0f, "%.2fx" ); capture("size");')
(out/'local_accessories_ui.inc').write_text(body, encoding='utf-8')
print('Extracted production local accessory lifecycle and menu')
