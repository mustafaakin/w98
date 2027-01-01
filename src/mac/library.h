// What the library can play: installed catalog games and .w98 packages.
#pragma once
#include "mac.h"
#include "pack/meta.h"

namespace mac {

// Empty if the game's files are in place, otherwise a sentence saying what is missing.
std::string game_missing(const GameDef& g, const std::string& root);
bool game_is_dos(const GameDef& g);
bool game_has_jit(const GameDef& g);

struct Package { std::string path; PackMeta meta; uint64_t size = 0; };

std::string pkg_user_dir();
// Packages in the scanned folders and those opened before, one per game id, without art.
std::vector<Package> pkg_scan(const std::string& root);
// Changes whenever pkg_scan would return something else.
std::string pkg_stamp(const std::string& root);
void pkg_art(const std::string& path, std::string& cover, std::string& shot);
// Adds an opened package to the library. Returns its canonical path.
std::string pkg_remember(const std::string& path, const std::string& id);
// Takes a package off the list. The file stays where it is.
void pkg_forget(const std::string& path);

}  // namespace mac
