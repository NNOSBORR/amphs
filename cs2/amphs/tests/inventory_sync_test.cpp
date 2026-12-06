#include <pch/pch.hpp>
#include <core/features/changer/loadout.hpp>
#include <iostream>

static void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    using json = nlohmann::json;
    settings::changer::skin_map_field config;
    const json legacy{{"516", {{"p", 42}, {"w", .01f}, {"cc", true}, {"c1", 0xff0000ffu},
        {"st", json::array({{{"sl", 2}, {"k", 4}, {"sc", 1.2f}}})}}}};
    config.deserialize(legacy);
    require(config.for_team(2).at(516) == config.for_team(3).at(516), "Legacy skins must migrate to both teams");
    config.for_team(2).at(516).paint_kit_id = 38;
    config.for_team(2).at(516).colors[1] = 0xff00ff00u;
    require(config.for_team(3).at(516).paint_kit_id == 42 && config.for_team(3).at(516).colors[1] == 0xff0000ffu,
        "TR edits must not affect CT");
    settings::changer::skin_map_field roundtrip;
    roundtrip.deserialize(config.serialize());
    require(roundtrip.for_team(2) == config.for_team(2) && roundtrip.for_team(3) == config.for_team(3),
        "Team skins/colors/stickers must roundtrip");
    roundtrip.for_team(2).clear();
    config.deserialize(roundtrip.serialize());
    require(config.for_team(2).empty() && config.for_team(3).size() == 1, "Empty TR must not inherit CT");

    namespace loadout = features::changer::loadout;
    loadout::clear();
    auto payload = json::array();
    for (int team = 0; team < 2; ++team) {
        auto row = json::array();
        for (std::size_t slot = 0; slot < loadout::slots.size(); ++slot)
            row.push_back({{"id", std::to_string(18000000000000000000ull + team*100 + slot)},
                {"def", int(slot) + 1}, {"paint", team ? 38 : 42}, {"wear", .01f}, {"seed", 123}});
        payload.push_back(row);
    }
    payload[0][0]["st"] = json::array({{{"sl", 2}, {"k", 4}, {"sc", 1.2f}}});
    payload[0][0]["kc"] = {{"id", 12}, {"sd", 456}, {"x", .2f}};
    payload[0][0]["image"] = "file://{images}/econ/music_kits/example.png";
    require(loadout::ingest(payload.dump()), "Complete inventory snapshot must load");
    auto first = loadout::get();
    require(first.valid && first.for_team(2)[0].skin.paint_kit_id == 38 && first.for_team(3)[0].skin.paint_kit_id == 42,
        "Native teams must remain separate");
    require(first.for_team(3)[0].id == 18000000000000000000ull, "64-bit inventory IDs must remain exact");
    require(first.for_team(3)[0].image == "econ/music_kits/example", "Native images must map to the existing VPK cache");
    require(first.for_team(3)[0].skin.stickers[2].kit == 4 && first.for_team(3)[0].skin.keychain.id == 12,
        "Native cosmetics must survive starting a menu edit");
    require(loadout::ingest(payload.dump()) && loadout::get().revision == first.revision, "Unchanged snapshot must not rebuild preview");
    auto broken = payload;
    broken[1].erase(0);
    require(!loadout::ingest(broken.dump()) && loadout::get().revision == first.revision,
        "Partial inventory must not be published as an unequip");
    broken = payload; broken[0][0]["id"] = "123oops";
    require(!loadout::ingest(broken.dump()), "Malformed IDs must be rejected");
    payload[1][0]["id"] = "18000000000000000400";
    payload[1][0]["paint"] = 100;
    require(loadout::ingest(payload.dump()) && loadout::get().revision == first.revision + 1,
        "Game equip must publish a new revision");
    require(loadout::get().for_team(3) == first.for_team(3), "Game TR update must not change CT snapshot");
    std::cout << "PASS: legacy migration, independent teams, config roundtrip, 64-bit IDs and atomic inventory snapshots\n";
}
