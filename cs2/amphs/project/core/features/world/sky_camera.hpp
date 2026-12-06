#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace features::world::sky_camera {
    // scenesystem.dll 2026-09-22: lea rcx,[rdi+0x30], before the
    // object-to-world frame is converted into the SkyWsToOs attribute.
    inline constexpr std::size_t descriptor_frame_load = 0xC6;
    using vector = std::array<float, 3>;
    using frame = std::array<float, 12>;
    using view_matrix = std::array<float, 16>;

    inline bool follows_camera(std::string_view) {
        // All current sky sets are fixed over the map. Purple now fills the
        // dome in the baked asset; camera tracking would move that dome.
        return false;
    }

    inline float dot(const vector& a, const vector& b) {
        return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    }

    inline bool normalize(vector& v) {
        const auto length_squared=dot(v,v);
        if(!std::isfinite(length_squared) || length_squared<1e-8f) return false;
        const auto inv=1.0f/std::sqrt(length_squared);
        for(auto& x:v) x*=inv;
        return true;
    }

    inline float determinant(const vector& a,const vector& b,const vector& c) {
        return a[0]*(b[1]*c[2]-b[2]*c[1])
             - a[1]*(b[0]*c[2]-b[2]*c[0])
             + a[2]*(b[0]*c[1]-b[1]*c[0]);
    }

    inline bool valid_rotation(const frame& m) {
        for(float x:m) if(!std::isfinite(x)) return false;
        vector a{m[0],m[1],m[2]},b{m[4],m[5],m[6]},c{m[8],m[9],m[10]};
        return std::fabs(dot(a,a)-1)<.03f && std::fabs(dot(b,b)-1)<.03f
            && std::fabs(dot(c,c)-1)<.03f && std::fabs(dot(a,b))<.03f
            && std::fabs(dot(a,c))<.03f && std::fabs(dot(b,c))<.03f
            && std::fabs(determinant(a,b,c)-1)<.04f;
    }

    // The draw transposes this frame into the cubemap sampling transform.
    // Uniform scaling cancels in a cubemap: scale only its two tangent axes
    // to magnify the art around the local zenith, then rotate about world X/Y.
    // Keep the translation untouched; the sky is still fixed over the map.
    inline std::optional<frame> adjust_frame(const frame& original, float scale,
                                             float rotation_x, float rotation_y, float rotation_z = 0.0f) {
        if (!valid_rotation(original) || !std::isfinite(scale)
            || !std::isfinite(rotation_x) || !std::isfinite(rotation_y) || !std::isfinite(rotation_z)) return std::nullopt;
        scale = std::clamp(scale, 0.1f, 8.0f);
        if (scale == 1.0f && rotation_x == 0.0f && rotation_y == 0.0f && rotation_z == 0.0f) return original;
        constexpr float radians = 3.14159265358979323846f / 180.0f;
        const auto x = std::remainder(rotation_x, 360.0f) * radians;
        const auto y = std::remainder(rotation_y, 360.0f) * radians;
        const auto cx = std::cos(x), sx = std::sin(x), cy = std::cos(y), sy = std::sin(y);
        const auto z = std::remainder(rotation_z, 360.0f) * radians;
        const auto cz = std::cos(z), sz = std::sin(z);
        const std::array<vector, 3> rotation{{
            {cz*cy, cz*sy*sx-sz*cx, cz*sy*cx+sz*sx},
            {sz*cy, sz*sy*sx+cz*cx, sz*sy*cx-cz*sx},
            {-sy, cy*sx, cy*cx}}};
        auto result = original;
        for (int row = 0; row < 3; ++row) for (int col = 0; col < 3; ++col) {
            float value = 0;
            for (int k = 0; k < 3; ++k) value += rotation[row][k] * original[k*4+col];
            result[row*4+col] = col < 2 ? value / scale : value;
        }
        return result;
    }

    // Descriptor stores a row-major object-to-world 3x4. The sky draw
    // transposes its 3x3 into Attribute("SkyWsToOs"). Translation is ignored.
    // Use a projection snapshot, not pawn/input angles (third-person/roll).
    inline std::optional<frame> make_frame(const view_matrix& view,const frame& original) {
        if(!valid_rotation(original)) return std::nullopt;
        for(float x:view) if(!std::isfinite(x)) return std::nullopt;
        vector right{view[0],view[1],view[2]};
        vector up{view[4],view[5],view[6]};
        vector forward{view[12],view[13],view[14]};
        if(!normalize(right) || !normalize(up) || !normalize(forward)) return std::nullopt;
        if(std::fabs(dot(right,up))>.02f || std::fabs(dot(right,forward))>.02f
            || std::fabs(dot(up,forward))>.02f || determinant(right,up,forward)>-.98f)
            return std::nullopt;
        // Baked Purple Vortex: right +X, center (0,cos(55),sin(55)).
        constexpr float c=.573576436351046f,s=.819152044288992f;
        auto result=original;
        for(int row=0;row<3;++row) {
            result[row*4]=right[row];
            result[row*4+1]=-s*up[row]+c*forward[row];
            result[row*4+2]=c*up[row]+s*forward[row];
        }
        return valid_rotation(result) ? std::optional<frame>{result} : std::nullopt;
    }
}
