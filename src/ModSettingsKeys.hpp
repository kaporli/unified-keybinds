#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "Keybinds.hpp"

// Mod Settings key options that no input mapping carries: the mod reads the key itself (a hotkey). The scripts
// report them each session and they are listed from the next launch. The menu only copies the key to Mod
// Settings (Sync.reds), nothing goes into the input mappings.
namespace ModSettingsKeys
{
// Prefix of their settings var names.
inline constexpr const char* kNamePrefix = "MS_";

struct Entry
{
    std::string mod;      // Mod Settings mod name
    std::string section;  // its display name (the menu section)
    std::string category; // Mod Settings category ("None" without one)
    std::string var;      // the option's name in its class
    std::string label;    // option label
    std::string key;      // key the mod has now
    std::string defaultKey;
};

// The settings var name of an option.
std::string Name(const Entry& aEntry);

// Entries from the last launch, as actions. Empty without Mod Settings.
std::vector<Keybinds::Action> Read(const std::filesystem::path& aRoot);

// Stores the reported options, leaving out those an action of aTaken carries (synced by name already).
bool Write(const std::filesystem::path& aRoot, const std::vector<Entry>& aEntries, const std::vector<std::string>& aTaken);

// Mod, category and var of an entry name from the last launch, empty if none.
std::vector<std::string> Find(const std::filesystem::path& aRoot, const std::string& aName);
} // namespace ModSettingsKeys
