#pragma once

#include "ProjectDocument.h"

namespace spinus
{

/** The sound of a project's checkpoints, to hear one against another at once (instant A/B): each checkpoint's
    song rendered once to a file in its folder (`mix.flac`, in the background, as an export does, without
    opening the checkpoint), and two of them played through the sound card outside the song, switched at the
    same place with no reload (engine::MixPlayer).

    Owned by the ProjectDocument (getCheckpointAudio). Message thread only. Sends a change message when
    what it renders, plays or says changes; position and progress are polled. */
class CheckpointAudio final : public juce::ChangeBroadcaster, private juce::Timer, private juce::ChangeListener
{
public:
    explicit CheckpointAudio (ProjectDocument&);
    ~CheckpointAudio() override;

    /** Where a checkpoint's rendering is kept (there or not). */
    static juce::File fileOf (const project::Checkpoint&);
    static bool isRendered (const project::Checkpoint& c) { return fileOf (c).existsAsFile(); }

    //==============================================================================
    using Done = std::function<void (const juce::String& error)>;
    /** Renders the checkpoint's song if it has no rendering yet; `done` hears an error, or nothing when the
        file is there. One render runs at a time; the others wait their turn. */
    void render (const project::Checkpoint&, Done done = {});
    /** The checkpoint being rendered now. */
    std::optional<project::Checkpoint> getRendering() const;
    float getRenderProgress() const;
    bool isWaitingFor (const project::Checkpoint&) const;
    /** Stops the render and forgets those waiting (their `done` hears "cancelled"). */
    void cancelRenders();

    //==============================================================================
    /** Plays the checkpoint's rendering from where the one playing is (or where listening stopped): at once
        when it is rendered, else once it is (what plays meanwhile plays on). Stops the song. */
    void listen (const project::Checkpoint&);
    /** Stops the sound, and no checkpoint waits to play. */
    void stop();
    /** The checkpoint that sounds now. */
    std::optional<project::Checkpoint> getListening() const;
    /** The checkpoint that plays once its rendering is ready. */
    std::optional<project::Checkpoint> getWaiting() const;
    /** It no longer plays when rendered (the render carries on). */
    void stopWaiting();
    bool isPlaying() const { return getListening().has_value(); }

    double getPositionSeconds() const;
    /** Of the checkpoint listened to (0 when none is read yet). */
    double getLengthSeconds() const;
    void setPositionSeconds (double);

    /** What is going on, for the user: "Rendering Mix A: 40%", why a render failed; nothing otherwise. */
    juce::String getStatus() const;

    /** Reads a rendering as the player takes it: stereo, at `rate`. Nothing if it cannot be read. */
    static std::shared_ptr<const juce::AudioBuffer<float>> read (const juce::File&, double rate);

private:
    struct Waiting
    {
        project::Checkpoint checkpoint;
        std::vector<Done> done;
    };

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override; // the document: checkpoints came or went
    void startNextRender();
    void renderFinished (const engine::ExportJob::Result&);
    /** Puts the rendered checkpoint in a slot (the one not playing) and plays it. */
    void playRendered (const project::Checkpoint&);
    engine::MixPlayer& player() const;
    double rate() const;
    void forgetSounds();

    ProjectDocument& document;
    juce::File projectFolder;
    std::vector<Waiting> queue; // the first is rendering
    std::unique_ptr<engine::ExportJob> job;
    juce::File rendering;  // the file the job writes, moved into place when done
    juce::String wanted;   // id of the checkpoint to play once rendered; empty for none
    juce::String sounding; // id of the checkpoint the player plays, while it plays
    juce::String problem;
    std::array<juce::String, engine::MixPlayer::numSlots> slotIds; // which checkpoint each slot holds
    double loadedRate = 0.0;
    bool wasPlaying = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CheckpointAudio)
};

} // namespace spinus
