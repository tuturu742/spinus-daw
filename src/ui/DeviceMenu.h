#pragma once

#include "plugins/DeviceList.h"
#include "session/Session.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace spinus::ui
{

/** Adds the instruments (or effects) of the device list to a menu: Spinus's own, then the bundled
    open-source ones with their project, e.g. "Hall Reverb  (Dragonfly Reverb)", then the installed
    plugins in a submenu per maker, each with its format, e.g. "Vital  (VST3)". */
void addDeviceItems (juce::PopupMenu&, const plugins::DeviceList&, bool instruments,
                     const std::function<void (const plugins::DeviceList::Entry&)>& onChoose);

/** "Create automation clip": adds the clip (Session::createAutomationClip) and opens the Playlist, where
    it appears. Returns false if the target cannot be automated. */
bool createAutomationClip (juce::Component& from, Session&, const model::ParameterTarget&);

/** A submenu of a device's parameters (in groups of 40 for big plugins); choosing one creates an
    automation clip for it. */
juce::PopupMenu makeAutomateParameterMenu (juce::Component& from, Session&, model::DeviceId);

/** Adds "Pitch wheel", "Mod wheel" and a "MIDI controller" submenu for a channel's instrument to `menu`; `choose`
    gets the channelPitchWheel or channelController target picked. `prefix` goes before the two wheels' names
    ("Create automation clip: "). */
void addChannelMidiItems (juce::PopupMenu& menu, model::ChannelId, const juce::String& prefix,
                          const std::function<void (const model::ParameterTarget&)>& choose);
/** The same, calling `chosen` with the parameter chosen (while `from` is still there). */
juce::PopupMenu makeAutomateParameterMenu (juce::Component& from, Session&, model::DeviceId,
                                           std::function<void (const model::ParameterTarget&)> chosen);

} // namespace spinus::ui
