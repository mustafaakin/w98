#pragma once
#include "ui.h"
namespace legacy {
void install();
u32 main_hwnd();
void post_message(u32 h, u32 m, u32 wp, u32 lp);
void set_screen(int w, int h);
void user_event(const HostEvent& e);
void user_validate(u32 h);
bool user_client_rect(u32 h, int& x, int& y, int& w, int& hh);
u32 user_send(u32 h, u32 m, u32 wp, u32 lp);
}
