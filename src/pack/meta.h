// Package metadata for frontends (library entries, import checks). No runtime state.
#pragma once
#include "games.h"
#include <cstddef>
#include <cstdint>
#include <string>

struct PackMeta {
    GameDef def;              // def.id is sanitized; def.disc is the entry inside the package
    std::string ini;          // raw game.ini
    std::string cover, shot;  // image bytes, empty if absent
    std::string model;        // AI upscaler model, if bundled
    uint64_t bytes = 0;       // total unpacked size
    size_t files = 0;
};

// Same normalization the runtime uses for the id that names the save folder.
std::string pack_clean_id(const std::string& s);
std::string pack_id(const GameDef& g, const std::string& path);
// Folder prefix ("" or "Name/") in front of game.ini. False if the archive has no game.ini.
namespace zip { class Archive; }
bool pack_prefix(const zip::Archive& a, std::string& prefix);
bool pack_meta(const std::string& path, PackMeta& out, std::string& err, bool art = true);
