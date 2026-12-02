#pragma once

#include "session/ProjectDocument.h"

namespace spinus::ui
{

/** Edit > Checkpoints > Compare checkpoints: two of the project's checkpoints (or one and the project as it is
    now) side by side as a list of what differs, and a button for each to switch to it and hear it. */
class CheckpointCompare : public juce::Component, private juce::ChangeListener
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

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override; // the document: checkpoints came or went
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
    juce::TextEditor list;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CheckpointCompare)
};

} // namespace spinus::ui
