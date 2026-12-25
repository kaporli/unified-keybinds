#pragma once

#include <string>
#include <vector>

#include <RED4ext/RED4ext.hpp>

#include "Keybinds.hpp"

// Accepted events per device. inputContexts.xml sets an action's accepted events per action, the
// same for every device. Each rule says per device: as set, every event, without the hold events, ...
// So a (Hold) action sharing a button starts on a long press only on the device where it is shared,
// and the action it shares with stops reacting to that hold there.
// Game 2.51: a hook on the game's event delivery passes or drops each event of an action with a rule,
// the device taken from the event's key. If any function is not found, nothing is hooked and the
// game's input is left as it is.
namespace AcceptedEvents
{
bool Attach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle);
void Detach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle);

// True when the game's functions were found and hooked.
bool Active();

// The game's raw input (every key and button event of a frame, before the actions), hooked on its own: false
// when its function was not found.
bool AttachRaw(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle);

// Controller buttons held now (EInputKey values), on any controller the game reads. With aTriggers, a trigger
// pressed past a light touch counts too. Empty without AttachRaw.
std::vector<uint16_t> PadKeysDown(bool aTriggers);

// What a "(Hold)" or "(Toggle)" entry's alias does to the action it stands for.
enum class AliasKind
{
    Tap,     // a completed hold taps it (Keybinds::HoldTaps)
    Through, // a completed hold presses it, as if held since the key went down, until the key is let go
    Toggle   // a press latches it down, the next press lets it go
};
struct AliasOf
{
    std::string alias;
    std::string original;
    AliasKind kind;
};

// The "(Hold)" and "(Toggle)" entries' aliases (Keybinds::kHoldPrefix, kTogglePrefix), before the game loads
// its input contexts. Needs Active.
void SetHoldAliases(const std::vector<AliasOf>& aAliases);

// Lets go of every action a "(Toggle)" entry latched, delivered at once (a state the game's own Toggle Aiming
// ends on: a scene, the vehicle; and the session's end).
void ReleaseToggles();

// A menu closed: what a "(Toggle)" entry latched and the game let go when the menu took the input is pressed
// again at once.
void ResumeToggles();

// The keys (EInputKey values) the "(Hold)" entries are bound to now: a press of another action on one of
// them waits until the hold is decided.
void SetHoldKeys(const std::vector<uint16_t>& aKeys);

// The buttonGroups (key combinations) of the mappings file the game reads, in file order: true for one of
// controller buttons. Their events carry binding word 340 + the group's index.
void SetGroups(const std::vector<bool>& aPad);

// Keyboard and mouse key combinations: the action's row is bound to the second key alone. A press of that
// key reaches the action only while the first key (modifier, a virtual key code) is held, held as long as
// the player likes; while it is held, the key's other actions get no press. The press decides the events
// that follow it (hold, release). Needs Active.
struct KeyCombo
{
    std::string action;
    uint16_t key = 0;    // EInputKey of the second key, the binding word of its events
    int modifierVk = 0;  // the first key
};
void SetKeyCombos(const std::vector<KeyCombo>& aCombos);

// Before the game loads its input contexts.
void Set(const std::vector<Keybinds::EventRule>& aRules);

// Hold-only actions that give way to an on-screen prompt on their key: their hold doesn't count
// on the device in use while they are listed. Empty: none.
void SetBlocked(const std::vector<std::string>& aActions);

// Actions giving way to a menu's hold hint on their key (see Keybinds::HoldHintPartners): no event from
// the keyboard while they are listed. Empty: none.
void SetHintBlocked(const std::vector<std::pair<std::string, uint16_t>>& aActions);

// Changes one device's side of an action's rule (the action must have a rule since Set). aPad: the controller.
void SetSide(const std::string& aAction, bool aPad, Keybinds::EventMode aMode);

// The device in use (the game's InputSchemes.Device): true for a controller.
void SetDevice(bool aPad);

// A session is about to start or end: what the aliases hold is let go now, while its objects are the
// session's; the aliases' objects are checked again before they are read.
void Recheck();

// For the log: what was changed or left alone since the last call.
std::vector<std::string> TakeChanged();
} // namespace AcceptedEvents
