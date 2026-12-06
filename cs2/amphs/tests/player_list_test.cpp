#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>
#define private public
#include <core/rendering/rendering.hpp>
#undef private
// Compile production storage, parsers and UI. Only game/Steam boundaries are stubbed.
#include "../project/core/player_list.cpp"
#include "../project/core/player_reputation.cpp"
// Exercise the actual copy helper without overwriting the user's clipboard.
// This boundary models Win32 ownership (NULL owner fails on SetClipboardData).
namespace clipboard_fixture {
HWND owner{};
HANDLE text{};
bool busy{}, fail_set{}, opened{};
BOOL open(HWND window){if(busy)return FALSE;owner=window;opened=true;return TRUE;}
BOOL empty(){if(!opened)return FALSE;if(text){GlobalFree(text);text=nullptr;}return TRUE;}
HANDLE set(UINT format,HANDLE data){if(!opened || !owner || fail_set || format!=CF_UNICODETEXT)return nullptr;text=data;return data;}
BOOL close(){opened=false;return TRUE;}
std::wstring read(){if(!text)return {};const auto p=static_cast<const wchar_t*>(GlobalLock(text));std::wstring result=p?p:L"";if(p)GlobalUnlock(text);return result;}
}
#define OpenClipboard clipboard_fixture::open
#define EmptyClipboard clipboard_fixture::empty
#define SetClipboardData clipboard_fixture::set
#define CloseClipboard clipboard_fixture::close
#include "../project/core/rendering/impl/menu/menu.list.cpp"
#undef OpenClipboard
#undef EmptyClipboard
#undef SetClipboardData
#undef CloseClipboard
#include "../project/core/rendering/impl/menu/menu.input.cpp"
void rendering::menu::apply_saved_cursor(){}
namespace input_fixture {
std::array<std::uintptr_t,77> vtable{};
struct input_system {std::uintptr_t table{};std::array<char,76> pad{};std::uint8_t relative{1};} input;
static_assert(offsetof(input_system,relative)==84);
void __fastcall set_mode(std::uintptr_t object,bool relative){reinterpret_cast<input_system*>(object)->relative=relative;}
bool steam_previous_mode{};
}
namespace steam {
std::string opened_url;
bool overlay_available=true;
bool open_overlay_web_page(const char* url){if(!overlay_available)return false;opened_url=url;input_fixture::steam_previous_mode=input_fixture::input.relative;return true;}
int friends::get_medium_friend_avatar(std::uint64_t){return 0;}
bool utils::get_image_size(int,std::uint32_t*,std::uint32_t*){return false;}
bool utils::get_image_rgba(int,std::uint8_t*,int){return false;}
}
using Microsoft::WRL::ComPtr;
void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
#include "custom_vote_test.hpp"
int main() {
    constexpr std::uint64_t id=76561197960278073ULL, other=id+1;
    rendering::g_context.m_window=reinterpret_cast<HWND>(0x1234);
    require(rendering::list_ui::copy("76561197960278073") && clipboard_fixture::read()==L"76561197960278073",
        "Copy provides renderer window ownership and transfers exact SteamID");
    require(clipboard_fixture::owner==rendering::g_context.get_window() && !clipboard_fixture::opened,"Clipboard owner and close");
    require(rendering::list_ui::copy("\xe6\xb5\x8b\xe8\xaf\x95") && clipboard_fixture::read()==L"\u6d4b\u8bd5","UTF-8 converts to Unicode");
    clipboard_fixture::busy=true;require(!rendering::list_ui::copy("blocked"),"Busy clipboard reports failure");clipboard_fixture::busy=false;
    clipboard_fixture::fail_set=true;require(!rendering::list_ui::copy("failed") && !clipboard_fixture::opened,"Failed transfer closes clipboard");clipboard_fixture::fail_set=false;
    rendering::g_context.m_window=nullptr;require(!rendering::list_ui::copy("no owner"),"Missing window fails without clearing clipboard");
    rendering::g_context.m_window=reinterpret_cast<HWND>(0x1234);
    require(player_list::valid_id(id) && !player_list::valid_id(0) && !player_list::valid_id(UINT64_MAX),"Steam account validation");
    require(player_list::steam3(id)=="[U:1:12345]","SteamID3 conversion");
    require(player_list::profile_url(0,true).empty(),"Bots cannot open external URLs");
    require(player_list::profile_url(id,true)=="https://csrep.gg/player/76561197960278073","CSREP numeric profile URL");
    // Production mouse acquisition and handoff, including a swallowed button-up.
    input_fixture::vtable[76]=reinterpret_cast<std::uintptr_t>(&input_fixture::set_mode);
    input_fixture::input.table=reinterpret_cast<std::uintptr_t>(input_fixture::vtable.data());
    addresses::globals::input_system=reinterpret_cast<std::uintptr_t>(&input_fixture::input);
    rendering::menu input_menu;
    input_menu.sync_mouse_capture();
    require(input_fixture::input.relative==0 && input_menu.m_mouse_captured,"Initial already-open menu captures original relative mode");
    auto& input_ctx=xui::ctx();input_ctx.input.mouse_down=true;input_ctx.active_window=123;
    input_ctx.child_scroll_cache[42].scroll=80;input_ctx.child_scroll_cache[42].scrollbar_dragging=true;
    require(input_menu.open_profile_overlay(player_list::profile_url(id,true).c_str()),"Profile handoff succeeds");
    require(input_fixture::steam_previous_mode && input_fixture::input.relative && !input_menu.m_mouse_captured && !input_menu.m_open,"Game relative mode restored BEFORE Steam saves its return state");
    require(!input_ctx.input.mouse_down && !input_ctx.active_window && !input_ctx.child_scroll_cache[42].scrollbar_dragging && input_ctx.child_scroll_cache[42].scroll==80,"Lost button-up cancels drag without resetting scroll");
    input_menu.m_open=true;input_menu.sync_mouse_capture();steam::overlay_available=false;
    require(!input_menu.open_profile_overlay(player_list::profile_url(id,true).c_str()) && input_menu.m_open && input_fixture::input.relative==0,"Failed overlay reacquires menu input");
    input_menu.m_open=false;input_menu.sync_mouse_capture();steam::overlay_available=true;
    input_fixture::input.relative=0;input_menu.m_open=true;input_menu.sync_mouse_capture();input_menu.m_open=false;input_menu.sync_mouse_capture();
    require(input_fixture::input.relative==0,"Existing absolute mode in game menus is preserved");
    addresses::globals::input_system=0;input_ctx.child_scroll_cache.clear();
    rendering::menu late_menu;late_menu.sync_mouse_capture();require(!late_menu.m_mouse_captured,"Missing input interface delays acquisition");
    input_fixture::input.relative=1;addresses::globals::input_system=reinterpret_cast<std::uintptr_t>(&input_fixture::input);
    late_menu.sync_mouse_capture();require(late_menu.m_mouse_captured && !input_fixture::input.relative,"Already-open menu acquires when input interface becomes ready");
    late_menu.m_open=false;late_menu.sync_mouse_capture();addresses::globals::input_system=0;
    player_list::preferences pref;pref.cheater=true;pref.whitelist=true;pref.disable_visuals=true;pref.alias="Fixture \xe6\xb5\x8b\xe8\xaf\x95";pref.color=0xffabcdef;
    require(player_list::set(id,pref),"Save to isolated registry");
    player_list::saved.clear();player_list::loaded=false;
    auto restored=player_list::get(id);
    require(restored.cheater && restored.whitelist && restored.disable_visuals && restored.alias==pref.alias && restored.color==pref.color,"Actual registry roundtrip / UTF-8");
    require(player_list::get(other).empty(),"Preferences never bleed between Steam accounts");
    require(!player_list::set(0,pref),"Bot settings cannot persist");
    require(player_list::reset_all(),"Reset all writes database");
    player_list::saved.clear();player_list::loaded=false;require(player_list::get(id).empty(),"Reset survives reload");
    const wchar_t corrupt[]=L"{bad-json";
    RegSetKeyValueW(HKEY_CURRENT_USER,player_list::registry_path,L"Players",REG_SZ,corrupt,sizeof(corrupt));
    player_list::loaded=false;require(player_list::get(id).empty(),"Invalid storage ignored");
    require(!player_list::set(id,pref),"Unreadable original must not be overwritten");
    wchar_t still[32]{};DWORD size=sizeof(still);
    RegGetValueW(HKEY_CURRENT_USER,player_list::registry_path,L"Players",RRF_RT_REG_SZ,nullptr,still,&size);
    require(std::wstring(still)==corrupt,"Original invalid database preserved");
    RegDeleteTreeW(HKEY_CURRENT_USER,player_list::registry_path);
    player_list::status.clear();player_list::loaded=false;

    using json=nlohmann::json;using state=player_reputation::state;
    json network={{"steamid",std::to_string(id)},{"csrep",nullptr},{"communities",json::object()},
        {"fetchedAt","2026-09-22T12:00:00Z"},{"trust",{{"score",100},{"level","trusted"},{"provisional",true},
        {"calculation",{{"factors",json::array()}}}}}};
    require(player_reputation::parse(id,network.dump()).status==state::no_data,"Total upstream outage cannot become 100% trusted");
    network["communities"]["fixture.example"]={{"reports",2}};
    network["trust"]["score"]=45;network["trust"]["level"]="caution";
    network["trust"]["calculation"]["factors"].push_back({{"label","Reports received"},{"count",2},{"penalty",4}});
    auto rep=player_reputation::parse(id,network.dump());
    require(rep.status==state::ready && rep.score==45 && rep.factors.size()==1,"Documented TrustNetwork response");
    require(!player_list::get(id).cheater,"External reputation cannot modify manual cheater flag");
    require(player_reputation::parse(other,network.dump()).status==state::unavailable,"Cross-player response rejected");
    network["trust"]["score"]=101;require(player_reputation::parse(id,network.dump()).status==state::unavailable,"Out of range score rejected");
    require(player_reputation::parse(id,"<html>526</html>").status==state::unavailable,"HTTP error body rejected");
    require(player_reputation::parse(id,std::string(1024*1024+1,'x')).status==state::unavailable,"Oversize response rejected");
    json direct={{"status","OK"},{"result",{{"id",std::to_string(id)},{"redacted",false},{"cs2_hours",1500},
        {"reputation",{{"undocumented",999}}},{"refreshed_at",nullptr},{"autoflag",nullptr},{"bans",json::array()}}}};
    direct["result"]["ranks"]={{"premier",{{"current",20000},{"peak",25000}}},{"private",{{"current",nullptr},{"peak",nullptr}}}};
    auto direct_rep=player_reputation::parse_csrep(id,direct.dump());
    require(direct_rep.ranks.size()==1 && direct_rep.status==state::ready && direct_rep.hours==1500 && direct_rep.score==-1 && !direct_rep.autoflag,"v2 opaque reputation must not turn into invented score");
    require(direct_rep.premier_elo==20000,"Documented CSREP Premier rank available to identity panel");
    direct["result"]["autoflag"]={{"id","test-flag"}};
    direct["result"]["bans"].push_back({{"source","STEAM"},{"type","VAC"},{"deleted_at",nullptr},{"ends_at",nullptr}});
    direct["result"]["bans"].push_back({{"source","FACEIT"},{"type","BAN"},{"deleted_at","2026-01-01"}});
    direct_rep=player_reputation::parse_csrep(id,direct.dump());
    require(direct_rep.autoflag && direct_rep.factors.size()==1,"Autoflag and non-deleted provider records");
    direct["result"]["redacted"]=true;require(player_reputation::parse_csrep(id,direct.dump()).status==state::no_data,"Redacted profile is unknown");
    require(player_reputation::parse_csrep(other,direct.dump()).status==state::unavailable,"v2 identity binding");
    player_list::entry a{id,id,"Professional (demo)",3,30,false,true,true};
    player_list::entry b{other,other,"Teammate (demo)",2,41,false,false,false};
    require(rendering::list_ui::premier_text(a,{})=="Premier rating: unavailable","Missing rating is not unranked");
    a.premier_rating=0;require(rendering::list_ui::premier_text(a,{})=="Premier rating: unranked","Confirmed zero rating is unranked");
    a.premier_rating=15000;require(rendering::list_ui::premier_text(a,direct_rep)=="Premier rating: 15000","Current match rating takes priority over cached API");
    a.premier_rating=-1;direct_rep.premier_elo=20000;
    require(rendering::list_ui::premier_text(a,direct_rep)=="Premier rating: 20000 (CSREP)","Cached Premier rating labels its source");
    player_list::players={a,b};player_list::collected=std::chrono::steady_clock::now();
    require(player_list::snapshot().size()==2,"Roster publishes live and dead controllers");
    require(player_vote::request(id) && player_vote::take()==id && !player_vote::take(),"Vote request consumed exactly once for selected identity");
    player_vote::receive("amphs_vote:"+std::to_string(other)+":sent");
    require(player_vote::feedback(id)=="Checking vote eligibility...","Wrong-player vote callback rejected");
    player_vote::receive("amphs_vote:"+std::to_string(id)+":ineligible");
    require(player_vote::feedback(id).find("not eligible")!=std::string::npos && !player_vote::request(id),"Native ineligibility and request cooldown");
    player_vote::clear();require(!player_vote::take() && !player_vote::request(id+99),"Map clear cancels queued votes; absent identity rejected");
    require(player_vote::request(id),"Fresh vote request allowed");player_vote::expires=std::chrono::steady_clock::now()-std::chrono::seconds(1);
    require(!player_vote::take() && player_vote::feedback(id).find("expired")!=std::string::npos,"Delayed game-thread vote cannot execute after expiry");player_vote::clear();
    std::ofstream("player_vote.js")<<player_vote::script(id);
    test_custom_vote(id);
    player_list::collected-=std::chrono::seconds(3);require(player_list::snapshot().empty(),"Stale roster discarded");
    player_list::clear();require(player_list::snapshot().empty(),"Map shutdown clears roster");

    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> graphics;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&graphics)),"WARP");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=800;desc.Height=580;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    graphics->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT viewport{0,0,800,580,0,1};graphics->RSSetViewports(1,&viewport);
    require(xdraw::initialize(device.Get(),graphics.Get()),"xdraw");xdraw::set_viewport_size(800,580);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font!=nullptr,"Font");
    auto& c=xui::ctx();rendering::menu menu;
    std::uintptr_t players_scroll_id{},information_scroll_id{};
    menu.m_x=20;menu.m_y=20;menu.m_body_x=20+164+tokens::pad;menu.m_body_y=20+52+tokens::pad;
    menu.m_body_w=760-164-tokens::pad*2;menu.m_body_h=540-52-tokens::pad*2;
    rendering::list_ui::auto_check=false;rendering::list_ui::selected=id;
    player_list::players={a,b,{0,0x8000000000000042,"DemoRecorder",1,-1,false,false,false}};
    pref.whitelist=false;pref.disable_visuals=false;pref.alias="";player_list::set(id,pref);
    player_reputation::cache[id]={rep,std::chrono::steady_clock::now()+std::chrono::hours(1)};
    const float clear[]={.025f,.025f,.03f,1};
    auto frame=[&](float mx=0,float my=0,bool click=false,std::wstring_view typed={}) {
        player_list::collected=std::chrono::steady_clock::now();
        graphics->ClearRenderTargetView(rtv.Get(),clear);xdraw::begin_frame(true);xdraw::push_font(font);
        c.input={};c.input.mouse_x=mx;c.input.mouse_y=my;c.input.mouse_clicked=click;c.input.mouse_down=click;
        for(const auto ch:typed)c.input.push_char(ch);
        xui::begin();float x=20,y=20,w=760,h=540;
        if(xui::begin_window("List test",x,y,w,h)) {
            auto& dl=xui::draw::current();dl.text(40,44,"AMPHS",tokens::col_text);
            dl.text(40,330,"List",tokens::col_accent);players_scroll_id=xui::make_id("players");information_scroll_id=xui::make_id("information");menu.draw_list(0);xui::end_window();
        }
        xui::end();xdraw::pop_font();xdraw::end_frame();
    };
    for(int i=0;i<30;++i){frame();Sleep(8);}
    require(rendering::list_ui::selected==id,"Selected Steam account retained");
    const auto copy64=rendering::list_ui::control_bounds.at("copy_SteamID64");
    frame(copy64.x+10,copy64.y+10,true);frame();
    require(clipboard_fixture::read()==std::to_wstring(id) && rendering::list_ui::feedback=="SteamID64 copied","Copy SteamID64 click reaches the Unicode clipboard helper");
    const auto copy3=rendering::list_ui::control_bounds.at("copy_SteamID3");
    frame(copy3.x+10,copy3.y+10,true);frame();
    require(clipboard_fixture::read()==L"[U:1:12345]" && rendering::list_ui::feedback=="SteamID3 copied","Copy SteamID3 copies exact selected identity");
    if(clipboard_fixture::text){GlobalFree(clipboard_fixture::text);clipboard_fixture::text=nullptr;}
    const auto mark=rendering::list_ui::control_bounds.at("Mark as cheater (manual)");
    const auto open=rendering::list_ui::control_bounds.at("Open CSREP");
    require(mark.w>240 && open.w>240 && open.y+open.h<menu.m_body_y+menu.m_body_h,"Primary controls retain full width; CSREP is visible without scrolling");
    frame(open.x+8,open.y+8,true);frame();
    require(steam::opened_url==player_list::profile_url(id,true) && !menu.m_open,"CSREP action requests selected profile through Steam overlay and releases menu capture");
    menu.m_open=true;
    const auto steam_profile=rendering::list_ui::control_bounds.at("Open Steam profile");
    frame(steam_profile.x+8,steam_profile.y+8,true);frame();
    require(steam::opened_url==player_list::profile_url(id,false) && !menu.m_open,"Steam profile action uses overlay browser");
    menu.m_open=true;
    steam::overlay_available=false;steam::opened_url.clear();frame(open.x+8,open.y+8,true);frame();
    require(steam::opened_url.empty() && menu.m_open && rendering::list_ui::feedback.find("unavailable")!=std::string::npos,"Disabled overlay keeps menu open and reports failure without external browser");
    steam::overlay_available=true;
    frame(mark.x+6,mark.y+8,true);frame();require(!player_list::get(id).cheater,"Click removes manual cheater flag");
    frame(mark.x+6,mark.y+8,true);frame();require(player_list::get(id).cheater,"Click persists manual cheater flag");
    auto& warning=settings::g_esp.m_player.m_overlay[a.enemy?0:1].m_cheater_warning;
    require(warning.value && warning.armed,"Marking selected player enables its ESP warning");
    require(!settings::g_esp.m_player.m_overlay[a.enemy?1:0].m_cheater_warning.value,"Marking enemy does not alter team ESP controls");
    warning.value=warning.armed=false;

    const auto white=rendering::list_ui::control_bounds.at("Whitelist (ignore targeting)");
    frame(white.x+6,white.y+8,true);frame();require(player_list::get(id).whitelist && !player_list::get(other).whitelist,"Whitelist edits only selected identity");
    rendering::list_ui::alias="Local alias";
    const auto apply=rendering::list_ui::control_bounds.at("Apply");
    frame(apply.x+15,apply.y+10,true);frame();require(player_list::get(id).alias=="Local alias","Apply name writes selected account");
    require(!warning.value,"Editing another preference respects disabled ESP warning");
    config::initialize();
    warning.value=warning.armed=true;
    auto& warning_color=settings::g_esp.m_player.m_overlay[a.enemy?0:1].m_cheater_warning_color;
    warning_color.value={245,120,80,200};
    const auto warning_config=config::to_json();
    warning.value=warning.armed=false;warning_color.value={0,0,0,0};
    require(config::from_json(warning_config) && warning.value && warning_color.value.r==245 && warning_color.value.a==200,"Warning toggle and color persist in configs");

    require(!rendering::list_ui::control_bounds.contains("Vote kick"),"Only custom vote action is displayed");
    // Use the production custom boolean row with a clip rejecting the click.
    xdraw::begin_frame(true);xdraw::push_font(font);xui::begin();
    xui::window_state window{};window.bounds={20,20,300,300};window.cursor_x=window.cursor_y=10;c.windows.push_back(window);
    c.input.mouse_x=40;c.input.mouse_y=36;c.input.mouse_clicked=true;
    xui::draw::current().push_clip(20,100,300,100);bool toggled=false;
    require(!rendering::list_ui::toggle("clipped",toggled) && !toggled,"Scrolled-off row cannot toggle");
    xui::draw::current().pop_clip();c.windows.clear();xui::end();xdraw::pop_font();xdraw::end_frame();
    for(int i=0;i<3;++i)frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback");graphics->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};require(SUCCEEDED(graphics->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map");
    std::ofstream raw("player_list.rgba",std::ios::binary);
    for(int y=0;y<580;++y)raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,800*4);
    graphics->Unmap(readback.Get(),0);raw.close();
    // Navigate the real custom editor and copied/selected names, with no live vote.
    player_vote::clear();
    auto& information_scroll=c.child_scroll_cache.at(information_scroll_id);
    information_scroll.scroll=information_scroll.scroll_target=70;frame();
    auto custom_button=rendering::list_ui::control_bounds.at("Custom vote kick");
    require(custom_button.y>menu.m_body_y && custom_button.y+custom_button.h<menu.m_body_y+menu.m_body_h,"Custom action is reachable by scrolling");
    frame(custom_button.x+8,custom_button.y+8,true);frame();
    require(rendering::list_ui::custom_editor,"Custom editor opens");
    const auto use_name=rendering::list_ui::control_bounds.at("use_name_"+std::to_string(id));
    frame(use_name.x+8,use_name.y+8,true);frame();
    require(rendering::list_ui::custom_name==a.name && rendering::list_ui::selected==id,"Picker uses original match name, never local alias, without changing vote target");
    const auto copy_name=rendering::list_ui::control_bounds.at("copy_name_"+std::to_string(other));
    frame(copy_name.x+8,copy_name.y+8,true);frame();
    require(clipboard_fixture::read()==L"Teammate (demo)" && rendering::list_ui::custom_name==b.name,"Copy selects the name and updates the clipboard");
    require(player_vote::update_name("Local before").submit==b.name && !player_vote::take(),"Copy applies in game before any vote button");
    player_vote::update_name(b.name);
    require(player_vote::name_change.phase==player_vote::name_phase::ready && !player_vote::take(),"Name preview never opens a vote");
    // Exercise the actual input widget, including replacing a copied name.
    rendering::list_ui::custom_name.clear();frame();
    const auto name_input=rendering::list_ui::control_bounds.at("temporary_name");
    frame(name_input.x+8,name_input.y+8,true);frame(0,0,false,L"Manual");frame();
    require(rendering::list_ui::custom_name=="Manual" && player_vote::name_change.desired=="Manual","Typing stages a game name through the real widget");
    require(player_vote::update_name(b.name).submit.empty(),"Manual input waits for short typing pause");
    require(player_vote::update_name(b.name,std::chrono::steady_clock::now()+std::chrono::milliseconds(400)).submit=="Manual","Manual name applies without pressing vote");
    // Copy while the text widget was active must overwrite it and keep the original.
    frame(copy_name.x+8,copy_name.y+8,true);frame();
    require(rendering::list_ui::custom_name==b.name && !c.active_text_input,"Copy replaces active typed field persistently");
    player_vote::update_name("Manual");player_vote::update_name(b.name);
    require(player_vote::name_change.original=="Local before","UI repeated choices preserve original local name");
    auto start_custom=rendering::list_ui::control_bounds.at("Start custom vote");
    frame(start_custom.x+8,start_custom.y+8,true);frame();
    require(player_vote::name_change.vote_requested && player_vote::target==id && !player_vote::take(),"One button arms exact selected identity, then game thread rechecks name");
    player_vote::update_name(b.name);
    require(player_vote::take()==id,"Custom button dispatches after name acknowledgement");
    player_vote::complete(id,"sent");
    graphics->CopyResource(readback.Get(),target.Get());
    require(SUCCEEDED(graphics->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Custom UI map");
    std::ofstream custom_raw("custom_vote.rgba",std::ios::binary);
    for(int y=0;y<580;++y)custom_raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,800*4);
    graphics->Unmap(readback.Get(),0);custom_raw.close();
    const auto back=rendering::list_ui::control_bounds.at("Back to player details");
    frame(back.x+8,back.y+8,true);frame();require(!rendering::list_ui::custom_editor,"Back returns to player details");
    player_vote::clear();
    require(player_vote::update_name(b.name).submit=="Local before","UI vote restores initial local name");
    player_vote::update_name("Local before");
    if(clipboard_fixture::text){GlobalFree(clipboard_fixture::text);clipboard_fixture::text=nullptr;}
    // Reproduce a deathmatch-sized roster with an existing scrolled selection.
    const auto small_roster=player_list::players;
    for(int i=2;i<20;++i)player_list::players.push_back({id+i,id+i,"Deathmatch demo",3,20,false,true,true});
    frame();
    auto& scroll=c.child_scroll_cache.at(players_scroll_id);scroll.scroll=scroll.scroll_target=180;
    frame();
    const auto row=rendering::list_ui::control_bounds.at("player_"+std::to_string(id+7));
    require(row.y>menu.m_body_y && row.y+row.h<menu.m_body_y+menu.m_body_h,"Fixture target visible after scrolling");
    frame(row.x+60,row.y+12,true);frame();
    require(rendering::list_ui::selected==id+7,"Scrolled player click selects requested identity");
    rendering::list_ui::alias="Unsaved draft";
    for(int tick=0;tick<40;++tick) {
        for(auto& p:player_list::players){p.alive=!p.alive;p.ping=20+tick;}
        frame();
        require(rendering::list_ui::selected==id+7 && rendering::list_ui::alias=="Unsaved draft" && std::abs(scroll.scroll-180)<.1f,"Death/respawn refresh retains selection, scroll and edit draft");
    }
    player_list::players=small_roster;rendering::list_ui::selected=id;frame();
    player_list::players.erase(player_list::players.begin());frame();
    require(rendering::list_ui::selected==other && rendering::list_ui::alias.empty(),"Disconnected selection cannot edit prior player");
    player_list::players.clear();frame();require(rendering::list_ui::selected==0,"Empty lobby selection");
    player_reputation::shutdown();
    RegDeleteTreeW(HKEY_CURRENT_USER,player_list::registry_path);
    std::cout<<"PASS: actual registry persistence/reset/corruption, stable identities, stale roster, both API contracts, missing data, manual flag isolation, clip safety and production List WARP render\n";
}

