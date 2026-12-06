from pathlib import Path
root=Path(__file__).resolve().parents[1]
s=(root/'project/core/rendering/impl/menu/menu.misc.cpp').read_text(encoding='utf-8')
a=s.index('\t\tif ( subtab == 0 )');b=s.index('\n\t}\n',a)
out=root/'build-clangcl/movement-ui'
out.mkdir(parents=True,exist_ok=True)
a=s.index('constexpr const char* screen_fx_styles');b=s.index('static_assert',a)
(out/'movement_screen_styles.inc').write_text(s[a:b],encoding='utf-8')
a=s.index('\t\tif ( subtab == 0 )');b=s.index('\n\t}\n',a)
body=s[a:b].replace('xui::checkbox(label,output.enabled);','xui::checkbox(label,output.enabled); capture_row(label,id);')
body=body.replace('xui::slider_float("Volume",output.volume,1.f,100.f,"%.0f%%");','xui::slider_float("Volume",output.volume,1.f,100.f,"%.0f%%"); capture_volume(label);')
body=body.replace('xui::checkbox( "edgebug", mov.edgebug );','xui::checkbox( "edgebug", mov.edgebug ); capture_row("Edge assist","##edgebug_popup");')
body=body.replace('xui::checkbox( "edge indicator##eb", mov.edgebug_indicator );','xui::checkbox( "edge indicator##eb", mov.edgebug_indicator ); capture_volume("Edge indicator");')
body=body.replace('xui::checkbox( "status##eb", mov.edgebug_readout );','xui::checkbox( "status##eb", mov.edgebug_readout ); capture_volume("Edge status");')
# Texture must be reachable through the actual checkbox, popup and bind.
# 2026-10-15: texture bug back in the menu (checkbox only, no popup).
# 2026-10-17: texture bug hidden again (features::k_hide_texture_bug gates the checkbox).
# 2026-10-31: back as the wall strafe, with a popup (magic, distance).
assert 'if constexpr ( !features::k_hide_texture_bug )' in body and 'xui::checkbox( "texture bug", mov.texture_bug )' in body and 'begin_popup( "##texture_bug_popup"' in body and 'begin_popup( "##pixel_surf_popup"' not in body
(out/'movement_ui.inc').write_text(body,encoding='utf-8')

# Exercise production sidebar/subtab hitboxes, keeping account/network UI outside the fixture.
core=(root/'project/core/rendering/impl/menu/menu.core.cpp').read_text(encoding='utf-8')
a=core.index('\t\tstatic constexpr const char* k_tab_names[')
b=core.index('        this->try_load_user_avatar( );',a)
nav=core[a:b].replace('const auto hovered = normal_interactive && input.in_rect( btn );',
    'nav_bounds[k_tab_names[i]]=btn; const auto hovered = normal_interactive && input.in_rect( btn );')
a=core.index('        const auto& def = k_subtab_defs[ this->m_tab ];',b)
b=core.index('\t\tconst auto popup_id =',a)
sub=core[a:b].replace('const auto hovered = normal_interactive && input.in_rect( btn );',
    'nav_bounds[def.names[i]?def.names[i]:"weapon"]=btn; const auto hovered = normal_interactive && input.in_rect( btn );')
(out/'movement_nav.inc').write_text(nav+sub,encoding='utf-8')
a=core.index('constexpr auto tab_movement =')
b=core.index(';',a)+1
(out/'movement_icon.inc').write_text(core[a:b],encoding='utf-8')
