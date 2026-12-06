#include "SandboxList.h"

namespace spinus::plugins
{

SandboxList::SandboxList (juce::File f) : file (std::move (f))
{
    const auto json = juce::JSON::parse (file);
    if (auto* list = json["plugins"].getArray())
        for (auto& p : *list)
            if (p["key"].toString().isNotEmpty())
                names[p["key"].toString()] = p["name"].toString();
    if (auto* list = json["inside"].getArray())
        for (auto& p : *list)
            if (p["key"].toString().isNotEmpty() && ! contains (p["key"].toString()))
                inside[p["key"].toString()] = p["name"].toString();
}

bool SandboxList::windowsPluginsSeparately()
{
    const auto asked = juce::SystemStats::getEnvironmentVariable ("SPINUS_WINDOWS_PLUGINS_SEPARATE", {});
    if (asked.isNotEmpty())
        return asked.getIntValue() != 0;
    return false; // an owner decision (DESIGN.md §10.3): a block of delay for every Windows plugin played live
}

void SandboxList::set (const juce::String& key, bool runSeparately, const juce::String& name)
{
    if (runSeparately ? contains (key) : (isKeptInside (key) && ! contains (key)))
        return;
    auto& chosen = runSeparately ? names : inside;
    auto& other = runSeparately ? inside : names;
    chosen[key] = name;
    other.erase (key);
    save();
}

std::vector<std::pair<juce::String, juce::String>> SandboxList::getPlugins() const
{
    return { names.begin(), names.end() };
}

void SandboxList::save() const
{
    const auto listOf = [] (const std::map<juce::String, juce::String>& plugins)
    {
        juce::Array<juce::var> list;
        for (auto& [key, name] : plugins)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("key", key);
            o->setProperty ("name", name);
            list.add (juce::var (o));
        }
        return list;
    };
    auto* root = new juce::DynamicObject();
    root->setProperty ("plugins", listOf (names));
    if (! inside.empty())
        root->setProperty ("inside", listOf (inside));
    file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (juce::var (root)));
}

} // namespace spinus::plugins
