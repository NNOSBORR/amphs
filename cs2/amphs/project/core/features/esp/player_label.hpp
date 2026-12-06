#pragma once

namespace features::esp::player_label {
    // Shared by the live overlay and the menu preview. Avatar + name form a
    // single row, and Avatar works independently of Name.
    inline constexpr float k_avatar_size = 14.0f;

    // tamanho da linha (sem a folga de 2px que o desenho acrescenta embaixo)
    inline std::pair<float, float> measure(std::string_view name, bool avatar) {
        if (name.empty() && !avatar) return {0.0f, 0.0f};
        const auto [tw, th] = name.empty() ? std::pair{0.0f, 0.0f} : xdraw::measure_text(name);
        const auto gap = avatar && !name.empty() ? 4.0f : 0.0f;
        return {tw + (avatar ? k_avatar_size : 0.0f) + gap, std::max(th, avatar ? k_avatar_size : 0.0f)};
    }

    // Desenha a linha com o canto superior esquerdo em (x, y).
    inline void draw_at(xdraw::draw_list& dl, float x, float y,
        std::string_view name, bool avatar, ID3D11ShaderResourceView* texture,
        xdraw::color text_color, std::uint8_t opacity = 255) {
        const auto [w, height] = measure(name, avatar);
        if (w <= 0.0f) return;
        const auto th = name.empty() ? 0.0f : xdraw::measure_text(name).second;
        const auto gap = avatar && !name.empty() ? 4.0f : 0.0f;
        x = std::floor(x);
        y = std::floor(y);
        if (avatar) {
            const auto ay = std::floor(y + (height - k_avatar_size) * 0.5f);
            if (texture)
                dl.image(x, ay, k_avatar_size, k_avatar_size, texture, xdraw::corner_radius{2.0f}, xdraw::color{255,255,255,opacity});
            else {
                // Bots and images still loading retain the same compact layout.
                dl.rect_filled(x, ay, k_avatar_size, k_avatar_size, xdraw::color{36,40,49,opacity}, xdraw::corner_radius{2.0f});
                dl.circle_filled(x + 7, ay + 4.5f, 2.0f, xdraw::color{180,187,201,opacity});
                dl.rect_filled(x + 3, ay + 8, 8, 4, xdraw::color{180,187,201,opacity}, xdraw::corner_radius{2.0f});
            }
            x += k_avatar_size + gap;
        }
        if (!name.empty()) dl.text(x, std::floor(y + (height - th) * 0.5f), name, text_color);
    }

    // Linha centrada em center_x acima de `bottom` (o lugar classico, em cima da
    // caixa). Devolve a altura ocupada.
    inline float draw(xdraw::draw_list& dl, float center_x, float bottom,
        std::string_view name, bool avatar, ID3D11ShaderResourceView* texture,
        xdraw::color text_color, std::uint8_t opacity = 255) {
        const auto [width, height] = measure(name, avatar);
        if (width <= 0.0f) return 0.0f;
        draw_at(dl, std::floor(center_x - width * 0.5f), std::floor(bottom - height - 2.0f), name, avatar, texture, text_color, opacity);
        return height + 2.0f;
    }

    // Separate manual tag; independent of Name, Avatar and info flags.
    inline constexpr std::string_view k_warning_text = "! CHEATER (MANUAL)";

    inline std::pair<float, float> measure_warning() {
        const auto [tw, th] = xdraw::measure_text(k_warning_text);
        return {tw + 12.0f, th + 6.0f};
    }

    inline void draw_warning_at(xdraw::draw_list& dl, float x, float y, xdraw::color color) {
        const auto [w, h] = measure_warning();
        x = std::floor(x);
        y = std::floor(y);
        dl.rect_filled(x,y,w,h,xdraw::color{20,12,12,static_cast<std::uint8_t>(color.a*.85f)},xdraw::corner_radius{3.0f});
        dl.rect(x,y,w,h,color,xdraw::corner_radius{3.0f});
        dl.text(x+6,y+3,k_warning_text,color);
    }

    inline float draw_warning(xdraw::draw_list& dl,float center_x,float bottom,
        bool enabled,bool marked,xdraw::color color) {
        if(!enabled || !marked || !color.a)return 0.0f;
        const auto [w,h]=measure_warning();
        draw_warning_at(dl,std::floor(center_x-w*.5f),std::floor(bottom-h-3.0f),color);
        return h+3.0f;
    }
}
