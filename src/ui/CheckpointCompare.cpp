#include "CheckpointCompare.h"

#include "project/ProjectCompare.h"

namespace spinus::ui
{

namespace
{
constexpr int nowId = 1, firstCheckpointId = 2;
const char* const nowText = "The project as it is now";
const char* const listenHint = "Listen plays a checkpoint without opening it. Keys 1 and 2 flip between the two; "
                               "Space stops.";

juce::String asTime (double seconds)
{
    const auto whole = (int)std::floor (juce::jmax (0.0, seconds));
    return juce::String (whole / 60) + ":" + juce::String (whole % 60).paddedLeft ('0', 2);
}
} // namespace

CheckpointCompare::CheckpointCompare (ProjectDocument& d, std::function<void (const project::Checkpoint&)> s)
    : document (d), switchTo (std::move (s))
{
    for (auto* label : { &labelA, &labelB })
        addAndMakeVisible (*label);
    for (auto* box : { &boxA, &boxB })
    {
        addAndMakeVisible (*box);
        box->onChange = [this] { compare(); };
    }
    boxA.setTooltip ("The older version: the list says what changed from it");
    boxB.setTooltip ("The newer version: the list says what changed to get to it");

    hearA.onClick = [this]
    {
        if (const auto c = chosen (boxA); c && switchTo)
            switchTo (*c);
    };
    hearB.onClick = [this]
    {
        if (const auto c = chosen (boxB); c && switchTo)
            switchTo (*c);
    };
    for (auto* button : { &hearA, &hearB })
    {
        addAndMakeVisible (*button);
        button->setTooltip ("Opens this checkpoint in the project, to hear it. Playback carries on where it was.");
    }

    for (int side = 0; side < 2; ++side)
    {
        auto& button = side == 0 ? listenA : listenB;
        addAndMakeVisible (button);
        button.setTooltip ("Plays this checkpoint's sound without opening it (rendered the first time, which "
                           "takes as long as an export). Click the other one's to flip between them.");
        button.onClick = [this, side] { listenTo (side); };
    }
    position.setRange (0.0, 1.0);
    position.setTooltip ("Where in the song the checkpoint plays: drag to jump");
    position.onValueChange = [this]
    {
        if (position.isMouseButtonDown())
            document.getCheckpointAudio().setPositionSeconds (position.getValue());
    };
    addChildComponent (position);
    time.setJustificationType (juce::Justification::centredRight);
    addChildComponent (time);
    status.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (status);
    setWantsKeyboardFocus (true);

    list.setMultiLine (true);
    list.setReadOnly (true);
    list.setScrollbarsShown (true);
    list.setCaretVisible (false);
    addAndMakeVisible (list);

    document.addChangeListener (this);
    document.getCheckpointAudio().addChangeListener (this);
    fill();
}

CheckpointCompare::~CheckpointCompare()
{
    // Closing the window ends the listening (a render carries on: its file is kept for next time).
    document.getCheckpointAudio().stop();
    document.getCheckpointAudio().removeChangeListener (this);
    document.removeChangeListener (this);
}

void CheckpointCompare::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &document)
        fill();
    else
        updateListening();
}

void CheckpointCompare::listenTo (int side)
{
    auto& audio = document.getCheckpointAudio();
    const auto checkpoint = chosen (side == 0 ? boxA : boxB);
    if (! checkpoint)
        return;
    if (const auto playing = audio.getListening(); playing && *playing == *checkpoint)
        audio.stop();
    else if (const auto waiting = audio.getWaiting(); waiting && *waiting == *checkpoint)
        audio.stopWaiting();
    else
        audio.listen (*checkpoint);
    updateListening();
}

bool CheckpointCompare::keyPressed (const juce::KeyPress& key)
{
    if (key.getTextCharacter() == '1' || key.getTextCharacter() == '2')
    {
        // The key always plays its side (a second press doesn't stop: that is Space).
        if (const auto checkpoint = chosen (key.getTextCharacter() == '1' ? boxA : boxB))
            document.getCheckpointAudio().listen (*checkpoint);
        return true;
    }
    if (key == juce::KeyPress::spaceKey &&
        (document.getCheckpointAudio().getListening() || document.getCheckpointAudio().getWaiting()))
    {
        document.getCheckpointAudio().stop();
        return true;
    }
    return false;
}

void CheckpointCompare::timerCallback() { updateListening(); }

void CheckpointCompare::updateListening()
{
    auto& audio = document.getCheckpointAudio();
    const auto listening = audio.getListening(), waiting = audio.getWaiting();
    for (int side = 0; side < 2; ++side)
    {
        auto& button = side == 0 ? listenA : listenB;
        const auto checkpoint = chosen (side == 0 ? boxA : boxB);
        const bool sounds = checkpoint && listening && *listening == *checkpoint;
        const bool waits = checkpoint && waiting && *waiting == *checkpoint;
        button.setEnabled (checkpoint.has_value());
        button.setButtonText (sounds ? "Stop" : waits ? "Wait..." : "Listen");
        button.setToggleState (sounds, juce::dontSendNotification);
    }

    // Where it plays: shown once there is a sound to be somewhere in.
    const auto length = audio.getLengthSeconds();
    if (position.isVisible() != (length > 0.0))
    {
        position.setVisible (length > 0.0);
        time.setVisible (length > 0.0);
        resized();
    }
    if (length > 0.0 && ! position.isMouseButtonDown())
    {
        position.setRange (0.0, length);
        position.setValue (juce::jmin (length, audio.getPositionSeconds()), juce::dontSendNotification);
    }
    time.setText (length > 0.0 ? asTime (audio.getPositionSeconds()) + " / " + asTime (length) : juce::String(),
                  juce::dontSendNotification);
    const auto said = audio.getStatus();
    status.setText (said.isNotEmpty() ? said : juce::String (listenHint), juce::dontSendNotification);

    if (audio.isPlaying() || audio.getRendering())
        startTimerHz (10);
    else
        stopTimer();
}

juce::StringArray CheckpointCompare::getChoices() const
{
    juce::StringArray names;
    for (int i = 0; i < boxA.getNumItems(); ++i)
        names.add (boxA.getItemText (i));
    return names;
}

void CheckpointCompare::fill()
{
    const auto wasA = chosen (boxA), wasB = chosen (boxB);
    const bool hadChoice = boxA.getSelectedId() != 0;
    const bool nowA = boxA.getSelectedId() == nowId, nowB = boxB.getSelectedId() == nowId;
    checkpoints = document.getCheckpoints();

    for (auto* box : { &boxA, &boxB })
    {
        box->clear (juce::dontSendNotification);
        box->addItem (nowText, nowId);
        for (int i = 0; i < (int)checkpoints.size(); ++i)
            box->addItem (checkpoints[(size_t)i].name + "   (" +
                              checkpoints[(size_t)i].created.toString (true, true, false, true) + ")",
                          firstCheckpointId + i);
    }

    auto select = [this] (juce::ComboBox& box, const std::optional<project::Checkpoint>& was, bool now, int fallback)
    {
        int id = fallback;
        if (now)
            id = nowId;
        else if (was)
            for (int i = 0; i < (int)checkpoints.size(); ++i)
                if (checkpoints[(size_t)i] == *was)
                    id = firstCheckpointId + i;
        box.setSelectedId (id, juce::dontSendNotification);
    };

    // To start with: the last two checkpoints, or the only one against the project as it is now.
    const auto n = (int)checkpoints.size();
    const int startA = n >= 2 ? firstCheckpointId + n - 2 : (n == 1 ? firstCheckpointId : nowId);
    const int startB = n >= 2 ? firstCheckpointId + n - 1 : nowId;
    select (boxA, hadChoice ? wasA : std::nullopt, hadChoice && nowA, startA);
    select (boxB, hadChoice ? wasB : std::nullopt, hadChoice && nowB, startB);
    compare();
}

void CheckpointCompare::choose (const juce::String& a, const juce::String& b)
{
    auto idOf = [this] (const juce::String& name)
    {
        for (int i = 0; i < (int)checkpoints.size(); ++i)
            if (checkpoints[(size_t)i].name.equalsIgnoreCase (name))
                return firstCheckpointId + i;
        return nowId;
    };
    boxA.setSelectedId (idOf (a), juce::dontSendNotification);
    boxB.setSelectedId (idOf (b), juce::dontSendNotification);
    compare();
}

std::optional<project::Checkpoint> CheckpointCompare::chosen (const juce::ComboBox& box) const
{
    const auto index = box.getSelectedId() - firstCheckpointId;
    return juce::isPositiveAndBelow (index, (int)checkpoints.size())
               ? std::optional<project::Checkpoint> (checkpoints[(size_t)index])
               : std::nullopt;
}

juce::Result CheckpointCompare::dataOf (const juce::ComboBox& box, project::ProjectData& data) const
{
    if (const auto c = chosen (box))
        return ProjectDocument::loadCheckpoint (*c, data);
    data = document.getSession().captureProjectData();
    return juce::Result::ok();
}

void CheckpointCompare::compare()
{
    hearA.setEnabled (chosen (boxA).has_value());
    hearB.setEnabled (chosen (boxB).has_value());
    updateListening();

    if (boxA.getSelectedId() == boxB.getSelectedId())
    {
        list.setText ("Choose two different versions to compare.", false);
        return;
    }

    project::ProjectData a, b;
    for (auto [box, data] : { std::pair { &boxA, &a }, std::pair { &boxB, &b } })
        if (auto r = dataOf (*box, *data); r.failed())
        {
            list.setText ("Could not read " + box->getText() + ": " + r.getErrorMessage(), false);
            return;
        }

    const auto differences = project::describeDifferences (a, b);
    if (differences.empty())
    {
        list.setText ("These two are the same.", false);
        return;
    }

    // Grouped by where: a heading, then what changed there.
    juce::String text, where;
    for (auto& d : differences)
    {
        if (d.where != where)
        {
            where = d.where;
            text << (text.isEmpty() ? "" : "\n") << where << "\n";
        }
        text << "    " << d.what << "\n";
    }
    list.setText (text, false);
}

void CheckpointCompare::paint (juce::Graphics& g)
{
    g.fillAll (findColour (juce::ResizableWindow::backgroundColourId));
}

void CheckpointCompare::resized()
{
    auto area = getLocalBounds().reduced (12);
    for (auto [label, box, button, listen] :
         { std::tuple { &labelA, &boxA, &hearA, &listenA }, std::tuple { &labelB, &boxB, &hearB, &listenB } })
    {
        auto row = area.removeFromTop (28);
        label->setBounds (row.removeFromLeft (48));
        button->setBounds (row.removeFromRight (110));
        row.removeFromRight (8);
        listen->setBounds (row.removeFromRight (76));
        row.removeFromRight (8);
        box->setBounds (row);
        area.removeFromTop (8);
    }
    if (position.isVisible())
    {
        auto row = area.removeFromTop (22);
        time.setBounds (row.removeFromRight (96));
        position.setBounds (row.withTrimmedLeft (44));
    }
    status.setBounds (area.removeFromTop (22));
    area.removeFromTop (6);
    list.setBounds (area);
}

} // namespace spinus::ui
