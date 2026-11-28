#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "Keybinds.hpp"

// The game resets every setting when UserSettings.json has a group that options.json doesn't
// define. If the mod sections were saved in that file, removing a mod with keys (or this mod)
// would reset all settings on the next launch. So they never go into it: the game reads a copy
// with the sections added, and what it writes is split again, mod keys into a separate store
// ({"action": "IK_..."}).
namespace UserSettings
{
// The game's settings file: %LOCALAPPDATA%/CD Projekt Red/Cyberpunk 2077/UserSettings.json.
std::filesystem::path Path();

// Writes a file through a temporary one next to it, so a crash mid-write leaves the old file whole.
bool WriteFile(const std::filesystem::path& aPath, const std::string& aText);
bool Archive(const std::filesystem::path& aPath);
bool HasCompleteWrite(const std::filesystem::path& aPath);

// Moves mod sections from aSource into aStore and writes the rest to aTarget (aSource may be
// aTarget). Returns false if aSource could not be read as settings. aDefaults (by action name) is
// stored with the keys: the game writes no defaults for the mod sections. aMirror (entry name ->
// settings group and option): a single key (or unbound) of such an entry is also written to that
// game option, so the game keeps the player's keys without this mod.
// Game-group options only this mod defines (Keybinds::OwnHardCodedOptions). Split keeps them out of
// UserSettings.json: without the mod an option nobody defines resets every setting.
void SetOwnOptions(std::set<std::pair<std::string, std::string>> aOptions);

bool Split(const std::filesystem::path& aSource, const std::filesystem::path& aTarget,
           const std::filesystem::path& aStore, const Keybinds::LogFn& aLog,
           const std::map<std::string, std::string>& aDefaults = {},
           const std::map<std::string, std::pair<std::string, std::string>>& aMirror = {});

// aSettings with a section for every action, keys from aStore, else the action's default.
// Empty if aSettings could not be read as settings.
std::string WithModSections(const std::filesystem::path& aSettings, const std::filesystem::path& aStore,
                            const std::vector<Keybinds::Action>& aActions);

// Keys in aStore, by action name. A key that is the action's default when it was saved is left
// out: the default can differ next session (another control scheme, another version). So is
// "None" (never set); IK_None (unbound by the player) stays.
std::map<std::string, std::string> SavedKeys(const std::filesystem::path& aStore);

// Stores from before defaults were saved (1.4.0): drops the keys of controller entries that follow
// the control scheme. Those entries had no effect then, and their keys would override the scheme.
void DropUnrecordedSchemeKeys(const std::filesystem::path& aStore, const std::vector<Keybinds::Action>& aActions,
                              const Keybinds::LogFn& aLog);

// Removes the keys of the named entries from aStore (also their defaults and per-scheme keys): entries
// that are no longer made (blacklisted opt-in entries).
void DropKeys(const std::filesystem::path& aStore, const std::vector<std::string>& aNames, const Keybinds::LogFn& aLog);

// The game's controller entries (groups /key_bindings/SettingsModPad...) are kept per control scheme
// in aStore ("_schemes": {"Agile": {...}}): each scheme is a layout of its own. aScheme is the scheme
// in use (Legacy, Agile, Alternative); empty keeps them with the other keys.
void SetScheme(const std::string& aScheme);

// A key of one of the game's controller entries as the menu set it, with its settings group and default.
struct StoredKey
{
    std::string name;
    std::string group;
    std::string key;
    std::string defaultKey;
};

// Stores the game's controller keys (groups /key_bindings/SettingsModPad...) in aStore for the scheme in
// use now. Split leaves them out: a settings write right after a scheme change still holds the previous
// scheme's keys.
// False when the store could not be written.
bool StoreGamePadKeys(const std::filesystem::path& aStore, const std::vector<StoredKey>& aKeys, const Keybinds::LogFn& aLog);

// Stores from before 1.7.1 keep the game's controller keys with the other keys: they move into each
// scheme (an entry that follows the control scheme only into the one in use, its key was set there).
void MoveToSchemes(const std::filesystem::path& aStore, const std::vector<Keybinds::Action>& aActions,
                   const Keybinds::LogFn& aLog);

// True when a scheme's controller keys in aStore differ from its defaults.
bool SchemeEdited(const std::filesystem::path& aStore, const std::string& aScheme);

// Value of a list option in aSettings, else its default in aOptions (the game's
// r6/config/settings/options.json). Empty if neither has it.
std::string ListValue(const std::filesystem::path& aSettings, const std::filesystem::path& aOptions,
                      const std::string& aGroup, const std::string& aName);
} // namespace UserSettings
