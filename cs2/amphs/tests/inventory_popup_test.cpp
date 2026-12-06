#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/settings.hpp>
#include <core/features/preview/attachment_drag.hpp>
#include <core/rendering/inventory_popup.hpp>
#include <fstream>
#include <iostream>
void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
static void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
namespace features::preview { void set_placement_pick(float,float,bool){} }
namespace features::changer {
struct fixture_econ {
 enum class item_category {gun};
 struct item_def {std::int16_t def_index=9;item_category category=item_category::gun;};
 struct kit {int id;std::string image_inventory,localized_name,search_text;int rarity=3;};
 struct img {int width=1,height=1;Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;};
 item_def def;std::vector<kit> stickers,charms;
 const item_def* find_def(int id){return id==9?&def:nullptr;}
 const auto& sticker_kits(){return stickers;} const auto& keychains(){return charms;}
 const kit* find_sticker_kit(int id){for(auto& k:stickers)if(k.id==id)return &k;return nullptr;}
 const kit* find_keychain(int id){for(auto& k:charms)if(k.id==id)return &k;return nullptr;}
 const img* get_skin_image(const std::string&){return nullptr;}
} g_econ_item_system;
using econ_item_system=fixture_econ;
}
namespace fixture {
namespace tokens {
inline xdraw::color col_card{18,18,20,255},col_accent{230,230,234,255},col_text{220,220,225,255},col_text_dim{140,140,150,255};
constexpr float btn_rounding=4.f;
}
inline const std::array<xdraw::color,8> k_rarity_colors{ xdraw::color{200,80,70,255},xdraw::color{200,80,70,255},xdraw::color{200,80,70,255},xdraw::color{200,80,70,255} };
constexpr float k_image_h_ratio=.76f,k_rarity_bar_h=2.f;
enum class skins_page {browser};
struct {skins_page current=skins_page::browser;} skins_ui;
struct {std::int16_t selected_def=9;} loadout_ui;
bool editor_active=true,native_place_armed=false,native_place_dragging=false;
int editor_team=3,native_place_kind=0,modal_place_slot=-1;
std::int16_t modal_place_def=9;
int active_loadout_team(){return editor_team;}
std::unordered_map<std::int16_t,settings::changer::applied_skin> skins;
auto& skin_map(){return skins;}
const auto& skin_view(std::int16_t def){return skins[def];}
auto& skin_edit(std::int16_t def){return skins[def];}
features::preview::attachment_drag::draft<settings::changer::applied_skin> cosmetic_draft;
void finish_cosmetic_edit(){if(cosmetic_draft.active){skins[cosmetic_draft.def]=cosmetic_draft.value;cosmetic_draft.active=false;}}
int customized{};
xui::rect customize_control{},color_control{};
xdraw::color color{125,175,225,255};
void draw_skin_editor(const xui::rect& area,const features::changer::fixture_econ::item_def*,float){
 const auto origin=xui::layout::current_window()->bounds;
 xui::layout::set_cursor(area.x-origin.x,area.y-origin.y);
 customize_control={area.x,area.y,150,28};
 if(xui::button("Customize control",150,28))++customized;
 xui::layout::set_cursor(area.x-origin.x,area.y-origin.y+40);
 color_control={area.x,area.y+40,150,28};
 xui::color_picker("##nested_color",color,150);
}
static inline void open_inventory_popup(bool,int,const xui::rect&);
#include "inventory_popup_body.inc"
}
int main(){
 using Microsoft::WRL::ComPtr;
 CoInitializeEx(nullptr,COINIT_MULTITHREADED);
 ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
 require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init");
 D3D11_TEXTURE2D_DESC desc{};desc.Width=960;desc.Height=720;desc.MipLevels=desc.ArraySize=1;
 desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
 ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
 require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"target");
 require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"rtv");
 context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,960,720,0,1};context->RSSetViewports(1,&vp);
 require(xdraw::initialize(device.Get(),context.Get()),"xdraw init");xdraw::set_viewport_size(960,720);
 auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font,"font");
 auto& econ=features::changer::g_econ_item_system;
 for(int i=1;i<=64;++i)econ.stickers.push_back({i,"",i==42?"Needle sticker":"Sticker "+std::to_string(i),i==42?"needle sticker":"sticker "+std::to_string(i),3});
 econ.charms.push_back({12,"","Charm","charm",3});
 auto& c=xui::ctx();int background_clicks{};float background_slider=.25f;std::string background_text="safe";
 const xui::rect strip{240,100,260,26};const auto root_id=xui::fnv1a("inventory_edit_popup");
 auto frame=[&](float x=0,float y=0,bool down=false,bool click=false,const std::wstring& text=L"",int key=0){
   const float clear[]{.02f,.02f,.025f,1};context->ClearRenderTargetView(rtv.Get(),clear);
   xdraw::begin_frame(true);xdraw::push_font(font);xui::begin();
   c.input={};c.input.mouse_x=x;c.input.mouse_y=y;c.input.mouse_down=down;c.input.mouse_clicked=click;
   for(auto ch:text)c.input.push_char(ch);if(key)c.input.push_key_press(key);
   xui::window_state win{};win.bounds={0,0,960,720};c.windows.push_back(win);
   fixture::draw_cosmetic_strip(strip,1.f);
   fixture::draw_attachment_control({520,100,150,42});
   xui::layout::set_cursor(790,620);if(xui::button("Background",150,28))++background_clicks;
   xui::layout::set_cursor(790,660);xui::text_input("##background",background_text,64,"",150);
   xui::layout::set_cursor(790,560);xui::slider_float("Background slider",background_slider,0,1);
   c.windows.pop_back();xui::end();xdraw::pop_font();xdraw::end_frame();
 };
 auto popup=[&](){return dynamic_cast<rendering::inventory_popup*>(xui::overlays::find(root_id));};
 auto release=[&](){frame();};
 auto dismiss=[&](){frame(805,632,true,true);require(background_clicks==0,"outside click reached background");frame(805,632,true,false);require(xui::overlays::has_any(),"closed before release");release();require(!popup(),"did not close after release");};
 // The actual strip opens the actual searchable chooser, on the current page.
 frame(250,110,true,true);require(popup()&&!popup()->is_closing(),"plus did not open chooser");
 require(fixture::skins[9].stickers[0].kit==0,"opening click selected item");release();
 auto r=popup()->bounds();
 frame(r.x+25,r.y+53,true,true);release();frame(r.x+25,r.y+53,false,false,L"NeEdLe");
 frame(r.x+25,r.y+95,true,true);
 require(fixture::skins[9].stickers[0].kit==42&&fixture::modal_place_slot==0,"search did not select matching sticker for main preview");
 require(popup()&&popup()->is_closing(),"selection did not close chooser");
 frame(805,632,true,false);release();require(!popup(),"selected popup did not close");
 fixture::skins[9].stickers[0].offset_x=1.25f;
 // Every other slot preserves already placed stickers and independently selects.
 for(int slot=1;slot<5;++slot){
   frame(strip.x+slot*44+10,110,true,true);release();require(popup(),"remaining slot missing popup");r=popup()->bounds();
   frame(r.x+25,r.y+95,true,true);release();
   require(fixture::skins[9].stickers[slot].kit==1,"wrong target slot");
   require(fixture::skins[9].stickers[0].offset_x==1.25f,"selection moved earlier sticker");
 }
 frame(470,110,true,true);release();require(popup(),"charm slot did not open chooser");r=popup()->bounds();
 frame(r.x+25,r.y+95,true,true);release();
 require(fixture::skins[9].keychain.id==12 && fixture::modal_place_slot==5,"charm selection did not return to preview");
 fixture::modal_place_slot=2;fixture::cosmetic_draft.begin(fixture::skins[9],9,3);
 frame(635,129,true,true);release();
 require(fixture::cosmetic_draft.value.stickers[2].wear>0.f,"inline wear did not edit selected draft");
 require(fixture::cosmetic_draft.value.stickers[0].wear==0.f,"inline wear edited another slot");
 // Close press and continued hold cannot start a background action.
 frame(250,110,true,true);release(); // select filled first slot
 frame(250,110,true,true);release();require(popup(),"filled slot did not reopen chooser");dismiss();
 // Main background text and slider must also remain inert.
 fixture::open_inventory_popup(true,-1,{240,100,80,26});release();release();
 require(popup(),"customize did not open");r=popup()->bounds();
 frame(fixture::customize_control.x+8,fixture::customize_control.y+8,true,true);release();
 require(fixture::customized==1,"popup blocked its own controls");
 const float before=background_slider;
 frame(805,590,true,true);require(background_slider==before,"background slider changed");release();
 fixture::open_inventory_popup(true,-1,{240,100,80,26});release();release();
 frame(805,672,true,true);frame(805,672,true,false,L"unsafe");require(background_text=="safe","background text changed");release();
 // Nested color picker is created during the overlay render, which can grow its vector.
 fixture::open_inventory_popup(true,-1,{240,100,80,26});release();release();
 frame(fixture::color_control.x+138,fixture::color_control.y+10,true,true);release();
 require(xui::overlays::has_any_except(root_id),"nested picker did not open");
 frame(805,632,true,true);require(background_clicks==0 && popup()&&!popup()->is_closing(),"child outside click reached parent/background");release();
 for(int i=0;i<25;++i){Sleep(16);release();}
 require(!xui::overlays::has_any_except(root_id),"nested picker did not finish closing");
 frame(0,0,false,false,L"",VK_ESCAPE);require(!popup(),"Escape did not close root");
 // Invalidate the owner while a popup is open; no stale-item edits survive.
 fixture::open_inventory_popup(false,3,{240,100,80,26});release();release();fixture::editor_active=false;release();require(!popup(),"orphan popup survived owner");fixture::editor_active=true;
 frame(805,632,true,true);require(background_clicks==1,"background never unlocked");release();
 // A very fast opening press/release must never be reused by popup content.
 int accidental{};
 xui::overlays::add(std::make_unique<rendering::inventory_popup>(999,xui::rect{240,100,80,26},"Quick click",360,300,
     [&](const xui::rect& a){xui::layout::set_cursor(a.x-240,a.y-132);if(xui::button("target",150,28))++accidental;return false;},[]{return true;}));
 frame(250,180,false,true);require(accidental==0,"fast opener activated popup content");
 frame(0,0,false,false,L"",VK_ESCAPE);
 rendering::inventory_popup scaled(888,{900,700,40,26},"Scaled",460,430,[](const xui::rect&){return false;},[]{return true;},2.f);
 const auto scaled_bounds=scaled.bounds();
 require(scaled_bounds.x>=8 && scaled_bounds.y>=8 && scaled_bounds.right()<=472 && scaled_bounds.bottom()<=352,"popup escaped scaled viewport");
 // Render a captured chooser for visual review of production card and search layout.
 fixture::open_inventory_popup(false,0,{240,100,80,26});release();release();
 desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
 require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"readback");context->CopyResource(readback.Get(),target.Get());
 D3D11_MAPPED_SUBRESOURCE mapped{};require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"map");
 std::ofstream raw("inventory_popup.rgba",std::ios::binary);for(int y=0;y<720;++y)raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,960*4);context->Unmap(readback.Get(),0);
 std::cout<<"PASS: searchable chooser, five slots, draft wear, modal clicks/holds/text/slider, nested picker, Escape and owner lifetime\n";
}
