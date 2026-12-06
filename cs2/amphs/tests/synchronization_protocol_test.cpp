#include <pch/pch.hpp>
#include <core/features/changer/sync_protocol.hpp>
#include <core/features/changer/sync_snapshot.hpp>
#include <fstream>
#include <iostream>

void require(bool ok,const char* why) {if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
int main() {
    using namespace features::changer::synchronization;
    settings::changer::skin_map_field source;
    auto& gun=source.data[7];gun.paint_kit_id=180;gun.wear=.23f;gun.seed=321;
    gun.custom_colors=true;gun.colors[0]=0xff00ff00;
    for(int i=0;i<5;++i){auto& s=gun.stickers[i];s.enabled=true;s.kit=4+i;s.offset_x=.1f;s.scale=1.5f;s.rotation=30.f;}
    gun.keychain={true,37,42,1.f,2.f,3.f};
    auto& glove=source.data[5030];glove.paint_kit_id=10018;glove.wear=.1f;glove.seed=123;
    source.data[507].paint_kit_id=38;
    source.t_data=source.data;source.t_data[7].paint_kit_id=44;source.t_data[5030].paint_kit_id=10019;
    const auto payload=source.serialize();loadout decoded;
    require(decode_loadout(payload,decoded),"Complete payload rejected");
    require(decoded.ct==source.data && decoded.t==source.t_data,"CT/T, IDs, colors or attachments changed in transit");
    std::ofstream("synchronization_fixture.json")<<payload.dump();
    auto invalid=payload;invalid["ct"]["65543"]=invalid["ct"]["7"];invalid["ct"].erase("7");
    require(!decode_loadout(invalid,decoded),"Narrowed weapon ID accepted");
    invalid=payload;invalid["ct"]["7"]["st"][1]["sl"]=0;
    require(!decode_loadout(invalid,decoded),"Duplicate sticker slot accepted");
    invalid=payload;invalid["ct"]["7"]["w"]=-1;
    require(!decode_loadout(invalid,decoded),"Negative wear accepted");
    invalid=payload;invalid["ct"]["7"]["p"]="180";
    require(!decode_loadout(invalid,decoded),"String paint ID accepted");
    invalid=payload;invalid["ct"]["7"]["kc"]["x"]=std::numeric_limits<float>::infinity();
    require(!decode_loadout(invalid,decoded),"Nonfinite charm accepted");
    require(decoded.ct==source.data,"Rejected packet changed published loadout");
    require(decode_loadout({{"ct",nlohmann::json::object()},{"t",nlohmann::json::object()}},decoded) && decoded.ct.empty(),"Unequip snapshot failed");
    require(steam_id("76561198000000001")==76561198000000001ull && !steam_id("76561198000000001x") && !steam_id("-1"),"Steam ID parsing failed");
    auto v2=payload;v2["agents"]={{"ct",5300},{"t",5301}};
    require(decode_loadout(v2,decoded) && decoded.agent(3)==5300 && decoded.agent(2)==5301,"Agent CT/T lost");
    v2["agents"]["t"]=-1;require(!decode_loadout(v2,decoded),"Negative agent accepted");
    v2["agents"]["t"]="5301";require(!decode_loadout(v2,decoded),"String agent accepted");
    // Regression: the host WAF 403s bodies repeating UINT_MAX; unset colors stay off the wire.
    skin_map plain;for(int d=1;d<=40;++d)plain[static_cast<std::int16_t>(d)].paint_kit_id=0;
    const auto wire=encode_map(plain);
    require(wire.dump().find("4294967295")==std::string::npos,"Unset colors still published");
    skin_map back;require(decode_map(wire,back) && back==plain,"Sparse colors did not round-trip");
    require(decode_map(settings::changer::skin_map_field::encode(plain),back) && back==plain,"Legacy full colors rejected");
    // Accessories ride along with the loadout.
    auto acc=v2;acc["agents"]={{"ct",5300},{"t",5301}};
    accessories worn{2,1,{1.5f,5.f,0.f,1.f,10.f,-20.f,0.f},{1.f,1.5f,0.f,0.f,0.f,0.f,0.f}};
    acc["acc"]=encode_accessories(worn);
    require(decode_loadout(acc,decoded) && decoded.acc==worn,"Accessories lost");
    auto bad=acc;bad["acc"]["h"]=-1;require(!decode_loadout(bad,decoded),"Negative hat accepted");
    bad=acc;bad["acc"]["hf"][0]=9.f;require(!decode_loadout(bad,decoded),"Oversized hat accepted");
    bad=acc;bad["acc"]["hf"].erase(0);require(!decode_loadout(bad,decoded),"Short fit accepted");
    bad=acc;bad["extra"]=1;require(!decode_loadout(bad,decoded),"Unknown loadout key accepted");
    require(decode_loadout(payload,decoded) && !decoded.acc.any(),"Missing accessories not empty");
    // Regression: both knives are equipped even when the menu override map is empty.
    features::changer::loadout::snapshot inventory;inventory.valid=true;
    for(int t=0;t<2;++t) {
        auto& items=inventory.teams[t];
        items[17].id=100+t;items[17].def=507;items[17].skin.paint_kit_id=38+t;
        items[16].id=200+t;items[16].def=5030;items[16].skin.paint_kit_id=10018+t;
        items[15].id=300+t;items[15].def=5300+t;
        items[0].id=400+t;items[0].def=7;items[0].skin=gun;
    }
    const auto actual=inventory_snapshot(inventory,[](int def,int){return def==507?2:def==5030?3:def>=5300?4:1;},
        [&gun](std::uint64_t id,settings::changer::applied_skin& s){if(id==101){s=gun;s.paint_kit_id=39;return true;}return false;});
    require(decode_loadout(actual,decoded),"Native inventory snapshot invalid");
    require(decoded.ct.at(507).paint_kit_id==38 && decoded.t.at(507).paint_kit_id==39,"Equipped CT/T knives lost with empty overrides");
    require(decoded.t.at(507).custom_colors && decoded.t.at(507).stickers==gun.stickers && decoded.t.at(507).keychain==gun.keychain,"Local cosmetics lost through inventory sync");
    require(decoded.t.at(5030).paint_kit_id==10019 && decoded.t.at(7)==gun && decoded.t_agent==5301,"Gloves, guns or agent missing");
    inventory.teams[1][17]={};
    const auto unequipped=inventory_snapshot(inventory,[](int def,int){return def==507?2:def==5030?3:def>=5300?4:1;},[](auto,auto&){return false;});
    require(!unequipped["t"].contains("507") && unequipped["ct"].contains("507"),"Unequip did not stay scoped to team");
    // Regression: menu overrides (what the local player sees) must be published.
    {
        const auto kind=[](int def,int){return def==507||def==508?2:def==5030||def==5028?3:def>=5300?4:1;};
        features::changer::loadout::snapshot inv;inv.valid=true;
        auto& ct=inv.teams[0];
        ct[0].id=1;ct[0].def=7; ct[1].id=2;ct[1].def=9;
        ct[17].id=3;ct[17].def=508;ct[17].skin.paint_kit_id=577;
        ct[16].id=4;ct[16].def=5028; ct[15].id=5;ct[15].def=5300;
        auto snap=inventory_snapshot(inv,kind,[](auto,auto&){return false;});
        skin_map menu;
        menu[7].paint_kit_id=180;          // painted gun: published
        menu[9].paint_kit_id=0;            // empty gun entry: ignored like guns.cpp
        menu[507].paint_kit_id=38;         // knife replaces the equipped M9
        menu[5030].paint_kit_id=10018;     // glove replaces default gloves
        apply_overrides(snap,3,menu,5305,kind);
        loadout out;require(decode_loadout(snap,out),"Override snapshot invalid");
        require(out.ct.at(7).paint_kit_id==180 && out.ct.at(9).paint_kit_id==0,"Gun overrides wrong");
        require(!out.ct.contains(508) && out.ct.at(507).paint_kit_id==38,"Knife override not published");
        require(!out.ct.contains(5028) && out.ct.at(5030).paint_kit_id==10018,"Glove override not published");
        require(out.ct_agent==5305,"Agent override not published");
        apply_overrides(snap,3,{},0,kind);require(decode_loadout(snap,out) && out.ct_agent==5305,"Empty menu changed snapshot");
    }
    std::cout<<"Synchronization protocol: passed\n";
}
