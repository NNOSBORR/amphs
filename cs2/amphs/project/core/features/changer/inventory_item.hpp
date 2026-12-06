#pragma once
#include <core/features/changer/equipment_catalog.hpp>
#include <functional>
#include <utility>

namespace features::changer::equipment {
// Value-only handoff. No item-view or UI pointers cross into the game thread.
struct local_item {
    entry item;
    bool skin{};
    int team{};
    int slot{-1};
    std::vector<std::pair<int, std::uint32_t>> attributes;
    std::string fingerprint;
    std::function<void(std::uint64_t)> on_added;
    std::function<void()> on_equipped;
    // false = so adiciona ao inventario (restauracao de item que nao estava equipado)
    bool equip{true};
    // recriacao automatica: sem selo "New" e sem mexer no status do menu
    bool restore{};
    std::string key() const { return skin ? fingerprint : item.key(); }
};
bool submit_skin(local_item item);
// Fila de recriacao (thread do jogo): processada depois de qualquer pedido do usuario.
bool submit_restore(std::vector<local_item> items);
void reset_skin_registry();
// Aviso nativo do CS2 (popup OK, contexto do menu principal/pausa). Titulo e
// texto sao NOSSOS e sem aspas: entram literais no JS do Panorama.
void popup(std::string_view title, std::string_view text);
}
