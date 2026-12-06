#pragma once
#include <core/features/changer/loadout.hpp>
#include <core/features/changer/sync_protocol.hpp>

namespace features::changer::synchronization {
// A sticker made from the user's own image (sticker_images) only exists on this
// machine: its local kit id is never published.
inline void strip_local_only(settings::changer::applied_skin& skin) {
    for(auto& sticker:skin.stickers) if(sticker.custom()) sticker={};
}

// The inventory is authoritative. Menu override maps are not an equipment list:
// equipping an existing item, or doing so with the menu closed, can leave them empty.
template<class FindDefinition, class FindLocalSkin>
nlohmann::json inventory_snapshot(const changer::loadout::snapshot& inventory,
    FindDefinition find_definition, FindLocalSkin find_local_skin) {
    nlohmann::json result={{"ct",nlohmann::json::object()},{"t",nlohmann::json::object()},
        {"agents",{{"ct",0},{"t",0}}}};
    for(int team:{3,2}) {
        skin_map skins;
        const char* key=team==3?"ct":"t";
        for(std::size_t slot=0;slot<changer::loadout::slots.size();++slot) {
            const auto& item=inventory.for_team(team)[slot];
            if(!item.id || !item.def) continue;
            // Definition lookup returns 1=gun, 2=knife, 3=glove, 4=agent.
            const int kind=find_definition(item.def,team);
            if(kind==4 && slot==15) {result["agents"][key]=item.def;continue;}
            if(!((kind==1 && slot<15)||(kind==2 && slot==17)||(kind==3 && slot==16))) continue;
            auto skin=item.skin;
            settings::changer::applied_skin local;
            // Full local cosmetics retain custom colors, stickers and charms even
            // when the Panorama API cannot report those attributes.
            if(find_local_skin(item.id,local)) skin=local;
            strip_local_only(skin);
            skins.insert_or_assign(item.def,skin);
        }
        result[key]=encode_map(skins);
    }
    return result;
}

// What the local player actually sees is the inventory with the menu overrides
// on top (guns/knives/gloves read settings::g_changer.skins, agents read
// settings::g_changer.agents). Publish that, or peers only get default items.
// Mirrors the local appliers: a gun override counts only with a paint kit or
// cosmetics; the first knife/glove in the map replaces the equipped one.
template<class FindDefinition>
void apply_overrides(nlohmann::json& snapshot, int team, const skin_map& overrides,
    std::int16_t agent, FindDefinition find_definition) {
    const char* key=team==3?"ct":"t";
    skin_map skins;
    if(!decode_map(snapshot[key],skins)) return;
    bool knife{},glove{};
    for(const auto& [def,local]:overrides) {
        auto skin=local;
        strip_local_only(skin);
        const int kind=find_definition(def,team);
        if(kind==1) {
            if(skin.paint_kit_id==0 && !skin.has_cosmetics()) continue;
            if(skins.size()>=96 && !skins.contains(def)) continue;
            skins.insert_or_assign(def,skin);
        } else if((kind==2 && !knife) || (kind==3 && !glove)) {
            (kind==2?knife:glove)=true;
            std::erase_if(skins,[&](const auto& entry){return find_definition(entry.first,team)==kind;});
            skins.insert_or_assign(def,skin);
        }
    }
    snapshot[key]=encode_map(skins);
    if(agent>0 && find_definition(agent,team)==4) snapshot["agents"][key]=agent;
}
}
