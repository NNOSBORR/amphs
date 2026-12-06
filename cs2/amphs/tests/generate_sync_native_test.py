from pathlib import Path
root=Path(__file__).resolve().parent.parent
s=(root/'project/core/features/changer/impl/synchronization.cpp').read_text(encoding='utf-8')
catalog=s[s.index('bool catalog_valid('):s.index('// Save values,')]
saved=s[s.index('struct saved_item {'):s.index('struct player_state {')]
capture=s[s.index('bool wants('):s.index('\n}\n\nconst char* status()')]
player='''struct player_state {
    struct {std::uintptr_t pawn{},controller{};} target;
    std::uint32_t pawn_handle{};
    skin_map skins;
    bool hands_ready{};
    std::vector<std::uint32_t> weapon_handles;
    std::unordered_map<std::uint32_t,saved_item> originals;
};
'''
(root/'build-clangcl/tests/sync_native_under_test.inc').write_text(
    'namespace features::changer::synchronization {\n'+catalog+(saved+player+capture).replace('memory::','fixture_memory::')+'\n}',encoding='utf-8')
