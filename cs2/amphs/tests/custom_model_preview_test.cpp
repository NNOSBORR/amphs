#include <core/features/preview/custom_model.hpp>
#include <cassert>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
namespace memory {
bool safe_string(const char* from,char* to,std::size_t capacity) {
    if (!from || std::strlen(from)>=capacity) return false;
    std::memcpy(to,from,std::strlen(from)+1); return true;
}
}

namespace fixture {
bool blacklisted{}, exists{true};
int missing{}, total{2}, warmed{}, validations{};
void reset() { blacklisted=false; exists=true; missing=0; total=2; warmed=0; validations=0; }
}
namespace features::changer::player_model {
bool is_blacklisted(const std::string&) { return fixture::blacklisted; }
bool validate(const std::string&,int& missing,int& total) {
    ++fixture::validations; missing=fixture::missing; total=fixture::total; return fixture::exists;
}
void warm_model(const std::string&) { ++fixture::warmed; }
}
namespace features::preview {
enum class status { ready, invalid_custom_model };
#include "custom_model_validation_under_test.inc"
enum class presentation { weapon, player };
struct frame { void* texture{}; unsigned width{}, height{}; bool valid{}; };
namespace detail {
std::atomic_uint64_t g_hidden_revision{}, g_presented_revision{}, g_custom_failure_revision{};
std::atomic_uint32_t g_promoted_generation{}, g_current_width{640}, g_current_height{320};
std::atomic_bool g_published_valid{true};
std::atomic<presentation> g_published_mode{presentation::weapon}, g_requested_mode{presentation::weapon};
std::atomic<status> g_status{status::ready};
std::atomic_bool g_build_active{true};
std::atomic_uint32_t g_active_generation{7};
std::atomic<void*> g_custom_panel{};
presentation g_build_mode{presentation::weapon};
std::uint64_t g_build_item_id{123};
int texture_fixture{};
std::atomic<void*> g_current_texture{&texture_fixture};
void* mipmapped_view(void* texture) { return texture; }
}
namespace preview = features::preview;
namespace item {
std::uint64_t fixture_latest_revision{};
std::uint64_t latest_revision() { return fixture_latest_revision; }
}
#include "custom_model_visibility_under_test.inc"
#include "custom_model_capture_under_test.inc"
}
int main() {
    using namespace features::preview;
    int own_panel{};
    for (const char* probe : {"amphs_model:7", "amphs_weapon:6:123", "amphs_weapon:7:124", "123", "amphs_weapon:7"}) {
        capture_probe(probe,-424243,&own_panel);
        assert(!detail::g_custom_panel.load());
    }
    capture_probe("amphs_weapon:7:123",0,&own_panel);
    assert(!detail::g_custom_panel.load());
    detail::g_build_active=false;
    capture_probe("amphs_weapon:7:123",-424243,&own_panel);
    assert(!detail::g_custom_panel.load());
    detail::g_build_active=true;
    capture_probe("amphs_weapon:7:123",-424243,&own_panel);
    assert(detail::g_custom_panel.load()==&own_panel);
    detail::g_custom_panel=nullptr;
    detail::g_build_mode=presentation::player;
    capture_probe("amphs_weapon:7:123",-424243,&own_panel);
    assert(!detail::g_custom_panel.load());
    capture_probe("amphs_model:7",-424243,&own_panel);
    assert(detail::g_custom_panel.load()==&own_panel);
    for (const std::string path : {"characters/custom/agent.vmdl", "custom_weapons/knife pack/model.vmdl", "models/o'brien.vmdl"})
        assert(custom_model::safe_path(path));
    for (const std::string path : {"", "/absolute.vmdl", "C:/model.vmdl", "../model.vmdl", "models/../model.vmdl",
            "models/./model.vmdl", "models//model.vmdl", "models\\model.vmdl", "model.vmdl_c", "model.txt",
            "models/bad\nfile.vmdl", "models/bad\tfile.vmdl"}) {
        assert(!custom_model::safe_path(path));
        fixture::reset();
        assert(validate_model(path)==status::invalid_custom_model);
        assert(fixture::validations==0 && fixture::warmed==0);
    }
    assert(!custom_model::safe_path(std::string(240,'a')+".vmdl"));
    assert(custom_model::js_escape("models/o'brien.vmdl")=="models/o\\'brien.vmdl");
    assert(custom_model::js_escape("a\\b\n\t")=="a\\\\b\\x0a\\x09");
    const std::string valid="characters/custom/agent.vmdl";
    fixture::reset(); fixture::blacklisted=true;
    assert(validate_model(valid)==status::invalid_custom_model && fixture::validations==0 && fixture::warmed==0);
    fixture::reset(); fixture::exists=false;
    assert(validate_model(valid)==status::invalid_custom_model && fixture::warmed==0);
    fixture::reset(); fixture::missing=fixture::total;
    assert(validate_model(valid)==status::invalid_custom_model && fixture::warmed==0);
    fixture::reset();
    assert(validate_model(valid)==status::ready && fixture::warmed==1);
    // Execute the production publication revision block and get_frame together.
    detail::g_hidden_revision=10;
    detail::g_presented_revision=9;
    assert(!get_frame().valid);
    publish_revision(10);
    assert(get_frame().valid);
    publish_revision(11); // A later official color/skin edit after leaving custom.
    assert(get_frame().valid);
    detail::g_hidden_revision=13;
    publish_revision(12); // Obsolete A cannot release B's visibility gate.
    assert(!get_frame().valid);
    publish_revision(13);
    assert(get_frame().valid);
    publish_revision(14);
    assert(get_frame().valid);
    item::fixture_latest_revision=14;
    detail::g_custom_failure_revision=14;
    assert(!get_frame().valid); // Late failure cannot reveal a matching frame.
    item::fixture_latest_revision=15;
    publish_revision(15);
    assert(get_frame().valid); // A previous model failure cannot poison a new one.
    std::cout << "PASS: production custom path/script escaping and asset validation gate\n";
    std::cout << "PASS: production publication/get_frame custom-to-official and stale-candidate visibility\n";
    std::cout << "PASS: production native custom capture rejects stale generation, unrelated item, wrong mode, inactive build\n";
}
