// Game catalog: one games/<id>.ini per title.
#pragma once
#include <map>
#include <string>
#include <vector>

struct GameDef {
    std::string id, title, exe, alt, disc, gfx, controls, status, note, args, touch, touch2;
    int year = 0, num = 0;
    bool joystick = false;
    std::vector<std::string> pad;  // a b x y lb rb lt rt
    std::vector<std::string> reg;  // key|name|value  (value may be dword:N)
    std::vector<std::string> patch;  // addr:oldhex:newhex
    std::map<std::string, std::string> opt;
    std::string get(const std::string& k, const std::string& d = "") const { auto i = opt.find(k); return i == opt.end() ? d : i->second; }
    int num_opt(const std::string& k, int d) const { auto i = opt.find(k); return i == opt.end() ? d : atoi(i->second.c_str()); }
};
std::vector<GameDef> games_load(const std::string& dir);
GameDef game_parse(const std::string& id, const std::string& text);  // one ini held in memory
std::vector<std::string> split_str(const std::string& s, char c);
extern GameDef g_game;
bool w98_is_root(const std::string& dir);
std::string w98_local(const std::string& root, const std::string& key);  // from <root>/w98.local
std::string w98_discs(const std::string& root);  // default disc folder
std::string w98_disc(const std::string& dir, const std::string& disc);
