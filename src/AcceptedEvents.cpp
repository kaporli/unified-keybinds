#include "AcceptedEvents.hpp"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstring>
#include <cstdio>
#include <share.h>
#include <mutex>
#include <unordered_map>

namespace
{
// Game 2.51 functions, found by their code rather than their address.
// Registers one mapping of an action in an input context with its accepted events:
// bool (registry, action name, mapping name, accepted events, flag, flag).
// The first registration of an action creates its runtime object and copies the events into it.
constexpr const char* kRegisterPattern =
    "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 53 57 41 55 48 8D 6C 24 D1 48 81 EC C8 00"
    " 00 00 48 8B FA 4C 8B E9 48 8B 49 08 49 8B D0 49 8B D8";
// Constructor of an action's runtime object: (object, action name, mapping name, flag).
constexpr const char* kInitPattern =
    "48 89 5C 24 08 48 89 6C 24 10 56 57 41 56 48 83 EC 20 48 8B F1 48 89 11 33 C9";
// The object's accepted event list in use (the delivery filter reads it).
constexpr size_t kInUseList = 0x118;

struct EventList // the game's array of event ids
{
    int32_t* entries;
    uint32_t capacity;
    uint32_t size;
};

// Delivers one event of an action to its listeners, after the accepted events filter (the list in use):
// (action object, event, consumed).
constexpr const char* kDeliverPattern =
    "40 55 56 41 56 41 57 48 8D 6C 24 C1 48 81 EC A8 00 00 00 48 8B F1 4D 8B F8 8B 4A 48 4C 8B"
    " F2 48 8B 86 18 01 00 00 44 8B 8E 24 01 00 00";
// 2.51 inlines event construction and destruction. Match the complete stack-event
// sequence so the relative references below all belong to the same emission.
constexpr const char* kEmissionPattern =
    "F0 48 0F C1 0D 91 B0 68 01 48 FF C1 48 89 54 24 78 48 89 4C 24 48 49 8B D2 48 8D 0D 2A 5F"
    " B8 00 44 88 84 24 80 00 00 00 48 89 4C 24 20 4C 8D 44 24 20 49 8B C9 F3 0F 11 54 24 6C F3"
    " 0F 7F 44 24 50 48 89 44 24 60 C7 44 24 68 07 00 00 00 4C 89 9C 24 88 00 00 00 4C 89 9C 24"
    " 90 00 00 00 E8 07 34 00 00 48 8D 05 90 39 AA 00 48 8D 4C 24 20 48 89 44 24 20 E8 71 03 98"
    " FC 48 8D 4C 24 20 E8 57 FB 92 FC";
// A record listener's event handler (the game's state machine queries read its records): its vtable's second
// slot. (listener, event, result).
constexpr const char* kListenerPattern =
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 49 8B F0 48 8B DA 48 8B F9 E8 13 FD FF FF 48"
    " 8B 47 20 8B 4F 2C";
constexpr size_t kListenerUpdateCall = 0x18;
// The record update: its records at +8 (array, count), 0x30 bytes each; an event sets +0x10 (state time) to 0.
constexpr uint8_t kRecordUpdateStart[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x60, 0x4C, 0x8B, 0x41, 0x08, 0x48, 0x8D, 0x59, 0x08, 0x44, 0x8B};
// Event fields: action name, type (gameinputActionType), value, binding word (the EInputKey of the key or
// button; 0 for events made here), payload. Action object fields: hold timeout, flags (0x04 pressed, 0x02
// copied into its events), last binding word.
constexpr size_t kEventName = 0x40;
constexpr size_t kEventType = 0x48;
constexpr size_t kEventWord = 0x50;
constexpr size_t kEventValue = 0x4c;
constexpr size_t kEventPayload = 0x58;
constexpr size_t kEventFlag = 0x60;
constexpr size_t kEventSize = 0x80;
constexpr size_t kHoldTimer = 0x1c; // seconds pressed, counted by the game's per-frame action tick
constexpr size_t kHoldTime = 0x20;
constexpr size_t kReleaseCount = 0x38;
constexpr size_t kFlags = 0x3f;
constexpr size_t kLastWord = 0x40;
// Action object: its listeners (array, count). Record listener: its records (array, count), 0x30 bytes each:
// action name, ..., seconds since the action's last event (GetActionStateTime).
constexpr size_t kListeners = 0x108;
constexpr size_t kListenerCount = 0x114;
constexpr size_t kRecords = 0x08;
constexpr size_t kRecordCount = 0x14;
constexpr size_t kRecordSize = 0x30;
constexpr size_t kRecordSince = 0x10;

// Takes one raw input event from a device, before the menu's key capture (an entry waiting for a key takes the
// presses here) and before the game maps it to actions: (raw input, key, state, value, payload, flag). The key is
// the EInputKey of the key or button, state 1 down, 2 up, 3 axis value. Every device the game reads comes through
// here with the same key ids (an Xbox or a PlayStation controller alike).
constexpr const char* kRawPattern =
    "48 8B C4 48 89 58 10 44 89 40 18 55 56 57 41 54 41 55 41 56 41 57 48 81 EC B0 00 00 00 48"
    " 8B BC 24 10 01 00 00 44 0F B7 EA 0F 29 70 B8 48 8B E9 0F 29 78 A8 0F 28 F3";
constexpr uint32_t kRawDown = 1;
constexpr uint32_t kRawUp = 2;
constexpr uint32_t kRawAxis = 3;
constexpr uint16_t kLeftTrigger = 150;  // IK_Pad_LeftTrigger
constexpr uint16_t kRightTrigger = 151; // IK_Pad_RightTrigger
// A trigger counts as held past a light press (30 of 255).
constexpr float kTriggerDown = 30.0f / 255.0f;

using Register_t = bool (*)(void*, uint64_t, uint64_t, EventList*, uint8_t, uint8_t);
using Raw_t = uint64_t (*)(void*, uint16_t, uint32_t, float, uint64_t, uint8_t);
// The action constructor takes 7 arguments (3 on the stack); all are passed through unchanged.
using Init_t = void* (*)(void*, uint64_t, uint64_t, uint8_t, uint8_t, uint64_t, uint64_t);
using Deliver_t = uint64_t (*)(uint8_t*, uint8_t*, bool*);
using EventDtor_t = void (*)(void*);

void* g_registerTarget = nullptr;
Register_t g_registerOriginal = nullptr;
void* g_initTarget = nullptr;
Init_t g_initOriginal = nullptr;
void* g_deliverTarget = nullptr;
Deliver_t g_deliverOriginal = nullptr;
void* g_eventTable = nullptr;
void* g_baseTable = nullptr;
volatile LONG64* g_eventSerial = nullptr;
EventDtor_t g_eventCleanup = nullptr;
EventDtor_t g_eventDtor = nullptr;
void* g_listenerOnEvent = nullptr;
void* g_recordUpdate = nullptr; // the record update OnEvent calls first; slot 1 of the state machines' listeners

std::mutex g_mutex;
std::recursive_mutex g_delivery; // orders state changes and listener delivery across input workers

bool g_hooksActive = false; // all three hooks attached (Attach)

void* g_rawTarget = nullptr;
Raw_t g_rawOriginal = nullptr;
// Controller buttons down (IK_Pad_*, IK_Joy*), and the triggers' values, from the raw input. Written by the
// game's input workers, read by the menu's key watch.
std::array<std::atomic<bool>, 256> g_padDown{};
std::array<std::atomic<float>, 2> g_triggers{};
struct Rule
{
    uint64_t hash;
    Keybinds::EventRule rule;
};
struct Object
{
    uint64_t hash;
    uint8_t* object;
    std::vector<int32_t> loaded; // the list the game made, empty until seen
    bool seen = false;           // loaded holds the game's list (it may be empty)
};

// The "(Hold)" and "(Toggle)" entries' aliases (Keybinds::kHoldPrefix, kTogglePrefix): their events are
// dropped. A completed hold of a "(Hold)" alias taps the action it stands for or presses it through; a press
// of a "(Toggle)" alias latches it or lets it go. A press of another action on a "(Hold)" alias's key waits
// until the hold is decided.
struct Alias
{
    uint64_t hash;
    uint64_t original;
    std::string name;
    AcceptedEvents::AliasKind kind = AcceptedEvents::AliasKind::Tap;
    uint8_t* object = nullptr; // newest runtime object
    bool checked = false;
    uint32_t press = 0;   // presses delivered so far
    bool down = false;    // its press was delivered, its release not yet
    bool done = false;    // the current press completed the hold
    uint8_t* held = nullptr; // the action's object while pressed through or latched
    bool suspended = false;  // latched, let go by the game (a menu): pressed again when the menu closes
    uint16_t word = 0;    // key of the current press
    double pressAt = 0;   // when the current press went down
};
// An event made here, delivered after the lock is let go.
struct Made
{
    uint8_t* object;
    uint64_t name;
    uint32_t type;       // 0 press, 1 release, 2 a tap, 3 hold complete
    double since = -1;   // >= 0: then the action's last event counts as this many seconds ago
};
struct Pending // a press held back; delivered later as an event made here from these fields
{
    uint64_t name;
    uint16_t word;
    uint8_t* object;
    std::size_t alias;
    uint32_t press;
    float value;
    uint64_t payload;
    uint8_t flag;
    bool consumed;
    bool completed = false;
};
std::vector<Alias> g_aliases;
std::unordered_map<uint64_t, std::size_t> g_aliasIndex;
std::unordered_map<uint64_t, std::pair<uint8_t*, bool>> g_originals; // tapped action -> newest object, checked
std::vector<uint16_t> g_aliasKeys; // keys the aliases are bound to
std::vector<Pending> g_pending;
// Objects an alias released: the game's own release of the same press (a context change, e.g. the radioport
// opening, releases the alias and its action in one frame) is then one too many and is dropped.
std::vector<uint8_t*> g_releasedByAlias;
std::atomic<uint64_t> g_payload = 0; // last event payload seen, for the events made here
std::vector<Rule> g_rules;
std::unordered_map<uint64_t, std::size_t> g_ruleIndex; // action hash -> index in g_rules
std::vector<Object> g_objects; // newest runtime object of each listed action
std::vector<std::string> g_changed;

// Holds g_delivery. Lock statistics builds (MKM_LOCKSTATS) also measure, per outermost hold: the wait to
// acquire it, the time held, and the threads that took it; a summary goes to the log every 10 s.
#ifdef MKM_LOCKSTATS
struct LockStats
{
    std::mutex m;
    uint64_t count = 0, contended = 0;
    double waitTotal = 0, waitMax = 0, holdTotal = 0, holdMax = 0;
    uint64_t waitBuckets[5] = {}; // < 10 us, < 100 us, < 1 ms, < 10 ms, more
    std::vector<DWORD> threads;
    ULONGLONG next = 0;
} g_lockStats;
thread_local int t_deliveryDepth = 0;
double Seconds()
{
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}
class DeliveryLock
{
public:
    DeliveryLock()
    {
        double t0 = Seconds();
        g_delivery.lock();
        m_outer = t_deliveryDepth++ == 0;
        m_acquired = Seconds();
        m_wait = m_acquired - t0;
    }
    ~DeliveryLock()
    {
        double held = Seconds() - m_acquired;
        --t_deliveryDepth;
        g_delivery.unlock();
        if (!m_outer)
            return;
        auto& st = g_lockStats;
        std::lock_guard lock(st.m);
        ++st.count;
        st.waitTotal += m_wait;
        st.waitMax = (std::max)(st.waitMax, m_wait);
        st.holdTotal += held;
        st.holdMax = (std::max)(st.holdMax, held);
        int b = m_wait < 1e-5 ? 0 : m_wait < 1e-4 ? 1 : m_wait < 1e-3 ? 2 : m_wait < 1e-2 ? 3 : 4;
        ++st.waitBuckets[b];
        if (m_wait >= 1e-5)
            ++st.contended;
        auto id = GetCurrentThreadId();
        if (std::find(st.threads.begin(), st.threads.end(), id) == st.threads.end())
            st.threads.push_back(id);
        auto now = GetTickCount64();
        if (now >= st.next)
        {
            if (st.next)
            {
                char line[400];
                snprintf(line, sizeof(line),
                         "lock stats: %llu holds, %zu threads, wait avg %.1f us max %.1f us, contended (>= 10 us) %llu "
                         "[<10us %llu, <100us %llu, <1ms %llu, <10ms %llu, more %llu], held avg %.1f us max %.1f us",
                         static_cast<unsigned long long>(st.count), st.threads.size(), st.waitTotal / st.count * 1e6,
                         st.waitMax * 1e6, static_cast<unsigned long long>(st.contended),
                         static_cast<unsigned long long>(st.waitBuckets[0]), static_cast<unsigned long long>(st.waitBuckets[1]),
                         static_cast<unsigned long long>(st.waitBuckets[2]), static_cast<unsigned long long>(st.waitBuckets[3]),
                         static_cast<unsigned long long>(st.waitBuckets[4]), st.holdTotal / st.count * 1e6, st.holdMax * 1e6);
                std::lock_guard changed(g_mutex);
                g_changed.push_back(line);
            }
            st.count = st.contended = 0;
            st.waitTotal = st.waitMax = st.holdTotal = st.holdMax = 0;
            std::fill(std::begin(st.waitBuckets), std::end(st.waitBuckets), 0);
            st.threads.clear();
            st.next = now + 10000;
        }
    }

private:
    bool m_outer = false;
    double m_acquired = 0, m_wait = 0;
};
#else
#define DeliveryLock(name) std::lock_guard<std::recursive_mutex> name(g_delivery)
#endif
bool g_pad = false; // the device in use is a controller
std::vector<bool> g_groupPad; // buttonGroups of the mappings the game read, in order: of controller buttons
constexpr uint16_t kFirstGroup = 340; // binding word of the first buttonGroup (IK_Count)
struct ComboRule
{
    uint64_t action;
    uint16_t key;
    int modifierVk;
};
std::vector<ComboRule> g_keyCombos;
std::vector<std::pair<uint8_t*, uint16_t>> g_comboDropped; // presses dropped by a key combination, until released
std::vector<std::pair<uint8_t*, uint16_t>> g_comboOwned;   // presses of a combination's action, until released
std::vector<uint64_t> g_blocked; // hold-only actions giving way to a prompt
std::vector<std::pair<uint64_t, uint16_t>> g_hintBlocked; // action and key giving way to a menu's hold hint

#ifdef MKM_DIAG
// Diagnostic builds: every step below goes to ModKeybindsMenu-diag-<time>.log next to the plugin, flushed per
// line, so the last line before a crash shows what was being done.
FILE* g_diag = nullptr;
std::vector<std::pair<uint64_t, std::string>> g_watch; // actions whose every event is logged

void Diag(const char* aFormat, ...)
{
    if (!g_diag)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_diag, "%02u:%02u:%02u.%03u [%5lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
            GetCurrentThreadId());
    va_list args;
    va_start(args, aFormat);
    vfprintf(g_diag, aFormat, args);
    va_end(args);
    fputc('\n', g_diag);
    fflush(g_diag);
}

void OpenDiag()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&OpenDiag), &self))
        return;
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    std::wstring file(path, n);
    file.resize(file.find_last_of(L"\\/") + 1);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"ModKeybindsMenu-diag-%04u%02u%02u-%02u%02u%02u.log", t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond);
    // Shared, so it can be read while the game runs.
    g_diag = _wfsopen((file + name).c_str(), L"w", _SH_DENYNO);
    // Actions named in ModKeybindsMenu-watch.txt (one per line) get every event logged, rule or not.
    if (FILE* watch = _wfsopen((file + L"ModKeybindsMenu-watch.txt").c_str(), L"r", _SH_DENYNO))
    {
        char line[256];
        while (fgets(line, sizeof(line), watch))
        {
            std::string action(line);
            while (!action.empty() && action.back() <= ' ')
                action.pop_back();
            if (!action.empty())
                g_watch.emplace_back(RED4ext::CName(action.c_str()).hash, action);
        }
        fclose(watch);
    }
}
#else
#define Diag(...) ((void)0)
#endif

EventList* InUse(uint8_t* aObject)
{
    return reinterpret_cast<EventList*>(aObject + kInUseList);
}

// Memory that can be read, checked before reading through a pointer of an unknown layout. Not a
// structured exception handler: a crash reporter can end the game on the first fault.
bool Readable(const void* aAt, size_t aSize)
{
    auto at = reinterpret_cast<uintptr_t>(aAt);
    if (at < 0x10000 || at + aSize >= 0x800000000000ull)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(aAt, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) ||
        !(mbi.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)))
        return false;
    return at + aSize <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}

const Keybinds::EventRule* Find(uint64_t aAction)
{
    auto it = g_ruleIndex.find(aAction);
    return it != g_ruleIndex.end() ? &g_rules[it->second].rule : nullptr;
}

const char* ModeName(Keybinds::EventMode aMode)
{
    switch (aMode)
    {
    case Keybinds::EventMode::Keep: return "as set";
    case Keybinds::EventMode::All: return "every event";
    case Keybinds::EventMode::NoHold: return "no hold";
    case Keybinds::EventMode::None: return "no event";
    case Keybinds::EventMode::Tap: return "tap";
    case Keybinds::EventMode::Hold: return "hold";
    }
    return "";
}

void* FindPattern(const char* aPattern)
{
    std::vector<int> bytes;
    for (const char* p = aPattern; *p;)
    {
        if (*p == ' ')
        {
            ++p;
            continue;
        }
        bytes.push_back(*p == '?' ? -1 : static_cast<int>(strtoul(p, nullptr, 16)));
        p += 2;
    }
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (memcmp(section->Name, ".text", 5) != 0)
            continue;
        auto start = base + section->VirtualAddress;
        size_t size = section->Misc.VirtualSize;
        void* found = nullptr;
        for (size_t at = 0; at + bytes.size() <= size; ++at)
        {
            size_t k = 0;
            while (k < bytes.size() && (bytes[k] < 0 || start[at + k] == bytes[k]))
                ++k;
            if (k == bytes.size())
            {
                if (found)
                    return nullptr; // not unique: another game version
                found = start + at;
            }
        }
        return found;
    }
    return nullptr;
}

void* Init_Hook(void* aObject, uint64_t aAction, uint64_t aMapping, uint8_t aPriority, uint8_t aFlag, uint64_t aArg6,
                uint64_t aArg7)
{
    DeliveryLock(delivering);
    {
        std::lock_guard lock(g_mutex);
        auto alias = g_aliasIndex.find(aAction);
        // The queue sorts by signed priority. Decide the hold before another action's release in the same frame.
        if (alias != g_aliasIndex.end() && g_aliases[alias->second].kind != AcceptedEvents::AliasKind::Toggle)
            aPriority = 0x80;
    }
    auto result = g_initOriginal(aObject, aAction, aMapping, aPriority, aFlag, aArg6, aArg7);
    std::lock_guard lock(g_mutex);
    // The game builds the objects again when a session starts: only the newest one is live.
    if (auto rule = Find(aAction))
    {
        Diag("new object %s obj %p", rule->action.c_str(), aObject);
        std::erase_if(g_objects, [&](const auto& o) { return o.hash == aAction; });
        g_objects.push_back({aAction, static_cast<uint8_t*>(aObject), {}});
    }
    if (auto alias = g_aliasIndex.find(aAction); alias != g_aliasIndex.end())
    {
        auto& a = g_aliases[alias->second];
        a.object = static_cast<uint8_t*>(aObject);
        a.checked = true;
        a.down = false;
        a.done = false;
        std::erase_if(g_pending, [&](const auto& p) { return p.alias == alias->second; });
    }
    if (auto original = g_originals.find(aAction); original != g_originals.end())
    {
        original->second = {static_cast<uint8_t*>(aObject), true};
        // A new object of the action: nothing is held on it.
        for (auto& a : g_aliases)
        {
            if (a.original == aAction)
                a.held = nullptr;
        }
    }
    std::erase_if(g_pending, [&](const auto& p) { return p.name == aAction; });
    std::erase(g_releasedByAlias, static_cast<uint8_t*>(aObject));
    return result;
}

bool Register_Hook(void* aRegistry, uint64_t aAction, uint64_t aMapping, EventList* aEvents,
                   uint8_t aFlag1, uint8_t aFlag2)
{
    DeliveryLock(delivering);
    bool result = g_registerOriginal(aRegistry, aAction, aMapping, aEvents, aFlag1, aFlag2);
    std::lock_guard lock(g_mutex);
    auto rule = Find(aAction);
    if (!rule)
        return result;
    for (auto& o : g_objects)
    {
        if (o.hash != aAction)
            continue;
        // The game's list is only recorded (the rule's "as set"); it may be empty.
        if (o.seen)
            continue;
        auto list = InUse(o.object);
        if (!Readable(list, sizeof(EventList)) || list->size > 16 || list->size > list->capacity ||
            (list->size > 0 && !Readable(list->entries, list->size * sizeof(int32_t))))
        {
            g_changed.push_back(rule->action + " left alone: unexpected layout (other game version?)");
            continue;
        }
        o.loaded.assign(list->entries, list->entries + list->size);
        o.seen = true;
        g_changed.push_back(rule->action + ": keyboard " + ModeName(rule->keyboard) + ", controller " +
                            ModeName(rule->controller));
    }
    return result;
}

double Now()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// A controller key (IK_Pad_*, IK_Joy1-16), by its EInputKey value. 216 on are keyboard and mouse keys
// (IK_LeftBracket 219, IK_MouseX 228, ...).
bool IsPadKey(uint16_t aKey)
{
    return (aKey >= 136 && aKey <= 155) || (aKey >= 200 && aKey <= 215);
}

// Event types an action takes from a list, as the game's filter does: an empty list takes all but hold
// progress (2, 13), any other list also takes the pattern events (11 to 14).
uint32_t GameMask(const std::vector<int32_t>& aList)
{
    if (aList.empty())
        return ~((1u << 2) | (1u << 13));
    uint32_t mask = 0xFu << 11;
    for (auto id : aList)
    {
        if (id >= 0 && id < 32)
            mask |= 1u << id;
    }
    return mask;
}

enum class Send
{
    Original, // the game's filter decides
    Widened,  // delivered whatever the list in use holds
    Drop
};

constexpr uint32_t kHoldMask = (1u << 2) | (1u << 3) | (1u << 13) | (1u << 14);

uint32_t EventMask(const Object& aObject, Keybinds::EventMode aMode)
{
    switch (aMode)
    {
    case Keybinds::EventMode::Keep: return GameMask(aObject.loaded);
    case Keybinds::EventMode::All: return ~((1u << 2) | (1u << 13));
    case Keybinds::EventMode::NoHold: return GameMask(aObject.loaded) & ~kHoldMask;
    case Keybinds::EventMode::None: return 0;
    case Keybinds::EventMode::Tap: return (1u << 0) | (1u << 1);
    case Keybinds::EventMode::Hold: return 1u << 3;
    }
    return 0;
}

// What happens to an event of an action with a rule (under g_mutex). The device is the key's: an event
// made here (word 0) takes the action's last key, else the device in use.
Send Decide(uint8_t* aObject, uint64_t aName, uint32_t aType, uint16_t aWord)
{
    if (std::find(g_hintBlocked.begin(), g_hintBlocked.end(), std::pair{aName, aWord}) != g_hintBlocked.end())
        return Send::Drop;
    auto rule = Find(aName);
    if (!rule)
        return Send::Original;
    const Object* object = nullptr;
    for (const auto& o : g_objects)
    {
        if (o.hash == aName && o.object == aObject)
            object = &o;
    }
    if (!object || !object->seen)
        return Send::Original;
    uint16_t word = aWord ? aWord : *reinterpret_cast<uint16_t*>(aObject + kLastWord);
    bool pad = !word ? g_pad
               : word >= kFirstGroup ? (word - kFirstGroup < g_groupPad.size() ? g_groupPad[word - kFirstGroup] : g_pad)
                                     : IsPadKey(word);
    auto mode = pad ? rule->controller : rule->keyboard;
    bool blocked = std::find(g_blocked.begin(), g_blocked.end(), aName) != g_blocked.end();
    uint32_t mask = EventMask(*object, mode);
    if (blocked)
        mask &= ~kHoldMask;
    return aType < 32 && (mask & (1u << aType)) ? Send::Widened : Send::Drop;
}

uint64_t Deliver(Send aSend, uint8_t* aObject, uint8_t* aEvent, bool* aConsumed)
{
    if (aSend == Send::Drop)
        return 0;
    if (aSend == Send::Original)
        return g_deliverOriginal(aObject, aEvent, aConsumed);
    // The list in use points at a full list for this one call (a list of the object's own may be too
    // small; the game frees those, so the pointer is not left in place).
    alignas(16) int32_t full[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    auto list = InUse(aObject);
    auto saved = *list;
    list->entries = full;
    list->capacity = 16;
    list->size = 16;
    auto result = g_deliverOriginal(aObject, aEvent, aConsumed);
    *list = saved;
    return result;
}

// Mirror the inline stack event in the game, including its unique serial and both cleanup calls.
void DeliverMade(Send aSend, uint8_t* aObject, uint64_t aName, uint32_t aType, float aValue, uint64_t aPayload,
                 uint8_t aFlag, uint16_t aWord, bool* aConsumed = nullptr)
{
    if (aSend == Send::Drop)
        return;
    alignas(16) uint8_t event[kEventSize] = {};
    *reinterpret_cast<void**>(event) = g_eventTable;
    *reinterpret_cast<LONG64*>(event + 0x28) = InterlockedIncrement64(g_eventSerial);
    *reinterpret_cast<uint64_t*>(event + kEventName) = aName;
    *reinterpret_cast<uint32_t*>(event + kEventType) = aType;
    *reinterpret_cast<float*>(event + kEventValue) = aValue;
    *reinterpret_cast<uint16_t*>(event + kEventWord) = aWord;
    *reinterpret_cast<uint64_t*>(event + kEventPayload) = aPayload;
    event[kEventFlag] = aFlag;
    bool consumed = false;
    Deliver(aSend, aObject, event, aConsumed ? aConsumed : &consumed);
    Diag("made %llx type %u word %u: +10 %p +20 %p +38 %p, destroyed", static_cast<unsigned long long>(aName), aType,
         aWord, *reinterpret_cast<void**>(event + 0x10), *reinterpret_cast<void**>(event + 0x20),
         *reinterpret_cast<void**>(event + 0x38));
    *reinterpret_cast<void**>(event) = g_baseTable;
    g_eventCleanup(event);
    g_eventDtor(event);
}

// The action's last event counts as aSeconds ago in every record listener's record of it (GetActionStateTime):
// an action pressed through acts as if held since its key went down. Two listener kinds keep records: the
// script listeners (slot 1 OnEvent) and the state machines' input listeners (slot 1 the record update itself;
// the vehicle's Exit reads these).
void SetSince(uint8_t* aObject, uint64_t aName, float aSeconds)
{
    auto listeners = *reinterpret_cast<uint8_t***>(aObject + kListeners);
    auto count = *reinterpret_cast<uint32_t*>(aObject + kListenerCount);
    Diag("since %llx %.3f: %u listeners", static_cast<unsigned long long>(aName), aSeconds, count);
    if (count == 0 || count > 256 || !Readable(listeners, count * sizeof(void*)))
        return;
    for (uint32_t i = 0; i < count; ++i)
    {
        auto listener = listeners[i];
        if (!Readable(listener, kRecordCount + 4) || !Readable(*reinterpret_cast<void**>(listener), 2 * sizeof(void*)))
            continue;
        auto slot = (*reinterpret_cast<void***>(listener))[1];
        if (slot != g_listenerOnEvent && slot != g_recordUpdate)
            continue;
        auto records = *reinterpret_cast<uint8_t**>(listener + kRecords);
        auto n = *reinterpret_cast<uint32_t*>(listener + kRecordCount);
        if (n == 0 || n > 4096 || !Readable(records, n * kRecordSize))
            continue;
        for (uint32_t r = 0; r < n; ++r)
        {
            if (*reinterpret_cast<uint64_t*>(records + r * kRecordSize) == aName)
            {
                Diag("since record %p was %.3f", records + r * kRecordSize,
                     *reinterpret_cast<float*>(records + r * kRecordSize + kRecordSince));
                *reinterpret_cast<float*>(records + r * kRecordSize + kRecordSince) = aSeconds;
            }
        }
    }
}

// A tap of an action (press, then release) made here, delivered to its listeners.
void Tap(uint8_t* aObject, uint64_t aName)
{
    uint8_t flag = (aObject[kFlags] >> 1) & 1;
    DeliverMade(Send::Widened, aObject, aName, 0, 1.0f, g_payload, flag, 0);
    DeliverMade(Send::Widened, aObject, aName, 1, 0.0f, g_payload, flag, 0);
}

// Type 2 stands for a tap here.
void DeliverAll(const std::vector<Made>& aMade)
{
    for (const auto& m : aMade)
    {
        if (m.type == 2)
        {
            Tap(m.object, m.name);
            continue;
        }
        DeliverMade(Send::Widened, m.object, m.name, m.type, m.type == 1 ? 0.0f : 1.0f, g_payload,
                    (m.object[kFlags] >> 1) & 1, 0);
        if (m.since >= 0)
            SetSince(m.object, m.name, static_cast<float>(m.since));
    }
}

// The newest object of the action an alias stands for, once readable (under g_mutex).
uint8_t* OriginalOf(const Alias& aAlias)
{
    auto o = g_originals.find(aAlias.original);
    if (o == g_originals.end() || !o->second.first)
        return nullptr;
    if (!o->second.second && Readable(o->second.first, 0x148))
        o->second.second = true;
    return o->second.second ? o->second.first : nullptr;
}

// Presses the action an alias stands for, as if since aSince (under g_mutex): a press event, and its object
// marked pressed with its hold timer at the time since then, so the game's own action tick sends its hold
// progress and hold complete as for its own key. The time since the press is also set in the input records.
void PressOriginal(Alias& aAlias, uint8_t* aObject, double aNow, double aSince, std::vector<Made>& aOut)
{
    // A context release copies the last binding. Only a real binding should leave a key on a latched action.
    if (aAlias.kind == AcceptedEvents::AliasKind::Toggle)
        *reinterpret_cast<uint16_t*>(aObject + kLastWord) = 0;
    bool pressed = std::any_of(g_aliases.begin(), g_aliases.end(), [&](const auto& a) { return a.held == aObject; });
    aAlias.held = aObject;
    if (pressed)
        return;
    aOut.push_back({aObject, aAlias.original, 0});
    std::erase(g_releasedByAlias, aObject);
    if (aNow - aSince > 0.001)
        aOut.back().since = aNow - aSince;
    // Held past the action's own hold time already: its hold completes with the press (0x01: hold complete
    // sent), as for its own key at that time. The game's tick picks up a pressed object only frames later.
    float hold = *reinterpret_cast<float*>(aObject + kHoldTime);
    bool complete = hold > 0 && hold < 5 && aNow - aSince >= hold;
    aObject[kFlags] = static_cast<uint8_t>(complete ? (aObject[kFlags] | 0x05) : ((aObject[kFlags] | 0x04) & ~0x01));
    *reinterpret_cast<float*>(aObject + kHoldTimer) = static_cast<float>(aNow - aSince);
    if (complete)
        aOut.push_back({aObject, aAlias.original, 3});
}

// Lets go of what PressOriginal pressed: a release event, the object no longer pressed.
void ReleaseOriginal(Alias& aAlias, std::vector<Made>& aOut)
{
    auto object = aAlias.held;
    aAlias.held = nullptr;
    if (!object || std::any_of(g_aliases.begin(), g_aliases.end(), [&](const auto& a) { return a.held == object; }))
        return;
    // Only the action's current object: one the game replaced (Init_Hook) or a session left behind
    // (Recheck) is not written to.
    auto current = g_originals.find(aAlias.original);
    if (current == g_originals.end() || current->second.first != object || !current->second.second)
    {
        Diag("release %s: object %p not current, left alone", aAlias.name.c_str(), object);
        return;
    }
    object[kFlags] = static_cast<uint8_t>(object[kFlags] & ~0x05);
    *reinterpret_cast<float*>(object + kHoldTimer) = 0;
    aOut.push_back({object, aAlias.original, 1});
    if (std::find(g_releasedByAlias.begin(), g_releasedByAlias.end(), object) == g_releasedByAlias.end())
        g_releasedByAlias.push_back(object);
}

// An event of a "(Toggle)" alias, about to be delivered: a press latches its action or lets it go (under
// g_mutex). True: it was one.
bool ToggleEvent(uint64_t aName, uint32_t aType, double aNow, std::vector<Made>& aOut)
{
    auto it = g_aliasIndex.find(aName);
    if (it == g_aliasIndex.end() || g_aliases[it->second].kind != AcceptedEvents::AliasKind::Toggle)
        return false;
    auto& a = g_aliases[it->second];
    if (aType != 0)
        return true;
    if (a.held)
    {
        Diag("toggle %s: let go", a.name.c_str());
        ReleaseOriginal(a, aOut);
    }
    else if (a.suspended)
    {
        Diag("toggle %s: let go (was suspended)", a.name.c_str());
        a.suspended = false;
    }
    else if (auto o = OriginalOf(a))
    {
        Diag("toggle %s: latched", a.name.c_str());
        PressOriginal(a, o, aNow, aNow, aOut);
    }
    else
        g_changed.push_back("toggle " + a.name + " pressed, no object for its action yet");
    return true;
}

// The "(Hold)" alias held down on aWord now, or the one whose completed hold on it ended this frame (the game
// can send another action's press together with the release). -1: none.
// Keyboard and mouse key combinations (see SetKeyCombos), under g_mutex, before anything else sees the event.
// The press of a combination's second key decides for the events that follow it until its release:
// Own: the combination's action while its first key is held; delivered as it comes, not held back for a
// (Hold) entry on the key. Drop: the key's other actions while a first key is held, and the combination's
// action without it; their (Hold) and (Toggle) aliases and held-back presses never see it. None: not a
// combination's key; the usual handling. Events made here (word 0) are None.
enum class ComboVerdict
{
    None,
    Own,
    Drop
};

ComboVerdict ComboCheck(uint8_t* aObject, uint64_t aName, uint32_t aType, uint16_t aWord)
{
    if (!aWord || g_keyCombos.empty())
        return ComboVerdict::None;
    std::pair<uint8_t*, uint16_t> press{aObject, aWord};
    auto dropped = std::find(g_comboDropped.begin(), g_comboDropped.end(), press);
    auto owned = std::find(g_comboOwned.begin(), g_comboOwned.end(), press);
    if (aType != 0)
    {
        auto verdict = dropped != g_comboDropped.end() ? ComboVerdict::Drop
                       : owned != g_comboOwned.end()   ? ComboVerdict::Own
                                                       : ComboVerdict::None;
        if (aType == 1)
        {
            if (dropped != g_comboDropped.end())
                g_comboDropped.erase(dropped);
            else if (owned != g_comboOwned.end())
                g_comboOwned.erase(owned);
        }
        return verdict;
    }
    // A press again before the release (a context change presses held keys again) keeps the first press's
    // verdict, also when the first key changed since: the combination's action gets its release, the key's
    // other actions no press nobody made.
    if (owned != g_comboOwned.end())
        return ComboVerdict::Own;
    if (dropped != g_comboDropped.end())
        return ComboVerdict::Drop;
    bool onKey = false;     // the key is the second key of a combination
    bool own = false;       // this action is bound to a combination on the key
    bool ownHeld = false;   // ...and its first key is held
    bool otherHeld = false; // the first key of a combination on this key is held
    for (const auto& c : g_keyCombos)
    {
        if (c.key != aWord)
            continue;
        onKey = true;
        bool held = (GetAsyncKeyState(c.modifierVk) & 0x8000) != 0;
        if (c.action == aName)
        {
            own = true;
            ownHeld |= held;
        }
        else
            otherHeld |= held;
    }
    if (!onKey || (!own && !otherHeld))
        return ComboVerdict::None;
    if (own && ownHeld)
    {
        g_comboOwned.push_back(press);
        return ComboVerdict::Own;
    }
    g_comboDropped.push_back(press);
    return ComboVerdict::Drop;
}

int AliasOn(uint16_t aWord)
{
    for (std::size_t i = 0; i < g_aliases.size(); ++i)
    {
        auto& a = g_aliases[i];
        if (!a.object || a.kind == AcceptedEvents::AliasKind::Toggle)
            continue;
        if (!a.checked)
        {
            // After a session change: read only memory that is still there.
            if (!Readable(a.object, 0x48))
            {
                a.object = nullptr;
                continue;
            }
            a.checked = true;
        }
        bool down = (a.object[kFlags] & 0x04) && *reinterpret_cast<uint16_t*>(a.object + kLastWord) == aWord;
        bool ended = a.done && a.word == aWord && *reinterpret_cast<uint32_t*>(a.object + kReleaseCount) > 0;
        if (down || ended)
            return static_cast<int>(i);
    }
    return -1;
}

// An event of an action that an alias presses (under g_mutex): notes its current object, drops the game's
// release of an object the alias let go already (aDuplicate), and on a release ends a (Toggle) latch, or
// keeps a (Hold) alias's press going while its own key stays down (aPreserveHold).
void OriginalEvent(uint8_t* aObject, uint64_t aName, uint32_t aType, uint16_t aWord, double aNow,
                   bool& aPreserveHold, bool& aDuplicate)
{
    auto o = g_originals.find(aName);
    if (o == g_originals.end())
        return;
    o->second = {aObject, true};
    if (auto r = std::find(g_releasedByAlias.begin(), g_releasedByAlias.end(), aObject);
        r != g_releasedByAlias.end() && (aType == 0 || aType == 1))
    {
        g_releasedByAlias.erase(r);
        aDuplicate = aType == 1;
    }
    // A keyed release ends the latch. A keyless context release suspends it until the menu closes.
    if (aType != 1)
        return;
    for (auto& a : g_aliases)
    {
        if (a.held == aObject && (a.kind == AcceptedEvents::AliasKind::Toggle || aWord == 0))
        {
            a.held = nullptr;
            a.suspended = a.kind == AcceptedEvents::AliasKind::Toggle && aWord == 0;
        }
        else if (a.held == aObject)
        {
            // A physical release ends a latch while a separate (Hold) key can stay down.
            aPreserveHold = true;
            float elapsed = static_cast<float>(aNow - a.pressAt);
            float threshold = *reinterpret_cast<float*>(aObject + kHoldTime);
            aObject[kFlags] |= (threshold > 0 && elapsed >= threshold) ? 0x05 : 0x04;
            *reinterpret_cast<float*>(aObject + kHoldTimer) = elapsed;
        }
    }
}

uint64_t Deliver_Hook(uint8_t* aObject, uint8_t* aEvent, bool* aConsumed)
{
    DeliveryLock(delivering);
    auto name = *reinterpret_cast<uint64_t*>(aEvent + kEventName);
    auto type = *reinterpret_cast<uint32_t*>(aEvent + kEventType);
    auto word = *reinterpret_cast<uint16_t*>(aEvent + kEventWord);
    if (auto payload = *reinterpret_cast<uint64_t*>(aEvent + kEventPayload))
        g_payload = payload;

    Send send = Send::Original;
    std::vector<Made> made;    // events made here, delivered before this one
    bool pair = false;         // a saved press goes first
    Pending saved{};
    Send savedSend = Send::Original;
    {
        std::lock_guard lock(g_mutex);
        auto combo = ComboCheck(aObject, name, type, word);
        if (combo == ComboVerdict::Drop)
            send = Send::Drop;
        else if (combo == ComboVerdict::Own)
        {
            // An alias's original gets its usual bookkeeping; the key's held-back presses and aliases are
            // not involved.
            bool preserveHold = false;
            bool duplicate = false;
            OriginalEvent(aObject, name, type, word, Now(), preserveHold, duplicate);
            send = Decide(aObject, name, type, word);
            if (preserveHold || duplicate)
                send = Send::Drop;
        }
        else if (g_aliases.empty() && g_pending.empty())
            send = Decide(aObject, name, type, word);
        else
        {
            double now = Now();
            auto alias = g_aliasIndex.find(name);
            if (alias != g_aliasIndex.end() && g_aliases[alias->second].kind != AcceptedEvents::AliasKind::Toggle)
            {
                auto& a = g_aliases[alias->second];
                a.object = aObject;
                a.checked = true;
                if (type == 0)
                {
                    ++a.press;
                    a.down = !*aConsumed;
                    a.done = false;
                    a.word = word;
                    a.pressAt = now;
                }
                else if (type == 1)
                {
                    a.down = false;
                    ReleaseOriginal(a, made);
                }
                else if (type == 3 && a.down && !a.done && !*aConsumed)
                {
                    a.done = true;
                    for (auto& p : g_pending)
                    {
                        if (p.alias == alias->second && p.press == a.press)
                            p.completed = true;
                    }
                    if (auto o = OriginalOf(a))
                    {
                        if (a.kind == AcceptedEvents::AliasKind::Tap)
                            made.push_back({o, a.original, 2});
                        else
                            PressOriginal(a, o, now, a.pressAt > 0 ? a.pressAt : now, made);
                    }
                    else
                        g_changed.push_back("hold of " + a.name + " completed, no object for its action yet");
                }
                send = Send::Drop;
            }
            else
            {
                bool preserveHold = false;
                bool duplicate = false;
                OriginalEvent(aObject, name, type, word, now, preserveHold, duplicate);
                auto pending = std::find_if(g_pending.begin(), g_pending.end(),
                                            [&](const auto& p) { return p.object == aObject && p.word == word; });
                bool held = false;
                if (word && std::find(g_aliasKeys.begin(), g_aliasKeys.end(), word) != g_aliasKeys.end())
                {
                    if (type == 0)
                    {
                        if (pending != g_pending.end())
                            g_pending.erase(pending);
                        if (int i = AliasOn(word); i >= 0)
                        {
                            auto& a = g_aliases[i];
                            // The queue goes by priority: this press can come before the alias's own one in
                            // the same frame. It then belongs to the alias's next press.
                            bool ahead = (a.object[kFlags] & 0x04) && !a.down;
                            Pending p{name, word, aObject, static_cast<std::size_t>(i), a.press + (ahead ? 1u : 0u),
                                      *reinterpret_cast<float*>(aEvent + kEventValue),
                                      *reinterpret_cast<uint64_t*>(aEvent + kEventPayload), aEvent[kEventFlag],
                                      *aConsumed, !ahead && a.done};
                            g_pending.push_back(p);
                            send = Send::Drop;
                            held = true;
                        }
                    }
                    else if (pending != g_pending.end())
                    {
                        if (type == 1 && !pending->completed)
                        {
                            // Let go before the hold: the press, then this release.
                            saved = *pending;
                            savedSend = !saved.consumed && ToggleEvent(name, 0, now, made) ? Send::Drop
                                                                        : Decide(pending->object, name, 0, word);
                            if (saved.consumed && g_aliasIndex.contains(name))
                                savedSend = Send::Drop;
                            send = Decide(aObject, name, type, word);
                            pair = true;
                        }
                        else
                            send = Send::Drop; // held long enough: neither press nor release counts
                        if (type == 1)
                            g_pending.erase(pending);
                        held = true;
                    }
                }
                else if (type == 1 && word == 0)
                    std::erase_if(g_pending, [&](const auto& p) { return p.object == aObject; });
                if (!held)
                    send = Decide(aObject, name, type, word);
                if (preserveHold || duplicate)
                    send = Send::Drop;
                // A "(Toggle)" alias acts once its press is not held back; its events go no further.
                if (g_aliasIndex.contains(name))
                {
                    if (send != Send::Drop && !pair && !*aConsumed)
                        ToggleEvent(name, type, now, made);
                    send = Send::Drop;
                }
            }
        }
    }
    DeliverAll(made);
    if (pair)
    {
        bool consumed = saved.consumed;
        DeliverMade(savedSend, aObject, saved.name, 0, saved.value, saved.payload, saved.flag, saved.word, &consumed);
        if (consumed && !saved.consumed)
            *aConsumed = true;
    }
#ifdef MKM_DIAG
    {
        std::lock_guard lock(g_mutex);
        auto rule = Find(name);
        auto alias = g_aliasIndex.find(name);
        if (rule || alias != g_aliasIndex.end())
            Diag("event %s type %u value %.3f word %u (%s): %s",
                 rule ? rule->action.c_str() : g_aliases[alias->second].name.c_str(), type,
                 *reinterpret_cast<float*>(aEvent + kEventValue), word,
                 word >= kFirstGroup ? (word - kFirstGroup < g_groupPad.size() && g_groupPad[word - kFirstGroup] ? "group pad" : "group")
                                     : IsPadKey(word) ? "pad" : "key",
                 send == Send::Drop ? "drop" : send == Send::Widened ? "pass" : "game");
        for (const auto& [hash, action] : g_watch)
        {
            if (hash == name)
                Diag("watch %s object %p type %u value %.3f word %u consumed %d: %s", action.c_str(), aObject, type,
                     *reinterpret_cast<float*>(aEvent + kEventValue), word, *aConsumed ? 1 : 0,
                     send == Send::Drop ? "drop" : send == Send::Widened ? "pass" : "game");
        }
    }
#endif
    return Deliver(send, aObject, aEvent, aConsumed);
}

uint64_t Raw_Hook(void* aInput, uint16_t aKey, uint32_t aState, float aValue, uint64_t aPayload, uint8_t aFlag)
{
    if (IsPadKey(aKey))
    {
        if (aKey == kLeftTrigger || aKey == kRightTrigger)
        {
            if (aState == kRawAxis)
                g_triggers[aKey - kLeftTrigger] = aValue;
        }
        else if (aState == kRawDown || aState == kRawUp)
            g_padDown[aKey] = aState == kRawDown;
#ifdef MKM_DIAG
        if (aState != kRawAxis || aKey == kLeftTrigger || aKey == kRightTrigger)
            Diag("raw pad key %u state %u value %.3f", aKey, aState, aValue);
#endif
    }
#ifdef MKM_DIAG
    else if (!g_watch.empty() && (aState == kRawDown || aState == kRawUp) && aKey < 136)
        Diag("raw key %u state %u", aKey, aState);
#endif
    return g_rawOriginal(aInput, aKey, aState, aValue, aPayload, aFlag);
}
} // namespace

bool AcceptedEvents::Attach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle)
{
    g_registerTarget = FindPattern(kRegisterPattern);
    g_initTarget = FindPattern(kInitPattern);
    g_deliverTarget = FindPattern(kDeliverPattern);
    auto emission = static_cast<uint8_t*>(FindPattern(kEmissionPattern));
    g_listenerOnEvent = FindPattern(kListenerPattern);
#ifdef MKM_DIAG
    OpenDiag();
    Diag("diagnostic build, register %p init %p deliver %p emission %p listener %p", g_registerTarget,
         g_initTarget, g_deliverTarget, emission, g_listenerOnEvent);
#endif
    // All or nothing: without every function the game's input is left as it is.
    if (!g_registerTarget || !g_initTarget || !g_deliverTarget || !emission || !g_listenerOnEvent)
        return false;
    // The record update OnEvent calls, checked by its first bytes.
    auto onEvent = static_cast<uint8_t*>(g_listenerOnEvent);
    if (onEvent[kListenerUpdateCall] != 0xE8)
        return false;
    auto update = onEvent + kListenerUpdateCall + 5 + *reinterpret_cast<int32_t*>(onEvent + kListenerUpdateCall + 1);
    if (memcmp(update, kRecordUpdateStart, sizeof(kRecordUpdateStart)) != 0)
        return false;
    g_recordUpdate = update;
    // Offsets point just past each RIP-relative displacement. The signature checks
    // the instructions and displacements before any of these addresses are used.
    auto relative = [emission](size_t end) {
        return emission + end + *reinterpret_cast<const int32_t*>(emission + end - 4);
    };
    g_eventSerial = reinterpret_cast<volatile LONG64*>(relative(0x09));
    g_eventTable = relative(0x20);
    g_baseTable = relative(0x6A);
    g_eventCleanup = reinterpret_cast<EventDtor_t>(relative(0x79));
    g_eventDtor = reinterpret_cast<EventDtor_t>(relative(0x83));

    // A hook that can't be detached again stays live: its trampoline is kept so it still reaches the game's
    // function. The feature stays off unless all three are attached.
    auto rollback = [&](void* aTarget, auto& aOriginal) {
        if (aSdk->hooking->Detach(aHandle, aTarget))
            aOriginal = nullptr;
    };
    if (!aSdk->hooking->Attach(aHandle, g_initTarget, reinterpret_cast<void*>(&Init_Hook),
                               reinterpret_cast<void**>(&g_initOriginal)))
    {
        g_initOriginal = nullptr;
        return false;
    }
    if (!aSdk->hooking->Attach(aHandle, g_registerTarget, reinterpret_cast<void*>(&Register_Hook),
                               reinterpret_cast<void**>(&g_registerOriginal)))
    {
        g_registerOriginal = nullptr;
        rollback(g_initTarget, g_initOriginal);
        return false;
    }
    if (!aSdk->hooking->Attach(aHandle, g_deliverTarget, reinterpret_cast<void*>(&Deliver_Hook),
                               reinterpret_cast<void**>(&g_deliverOriginal)))
    {
        g_deliverOriginal = nullptr;
        rollback(g_registerTarget, g_registerOriginal);
        rollback(g_initTarget, g_initOriginal);
        return false;
    }
    g_hooksActive = true;
    return true;
}

bool AcceptedEvents::AttachRaw(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle)
{
    g_rawTarget = FindPattern(kRawPattern);
    if (!g_rawTarget || !aSdk->hooking->Attach(aHandle, g_rawTarget, reinterpret_cast<void*>(&Raw_Hook),
                                               reinterpret_cast<void**>(&g_rawOriginal)))
    {
        g_rawOriginal = nullptr;
        return false;
    }
    return true;
}

std::vector<uint16_t> AcceptedEvents::PadKeysDown(bool aTriggers)
{
    std::vector<uint16_t> out;
    for (uint16_t key = 0; key < g_padDown.size(); ++key)
    {
        if (g_padDown[key])
            out.push_back(key);
    }
    for (uint16_t i = 0; aTriggers && i < g_triggers.size(); ++i)
    {
        if (g_triggers[i] > kTriggerDown)
            out.push_back(kLeftTrigger + i);
    }
    return out;
}

bool AcceptedEvents::Active()
{
    return g_hooksActive;
}

void AcceptedEvents::Detach(const RED4ext::v1::Sdk* aSdk, RED4ext::v1::PluginHandle aHandle)
{
    if (g_registerOriginal)
        aSdk->hooking->Detach(aHandle, g_registerTarget);
    if (g_initOriginal)
        aSdk->hooking->Detach(aHandle, g_initTarget);
    if (g_deliverOriginal)
        aSdk->hooking->Detach(aHandle, g_deliverTarget);
    if (g_rawOriginal)
        aSdk->hooking->Detach(aHandle, g_rawTarget);
}

void AcceptedEvents::SetHoldAliases(const std::vector<AliasOf>& aAliases)
{
    std::lock_guard lock(g_mutex);
    g_aliases.clear();
    g_aliasIndex.clear();
    g_originals.clear();
    for (const auto& o : aAliases)
    {
        Alias a;
        a.hash = RED4ext::CName(o.alias.c_str()).hash;
        a.original = RED4ext::CName(o.original.c_str()).hash;
        a.name = o.alias;
        a.kind = o.kind;
        g_aliasIndex.emplace(a.hash, g_aliases.size());
        g_originals.emplace(a.original, std::pair<uint8_t*, bool>{nullptr, false});
        g_aliases.push_back(std::move(a));
    }
}

// Lets go of what the aliases pressed (aAll) or the "(Toggle)" latches only, delivered now, in order with the
// game's own deliveries (g_delivery).
static void ReleaseNow(bool aAll)
{
    DeliveryLock(delivering);
    std::vector<Made> made;
    {
        std::lock_guard lock(g_mutex);
        for (auto& a : g_aliases)
        {
            if (!aAll && a.kind != AcceptedEvents::AliasKind::Toggle)
                continue;
            if (a.held || a.suspended)
                Diag("%s: let go (state change)", a.name.c_str());
            ReleaseOriginal(a, made);
            a.suspended = false;
        }
    }
    DeliverAll(made);
}

void AcceptedEvents::ReleaseToggles()
{
    if (g_hooksActive)
        ReleaseNow(false);
}

void AcceptedEvents::ResumeToggles()
{
    if (!g_hooksActive)
        return;
    DeliveryLock(delivering);
    std::vector<Made> made;
    {
        std::lock_guard lock(g_mutex);
        double now = Now();
        for (auto& a : g_aliases)
        {
            if (a.kind != AcceptedEvents::AliasKind::Toggle || !a.suspended || a.held)
                continue;
            if (auto o = OriginalOf(a))
            {
                Diag("toggle %s: latched again", a.name.c_str());
                PressOriginal(a, o, now, now, made);
            }
            a.suspended = false;
        }
    }
    DeliverAll(made);
}

void AcceptedEvents::SetGroups(const std::vector<bool>& aPad)
{
    std::lock_guard lock(g_mutex);
    g_groupPad = aPad;
}

void AcceptedEvents::SetHoldKeys(const std::vector<uint16_t>& aKeys)
{
    std::lock_guard lock(g_mutex);
    g_aliasKeys = aKeys;
}

void AcceptedEvents::SetKeyCombos(const std::vector<KeyCombo>& aCombos)
{
    std::lock_guard lock(g_mutex);
    g_keyCombos.clear();
    g_comboDropped.clear();
    g_comboOwned.clear();
    for (const auto& c : aCombos)
        g_keyCombos.push_back({RED4ext::CName(c.action.c_str()).hash, c.key, c.modifierVk});
}

void AcceptedEvents::Set(const std::vector<Keybinds::EventRule>& aRules)
{
    std::lock_guard lock(g_mutex);
    g_rules.clear();
    g_ruleIndex.clear();
    for (const auto& r : aRules)
    {
        g_ruleIndex.emplace(RED4ext::CName(r.action.c_str()).hash, g_rules.size());
        g_rules.push_back({RED4ext::CName(r.action.c_str()).hash, r});
    }
}

void AcceptedEvents::SetSide(const std::string& aAction, bool aPad, Keybinds::EventMode aMode)
{
    auto hash = RED4ext::CName(aAction.c_str()).hash;
    std::lock_guard lock(g_mutex);
    for (auto& r : g_rules)
    {
        auto& mode = aPad ? r.rule.controller : r.rule.keyboard;
        if (r.hash != hash || mode == aMode)
            continue;
        mode = aMode;
        Diag("set %s %s %s", aAction.c_str(), aPad ? "controller" : "keyboard", ModeName(aMode));
    }
}

void AcceptedEvents::SetDevice(bool aPad)
{
    std::lock_guard lock(g_mutex);
    g_pad = aPad;
}

void AcceptedEvents::Recheck()
{
    // What the aliases hold is let go while its objects are still the session's.
    if (g_hooksActive)
        ReleaseNow(true);
    std::lock_guard lock(g_mutex);
    Diag("session change: check the aliases' objects again");
    for (auto& a : g_aliases)
    {
        a.checked = false;
        a.down = false;
        a.done = false;
        a.suspended = false;
        a.held = nullptr;
    }
    for (auto& [hash, o] : g_originals)
        o.second = false;
    g_pending.clear();
    g_releasedByAlias.clear();
    g_comboDropped.clear();
    g_comboOwned.clear();
}

void AcceptedEvents::SetBlocked(const std::vector<std::string>& aActions)
{
    std::lock_guard lock(g_mutex);
    std::vector<uint64_t> blocked;
    for (const auto& a : aActions)
        blocked.push_back(RED4ext::CName(a.c_str()).hash);
    if (blocked != g_blocked)
        Diag("prompt block: %zu actions", blocked.size());
    g_blocked = std::move(blocked);
}

void AcceptedEvents::SetHintBlocked(const std::vector<std::pair<std::string, uint16_t>>& aActions)
{
    std::lock_guard lock(g_mutex);
    std::vector<std::pair<uint64_t, uint16_t>> blocked;
    for (const auto& [action, key] : aActions)
        blocked.emplace_back(RED4ext::CName(action.c_str()).hash, key);
    if (blocked != g_hintBlocked)
        Diag("hint block: %zu actions", blocked.size());
    g_hintBlocked = std::move(blocked);
}

std::vector<std::string> AcceptedEvents::TakeChanged()
{
    std::lock_guard lock(g_mutex);
    auto out = std::move(g_changed);
    g_changed.clear();
    return out;
}
