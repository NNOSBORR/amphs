#include <pch/pch.hpp>
#include <core/features/changer/sync_protocol.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <iostream>
#include <core/features/changer/sync_identity.hpp>
#include <map>
static void require(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
namespace fixture {
    std::map<std::uintptr_t,std::array<std::byte,2048>> regions;
    std::unordered_map<std::uint32_t,std::uintptr_t> handles;
    std::unordered_map<std::uintptr_t,features::changer::cosmetics::saved_attributes> attrs;
    int writes{},refreshes{};
    std::uintptr_t failed_capture{};
    std::size_t offset(std::uint64_t name) {
        if(name=="m_EconGloves"_hash || name=="m_AttributeManager"_hash)return 512;
        if(name=="m_Item"_hash)return 0;
        static const std::array names{
            "m_iItemDefinitionIndex"_hash,"m_iItemID"_hash,"m_iItemIDHigh"_hash,"m_iItemIDLow"_hash,
            "m_iAccountID"_hash,"m_bInitialized"_hash,"m_bDisallowSOC"_hash,"m_bRestoreCustomMaterialAfterPrecache"_hash,
            "m_nFallbackPaintKit"_hash,"m_nFallbackSeed"_hash,"m_flFallbackWear"_hash,"m_nFallbackStatTrak"_hash,"m_bNeedToReApplyGloves"_hash,"m_pWeaponServices"_hash,"m_hMyWeapons"_hash,"m_hActiveWeapon"_hash,"m_hOwnerEntity"_hash,"m_steamID"_hash};
        auto i=std::find(names.begin(),names.end(),name);require(i!=names.end(),"Unknown schema field");return 16*(i-names.begin());
    }
    std::byte* pointer(std::uintptr_t address,std::size_t size) {
        for(auto& [base,data]:regions)if(address>=base && address+size<=base+data.size())return data.data()+(address-base);
        return nullptr;
    }
}
namespace fixture_memory {
    template<class T>std::optional<T> safe_read(std::uintptr_t address){auto* p=fixture::pointer(address,sizeof(T));if(!p)return {};T out;std::memcpy(&out,p,sizeof(T));return out;}
    template<class T>bool safe_write(std::uintptr_t address,T value){auto* p=fixture::pointer(address,sizeof(T));if(!p)return false;std::memcpy(p,&value,sizeof(T));++fixture::writes;return true;}
    template<class T,class... A>void call_vfunc(A...){++fixture::refreshes;}
}
namespace systems {
 struct entities {enum class type{item};struct cached{std::uintptr_t ptr{};std::uint32_t handle{};bool handle_known{true};};};
 struct entity_mock{
  std::vector<entities::cached> items;
  std::uintptr_t lookup(std::uint32_t h){return fixture::handles[h];}
  auto get_by_type(entities::type){return items;}
 } g_entities;
}
namespace features::changer {
    struct econ_item_system {
        enum class item_category{gun,knife,glove,other};
        struct item_def{std::int16_t def_index;item_category category;};
        struct kit{std::int16_t def_index;int paint_kit_id;};
        std::vector<item_def> defs{{7,item_category::gun},{9,item_category::gun},{507,item_category::knife},{5030,item_category::glove}};
        std::vector<kit> kits{{7,180},{9,344},{507,38},{5030,10018}};
        const item_def* find_def(int d){for(auto& v:defs)if(v.def_index==d)return &v;return nullptr;}
        const auto& skins(){return kits;}
        bool find_sticker_kit(int id){return id==4;}bool find_keychain(int id){return id==37;}
    } g_econ_item_system;
    struct guns{void refresh_restored(std::uintptr_t,int){++fixture::refreshes;}};
    struct knives{void refresh_restored(std::uintptr_t,std::uintptr_t,std::uint16_t,int){++fixture::refreshes;}};
    namespace cosmetics {
        bool capture(std::uintptr_t iv,saved_attributes& out){out=fixture::attrs[iv];return iv!=fixture::failed_capture && fixture::pointer(iv,1)!=nullptr;}
        bool restore(std::uintptr_t iv,const saved_attributes& values){fixture::attrs[iv]=values;return true;}
        void add_keychain_entity(std::uintptr_t,std::uintptr_t){}
    }
}
#define SCHEMA(type,field) fixture::offset(field)
#include "sync_native_under_test.inc"

int main(){
    using namespace features::changer::synchronization;
    skin_map selected;selected[7].paint_kit_id=180;selected[5030].paint_kit_id=10018;
    require(catalog_valid(selected),"Exact weapon/glove pairs rejected");
    selected[7].paint_kit_id=344;require(!catalog_valid(selected),"Kit valid for another weapon must be rejected");
    selected[7].paint_kit_id=180;selected[5030].paint_kit_id=180;require(!catalog_valid(selected),"Gun kit must not apply to a glove");
    fixture::regions[0x10000]={};fixture::regions[0x20000]={};
    fixture::handles[101]=0x10000;fixture::handles[202]=0x20000;
    saved_item a;a.entity=0x10000;a.iv=0x10100;a.handle=101;
    saved_item b;b.entity=0x20000;b.iv=0x20100;b.handle=202;
    const auto def=fixture::offset("m_iItemDefinitionIndex"_hash),id=fixture::offset("m_iItemID"_hash);
    fixture_memory::safe_write<std::uint16_t>(a.iv+def,7);fixture_memory::safe_write<std::uint64_t>(a.iv+id,1111);
    fixture_memory::safe_write<std::uint16_t>(b.iv+def,9);fixture_memory::safe_write<std::uint64_t>(b.iv+id,2222);
    fixture::attrs[a.iv]={{"sticker slot 0 id",4}};fixture::attrs[b.iv]={{"keychain slot 0 id",37}};
    require(a.capture() && b.capture(),"Per-player snapshot failed");
    fixture_memory::safe_write<std::uint64_t>(a.iv+id,features::changer::synchronization::item_id(0,7));
    fixture_memory::safe_write<std::uint64_t>(b.iv+id,features::changer::synchronization::item_id(0,7));
    fixture::attrs[a.iv].clear();fixture::attrs[b.iv].clear();
    a.restore();require(fixture_memory::safe_read<std::uint64_t>(a.iv+id)==1111 && fixture::attrs[a.iv][0].second==4,"Original A lost");
    require(fixture_memory::safe_read<std::uint64_t>(b.iv+id)==features::changer::synchronization::item_id(0,7) && fixture::attrs[b.iv].empty(),"Restoring A changed B");
    b.restore();require(fixture_memory::safe_read<std::uint64_t>(b.iv+id)==2222,"Original B lost");
    fixture_memory::safe_write<std::uint64_t>(a.iv+id,9999);auto writes=fixture::writes;a.restore();
    require(fixture::writes==writes,"Newer native inventory must not be overwritten");
    fixture_memory::safe_write<std::uint64_t>(a.iv+id,features::changer::synchronization::item_id(0,7));fixture::handles[101]=0x20000;writes=fixture::writes;a.restore();
    require(fixture::writes==writes,"Reused handle must not receive stale writes");
    saved_item glove;glove.glove=true;glove.entity=glove.pawn=0x10000;glove.iv=0x10400;glove.pawn_handle=303;fixture::handles[303]=glove.pawn;
    require(glove.capture(),"Default glove with definition zero must be capturable");
    fixture_memory::safe_write<std::uint64_t>(glove.iv+id,features::changer::synchronization::item_id(0,7));fixture_memory::safe_write<std::uint16_t>(glove.iv+def,5030);
    glove.restore();require(fixture_memory::safe_read<std::uint16_t>(glove.iv+def)==0,"Default glove was not restored");

    require(item_id(123,7)!=item_id(456,7) && item_id(123,7)!=item_id(123,9),"Remote identities must separate owners and definitions");
    require(!is_item(0xf000000000000010ull),"Local identity must not enter the remote namespace");
    // Exercise production capture_items with a missing glove snapshot, duplicate
    // active/list entries, a stale ownership entry and an owner-cache fallback.
    for(auto base:{0x30000u,0x40000u,0x50000u,0x60000u,0x70000u})fixture::regions[base]={};
    player_state peer;peer.target.pawn=0x30000;peer.target.controller=0x40000;peer.pawn_handle=301;
    fixture::handles[301]=peer.target.pawn;fixture::handles[401]=0x50000;fixture::handles[402]=0x60000;
    fixture_memory::safe_write<std::uint64_t>(peer.target.controller+fixture::offset("m_steamID"_hash),76561197960265728ull+123);
    fixture_memory::safe_write<std::uintptr_t>(peer.target.pawn+fixture::offset("m_pWeaponServices"_hash),0x70000);
    fixture_memory::safe_write<std::uint32_t>(0x70000+fixture::offset("m_hActiveWeapon"_hash),401);
    auto list=0x70000+fixture::offset("m_hMyWeapons"_hash);
    fixture_memory::safe_write<int>(list,2);fixture_memory::safe_write<std::uintptr_t>(list+8,0x70400);
    fixture_memory::safe_write<std::uint32_t>(0x70400,401);fixture_memory::safe_write<std::uint32_t>(0x70404,402);
    const auto weapon_iv=0x50200u,cache_iv=0x60200u;
    fixture_memory::safe_write<std::uint16_t>(weapon_iv+def,7);fixture_memory::safe_write<std::uint64_t>(weapon_iv+id,7777);
    fixture_memory::safe_write<std::uint16_t>(cache_iv+def,9);fixture_memory::safe_write<std::uint64_t>(cache_iv+id,8888);
    fixture_memory::safe_write<std::uint32_t>(0x50000+fixture::offset("m_hOwnerEntity"_hash),301);
    fixture_memory::safe_write<std::uint32_t>(0x60000+fixture::offset("m_hOwnerEntity"_hash),202);
    peer.skins[7].paint_kit_id=180;peer.skins[9].paint_kit_id=344;peer.skins[5030].paint_kit_id=10018;
    fixture::failed_capture=peer.target.pawn+512;
    require(!capture_items(peer) && !peer.hands_ready && peer.weapon_handles==std::vector<std::uint32_t>{401},"Failed glove must leave the captured weapon usable and exclude foreign ownership");
    fixture_memory::safe_write<std::uint64_t>(weapon_iv+id,item_id(123,7));
    peer.skins[7].custom_colors=true;peer.skins[7].colors[0]=0xff123456;
    capture_items(peer);
    peer.originals.at(401).restore();
    require(fixture_memory::safe_read<std::uint64_t>(weapon_iv+id)==7777,"Duplicate enumeration or color edit replaced the native baseline");
    fixture_memory::safe_write<int>(list,0);fixture_memory::safe_write<std::uint32_t>(0x70000+fixture::offset("m_hActiveWeapon"_hash),0);
    fixture_memory::safe_write<std::uint32_t>(0x60000+fixture::offset("m_hOwnerEntity"_hash),301);
    systems::g_entities.items={{0x60000,402,true}};
    capture_items(peer);require(peer.weapon_handles==std::vector<std::uint32_t>{402},"Owner cache must cover a missing weapon list");
    fixture_memory::safe_write<std::uint64_t>(cache_iv+id,item_id(456,9));writes=fixture::writes;
    peer.originals.at(402).restore();require(fixture::writes==writes,"A different remote owner's override must not be restored");
    std::cout<<"Native synchronization: exact kit validation, two-player restoration, stale/native identity guards and default gloves passed\n";
}
