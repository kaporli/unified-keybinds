#include <Windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <array>
#include <atomic>
#include <map>
#include <set>
#include <mutex>
#include <thread>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include <RED4ext/RED4ext.hpp>

#include "AcceptedEvents.hpp"
#include "KeyIcons.hpp"
#include "InputKeyNames.hpp"
#include "InputOverrides.hpp"
#include "Keybinds.hpp"
#include "ModSettingsKeys.hpp"
#include "NativeSettings.hpp"
#include "Rcf.hpp"
#include "UserSettings.hpp"

namespace fs = std::filesystem;

namespace
{
RED4ext::v1::PluginHandle g_handle = nullptr;
const RED4ext::v1::Sdk* g_sdk = nullptr;

fs::path g_root;      // game folder
fs::path g_generated; // r6/cache/modkeybinds/options.json
fs::path g_store;     // r6/cache/modkeybinds/keys.json, mod keys kept out of UserSettings.json
fs::path g_settings;  // the game's UserSettings.json
fs::path g_settingsRead;  // what the game reads: UserSettings.json with the mod sections
fs::path g_settingsWrite; // what the game writes, split back into UserSettings.json and keys.json
fs::path g_mappings;      // what the game reads: Input Loader's merged mappings, single keys made rebindable
fs::path g_contexts;      // what the game reads: Input Loader's merged contexts, hold-only actions added
bool g_contextsReady = false;
std::vector<Keybinds::HoldOnly> g_holdOnly; // hold-only actions the session started with
std::vector<Keybinds::EventRule> g_rules;   // the accepted event rules applied
std::string g_scheme;     // controller scheme at startup (Legacy, Agile, Alternative)

std::mutex g_writeMutex;
std::unordered_set<HANDLE> g_writeHandles;
std::atomic<int> g_writeCount = 0; // size of g_writeHandles, read on every CloseHandle

std::recursive_mutex g_collectMutex; // one thread collects the actions and builds the copies
std::atomic<bool> g_optionsFailed = false; // the options copy could not be made: the game reads its own files

std::mutex g_mutex;
bool g_collected = false;
std::vector<Keybinds::Action> g_actions;
std::map<std::string, std::string> g_loaded;    // key each action got at startup
std::map<std::string, std::string> g_current;   // key each action has now
std::atomic<int32_t> g_holdVersion = 0; // changes with g_holdLive, see Native_HoldRulesVersion
bool g_holdAll = false;   // the (Hold) actions have their hold rule also while unshared, see HoldOnlyActions
std::vector<Keybinds::HoldOnly> g_holdLive; // controller sharing as the buttons are now, see UpdateHoldOnly
std::map<std::string, std::vector<std::pair<std::string, std::string>>> g_hintPartners; // menu hold action -> actions on its key, see HoldHintPartners
std::map<std::string, int> g_hintShown; // menu hold action -> its hints on screen
int32_t g_hintGeneration = 1;          // counts the clears of g_hintShown (session ends)
bool g_crouchTap = false; // Dynamic scheme: crouch's controller events follow its button, see UpdateCrouchTap
std::map<std::string, std::string> g_announced; // combination changes the player was told about

thread_local bool t_busy = false;

// While alive, files this thread opens are not redirected by the plugin's own file hook.
struct Busy
{
    bool was = t_busy;
    Busy() { t_busy = true; }
    ~Busy() { t_busy = was; }
};

using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateFileW_t g_createFileW = nullptr;

using CloseHandle_t = BOOL(WINAPI*)(HANDLE);
CloseHandle_t g_closeHandle = nullptr;

void Log(const std::string& aMessage)
{
    if (g_sdk)
        g_sdk->logger->Info(g_handle, aMessage.c_str());
}

void LogError(const std::string& aMessage)
{
    if (g_sdk)
        g_sdk->logger->Error(g_handle, aMessage.c_str());
}

fs::path ModulePath(HMODULE aModule)
{
    std::wstring buf(MAX_PATH, L'\0');
    for (;;)
    {
        DWORD len = GetModuleFileNameW(aModule, buf.data(), static_cast<DWORD>(buf.size()));
        if (len < buf.size())
        {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::string ReadFile(const fs::path& aPath)
{
    std::ifstream in(aPath, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// True when aPath ends with aTail (lower case, backslashes), whatever its case and slashes.
bool EndsWith(LPCWSTR aPath, std::wstring_view aTail)
{
    if (!aPath)
        return false;
    auto length = wcslen(aPath);
    if (length < aTail.size())
        return false;
    auto at = aPath + (length - aTail.size());
    for (auto c : aTail)
    {
        wchar_t p = *at++;
        if ((p == L'/' ? L'\\' : static_cast<wchar_t>(towlower(p))) != c)
            return false;
    }
    return true;
}

bool IsOptionsFile(LPCWSTR aPath)
{
    return EndsWith(aPath, L"\\r6\\config\\settings\\platform\\pc\\options.json");
}

bool IsMappingsFile(LPCWSTR aPath)
{
    return EndsWith(aPath, L"\\r6\\cache\\inputusermappings.xml");
}

bool IsContextsFile(LPCWSTR aPath)
{
    return EndsWith(aPath, L"\\r6\\cache\\inputcontexts.xml");
}

// Builds the merged options.json next to the Input Loader cache. Returns false to let the
// game read its own file.
bool PrepareContexts(const fs::path& aMerged, const std::vector<Keybinds::Action>& actions, const std::string& standard);
fs::path ContextsPath();

bool Generate(const fs::path& aBase)
{
    std::lock_guard collecting(g_collectMutex);
    g_optionsFailed = true;
    auto base = ReadFile(aBase);
    if (base.empty())
    {
        Log("Could not read " + aBase.string());
        return false;
    }
    base = Keybinds::AddHardCodedOptions(base);

    bool collected = false;
    {
        std::lock_guard lock(g_mutex);
        collected = g_collected;
    }
    if (!collected)
    {
        std::vector<Keybinds::Action> actions;
        try
        {
            actions = Keybinds::Collect(g_root, base, g_scheme, Log);
            const bool events = AcceptedEvents::Active();
            const auto contexts = ContextsPath();
            const auto standard = events ? Keybinds::StandardHold(ReadFile(contexts), actions) : std::string();
            if (standard.empty())
            {
                if (events)
                    Log("No common positive hold time found; omitting the opt-in (Hold) entries");
                std::erase_if(actions, [](const auto& a) { return !a.holdOf.empty(); });
            }
            if (!events)
            {
                std::erase_if(actions, [](const auto& a) { return !a.toggleOf.empty(); });
                for (auto& a : actions)
                    a.holdShare = false;
            }
            // A keyboard entry of a game option starts with the option's key until it is saved here
            // (the player's binds from before, or from without this mod).
            auto game = Keybinds::GameKeys(g_settings);
            for (auto& a : actions)
            {
                if (a.name.rfind(Keybinds::kKeyPrefix, 0) != 0)
                    continue;
                auto group = game.find(a.gameGroup);
                if (group == game.end())
                    continue;
                auto key = group->second.find(a.gameOption);
                if (key != group->second.end() && key->second != "None")
                    a.current = key->second;
            }
            // Draw Weapon in a vehicle was Switch Item's key before this entry: it starts with that one.
            {
                auto saved = UserSettings::SavedKeys(g_store);
                std::string switchKey;
                for (const auto& a : actions)
                {
                    if (a.name == std::string(Keybinds::kKeyPrefix) + "switchItem")
                    {
                        auto own = saved.find(a.name);
                        switchKey = own != saved.end() ? own->second : a.current;
                    }
                }
                for (auto& a : actions)
                {
                    if (a.name == std::string(Keybinds::kKeyPrefix) + Keybinds::kVehicleDrawOption && !switchKey.empty())
                        a.current = switchKey;
                }
            }
            Rcf::Apply(g_root, actions, Log);
            for (auto& a : NativeSettings::Read(g_root))
            {
                if (std::none_of(actions.begin(), actions.end(), [&](const auto& b) { return b.name == a.name; }))
                    actions.push_back(std::move(a));
            }
            for (auto& a : ModSettingsKeys::Read(g_root))
            {
                if (std::none_of(actions.begin(), actions.end(), [&](const auto& b) { return b.name == a.name; }))
                    actions.push_back(std::move(a));
            }
            // One run per section, also when a mod has keys in both. Vanilla controller sections first.
            std::stable_sort(actions.begin(), actions.end(), [](const auto& a, const auto& b) {
                bool va = !a.group.empty(), vb = !b.group.empty();
                if (va || vb)
                    return va && !vb;
                return a.section < b.section;
            });
            g_contextsReady = PrepareContexts(contexts, actions, standard);
            if (!g_contextsReady)
            {
                std::erase_if(actions, [](const auto& a) { return !a.holdOf.empty() || !a.toggleOf.empty(); });
                for (auto& a : actions)
                    a.holdShare = false;
            }
            UserSettings::DropUnrecordedSchemeKeys(g_store, actions, Log);
            UserSettings::MoveToSchemes(g_store, actions, Log);
            UserSettings::DropKeys(g_store, Keybinds::BlacklistedEntries(), Log);
        }
        catch (const std::exception& e)
        {
            Log(std::string("Could not collect the mod actions (") + e.what() + "), the menu stays as the game made it");
            actions.clear();
        }
        Log(std::to_string(actions.size()) + " actions");
        for (const auto& a : actions)
        {
            std::string mappings;
            for (const auto& m : a.mappings)
                mappings += (mappings.empty() ? "" : ",") + m;
            Log("  [" + a.section + "] " + a.name + " = " + a.defaultKey + "  \"" + a.label + "\"" +
                (a.pad ? " (controller: " + mappings + (a.scheme ? ", scheme" : "") + ")" : ""));
        }
        // Kept also when the copy below can't be made: collecting again would not help.
        std::lock_guard lock(g_mutex);
        g_actions = std::move(actions);
        g_collected = true;
    }

    // The game opens options.json several times per launch: the copy is written once per content.
    static std::string builtFrom;
    if (builtFrom != base)
    {
        std::vector<Keybinds::Action> actions;
        {
            std::lock_guard lock(g_mutex);
            actions = g_actions;
        }
        std::string merged;
        try
        {
            merged = Keybinds::MergeOptions(base, actions);
        }
        catch (const std::exception&)
        {
        }
        if (merged.empty())
        {
            Log("options.json has an unexpected layout, leaving it alone");
            return false;
        }
        if (!UserSettings::WriteFile(g_generated, merged))
        {
            Log("Could not write " + g_generated.string());
            return false;
        }
        builtFrom = base;
    }
    g_optionsFailed = false;
    return true;
}

void EnsureCollected();

fs::path ContextsPath();

std::string KeyName(int aVk);

// The virtual key of a keyboard or mouse key name (IK_LShift, IK_Mouse4), 0 if none.
int VirtualKey(const std::string& aName)
{
    if (aName == "IK_Alt")
        return VK_MENU;
    for (int vk = 1; vk < 256; ++vk)
    {
        if (KeyName(vk) == aName)
            return vk;
    }
    return 0;
}

// The EInputKey value of a key name, 0 if none.
uint16_t InputKey(const std::string& aName)
{
    for (const auto& [value, name] : InputKeyNames::kAll)
    {
        if (aName == name)
            return static_cast<uint16_t>(value);
    }
    return 0;
}

// Input Loader's merged mappings with the single-key mod mappings marked rebindable. Returns
// false to let the game read the file as it is.
bool GenerateMappings(LPCWSTR aMerged)
{
    // The game reads the file several times per launch; Input Loader writes it once.
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [&] {
        EnsureCollected();
        std::vector<Keybinds::Action> actions;
        {
            std::lock_guard lock(g_mutex);
            actions = g_actions;
        }
        std::vector<Keybinds::ComboHint> hints;
        // A keyboard combination is written only when the event filter can gate its second key, which it
        // does for the actions on the mapping: none if the contexts can't be read.
        auto maps = Keybinds::ContextMaps(ContextsPath());
        auto gate = [&maps](const std::string& aMapping, const std::string& aModifier, const std::string& aKey) {
            return AcceptedEvents::Active() && maps.contains(aMapping) && VirtualKey(aModifier) && InputKey(aKey);
        };
        auto marked = Keybinds::MarkRebindable(aMerged, actions, UserSettings::SavedKeys(g_store), Log, &hints, gate);
        if (!marked.empty())
        {
            ok = UserSettings::WriteFile(g_mappings, marked);
            if (!ok)
                Log("Could not write " + g_mappings.string());
        }
        // The device of a key combination's events (see AcceptedEvents::SetGroups), from the file the game reads.
        AcceptedEvents::SetGroups(Keybinds::GroupDevices(ok ? marked : ReadFile(aMerged)));
        if (!ok)
            return;
        // Hints of actions on a key combination show its main key (see KeyIcons).
        std::vector<KeyIcons::Combo> combos;
        std::set<std::pair<std::string, bool>> hinted; // the hints show an action's first combination per device
        std::vector<AcceptedEvents::KeyCombo> keyCombos;
        for (const auto& c : Keybinds::ComboActions(ContextsPath(), hints))
        {
            if (hinted.insert({c.action, c.pad}).second)
                combos.push_back({c.action, c.pad, c.key, c.modifier});
            // Every keyboard combination of the action is gated (MarkRebindable wrote only known keys).
            if (!c.pad)
                keyCombos.push_back({c.action, InputKey(c.key), VirtualKey(c.modifier)});
        }
        // Only once the game reads the copy with the combinations' rows.
        KeyIcons::SetCombos(combos);
        AcceptedEvents::SetKeyCombos(keyCombos);
        if (!keyCombos.empty())
            Log("Key combinations: " + std::to_string(keyCombos.size()) + " actions on a held key");
    });
    return ok;
}

// Input Loader's merged input contexts, as the game opened them.
fs::path ContextsPath()
{
    return g_root / "r6" / "cache" / "inputContexts.xml";
}

// The controller side of ToggleCrouch's rule while no (Hold) action shares its button. A rule for sharing
// takes it as its resting mode (UpdateHoldOnly applies it); otherwise it is set here.
void SetCrouchMode(Keybinds::EventMode aMode)
{
    bool sharing = false;
    for (auto& r : g_rules)
    {
        if (r.action != "ToggleCrouch")
            continue;
        r.controllerBase = aMode;
        sharing = !r.partnerOf.empty();
    }
    if (!sharing)
        AcceptedEvents::SetSide("ToggleCrouch", true, aMode);
}

// The Dynamic scheme crouches on a hold, so B can dodge on a tap. With crouch on a button of its own
// that hold has no use: crouch then reacts to a tap, as on the other schemes. Other schemes: as set.
void UpdateCrouchTap()
{
    bool tap = false;
    bool agile = false;
    {
        std::lock_guard lock(g_mutex);
        if (!g_crouchTap)
            return;
        agile = g_scheme == "Agile";
        auto crouch = g_current.find(std::string(Keybinds::kPadPrefix) + "crouchToggle");
        auto dodge = g_current.find(std::string(Keybinds::kPadPrefix) + "dodgeDash");
        tap = crouch != g_current.end() && dodge != g_current.end() && crouch->second != dodge->second &&
              crouch->second.rfind("IK_Pad", 0) == 0 && crouch->second.find('+') == std::string::npos;
    }
    // On the dodge's button: the hold the game itself sets for this scheme (not the input file's list,
    // which also takes the press).
    SetCrouchMode(!agile ? Keybinds::EventMode::Keep : (tap ? Keybinds::EventMode::Tap : Keybinds::EventMode::Hold));
}

// A (Hold) action starts on a long press on a device while its key is shared there, and on the press
// otherwise; an action sharing that key gives up its hold there (Sprint (Toggle): its events). Follows
// the keys as they are now, on both devices.
void UpdateHoldOnly()
{
    std::vector<Keybinds::Action> actions;
    std::map<std::string, std::string> current;
    {
        std::lock_guard lock(g_mutex);
        if (!g_holdAll)
            return;
        actions = g_actions;
        current = g_current;
    }
    auto live = Keybinds::HoldOnlyActions(actions, current, ContextsPath());
    for (const auto& h : live)
    {
        // Only actions set up at startup (one with accepted events of its own was left alone).
        if (std::none_of(g_rules.begin(), g_rules.end(), [&](const auto& r) { return r.action == h.action; }))
            continue;
        for (bool pad : {false, true})
            AcceptedEvents::SetSide(h.action, pad, h.Side(pad).shared ? Keybinds::EventMode::Keep : Keybinds::EventMode::All);
    }
    const auto contexts = ContextsPath();
    for (const auto& r : g_rules)
    {
        if (r.partnerOf.empty())
            continue;
        for (bool pad : {false, true})
        {
            bool shared = std::any_of(live.begin(), live.end(), [&](const auto& h) {
                if (!h.Side(pad).shared || std::find(r.partnerOf.begin(), r.partnerOf.end(), h.action) == r.partnerOf.end())
                    return false;
                auto fed = Keybinds::FedActions(contexts, h.Side(pad).mappings);
                return std::find(fed.begin(), fed.end(), r.action) != fed.end();
            });
            AcceptedEvents::SetSide(r.action, pad, shared ? r.giveUp : (pad ? r.controllerBase : r.keyboardBase));
        }
    }
    std::lock_guard lock(g_mutex);
    g_holdLive = std::move(live);
    ++g_holdVersion;
}

// The keys the "(Hold)" entries have now, for the press of another action on them (see AcceptedEvents).
void UpdateHoldKeys()
{
    std::vector<uint16_t> keys;
    {
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            auto key = g_current.find(a.name);
            if (a.holdOf.empty() || key == g_current.end())
                continue;
            for (const auto& [id, text] : InputKeyNames::kAll)
            {
                if (key->second == text && id > 0 && std::find(keys.begin(), keys.end(), id) == keys.end())
                    keys.push_back(static_cast<uint16_t>(id));
            }
        }
    }
    AcceptedEvents::SetHoldKeys(keys);
}

// Input Loader's merged contexts with the hold-only actions marked. Returns false to let the game
// read the file as it is. The decisions also go to AcceptedEvents, which keeps the long press to the
// device whose button is shared.
bool PrepareContexts(const fs::path& aMerged, const std::vector<Keybinds::Action>& actions, const std::string& standard)
{
    // With the per-device event lists, the hold rule is set up for every (Hold) action that may
    // share a button, so the controller side can follow the buttons during play.
    std::vector<Keybinds::HoldOnly> holdOnly;
    bool events = AcceptedEvents::Active();
    if (events)
        holdOnly = Keybinds::HoldOnlyActions(actions, UserSettings::SavedKeys(g_store), aMerged);
#ifdef MKM_TEST
    // Test builds: a file next to the copies turns the hold-only rule off, to compare.
    std::error_code ec;
    if (fs::exists(g_contexts.parent_path() / "test-no-holdonly", ec))
    {
        Log("TEST: hold-only off");
        holdOnly.clear();
    }
#endif
    std::vector<Keybinds::EventRule> rules;
    auto marked = Keybinds::MarkHoldOnly(aMerged, holdOnly, rules, Log);
    // The Dynamic scheme's crouch (see UpdateCrouchTap), set up on every scheme: the scheme can change during
    // play. It sets the controller side of ToggleCrouch's rule, also when the rule is one for sharing.
    bool crouchTap = std::any_of(actions.begin(), actions.end(), [](const auto& a) {
        return a.scheme && a.name == std::string(Keybinds::kPadPrefix) + "crouchToggle";
    });
    if (events && crouchTap && std::none_of(rules.begin(), rules.end(), [](const auto& r) { return r.action == "ToggleCrouch"; }))
        rules.push_back({"ToggleCrouch", Keybinds::EventMode::Keep, Keybinds::EventMode::Keep});
    // The "(Hold)" entries' aliases, see Keybinds::kHoldPrefix, with the game's (Hold) time; the "(Toggle)"
    // entries' aliases, see Keybinds::kTogglePrefix.
    std::vector<AcceptedEvents::AliasOf> aliases;
    {
        int holds = 0, toggles = 0;
        for (const auto& a : actions)
        {
            if (a.pad)
                continue;
            for (bool hold : {true, false})
            {
                if (hold && standard.empty())
                    continue;
                for (const auto& o : hold ? a.holdOf : a.toggleOf)
                {
                    auto alias = std::string(hold ? Keybinds::kHoldPrefix : Keybinds::kTogglePrefix) + o;
                    if (std::any_of(aliases.begin(), aliases.end(), [&](const auto& p) { return p.alias == alias; }))
                        continue;
                    auto kind = !hold         ? AcceptedEvents::AliasKind::Toggle
                                : a.holdTaps ? AcceptedEvents::AliasKind::Tap
                                             : AcceptedEvents::AliasKind::Through;
                    aliases.push_back({alias, o, kind});
                    ++(hold ? holds : toggles);
                    Log(std::string(hold ? "(Hold) alias " : "(Toggle) alias ") + alias + ": " +
                        (kind == AcceptedEvents::AliasKind::Tap ? "tap" : kind == AcceptedEvents::AliasKind::Through
                                                                              ? "press through"
                                                                              : "latch"));
                }
            }
        }
        if (!aliases.empty())
            Log(std::to_string(holds) + " (Hold) aliases (" + standard + " s), " + std::to_string(toggles) +
                " (Toggle) aliases");
    }
    // The menu lets the (Hold) bindings share their key.
    auto shareable = Keybinds::MarkShareable(marked.empty() ? ReadFile(aMerged) : marked,
                                             Keybinds::ShareableActions(actions), Log);
    if (!shareable.empty())
        marked = shareable;
    // Classic scheme: the scripts count the dodge's double tap, see Keybinds::AddClassicDodge. Added on
    // every scheme: the Classic copy of the mapping is only in use on Classic, and the scheme can change.
    {
        auto dodge = std::find_if(actions.begin(), actions.end(), [](const auto& a) {
            return a.scheme && a.name == std::string(Keybinds::kPadPrefix) + "dodgeDash";
        });
        auto legacy = dodge == actions.end() ? std::string() : [&] {
            for (const auto& m : dodge->mappings)
            {
                if (m.size() > 7 && m.compare(m.size() - 7, 7, "_Legacy") == 0)
                    return m;
            }
            return std::string();
        }();
        if (!legacy.empty())
        {
            auto added = Keybinds::AddClassicDodge(marked.empty() ? ReadFile(aMerged) : marked, legacy);
            if (!added.empty())
                marked = added;
        }
    }
    // The "(Hold)" and "(Toggle)" entries' aliases next to their actions, before the vehicle split copies
    // contexts.
    if (!aliases.empty())
    {
        auto added = Keybinds::AddHoldAliases(marked.empty() ? ReadFile(aMerged) : marked, actions, standard);
        if (added.empty())
            return false;
        marked = std::move(added);
    }
    // Draw Weapon in a vehicle on a key of its own (the steps above split it already when they changed
    // anything).
    {
        auto split = Keybinds::AddVehicleDraw(marked.empty() ? ReadFile(aMerged) : marked);
        if (!split.empty())
            marked = split;
    }
    if (marked.empty())
        return false;
    if (!UserSettings::WriteFile(g_contexts, marked))
    {
        Log("Could not write " + g_contexts.string());
        return false;
    }
    AcceptedEvents::Set(rules);
    AcceptedEvents::SetHoldAliases(aliases);
    {
        std::lock_guard lock(g_mutex);
        g_holdOnly = std::move(holdOnly);
        g_rules = std::move(rules);
        g_holdAll = events;
        g_crouchTap = events && crouchTap;
    }
    return true;
}

// Only the game's own settings file, not other files with the same name.
bool IsUserSettingsFile(LPCWSTR aPath)
{
    static const std::wstring settings = [] {
        auto path = g_settings.wstring();
        for (auto& c : path)
            c = c == L'/' ? L'\\' : static_cast<wchar_t>(towlower(c));
        return path;
    }();
    return aPath && !settings.empty() && wcslen(aPath) == settings.size() && EndsWith(aPath, settings);
}

// A complete settings write is waiting to be split (a destination could not be written): retried from the
// per-frame update every 2 s until it commits. The game only keeps its settings in memory meanwhile, as it does
// when its own write fails.
std::atomic<bool> g_splitPending = false;
int g_splitRetries = 0;
// Controller keys the store could not take (StoreGamePadKeys), retried the same way (under g_writeMutex).
std::vector<UserSettings::StoredKey> g_padPending;
std::atomic<bool> g_padWaiting = false;

// Moves what the game wrote into UserSettings.json and keys.json. The file can still be
// incomplete right after the handle closes, so this retries briefly (aAttempts).
void SplitWrittenSettings(int aAttempts = 20)
{
    std::map<std::string, std::string> defaults;
    std::map<std::string, std::pair<std::string, std::string>> mirror;
    {
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            defaults[a.name] = a.defaultKey;
            // Not Draw Weapon in a vehicle: the game has no such option without this mod, and an unknown
            // option in UserSettings.json resets every setting.
            if (a.name.rfind(Keybinds::kKeyPrefix, 0) == 0 && !a.gameOption.empty() &&
                a.gameOption != Keybinds::kVehicleDrawOption)
                mirror[a.name] = {a.gameGroup, a.gameOption};
        }
    }
    std::error_code exists;
    for (int attempt = 0; attempt < aAttempts && fs::exists(g_settingsWrite, exists); ++attempt)
    {
        if (UserSettings::Split(g_settingsWrite, g_settings, g_store, Log, defaults, mirror))
        {
            if (!UserSettings::Archive(g_settingsWrite))
                Log("Could not archive " + g_settingsWrite.string());
            if (g_splitPending.exchange(false))
                Log("Saved the settings the game wrote after " + std::to_string(g_splitRetries) + " retries");
            g_splitRetries = 0;
            return;
        }
        if (attempt + 1 < aAttempts)
            Sleep(25);
    }
    if (!fs::exists(g_settingsWrite, exists) || !UserSettings::HasCompleteWrite(g_settingsWrite))
        return;
    if (!g_splitPending.exchange(true))
        LogError("Could not save the settings the game wrote: " + g_store.string() + " or " + g_settings.string() +
                 " cannot be written. They are kept in " + g_settingsWrite.string() + " and saved once writable.");
    else
        ++g_splitRetries;
}

// Per frame: the pending split, every 2 s, while no write of the game is open.
void RetryPendingSplit()
{
    static ULONGLONG next = 0;
    if (!g_splitPending && !g_padWaiting)
        return;
    auto now = GetTickCount64();
    if (now < next)
        return;
    next = now + 2000;
    std::unique_lock lock(g_writeMutex, std::try_to_lock);
    if (!lock || !g_writeHandles.empty())
        return;
    Busy busy;
    if (!g_padPending.empty() && UserSettings::StoreGamePadKeys(g_store, g_padPending, Log))
    {
        Log("Saved the controller keys after a failed write");
        g_padPending.clear();
    }
    g_padWaiting = !g_padPending.empty();
    if (!g_splitPending)
        return;
    try
    {
        SplitWrittenSettings(1);
    }
    catch (const std::exception& e)
    {
        LogError(std::string("Could not save the settings the game wrote: ") + e.what());
    }
}

// The copy to open in place of a file the game reads, or null to open the file itself.
const fs::path* Served(LPCWSTR aName)
{
    if (IsUserSettingsFile(aName))
    {
        // The game can read its settings before options.json.
        EnsureCollected();
        // Mod sections without the options copy that defines them would reset every setting.
        if (g_optionsFailed)
            return nullptr;
        std::vector<Keybinds::Action> actions;
        {
            std::lock_guard lock(g_mutex);
            actions = g_actions;
        }
        auto merged = UserSettings::WithModSections(aName, g_store, actions);
        if (!merged.empty() && UserSettings::WriteFile(g_settingsRead, merged))
            return &g_settingsRead;
        Log("Could not add the mod sections to " + fs::path(aName).string() + ", the game reads it as it is");
        return nullptr;
    }
    if (IsContextsFile(aName))
    {
        EnsureCollected();
        return g_contextsReady ? &g_contexts : nullptr;
    }
    if (IsMappingsFile(aName))
        return GenerateMappings(aName) ? &g_mappings : nullptr;
    if (IsOptionsFile(aName) && Generate(aName))
        return &g_generated;
    return nullptr;
}

HANDLE WINAPI CreateFileW_Hook(LPCWSTR aName, DWORD aAccess, DWORD aShare, LPSECURITY_ATTRIBUTES aSec, DWORD aDisp,
                               DWORD aFlags, HANDLE aTemplate)
{
    if (!g_createFileW)
    {
        CREATEFILE2_EXTENDED_PARAMETERS params{sizeof(params)};
        params.dwFileAttributes = aFlags & 0xFFFF;
        params.dwFileFlags = aFlags & 0xFFF00000;
        params.dwSecurityQosFlags = aFlags & 0x001F0000;
        params.lpSecurityAttributes = aSec;
        params.hTemplateFile = aTemplate;
        return CreateFile2(aName, aAccess, aShare, aDisp, &params);
    }
    if (t_busy)
        return g_createFileW(aName, aAccess, aShare, aSec, aDisp, aFlags, aTemplate);
    if (aAccess & (GENERIC_WRITE | FILE_WRITE_DATA))
    {
        if (!IsUserSettingsFile(aName))
            return g_createFileW(aName, aAccess, aShare, aSec, aDisp, aFlags, aTemplate);
        // Split into UserSettings.json and keys.json when the game closes the file.
        Busy busy;
        std::lock_guard lock(g_writeMutex);
        if (g_writeHandles.empty() && UserSettings::HasCompleteWrite(g_settingsWrite))
        {
            SplitWrittenSettings();
            // Still pending: the game's new write holds every setting the old one held, newer. The old one is
            // kept as .last; the new one is split once the destinations are writable.
            if (UserSettings::HasCompleteWrite(g_settingsWrite) && !UserSettings::Archive(g_settingsWrite))
            {
                LogError("Could not keep the previous settings write aside, the game's settings write is refused");
                SetLastError(ERROR_SHARING_VIOLATION);
                return INVALID_HANDLE_VALUE;
            }
        }
        HANDLE h = g_createFileW(g_settingsWrite.c_str(), aAccess, aShare, aSec, aDisp, aFlags, aTemplate);
        if (h != INVALID_HANDLE_VALUE)
        {
            g_writeHandles.insert(h);
            g_writeCount = static_cast<int>(g_writeHandles.size());
        }
        return h;
    }

    const fs::path* served = nullptr;
    try
    {
        Busy busy;
        served = Served(aName);
    }
    catch (const std::exception& e)
    {
        // Never out of the hook: the game reads its own file.
        Log(std::string("Could not prepare a file the game opened: ") + e.what());
    }
    if (served && IsOptionsFile(aName))
        Log("Game opened options.json, serving the merged copy");
    return g_createFileW(served ? served->c_str() : aName, aAccess, aShare, aSec, aDisp, aFlags, aTemplate);
}

// The hooks can run on another thread before Attach has stored the original function: call the system directly then.
BOOL CloseHandle_Direct(HANDLE aHandle)
{
    using NtClose_t = LONG(NTAPI*)(HANDLE);
    static auto ntClose = reinterpret_cast<NtClose_t>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtClose"));
    return ntClose && ntClose(aHandle) >= 0;
}

BOOL WINAPI CloseHandle_Hook(HANDLE aHandle)
{
    if (!g_closeHandle)
        return CloseHandle_Direct(aHandle);
    // Nearly every close in the process comes through here: no lock unless a settings write is open.
    if (g_writeCount > 0 && !t_busy)
    {
        std::unique_lock lock(g_writeMutex);
        if (g_writeHandles.erase(aHandle))
        {
            Busy busy;
            auto result = g_closeHandle(aHandle);
            g_writeCount = static_cast<int>(g_writeHandles.size());
            if (result && g_writeHandles.empty())
            {
                try
                {
                    SplitWrittenSettings();
                }
                catch (const std::exception& e)
                {
                    Log(std::string("Could not split the settings the game wrote: ") + e.what());
                }
            }
            return result;
        }
    }
    return g_closeHandle(aHandle);
}

// Scripts may ask before the game read options.json (or if the hook never fired).
void EnsureCollected()
{
    {
        std::lock_guard lock(g_mutex);
        if (g_collected)
            return;
    }
    Busy busy;
    Generate(g_root / "r6" / "config" / "settings" / "platform" / "pc" / "options.json");
}

enum class NameList
{
    Names,
    Defaults,
    Groups,
    Saved
};

void ReturnNames(RED4ext::DynArray<RED4ext::CName>* aOut, NameList aList)
{
    if (!aOut)
        return;
    EnsureCollected();
    auto saved = aList == NameList::Saved ? UserSettings::SavedKeys(g_store) : std::map<std::string, std::string>{};
    std::lock_guard lock(g_mutex);
    for (const auto& a : g_actions)
    {
        std::string value;
        switch (aList)
        {
        case NameList::Names: value = a.name; break;
        case NameList::Defaults: value = a.defaultKey; break;
        case NameList::Groups: value = Keybinds::GroupPath(a); break;
        case NameList::Saved:
            value = !a.modId.empty() || saved.contains(a.name) || !a.current.empty() ? Keybinds::StartKey(a, saved)
                                                                                    : "None";
            break;
        }
        aOut->PushBack(RED4ext::CName(value.c_str()));
    }
}

// Translation keys or their texts, in the same order: each section header, then its actions.
// Entries a mod gave as LocKey# are left out, the game already knows them.
void ReturnStrings(RED4ext::DynArray<RED4ext::CString>* aOut, bool aKeys)
{
    if (!aOut)
        return;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    std::string section;
    for (const auto& a : g_actions)
    {
        if (a.section != section)
        {
            section = a.section;
            auto key = Keybinds::SectionKey(a);
            if (key.rfind("LocKey#", 0) != 0 && a.sectionKey.empty())
                aOut->PushBack(RED4ext::CString((aKeys ? key : Keybinds::SectionText(a)).c_str()));
        }
        auto key = Keybinds::LabelKey(a);
        if (key.rfind("LocKey#", 0) != 0 && a.labelKey.empty())
            aOut->PushBack(RED4ext::CString((aKeys ? key : a.label).c_str()));
    }
}

// Names of the controller entries.
void Native_PadNames(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                     const RED4ext::rtti::IType*)
{
    aFrame->code++;
    if (!aOut)
        return;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    for (const auto& a : g_actions)
    {
        if (a.pad)
            aOut->PushBack(RED4ext::CName(a.name.c_str()));
    }
}

// Entries whose key may be shared with another action, since they then start on a long press: the
// keyboard and controller entries of the game's (Hold) bindings.
void Native_HoldShareNames(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                           const RED4ext::rtti::IType*)
{
    aFrame->code++;
    if (!aOut)
        return;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    for (const auto& a : g_actions)
    {
        if (a.holdShare)
            aOut->PushBack(RED4ext::CName(a.name.c_str()));
    }
}

// For each entry (names, keys, settings groups, at its default key), the names of the other entries
// on the same key that react at the same time, comma separated. See Keybinds::Conflicts.
void Native_Conflicts(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                      const RED4ext::rtti::IType*)
{
    RED4ext::DynArray<RED4ext::CName> names;
    RED4ext::DynArray<RED4ext::CName> keys;
    RED4ext::DynArray<RED4ext::CName> groups;
    RED4ext::DynArray<bool> atDefault;
    RED4ext::GetParameter(aFrame, &names);
    RED4ext::GetParameter(aFrame, &keys);
    RED4ext::GetParameter(aFrame, &groups);
    RED4ext::GetParameter(aFrame, &atDefault);
    aFrame->code++;
    if (!aOut)
        return;
    Busy busy;
    EnsureCollected();
    static const auto options = Keybinds::OptionMappings(g_mappings);
    // What the entries of each name bring to the check. The actions are fixed once collected.
    struct Known
    {
        std::vector<std::string> mappings;
        std::vector<std::string> actions; // a "(Hold)" or "(Toggle)" entry's: the actions it stands for (its alias is not in the index)
        std::string defaultKey;
        bool shareable = false;
    };
    const auto known = [] {
        std::map<std::string, Known> out;
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            auto& k = out[a.name];
            k.mappings.insert(k.mappings.end(), a.mappings.begin(), a.mappings.end());
            if (!a.defaultKey.empty())
                k.defaultKey = a.defaultKey;
            if (a.holdShare)
                k.shareable = true;
            k.actions.insert(k.actions.end(), a.holdOf.begin(), a.holdOf.end());
            k.actions.insert(k.actions.end(), a.toggleOf.begin(), a.toggleOf.end());
        }
        return out;
    }();
    std::vector<Keybinds::BindingEntry> entries;
    {
        for (uint32_t i = 0; i < names.size() && i < keys.size(); ++i)
        {
            Keybinds::BindingEntry e;
            e.name = names[i].ToString();
            e.key = keys[i].ToString();
            e.atDefault = i < atDefault.size() && atDefault[i];
            // Our entries for the game's actions have groups of their own (SettingsModKey..., SettingsModPad...).
            std::string group = i < groups.size() ? groups[i].ToString() : std::string();
            e.game = group.rfind("/key_bindings/SettingsModPad", 0) == 0 || group.rfind("/key_bindings/SettingsModKey", 0) == 0;
            if (Keybinds::IsModGroup(group) && !e.game)
                e.mod = group;
            // The game's section: its group, which ours for game actions carry after the prefix.
            if (e.game)
                e.section = group.substr(std::string("/key_bindings/SettingsModKey").size());
            else if (e.mod.empty() && group.rfind("/key_bindings/", 0) == 0)
                e.section = group.substr(std::string("/key_bindings/").size());
            auto found = options.find(e.name);
            if (found != options.end())
                e.mappings = found->second;
            if (auto k = known.find(e.name); k != known.end())
            {
                e.mappings.insert(e.mappings.end(), k->second.mappings.begin(), k->second.mappings.end());
                // The game has no default for a mod's entry: the mod's key is kept here.
                if (!k->second.defaultKey.empty())
                    e.atDefault = e.key == k->second.defaultKey;
                e.shareable = k->second.shareable;
                e.actions = k->second.actions;
            }
            entries.push_back(std::move(e));
        }
    }
    auto found = Keybinds::Conflicts(ContextsPath(), entries);
    auto join = [](const std::vector<std::string>& aList) {
        std::string line;
        for (const auto& n : aList)
            line += (line.empty() ? "" : ",") + n;
        return line;
    };
    // "conflicts;shared", each comma separated.
    for (std::size_t i = 0; i < found.conflicts.size(); ++i)
        aOut->PushBack(RED4ext::CString((join(found.conflicts[i]) + ";" + join(found.shared[i])).c_str()));
}

// True when the conflicts (aText, as the popup lists them) are not empty and differ from the last
// ones shown, so the popup comes once per change.
void Native_ConflictNotice(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString text;
    RED4ext::GetParameter(aFrame, &text);
    aFrame->code++;
    // The first letter is the device view (keyboard or controller), each told on its own.
    static std::map<char, std::string> announced;
    std::string now = text.c_str();
    char view = now.empty() ? ' ' : now[0];
    if (!now.empty())
        now.erase(0, 1);
    bool notice = !now.empty() && now != announced[view];
    announced[view] = now;
    if (aOut)
        *aOut = notice;
}

// Hold-only actions in use, for the prompt check: "action|keyboard|controller|keyboardShared|controllerShared":
// whether it waits for the hold on each device (1/0), and the actions on its shared key per device (comma list).
void Native_HoldRules(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                      const RED4ext::rtti::IType*)
{
    aFrame->code++;
    if (!aOut)
        return;
    Busy busy;
    std::vector<Keybinds::HoldOnly> live;
    {
        std::lock_guard lock(g_mutex);
        live = g_holdLive;
    }
    auto contexts = g_root / "r6" / "cache" / "inputContexts.xml";
    auto join = [](const std::vector<std::string>& aList) {
        std::string out;
        for (const auto& a : aList)
            out += (out.empty() ? "" : ",") + a;
        return out.empty() ? std::string("-") : out;
    };
    for (const auto& h : g_holdOnly)
    {
        for (const auto& r : g_rules)
        {
            if (r.action != h.action)
                continue;
            auto keep = [](Keybinds::EventMode m) { return m == Keybinds::EventMode::Keep ? "1" : "0"; };
            std::string side[2] = {keep(r.keyboard), keep(r.controller)};
            std::vector<std::string> shared[2] = {r.keyboardShared, r.controllerShared};
            // Both sides follow the keys during play.
            auto now = std::find_if(live.begin(), live.end(), [&](const auto& l) { return l.action == h.action; });
            if (g_holdAll && now != live.end())
            {
                for (int pad = 0; pad < 2; ++pad)
                {
                    side[pad] = now->Side(pad).shared ? "1" : "0";
                    shared[pad] = Keybinds::FedActions(contexts, now->Side(pad).mappings);
                    std::erase(shared[pad], h.action);
                }
            }
            std::string line = h.action + "|" + side[0] + "|" + side[1] + "|" + join(shared[0]) + "|" + join(shared[1]);
            aOut->PushBack(RED4ext::CString(line.c_str()));
        }
    }
}

// Changes each time UpdateHoldOnly runs: the scripts read the rules again.
void Native_HoldRulesVersion(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    if (aOut)
        *aOut = g_holdVersion;
}

// Hold-only actions giving way to an on-screen prompt on their key, see AcceptedEvents::SetBlocked.
void Native_SetHoldBlocked(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    RED4ext::DynArray<RED4ext::CName> actions;
    RED4ext::GetParameter(aFrame, &actions);
    aFrame->code++;
    std::vector<std::string> list;
    for (const auto& a : actions)
        list.push_back(a.ToString());
    AcceptedEvents::SetBlocked(list);
}

// Actions giving way to the menu hold hints on screen, see Keybinds::HoldHintPartners.
void ApplyHintBlock()
{
    std::vector<std::pair<std::string, uint16_t>> blocked;
    {
        std::lock_guard lock(g_mutex);
        for (const auto& [hold, count] : g_hintShown)
        {
            auto partners = g_hintPartners.find(hold);
            if (count <= 0 || partners == g_hintPartners.end())
                continue;
            for (const auto& [action, key] : partners->second)
            {
                for (const auto& [value, name] : InputKeyNames::kAll)
                {
                    if (value > 0 && key == name)
                        blocked.emplace_back(action, static_cast<uint16_t>(value));
                }
            }
        }
    }
    AcceptedEvents::SetHintBlocked(blocked);
}

// Read the source mappings and substitute the keyboard options currently applied to the game.
void UpdateHintPartners()
{
    if (!AcceptedEvents::Active())
        return;
    auto gameKeys = Keybinds::GameKeys(g_settings);
    {
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            if (a.pad || a.gameOption.empty())
                continue;
            if (auto key = g_current.find(a.name); key != g_current.end())
                gameKeys[a.gameGroup][a.gameOption] = key->second;
        }
    }
    auto partners = Keybinds::HoldHintPartners(g_root / "r6" / "cache" / "inputUserMappings.xml", ContextsPath(), gameKeys);
    {
        std::lock_guard lock(g_mutex);
        g_hintPartners = std::move(partners);
    }
    ApplyHintBlock();
}

// A menu's hint for an action appeared (aDelta 1) or went (-1). A hint that went counts only when it appeared
// in the current generation (a session end cleared the earlier ones). Returns the current generation.
void Native_HoldHint(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CName action;
    int32_t delta = 0;
    int32_t generation = 0;
    RED4ext::GetParameter(aFrame, &action);
    RED4ext::GetParameter(aFrame, &delta);
    RED4ext::GetParameter(aFrame, &generation);
    aFrame->code++;
    {
        std::lock_guard lock(g_mutex);
        if (aOut)
            *aOut = g_hintGeneration;
        if (delta < 0 && generation != g_hintGeneration)
            return;
        std::string name = action.ToString();
        auto& count = g_hintShown[name];
        count += delta;
        if (count <= 0)
            g_hintShown.erase(name);
    }
    ApplyHintBlock();
}

// True when a control scheme's controller keys (aScheme: Legacy, Agile, Alternative) differ from its defaults.
void Native_SchemeEdited(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString scheme;
    RED4ext::GetParameter(aFrame, &scheme);
    aFrame->code++;
    if (aOut)
        *aOut = UserSettings::SchemeEdited(g_store, scheme.c_str());
}

// Controller scheme the controller entries were made for.
void Native_PadScheme(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CName* aOut, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    std::lock_guard lock(g_mutex);
    if (aOut)
        *aOut = RED4ext::CName(g_scheme.c_str());
}

// The control scheme changed (aScheme: Legacy, Agile, Alternative): the controller entries that follow
// it take its default buttons, and the game's controller keys are kept for it from now on (the scripts
// then load its keys into the menu). False when the scheme is the one in use.
void Native_SetScheme(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString scheme;
    RED4ext::GetParameter(aFrame, &scheme);
    aFrame->code++;
    std::string next = scheme.c_str();
    EnsureCollected();
    bool changed = false;
    {
        std::lock_guard lock(g_mutex);
        if (!next.empty() && next != g_scheme)
        {
            Log("Control scheme: " + g_scheme + " > " + next);
            g_scheme = next;
            UserSettings::SetScheme(next);
            for (auto& a : g_actions)
            {
                if (auto d = a.schemeDefaults.find(next); d != a.schemeDefaults.end())
                    a.defaultKey = d->second;
            }
            changed = true;
        }
    }
    if (changed)
    {
        UpdateCrouchTap();
        UpdateHoldOnly();
    }
    if (aOut)
        *aOut = changed;
}

// For each action, the RCF mod that keeps its key, else empty.
void Native_RcfMods(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                    const RED4ext::rtti::IType*)
{
    aFrame->code++;
    if (!aOut)
        return;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    for (const auto& a : g_actions)
        aOut->PushBack(RED4ext::CString(a.modId.c_str()));
}

void Native_Names(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                  const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnNames(aOut, NameList::Names);
}

void Native_Defaults(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                     const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnNames(aOut, NameList::Defaults);
}

void Native_Groups(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                   const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnNames(aOut, NameList::Groups);
}

void Native_Saved(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                  const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnNames(aOut, NameList::Saved);
}

void Native_LabelKeys(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                      const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnStrings(aOut, true);
}

void Native_LabelTexts(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame,
                       RED4ext::DynArray<RED4ext::CString>* aOut, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    ReturnStrings(aOut, false);
}

// The keys the menu holds now, for the overrides. Called by the scripts when a session starts
// and when a key changes.
void Native_SetKeys(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    RED4ext::DynArray<RED4ext::CName> names;
    RED4ext::DynArray<RED4ext::CName> keys;
    RED4ext::GetParameter(aFrame, &names);
    RED4ext::GetParameter(aFrame, &keys);
    aFrame->code++;

    EnsureCollected();
    std::vector<InputOverrides::Key> out;
    std::vector<UserSettings::StoredKey> stored;
    bool hintKeysChanged = false;
    std::unique_lock lock(g_mutex);
    for (uint32_t i = 0; i < names.size() && i < keys.size(); ++i)
    {
        std::string name = names[i].ToString();
        for (const auto& a : g_actions)
        {
            if (a.name != name)
                continue;
            out.push_back({name, a.mappings, Keybinds::Fits(a, keys[i].ToString()) ? keys[i].ToString() : a.defaultKey, a.pad});
            auto& current = g_current[name];
            hintKeysChanged |= !a.pad && !a.gameOption.empty() && current != out.back().key;
            current = out.back().key;
            stored.push_back({name, Keybinds::GroupPath(a), out.back().key, a.defaultKey});
        }
    }
    InputOverrides::Set(out);
    lock.unlock();
    // The game's controller keys are kept per scheme as they are set (see UserSettings::Split).
    {
        bool saved = UserSettings::StoreGamePadKeys(g_store, stored, Log);
        std::lock_guard lock(g_writeMutex);
        // The newest key of each entry waits; a later save of other entries leaves it waiting.
        for (const auto& k : stored)
        {
            std::erase_if(g_padPending, [&](const auto& p) { return p.name == k.name && p.group == k.group; });
            if (!saved)
                g_padPending.push_back(k);
        }
        if (!saved && !g_padWaiting)
            LogError("Could not save the controller keys: " + g_store.string() +
                     " cannot be written. They are saved once writable.");
        g_padWaiting = !g_padPending.empty();
    }
    UpdateCrouchTap();
    UpdateHoldOnly();
    UpdateHoldKeys();
    if (hintKeysChanged)
        UpdateHintPartners();
}

// Keys of a key combination: one a mod binds an action to (its buttonGroup id), or one picked in the
// menu ("modifier+key"). Empty for anything else.
void Native_ComboKeys(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                      const RED4ext::rtti::IType*)
{
    RED4ext::CName value;
    RED4ext::GetParameter(aFrame, &value);
    aFrame->code++;
    if (!aOut || value.IsNone())
        return;

    std::string id = value.ToString();
    // A combination picked in the menu: "modifier+key".
    if (auto plus = id.find('+'); plus != std::string::npos)
    {
        aOut->PushBack(RED4ext::CName(id.substr(0, plus).c_str()));
        aOut->PushBack(RED4ext::CName(id.substr(plus + 1).c_str()));
        return;
    }

    EnsureCollected();
    std::lock_guard lock(g_mutex);
    for (const auto& a : g_actions)
    {
        if (a.defaultKey == id && !a.combo.empty())
        {
            for (const auto& k : a.combo)
                aOut->PushBack(RED4ext::CName(k.c_str()));
            return;
        }
    }
}

// The device in use changed (true: a controller), see AcceptedEvents::SetDevice.
void Native_SetDevice(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    bool pad = false;
    RED4ext::GetParameter(aFrame, &pad);
    aFrame->code++;
    AcceptedEvents::SetDevice(pad);
    for (const auto& c : AcceptedEvents::TakeChanged())
        Log("Hold-only: " + c);
}

// A state the game's own toggles end on: what the "(Toggle)" entries latched is let go.
void Native_ReleaseToggles(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    AcceptedEvents::ReleaseToggles();
}

// A menu closed: the "(Toggle)" entries' latches the menu let go are pressed again.
void Native_ResumeToggles(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    AcceptedEvents::ResumeToggles();
}

// False while a session starts or ends, see InputOverrides::SetStable.
void Native_SetStable(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    bool stable = true;
    RED4ext::GetParameter(aFrame, &stable);
    aFrame->code++;
    InputOverrides::SetStable(stable);
    if (!stable)
    {
        AcceptedEvents::Recheck();
        // The menus are gone with the session: no hint is left on screen.
        {
            std::lock_guard lock(g_mutex);
            g_hintShown.clear();
            ++g_hintGeneration;
        }
        ApplyHintBlock();
    }
}

// Stored keys, for the first time the game applies its bindings.
void SetStoredKeys()
{
    EnsureCollected();
    auto saved = UserSettings::SavedKeys(g_store);
    std::vector<InputOverrides::Key> out;
    {
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            out.push_back({a.name, a.mappings, Keybinds::StartKey(a, saved), a.pad});
            g_loaded[a.name] = out.back().key;
            g_current[a.name] = out.back().key;
        }
    }
    InputOverrides::Set(out);
    UpdateCrouchTap();
    UpdateHoldKeys();
    UpdateHintPartners();
}

// Key bindings the Lua companion found in Native Settings UI: name, section, label, key, default.
// Stored for the next launch, when they get their menu entries.
void Native_SetNativeSettings(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    std::array<RED4ext::DynArray<RED4ext::CString>, 5> lists;
    for (auto& list : lists)
        RED4ext::GetParameter(aFrame, &list);
    aFrame->code++;

    std::vector<NativeSettings::Entry> entries;
    for (uint32_t i = 0; i < lists[0].size(); ++i)
    {
        bool complete = true;
        for (const auto& list : lists)
            complete = complete && i < list.size();
        if (complete)
            entries.push_back({lists[0][i].c_str(), lists[1][i].c_str(), lists[2][i].c_str(), lists[3][i].c_str(),
                               lists[4][i].c_str()});
    }
    if (!NativeSettings::Write(g_root, entries))
        Log("Could not store the Native Settings UI key bindings");
}

// Mod Settings key options the scripts found: mod, section, category, var, label, key, default. Those an action carries
// already sync by name; the rest are stored for the next launch, when they get their menu entries.
void Native_SetModSettingsKeys(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    std::array<RED4ext::DynArray<RED4ext::CString>, 7> lists;
    for (auto& list : lists)
        RED4ext::GetParameter(aFrame, &list);
    aFrame->code++;

    std::vector<ModSettingsKeys::Entry> entries;
    for (uint32_t i = 0; i < lists[0].size(); ++i)
    {
        bool complete = true;
        for (const auto& list : lists)
            complete = complete && i < list.size();
        if (complete)
            entries.push_back({lists[0][i].c_str(), lists[1][i].c_str(), lists[2][i].c_str(), lists[3][i].c_str(),
                               lists[4][i].c_str(), lists[5][i].c_str(), lists[6][i].c_str()});
    }
    EnsureCollected();
    std::vector<std::string> taken;
    {
        std::lock_guard lock(g_mutex);
        for (const auto& a : g_actions)
        {
            if (a.name.rfind(ModSettingsKeys::kNamePrefix, 0) != 0)
                taken.push_back(a.name);
        }
    }
    if (!ModSettingsKeys::Write(g_root, entries, taken))
        Log("Could not store the Mod Settings key options");
}

// Mod, category and var of a Mod Settings key option's entry, else empty.
void Native_ModSettingsVar(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                           const RED4ext::rtti::IType*)
{
    RED4ext::CName name;
    RED4ext::GetParameter(aFrame, &name);
    aFrame->code++;
    if (!aOut || name.IsNone())
        return;
    for (const auto& part : ModSettingsKeys::Find(g_root, name.ToString()))
        aOut->PushBack(RED4ext::CString(part.c_str()));
}

// While an entry waits for a key: two keys pressed together. The menu binds a key only once every
// key is released, too late to ask then. One watch for keyboard and mouse and for the controller.
struct KeyWatch
{
    std::mutex mutex;
    std::thread thread;
    std::atomic<bool> running = false;
    std::string combo; // "held+pressed", or empty

    ~KeyWatch()
    {
        running = false;
        if (thread.joinable())
            thread.join();
    }
};
KeyWatch g_watch;

// The game's name of a virtual key, or empty for keys left out: the left mouse button (it picks
// the entry) and the generic Shift, Ctrl and Alt codes (their left and right keys are reported too).
std::string KeyName(int aVk)
{
    switch (aVk)
    {
    case VK_LBUTTON:
    case VK_SHIFT:
    case VK_CONTROL:
    case VK_MENU: return {};
    case VK_XBUTTON1: return "IK_Mouse4";
    case VK_XBUTTON2: return "IK_Mouse5";
    case VK_LMENU:
    case VK_RMENU: return "IK_Alt";
    }
    for (const auto& [value, name] : InputKeyNames::kAll)
    {
        if (value == aVk)
            return std::string_view(name).starts_with("IK_Unknown") ? std::string() : std::string(name);
    }
    return {};
}

// Controller buttons a combination or a search takes, by EInputKey (136 is IK_Pad_A_CROSS, the table names it
// IK_Pad_First). The sticks' axes stay out.
const std::pair<uint16_t, const char*> kPadButtons[] = {
    {136, "IK_Pad_A_CROSS"},      {137, "IK_Pad_B_CIRCLE"},      {138, "IK_Pad_X_SQUARE"},
    {139, "IK_Pad_Y_TRIANGLE"},   {140, "IK_Pad_Start"},         {141, "IK_Pad_Back_Select"},
    {142, "IK_Pad_DigitUp"},      {143, "IK_Pad_DigitDown"},     {144, "IK_Pad_DigitLeft"},
    {145, "IK_Pad_DigitRight"},   {146, "IK_Pad_LeftThumb"},     {147, "IK_Pad_RightThumb"},
    {148, "IK_Pad_LeftShoulder"}, {149, "IK_Pad_RightShoulder"}, {150, "IK_Pad_LeftTrigger"},
    {151, "IK_Pad_RightTrigger"}};

// Names of the keys down now: keyboard and mouse, or controller buttons.
std::vector<std::string> KeysDown(bool aPad, bool aTriggers = false)
{
    std::vector<std::string> out;
    auto add = [&](std::string aName) {
        if (!aName.empty() && std::find(out.begin(), out.end(), aName) == out.end())
            out.push_back(std::move(aName));
    };
    if (aPad)
    {
        // The game's own input, so every controller it reads counts (XInput sees no PlayStation controller).
        for (auto key : AcceptedEvents::PadKeysDown(aTriggers))
        {
            for (const auto& [value, name] : kPadButtons)
            {
                if (value == key)
                    add(name);
            }
        }
        return out;
    }
    for (int vk = 1; vk < 256; ++vk)
    {
        if (GetAsyncKeyState(vk) & 0x8000)
            add(KeyName(vk));
    }
    return out;
}

void StopWatch()
{
    g_watch.running = false;
    if (g_watch.thread.joinable())
        g_watch.thread.join();
}

// A key pressed while another is held makes the combination (held first). A key pressed and
// released on its own is bound alone.
void StartWatch(bool aPad)
{
    StopWatch();
    {
        std::lock_guard lock(g_watch.mutex);
        g_watch.combo.clear();
    }
    g_watch.running = true;
    g_watch.thread = std::thread([aPad] {
        auto has = [](const std::vector<std::string>& aKeys, const std::string& aKey) {
            return std::find(aKeys.begin(), aKeys.end(), aKey) != aKeys.end();
        };
        // Keys already down when the entry started waiting (the click) don't count until pressed again.
        auto prev = KeysDown(aPad);
        std::string held;
        for (int i = 0; i < 1000 && g_watch.running; ++i) // 10 s at most
        {
            auto down = KeysDown(aPad);
            if (!held.empty() && !has(down, held))
                held.clear();
            for (const auto& name : down)
            {
                if (has(prev, name) || name == held)
                    continue;
                if (held.empty())
                {
                    held = name;
                    continue;
                }
                std::lock_guard lock(g_watch.mutex);
                g_watch.combo = held + "+" + name;
                g_watch.running = false;
                return;
            }
            prev = std::move(down);
            Sleep(10);
        }
        g_watch.running = false;
    });
}

void Native_Watch(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, const RED4ext::rtti::IType*)
{
    bool pad = false;
    RED4ext::GetParameter(aFrame, &pad);
    aFrame->code++;
    StartWatch(pad);
}

// The combination pressed while the entry waited ("held+pressed"), or empty; ends the watch.
// A String: a CName made here would not be in the name pool, so the scripts make it (StringToName).
void Native_Combo(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, const RED4ext::rtti::IType*)
{
    aFrame->code++;
    StopWatch();
    std::lock_guard lock(g_watch.mutex);
    if (aOut)
        *aOut = RED4ext::CString(g_watch.combo.c_str());
}

// The keys down right now, joined with "+", or empty (the Find popup draws them while they are held).
void Native_KeysDown(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, const RED4ext::rtti::IType*)
{
    bool pad = false;
    RED4ext::GetParameter(aFrame, &pad);
    aFrame->code++;
    std::string out;
    for (const auto& name : KeysDown(pad, true))
        out += (out.empty() ? "" : "+") + name;
    if (aOut)
        *aOut = RED4ext::CString(out.c_str());
}

// True when the entry takes a key combination, see Keybinds::TakesCombo.
void Native_TakesCombo(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CName name;
    RED4ext::GetParameter(aFrame, &name);
    aFrame->code++;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    std::string n = name.ToString();
    auto a = std::find_if(g_actions.begin(), g_actions.end(), [&](const auto& x) { return x.name == n; });
    if (aOut)
        *aOut = a != g_actions.end() && Keybinds::TakesCombo(*a);
}

// True when the key fits the entry, see Keybinds::Fits. An entry that isn't the plugin's (a game entry
// of the keyboard) takes keyboard and mouse keys.
void Native_Fits(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CName name;
    RED4ext::CName key;
    RED4ext::GetParameter(aFrame, &name);
    RED4ext::GetParameter(aFrame, &key);
    aFrame->code++;
    EnsureCollected();
    std::lock_guard lock(g_mutex);
    std::string n = name.ToString();
    auto a = std::find_if(g_actions.begin(), g_actions.end(), [&](const auto& x) { return x.name == n; });
    if (aOut)
        *aOut = Keybinds::Fits(a != g_actions.end() ? *a : Keybinds::Action{}, key.ToString());
}

// Short text of a key, see Keybinds::KeyText.
void Native_KeyText(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CName key;
    RED4ext::GetParameter(aFrame, &key);
    aFrame->code++;
    if (aOut)
        *aOut = RED4ext::CString(Keybinds::KeyText(key.ToString(), KeyIcons::PlayStation()).c_str());
}

bool IsCombo(const Keybinds::Action& aAction, const std::string& aKey)
{
    return aKey.find('+') != std::string::npos || (aKey == aAction.defaultKey && !aAction.combo.empty());
}

// The entries whose change only applies after a restart: a key combination that differs from startup, a trigger
// in place of a button or the reverse, an entry whose binding the game dropped. Empty when there are none or the player was already told about exactly these.
void Native_RestartNotice(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CName>* aOut,
                          const RED4ext::rtti::IType*)
{
    RED4ext::DynArray<RED4ext::CName> names;
    RED4ext::DynArray<RED4ext::CName> keys;
    RED4ext::GetParameter(aFrame, &names);
    RED4ext::GetParameter(aFrame, &keys);
    aFrame->code++;

    Busy busy;
    EnsureCollected();
    std::map<std::string, std::string> pending;
    {
        std::lock_guard lock(g_mutex);
        for (uint32_t i = 0; i < names.size() && i < keys.size(); ++i)
        {
            std::string name = names[i].ToString();
            std::string key = keys[i].ToString();
            auto loaded = g_loaded.find(name);
            auto action = std::find_if(g_actions.begin(), g_actions.end(), [&](const auto& a) { return a.name == name; });
            if (loaded == g_loaded.end() || action == g_actions.end())
                continue;
            if (key != Keybinds::kUnbound && InputOverrides::Dropped(name, action->mappings))
            {
                pending[name] = key;
                continue;
            }
            if (key == loaded->second)
                continue;
            if (IsCombo(*action, key) || IsCombo(*action, loaded->second) ||
                Keybinds::ChangesKind(*action, key, loaded->second))
                pending[name] = key;
        }
    }
    bool notice = !pending.empty() && pending != g_announced;
    g_announced = pending;
    if (aOut && notice)
    {
        for (const auto& [name, key] : pending)
            aOut->PushBack(RED4ext::CName(name.c_str()));
    }
}

#ifdef MKM_TEST
// Test builds: live buttons of a mapping, see InputOverrides::LiveButtons.
void Native_TestMapping(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::DynArray<RED4ext::CString>* aOut,
                        const RED4ext::rtti::IType*)
{
    RED4ext::CString name;
    RED4ext::GetParameter(aFrame, &name);
    aFrame->code++;
    if (!aOut)
        return;
    for (const auto& s : InputOverrides::LiveButtons(name.c_str()))
        aOut->PushBack(RED4ext::CString(s.c_str()));
}

bool CopyGuarded(uint8_t* aTo, const uint8_t* aFrom, size_t aSize)
{
    __try
    {
        memcpy(aTo, aFrom, aSize);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Test builds: every 8-byte aligned copy of a CName hash in writable private memory, with 0x100 bytes
// around it, written to red4ext/logs/mkm-scan-<name>.txt. Returns the hit count.
// Test builds: every place a byte pattern (hex, "75004700") is in the game's private memory, with the
// bytes around it, written to red4ext/logs/mkm-bytes-<pattern>.txt. Returns the number of hits.
void Native_TestBytes(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString text;
    RED4ext::GetParameter(aFrame, &text);
    aFrame->code++;
    std::string hex = text.c_str();
    std::vector<uint8_t> pattern;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        pattern.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    std::ofstream out(g_root / "red4ext" / "logs" / ("mkm-bytes-" + hex + ".txt"));
    int32_t hits = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    for (auto addr = reinterpret_cast<uint8_t*>(0x10000);
         !pattern.empty() && VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi);
         addr = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize)
    {
        if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || (mbi.Protect & PAGE_GUARD) ||
            !(mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
            continue;
        auto base = static_cast<uint8_t*>(mbi.BaseAddress);
        std::vector<uint8_t> copy(mbi.RegionSize);
        if (!CopyGuarded(copy.data(), base, mbi.RegionSize))
            continue;
        auto cbase = copy.data();
        auto end = cbase + copy.size();
        for (auto at = std::search(cbase, end, pattern.begin(), pattern.end()); at != end && hits < 500;
             at = std::search(at + 1, end, pattern.begin(), pattern.end()))
        {
            ++hits;
            auto from = std::max(cbase, at - 0x60);
            auto to = std::min(end, at + 0x60);
            out << std::hex << "hit " << reinterpret_cast<uintptr_t>(base + (at - cbase)) << " off " << (at - from) << "\n";
            for (auto b = from; b < to; ++b)
            {
                char buf[4];
                snprintf(buf, sizeof(buf), "%02x", *b);
                out << buf << (((b - from) % 32) == 31 ? "\n" : " ");
            }
            out << "\n";
        }
    }
    if (aOut)
        *aOut = hits;
}

void Native_TestScan(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString name;
    RED4ext::GetParameter(aFrame, &name);
    aFrame->code++;
    uint64_t hash = RED4ext::CName(name.c_str()).hash;
    std::ofstream out(g_root / "red4ext" / "logs" / ("mkm-scan-" + std::string(name.c_str()) + ".txt"));
    out << std::hex << "hash " << hash << "\n";
    int32_t hits = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    for (auto addr = reinterpret_cast<uint8_t*>(0x10000); VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi);
         addr = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize)
    {
        if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || (mbi.Protect & PAGE_GUARD) ||
            !(mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
            continue;
        auto base = static_cast<uint8_t*>(mbi.BaseAddress);
        // Copied first: another thread can free the region while it is read.
        std::vector<uint8_t> copy(mbi.RegionSize);
        if (!CopyGuarded(copy.data(), base, mbi.RegionSize))
            continue;
        auto words = reinterpret_cast<const uint64_t*>(copy.data());
        size_t n = mbi.RegionSize / 8;
        for (size_t i = 0; i < n && hits < 2000; ++i)
        {
            if (words[i] != hash)
                continue;
            ++hits;
            auto cbase = copy.data();
            auto cat = cbase + i * 8;
            auto from = std::max(cbase, cat - 0x80);
            auto to = std::min(cbase + mbi.RegionSize, cat + 0x80);
            out << "hit " << reinterpret_cast<uintptr_t>(base + i * 8) << " off " << (cat - from) << "\n";
            for (auto b = from; b < to; ++b)
            {
                char buf[4];
                snprintf(buf, sizeof(buf), "%02x", *b);
                out << buf << (((b - from) % 32) == 31 ? "\n" : " ");
            }
            out << "\n";
        }
    }
    if (aOut)
        *aOut = hits;
}

void Native_TestHash(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, const RED4ext::rtti::IType*)
{
    RED4ext::CString name;
    RED4ext::GetParameter(aFrame, &name);
    aFrame->code++;
    if (aOut)
        *aOut = static_cast<int32_t>(InputOverrides::Hash(name.c_str()));
}

#endif

// Registers a native: script name, function, return type (null for none), parameters as type and name.
template <typename Fn>
void Register(const char* aName, Fn aFn, const char* aReturn, std::initializer_list<std::pair<const char*, const char*>> aParams = {})
{
    auto function = RED4ext::CGlobalFunction::Create(aName, aName, aFn);
    function->flags = {.isNative = true, .isStatic = true};
    for (const auto& [type, name] : aParams)
        function->AddParam(type, name);
    if (aReturn)
        function->SetReturnType(aReturn);
    RED4ext::CRTTISystem::Get()->RegisterFunction(function);
}

void PostRegisterTypes()
{
    Register("ModKeybindsMenu_Names", &Native_Names, "array:CName");
    Register("ModKeybindsMenu_Defaults", &Native_Defaults, "array:CName");
    Register("ModKeybindsMenu_Groups", &Native_Groups, "array:CName");
    Register("ModKeybindsMenu_Saved", &Native_Saved, "array:CName");
    Register("ModKeybindsMenu_LabelKeys", &Native_LabelKeys, "array:String");
    Register("ModKeybindsMenu_LabelTexts", &Native_LabelTexts, "array:String");
    Register("ModKeybindsMenu_PadNames", &Native_PadNames, "array:CName");
    Register("ModKeybindsMenu_HoldShareNames", &Native_HoldShareNames, "array:CName");
    Register("ModKeybindsMenu_Conflicts", &Native_Conflicts, "array:String", {{"array:CName", "names"}, {"array:CName", "keys"}, {"array:CName", "groups"}, {"array:Bool", "atDefault"}});
    Register("ModKeybindsMenu_ConflictNotice", &Native_ConflictNotice, "Bool", {{"String", "text"}});
    Register("ModKeybindsMenu_HoldRules", &Native_HoldRules, "array:String");
    Register("ModKeybindsMenu_HoldRulesVersion", &Native_HoldRulesVersion, "Int32");
    Register("ModKeybindsMenu_SetHoldBlocked", &Native_SetHoldBlocked, nullptr, {{"array:CName", "actions"}});
    Register("ModKeybindsMenu_HoldHint", &Native_HoldHint, "Int32", {{"CName", "action"}, {"Int32", "delta"}, {"Int32", "generation"}});
    Register("ModKeybindsMenu_SchemeEdited", &Native_SchemeEdited, "Bool", {{"String", "scheme"}});
    Register("ModKeybindsMenu_PadScheme", &Native_PadScheme, "CName");
    Register("ModKeybindsMenu_SetScheme", &Native_SetScheme, "Bool", {{"String", "scheme"}});
    Register("ModKeybindsMenu_RcfMods", &Native_RcfMods, "array:String");
    Register("ModKeybindsMenu_SetKeys", &Native_SetKeys, nullptr, {{"array:CName", "names"}, {"array:CName", "keys"}});
    Register("ModKeybindsMenu_SetStable", &Native_SetStable, nullptr, {{"Bool", "stable"}});
    Register("ModKeybindsMenu_ComboKeys", &Native_ComboKeys, "array:CName", {{"CName", "value"}});
    Register("ModKeybindsMenu_RestartNotice", &Native_RestartNotice, "array:CName", {{"array:CName", "names"}, {"array:CName", "keys"}});
    Register("ModKeybindsMenu_Watch", &Native_Watch, nullptr, {{"Bool", "pad"}});
    Register("ModKeybindsMenu_Combo", &Native_Combo, "String");
    Register("ModKeybindsMenu_KeysDown", &Native_KeysDown, "String", {{"Bool", "pad"}});
    Register("ModKeybindsMenu_KeyText", &Native_KeyText, "String", {{"CName", "key"}});
    Register("ModKeybindsMenu_TakesCombo", &Native_TakesCombo, "Bool", {{"CName", "name"}});
    Register("ModKeybindsMenu_Fits", &Native_Fits, "Bool", {{"CName", "name"}, {"CName", "key"}});
    Register("ModKeybindsMenu_SetDevice", &Native_SetDevice, nullptr, {{"Bool", "pad"}});
    Register("ModKeybindsMenu_ReleaseToggles", &Native_ReleaseToggles, nullptr);
    Register("ModKeybindsMenu_ResumeToggles", &Native_ResumeToggles, nullptr);
    Register("ModKeybindsMenu_SetNativeSettings", &Native_SetNativeSettings, nullptr, {{"array:String", "names"}, {"array:String", "sections"}, {"array:String", "labels"}, {"array:String", "keys"}, {"array:String", "defaults"}});
    Register("ModKeybindsMenu_SetModSettingsKeys", &Native_SetModSettingsKeys, nullptr, {{"array:String", "mods"}, {"array:String", "sections"}, {"array:String", "categories"}, {"array:String", "vars"}, {"array:String", "labels"}, {"array:String", "keys"}, {"array:String", "defaults"}});
    Register("ModKeybindsMenu_ModSettingsVar", &Native_ModSettingsVar, "array:String", {{"CName", "name"}});
#ifdef MKM_TEST
    Register("ModKeybindsMenu_TestMapping", &Native_TestMapping, "array:String", {{"String", "mapping"}});
    Register("ModKeybindsMenu_TestHash", &Native_TestHash, "Int32", {{"String", "name"}});
    Register("ModKeybindsMenu_TestScan", &Native_TestScan, "Int32", {{"String", "name"}});
    Register("ModKeybindsMenu_TestBytes", &Native_TestBytes, "Int32", {{"String", "pattern"}});
#endif
    SetStoredKeys();
}
} // namespace

RED4EXT_C_EXPORT bool RED4EXT_CALL Main(RED4ext::v1::PluginHandle aHandle, RED4ext::v1::EMainReason aReason,
                                        const RED4ext::v1::Sdk* aSdk)
{
    switch (aReason)
    {
    case RED4ext::v1::EMainReason::Load:
    {
        g_handle = aHandle;
        g_sdk = aSdk;
        g_root = ModulePath(nullptr).parent_path().parent_path().parent_path();
        g_generated = g_root / "r6" / "cache" / "modkeybinds" / "options.json";
        g_store = g_root / "r6" / "cache" / "modkeybinds" / "keys.json";

        Log("Saved key overrides at startup: " + std::to_string(UserSettings::SavedKeys(g_store).size()));
        g_settings = UserSettings::Path();
        g_settingsRead = g_root / "r6" / "cache" / "modkeybinds" / "UserSettings.read.json";
        g_settingsWrite = g_root / "r6" / "cache" / "modkeybinds" / "UserSettings.write.json";
        g_mappings = g_root / "r6" / "cache" / "modkeybinds" / "inputUserMappings.xml";
        g_contexts = g_root / "r6" / "cache" / "modkeybinds" / "inputContexts.xml";
        std::error_code ec;
        fs::create_directories(g_generated.parent_path(), ec);
        // A write the game made right before a crash may not have been split yet. Its controller keys
        // belong to the scheme that session started with (the one in the settings file), so it is split
        // under that scheme, and the scheme for this session is read afterwards.
        auto scheme = [] {
            return UserSettings::ListValue(g_settings, g_root / "r6" / "config" / "settings" / "options.json",
                                           "/controls/controller", "InputSchemesMode");
        };
        UserSettings::SetOwnOptions(Keybinds::OwnHardCodedOptions(
            ReadFile(g_root / "r6" / "config" / "settings" / "platform" / "pc" / "options.json")));
        try
        {
            UserSettings::SetScheme(scheme());
            if (fs::exists(g_settingsWrite, ec))
            {
                if (UserSettings::HasCompleteWrite(g_settingsWrite))
                    SplitWrittenSettings();
                else if (UserSettings::Archive(g_settingsWrite))
                    Log("Archived the incomplete settings write of the last session");
                else
                    Log("Could not archive the incomplete settings write of the last session");
            }

            // Version 1.0.0 saved the mod sections in UserSettings.json: move them out.
            if (fs::exists(g_settings, ec) && !UserSettings::Split(g_settings, g_settings, g_store, Log))
                Log("Could not sanitize " + g_settings.string());
            g_scheme = scheme();
            UserSettings::SetScheme(g_scheme);
        }
        catch (const std::exception& e)
        {
            Log(std::string("Could not read the saved settings: ") + e.what());
        }

        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&Main), &self);
        auto scripts = ModulePath(self).parent_path() / "scripts";
        aSdk->scripts->Add(aHandle, scripts.c_str());
        {
            auto [blacklisted, whitelisted] = Keybinds::OptInExceptionCounts();
            Log("Opt-in entry exceptions: " + std::to_string(blacklisted) + " blacklisted, " +
                std::to_string(whitelisted) + " whitelisted");
        }

        auto target = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW");
        auto close = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CloseHandle");
        // Both or neither: without the CloseHandle hook, writes could not be split.
        if (!target || !close ||
            !aSdk->hooking->Attach(aHandle, reinterpret_cast<void*>(close), reinterpret_cast<void*>(&CloseHandle_Hook),
                                   reinterpret_cast<void**>(&g_closeHandle)))
        {
            Log("Could not hook CloseHandle, the mod sections will not appear");
        }
        else if (!aSdk->hooking->Attach(aHandle, reinterpret_cast<void*>(target),
                                        reinterpret_cast<void*>(&CreateFileW_Hook),
                                        reinterpret_cast<void**>(&g_createFileW)))
        {
            Log("Could not hook CreateFileW, the mod sections will not appear");
        }

        if (!InputOverrides::Attach(aSdk, aHandle))
            Log("Could not hook the game's key binding overrides, mod keys changed in the menu will not apply");
        if (!AcceptedEvents::Attach(aSdk, aHandle))
            Log("ERROR: the game's input event functions were not found (other game version?): (Hold) entries and shared keys are off, the game's input is left as it is");
        else
            Log("Event filter: event delivery hook");
        if (!AcceptedEvents::AttachRaw(aSdk, aHandle))
            Log("ERROR: the game's raw input function was not found (other game version?): controller combinations can't be recorded and Find key takes no controller button");
        if (!KeyIcons::Attach(aSdk, aHandle))
            Log("Could not guard the game's key icon lookup (other game version?)");
        // Keys changed in a session are applied on the main thread, once per frame.
        static RED4ext::v1::GameState running{nullptr, [](RED4ext::CGameApplication*) {
                                                  InputOverrides::Update();
                                                  RetryPendingSplit();
#ifdef MKM_LOCKSTATS
                                                  for (const auto& c : AcceptedEvents::TakeChanged())
                                                      Log(c);
#endif
                                                  return false;
                                              },
                                              nullptr};
        if (!aSdk->gameStates->Add(aHandle, RED4ext::EGameStateType::Running, &running))
            Log("Could not add the per-frame update, mod keys changed in the menu will not apply");

        auto rtti = RED4ext::CRTTISystem::Get();
        rtti->AddPostRegisterCallback(PostRegisterTypes);
        Log("Loaded, game folder: " + g_root.string());
        Log("Controller scheme: " + (g_scheme.empty() ? std::string("unknown") : g_scheme));
        break;
    }
    case RED4ext::v1::EMainReason::Unload:
    {
        StopWatch();
        InputOverrides::Detach(aSdk, aHandle);
        AcceptedEvents::Detach(aSdk, aHandle);
        KeyIcons::Detach(aSdk, aHandle);
        auto target = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW");
        if (target && g_createFileW)
            aSdk->hooking->Detach(aHandle, reinterpret_cast<void*>(target));
        auto close = GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CloseHandle");
        if (close && g_closeHandle)
            aSdk->hooking->Detach(aHandle, reinterpret_cast<void*>(close));
        break;
    }
    }
    return true;
}

RED4EXT_C_EXPORT void RED4EXT_CALL Query(RED4ext::v1::PluginInfo* aInfo)
{
    aInfo->name = L"Mod Keybinds Menu";
    aInfo->author = L"Elias";
    aInfo->version = RED4EXT_V1_SEMVER(MKM_VERSION_MAJOR, MKM_VERSION_MINOR, MKM_VERSION_PATCH);
    aInfo->runtime = RED4EXT_V1_RUNTIME_VERSION_LATEST;
    aInfo->sdk = RED4EXT_V1_SDK_VERSION_CURRENT;
}

RED4EXT_C_EXPORT uint32_t RED4EXT_CALL Supports()
{
    return RED4EXT_API_VERSION_1;
}
