#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Keybinds
{
// One rebindable keyboard action that a mod added to the game's input mappings.
struct Action
{
    std::string name;       // overridableUI name, also the settings var name
    std::string defaultKey; // key from the mod's input file, e.g. IK_L, or a buttonGroup id
    std::string section;    // mod name, one menu section per mod
    std::string label;      // action text shown in the menu
    std::vector<std::string> mappings; // input mappings that carry the action
    std::vector<std::string> combo;    // keys of the default key combination, else empty
    std::string current;               // Native Settings UI, RCF: key the mod has
    bool placeholder = false;          // bound to an empty buttonGroup, another mod fills in the key
    std::string modId;                 // RCF: the mod that keeps this key, else empty
    std::string labelKey;              // translation key the mod registers for the label, else empty
    bool pad = false;                  // a controller button: shown while a controller is in use
    std::string group;                 // settings group, when not the section's own (vanilla controller keys)
    std::string sectionKey;            // translation key of the section header, when the game has one
    std::vector<std::string> labelKeys; // keys filled into a label like "% / %", as the game's own entries do
    std::string labelFormat;           // such a label, when it isn't the game's (a controller entry's "% (Vehicle)")
    bool scheme = false;               // a controller entry whose buttons come from a control scheme's copy
    std::map<std::string, std::string> schemeDefaults; // ...and its button per scheme (Legacy, Agile, Alternative)
    std::map<std::string, std::string> schemeButtons;  // ...and each scheme copy it is in, with its button there
    std::string place;                 // controller entries: where the button applies, empty on foot
    std::string holdOption;            // controller entry of a "(Hold)" binding or Scan (Toggle): the game's option, e.g. sprintHold
    std::vector<std::string> gameActions; // ...and the game actions its mappings feed, e.g. Sprint
    bool holdShare = false;            // ...and its button may be shared: it starts on a long press then
    bool buttonMapping = true;         // its mappings are buttons (not an axis): a key combination can go there
    std::string gameOption;            // an entry for a game action (MKKey_, MKPad_): the game's own option
    std::string gameGroup;             // ...and that option's settings group
    std::vector<std::string> holdOf;   // an opt-in "(Hold)" entry: the game actions a long press on its key taps
    std::vector<std::string> toggleOf; // an opt-in "(Toggle)" entry: the game actions a press on its key latches
    bool holdTaps = false;             // ...a "(Hold)" entry whose actions get a tap (HoldTaps), else pressed through
};

// Opt-in "(Hold)" entries (MKKey_<option>Hold, MKPad_<option>Hold): a long press of their key acts as the
// option's action, so the key can do another action on a tap. Each such action X gets an alias action
// kHoldPrefix + X on the mapping kHoldPrefix + <option> + "_Button", next to X in its contexts, with the hold
// time of the game's own (Hold) bindings (StandardHold). X: every action the option's key feeds, or only its
// tap actions when its held action is read as a tap (HoldTaps). The plugin drops the alias's events; when its
// hold completes X gets a tap (holdTaps) or is pressed until the key is let go (AcceptedEvents).
inline constexpr const char* kHoldPrefix = "ModKeybindsHold_";

// Opt-in "(Toggle)" entries (MKKey_<option>Toggle, MKPad_<option>Toggle): a press of their key latches the
// option's action down, the next press lets it go. Alias kTogglePrefix + X on the mapping kTogglePrefix +
// <option> + "_Button", next to X in its contexts, without a hold.
inline constexpr const char* kTogglePrefix = "ModKeybindsToggle_";

// Maintained exceptions to the rules for the opt-in "(Hold)" and "(Toggle)" entries, compiled in from
// data/hold-toggle-exceptions.json (tools/hold_toggle_exceptions.py, run by the build): entry names without
// the MKKey_ / MKPad_ prefix, e.g. mapToggle. A blacklisted entry is not made; a whitelisted one is made for
// an option the rule leaves out, when its key feeds an action. Returns (blacklisted, whitelisted).
std::pair<std::size_t, std::size_t> OptInExceptionCounts();

// The blacklisted entry names, prefixed (MKKey_..., MKPad_...).
std::vector<std::string> BlacklistedEntries();

// Actions the game's scripts read as a tap (tools/tap_actions.py, src/TapActions.hpp). An option whose held
// action is one of them gets a "(Hold)" entry that taps its tap actions; for any other the entry presses every
// action of the key from the completed hold until the key is let go, as if held since the key went down.
bool HoldTaps(const std::string& aAction);

// The hold time of the game's own (Hold) bindings whose key may be shared (Sprint, Crouch: 0.3 s), from the
// input contexts (aXml). Empty when there is none or they differ.
std::string StandardHold(const std::string& aXml, const std::vector<Action>& aActions);

// Input contexts (aXml) with the aliases of the "(Hold)" and "(Toggle)" entries in aActions: next to each
// action they stand for, in its live contexts; the "(Hold)" ones with the hold time aHold. Empty if unchanged.
std::string AddHoldAliases(const std::string& aXml, const std::vector<Action>& aActions, const std::string& aHold);

// A "(Hold)" action whose key is shared with another action on foot: it should start only once the
// key is held (a long press), so a tap does the other action. Decided per device, the same way.
struct HoldSide
{
    std::string entry;                 // the action's entry for the device (MKKey_..., MKPad_...)
    bool shared = false;               // its key is shared
    std::vector<std::string> mappings; // mappings of the entries it shares with
};

struct HoldOnly
{
    std::string action; // game action, e.g. Sprint
    std::string option; // the game's (Hold) option, e.g. sprintHold
    HoldSide keyboard;
    HoldSide controller;

    HoldSide& Side(bool aPad) { return aPad ? controller : keyboard; }
    const HoldSide& Side(bool aPad) const { return aPad ? controller : keyboard; }
};

// How a device's copy of an action's accepted events is set.
enum class EventMode
{
    Keep,  // as in the input contexts
    All,   // empty: every event
    NoHold, // without the hold events
    None,   // no event from the device (a pattern event a button never sends)
    Tap,    // pressed and released only: reacts to a tap, not to a hold
    Hold    // hold complete only: reacts to a hold, not to a tap
};

struct EventRule
{
    std::string action;
    EventMode keyboard = EventMode::Keep;
    EventMode controller = EventMode::Keep;
    // For a hold-only action: the actions on its shared key, per device. A prompt for one of them
    // (its input action) on screen makes the hold-only action give way.
    std::vector<std::string> keyboardShared;
    std::vector<std::string> controllerShared;
    // For an action that may share a key with a hold-only action (it gives up its hold there, or
    // Sprint (Toggle) its events): those actions, the mode while unshared and the one while shared.
    std::vector<std::string> partnerOf;
    EventMode keyboardBase = EventMode::Keep;
    EventMode controllerBase = EventMode::Keep;
    EventMode giveUp = EventMode::Keep;
};

// Keys of the game's own key binding options in its settings file: group path -> option -> key.
std::map<std::string, std::map<std::string, std::string>> GameKeys(const std::filesystem::path& aUserSettings);

// The hold-only actions for the keys a session starts with (aSaved, else the entries' own keys): the
// entries of a (Hold) option on the same key as another entry of their device (on the keyboard, an
// entry of the game's own options). aAll: also the (Hold) actions that share nothing now but may
// (holdShare). They get the same setup with every event on both devices, so a key shared later counts
// at once.
// aContexts (the merged input contexts): only entries whose actions can react at the same time count.
std::vector<HoldOnly> HoldOnlyActions(const std::vector<Action>& aActions,
                                      const std::map<std::string, std::string>& aSaved,
                                      const std::filesystem::path& aContexts = {});

// True when actions fed by the two sets of mappings can react at the same time: they are in one live
// context (with its includes) and in one section of the game (a Settings context with its includes).
bool ActTogether(const std::filesystem::path& aContexts, const std::vector<std::string>& aMappingsA,
                 const std::vector<std::string>& aMappingsB);

// The actions that aMappings feed during play (aContexts: the merged input contexts).
std::vector<std::string> FedActions(const std::filesystem::path& aContexts, const std::vector<std::string>& aMappings);

// Actions of the (Hold) bindings whose key may be shared (holdShare entries), e.g. Sprint, Crouch.
std::set<std::string> ShareableActions(const std::vector<Action>& aActions);

// The Classic scheme dodges on a double tap, which the game counts itself. It misses the taps on a
// button that also has a hold (the press is held back and arrives together with the release), so a
// dodge moved to such a button never fires. Input contexts (aXml) with an action of ours on aMapping
// (the dodge's Classic copy) next to every Dodge: it gets the plain presses, and the scripts count
// them (ClassicDodge.reds). Empty if unchanged.
inline constexpr const char* kClassicDodge = "ModKeybindsDodge";
std::string AddClassicDodge(const std::string& aXml, const std::string& aMapping);

// Draw Weapon in a vehicle: the game draws on Switch Item, one key for on foot and vehicles. The
// mappings get a copy of SwitchItem_Button with its own option (kVehicleDrawOption, in the Vehicle
// section), and the vehicle contexts use it: a copy of Items with Switch Item on that mapping, and the
// draw hint's action (EnterCombatMode), and the draw of vehicles with weapons of their own
// (MountedWeapons_SwitchWeapons). Input contexts (aXml) split like that; empty if unchanged.
inline constexpr const char* kVehicleDrawOption = "vehicleDrawWeapon";
std::string AddVehicleDraw(const std::string& aXml);

// Menu hold actions (the game's hold list, e.g. upgrade_cyberware) and the other actions on their keyboard key
// that react in the same menus (e.g. next_menu when Next Item is on E). While a menu shows a hint for the hold
// action, those give way, so holding the key does what the hint says. Keys as bound now (aGameKeys, see
// GameKeys); mouse buttons are left out (they click in every menu).
std::map<std::string, std::vector<std::pair<std::string, std::string>>> HoldHintPartners(
    const std::filesystem::path& aMappings, const std::filesystem::path& aContexts,
    const std::map<std::string, std::map<std::string, std::string>>& aGameKeys);

// Input contexts (aXml) with aActions taken out of the menu's conflict checks (the Settings*
// contexts), so their key can be shared with another action: an included context that holds one
// is written out in place without it. Gameplay contexts stay as they are. Empty if unchanged.
std::string MarkShareable(const std::string& aXml, const std::set<std::string>& aActions,
                          const std::function<void(const std::string&)>& aLog);

// Merged input contexts (aMerged) with what the hold-only actions need, and the event rules for
// AcceptedEvents. A hold-only action gets acceptedEvents "hold complete" and "released" (one with a
// list of its own is left alone), kept on the devices where its button is shared. An action it
// shares with that reacts to a hold (hold events in its list, or a <hold> without a list) loses the
// hold on that device; without a list it gets one with every other event. aLive (the per-device
// hooks are active): every action that could share a key with one gets that setup too, at its own
// events while unshared, so sharing follows the keys during play (EventRule::partnerOf). Empty if the
// contexts need no change.
std::string MarkHoldOnly(const std::filesystem::path& aMerged, const std::vector<HoldOnly>& aHoldOnly,
                         std::vector<EventRule>& aRules,
                         const std::function<void(const std::string&)>& aLog);

// Prefix of the controller entries this mod adds for an action that has a keyboard entry; the
// rest of the name is that entry's. Its controller button gets this as overridableUI.
inline constexpr const char* kPadPrefix = "MKPad_";

// Prefix of the keyboard entries this mod adds for the game's own key binding options; the rest of
// the name is the option's. The option's keyboard buttons get this as overridableUI in the copy of
// the mappings, so the plugin applies the key like any other (combinations, a shared key at once),
// and the game's option, hidden in the menu, keeps a copy of a single key.
inline constexpr const char* kKeyPrefix = "MKKey_";

// Key of an entry the player unbound (the game's own value for an action without a key). Kept as
// the player's choice. An entry without a stored key ("None") was never set and gets the mod's key.
inline constexpr const char* kUnbound = "IK_None";

// A key no keyboard or controller sends (a reserved key code): the mappings file's stand-in for a
// controller entry that has no button yet.
inline constexpr const char* kNoKey = "IK_Unknown0A";

// The key an action starts a session with: RCF's for keys it keeps (the scripts copy every
// change to RCF), else the one saved in the menu, else the mod's.
std::string StartKey(const Action& aAction, const std::map<std::string, std::string>& aSaved);

// False for a key the entry can't take: a key of the other device, or on a controller entry a trigger
// for a button or the reverse (the game then drops the button from the mapping until it restarts), except on
// an entry of a mod's action, whose mapping gets the button at the next launch (MarkRebindable). A
// combination is two keys of the entry's kind, no triggers, not for Native Settings UI or RCF keys.
// Unbound and the entry's default fit any entry.
bool Fits(const Action& aAction, const std::string& aKey);

// True when aKey is a trigger and the entry's row was loaded with a button (aLoaded, its key at startup), or
// the reverse: the game drops the row or never presses the action until it restarts.
bool ChangesKind(const Action& aAction, const std::string& aKey, const std::string& aLoaded);

// True for an entry that takes a key combination: a button mapping (not an axis), not a key Native
// Settings UI or RCF reads (a single key), not a trigger (an axis to the game). Both devices.
bool TakesCombo(const Action& aAction);

// The menu shows display names through the game's translation system, so options.json gets
// keys and the scripts register the text for them with Codeware.
inline constexpr const char* kLabelKeyPrefix = "ModKeybindsMenu-";

// True for the settings groups this mod adds (one per mod section).
bool IsModGroup(const std::string& aGroup);

// Translation key for an action's label.
std::string LabelKey(const Action& aAction);

// Settings group of the action's section, e.g. /key_bindings/SettingsModLetThereBeFlight.
std::string GroupPath(const Action& aAction);

// Translation key and text of the action's section header.
std::string SectionKey(const Action& aAction);
std::string SectionText(const Action& aAction);

using LogFn = std::function<void(const std::string&)>;

// Mod-added actions: overridableUI names in Input Loader's merged mappings that the base
// mappings and the base options.json don't already have, plus mod mappings with a single
// key and no overridableUI (by mapping name). Controller entries: a mod's own controller
// overridableUI, and for each keyboard action (mod or vanilla) whose mappings hold exactly one
// controller button without one, an entry named kPadPrefix + the action.
// Sorted by section; vanilla controller entries first, in the game's order. aScheme is the
// controller scheme in use (Legacy, Agile, Alternative): some mappings have a copy per scheme.
std::vector<Action> Collect(const std::filesystem::path& aRoot, const std::string& aBaseOptions,
                            const std::string& aScheme, const LogFn& aLog);

// A row bound to a key combination picked in the menu carries this prefix + the entry's name as its
// overridableUI. Mod Settings sets its single key on every row named like its option, on each pass of
// the game's ApplyOverrides, and replaced the combination that way.
inline constexpr const char* kComboRowPrefix = "ModKeybindsCombo_";

// Merged mappings (aMerged) with overridableUI added to the single-key mappings in aActions,
// so the game lets them be rebound. Empty if there is nothing to add.
// aSaved holds the stored keys. A key combination picked in the menu: two controller buttons go into the
// action's mapping as a buttonGroup, as many as the game allows; two keyboard or mouse keys
// ("IK_LControl+IK_K") as the second key alone, for the event filter (AcceptedEvents::SetKeyCombos), only
// when aKeyCombo(mapping, first key, second key) says the filter can gate it; otherwise the row keeps its key. A controller entry without a default button gets a row with its
// saved button. The keyboard buttons of a game option get the name of our entry for it (kKeyPrefix).
// A key combination written into a mapping: its device, its main key (the one pressed last) and the
// key held before it.
struct ComboHint
{
    std::string mapping;
    bool pad = false;
    std::string key;
    std::string modifier;
};

std::string MarkRebindable(const std::filesystem::path& aMerged, const std::vector<Action>& aActions,
                           const std::map<std::string, std::string>& aSaved, const LogFn& aLog,
                           std::vector<ComboHint>* aHints = nullptr,
                           const std::function<bool(const std::string&, const std::string&, const std::string&)>& aKeyCombo = {});

// The input actions (of any context in aContexts) that use a mapping in aHints, each with the hint's
// device, main key and modifier: one per action and combination (an action can carry several).
struct ActionCombo
{
    std::string action;
    bool pad = false;
    std::string key;
    std::string modifier;
};
std::vector<ActionCombo> ComboActions(const std::filesystem::path& aContexts, const std::vector<ComboHint>& aHints);
// The mappings that an action of aContexts uses. Empty if the file can't be read.
std::set<std::string> ContextMaps(const std::filesystem::path& aContexts);

// aBaseOptions with one group per section added. Groups from an older run are replaced.
// Adds the options of No More Hard-coded Keybinds that saved settings may hold, when the game's lack them.
std::string AddHardCodedOptions(const std::string& aOptions);
// (group, option) of the options above that aOptions (the game's options.json) lacks: only this mod
// defines them, so they must stay out of UserSettings.json. Only Draw Weapon in a vehicle if aOptions
// can't be read.
std::set<std::pair<std::string, std::string>> OwnHardCodedOptions(const std::string& aOptions);
std::string MergeOptions(const std::string& aBaseOptions, const std::vector<Action>& aActions);

// A key binding entry for the conflict check.
struct BindingEntry
{
    std::string name;                  // settings var name
    std::string key;                   // its key, a combination as "IK_A+IK_B"
    std::vector<std::string> mappings; // mappings it sets; empty: the mod reads the key itself
    std::vector<std::string> actions;  // actions it sets besides those of its mappings (a "(Hold)" entry's)
    bool atDefault = false;            // at its default key (the game's, or the mod's)
    std::string mod;                   // settings group of the mod section it is in, empty for the game's
    bool game = false;                 // an entry of ours for a game action, keyboard or controller (MKKey_, MKPad_)
    std::string section;               // the game's section it is in (SettingsLocomotion, ...), empty for a mod's
    bool shareable = false;            // a (Hold) entry that may share its key (tap / hold)
};

// Mappings of each overridableUI name in a mappings file (aMappings).
std::map<std::string, std::vector<std::string>> OptionMappings(const std::filesystem::path& aMappings);

// For each entry, the other entries on the same key, as conflicts or shared bindings. A conflict:
// both can react at the same time (their actions are in one gameplay context of aContexts, the
// merged input contexts, or one of them reads the key itself) and they act in the same section of
// the game (its Settings contexts: on foot, vehicle, menus, ...; a mod's action takes the section of
// the game's actions next to it). At least one must be a mod's entry, or both entries of ours for
// game actions (the game's menu checks its own entries). Two entries at their default keys are
// shared unless they are from two different mods (mods pick defaults that fit the game, not each
// other). Every other pair on one key is a shared binding: never active at the same time. Not
// listed: a (Hold) entry with a non-(Hold) one (tap / hold), entries feeding the same action, and
// entries whose mappings no context uses.
struct SharedKeys
{
    std::vector<std::vector<std::string>> conflicts; // per entry
    std::vector<std::vector<std::string>> shared;    // per entry
};
SharedKeys Conflicts(const std::filesystem::path& aContexts, const std::vector<BindingEntry>& aEntries);

// Short text of a key for both devices, Xbox names for controller buttons as in the game's own
// labels: "IK_Pad_LeftShoulder" -> "LB", "IK_F3" -> "F3", a combination as "LB + A". aPlayStation: PlayStation
// names for the buttons that differ ("L1 + Cross").
std::string KeyText(const std::string& aKey, bool aPlayStation = false);

// "vehicleFlightLinearBrake" -> "Vehicle Flight Linear Brake"
std::string Humanize(const std::string& aText);

// For each buttonGroup of a mappings file (aXml), in file order: true for one of controller buttons. The game
// sends a group's events with binding word IK_Count (340) + its index in the file it read.
std::vector<bool> GroupDevices(const std::string& aXml);
} // namespace Keybinds
