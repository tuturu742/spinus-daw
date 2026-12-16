#pragma once

#include <juce_core/juce_core.h>

namespace spinus::project
{

/** One project save. Prepare the replacement checkpoints and backups before publishing the journal.
    Until finish(), an interrupted save can be rolled back, including a partially installed checkpoint tree. */
class SaveJournal
{
public:
    explicit SaveJournal (juce::File projectFolder);
    ~SaveJournal();

    juce::Result prepareCheckpoints (const juce::File& source);
    juce::Result protect (const juce::TemporaryFile&);
    juce::Result begin();
    juce::Result finish();
    juce::Result rollback();

    static juce::Result installNew (const juce::File& staged, const juce::File& destination);
    static juce::Result recover (const juce::File& folder);

private:
    juce::File folder, staging, active;
    bool checkpoints = false, published = false;

    JUCE_DECLARE_NON_COPYABLE (SaveJournal)
};

} // namespace spinus::project
