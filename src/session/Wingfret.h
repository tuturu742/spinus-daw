#pragma once

#include "InstrumentProfiles.h"
#include "model/Model.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace spinus::wingfret
{
// A preset library belongs to one installation and format. The same playing map covers both formats.
void rememberLibrary (const model::Device::PluginRef&, const juce::String& library);
juce::String profileKey (const juce::String& library);

struct Settings
{
    juce::String instrument, input = "Keyboard";
    int capo = 0, base = 0;
    bool switches = true, strumming = false;
};

Settings readSettings (juce::AudioPluginInstance&);

/** Narrow the factory map for a playing channel. Never applied to personal profiles. */
void select (InstrumentProfiles::Profile&, const Settings&);
} // namespace spinus::wingfret
