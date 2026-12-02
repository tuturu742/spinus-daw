#include "CheckpointCompare.h"

#include "project/ProjectCompare.h"

namespace spinus::ui
{

namespace
{
constexpr int nowId = 1, firstCheckpointId = 2;
const char* const nowText = "The project as it is now";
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

    list.setMultiLine (true);
    list.setReadOnly (true);
    list.setScrollbarsShown (true);
    list.setCaretVisible (false);
    addAndMakeVisible (list);

    document.addChangeListener (this);
    fill();
}

CheckpointCompare::~CheckpointCompare() { document.removeChangeListener (this); }

void CheckpointCompare::changeListenerCallback (juce::ChangeBroadcaster*) { fill(); }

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
    for (auto [label, box, button] : { std::tuple { &labelA, &boxA, &hearA }, std::tuple { &labelB, &boxB, &hearB } })
    {
        auto row = area.removeFromTop (28);
        label->setBounds (row.removeFromLeft (48));
        button->setBounds (row.removeFromRight (110));
        row.removeFromRight (8);
        box->setBounds (row);
        area.removeFromTop (8);
    }
    list.setBounds (area);
}

} // namespace spinus::ui
