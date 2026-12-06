from pathlib import Path
root=Path(__file__).resolve().parents[1]
s=(root/'project/core/rendering/impl/menu/menu.skins.cpp').read_text(encoding='utf-8')
def function(name):
    start=s.index('static inline ',s.index(name)-30)
    brace=s.index('{',s.index(name,start))
    depth=1;end=brace+1
    while depth:
        if s[end]=='{':depth+=1
        elif s[end]=='}':depth-=1
        end+=1
    return s[start:end]
parts=[function(n) for n in ['draw_cosmetic_strip( const','draw_cosmetic_tile(','draw_attachment_control(']]
start=s.index('static inline void open_inventory_popup(bool customize, int slot, const xui::rect& anchor)\n')
end=s.index('static inline void draw_cosmetic_page',start)
parts.append(s[start:end])
out=root/'build-clangcl/inventory-popup-tests'
out.mkdir(parents=True,exist_ok=True)
(out/'inventory_popup_body.inc').write_text('\n'.join(parts),encoding='utf-8')
