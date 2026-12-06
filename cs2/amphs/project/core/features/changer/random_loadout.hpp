#pragma once
#include <string>
#include <core/settings.hpp>
namespace features::changer::random_loadout {
void request();
bool equip_both(std::int16_t def, const settings::changer::applied_skin& skin);
void on_round_start();
void tick();
void cancel();
bool active();
std::string status();
}
