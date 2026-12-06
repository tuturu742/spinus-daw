#pragma once

#include "model/Model.h"

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <map>
#include <set>
#include <vector>

namespace spinus::engine
{

/** Creates the Tracktion plugin that plays a model Device (instrument or effect). */
class DeviceFactory
{
public:
    virtual ~DeviceFactory() = default;

    /** Returns nullptr when the device cannot be created (unknown stock type, plugin not installed);
        the Engine Adapter then leaves the slot empty and the model keeps the device. */
    virtual tracktion::Plugin::Ptr create (tracktion::Edit&, const model::Device&) = 0;

    /** Why the device's plugin, though installed here, could not be loaded last time, as a sentence for the
        user (it did not answer while it loaded; its process ended); empty when it loaded, was never tried, or
        is simply not installed. */
    virtual juce::String getLoadProblem (model::DeviceId) const { return {}; }

    /** Devices whose plugin did not answer while it loaded in its own process, so Spinus gave up on it, since
        the last call; each is reported once. */
    virtual std::vector<model::DeviceId> takeUnansweredLoads() { return {}; }
    /** True if the device's plugin was given up on that way the last time it was made. */
    virtual bool wasLeftOut (model::DeviceId) const { return false; }

    /** Lets the next create() try a plugin again that did not answer while it loaded (it is not tried again by
        itself). */
    virtual void tryAgain (tracktion::Engine&, const model::Device&) {}
};

/** Stock devices come from a registry of creators (filled by src/dsp/ and the bundled-plugin setup);
    third-party plugins are found in the engine's KnownPluginList by format, ID, file and name. */
class DefaultDeviceFactory : public DeviceFactory
{
public:
    using Creator = std::function<tracktion::Plugin::Ptr (tracktion::Edit&, const model::Device&)>;

    void registerStockDevice (const juce::String& stockType, Creator);

    tracktion::Plugin::Ptr create (tracktion::Edit&, const model::Device&) override;
    juce::String getLoadProblem (model::DeviceId) const override;
    std::vector<model::DeviceId> takeUnansweredLoads() override;
    bool wasLeftOut (model::DeviceId id) const override { return unanswered.contains (id); }
    void tryAgain (tracktion::Engine&, const model::Device&) override;

    /** Third-party plugins this says yes to run in a separate process: through the engine's
        "Spinus Sandbox" plugin format, with the real plugin in spinus-plugin-host. */
    void setRunSeparately (std::function<bool (const juce::PluginDescription&)> f) { runSeparately = std::move (f); }

private:
    /** Logs that a device could not be made (once per device: the adapter asks again on every change), and
        keeps `problem` (a sentence for the user, when there is more to say than "missing") for getLoadProblem. */
    void noteFailure (const model::Device&, const juce::String& why, const juce::String& problem = {});
    /** The plugin of this computer that a project's plugin is: the engine's known plugin, or nullptr. */
    static const juce::PluginDescription* findKnown (const juce::Array<juce::PluginDescription>& types,
                                                     const model::Device::PluginRef&);

    std::map<juce::String, Creator> stockCreators;
    std::function<bool (const juce::PluginDescription&)> runSeparately;
    std::set<juce::String> reported;                      // devices whose failure is in the log already
    std::map<model::DeviceId, juce::String> problems;     // devices that could not be made: why, for the user
    std::set<model::DeviceId> unanswered, unansweredTold; // those given up on while loading; those reported
};

} // namespace spinus::engine
