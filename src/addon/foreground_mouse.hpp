#pragma once
#include <windows.h>
namespace fw {
struct Shared;
bool start_foreground_mouse_takeover(Shared* shared, HMODULE module);
}
