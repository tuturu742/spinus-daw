#pragma once

#include "session/CheckpointAudio.h"
#include "session/ProjectDocument.h"

namespace spinus::ui
{

/** Edit > Checkpoints > Compare checkpoints: two of the project's checkpoints (or one and the project as it is
    now) side by side as a list of what differs. Each checkpoint has a Listen button, which plays its sound
    without opening it (CheckpointAudio: rendered once, then at once), so clicking one and then the other
    flips between them at the same place (keys 1 and 2; Space stops), and a button to switch the project to
    it. */
class CheckpointCompare : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    /** `switchTo` is how the main window switches (it asks about changes that are in no checkpoint). */
    CheckpointCompare (ProjectDocument&, std::function<void (const project::Checkpoint&)> switchTo);
    ~CheckpointCompare() override;

    /** Chooses the two sides by checkpoint name; an empty name is the project as it is now. */
    void choose (const juce::String& a, const juce::String& b);

    /** The list as shown: one difference per line, or a sentence when there are none. */
    juce::String getShownText() const { return list.getText(); }
    juce::StringArray getChoices() const;

    /** Listen on the first (0) or second (1) side: plays it, or stops it when it is the one playing. */
    void listenTo (int side);
    /** The line under the buttons: how to listen, a render's progress, or what went wrong. */
    juce::String getStatusText() const { return status.getText(); }
    bool canListenTo (int side) const { return (side == 0 ? listenA : listenB).isEnabled(); }

    bool keyPressed (const juce::KeyPress&) override;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    // The document: checkpoints came or went. Their sound: playing, rendering or stopped.
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override; // where the sound is, while it plays
    void updateListening();
    void fill();
    void compare();
    std::optional<project::Checkpoint> chosen (const juce::ComboBox&) const;
    juce::Result dataOf (const juce::ComboBox&, project::ProjectData&) const;

    ProjectDocument& document;
    std::function<void (const project::Checkpoint&)> switchTo;
    std::vector<project::Checkpoint> checkpoints;
    juce::Label labelA { {}, "From" }, labelB { {}, "To" };
    juce::ComboBox boxA, boxB;
    juce::TextButton hearA { "Switch to it" }, hearB { "Switch to it" };
    juce::TextButton listenA { "Listen" }, listenB { "Listen" };
    juce::Slider position { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Label time, status;
    juce::TextEditor list;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CheckpointCompare)
};

} // namespace spinus::ui
