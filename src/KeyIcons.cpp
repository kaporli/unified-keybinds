#include "KeyIcons.hpp"

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <share.h>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <RED4ext/RTTISystem.hpp>
#include <RED4ext/Scripting/Natives/Generated/red/ResourceReferenceScriptToken.hpp>
#include <RED4ext/Scripting/Natives/Generated/ink/InputDisplayController.hpp>
#include <RED4ext/Scripting/Utils.hpp>

#include "InputKeyNames.hpp"
#include "InputOverrides.hpp"

namespace
{
// 2.51 GetInputKeyName and the key table lookup in its in-range branch.
constexpr uint8_t kNamePattern[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89,
                                    0x7C, 0x24, 0x18, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x40, 0x45, 0x8B, 0x08,
                                    0x33, 0xFF, 0x4D, 0x8B, 0xF0, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF1, 0x41,
                                    0x8D, 0x41, 0xFF, 0x3D, 0x55, 0x01, 0x00, 0x00};
constexpr uint8_t kLookupPattern[] = {0x39, 0xBE, 0xB0, 0x00, 0x00, 0x00, 0x74, 0x4D, 0x33, 0xD2, 0x41, 0x8B,
                                      0xC1, 0xF7, 0xB6, 0xB4, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x86, 0xA8, 0x00,
                                      0x00, 0x00, 0x8B, 0x14, 0x90, 0x83, 0xFA, 0xFF, 0x74, 0x33, 0x8B, 0x8E,
                                      0xC4, 0x00, 0x00, 0x00, 0x4C, 0x8B, 0x86, 0xB8, 0x00, 0x00, 0x00, 0x66};
constexpr size_t kLookupOffset = 0x7B;
// UpdateVisuals now queries the input system directly through virtual slot 0x150.
constexpr uint8_t kActionKeyPattern[] = {0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48,
                                         0x83, 0xEC, 0x20, 0x41, 0x8B, 0xF0, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0xE9,
                                         0x45, 0x85, 0xC0, 0x75, 0x12, 0x33, 0xC0, 0x48, 0x8B, 0x6C, 0x24, 0x38,
                                         0x48, 0x8B, 0x74, 0x24, 0x40, 0x48, 0x83, 0xC4, 0x20, 0x5F, 0xC3};
// The ink system's key icon manager, and in it the device the hints are drawn for (EInputDevice).
constexpr size_t kIconManager = 0x210;
constexpr size_t kIconDevice = 0x1F8;
constexpr uint32_t kKeyboardDevice = 1;
constexpr uint32_t kOrbis = 2;    // PlayStation 4 controller
constexpr uint32_t kProspero = 9; // PlayStation 5 controller
// From EInputKey IK_Count up: the game's answers for an action whose first button of a device is no
// key (340 on the controller, 341 on the keyboard).
constexpr uint32_t kNoKey = 340;

struct InputKeyData
{
    uint32_t key;
    uint8_t flag;
    uint8_t pad[3];
};

using GetName_t = void* (*)(void*, void*, const InputKeyData*);
using ActionKey_t = uint32_t (*)(void*, uint64_t, uint32_t);
void* g_visualsKeyReturn = nullptr;

void* g_target = nullptr;
GetName_t g_original = nullptr;
void* g_actionKeyTarget = nullptr;
ActionKey_t g_actionKeyOriginal = nullptr;

// ink::InputDisplayController::UpdateVisuals(): draws a hint's key. It asks for the action's key 0xF8
// bytes in and for its icon 0x180 bytes in
// (InputKeyIconManager::GetInputKeyIconTextureData).
constexpr uint8_t kVisualsPattern[] = {0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0x30, 0xFF,
                                       0xFF, 0xFF, 0x48, 0x81, 0xEC, 0xD0, 0x01, 0x00, 0x00, 0x45, 0x33, 0xFF,
                                       0x4C, 0x8B, 0xF1, 0x44, 0x89, 0xBD, 0xF0, 0x00, 0x00, 0x00, 0x44, 0x38,
                                       0xB9, 0x49, 0x01, 0x00, 0x00, 0x0F, 0x84, 0xE2, 0x06, 0x00, 0x00};
constexpr size_t kVisualsActionKeyCall = 0xF8;
constexpr size_t kVisualsIconCall = 0x180;

// ink::InputIconTextureData: the icon of a key, its atlas and part.
struct IconTexture
{
    RED4ext::Handle<RED4ext::ISerializable> atlas;
    uint64_t atlasPath = 0;
    RED4ext::CName part;
};
static_assert(sizeof(IconTexture) == 0x20);

using Visuals_t = void (*)(void*);

// gameui::InputHintController::SetData(const DynArray<InputKeyData>& keys, const InputHintData& data): the HUD's
// input hints (the game's, and every mod's UpdateInputHintEvent / ShowInputHint) get the keys of the hint's
// action here, one key icon each; a buttonGroup's keys come as two. The hint's action is the CName at 0 of
// data, its hold indication the byte at 0x51. A key's icon gets the action's name (and is then drawn from the
// action in UpdateVisuals) only when the hold indication is not 1 and the key is a hold key or the indication
// is 2.
constexpr uint8_t kHintDataPattern[] = {0x44, 0x89, 0x44, 0x24, 0x18, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41,
                                        0x57, 0x48, 0x83, 0xEC, 0x78, 0x48, 0x8B, 0x1A, 0x48, 0x8B, 0xF1, 0x4D,
                                        0x8B, 0xF9, 0x48, 0x8B, 0x8B, 0x28, 0x01, 0x00, 0x00, 0x48, 0x85, 0xC9,
                                        0x0F, 0x84, 0x02, 0x02, 0x00, 0x00, 0x48, 0x8B, 0x41, 0x30, 0x48, 0x85,
                                        0xC0, 0x75};
constexpr size_t kHintHold = 0x51;
struct KeyArray
{
    InputKeyData* entries;
    uint32_t capacity;
    uint32_t size;
};
// In 2.51 the manager looks up the keys internally. Only edit the copy
// made for this controller, leaving the manager's cached array intact.
using HintData_t = void (*)(void*, void*, uint32_t, uint8_t*);
using CopyKeys_t = KeyArray* (*)(KeyArray*, KeyArray*);
CopyKeys_t g_copyKeysOriginal = nullptr;
void* g_copyKeysTarget = nullptr;
void* g_copyKeysReturn = nullptr;
thread_local uint8_t* t_hintData = nullptr;
void* g_hintDataTarget = nullptr;
HintData_t g_hintDataOriginal = nullptr;

// The input system's key text of an action for rich text <Input> tags (tutorials, the Database): with a context
// (context, action, device) and without (action, device). The text is the keys' EInputKey names without "IK_",
// several joined by " + "; "None" when the action has no key, which the tag then leaves out.
constexpr uint8_t kKeyTextPattern[] = {0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18, 0x4C, 0x89,
                                       0x74, 0x24, 0x20, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x7C, 0x24,
                                       0x60, 0x00, 0x49, 0x8B, 0xF9, 0x49, 0x8B, 0xF0, 0x4C, 0x8B, 0xF2, 0x4C,
                                       0x8B, 0xF9, 0x75, 0x2C, 0xE8, 0xD3, 0xAB, 0x92, 0xFC, 0x33, 0xC9, 0x49};
constexpr uint8_t kKeyText2Pattern[] = {0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89,
                                        0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x30, 0x41, 0x8B, 0xE9,
                                        0x49, 0x8B, 0xF8, 0x48, 0x8B, 0xF2, 0x4C, 0x8B, 0xF1, 0x45, 0x85, 0xC9,
                                        0x75, 0x2A, 0xE8, 0xA5, 0xAC, 0x92, 0xFC, 0x33, 0xC9, 0x48, 0x89, 0x4E};
using KeyText_t = void* (*)(void*, RED4ext::CString*, uint64_t, uint64_t, uint32_t);
using KeyText2_t = void* (*)(void*, RED4ext::CString*, uint64_t, uint32_t);
void* g_keyTextTarget = nullptr;
KeyText_t g_keyTextOriginal = nullptr;
void* g_keyText2Target = nullptr;
KeyText2_t g_keyText2Original = nullptr;


using IconTexture_t = bool (*)(void*, const InputKeyData*, IconTexture*, uint32_t);

// The icon of a key in rich text (<Input key="..."> tags, as the Key Bindings menu's PrepareInputTag writes them): its
// element asks InputKeyIconManager::GetInputKeyIconTextureData (manager, key, texture, device) for its key every frame,
// 0xBF bytes in, with a device of its own: the Xbox One controller (3) for a controller key, on any controller. The
// game's hints ask with device 0, the controller in use.
constexpr uint8_t kRichIconPattern[] = {0x40, 0x53, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x8B, 0x05, 0xC9,
                                        0xE4, 0x83, 0x04, 0x45, 0x33, 0xFF, 0x44, 0x8B, 0x89, 0xA0, 0x01, 0x00,
                                        0x00, 0x0F, 0x57, 0xC0, 0x4C, 0x89, 0x7C, 0x24, 0x40, 0x4C, 0x8B, 0xD2,
                                        0x4C, 0x89, 0x7C, 0x24, 0x48, 0x48, 0x8B, 0xD9, 0x4C, 0x8B, 0x98, 0x10};
constexpr size_t kRichIconWild = 11; // the 4 bytes of the ink system's address
constexpr size_t kRichIconCall = 0xBF;
constexpr uint32_t kFirstPadKey = 136; // IK_Pad_A_CROSS
constexpr uint32_t kLastPadKey = 155;  // IK_Pad_Last
void* g_richIconReturn = nullptr; // where the rich text element's call returns to
IconTexture_t g_iconOriginal = nullptr;
std::atomic<uint32_t> g_lastPad = 0; // the controller the icons were last drawn for (EInputDevice)

uint8_t** g_inkSystem = nullptr; // the game's ink::InkSystem pointer, read by UpdateVisuals 0x9F bytes in
constexpr size_t kVisualsInkSystem = 0x9F;
void* g_visualsTarget = nullptr;
Visuals_t g_visualsOriginal = nullptr;
IconTexture_t g_iconTexture = nullptr;

struct ComboKeys
{
    uint32_t keyboard = 0;
    uint32_t pad = 0;
    uint32_t keyboardModifier = 0;
    uint32_t padModifier = 0;
};
// Hints that show a held key (their controllers), to take it away when the hint changes.
std::unordered_set<void*> g_decorated;
std::mutex g_mutex;
std::unordered_map<uint64_t, ComboKeys> g_combos; // action name hash -> main key of its combination per device

#ifdef MKM_TEST
// Test builds: every distinct action, device, key and flag the hints ask for, in ModKeybindsMenu-keyicons.log
// next to the plugin.
FILE* g_testLog = nullptr;
std::vector<std::tuple<uint64_t, uint32_t, uint32_t, uint8_t>> g_seen;
#endif

uint8_t* FindCode(const uint8_t* aPattern, size_t aSize)
{
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (memcmp(section->Name, ".text", 5) != 0)
            continue;
        auto start = base + section->VirtualAddress;
        size_t size = section->Misc.VirtualSize;
        uint8_t* found = nullptr;
        for (size_t at = 0; at + aSize <= size; ++at)
        {
            if (memcmp(start + at, aPattern, aSize) != 0)
                continue;
            if (found)
                return nullptr; // not unique: another game version
            found = start + at;
        }
        return found;
    }
    return nullptr;
}

// The game's own lookup: buckets of entry indices, each entry chaining to the next (0xFFFFFFFF ends).
bool InTable(uint8_t* aManager, uint32_t aKey)
{
    auto buckets = *reinterpret_cast<uint32_t**>(aManager + 0xA8);
    auto count = *reinterpret_cast<uint32_t*>(aManager + 0xB0);
    auto bucketCount = *reinterpret_cast<uint32_t*>(aManager + 0xB4);
    auto entries = *reinterpret_cast<uint8_t**>(aManager + 0xB8);
    auto capacity = *reinterpret_cast<uint32_t*>(aManager + 0xC0);
    auto stride = *reinterpret_cast<uint32_t*>(aManager + 0xC4);
    if (count == 0 || bucketCount == 0 || !buckets || !entries)
        return false;
    auto index = buckets[aKey % bucketCount];
    for (uint32_t steps = 0; index != 0xFFFFFFFF && index < capacity && steps <= capacity; ++steps)
    {
        auto entry = entries + static_cast<size_t>(index) * stride;
        if (*reinterpret_cast<uint32_t*>(entry + 4) == aKey && *reinterpret_cast<uint32_t*>(entry + 8) == aKey)
            return true;
        index = *reinterpret_cast<uint32_t*>(entry);
    }
    return false;
}

// A controller key's icon in rich text is drawn for the controller in use, as the game's hints draw it: a PlayStation
// controller's buttons on a PlayStation controller. Read from the icon manager (the last controller while the keyboard
// is in use). Other keys, and every other caller, are left as they are.
bool IconTexture_Hook(void* aManager, const InputKeyData* aKey, IconTexture* aOut, uint32_t aDevice)
{
    if (_ReturnAddress() == g_richIconReturn && aDevice > kKeyboardDevice && aKey && aKey->key >= kFirstPadKey &&
        aKey->key <= kLastPadKey)
    {
        auto device = *reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(aManager) + kIconDevice);
        if (device > kKeyboardDevice)
            g_lastPad = device;
        if (auto pad = g_lastPad.load())
            aDevice = pad;
    }
    return g_iconOriginal(aManager, aKey, aOut, aDevice);
}

void* GetName_Hook(void* aManager, void* aOut, const InputKeyData* aData)
{
    // Keys outside 1 to 0x156 take the game's fallback name; 0 is one of them.
    if (aData && aData->key - 1 <= 0x155 && !InTable(static_cast<uint8_t*>(aManager), aData->key))
    {
        InputKeyData none = *aData;
        none.key = 0;
        return g_original(aManager, aOut, &none);
    }
    return g_original(aManager, aOut, aData);
}

// The device the hints are drawn for, 0 if unknown.
uint32_t HintDevice(void* aInk)
{
    auto manager = aInk ? *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(aInk) + kIconManager) : nullptr;
    return manager ? *reinterpret_cast<uint32_t*>(manager + kIconDevice) : 0;
}

// The key UpdateVisuals got for its action on this thread (ActionKey_Hook sets it): the held key goes in front
// of a combination's main key only, not of another key of the action the game names first.
thread_local uint64_t t_shownAction = 0;
thread_local uint32_t t_shownKey = 0;

// An action bound to a key combination has no single key on that device (the game answers no key, or
// IK_Count). Its hint shows the combination's main key instead.
uint32_t ActionKey_Hook(void* aInput, uint64_t aAction, uint32_t aDevice)
{
    auto key = g_actionKeyOriginal(aInput, aAction, aDevice);
    // This virtual method is also used outside UI hints.
    if (_ReturnAddress() != g_visualsKeyReturn)
        return key;
    if (aDevice && (key == 0 || key >= kNoKey))
    {
        std::lock_guard lock(g_mutex);
        if (auto it = g_combos.find(aAction); it != g_combos.end())
        {
            auto main = aDevice == kKeyboardDevice ? it->second.keyboard : it->second.pad;
            if (main)
                key = main;
        }
    }
    t_shownAction = aAction;
    t_shownKey = key;
    return key;
}

// The calls in a function at aOffset: the target of the call there (E8 rel32), null if no call.
uint8_t* CallTarget(uint8_t* aFunction, size_t aOffset)
{
    auto at = aFunction + aOffset;
    if (*at != 0xE8)
        return nullptr;
    return at + 5 + *reinterpret_cast<int32_t*>(at + 1);
}

// The script side (ModKeybindsComboIcon.Update in Combo.reds) puts the held key's icon and a "+"
// in front of the hint's icon, or takes them away.
void ShowHeldKey(RED4ext::ink::InputDisplayController* aHint, const IconTexture* aTexture)
{
    // Script functions are found by their full name, with the parameter types.
    static RED4ext::CBaseFunction* update = nullptr;
    static bool looked = false;
    if (!looked)
    {
        looked = true;
        for (auto name : {"ModKeybindsMenu.ModKeybindsComboIcon::Update;inkWidgetResRefCNameBool",
                          "ModKeybindsMenu.ModKeybindsComboIcon::Update"})
        {
            if (!update)
                update = RED4ext::CRTTISystem::Get()->GetFunction(RED4ext::CName(name));
        }
    }
    if (!update)
        return;
    auto icon = aHint->iconRef.widget.Lock();
    if (!icon)
        return;
    RED4ext::ResRef atlas;
    uint64_t path = aTexture ? aTexture->atlasPath : 0;
    std::memcpy(&atlas, &path, sizeof(path));
    RED4ext::CName part = aTexture ? aTexture->part : RED4ext::CName();
    bool show = aTexture != nullptr;
    int32_t status = -1;
    RED4ext::StackArgs_t args;
    args.emplace_back(nullptr, &icon);
    args.emplace_back(nullptr, &atlas);
    args.emplace_back(nullptr, &part);
    args.emplace_back(nullptr, &show);
    RED4ext::ExecuteFunction(static_cast<void*>(nullptr), update, &status, args);
#ifdef MKM_TEST
    if (g_testLog)
    {
        fprintf(g_testLog, "update show %d status %d\n", show, status);
        fflush(g_testLog);
    }
#endif
}

// After the game drew a hint: the held key of an action on a key combination in front of its key.
void Visuals_Hook(void* aHint)
{
    t_shownAction = 0;
    t_shownKey = 0;
    g_visualsOriginal(aHint);
    auto hint = static_cast<RED4ext::ink::InputDisplayController*>(aHint);
    auto ink = g_inkSystem ? *g_inkSystem : nullptr;
    auto manager = ink ? *reinterpret_cast<uint8_t**>(ink + kIconManager) : nullptr;
    uint32_t modifier = 0;
    if (manager && hint->inputActionName)
    {
        auto device = *reinterpret_cast<uint32_t*>(manager + kIconDevice);
        std::lock_guard lock(g_mutex);
        auto it = g_combos.find(hint->inputActionName.hash);
        if (it != g_combos.end() && t_shownAction == hint->inputActionName.hash &&
            t_shownKey == (device == kKeyboardDevice ? it->second.keyboard : it->second.pad))
            modifier = device == kKeyboardDevice ? it->second.keyboardModifier : it->second.padModifier;
    }
    IconTexture texture;
    InputKeyData key{modifier, 0, {}};
    if (modifier && g_iconTexture(manager, &key, &texture, 0))
    {
        g_decorated.insert(aHint);
        ShowHeldKey(hint, &texture);
    }
    else if (g_decorated.erase(aHint))
    {
        ShowHeldKey(hint, nullptr);
    }
#ifdef MKM_TEST
    if (g_testLog && modifier)
    {
        fprintf(g_testLog, "visuals %s modifier %u atlas %llx part %s\n", hint->inputActionName.ToString(), modifier,
                static_cast<unsigned long long>(texture.atlasPath), texture.part.ToString());
        fflush(g_testLog);
    }
#endif
}

// A HUD hint of an action on a combination: the held key's icon in front of the main key's, the way the game
// draws a controller combination (it lists both of a buttonGroup's buttons). A keyboard combination's row is the
// main key alone, so its held key is added. When the main key's icon is drawn from the action (UpdateVisuals adds
// the held key and a "+" there), the list keeps the main key only: each icon drawn from the action shows the whole
// combination, so a buttonGroup's two showed it twice.
void HintData_Hook(void* aManager, void* aHint, uint32_t aIndex, uint8_t* aData)
{
    auto previous = t_hintData;
    t_hintData = aData;
    g_hintDataOriginal(aManager, aHint, aIndex, aData);
    t_hintData = previous;
}

KeyArray* CopyKeys_Hook(KeyArray* aOut, KeyArray* aKeys)
{
    auto aData = _ReturnAddress() == g_copyKeysReturn ? t_hintData : nullptr;
    if (aKeys && aData && aKeys->entries && aKeys->size > 0 && aKeys->size < 8)
    {
        ComboKeys combo;
        bool found = false;
        {
            std::lock_guard lock(g_mutex);
            if (auto it = g_combos.find(*reinterpret_cast<uint64_t*>(aData)); it != g_combos.end())
            {
                combo = it->second;
                found = true;
            }
        }
        if (found)
        {
            std::vector<InputKeyData> keys(aKeys->entries, aKeys->entries + aKeys->size);
            uint8_t hold = aData[kHintHold];
            bool changed = false;
            for (auto [key, modifier] : {std::pair{combo.keyboard, combo.keyboardModifier},
                                         std::pair{combo.pad, combo.padModifier}})
            {
                if (!key || !modifier)
                    continue;
                auto main = std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return k.key == key; });
                if (main == keys.end())
                    continue;
                bool byAction = hold != 1 && (main->flag != 0 || hold == 2);
                auto held = std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return k.key == modifier; });
#ifdef MKM_TEST
                if (g_testLog)
                {
                    fprintf(g_testLog, "hint %s keys %u key %u held %d hold %u byAction %d\n",
                            RED4ext::CName(*reinterpret_cast<uint64_t*>(aData)).ToString(), aKeys->size, key,
                            held != keys.end(), hold, byAction);
                    fflush(g_testLog);
                }
#endif
                if (byAction && held != keys.end())
                {
                    keys.erase(held);
                    changed = true;
                }
                else if (!byAction && held == keys.end())
                {
                    keys.insert(main, InputKeyData{modifier, 0, {}});
                    changed = true;
                }
            }
            if (changed)
            {
                KeyArray edited{keys.data(), static_cast<uint32_t>(keys.size()), static_cast<uint32_t>(keys.size())};
                return g_copyKeysOriginal(aOut, &edited);
            }
        }
    }
    return g_copyKeysOriginal(aOut, aKeys);
}

uint32_t KeyValue(const std::string& aName);

// A row the plugin keeps for an unbound entry has a key no device sends (InputOverrides::IsUnbound); the text
// named it ("Unknown0A"). Its name is left out, and an action left with no key reads "None", as the game answers
// for a key binding set to none (the tag is then not drawn).
void FixKeyText(RED4ext::CString* aOut, uint64_t aAction)
{
    if (!aOut || !aOut->c_str())
        return;
    std::string text = aOut->c_str();
#ifdef MKM_TEST
    if (g_testLog)
    {
        fprintf(g_testLog, "keytext %s [%s]\n", RED4ext::CName(aAction).ToString(), text.c_str());
        fflush(g_testLog);
    }
#endif
    std::vector<std::string> kept;
    bool dropped = false;
    for (std::size_t start = 0;;)
    {
        auto end = text.find(" + ", start);
        auto name = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (InputOverrides::IsUnbound(KeyValue("IK_" + name)))
            dropped = true;
        else
            kept.push_back(name);
        if (end == std::string::npos)
            break;
        start = end + 3;
    }
    if (!dropped)
        return;
    std::string fixed;
    for (const auto& name : kept)
        fixed += (fixed.empty() ? "" : " + ") + name;
    *aOut = RED4ext::CString(fixed.empty() ? "None" : fixed.c_str());
}

void* KeyText_Hook(void* aSystem, RED4ext::CString* aOut, uint64_t aContext, uint64_t aAction, uint32_t aDevice)
{
    auto result = g_keyTextOriginal(aSystem, aOut, aContext, aAction, aDevice);
    FixKeyText(aOut, aAction);
    return result;
}

void* KeyText2_Hook(void* aSystem, RED4ext::CString* aOut, uint64_t aAction, uint32_t aDevice)
{
    auto result = g_keyText2Original(aSystem, aOut, aAction, aDevice);
    FixKeyText(aOut, aAction);
    return result;
}

uint32_t KeyValue(const std::string& aName)
{
    for (const auto& [value, name] : InputKeyNames::kAll)
    {
        if (aName == name)
            return static_cast<uint32_t>(value);
    }
    return 0;
}
} // namespace

bool KeyIcons::Attach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle)
{
    auto target = FindCode(kNamePattern, sizeof(kNamePattern));
    if (!target)
        return false;
    auto lookup = target + kLookupOffset;
    if (memcmp(lookup, kLookupPattern, sizeof(kLookupPattern)) != 0)
        return false;
    if (!aSdk->hooking->Attach(aHandle, target, reinterpret_cast<void*>(&GetName_Hook),
                               reinterpret_cast<void**>(&g_original)))
        return false;
    g_target = target;

    // Combination hints are an extra: without this function hints of combinations stay empty.
    g_actionKeyTarget = FindCode(kActionKeyPattern, sizeof(kActionKeyPattern));
    if (g_actionKeyTarget && !aSdk->hooking->Attach(aHandle, g_actionKeyTarget, reinterpret_cast<void*>(&ActionKey_Hook),
                                                    reinterpret_cast<void**>(&g_actionKeyOriginal)))
        g_actionKeyTarget = nullptr;

    // The held key of a combination in front of the hint's key: the function must ask for the action's
    // key through the function above and read the ink system the same way.
    auto visuals = FindCode(kVisualsPattern, sizeof(kVisualsPattern));
    auto inkLoad = visuals ? visuals + kVisualsInkSystem : nullptr;
    constexpr uint8_t queryKey[] = {0xFF, 0x90, 0x50, 0x01, 0x00, 0x00};
    if (visuals && g_actionKeyTarget && memcmp(visuals + kVisualsActionKeyCall, queryKey, sizeof(queryKey)) == 0 &&
        inkLoad[0] == 0x48 && inkLoad[1] == 0x8B && inkLoad[2] == 0x35)
    {
        g_visualsKeyReturn = visuals + kVisualsActionKeyCall + sizeof(queryKey);
        g_inkSystem = reinterpret_cast<uint8_t**>(inkLoad + 7 + *reinterpret_cast<int32_t*>(inkLoad + 3));
        g_iconTexture = reinterpret_cast<IconTexture_t>(CallTarget(visuals, kVisualsIconCall));
        if (g_iconTexture && aSdk->hooking->Attach(aHandle, visuals, reinterpret_cast<void*>(&Visuals_Hook),
                                                   reinterpret_cast<void**>(&g_visualsOriginal)))
            g_visualsTarget = visuals;
    }
    // Controller keys in rich text key tags (the Key Bindings menu's controller entries) drawn for the controller in use.
    if (g_iconTexture)
    {
        auto rest = FindCode(kRichIconPattern + kRichIconWild + 4, sizeof(kRichIconPattern) - kRichIconWild - 4);
        auto rich = rest ? rest - kRichIconWild - 4 : nullptr;
        if (rich && memcmp(rich, kRichIconPattern, kRichIconWild) == 0 &&
            CallTarget(rich, kRichIconCall) == reinterpret_cast<uint8_t*>(g_iconTexture) &&
            aSdk->hooking->Attach(aHandle, reinterpret_cast<void*>(g_iconTexture),
                                  reinterpret_cast<void*>(&IconTexture_Hook), reinterpret_cast<void**>(&g_iconOriginal)))
            g_richIconReturn = rich + kRichIconCall + 5;
    }
    // Unbound entries in rich text key tags.
    if (auto at = FindCode(kKeyTextPattern, sizeof(kKeyTextPattern));
        at && aSdk->hooking->Attach(aHandle, at, reinterpret_cast<void*>(&KeyText_Hook),
                                    reinterpret_cast<void**>(&g_keyTextOriginal)))
        g_keyTextTarget = at;
    if (auto at = FindCode(kKeyText2Pattern, sizeof(kKeyText2Pattern));
        at && aSdk->hooking->Attach(aHandle, at, reinterpret_cast<void*>(&KeyText2_Hook),
                                    reinterpret_cast<void**>(&g_keyText2Original)))
        g_keyText2Target = at;
    // The held key in the HUD's input hints.
    auto hintData = FindCode(kHintDataPattern, sizeof(kHintDataPattern));
    constexpr size_t copyCall = 0x150;
    constexpr uint8_t copyStart[] = {0x41, 0x56, 0x48, 0x83, 0xEC, 0x40, 0x4C, 0x8B, 0xF1};
    auto copy = hintData ? CallTarget(hintData, copyCall) : nullptr;
    if (copy && memcmp(copy, copyStart, sizeof(copyStart)) == 0 &&
        aSdk->hooking->Attach(aHandle, hintData, reinterpret_cast<void*>(&HintData_Hook),
                              reinterpret_cast<void**>(&g_hintDataOriginal)))
    {
        g_hintDataTarget = hintData;
        g_copyKeysReturn = hintData + copyCall + 5;
        if (aSdk->hooking->Attach(aHandle, copy, reinterpret_cast<void*>(&CopyKeys_Hook),
                                  reinterpret_cast<void**>(&g_copyKeysOriginal)))
            g_copyKeysTarget = copy;
    }
#ifdef MKM_TEST
    HMODULE self = nullptr;
    wchar_t path[MAX_PATH];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ActionKey_Hook), &self) &&
        GetModuleFileNameW(self, path, MAX_PATH))
    {
        std::wstring file(path);
        file.resize(file.find_last_of(L"\\/") + 1);
        g_testLog = _wfsopen((file + L"ModKeybindsMenu-keyicons.log").c_str(), L"w", _SH_DENYNO);
    }
    if (g_testLog)
    {
        fprintf(g_testLog, "attach actionKey %p visuals %p ink %p icon %p hintData %p\n", g_actionKeyTarget,
                g_visualsTarget, static_cast<void*>(g_inkSystem), reinterpret_cast<void*>(g_iconTexture),
                g_hintDataTarget);
        fflush(g_testLog);
    }
#endif
    return true;
}

void KeyIcons::Detach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle)
{
    if (g_copyKeysOriginal && g_copyKeysTarget)
        aSdk->hooking->Detach(aHandle, g_copyKeysTarget);
    if (g_hintDataOriginal && g_hintDataTarget)
        aSdk->hooking->Detach(aHandle, g_hintDataTarget);
    if (g_keyTextOriginal && g_keyTextTarget)
        aSdk->hooking->Detach(aHandle, g_keyTextTarget);
    if (g_keyText2Original && g_keyText2Target)
        aSdk->hooking->Detach(aHandle, g_keyText2Target);
    if (g_visualsOriginal && g_visualsTarget)
        aSdk->hooking->Detach(aHandle, g_visualsTarget);
    if (g_actionKeyOriginal && g_actionKeyTarget)
        aSdk->hooking->Detach(aHandle, g_actionKeyTarget);
    if (g_iconOriginal && g_richIconReturn)
        aSdk->hooking->Detach(aHandle, reinterpret_cast<void*>(g_iconTexture));
    if (g_original && g_target)
        aSdk->hooking->Detach(aHandle, g_target);
}

bool KeyIcons::PlayStation()
{
    auto device = g_inkSystem ? HintDevice(*g_inkSystem) : 0;
    if (device > kKeyboardDevice)
        g_lastPad = device;
    return g_lastPad == kOrbis || g_lastPad == kProspero;
}

void KeyIcons::SetCombos(const std::vector<Combo>& aCombos)
{
    std::unordered_map<uint64_t, ComboKeys> combos;
    for (const auto& c : aCombos)
    {
        auto key = KeyValue(c.key);
        if (key == 0)
            continue;
        auto& keys = combos[RED4ext::CName(c.action.c_str()).hash];
        (c.pad ? keys.pad : keys.keyboard) = key;
        (c.pad ? keys.padModifier : keys.keyboardModifier) = KeyValue(c.modifier);
    }
#ifdef MKM_TEST
    if (g_testLog)
    {
        for (const auto& c : aCombos)
            fprintf(g_testLog, "combo %s pad %d %s + %s\n", c.action.c_str(), c.pad, c.modifier.c_str(), c.key.c_str());
        fflush(g_testLog);
    }
#endif
    std::lock_guard lock(g_mutex);
    g_combos = std::move(combos);
}
