// Hooks between the runtime (src/main.cpp) and the platform frontends.
#pragma once
#include <string>
#include <vector>

// Provided by src/mac/launcher.mm. Shows the library; fills argv for the chosen game. False if the user closed it.
bool mac_launcher(const std::string& root, std::vector<std::string>& argv);
// Provided by src/host. Yes/No style message box; returns a Win32 IDxxx.
int host_ask(const std::string& title, const std::string& text, unsigned type);
// Provided by the runtime.
std::string w98_root();
void w98_screenshot();          // save a screenshot on the next tick
void w98_set_paused(bool p);    // freeze the guest and its clock
