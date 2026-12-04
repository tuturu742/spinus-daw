#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <array>

namespace spinus::engine
{

/** A channel's pitch wheel and MIDI controllers, as automation plays them to its instrument.

    Sits before the instrument on the channel's track, only on channels whose wheel or a controller is automated
    (EngineAdapter::syncAutomation). Each is a parameter, 0..1, so automation clips and pattern automation move
    them like any other setting; when a moving one changes, the matching MIDI message (on channel 1) joins the
    notes on their way to the instrument. One that no automation moves any more goes back to its resting value
    once: the wheel to its centre, most controllers to 0.

    Real-time safe: reads the parameters' current values (atomics) and adds short MIDI messages to the block's
    list, as Tracktion's own MIDI plugins do; no locks, no logging. */
class MidiControlPlugin final : public tracktion::Plugin
{
public:
    explicit MidiControlPlugin (tracktion::PluginCreationInfo);
    ~MidiControlPlugin() override;

    static const char* xmlTypeName;
    static const char* getPluginName() { return "MIDI controls"; }
    static juce::ValueTree create();

    /** The controllers that can be automated: 1 (the mod wheel) to 119. 0 and 32 pick sound banks and 120 and up
        are commands (all notes off...), not controls; 0 is left out with them, 32 is harmless to offer. */
    static constexpr int firstController = 1, lastController = 119;

    /** Where a control rests when nothing moves it, 0..1: the wheel in the middle, volume (7) and expression (11)
        fully up, balance (8) and pan (10) in the middle, the others at 0. */
    static float restingValue (int controller) noexcept;
    static constexpr float wheelRest = 0.5f;

    tracktion::AutomatableParameter* getPitchWheel() const { return parameters[0]; }
    /** Null if the number is outside firstController..lastController. */
    tracktion::AutomatableParameter* getController (int number) const;

    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    bool canBeDisabled() override { return false; }
    bool takesMidiInput() override { return true; }
    int getNumOutputChannelsGivenInputs (int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }
    bool producesAudioWhenNoAudioInput() override { return false; }

    void initialise (const tracktion::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void applyToBuffer (const tracktion::PluginRenderContext&) override;
    void restorePluginStateFromValueTree (const juce::ValueTree&) override {}

private:
    static constexpr int count = 1 + lastController - firstController + 1; // the wheel, then the controllers

    std::array<tracktion::AutomatableParameter*, count> parameters {};
    std::array<int, count> lastSent {}; // the MIDI value last sent, or -1
    std::array<bool, count> moving {};  // automation moved it, and it has not been put back to rest since
    tracktion::MPESourceID source = tracktion::createUniqueMPESourceID();
};

} // namespace spinus::engine
