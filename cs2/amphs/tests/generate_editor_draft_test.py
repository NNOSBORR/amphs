from pathlib import Path
root=Path(__file__).resolve().parents[1]
s=(root/'project/core/rendering/impl/menu/menu.skins.cpp').read_text(encoding='utf-8')
def function(marker):
 start=s.index(marker); brace=s.index('{',start); depth=1; end=brace+1
 while depth:
  depth += (s[end]=='{')-(s[end]=='}'); end+=1
 return s[start:end]
parts=[s[s.index('inline settings::changer::skin_map_field::map_type editor_skins'):s.index('[[nodiscard]] static inline const settings::changer::applied_skin& skin_view')]]
for marker in ['[[nodiscard]] static inline const settings::changer::applied_skin& skin_view( std::int16_t def )','[[nodiscard]] static inline settings::changer::applied_skin& skin_edit( std::int16_t def )','static inline void finish_cosmetic_edit( )']:
 parts.append(function(marker))
out=root/'build-clangcl/attachment-tests/editor_draft_body.inc';out.parent.mkdir(parents=True,exist_ok=True);out.write_text('\n'.join(parts),encoding='utf-8')

# Native placement and the actual Add-item validation must preserve model-space
# coordinates, including values outside the old slider range.
native = function('static inline void native_place_session(')
inventory=(root/'project/core/features/changer/impl/inventory_skins.cpp').read_text(encoding='utf-8')
validation=inventory[inventory.index('    auto& charm = skin.keychain;'):inventory.index('    // Native indices verified')]
item=(root/'project/core/features/preview/impl/preview_item.cpp').read_text(encoding='utf-8')
writer=item[item.index('\t\tclass proto_writer'):item.index('\n\t\tvoid add_sticker')]
keychain=item[item.index('\t\tvoid add_keychain'):item.index('\n\t\t[[nodiscard]] bool has_complex_cosmetics')]
(out.parent/'charm_placement_body.inc').write_text(native+'\n'+
    'bool validate_charm(settings::changer::applied_skin& skin) {\n'+validation+'\nreturn true;\n}\n'+writer+'\n'+keychain,encoding='utf-8')
