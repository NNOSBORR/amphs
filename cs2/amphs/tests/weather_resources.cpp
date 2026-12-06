#include "../project/core/features/world/weather_types.hpp"
#include "../project/core/resources/particles/embedded.hpp"
#include "../project/core/features/world/weather_controls.hpp"
#include <limits>
#include <cassert>
#include <cstring>
#include <iostream>
#include <string>

int main() {
    using namespace world_weather;
    using namespace resources::particles;
    // Exhaust every persisted byte, including withdrawn IDs and malformed saves.
    int supported = 0;
    for (int raw = 0; raw != 256; ++raw) {
        auto i = index(static_cast<type>(raw));
        if (i < 0) continue;
        ++supported;
        assert(static_cast<int>(world_weather::effects[i].id) == raw);
        auto bytes = embedded_resource(world_weather::effects[i].path);
        assert(!bytes.empty());
        auto compiled = embedded_resource(std::string(world_weather::effects[i].path) + "_c");
        assert(compiled.data() == bytes.data());
        assert(embedded_resource(std::string("C:/game/csgo/") + world_weather::effects[i].path).data() == bytes.data());
        assert(embedded_resource(std::string("wrong") + world_weather::effects[i].path).empty());
        std::uint32_t size{};
        std::memcpy(&size, bytes.data(), sizeof(size));
        assert(size == bytes.size());
    }
    for(auto name : {"lightning_native_v3","lightning_branch0_v3","lightning_branch1_v3","lightning_branch2_v3"}) {
        const auto path=std::string("particles/embedded/")+name+".vpcf";
        const auto bytes=embedded_resource(path);
        assert(!bytes.empty() && embedded_resource(path+"_c").data()==bytes.data());
        std::uint32_t size{};std::memcpy(&size,bytes.data(),sizeof(size));assert(size==bytes.size());
        assert(embedded_resource(path+".bak").empty());
    }
    assert(supported == 10);
    assert(index(type::shooting_stars) == 9);
    assert(index(type::fireflies) == 7 && index(type::autumn_leaves) == 8);
    assert(index(type::amphetamine) == 6);
    for (int retired : {3, 4, 16, 17, 18}) assert(index(static_cast<type>(retired)) == -1);
    assert(index(static_cast<type>(3)) == -1 && index(static_cast<type>(4)) == -1);
    assert(index(type::snow) == 0 && index(type::rain) == 1 && index(type::stars) == 2);
    assert(index(type::sakura) == 3 && index(type::ash) == 4 && index(type::butterflies) == 5);
    for (auto name : {"sakura", "ash", "butterflies", "capsule", "tablet", "syringe", "fireflies", "autumn_leaves", "shooting_stars"}) {
        const auto path = std::string("materials/particles/amphs_world_v2/") + name + ".vtex";
        const auto bytes = embedded_resource(path);
        assert(!bytes.empty());
        assert(embedded_resource(path + "_c").data() == bytes.data());
        assert(embedded_resource("C:/game/csgo/" + path).data() == bytes.data());
        assert(embedded_resource("wrong" + path).empty());
        assert(embedded_resource(path + ".bak").empty());
        // Texture payloads include image bytes AFTER the resource header's size.
        std::uint32_t header_size{};
        std::memcpy(&header_size, bytes.data(), sizeof(header_size));
        assert(header_size > 16 && header_size < bytes.size());
    }
    assert(embedded_resource("particles/embedded/rainstorm.vpcf").empty());
    assert(embedded_resource("particles/embedded/sakura.vpcf.bak").empty());
    assert(embedded_resource("materials/particles/amphs_world/sakura.vtex").empty());
    for (auto name : {"embers", "sakura", "ash"})
        assert(embedded_resource(std::string("particles/embedded/") + name + ".vpcf").empty());
    assert(embedded_resource("particles/embedded/stars.vpcf").data() !=
           embedded_resource("particles/embedded/killstars.vpcf").data());
    for (auto name : {"capsule", "tablet", "syringe"}) {
        const auto path = std::string("particles/embedded/") + name + "_v2.vpcf";
        assert(!embedded_resource(path).empty());
        assert(embedded_resource(path + "_c").data() == embedded_resource(path).data());
    }
    for (auto q : {10.0f, 100.0f, 300.0f}) for (auto v : {0.1f, 1.0f, 3.0f}) {
        const auto c = sanitize_controls(q, v);
        assert(c.quantity == q/100.0f && c.speed == v);
    }
    const auto low = sanitize_controls(-10, -1), high = sanitize_controls(500, 9);
    assert(low.quantity == .1f && low.speed == .1f);
    assert(high.quantity == 3 && high.speed == 3);
    const auto bad = sanitize_controls(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
    assert(bad.quantity == 1 && bad.speed == 1);
    std::cout << "weather resources: 256 config IDs, exact paths and embedded headers passed\n";
}

