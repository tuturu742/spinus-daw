#include "MidiControlPlugin.h"

namespace spinus::engine
{

namespace te = tracktion;

const char* MidiControlPlugin::xmlTypeName = "spinusMidiControls";

MidiControlPlugin::MidiControlPlugin (te::PluginCreationInfo info) : te::Plugin (std::move (info))
{
    auto percent = [] (float value) { return juce::String (juce::roundToInt (value * 100.0f)) + "%"; };
    auto fromText = [] (const juce::String& s) { return s.retainCharacters ("0123456789.-").getFloatValue() / 100.0f; };

    // The wheel reads as -100% .. +100% of its range (how far that bends is the instrument's own setting).
    parameters[0] = addParam (
        "pitchWheel", "Pitch wheel", { 0.0f, 1.0f },
        [] (float value)
        {
            const auto amount = juce::roundToInt ((value - wheelRest) * 200.0f);
            return juce::String (amount > 0 ? "+" : "") + juce::String (amount) + "%";
        },
        [] (const juce::String& s)
        { return wheelRest + s.retainCharacters ("0123456789.-").getFloatValue() / 200.0f; });
    parameters[0]->setParameter (wheelRest, juce::dontSendNotification);

    for (int number = firstController; number <= lastController; ++number)
    {
        auto* parameter = addParam ("cc" + juce::String (number),
                                    number == 1 ? juce::String ("Mod wheel") : "Controller " + juce::String (number),
                                    { 0.0f, 1.0f }, percent, fromText);
        parameter->setParameter (restingValue (number), juce::dontSendNotification);
        parameters[(size_t)(1 + number - firstController)] = parameter;
    }

    lastSent.fill (-1);
    moving.fill (false);
}

MidiControlPlugin::~MidiControlPlugin() { notifyListenersOfDeletion(); }

juce::ValueTree MidiControlPlugin::create()
{
    juce::ValueTree v (te::IDs::PLUGIN);
    v.setProperty (te::IDs::type, xmlTypeName, nullptr);
    return v;
}

float MidiControlPlugin::restingValue (int controller) noexcept
{
    if (controller == 7 || controller == 11)
        return 1.0f;
    if (controller == 8 || controller == 10)
        return 0.5f;
    return 0.0f;
}

te::AutomatableParameter* MidiControlPlugin::getController (int number) const
{
    if (number < firstController || number > lastController)
        return nullptr;
    return parameters[(size_t)(1 + number - firstController)];
}

void MidiControlPlugin::initialise (const te::PluginInitialisationInfo&)
{
    // Playback starts anew (an export too): whatever moves is sent again.
    lastSent.fill (-1);
    moving.fill (false);
}

void MidiControlPlugin::applyToBuffer (const te::PluginRenderContext& fc)
{
    if (fc.bufferForMidiMessages == nullptr)
        return;

    for (size_t i = 0; i < parameters.size(); ++i)
    {
        const bool automated = parameters[i]->isAutomationActive();
        if (! automated && ! moving[i])
            continue; // never touched: the instrument keeps what it has

        const bool wheel = i == 0;
        const int controller = firstController + (int)i - 1;
        const auto value = juce::jlimit (
            0.0f, 1.0f, automated ? parameters[i]->getCurrentValue() : (wheel ? wheelRest : restingValue (controller)));
        const int midi =
            wheel ? juce::jlimit (0, 16383, juce::roundToInt (value * 16384.0f)) : juce::roundToInt (value * 127.0f);
        if (midi != lastSent[i])
        {
            fc.bufferForMidiMessages->addMidiMessage (wheel ? juce::MidiMessage::pitchWheel (1, midi)
                                                            : juce::MidiMessage::controllerEvent (1, controller, midi),
                                                      fc.midiBufferOffset, source);
            lastSent[i] = midi;
        }
        moving[i] = automated;
    }
}

} // namespace spinus::engine
