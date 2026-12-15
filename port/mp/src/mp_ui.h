#pragma once
namespace rex::ui {
class Window;
}
namespace mp_ui {
void Attach(rex::ui::Window *window);
void Label(float x, float y, float alpha, unsigned vertices);
void EndFrame();
bool MenuVisible();
void DrawMenu();
void Toggle();
} // namespace mp_ui
