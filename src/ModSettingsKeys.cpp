#include "ModSettingsKeys.hpp"

#include "UserSettings.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

#include <json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

namespace
{
fs::path CachePath(const fs::path& aRoot)
{
    return aRoot / "r6" / "cache" / "modkeybinds" / "modsettings.json";
}

bool Available(const fs::path& aRoot)
{
    std::error_code ec;
    return fs::exists(aRoot / "red4ext" / "plugins" / "mod_settings" / "mod_settings.dll", ec);
}

std::string Slug(const std::string& aText)
{
    std::string out;
    for (unsigned char c : aText)
        out += std::isalnum(c) ? static_cast<char>(c) : '_';
    return out;
}

std::mutex g_mutex;
std::map<std::string, std::vector<std::string>> g_read; // name -> mod, category, var
} // namespace

std::string ModSettingsKeys::Name(const Entry& aEntry)
{
    return kNamePrefix + Slug(aEntry.mod) + "_" + Slug(aEntry.category) + "_" + Slug(aEntry.var);
}

std::vector<Keybinds::Action> ModSettingsKeys::Read(const fs::path& aRoot)
{
    if (!Available(aRoot))
        return {};
    std::ifstream in(CachePath(aRoot), std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    auto data = json::parse(ss.str(), nullptr, false);
    if (!data.is_array())
        return {};

    std::vector<Keybinds::Action> out;
    std::lock_guard lock(g_mutex);
    g_read.clear();
    for (const auto& e : data)
    {
        if (!e.is_object())
            continue;
        auto text = [&](const char* aKey) {
            auto it = e.find(aKey);
            return it != e.end() && it->is_string() ? it->get<std::string>() : std::string();
        };
        Entry entry{text("mod"), text("section"), text("category"), text("var"), text("label"), text("key"), text("default")};
        if (entry.mod.empty() || entry.var.empty() || entry.label.empty())
            continue;
        Keybinds::Action a;
        a.name = Name(entry);
        a.section = entry.section.empty() ? entry.mod : entry.section;
        a.label = entry.label;
        a.defaultKey = entry.defaultKey.empty() ? "IK_None" : entry.defaultKey;
        a.current = entry.key;
        a.buttonMapping = false; // single keys: Mod Settings holds one key
        g_read[a.name] = {entry.mod, entry.category, entry.var};
        out.push_back(std::move(a));
    }
    return out;
}

bool ModSettingsKeys::Write(const fs::path& aRoot, const std::vector<Entry>& aEntries, const std::vector<std::string>& aTaken)
{
    std::set<std::string> taken(aTaken.begin(), aTaken.end());
    json data = json::array();
    for (const auto& e : aEntries)
    {
        if (taken.contains(e.var))
            continue;
        data.push_back({{"mod", e.mod},
                        {"section", e.section},
                        {"category", e.category},
                        {"var", e.var},
                        {"label", e.label},
                        {"key", e.key},
                        {"default", e.defaultKey}});
    }
    return UserSettings::WriteFile(CachePath(aRoot), data.dump(4));
}

std::vector<std::string> ModSettingsKeys::Find(const fs::path&, const std::string& aName)
{
    std::lock_guard lock(g_mutex);
    auto it = g_read.find(aName);
    return it != g_read.end() ? it->second : std::vector<std::string>{};
}
