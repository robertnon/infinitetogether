// Compilation unifiée de Dear ImGui + backends Win32 / DirectX 11 pour BioShock Infinite Coop.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "imgui.cpp"
#include "imgui_draw.cpp"
#include "imgui_tables.cpp"
#include "imgui_widgets.cpp"
#include "backends/imgui_impl_win32.cpp"
#include "backends/imgui_impl_dx11.cpp"
