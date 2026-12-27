#pragma once
#include <cstdint>
namespace rex::ui { class Window; }
namespace mp_mouse {
void Attach(rex::ui::Window *window);
bool Looking();
uint32_t LocalController();
void SetLocalController(uint32_t controller);
}
