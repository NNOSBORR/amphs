#include "world_fixture.inc"
using Microsoft::WRL::ComPtr;
static void check(bool ok){if(!ok)std::abort();}
static void catalog_fixture(std::size_t count) {
    auto entries=std::make_shared<rec::catalog_list>();
    for(std::size_t i=0;i<count;++i) {
        auto r=std::make_shared<rec::route>();r->id="route-"+std::to_string(i);r->map="de_test";
        r->name=i==0?"Window pixel surf":i==1?"Mid rooftop":"Connector landing";
        rec::frame first;first.flags=1;first.position={static_cast<float>(i)*275.f,static_cast<float>(i)*23.f,0};
        r->frames.push_back(first);entries->push_back(rec::make_item(r));
    }
    rec::catalog=entries;
}
int main() {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)));
    D3D11_TEXTURE2D_DESC desc{};desc.Width=1024;desc.Height=710;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    check(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)));
    check(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)));
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,1024,710,0,1};context->RSSetViewports(1,&vp);
    check(xdraw::initialize(device.Get(),context.Get()));xdraw::set_viewport_size(1024,710);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);check(font!=nullptr);
    rec::catalog_initialized=true;rec::current_map="de_test";settings::g_movement.m_recorder.path.value=false;
    settings::g_movement.m_recorder.play.bind.key=VK_F8;
    const float clear[]{.075f,.083f,.10f,1};context->ClearRenderTargetView(rtv.Get(),clear);
    xdraw::begin_frame(true);xdraw::push_font(font);auto& draw=xdraw::get();
    catalog_fixture(3);
    const auto observe=[](float x,float z=0.f,float speed=0.f) {
        rec::playback_sample sample{{x,0.f,z},{speed,0.f,0.f},1,"de_test",1.f/64.f,800.f,true};
        rec::update_nearby_locked(sample);
    };
    observe(42.7f,0.f,250.f);check(rec::view.nearby.eligible);
    draw.text(30,18,"INSIDE 64u START AREA / 42.7u AWAY / WALKING 250u/s",{210,218,232,255});
    rec::draw_world(draw);
    systems::g_view.offset_y=160;observe(90.f);check(!rec::view.nearby.eligible);
    check(rec::view.nearby.reason.find("64 units")!=std::string::npos);
    draw.text(30,178,"OUTSIDE 64u START AREA / 90u AWAY / MOVE CLOSER",{210,218,232,255});
    rec::draw_world(draw);
    systems::g_view.offset_y=320;observe(0.f);settings::g_movement.m_recorder.play.bind.key=0;
    draw.text(30,338,"AT THE START / NO BIND ASSIGNED",{210,218,232,255});
    rec::draw_world(draw);
    systems::g_view.offset_y=480;observe(42.7f,0.f,250.f);settings::g_movement.m_recorder.only_nearby.value=true;
    settings::g_movement.m_recorder.nearby_radius.value=64.f;settings::g_movement.m_recorder.play.bind.key=VK_F8;
    draw.text(30,498,"ONLY NEARBY / 64u DISPLAY DISTANCE / OTHER STARTS HIDDEN",{210,218,232,255});
    rec::draw_world(draw);
    draw.text(30,674,"Actual recorder draw_world + xdraw rasterizer / deterministic projection fixture / no game connection",{165,178,197,255});
    xdraw::pop_font();xdraw::end_frame();
    auto staging=desc;staging.BindFlags=0;staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(SUCCEEDED(device->CreateTexture2D(&staging,nullptr,&readback)));context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};check(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)));
    std::ofstream file("recorder_world_markers.rgba",std::ios::binary);
    for(int y=0;y<710;++y)file.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,1024*4);
    context->Unmap(readback.Get(),0);
    // Test actual emitted ring vertices, rather than a second renderer's radius.
    settings::g_movement.m_recorder.only_nearby.value=false;
    catalog_fixture(1);systems::g_view.offset_y=0;settings::g_movement.m_recorder.play.bind.key=VK_F8;
    xdraw::push_font(font);
    for(float radius:{16.f,64.f,128.f}) {
        settings::g_movement.m_recorder.start_radius.value=radius;
        observe(radius,2.f,250.f);check(rec::view.nearby.eligible);
        const auto* candidate=rec::nearest_item(rec::last_sample,true);check(candidate&&candidate->info.id=="route-0");
        xdraw::draw_list ring;rec::draw_world(ring);check(!ring.vertices.empty());
        float leftmost=10000.f;for(const auto& vertex:ring.vertices)leftmost=std::min(leftmost,vertex.pos[0]);
        check(std::fabs(leftmost-(70.f-radius))<2.f);
        observe(radius+.25f,0.f,250.f);check(!rec::view.nearby.eligible);
    }
    settings::g_movement.m_recorder.start_radius.value=64.f;observe(0.f);xdraw::pop_font();
    // Keep all starts within the distance budget and compare generated GPU work.
    auto dense=std::make_shared<rec::catalog_list>();
    for(int i=0;i<100;++i) {
        auto r=std::make_shared<rec::route>();r->id=std::to_string(100+i);r->map="de_test";r->name="Route";
        rec::frame f;f.position={static_cast<float>(i)*3.f,0,0};r->frames.push_back(f);dense->push_back(rec::make_item(r));
    }
    rec::view.nearby={};rec::catalog=dense;settings::g_movement.m_recorder.only_nearby.value=false;
    xdraw::push_font(font);xdraw::draw_list hundred;rec::draw_world(hundred);
    dense->resize(24);xdraw::draw_list twentyfour;rec::draw_world(twentyfour);
    check(!hundred.vertices.empty()&&hundred.vertices.size()==twentyfour.vertices.size()&&hundred.indices.size()==twentyfour.indices.size());
    catalog_fixture(3);settings::g_movement.m_recorder.only_nearby.value=true;
    xdraw::draw_list nearby;rec::draw_world(nearby);
    settings::g_movement.m_recorder.only_nearby.value=false;xdraw::draw_list all;rec::draw_world(all);
    check(!nearby.vertices.empty()&&nearby.vertices.size()<all.vertices.size());
    // The visibility filter also hides a selected route's distant trajectory.
    auto distant=std::make_shared<rec::route>(*rec::catalog->at(1).data);
    auto endpoint=distant->frames.front();endpoint.position.x+=100;distant->frames.push_back(endpoint);rec::view.selected=distant;
    settings::g_movement.m_recorder.path.value=true;settings::g_movement.m_recorder.world.value=false;
    settings::g_movement.m_recorder.only_nearby.value=true;xdraw::draw_list filtered_path;rec::draw_world(filtered_path);check(filtered_path.vertices.empty());
    settings::g_movement.m_recorder.only_nearby.value=false;xdraw::draw_list visible_path;rec::draw_world(visible_path);check(!visible_path.vertices.empty());
    settings::g_movement.m_recorder.path.value=false;settings::g_movement.m_recorder.world.value=true;
    systems::g_view.on_screen=false;xdraw::draw_list hidden;rec::draw_world(hidden);check(hidden.vertices.empty());
    xdraw::pop_font();
    std::cout<<"PASS: real draw_world WARP render; runner/name/distance/F8, default64u alignment area and missing-bind hints; nearby filter hides distant icons and trajectory; 24 vs 100 starts have identical GPU geometry ("<<hundred.vertices.size()<<" vertices); off-screen markers suppressed\n";
}
