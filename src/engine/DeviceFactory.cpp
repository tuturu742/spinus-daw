#include "DeviceFactory.h"

#include "core/Log.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "session/ProgramFolder.h"

namespace spinus::engine
{

namespace te = tracktion;

void DefaultDeviceFactory::registerStockDevice (const juce::String& stockType, Creator creator)
{
    stockCreators[stockType] = std::move (creator);
}

const juce::PluginDescription* DefaultDeviceFactory::findKnown (const juce::Array<juce::PluginDescription>& types,
                                                                const model::Device::PluginRef& ref)
{
    // Best match first: same format and file (the exact plugin the project used), then same format and
    // unique ID (moved or reinstalled elsewhere), then same format and name.
    auto find = [&] (auto&& matches) -> const juce::PluginDescription*
    {
        for (auto& type : types)
            if (type.pluginFormatName == ref.format && matches (type))
                return &type;
        return nullptr;
    };

    const juce::PluginDescription* match = nullptr;
    if (ref.fileOrIdentifier.isNotEmpty())
        // Compared as the computer's paths: a project saved in the Flatpak (/run/host/usr/...) opens natively
        // (/usr/...), and the other way round.
        match = find (
            [&] (auto& t)
            {
                return toPortablePluginPath (t.fileOrIdentifier) == toPortablePluginPath (ref.fileOrIdentifier) &&
                       t.name == ref.name;
            });
    if (match == nullptr && ref.uniqueId != 0)
        match = find ([&] (auto& t) { return t.uniqueId == ref.uniqueId && t.name == ref.name; });
    if (match == nullptr)
        match = find ([&] (auto& t) { return t.name == ref.name && t.manufacturerName == ref.manufacturer; });
    return match;
}

namespace
{
plugins::sandbox::SandboxPluginFormat* sandboxOf (te::Engine& engine)
{
    for (auto* format : engine.getPluginManager().pluginFormatManager.getFormats())
        if (auto* sandbox = dynamic_cast<plugins::sandbox::SandboxPluginFormat*> (format))
            return sandbox;
    return nullptr;
}
} // namespace

te::Plugin::Ptr DefaultDeviceFactory::create (te::Edit& edit, const model::Device& device)
{
    if (device.kind == model::Device::Kind::stock)
    {
        auto it = stockCreators.find (device.stockType);
        auto plugin = it != stockCreators.end() ? it->second (edit, device) : nullptr;
        if (plugin == nullptr)
            noteFailure (device, it == stockCreators.end() ? "not part of this Spinus" : "could not be made");
        else
            problems.erase (device.id);
        return plugin;
    }

    const auto types = edit.engine.getPluginManager().knownPluginList.getTypes();
    const auto* match = findKnown (types, device.plugin);
    if (match == nullptr)
    {
        noteFailure (device, "not installed here (or not scanned): its slot shows it as Missing");
        return nullptr;
    }

    // In its own process: Tracktion finds plugins in its known list, so the sandboxed twin goes there too.
    auto description = *match;
    auto* sandbox = sandboxOf (edit.engine);
    const bool separately = runSeparately && runSeparately (*match) && sandbox != nullptr;
    if (separately)
    {
        description = plugins::sandbox::SandboxPluginFormat::describe (*match);
        edit.engine.getPluginManager().knownPluginList.addType (description);
    }

    auto plugin = edit.getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, description);
    auto* external = dynamic_cast<te::ExternalPlugin*> (plugin.get());
    if (external == nullptr || external->getAudioPluginInstance() == nullptr)
    {
        const auto why = external != nullptr ? external->getLoadError() : juce::String();
        // Given up on while it loaded in its own process: `why` is the whole story, in the user's words.
        const bool gaveUp = separately && sandbox->hasGivenUpOn (description);
        if (gaveUp && device.id.isValid())
            unanswered.insert (device.id);
        noteFailure (
            device,
            "did not load (" + description.fileOrIdentifier + ")" + (why.isNotEmpty() ? ": " + why : juce::String()),
            gaveUp ? why : device.plugin.name + " did not load" + (why.isNotEmpty() ? ": " + why : juce::String()));
        return nullptr;
    }
    problems.erase (device.id);
    unanswered.erase (device.id);
    unansweredTold.erase (device.id);
    return plugin;
}

juce::String DefaultDeviceFactory::getLoadProblem (model::DeviceId id) const
{
    const auto it = problems.find (id);
    return it != problems.end() ? it->second : juce::String();
}

std::vector<model::DeviceId> DefaultDeviceFactory::takeUnansweredLoads()
{
    std::vector<model::DeviceId> result;
    for (auto id : unanswered)
        if (unansweredTold.insert (id).second)
            result.push_back (id);
    return result;
}

void DefaultDeviceFactory::tryAgain (te::Engine& engine, const model::Device& device)
{
    unanswered.erase (device.id);
    unansweredTold.erase (device.id);
    if (device.kind != model::Device::Kind::plugin)
        return;
    const auto types = engine.getPluginManager().knownPluginList.getTypes();
    if (const auto* match = findKnown (types, device.plugin))
        if (auto* sandbox = sandboxOf (engine))
            sandbox->tryAgain (*match);
}

void DefaultDeviceFactory::noteFailure (const model::Device& device, const juce::String& why,
                                        const juce::String& problem)
{
    const auto what = device.kind == model::Device::Kind::stock
                          ? device.stockType
                          : device.plugin.name + " (" + device.plugin.format + ")";
    // A plugin that is here and did not load has a problem to tell; one that is not installed is plainly missing.
    if (problem.isNotEmpty())
        problems[device.id] = problem;
    else
        problems.erase (device.id);
    if (reported.insert (what + why).second)
        core::Logs::warning ("plugin", what + " " + why);
}

} // namespace spinus::engine
