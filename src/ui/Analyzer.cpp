#include "Analyzer.h"
#include "session/AnalysisForAgents.h"
#include "AskForName.h"
#include "AnalysisLibraryView.h"
#include "session/DrumKeys.h"
#include "session/InstrumentPresets.h"
#include "session/PartSounds.h"
#include "session/PresetFolders.h"
#include "session/SoundIndex.h"
#include "session/UserRoles.h"
#include "ai/AnalysisJobs.h"
#include "project/AudioImport.h"

#include "Theme.h"
#include "dsp/drums/DrumSynth.h"
#include "commands/CommandRegistry.h"
#include "dsp/sampler/SampleStorage.h"
#include "project/ProjectFiles.h"
#include "session/SongPreparation.h"
#include "session/SongSections.h"
#include "model/Tempo.h"
#include "session/SongTempo.h"
#include "session/StemParts.h"
#include "model/ModelJson.h"
#include "plugins/sandbox/SandboxPluginFormat.h"

#include <algorithm>
#include <set>

namespace spinus::ui
{

namespace
{
juce::File presetCountsFile (ai::AiService* service)
{
    return service != nullptr ? service->getFolder().getChildFile ("instrument-presets.json") : juce::File();
}

/** An installed plugin's file changes when it is updated: what Spinus found then is looked at again. */
juce::String pluginVersionOf (const model::Device& device)
{
    const juce::File file (device.plugin.fileOrIdentifier);
    return juce::File::isAbsolutePath (device.plugin.fileOrIdentifier) && file.exists()
               ? juce::String (file.getLastModificationTime().toMilliseconds())
               : juce::String();
}

juce::String presetVersion (const juce::File& file)
{
    return juce::String (file.getSize()) + ":" + juce::String (file.getLastModificationTime().toMilliseconds());
}

const Theme& themeOf (const juce::Component& c)
{
    static const Theme fallback = Theme::dark();
    auto* lf = dynamic_cast<SpinusLookAndFeel*> (&c.getLookAndFeel());
    return lf != nullptr ? lf->getTheme() : fallback;
}

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items)
        o->setProperty (k, v);
    return juce::var (o);
}

const char* const noteNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

/** What the Analyzer names a stem's channel, audio clip and Playlist track: the stem first, so that it shows
    where names are cut short ("Drums (My Song)" for its notes, "Drums stem (My Song)" for its audio). */
juce::String stemLabel (const juce::String& stem, const juce::String& song)
{
    return stem.substring (0, 1).toUpperCase() + stem.substring (1) + " (" + song + ")";
}

} // namespace

//==============================================================================
/** Builds one undo step from several commands, each tried on a copy of the project first to learn the IDs
    it makes (a new track's ID for its clip, a channel's for its notes). */
class Analyzer::Steps
{
public:
    Steps (const model::Project& project, const juce::String& description)
        : trial (project), transaction (std::make_unique<commands::Transaction> (description))
    {
    }

    /** The command's result (e.g. {"lane": 12}), or void if it cannot be made (getError() then says why;
        nothing is added to the project once one has failed). */
    juce::var add (const juce::String& name, const juce::var& params)
    {
        if (error.isNotEmpty())
            return {};
        auto& registry = commands::CommandRegistry::get();
        juce::String problem;
        auto onCopy = registry.create (name, params, problem);
        auto real = registry.create (name, params, problem);
        if (onCopy == nullptr || real == nullptr)
        {
            error = name + ": " + problem;
            return {};
        }
        auto* command = onCopy.get();
        if (const auto tried = trial.perform (std::move (onCopy)); tried.failed())
        {
            error = name + ": " + tried.getErrorMessage();
            return {};
        }
        transaction->add (std::move (real));
        const auto result = command->getResult();
        return result.isVoid() ? juce::var (true) : result;
    }

    /** Something else went wrong: nothing is added. Returns false. */
    bool fail (const juce::String& why)
    {
        if (error.isEmpty())
            error = why;
        return false;
    }

    /** The first command that could not be made, and why. */
    juce::String getError() const { return error; }

    /** The project as it will be once the steps so far are done. */
    const model::Project& project() const noexcept { return trial.getProject(); }

    juce::Result performOn (commands::CommandHistory& history)
    {
        if (error.isNotEmpty())
            return juce::Result::fail (error);
        return history.perform (std::move (transaction));
    }

private:
    commands::CommandHistory trial;
    std::unique_ptr<commands::Transaction> transaction;
    juce::String error;
};

//==============================================================================
/** Decodes the song to a stereo 32-bit float WAV, off the message thread. */
class Analyzer::Decoder final : public juce::Thread
{
public:
    Decoder (Analyzer& a, juce::File from, juce::File to)
        : juce::Thread ("Spinus analyzer decoder"), analyzer (a), source (std::move (from)),
          destination (std::move (to))
    {
        startThread();
    }

    ~Decoder() override { stopThread (10000); }

    void run() override
    {
        result = decode();
        if (! threadShouldExit())
            analyzer.triggerAsyncUpdate();
    }

    juce::Result decode()
    {
        return prepareSong (source, destination, [this] { return threadShouldExit(); }, progress);
    }

    Analyzer& analyzer;
    juce::File source, destination;
    juce::Result result = juce::Result::ok();
    std::atomic<double> progress { 0.0 };
};

//==============================================================================
Analyzer::Analyzer (Session& s, ai::AiService* a) : Panel ("analyzer", "Analyzer (experimental)"), session (s)
{
    setHelpText ("Analyzer: drop a song here to find its tempo, key and stems");
    intro.setText ("Drop a song here (WAV, FLAC, Ogg, AIFF or MP3), or choose one. Spinus finds its tempo, beats "
                   "and key, and can split it into stems to learn from.",
                   juce::dontSendNotification);
    notice.setText ("The analysis and separation use freely available open-source models made by others, not "
                    "affiliated with Spinus. Analyzing songs is for study and personal use; if you release music made "
                    "from someone else's song, you are responsible for the rights.",
                    juce::dontSendNotification);
    for (auto* l : std::initializer_list<juce::Label*> { &intro, &songText, &status, &tempoText, &keyText, &stemsText,
                                                         &needsText, &notice })
        l->setJustificationType (juce::Justification::centredLeft);
    tempoLabel.setText ("Tempo", juce::dontSendNotification);
    keyLabel.setText ("Key", juce::dontSendNotification);
    stemsLabel.setText ("Stems", juce::dontSendNotification);
    stemCount.addItem ("4 stems", 4);
    stemCount.addItem ("6 stems (with piano and guitar)", 6);
    stemCount.addItem ("Many instruments (up to 53, slow)", manyInstruments);
    stemCount.setTooltip ("4 stems: vocals, drums, bass and the rest. 6 adds piano and guitar. Many instruments "
                          "tells apart up to 53 kinds (lead and backing vocals, synth, strings, flute, accordion...) "
                          "and keeps those it hears; it is a bigger download (1.4 GB) and slower, best on a "
                          "graphics card with 16 GB of memory.");
    stemCount.setSelectedId (4, juce::dontSendNotification);
    timingChoice.addItem ("Follow the band (a tempo change each bar; notes stay with the recording)", 1);
    timingChoice.addItem ("One steady tempo (notes counted on the band's beats; the recording drifts from them)", 2);
    timingChoice.setTextWhenNothingSelected ("Choose: follow the band, or one steady tempo");
    timingChoice.setTooltip ("This song was played without a click, so its tempo wanders. Follow the band: the "
                             "project's tempo changes a little each bar, so the notes land on the right sixteenths "
                             "and stay with the stems added as audio. One steady tempo: the notes keep their place "
                             "in the bar, but the stems added as audio drift from them.");
    timingChoice.onChange = [this]
    { setTiming (timingChoice.getSelectedId() == 1 ? Timing::followBand : Timing::steady); };
    // What the window says it needs to download follows the choice at once.
    stemCount.onChange = [this]
    {
        showNeeds();
        updateButtons();
    };

    chooseButton.onClick = [this]
    {
        chooser = std::make_unique<core::FileDialog> ("Choose a song to analyze", juce::File(), songFilePatterns());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe = juce::Component::SafePointer (this)] (const core::FileDialog& c)
                              {
                                  if (safe != nullptr && c.getResult() != juce::File())
                                      safe->analyze (c.getResult());
                              });
    };
    useTempoButton.onClick = [this] { useTempo(); };
    useKeyButton.onClick = [this] { useKey(); };
    separateButton.onClick = [this] { separate (stemCount.getSelectedId()); };
    addButton.setHelpText ("Add the stems as chosen below: replicated as notes on new channels, or as audio on "
                           "Playlist tracks (one undo step)");
    addButton.onClick = [this] { addChosen(); };
    drumFolderButton.setTooltip ("A folder of drum samples (searched with its subfolders) to suggest from, besides "
                                 "Spinus's Synth Kit");
    drumFolderButton.onClick = [this]
    {
        chooser = std::make_unique<core::FileDialog> ("Choose a folder of drum samples", drumSamplesFolder);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer<Analyzer> (this)] (const core::FileDialog& c)
                              {
                                  if (safe != nullptr && c.getResult().isDirectory())
                                      safe->setDrumSamplesFolder (c.getResult());
                              });
    };
    downloadButton.onClick = [this] { downloadModels(); };
    sourcesButton.setTooltip ("Where each model file comes from and its licence: opens its page");
    sourcesButton.onClick = [this] { showSources(); };
    engineButton.onClick = [this]
    {
        if (onSetUpEngine)
            onSetUpEngine();
    };
    cancelButton.onClick = [this] { cancel(); };
    continueButton.setTooltip ("Use the tempo, key and stems found when this song was analyzed before");
    continueButton.onClick = [this] { continueFromEarlier(); };
    anewButton.setTooltip ("Analyze the song again from the start");
    anewButton.onClick = [this] { analyzeAnew(); };
    libraryButton.setTooltip (
        "The songs Spinus has analyzed (here, with spinus --analyze or for agents), the space they take, "
        "and deleting them");
    libraryButton.onClick = [this] { showLibrary(); };
    fullDataToggle.setTooltip (
        "Lets coding agents connected through MCP read the exact notes and drum hits of the songs "
        "you analyzed, not only their tempo, key, chords, sections and groove");
    fullDataToggle.onClick = [this] { setFullData (fullDataToggle.getToggleState()); };
    styleToggle.setToggleState (true, juce::dontSendNotification);
    styleToggle.setTooltip ("After separating, measure the song's sections, chords per bar, drum groove, loudness and "
                            "each part's range, for coding agents. It is measured on 6 stems: "
                            "with another choice, the song is split into 6 stems as well");
    styleToggle.onClick = [this] { setMeasuresStyle (styleToggle.getToggleState()); };

    for (auto* c : std::initializer_list<juce::Component*> {
             &intro, &songText, &status, &tempoLabel, &tempoText, &keyLabel, &keyText, &stemsLabel, &stemsText, &notice,
             &chooseButton, &useTempoButton, &useKeyButton, &separateButton, &stemCount, &sourcesButton, &libraryButton,
             &fullDataToggle, &styleToggle })
        addAndMakeVisible (c);
    for (auto* c : std::initializer_list<juce::Component*> { &needsText, &downloadButton, &engineButton, &bar,
                                                             &cancelButton, &addButton, &continueButton, &anewButton,
                                                             &timingLabel, &timingChoice })
        addChildComponent (c);
    // The stems' rows scroll: separating into many instruments can give a dozen or more.
    stemRows.addChildComponent (drumFolderButton);
    stemsView.setViewedComponent (&stemRows, false);
    stemsView.setScrollBarsShown (true, false);
    addChildComponent (stemsView);

    setService (a);
    // Instruments installed or downloaded later (a plugin scan, Options > Plugins) join the sound lists.
    session.getDeviceList().addChangeListener (this);
    updateButtons();
}

Analyzer::~Analyzer()
{
    session.getDeviceList().removeChangeListener (this);
    *alive = false;
    engineWatch.stopTimer();
    stemTask = nullptr;
    dynamicsTask = nullptr;
    decoder = nullptr;
    matcher = nullptr;
    previews = nullptr;
    styleAnalyzer.stop();
    styleFolder.deleteRecursively();
    if (service != nullptr && listener != 0)
        service->removeListener (listener);
    if (tempFolder != juce::File())
        tempFolder.deleteRecursively();
}

void Analyzer::setService (ai::AiService* newService)
{
    if (service != nullptr && listener != 0)
        service->removeListener (listener);
    listener = 0;
    service = newService;
    presetCounts.clear();
    // The parsed file is kept while it is read: its object goes with it.
    if (const auto counts = presetCountsFile (service); counts.existsAsFile())
        if (const auto parsed = juce::JSON::parse (counts); auto* found = parsed.getDynamicObject())
            for (const auto& item : found->getProperties())
                presetCounts[item.name.toString()] = (int)item.value;
    if (const auto settings = getSettingsFile(); settings.existsAsFile())
        if (const auto path = juce::JSON::parse (settings)["drumSamples"].toString(); juce::File::isAbsolutePath (path))
            drumSamplesFolder = juce::File (path);
    fullDataToggle.setToggleState (agents::fullDataAllowed (getSettingsFile().getParentDirectory()),
                                   juce::dontSendNotification);
    if (const auto settings = getSettingsFile(); settings.existsAsFile())
        if (const auto parsed = juce::JSON::parse (settings); parsed.hasProperty ("measureStyle"))
            styleToggle.setToggleState ((bool)parsed["measureStyle"], juce::dontSendNotification);
    styleAnalyzer.setService (service);
    styleAnalyzer.setLibrary (getLibrary());
    if (service != nullptr)
        listener = service->addListener (
            [this] (const juce::String& method, const juce::var& params)
            {
                if (method != "ai.v1.job.update" || job.isEmpty() || params["job"].toString() != job)
                    return;
                if (params["kind"].toString() == "progress")
                {
                    const auto total = (double)params["total"];
                    progress = total > 0.0 ? (double)params["done"] / total : -1.0;
                    if (params["step"].toString().isNotEmpty())
                        status.setText (params["step"].toString() + "...", juce::dontSendNotification);
                }
            });
}

juce::File Analyzer::getCacheFolder() const
{
    if (const auto folder = session.getProjectFolder(); folder != juce::File())
        return folder.getChildFile ("cache").getChildFile ("analysis");
    if (tempFolder == juce::File())
        tempFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("spinus-analysis-" + juce::Uuid().toString());
    return tempFolder;
}

//==============================================================================
bool Analyzer::analyze (const juce::File& file)
{
    if (isBusy())
        return false;
    if (! file.existsAsFile())
    {
        songText.setText (file.getFileName(), juce::dontSendNotification);
        status.setText ("Spinus cannot find " + file.getFullPathName() + ".", juce::dontSendNotification);
        return false;
    }
    // Named by the song's contents, so a song analyzed before is not decoded again.
    const auto digest = contentDigest (file);
    // The file of the song opened from the library alone (dropped or chosen as it asked): on with that song.
    const bool sameSong = withoutSong && AnalysisLibrary::keyOf (digest) == AnalysisLibrary::keyOf (songDigest);
    continueWhenPrepared = sameSong;
    withoutSong = false;
    song = file;
    songName = file.getFileName();
    resume = afterEngine = nullptr;
    clapWanted = false;
    countChecked = false;
    timing = Timing::unchosen;
    rhythm.reset();
    key.reset();
    stems.clear();
    transcribed.clear();
    updateNoteChoices();
    tempoText.setText ({}, juce::dontSendNotification);
    keyText.setText ({}, juce::dontSendNotification);
    stemsText.setText ({}, juce::dontSendNotification);
    songText.setText (file.getFileName(), juce::dontSendNotification);

    songDigest = digest;
    prepared = preparedSongFile (getCacheFolder(), file, songDigest);
    stemsModel.clear();
    choosing = false;
    getLibrary().rememberFile (songDigest, file); // where it is now, for Open in Analyzer
    earlier = getLibrary().read (songDigest);
    if (! earlier["rhythm"].isObject() && ! earlier["key"].isObject() && getLibrary().stemModels (songDigest).isEmpty())
        earlier = juce::var();
    setStep (Step::preparing, "Preparing the song...");
    progress = 0.0;
    decoder = std::make_unique<Decoder> (*this, file, prepared);
    return true;
}

void Analyzer::handleAsyncUpdate()
{
    if (decoder == nullptr || step != Step::preparing)
        return;
    const auto result = decoder->result;
    decoder = nullptr;
    const bool thenContinue = std::exchange (continueWhenPrepared, false);
    if (result.failed())
        return fail (result.getErrorMessage());
    if (earlier.isObject() && thenContinue)
    {
        // Opened from Saved analyses: the user asked for that analysis already.
        choosing = true;
        setStep (Step::idle);
        continueFromEarlier();
        return;
    }
    if (earlier.isObject())
    {
        // Analyzed before: continue from it, or anew.
        juce::StringArray what;
        if (earlier["rhythm"].isObject())
            what.add ("tempo");
        if (earlier["key"].isObject())
            what.add ("key");
        for (const auto& model : getLibrary().stemModels (songDigest))
            what.add (model == "htdemucs_6s" ? "6 stems" : model == "mvsep_mega_53" ? "many instruments" : "4 stems");
        choosing = true;
        setStep (Step::idle, "Spinus analyzed this song before (" + what.joinIntoString (", ") +
                                 "). Continue from that, or analyze it anew?");
        return;
    }
    checkReady ([this] { findTempo(); });
}

AnalysisLibrary Analyzer::getLibrary() const
{
    return AnalysisLibrary::inAiFolder (service != nullptr ? service->getFolder() : juce::File());
}

void Analyzer::showLibrary()
{
    AnalysisLibraryView::show (
        getLibrary(), this, SoundIndex::getDefaultFolder(), {},
        [safe = juce::Component::SafePointer<Analyzer> (this)] (const AnalysisLibrary::Entry& entry)
        { return safe != nullptr ? safe->openSaved (entry.key) : juce::Result::fail ("The Analyzer is closed."); });
}

juce::String Analyzer::songTitle() const
{
    return songName.containsChar ('.') ? songName.upToLastOccurrenceOf (".", false, false) : songName;
}

juce::Result Analyzer::openSaved (const juce::String& songKey)
{
    if (isBusy())
        return juce::Result::fail ("The Analyzer is busy with another song: wait for it, or click Cancel there first.");
    const auto library = getLibrary();
    const auto entry = library.read (songKey);
    if (! entry.isObject())
    {
        for (const auto& listed : library.list())
            if (listed.key == AnalysisLibrary::keyOf (songKey) && ! listed.current)
                return juce::Result::fail (listed.name + " was analyzed by another version of Spinus, so it cannot "
                                                         "be opened: drop the song into the Analyzer to analyze it "
                                                         "again.");
        return juce::Result::fail ("This song's analysis is no longer kept.");
    }
    // Its full digest; a key alone names the same entry.
    const auto digest = entry["digest"].toString().isNotEmpty() ? entry["digest"].toString() : songKey;
    const auto name = entry["name"].toString().isNotEmpty() ? entry["name"].toString() : songKey;

    // The song's own file, still where it was: as dropping it and continuing.
    if (const auto file = library.findSongFile (digest); file != juce::File())
    {
        if (! analyze (file))
            return juce::Result::fail ("Spinus cannot open " + file.getFullPathName() + ".");
        continueWhenPrepared = true; // looked at once the song is prepared (handleAsyncUpdate)
        return juce::Result::ok();
    }

    // From the library alone: its kept stems, and what was measured.
    const auto models = library.stemModels (digest);
    if (models.isEmpty())
    {
        const auto path = entry["path"].toString();
        return juce::Result::fail ("There is nothing of " + name + " to open: its stems were deleted, and " +
                                   (path.isNotEmpty() ? "its file is no longer at " + path
                                                      : juce::String ("Spinus does not know where its "
                                                                      "file is")) +
                                   ". Drop the song into the Analyzer: what was measured of it is kept.");
    }
    song = juce::File();
    songName = name;
    songDigest = digest;
    prepared = juce::File();
    withoutSong = true;
    continueWhenPrepared = false;
    resume = afterEngine = nullptr;
    engineWatch.stopTimer();
    clapWanted = false;
    countChecked = false;
    timing = Timing::unchosen;
    rhythm.reset();
    key.reset();
    beatTimes.clear();
    stems.clear();
    stemsModel.clear();
    transcribed.clear();
    updateNoteChoices();
    tempoText.setText ({}, juce::dontSendNotification);
    keyText.setText ({}, juce::dontSendNotification);
    stemsText.setText ({}, juce::dontSendNotification);
    needsText.setText ({}, juce::dontSendNotification);
    songText.setText (name + " (from Saved analyses, without its file)", juce::dontSendNotification);
    earlier = entry;
    choosing = true;
    setStep (Step::idle);
    continueFromEarlier();
    return juce::Result::ok();
}

void Analyzer::finishWithoutSong()
{
    juce::StringArray missing;
    if (! rhythm)
        missing.add ("tempo");
    if (! key)
        missing.add ("key");
    setStep (Step::done,
             "Opened from Saved analyses, without the song's file. Choose what to do with each stem below, then click "
             "Add to the project. " +
                 (missing.isEmpty() ? juce::String()
                                    : "Its " + missing.joinIntoString (" and ") +
                                          (missing.size() > 1 ? " were" : " was") + " not found before. ") +
                 "To split it another way or measure more of it, drop the song's file here or click Choose a song.");
}

bool Analyzer::hasEarlierAnalysis() const { return choosing && earlier.isObject(); }

bool Analyzer::continueFromEarlier()
{
    if (! hasEarlierAnalysis() || isBusy())
        return false;
    choosing = false;
    // Beats kept from before they were mended where the beat finder lost the beat (no "mended" from
    // ai.v1.analyze.tempo) are found again: quick, since the AI service keeps the beat finder's own. Without the
    // song's file they cannot be: the beats as kept.
    const auto* kept = earlier["rhythm"].getDynamicObject();
    const bool current = kept != nullptr && (kept->hasProperty ("mended") || withoutSong);
    if (current)
        applyTempo (earlier["rhythm"]);
    if (earlier["key"].isObject())
        applyKey (earlier["key"]);
    // What is still missing is found as usual (it needs the AI service).
    auto rest = [this, current]
    {
        if (withoutSong) // nothing more can be found without the song itself
            return finishWithoutSong();
        if (! rhythm && beatTimes.empty() && ! current)
            return checkReady ([this] { findTempo(); });
        if (! key)
            return checkReady ([this] { findKey(); });
        if (stems.empty())
            return setStep (Step::done, "Continued from the earlier analysis. Split it into stems to hear and learn "
                                        "its parts.");
        measureStyle ("Continued from the earlier analysis. Choose what to do with each stem below, then click Add "
                      "to the project.");
    };
    // The stems of the separation the Stems box names, or else any kept.
    const auto models = getLibrary().stemModels (songDigest);
    auto model = separationModel (stemCount.getSelectedId());
    if (! models.contains (model) && ! models.isEmpty())
        model = models[0];
    if (! models.contains (model))
        return rest(), true;
    stemCount.setSelectedId (model == "mvsep_mega_53" ? manyInstruments
                             : model == "htdemucs_6s" ? 6
                                                      : 4,
                             juce::dontSendNotification);
    useKeptStems (model, rest);
    return true;
}

bool Analyzer::analyzeAnew()
{
    if (! hasEarlierAnalysis() || isBusy())
        return false;
    choosing = false;
    // The notes found before belong to the stems found before: found again with the new ones.
    getLibrary().update (songDigest, song,
                         [] (juce::DynamicObject& o)
                         {
                             o.removeProperty ("notes");
                             o.removeProperty ("drums");
                         });
    earlier = juce::var();
    setStep (Step::tempo);
    checkReady ([this] { findTempo(); });
    return true;
}

void Analyzer::useKeptStems (const juce::String& model, const std::function<void()>& then)
{
    setStep (Step::separating, "Using the stems kept before...");
    auto restored = std::make_shared<std::map<juce::String, juce::File>>();
    stemTask = std::make_unique<BackgroundTask> (
        "Spinus analyzer stems",
        [library = getLibrary(), digest = songDigest, folder = getCacheFolder().getChildFile ("kept-stems"), model,
         restored] (const std::function<bool()>& stop)
        { return library.restoreStems (digest, model, folder, *restored, stop); },
        [this, restored, model, then] (const juce::Result& result)
        {
            stemTask = nullptr;
            if (result.failed() || restored->empty())
                return fail ("The stems kept before cannot be used: " + result.getErrorMessage());
            stems = *restored;
            showStems (model);
            then();
        });
}

void Analyzer::setMeasuresStyle (bool on)
{
    styleToggle.setToggleState (on, juce::dontSendNotification);
    if (const auto file = getSettingsFile(); file != juce::File())
    {
        // The file keeps the other settings (drumSamples, fullDataThroughMcp).
        auto settings = juce::JSON::parse (file);
        if (! settings.isObject())
            settings = juce::var (new juce::DynamicObject());
        settings.getDynamicObject()->setProperty ("measureStyle", on);
        file.replaceWithText (juce::JSON::toString (settings));
    }
}

void Analyzer::measureStyle (const juce::String& doneText)
{
    const auto library = getLibrary();
    const bool measured = (int)library.read (songDigest)["features"]["version"] == ai::SongAnalyzer::featuresVersion;
    // The style is measured on the song itself: not without its file.
    if (! measuresStyle() || ! library.isAvailable() || songDigest.isEmpty() || measured || withoutSong)
        return setStep (Step::done, doneText);
    setStep (Step::measuring, "Measuring its style...");
    // What could not be measured is said, and the stems are there all the same.
    const auto without = [this, doneText] (const juce::String& why)
    {
        progress = -1.0;
        setStep (Step::done, doneText + " Its style was not measured: " + why);
    };
    ai::SongAnalyzer::Callbacks callbacks;
    callbacks.step = [this] (const juce::String& words, double done)
    {
        progress = done;
        status.setText ("Measuring its style: " + words.substring (0, 1).toLowerCase() + words.substring (1),
                        juce::dontSendNotification);
    };
    callbacks.done = [this, doneText] (const juce::var&, bool)
    {
        progress = -1.0;
        earlier = getLibrary().read (songDigest);
        setStep (Step::done, doneText);
    };
    callbacks.failed = without;
    callbacks.held = [without] (const ai::SongAnalyzer::Needs& needs) { without (needs.text); };
    callbacks.playing = [this] { return session.isPlaying(); };
    styleAnalyzer.setService (service);
    styleAnalyzer.setLibrary (library);
    styleAnalyzer.start (song, songDigest, std::move (callbacks));
}

void Analyzer::showStems (const juce::String& model)
{
    stemsModel = model;
    juce::StringArray names;
    for (const auto& [name, file] : stems)
        names.add (name);
    stemsText.setText (names.joinIntoString (", "), juce::dontSendNotification);
    updateNoteChoices();
}

/** AI on, the analysis engine installed and the models downloaded; otherwise says what is missing. */
void Analyzer::checkReady (const std::function<void()>& then, const juce::StringArray& alsoNeeded)
{
    if (service == nullptr || ! service->isEnabled())
    {
        needsShowModels = false;
        needsText.setText ("The Analyzer uses AI that runs on this computer: turn on AI in Options > AI.",
                           juce::dontSendNotification);
        return fail ("AI is off.");
    }
    setStep (step, "Checking the analysis engine...");
    ai::checkAnalysisEngine (*service, alive,
                             [this, then, alsoNeeded] (const ai::EngineCheck& engine)
                             {
                                 if (engine.error.isNotEmpty())
                                     return fail (engine.error);
                                 if (! engine.installed)
                                 {
                                     needsShowModels = false;
                                     needsText.setText (
                                         "The Analyzer needs the analysis engine (PyTorch) installed first.",
                                         juce::dontSendNotification);
                                     engineButton.setVisible (true);
                                     afterEngine = then;
                                     afterEngineNeeds = alsoNeeded;
                                     engineWatch.startTimer (2000);
                                     return fail ("The analysis engine is not installed.");
                                 }
                                 afterEngine = nullptr;
                                 engineWatch.stopTimer();
                                 beatModel = engine.gpu ? "beat_this_final0" : "beat_this_small0";
                                 readModels (engine.models);
                                 engineButton.setVisible (false);
                                 needsText.setText ({}, juce::dontSendNotification); // AI and engine are fine
                                 showNeeds (alsoNeeded);
                                 if (! missingModels.empty())
                                     return fail ("Model files are missing.");
                                 resume = nullptr; // it is under way
                                 then();
                             });
}

/** Installed since the Analyzer said it was missing: on with what was asked for, without a restart. */
void Analyzer::lookForEngine()
{
    if (afterEngine == nullptr || service == nullptr || ! service->isEnabled())
        return engineWatch.stopTimer();
    if (lookingForEngine || isBusy())
        return;
    lookingForEngine = true;
    ai::checkAnalysisEngine (*service, alive,
                             [this] (const ai::EngineCheck& engine)
                             {
                                 lookingForEngine = false;
                                 if (! engine.installed || afterEngine == nullptr || isBusy())
                                     return;
                                 engineWatch.stopTimer();
                                 const auto then = std::move (afterEngine);
                                 afterEngine = nullptr;
                                 needsText.setText ({}, juce::dontSendNotification);
                                 checkReady (then, afterEngineNeeds);
                             });
}

void Analyzer::readModels (const juce::var& list)
{
    allSources.clear();
    if (auto* models = list["models"].getArray())
        for (auto& m : *models)
            allSources.push_back ({ m["name"].toString(), m["license"].toString(), (juce::int64)m["size"],
                                    m["page"].toString(), (bool)m["downloaded"], m["id"].toString() });
}

juce::String Analyzer::separationModel (int count)
{
    return count == manyInstruments ? juce::String ("mvsep_mega_53")
           : count == 6             ? juce::String ("htdemucs_6s")
                                    : juce::String ("htdemucs");
}

juce::StringArray Analyzer::neededModels() const
{
    juce::StringArray needed;
    if (beatModel.isNotEmpty())
        needed.add (beatModel);
    needed.add ("basic_pitch");
    // Drum hits: without it (an older download), the drum recogniser that needs no download finds them.
    needed.add ("drum_transcriber");
    needed.add (separationModel (stemCount.getSelectedId()));
    // Closest presets and drum samples, and synths tuned from their closest preset, compare sounds by ear (CLAP).
    bool clap = clapWanted;
    for (auto& [name, row] : rows)
        if (const auto* source = row.chosen(); source != nullptr && replicates (name))
        {
            const auto way = row.chosenWay();
            clap = clap || way == Way::closestPreset || (source->startsFromPreset && way == Way::tuned);
        }
    if (clap)
        needed.add ("clap_music");
    return needed;
}

void Analyzer::showNeeds (const juce::StringArray& alsoNeeded)
{
    // Another problem (AI off, no engine) is said until it is solved; while downloading, the list stays.
    if ((needsText.getText().isNotEmpty() && ! needsShowModels) || step == Step::downloading || allSources.empty())
        return;
    auto needed = neededModels();
    needed.addArray (alsoNeeded);
    missingModels.clear();
    missingSources.clear();
    downloadSize = 0;
    juce::StringArray names;
    for (const auto& m : allSources)
        if (needed.contains (m.id) && ! m.downloaded)
        {
            missingModels.push_back (m.id);
            downloadSize += m.size;
            names.add (m.name);
            missingSources.push_back (m);
        }
    const bool wasMissing = needsShowModels && needsText.getText().isNotEmpty();
    needsShowModels = ! missingModels.empty();
    if (missingModels.empty())
    {
        needsText.setText ({}, juce::dontSendNotification);
        downloadButton.setVisible (false);
        // The song was waiting for model files the choice no longer needs: on with it.
        if (wasMissing && ! isBusy())
        {
            status.setText ("The model files needed are there.", juce::dontSendNotification);
            if (song.existsAsFile() && prepared.existsAsFile() && ! rhythm)
            {
                setStep (Step::tempo);
                return checkReady ([this] { findTempo(); });
            }
        }
        updateButtons();
        return;
    }
    const auto megabytes = juce::String (juce::roundToInt ((double)downloadSize / 1e6));
    needsText.setText ("The Analyzer needs " + names.joinIntoString (" and ") + " (downloaded once, " + megabytes +
                           " MB). Sources and licences (at the bottom) says where each comes from.",
                       juce::dontSendNotification);
    downloadButton.setButtonText ("Download (" + megabytes + " MB)");
    downloadButton.setVisible (true);
    updateButtons();
}

void Analyzer::showSources()
{
    // Every model the Analyzer may use, its licence and size; choosing one opens its page to check for yourself.
    auto show = [this]
    {
        juce::PopupMenu menu;
        menu.addSectionHeader ("Open-source models made by others, not by Spinus");
        for (const auto& source : allSources)
            menu.addItem (source.name + "  -  " + source.license + "  -  " +
                              juce::String (juce::roundToInt ((double)source.size / 1e6)) + " MB" +
                              (source.downloaded ? ", downloaded" : "") + "  -  " +
                              source.page.fromFirstOccurrenceOf ("://", false, false),
                          [page = source.page] { juce::URL (page).launchInDefaultBrowser(); });
        if (allSources.empty())
            menu.addItem ("Turn on AI in Options > AI to see the list", false, false, [] {});
        // When a model's server is down or has moved: a link its authors give (Spinus keeps no copies).
        juce::PopupMenu links;
        for (const auto& source : allSources)
            if (! source.downloaded)
                links.addItem (source.name + "...",
                               [this, a = alive, id = source.id, name = source.name]
                               {
                                   if (*a)
                                       askForName ("Paste the link " + name + "'s authors give for it", {},
                                                   [this, a, id] (const juce::String& link)
                                                   {
                                                       if (*a)
                                                           downloadFromLink (id, link);
                                                   });
                               });
        if (links.getNumItems() > 0)
        {
            menu.addSeparator();
            menu.addSubMenu ("Download from another link", links, ! isBusy());
        }
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&sourcesButton));
    };
    if (service == nullptr || ! service->isEnabled())
        return show();
    service->call ("ai.v1.stems.models", {},
                   [this, a = alive, show] (const juce::var& list, const juce::String& error)
                   {
                       if (! *a)
                           return;
                       if (error.isEmpty())
                           readModels (list);
                       show();
                   });
}

void Analyzer::downloadModels()
{
    if (service == nullptr || missingModels.empty() || isBusy())
        return;
    downloadProblems.clear();
    downloadNext();
}

void Analyzer::downloadNext()
{
    const auto next = missingModels.front();
    setStep (Step::downloading, "Downloading...");
    auto onward = [this, next]
    {
        missingModels.erase (missingModels.begin());
        if (! missingModels.empty())
            return downloadNext();
        step = Step::idle;
        // The choices may have changed while downloading: whatever they need now.
        showNeeds();
        if (! downloadProblems.isEmpty())
        {
            resume = nullptr; // asked again once all are there
            return setStep (Step::idle, downloadProblems.joinIntoString (" "));
        }
        if (! missingModels.empty())
            return setStep (Step::idle, "Downloaded. The choices made since need more.");
        if (song.existsAsFile() && prepared.existsAsFile() && ! rhythm)
        {
            setStep (Step::tempo);
            return checkReady ([this] { findTempo(); });
        }
        // On with what was asked for (separating, adding the stems), which needed them.
        if (auto asked = std::move (resume))
        {
            resume = nullptr;
            setStep (Step::done, "Downloaded.");
            return asked();
        }
        setStep (Step::done, "Downloaded.");
    };
    runJob (
        "ai.v1.stems.download", object ({ { "model", next } }), "Downloading",
        [this, next, onward] (const juce::var&)
        {
            for (auto& m : allSources)
                if (m.id == next)
                    m.downloaded = true;
            onward();
        },
        [this, onward] (const juce::String& error)
        {
            // One server down: the others are still downloaded, and this one is said at the end.
            job.clear();
            progress = -1.0;
            downloadProblems.add (error);
            onward();
        });
}

void Analyzer::downloadFromLink (const juce::String& modelId, const juce::String& link)
{
    if (service == nullptr || isBusy())
        return;
    setStep (Step::downloading, "Downloading from that link...");
    runJob ("ai.v1.stems.download", object ({ { "model", modelId }, { "link", link } }), "Downloading",
            [this, modelId] (const juce::var&)
            {
                missingModels.erase (std::remove (missingModels.begin(), missingModels.end(), modelId),
                                     missingModels.end());
                for (auto& m : allSources)
                    if (m.id == modelId)
                        m.downloaded = true;
                step = Step::idle;
                showNeeds();
                if (! missingModels.empty())
                    return setStep (Step::idle, "Downloaded from that link. The choices made need more.");
                if (auto asked = std::move (resume))
                {
                    resume = nullptr;
                    setStep (Step::done, "Downloaded from that link.");
                    return asked();
                }
                setStep (Step::done, "Downloaded from that link.");
            });
}

void Analyzer::runJob (const juce::String& method, const juce::var& params, const juce::String& what,
                       const std::function<void (const juce::var&)>& done,
                       const std::function<void (const juce::String&)>& failed)
{
    progress = 0.0;
    job = "starting";
    updateButtons();
    // Its progress reaches the window through the listener setService() adds.
    ai::runJob (
        *service, method, params, alive,
        [this] (const juce::String& started)
        {
            job = started;
            updateButtons();
        },
        [this, done, failed] (const juce::var& result, const juce::String& error)
        {
            if (error.isNotEmpty())
                return failed ? failed (error) : fail (error);
            job.clear();
            progress = -1.0;
            done (result);
        });
    juce::ignoreUnused (what);
}

void Analyzer::findTempo()
{
    setStep (Step::tempo, "Finding the beat...");
    runJob ("ai.v1.analyze.tempo",
            object ({ { "file", prepared.getFullPathName() }, { "cacheFolder", getCacheFolder().getFullPathName() } }),
            "Finding the beat",
            [this] (const juce::var& result)
            {
                getLibrary().set (songDigest, song, "rhythm", result);
                applyTempo (result);
                findKey();
            });
}

std::vector<songtempo::Section> Analyzer::steadySections() const
{
    return rhythm ? songtempo::sections (beatTimes, rhythm->firstDownbeat, rhythm->beatsPerBar)
                  : std::vector<songtempo::Section>();
}

std::vector<songtempo::Section> Analyzer::getTempoSections() const
{
    if (rhythm && timing == Timing::followBand && playedLive())
        return songtempo::barSections (beatTimes, rhythm->firstDownbeat, rhythm->beatsPerBar);
    return steadySections();
}

double Analyzer::getSongTempo() const
{
    const auto sections = steadySections();
    return sections.empty() ? 0.0 : sections.front().bpm;
}

bool Analyzer::playedLive() const
{
    // The beat finder's own wobble is up to about 0.2 s on songs made to a click.
    return rhythm && songtempo::driftFrom (beatTimes, songtempo::sectionBeats (steadySections(), beatTimes)) > 0.25;
}

std::vector<double> Analyzer::placementBeats() const
{
    if (! rhythm)
        return beatTimes;
    // One steady tempo for a song played live: the notes counted on the band's own beats.
    if (timing == Timing::steady && playedLive())
        return beatTimes;
    return songtempo::sectionBeats (getTempoSections(), beatTimes);
}

void Analyzer::setTiming (Timing chosen)
{
    timing = chosen;
    timingChoice.setSelectedId (chosen == Timing::followBand ? 1
                                : chosen == Timing::steady   ? 2
                                                             : 0,
                                juce::dontSendNotification);
    if (chosen != Timing::unchosen && getLibrary().isAvailable() && songDigest.isNotEmpty())
        getLibrary().set (songDigest, song, "timing", chosen == Timing::followBand ? "follow the band" : "steady");
}

bool Analyzer::addTempoSteps (Steps& steps, bool& changed) const
{
    // The song's first tempo, and a tempo change where each of its other sections starts, in place of the
    // project's own changes (tick 0 is the song's first downbeat).
    const auto sections = getTempoSections();
    changed = false;
    if (sections.empty())
        return true;
    // A copy: each removal changes the project's list.
    const auto existing = steps.project().settings.tempoChanges;
    for (const auto& change : existing)
    {
        if (steps.add ("project.removeTempoChange", object ({ { "at", (juce::int64)change.at } })).isVoid())
            return false;
        changed = true;
    }
    if (std::abs (sections.front().bpm - steps.project().settings.tempoBpm) > 0.005)
    {
        if (steps.add ("project.setTempo", object ({ { "bpm", sections.front().bpm } })).isVoid())
            return false;
        changed = true;
    }
    model::Ticks at = 0;
    for (size_t i = 1; i < sections.size(); ++i)
    {
        at += (model::Ticks)sections[i - 1].beats * model::ticksPerQuarterNote;
        if (steps.add ("project.setTempoChange", object ({ { "at", (juce::int64)at }, { "bpm", sections[i].bpm } }))
                .isVoid())
            return false;
        changed = true;
    }
    return true;
}

void Analyzer::applyTempo (const juce::var& result)
{
    beatTimes.clear();
    if (auto* list = result["beats"].getArray())
        for (auto& b : *list)
            beatTimes.push_back ((double)b);
    if (! result["tempo"].isVoid())
    {
        rhythm = Rhythm { (double)result["tempo"], (double)result["firstDownbeat"],
                          juce::jmax (1, (int)result["beatsPerBar"]) };
        // A song that changes tempo: each tempo from where it starts ("158.0 BPM, then 145.3 from 1:19").
        juce::String text (getSongTempo(), 1);
        text << " BPM";
        const auto sections = steadySections();
        for (size_t i = 1; i < sections.size(); ++i)
        {
            const auto at = (int)std::lround (sections[i].from);
            text << ", then " << juce::String (sections[i].bpm, 1) << " from " << at / 60 << ":"
                 << juce::String (at % 60).paddedLeft ('0', 2);
        }
        tempoText.setText (text + ", " + juce::String (rhythm->beatsPerBar) + " beats per bar" +
                               (playedLive() ? " (played without a click: choose the timing)" : ""),
                           juce::dontSendNotification);
        // The timing kept with the song, from before.
        const auto kept = getLibrary().isAvailable() && songDigest.isNotEmpty()
                              ? getLibrary().read (songDigest)["timing"].toString()
                              : juce::String();
        setTiming (kept == "follow the band" ? Timing::followBand
                   : kept == "steady"        ? Timing::steady
                                             : Timing::unchosen);
    }
    else
        tempoText.setText ("No steady beat found.", juce::dontSendNotification);
    timingLabel.setVisible (playedLive());
    timingChoice.setVisible (playedLive());
    resized();
}

void Analyzer::findKey()
{
    setStep (Step::key, "Finding the key...");
    runJob ("ai.v1.analyze.key", object ({ { "file", prepared.getFullPathName() } }), "Finding the key",
            [this] (const juce::var& result)
            {
                getLibrary().set (songDigest, song, "key", result);
                applyKey (result);
                setStep (Step::done, "Done. Split it into stems to hear and learn its parts.");
            });
}

void Analyzer::applyKey (const juce::var& result)
{
    key = model::Key { (int)result["tonic"], result["scale"].toString() };
    const auto confidence = (double)result["confidence"];
    keyText.setText (result["name"].toString() + (confidence < 0.3 ? juce::String (" (not sure; also maybe ") +
                                                                         result["others"][0]["name"].toString() + ")"
                                                                   : juce::String()),
                     juce::dontSendNotification);
}

juce::String Analyzer::stemDisplayName (const juce::String& stem)
{
    static const std::map<juce::String, juce::String> names {
        { "hh", "hi-hat" },
        { "vocal", "vocals" },
        { "lead-vocal", "lead vocals" },
        { "back-vocal", "backing vocals" },
        { "bowed_strings", "bowed strings" },
        { "keys", "keys" },
    };
    if (const auto found = names.find (stem); found != names.end())
        return found->second;
    return stem.replaceCharacter ('_', ' ').replaceCharacter ('-', ' ');
}

bool Analyzer::separate (int count)
{
    if (isBusy() || (! prepared.existsAsFile() && ! withoutSong) || service == nullptr)
        return false;
    const auto model = separationModel (count);
    stemCount.setSelectedId (count, juce::dontSendNotification); // what the window then says it needs
    if (withoutSong)
    {
        // Opened from the library alone: another separation kept there is used as it is; a new one needs the song.
        if (! getLibrary().findStems (songDigest, model).empty())
        {
            useKeptStems (model, [this] { finishWithoutSong(); });
            return true;
        }
        const auto what =
            count == manyInstruments ? juce::String ("many instruments") : juce::String (count) + " stems";
        setStep (step, "Splitting " + songName + " into " + what +
                           " needs the song's file, which Spinus could not find: drop it here or click Choose a "
                           "song, then Separate. The stems kept before stay as they are.");
        return false;
    }
    resume = [this] { separate (stemCount.getSelectedId()); };
    // Separated with this model before (here, or for an agent): those stems, kept in the library.
    if (earlier.isObject() && ! getLibrary().findStems (songDigest, model).empty())
    {
        useKeptStems (model,
                      [this]
                      {
                          measureStyle ("Separated before. Choose what to do with each stem below, then click "
                                        "Add to the project.");
                      });
        return true;
    }
    setStep (Step::separating, "Separating...");
    checkReady (
        [this, model]
        {
            setStep (Step::separating, "Separating (this takes about a tenth of the song's length on a graphics "
                                       "card, longer on the CPU)...");
            runJob ("ai.v1.stems.separate",
                    object ({ { "file", prepared.getFullPathName() },
                              { "model", model },
                              { "cacheFolder", getCacheFolder().getFullPathName() },
                              { "quiet", session.isPlaying() } }),
                    "Separating",
                    [this, model] (const juce::var& result)
                    {
                        stems.clear();
                        if (auto* o = result["stems"].getDynamicObject())
                            for (auto& property : o->getProperties())
                                stems[property.name.toString()] = juce::File (property.value.toString());
                        showStems (model);
                        const juce::String doneText = "Separated. Choose what to do with each stem below, then "
                                                      "click Add to the project.";
                        // Kept in the library as FLAC, for the next time and for agents: in the background,
                        // or first when the style is measured next (it uses the kept stems).
                        if (getLibrary().isAvailable() && songDigest.isNotEmpty())
                        {
                            earlier = getLibrary().read (songDigest);
                            const bool thenStyle = measuresStyle();
                            stemTask = std::make_unique<BackgroundTask> (
                                "Spinus analyzer stems",
                                [library = getLibrary(), digest = songDigest, model,
                                 kept = stems] (const std::function<bool()>& stop)
                                { return library.keepStems (digest, model, kept, stop); },
                                [this, thenStyle, doneText] (const juce::Result&)
                                {
                                    if (thenStyle && step == Step::measuring)
                                        measureStyle (doneText);
                                });
                            if (thenStyle)
                                return setStep (Step::measuring, "Keeping the stems...");
                        }
                        setStep (Step::done, doneText);
                    });
        },
        juce::StringArray { model });
    return true;
}

void Analyzer::setStemChoice (int count) { stemCount.setSelectedId (count, juce::sendNotificationSync); }

std::vector<Analyzer::Source> Analyzer::makeSources (bool forDrums) const
{
    using Kind = Source::Kind;
    using Origin = plugins::DeviceList::Origin;
    std::vector<Source> sources;
    if (forDrums)
    {
        // The drums' notes are the Drum Machine's pads: its Synth Kit or the closest samples, or the song's hits.
        sources.push_back (
            { "Drum Machine", "drum-machine", Kind::drumMachine, {}, { Way::asIs, Way::closestPreset }, false });
        sources.push_back ({ "Its own hits (Drum Machine)", "own", Kind::own, {}, { Way::asIs }, false });
        // Or a plugin's kit, the hits on its keys (drumkeys::fromMap): each kit the sound index measured on an
        // instrument's keys (a preset, or a sound the user saved), and an instrument the user marked as drums
        // (General MIDI's keys). Only those: any other instrument would play the hits as notes.
        const auto folder = SoundIndex::getDefaultFolder();
        UserRoles marked (folder);
        marked.load();
        std::set<juce::String> seen;
        for (auto origin : { Origin::bundled, Origin::installed })
            for (const auto& entry : session.getDeviceList().getEntries())
            {
                if (entry.origin != origin || ! entry.instrument || ! entry.available)
                    continue;
                const auto library = InstrumentPresets::libraryOf (entry.device);
                if (! seen.insert (library).second)
                    continue;
                auto name = entry.name;
                if (entry.badge.isNotEmpty())
                    name << " (" << entry.badge << ")";
                auto kit = [&] (const juce::String& id, const juce::String& soundName, const juce::var& map)
                {
                    Source source;
                    source.device = entry.device;
                    source.kind = Kind::device;
                    source.key = instrumentKey (entry.device) + (id.isNotEmpty() ? "|" + id : juce::String());
                    source.name = id.isEmpty() ? name : name + ": " + soundName;
                    source.kitSound = id;
                    source.kitName = soundName;
                    source.drumKeys = drumkeys::fromMap (map);
                    return source;
                };
                const auto kits = drumkeys::measuredKits (folder, library);
                for (const auto& k : kits)
                    sources.push_back (kit (k["id"].toString(), k["name"].toString(), k["drumMap"]));
                if (const auto role = marked.get (library); kits.isEmpty() && (role == "drums" || role == "percussion"))
                    sources.push_back (kit ({}, {}, {}));
            }
        std::stable_sort (sources.begin() + 2, sources.end(),
                          [] (const Source& a, const Source& b) { return a.name.compareNatural (b.name) < 0; });
        return sources;
    }
    sources.push_back ({ "Its own phrases (Sampler)", "own", Kind::own, {}, { Way::asIs }, false });
    // Every instrument there is to play notes, each once: Spinus's own synth, the free open-source ones that
    // are downloaded, then the installed plugins (one listed already, e.g. Surge XT installed by the system
    // too, is not listed again).
    std::set<juce::String> names;
    for (auto origin : { Origin::spinus, Origin::bundled, Origin::installed })
        for (const auto& entry : session.getDeviceList().getEntries())
        {
            if (entry.origin != origin || ! entry.instrument || ! entry.available)
                continue;
            Source source;
            source.device = entry.device;
            source.name = entry.name;
            if (origin == Origin::spinus)
            {
                // The Sampler and the Beat Slicer play recordings and the Drum Machine pads: not notes made
                // from a melodic part (its own phrases are the Sampler's choice above).
                if (entry.device.stockType != "spinus.3x-osc")
                    continue;
                source.kind = Kind::threeOsc;
                source.key = entry.device.stockType;
                source.ways = { Way::asIs, Way::tuned };
            }
            else if (origin == Origin::bundled)
            {
                source.key = entry.device.stockType;
                if (entry.device.stockType == "bundled.surge-xt")
                {
                    source.kind = Kind::surge;
                    source.ways = { Way::asIs, Way::closestPreset, Way::tuned };
                    source.startsFromPreset = true;
                }
                else
                {
                    // Odin 2 and OB-Xf have presets and profiles of Spinus's own; any other is tuned by what
                    // its settings are called (whether there are enough is known once it is loaded),
                    // and its presets are looked for when they are asked for.
                    source.ways = { Way::asIs, Way::tuned };
                    if (mayHavePresets (entry.device))
                        source.ways.insert (source.ways.begin() + 1, Way::closestPreset);
                    source.experimental = ! SynthProfile::isTested (entry.device);
                    const auto profile = SynthProfile::find (entry.device);
                    source.startsFromPreset = profile && profile->start == "closestPreset";
                }
            }
            else
            {
                source.key = instrumentKey (entry.device);
                if (entry.badge.isNotEmpty())
                    source.name << " (" << entry.badge << ")";
                // Its presets: offered until Spinus has looked and found none (they are known only once it
                // is loaded).
                source.ways = { Way::asIs, Way::tuned };
                if (mayHavePresets (entry.device))
                    source.ways.insert (source.ways.begin() + 1, Way::closestPreset);
                source.experimental = true;
            }
            if (! names.insert (entry.name.toLowerCase()).second)
                continue;
            sources.push_back (std::move (source));
        }
    // One list in alphabetical order after its own phrases, whoever made the instrument.
    std::stable_sort (sources.begin() + 1, sources.end(),
                      [] (const Source& a, const Source& b) { return a.name.compareNatural (b.name) < 0; });
    return sources;
}

const Analyzer::Source* Analyzer::StemRow::chosen() const
{
    const auto index = source != nullptr ? source->getSelectedId() - 1 : -1;
    return juce::isPositiveAndBelow (index, (int)sources.size()) ? &sources[(size_t)index] : nullptr;
}

Analyzer::Way Analyzer::StemRow::chosenWay() const
{
    const auto* from = chosen();
    if (from == nullptr || way == nullptr)
        return Way::asIs;
    const auto picked = (Way)(way->getSelectedId() - 1);
    return std::find (from->ways.begin(), from->ways.end(), picked) != from->ways.end() ? picked : Way::asIs;
}

namespace
{
juce::String wayName (bool drums, Analyzer::Way way, bool experimental)
{
    using Way = Analyzer::Way;
    if (drums)
        return way == Way::closestPreset ? "Closest drum samples" : "Synth Kit";
    return way == Way::closestPreset ? "Closest preset"
           : way == Way::tuned       ? (experimental ? "Tuned to it (experimental)" : "Tuned to it (slow)")
                                     : "As is (default sound)";
}
} // namespace

void Analyzer::fillSources (const juce::String& stem, StemRow& row, const juce::String& keepKey)
{
    const bool drums = stem == "drums";
    row.sources = makeSources (drums);
    row.source->clear (juce::dontSendNotification);
    int selected = 0, fallback = 0;
    for (size_t i = 0; i < row.sources.size(); ++i)
    {
        const auto& source = row.sources[i];
        row.source->addItem (source.name, (int)i + 1);
        if (source.key == keepKey)
            selected = (int)i + 1;
        // The first time: the Drum Machine for the drums, 3x Osc for the rest.
        if (source.kind == Source::Kind::drumMachine || source.kind == Source::Kind::threeOsc)
            fallback = (int)i + 1;
    }
    row.source->setSelectedId (selected > 0 ? selected : juce::jmax (1, fallback), juce::dontSendNotification);
    fillWays (stem, row);
}

void Analyzer::fillWays (const juce::String& stem, StemRow& row)
{
    // The ways the chosen source supports; the one chosen before when it still can.
    const auto before = row.way->getNumItems() > 0 ? (Way)(row.way->getSelectedId() - 1) : Way::asIs;
    row.way->clear (juce::dontSendNotification);
    const auto* source = row.chosen();
    if (source == nullptr)
        return;
    for (auto way : source->ways)
        row.way->addItem (wayName (stem == "drums", way, source->experimental), 1 + (int)way);
    if (stem != "drums")
    {
        const bool presets =
            std::find (source->ways.begin(), source->ways.end(), Way::closestPreset) != source->ways.end();
        row.way->setTooltip (
            "How it plays them: as it is" +
            juce::String (presets ? "; with the " + source->name + " preset that sounds most like the " +
                                        stemDisplayName (stem) +
                                        (source->kind == Source::Kind::surge || ! source->experimental
                                             ? juce::String()
                                             : " (if it has presets Spinus can choose from)")
                                  : juce::String()) +
            "; or tuned until it sounds like it (about half a minute)" +
            (! presets && source->device.kind == model::Device::Kind::plugin && source->device.plugin.format != "VST"
                 ? ". Spinus found no presets in it it can choose from. If it keeps them as files in "
                   "a folder of its own, add that folder (right-click its channel in the Channel "
                   "Rack > Preset files) to choose the closest one"
                 : "") +
            (source->experimental ? ". Experimental: Spinus has not tried this plugin. Its presets are played and it "
                                    "is tuned inside Spinus, so a plugin that crashes takes Spinus down with it: "
                                    "save first."
                                  : ""));
    }
    const bool canKeep = std::find (source->ways.begin(), source->ways.end(), before) != source->ways.end();
    row.way->setSelectedId (1 + (int)(canKeep ? before : Way::asIs), juce::dontSendNotification);
}

void Analyzer::updateNoteChoices()
{
    for (auto& [name, row] : rows)
        for (auto* box : { row.use.get(), row.source.get(), row.way.get() })
            stemRows.removeChildComponent (box);
    rows.clear();
    clapWanted = false;
    for (auto& [name, file] : stems)
    {
        // What happens to it: the drums and the bass are replicated, the rest added as audio.
        const auto shown = stemDisplayName (name);
        auto& row = rows[name];
        row.use = std::make_unique<juce::ComboBox>();
        row.use->addItem ("Leave out the " + shown, 1 + (int)StemUse::leaveOut);
        row.use->addItem ("Replicate the " + shown, 1 + (int)StemUse::replicate);
        row.use->addItem ("Add the " + shown + " as audio", 1 + (int)StemUse::audio);
        row.use->setSelectedId (1 + (int)(name == "drums" || name == "bass" ? StemUse::replicate : StemUse::audio),
                                juce::dontSendNotification);
        row.use->setTooltip ("Replicate: notes on a new channel, played by the sound chosen beside it. As audio: "
                             "the stem itself on a Playlist track. Or leave it out.");

        // Replicated: what plays its notes, then how.
        row.source = std::make_unique<juce::ComboBox>();
        row.way = std::make_unique<juce::ComboBox>();
        if (name == "drums")
        {
            row.source->setTooltip ("What plays the drums: the Drum Machine, or the song's own hits on its pads");
            row.way->setTooltip ("The Drum Machine's sounds: its Synth Kit, or the samples that sound most like "
                                 "each of the song's drums (from the Synth Kit and your folder)");
        }
        else
        {
            row.source->setTooltip ("What plays the " + shown +
                                    "'s notes: its own phrases in a Sampler, Spinus's 3x Osc, a free "
                                    "open-source synth or one of your own instruments");
        }
        fillSources (name, row, {});
        row.use->onChange = [this]
        {
            clapWanted = false;
            showNeeds();
            updateButtons();
        };
        row.source->onChange = [this, name]
        {
            if (auto found = rows.find (name); found != rows.end())
                fillWays (name, found->second);
            clapWanted = false;
            showNeeds();
            updateButtons();
        };
        row.way->onChange = row.use->onChange;
        for (auto* box : { row.use.get(), row.source.get(), row.way.get() })
            stemRows.addChildComponent (*box);
        row.use->setVisible (true);
    }
    showNeeds();
    updateButtons(); // shows the stems' rows
    resized();
}

void Analyzer::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // The same choices, from the new list (an instrument that is gone: the first choice again).
    for (auto& [name, row] : rows)
    {
        const auto* chosen = row.chosen();
        fillSources (name, row, chosen != nullptr ? chosen->key : juce::String());
    }
    updateButtons();
}

bool Analyzer::replicates (const juce::String& stem) const
{
    const auto found = rows.find (stem);
    return found != rows.end() && found->second.use->getSelectedId() == 1 + (int)StemUse::replicate;
}

Analyzer::Sounds Analyzer::soundFor (const Source& source, Way way)
{
    switch (source.kind)
    {
    case Source::Kind::own:
        return Sounds::song;
    case Source::Kind::drumMachine:
        return way == Way::closestPreset ? Sounds::presets : Sounds::spinus;
    case Source::Kind::threeOsc:
        return way == Way::tuned ? Sounds::tunedThreeOsc : Sounds::spinus;
    case Source::Kind::surge:
        return way == Way::closestPreset ? Sounds::presets
               : way == Way::tuned       ? Sounds::tunedSurge
                                         : Sounds::instrument;
    case Source::Kind::device:
        break;
    }
    return way == Way::tuned           ? Sounds::tunedInstrument
           : way == Way::closestPreset ? Sounds::presets
                                       : Sounds::instrument;
}

std::map<juce::String, Analyzer::StemUse> Analyzer::getChosenUses() const
{
    std::map<juce::String, StemUse> chosen;
    for (auto& [name, row] : rows)
        chosen[name] = (StemUse)(row.use->getSelectedId() - 1);
    return chosen;
}

std::map<juce::String, Analyzer::Sounds> Analyzer::getChosenSounds() const
{
    std::map<juce::String, Sounds> chosen;
    for (auto& [name, row] : rows)
        if (const auto* source = row.chosen())
            chosen[name] = soundFor (*source, row.chosenWay());
    return chosen;
}

std::map<juce::String, model::Device> Analyzer::getChosenInstruments() const
{
    std::map<juce::String, model::Device> chosen;
    for (auto& [name, row] : rows)
        if (const auto* source = row.chosen();
            source != nullptr && (name != "drums" || source->kind == Source::Kind::device))
            if (const auto sound = soundFor (*source, row.chosenWay());
                sound == Sounds::instrument || sound == Sounds::tunedInstrument || sound == Sounds::presets)
                chosen[name] = source->device;
    return chosen;
}

void Analyzer::setChosenUse (const juce::String& stem, StemUse use)
{
    if (auto found = rows.find (stem); found != rows.end())
        found->second.use->setSelectedId (1 + (int)use, juce::sendNotificationSync);
}

juce::StringArray Analyzer::getSoundSources (bool forDrums) const
{
    juce::StringArray names;
    for (auto& source : makeSources (forDrums))
        names.add (source.name);
    return names;
}

std::vector<Analyzer::Way> Analyzer::getWays (const juce::String& stem) const
{
    const auto found = rows.find (stem);
    const auto* source = found != rows.end() ? found->second.chosen() : nullptr;
    return source != nullptr ? source->ways : std::vector<Way> {};
}

juce::String Analyzer::getChosenSource (const juce::String& stem) const
{
    const auto found = rows.find (stem);
    const auto* source = found != rows.end() ? found->second.chosen() : nullptr;
    return source != nullptr ? source->name : juce::String();
}

juce::StringArray Analyzer::getWayNames (const juce::String& stem) const
{
    juce::StringArray names;
    if (const auto found = rows.find (stem); found != rows.end())
        for (int i = 0; i < found->second.way->getNumItems(); ++i)
            names.add (found->second.way->getItemText (i));
    return names;
}

bool Analyzer::setChosenSound (const juce::String& stem, const juce::String& sourceName, Way way)
{
    const auto found = rows.find (stem);
    if (found == rows.end())
        return false;
    auto& row = found->second;
    for (size_t i = 0; i < row.sources.size(); ++i)
        if (row.sources[i].name == sourceName)
        {
            const auto& ways = row.sources[i].ways;
            if (std::find (ways.begin(), ways.end(), way) == ways.end())
                return false;
            row.source->setSelectedId ((int)i + 1, juce::sendNotificationSync);
            row.way->setSelectedId (1 + (int)way, juce::sendNotificationSync);
            return true;
        }
    return false;
}

void Analyzer::cannotAdd (const juce::String& why)
{
    status.setText ("Nothing was added: " + why, juce::dontSendNotification);
}

bool Analyzer::addChosen()
{
    if (isBusy())
        return false;
    if (rows.empty())
    {
        cannotAdd ("separate the song into stems first.");
        return false;
    }
    const auto uses = getChosenUses();
    if (std::none_of (uses.begin(), uses.end(), [] (auto& u) { return u.second != StemUse::leaveOut; }))
    {
        cannotAdd ("every stem is left out.");
        return false;
    }
    if (playedLive() && timing == Timing::unchosen)
    {
        cannotAdd ("this song was played without a click: choose its Timing first (follow the band, or one steady "
                   "tempo).");
        return false;
    }
    if (! addStems (uses, getChosenSounds(), getChosenInstruments()))
        return false;                 // it says why
    resume = [this] { addChosen(); }; // with the window's choices then, when model files are downloaded first
    return true;
}

bool Analyzer::addStems (const std::map<juce::String, StemUse>& usePerStem,
                         const std::map<juce::String, Sounds>& soundPerStem,
                         const std::map<juce::String, model::Device>& instrumentPerStem)
{
    if (isBusy())
        return false;
    juce::StringArray asAudio;
    std::map<juce::String, Sounds> replicated;
    for (auto& [name, use] : usePerStem)
    {
        if (! stems.contains (name))
        {
            cannotAdd ("this song has no " + stemDisplayName (name) + " stem; separate it again.");
            return false;
        }
        if (use == StemUse::audio)
            asAudio.add (name);
        else if (use == StemUse::replicate)
            replicated[name] = soundPerStem.contains (name) ? soundPerStem.at (name) : Sounds::spinus;
    }
    if (replicated.empty())
    {
        if (asAudio.isEmpty())
            cannotAdd ("every stem is left out.");
        return addStemsAsAudio (asAudio);
    }
    // The audio goes in with the notes, once they are made, as one undo step.
    if (! makeNotesWith (replicated, instrumentPerStem))
        return false;
    audioStems = std::move (asAudio);
    resume = [this, usePerStem, soundPerStem, instrumentPerStem]
    { addStems (usePerStem, soundPerStem, instrumentPerStem); };
    return true;
}

bool Analyzer::makeNotes (const juce::StringArray& names, Sounds withSounds)
{
    std::map<juce::String, Sounds> chosen;
    for (auto& name : names)
        chosen[name] = withSounds;
    return makeNotesWith (chosen);
}

Analyzer::Sounds Analyzer::soundOf (const juce::String& stem) const
{
    const auto found = stemSounds.find (stem);
    return found != stemSounds.end() ? found->second : Sounds::spinus;
}

bool Analyzer::makeNotesWith (const std::map<juce::String, Sounds>& soundPerStem,
                              const std::map<juce::String, model::Device>& instrumentPerStem)
{
    juce::StringArray names;
    for (auto& [name, sound] : soundPerStem)
        names.add (name);
    if (isBusy() || names.isEmpty())
        return false;
    if (service == nullptr)
    {
        cannotAdd ("the Analyzer uses AI that runs on this computer: turn on AI in Options > AI.");
        return false;
    }
    for (auto& [name, sound] : soundPerStem)
    {
        if (! stems.contains (name))
        {
            cannotAdd ("this song has no " + stemDisplayName (name) + " stem; separate it again.");
            return false;
        }
        if ((sound == Sounds::instrument || sound == Sounds::tunedInstrument) && ! instrumentPerStem.contains (name))
        {
            cannotAdd ("no instrument is chosen for the " + stemDisplayName (name) + ".");
            return false;
        }
    }
    notesQueue = names;
    audioStems.clear();
    transcribed.clear();
    pieces.clear();
    closest.clear();
    madeChannels.clear();
    dynamics.clear();
    tuned.clear();
    tuneNotes.clear();
    heard.clear();
    updatePresetChoices();
    stemSounds = soundPerStem;
    stemInstruments = instrumentPerStem;
    // The plugin kit the drums play on: the one chosen in their row (an agent chooses there too).
    drumKit.reset();
    if (const auto drums = instrumentPerStem.find ("drums"); drums != instrumentPerStem.end())
    {
        const auto row = rows.find ("drums");
        const auto* chosen = row != rows.end() ? row->second.chosen() : nullptr;
        if (chosen != nullptr && chosen->kind == Source::Kind::device && chosen->device == drums->second)
            drumKit = *chosen;
        else // not in the row: the kit as it is, on General MIDI's keys
            drumKit = Source { instrumentName (drums->second),
                               instrumentKey (drums->second),
                               Source::Kind::device,
                               drums->second,
                               { Way::asIs },
                               false,
                               false,
                               {},
                               {},
                               drumkeys::fromMap ({}) };
    }
    setStep (Step::transcribing, "Listening for notes...");
    drumGroups.clear();
    drumSuggestions.clear();
    // An instrument's presets are measured when a melodic stem plays with its closest preset (or is tuned from
    // it); CLAP is needed for that and for suggesting drum samples.
    std::vector<model::Device> withPresets;
    std::set<juce::String> listed;
    bool clap = false;
    for (auto& name : names)
    {
        if (usesPresets (name))
            if (const auto device = instrumentOf (name); listed.insert (instrumentKey (device)).second)
                withPresets.push_back (device);
        clap = clap || usesClap (name);
    }
    presetSets.clear();
    clapWanted = clap; // what the window says it needs, until a choice changes
    resume = [this, soundPerStem, instrumentPerStem] { makeNotesWith (soundPerStem, instrumentPerStem); };
    if (! withPresets.empty() || clap)
    {
        checkReady (
            [this, withPresets]
            { checkCount ([this, withPresets] { measurePresets (withPresets, 0, [this] { transcribeNext(); }); }); },
            { "clap_music" });
        return true;
    }
    checkReady ([this] { checkCount ([this] { transcribeNext(); }); });
    return true;
}

void Analyzer::checkCount (const std::function<void()>& then)
{
    // Only a fast song in 4 can have been counted twice too fast (owner 2026-11-22: 100 rather than 200).
    if (countChecked || ! rhythm || rhythm->tempo < 140.0 || rhythm->beatsPerBar != 4 || ! stems.contains ("drums") ||
        ! stems["drums"].existsAsFile())
        return then();
    countChecked = true;
    juce::Array<juce::var> beats;
    for (auto b : beatTimes)
        beats.add (b);
    runJob (
        "ai.v1.analyze.count",
        object ({ { "file", stems["drums"].getFullPathName() },
                  { "beats", beats },
                  { "firstDownbeat", rhythm->firstDownbeat },
                  { "beatsPerBar", rhythm->beatsPerBar },
                  { "tempo", rhythm->tempo },
                  { "cacheFolder", getCacheFolder().getFullPathName() } }),
        "Checking the tempo",
        [this, then] (const juce::var& result)
        {
            if ((bool)result["slower"] && result["rhythm"].isObject())
            {
                getLibrary().set (songDigest, song, "rhythm", result["rhythm"]);
                applyTempo (result["rhythm"]);
                tempoText.setText (tempoText.getText() + " (half the beat found: the snare falls once a bar)",
                                   juce::dontSendNotification);
            }
            then();
        },
        [then] (const juce::String&) { then(); }); // the tempo as found
}

bool Analyzer::usesClap (const juce::String& stem) const
{
    // Presets and the drum samples are compared by sound (CLAP); tuning on its own is not.
    const auto sound = soundOf (stem);
    return usesPresets (stem) || (stem == "drums" && (sound == Sounds::presets || sound == Sounds::tunedSurge ||
                                                      sound == Sounds::tunedThreeOsc));
}

bool Analyzer::usesPresets (const juce::String& stem) const
{
    if (stem == "drums")
        return false;
    const auto sound = soundOf (stem);
    if (sound == Sounds::presets || sound == Sounds::tunedSurge)
        return true;
    if (sound != Sounds::tunedInstrument || ! stemInstruments.contains (stem))
        return false;
    const auto profile = SynthProfile::find (stemInstruments.at (stem));
    return profile && profile->start == "closestPreset";
}

model::Device Analyzer::instrumentOf (const juce::String& stem) const
{
    const auto sound = soundOf (stem);
    if (const auto chosen = stemInstruments.find (stem);
        chosen != stemInstruments.end() &&
        (sound == Sounds::instrument || sound == Sounds::tunedInstrument || sound == Sounds::presets))
        return chosen->second;
    model::Device device;
    device.kind = model::Device::Kind::stock;
    device.stockType = sound == Sounds::presets || sound == Sounds::tunedSurge ? "bundled.surge-xt"
                       : sound == Sounds::song                                 ? "spinus.sampler"
                                                                               : "spinus.3x-osc";
    return device;
}

juce::String Analyzer::instrumentKey (const model::Device& device)
{
    return device.kind == model::Device::Kind::stock
               ? device.stockType
               : device.plugin.format + "|" + device.plugin.fileOrIdentifier + "|" + device.plugin.name;
}

std::optional<InstrumentProfiles::Mode> Analyzer::keysOf (const juce::String& stem) const
{
    if (stem == "drums" || soundOf (stem) == Sounds::song)
        return std::nullopt;
    InstrumentProfiles profiles (profilesFolder != juce::File() ? profilesFolder : SoundIndex::getDefaultFolder());
    profiles.load();
    if (const auto profile = profiles.get (InstrumentPresets::libraryOf (instrumentOf (stem)));
        profile && ! profile->modes.empty())
        return profile->modes.front(); // the mode it opens in
    return std::nullopt;
}

juce::String Analyzer::instrumentName (const model::Device& device) const
{
    if (auto profile = SynthProfile::find (device); profile && ! profile->automatic)
        return profile->name;
    for (const auto& entry : session.getDeviceList().getEntries())
        if (entry.device.kind == device.kind && entry.device.stockType == device.stockType &&
            entry.device.plugin == device.plugin)
            return entry.name;
    return device.kind == model::Device::Kind::plugin ? device.plugin.name : device.stockType;
}

bool Analyzer::mayHavePresets (const model::Device& device) const
{
    if (device.kind != model::Device::Kind::plugin)
        return true;
    const auto found = presetCounts.find (instrumentKey (device) + "|" + pluginVersionOf (device));
    if (found == presetCounts.end() || found->second > 1)
        return true;
    // None found then, but a folder of its preset files chosen since (or before): looked for again.
    PresetFolders chosen (SoundIndex::getDefaultFolder());
    chosen.load();
    return device.plugin.format != "VST" && ! chosen.get (InstrumentPresets::libraryOf (device)).isEmpty();
}

void Analyzer::rememberPresets (const model::Device& device, int count)
{
    if (device.kind != model::Device::Kind::plugin)
        return;
    presetCounts[instrumentKey (device) + "|" + pluginVersionOf (device)] = count;
    if (const auto file = presetCountsFile (service); file != juce::File())
    {
        auto* o = new juce::DynamicObject();
        for (auto& [plugin, n] : presetCounts)
            o->setProperty (plugin, n);
        file.replaceWithText (juce::JSON::toString (juce::var (o)));
    }
}

void Analyzer::measureDynamics (const std::function<void()>& then)
{
    dynamics.clear();
    std::map<juce::String, juce::File> files;
    for (const auto& [name, notes] : transcribed)
        if (name != "drums" && ! notes.empty() && stems.contains (name) && stems[name].existsAsFile())
            files[name] = stems[name];
    if (files.empty())
        return then();
    setStep (Step::transcribing, "Listening to how loud each part is and where it sits...");
    auto found = std::make_shared<std::map<juce::String, stemautomation::Curves>>();
    dynamicsTask = std::make_unique<BackgroundTask> (
        "Spinus analyzer dynamics",
        [files, found, beats = placementBeats(), first = rhythm ? rhythm->firstDownbeat : 0.0,
         notes = transcribed] (const std::function<bool()>& stop)
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (const auto& [name, file] : files)
            {
                if (stop())
                    break;
                std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
                if (reader == nullptr || reader->lengthInSamples > std::numeric_limits<int>::max())
                    continue;
                juce::AudioBuffer<float> audio ((int)juce::jlimit (1u, 2u, reader->numChannels),
                                                (int)reader->lengthInSamples);
                reader->read (&audio, 0, audio.getNumSamples(), 0, true, true);
                (*found)[name] = stemautomation::measure (
                    audio, reader->sampleRate, beats, first, 0.0f,
                    // A voice's tone changes with every vowel: no filter.
                    notes.contains (name) && name != "vocals" ? notes.at (name) : std::vector<model::Note>());
            }
            return juce::Result::ok();
        },
        [this, found, then] (const juce::Result&)
        {
            dynamicsTask = nullptr;
            dynamics = std::move (*found);
            then();
        });
}

void Analyzer::transcribeNext()
{
    if (notesQueue.isEmpty())
    {
        clapWanted = false;
        return measureDynamics (
            [this]
            {
                addNotesToProject(); // it says what it added, or why it could not
                setStep (Step::done, status.getText());
            });
    }
    const auto name = notesQueue[0];
    notesQueue.remove (0);
    setStep (Step::transcribing,
             (soundOf (name) == Sounds::song ? "Cutting samples from the " : "Listening for the notes of the ") + name +
                 "...");
    juce::Array<juce::var> beats;
    for (auto b : placementBeats())
        beats.add (b);
    const bool ownSounds = soundOf (name) == Sounds::song;
    const auto* method = ownSounds         ? "ai.v1.samples.make"
                         : name == "drums" ? "ai.v1.transcribe.drums"
                                           : "ai.v1.transcribe.notes";
    auto params = object ({ { "file", stems[name].getFullPathName() },
                            { "drums", name == "drums" },
                            { "bass", name == "bass" },
                            { "beats", beats },
                            { "firstDownbeat", rhythm ? rhythm->firstDownbeat : 0.0 },
                            { "beatsPerBar", rhythm ? rhythm->beatsPerBar : 4 },
                            { "cacheFolder", getCacheFolder().getFullPathName() } });
    // Found before in these stems (the library keeps them by separation): not listened for again.
    const auto notesKey = stemsModel + "/" + name;
    if (! ownSounds && stemsModel.isNotEmpty())
    {
        const auto entry = getLibrary().read (songDigest);
        if (const auto& hits = entry["drums"][juce::Identifier (stemsModel)]; name == "drums" && hits.isArray())
            params.getDynamicObject()->setProperty ("hits", hits);
        if (const auto& known = entry["notes"][juce::Identifier (notesKey)]; name != "drums" && known.isArray())
            params.getDynamicObject()->setProperty ("known", known);
    }
    runJob (method, params, ownSounds ? "Cutting samples" : "Listening for notes",
            [this, name, ownSounds, notesKey] (const juce::var& result)
            {
                if (! ownSounds && stemsModel.isNotEmpty())
                {
                    if (name == "drums" && result["hits"].isArray())
                        getLibrary().setIn (songDigest, song, "drums", stemsModel, result["hits"]);
                    else if (name != "drums" && result["seconds"].isArray())
                        getLibrary().setIn (songDigest, song, "notes", notesKey, result["seconds"]);
                }
                if (auto* list = result["samples"].getArray())
                {
                    auto& cut = pieces[name];
                    for (auto& p : *list)
                        cut.push_back (
                            { (int)(p.hasProperty ("pad") ? p["pad"] : p["key"]), (double)p["start"], (double)p["end"],
                              songTitle() + " - " +
                                  (p.hasProperty ("kind") ? p["kind"].toString().replace ("_", " ")
                                                          : "phrase " + juce::String ((int)cut.size() + 1)) });
                }
                if (auto* groups = result["groups"].getArray())
                    for (auto& g : *groups)
                        drumGroups.push_back ({ (int)g["pad"], g["kind"].toString(), g["name"].toString(),
                                                (int)g["count"], (double)g["start"], (double)g["end"] });
                auto& notes = transcribed[name];
                if (auto* list = result["notes"].getArray())
                    for (auto& n : *list)
                        notes.push_back ({ (model::Ticks)(juce::int64)n["start"],
                                           (model::Ticks)(juce::int64)n["length"],
                                           (int)n["pitch"],
                                           (float)(double)n["velocity"],
                                           0.5f,
                                           0.0f,
                                           0.0f,
                                           {} });
                if (auto* list = result["seconds"].getArray())
                    for (auto& n : *list)
                        heard[name].push_back ({ (int)n["pitch"], (double)n["start"],
                                                 (double)n["end"] - (double)n["start"], (float)(double)n["velocity"] });
                const auto sound = soundOf (name);
                const bool tune =
                    sound == Sounds::tunedSurge || sound == Sounds::tunedThreeOsc || sound == Sounds::tunedInstrument;
                if (name == "drums" && usesClap (name) && ! drumGroups.empty())
                    return measureDrumSamples ([this] { matchDrumGroups (0, [this] { transcribeNext(); }); });
                if (name == "drums" || (! usesPresets (name) && ! tune))
                    return transcribeNext();
                // The closest presets first (to play, or to tune from); an instrument without any plays as it
                // is (measurePresets said so).
                const auto set = presetSets.find (instrumentKey (instrumentOf (name)));
                if (! usesPresets (name) || set == presetSets.end() || set->second.presets.empty())
                    return tune ? tuneSynth (name) : transcribeNext();
                juce::Array<juce::var> only;
                for (const auto& p : set->second.presets)
                    only.add (p.id);
                setStep (Step::transcribing,
                         "Finding the " + set->second.name + " presets closest to the " + name + "...");
                runJob ("ai.v1.presets.match",
                        object ({ { "library", set->second.library },
                                  { "file", stems[name].getFullPathName() },
                                  { "top", 5 },
                                  { "only", only } }),
                        "Finding presets",
                        [this, name, key = set->first, tune] (const juce::var& found)
                        {
                            auto& list = closest[name];
                            if (const auto known = presetSets.find (key); known != presetSets.end())
                                if (auto* presets = found["presets"].getArray())
                                    for (auto& p : *presets)
                                        for (auto& preset : known->second.presets)
                                            if (preset.id == p["id"].toString())
                                                list.push_back (preset);
                            if (tune)
                                return tuneSynth (name);
                            transcribeNext();
                        });
            });
}

juce::File Analyzer::getSettingsFile() const
{
    return service != nullptr ? service->getFolder().getChildFile ("analyzer.json") : juce::File();
}

void Analyzer::setDrumSamplesFolder (const juce::File& folder)
{
    drumSamplesFolder = folder;
    if (const auto file = getSettingsFile(); file != juce::File())
    {
        // The file keeps the other settings (fullDataThroughMcp).
        auto settings = juce::JSON::parse (file);
        if (! settings.isObject())
            settings = juce::var (new juce::DynamicObject());
        settings.getDynamicObject()->setProperty ("drumSamples", folder.getFullPathName());
        file.replaceWithText (juce::JSON::toString (settings));
    }
}

void Analyzer::setFullData (bool on)
{
    const auto aiFolder = getSettingsFile().getParentDirectory();
    if (! on || aiFolder == juce::File())
    {
        agents::setFullDataAllowed (aiFolder, false);
        fullDataToggle.setToggleState (false, juce::dontSendNotification);
        return;
    }
    // Asked first: the notes can copy a song, and they leave this computer.
    fullDataToggle.setToggleState (false, juce::dontSendNotification);
    juce::AlertWindow::showOkCancelBox (
        juce::MessageBoxIconType::WarningIcon, "Provide full data through MCP?",
        "Coding agents connected to Spinus through MCP will be able to read the exact notes and drum hits of every "
        "song you analyzed, not only its tempo, key, chords, sections and groove.\n\n"
        "- Melodies and riffs copied from songs by other people can be protected by copyright. Use the notes to "
        "learn from a song, not to copy it into your own.\n"
        "- What an agent reads is sent to the company that runs it (its AI provider), like everything else the "
        "agent sees.\n\n"
        "You can turn this off again at any time.",
        "Allow", "Cancel", this,
        juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer (this), aiFolder] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;
                agents::setFullDataAllowed (aiFolder, true);
                safe->fullDataToggle.setToggleState (true, juce::dontSendNotification);
            }));
}

void Analyzer::measureDrumSamples (const std::function<void()>& then)
{
    // The candidates: Spinus's Synth Kit (written as files once) and the drum samples folder's short sounds.
    drumCandidates.clear();
    const auto kit = service->getFolder().getChildFile ("drum-samples/Synth Kit");
    for (auto& drum : dsp::makeSynthKit (48000.0))
    {
        const auto file = kit.getChildFile (drum.name + ".wav");
        if (! file.existsAsFile())
        {
            kit.createDirectory();
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
            if (auto writer = juce::WavAudioFormat().createWriterFor (
                    stream,
                    juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (
                        24)))
                writer->writeFromAudioSampleBuffer (drum.audio, 0, drum.audio.getNumSamples());
        }
        drumCandidates[file.getFullPathName()] = file;
    }
    if (drumSamplesFolder.isDirectory())
    {
        int looked = 0;
        for (const auto& entry : juce::RangedDirectoryIterator (
                 drumSamplesFolder, true, "*.wav;*.flac;*.aif;*.aiff;*.ogg", juce::File::findFiles))
        {
            if (++looked > 5000)
                break;
            std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (entry.getFile()));
            if (reader != nullptr && reader->sampleRate > 0.0 &&
                (double)reader->lengthInSamples / reader->sampleRate <= 3.0)
                drumCandidates[entry.getFile().getFullPathName()] = entry.getFile();
        }
    }
    juce::Array<juce::var> list;
    for (auto& [id, file] : drumCandidates)
        list.add (object ({ { "id", id }, { "version", presetVersion (file) } }));
    setStep (Step::transcribing, "Checking which drum samples are measured...");
    service->call ("ai.v1.presets.missing", object ({ { "library", "drum-samples" }, { "presets", list } }),
                   [this, a = alive, then] (const juce::var& result, const juce::String& error)
                   {
                       if (! *a)
                           return;
                       if (error.isNotEmpty())
                           return fail (error);
                       std::vector<juce::String> missing;
                       if (auto* ids = result["missing"].getArray())
                           for (auto& id : *ids)
                               missing.push_back (id.toString());
                       addSounds (std::move (missing), 0, then);
                   });
}

void Analyzer::addSounds (std::vector<juce::String> missing, size_t from, const std::function<void()>& then)
{
    if (from >= missing.size() || step != Step::transcribing)
    {
        if (step == Step::transcribing)
            then();
        return;
    }
    constexpr size_t batch = 64;
    juce::Array<juce::var> sent;
    const auto end = juce::jmin (missing.size(), from + batch);
    for (auto i = from; i < end; ++i)
        sent.add (object (
            { { "id", missing[i] }, { "version", presetVersion (juce::File (missing[i])) }, { "file", missing[i] } }));
    setStep (Step::transcribing, "Listening to the drum samples, once: " + juce::String ((int)from) + " of " +
                                     juce::String ((int)missing.size()) + "...");
    runJob (
        "ai.v1.presets.add",
        object ({ { "library", "drum-samples" }, { "previews", sent }, { "oneShot", true }, { "keepFiles", true } }),
        "Measuring drum samples", [this, missing, end, then] (const juce::var&) { addSounds (missing, end, then); });
}

void Analyzer::matchDrumGroups (size_t index, const std::function<void()>& then)
{
    if (index >= drumGroups.size())
        return then();
    const auto group = drumGroups[index];
    setStep (Step::transcribing, "Finding drum samples like the song's " + group.name + "...");
    juce::Array<juce::var> only;
    for (auto& [id, file] : drumCandidates)
        only.add (id);
    runJob ("ai.v1.presets.match",
            object ({ { "library", "drum-samples" },
                      { "file", stems["drums"].getFullPathName() },
                      { "start", group.start },
                      { "end", group.end },
                      { "top", 5 },
                      { "only", only } }),
            "Finding drum samples",
            [this, index, group, then] (const juce::var& found)
            {
                auto& list = drumSuggestions[group.pad];
                if (auto* matches = found["presets"].getArray())
                    for (auto& m : *matches)
                        list.push_back (juce::File (m["id"].toString()));
                matchDrumGroups (index + 1, then);
            });
}

bool Analyzer::useDrumSuggestion (int pad, int index)
{
    const auto found = drumSuggestions.find (pad);
    if (found == drumSuggestions.end() || madeChannels["drums"].empty() ||
        ! juce::isPositiveAndBelow (index, (int)found->second.size()))
        return false;
    return loadDrumPadFile (session, madeChannels["drums"].front(), pad, found->second[(size_t)index]).wasOk();
}

void Analyzer::tuneSynth (const juce::String& name)
{
    // Which synth: Surge XT, 3x Osc, or the instrument chosen for the stem; with its profile, or one made
    // from its settings' names.
    const auto sound = soundOf (name);
    if (sound == Sounds::tunedInstrument && ! stemInstruments.contains (name))
        return transcribeNext();
    const auto device = instrumentOf (name);
    auto profile = SynthProfile::find (device);
    auto excerpt = chooseExcerpt (heard[name]);
    if (const auto keys = keysOf (name)) // played on the keys that sound the stem's notes, as they will be added
        for (auto& n : excerpt.notes)
            n.note = keys->keyToSound (n.note);
    if ((! profile && sound != Sounds::tunedInstrument) || excerpt.notes.empty())
        return transcribeNext(); // nothing to tune to: the synth plays as it is
    const auto target = readExcerpt (stems[name], excerpt.start, excerpt.length);
    const auto synth = profile ? profile->name : instrumentName (device);
    matcher = std::make_unique<SynthMatcher> (session, device, profile);
    if (matcher->getProblem().isNotEmpty())
    {
        matcher = nullptr;
        if (sound != Sounds::tunedInstrument)
            return fail (synth + " is not installed.");
        tuneNotes.add (synth + " could not be loaded to tune it; it plays its own sound.");
        return transcribeNext();
    }
    if (matcher->getNumSettings() < SynthProfile::fewestSettings)
    {
        // Too few settings Spinus can tune: it plays as it is.
        matcher = nullptr;
        tuneNotes.add (synth + " has no settings Spinus can tune; it plays its own sound.");
        return transcribeNext();
    }
    if (matcher->getProfile().start == "closestPreset" && ! closest[name].empty())
        matcher->loadPreset (closest[name].front());
    const auto tries = tryLimit > 0 ? tryLimit : matcher->getProfile().getTries();
    setStep (Step::transcribing, "Tuning " + synth + " to the " + name + "...");
    progress = 0.0;
    matcher->start (
        target, excerpt.notes, tries,
        [this, a = alive, name, synth, tries] (int done, double)
        {
            if (! *a)
                return;
            progress = (double)done / (double)tries;
            status.setText ("Tuning " + synth + " to the " + name + ": " + juce::String (done) + " of " +
                                juce::String (tries) + " tries...",
                            juce::dontSendNotification);
        },
        [this, a = alive, name]
        {
            if (! *a)
                return;
            tuned[name] = matcher->getResult();
            // The matcher is done; let it go once this call has returned.
            juce::MessageManager::callAsync (
                [this, a]
                {
                    if (! *a)
                        return;
                    matcher = nullptr;
                    progress = -1.0;
                    if (step == Step::transcribing)
                        transcribeNext();
                });
        });
}

void Analyzer::measurePresets (std::vector<model::Device> instruments, size_t index, const std::function<void()>& then)
{
    if (index >= instruments.size() || step != Step::transcribing)
    {
        previews = nullptr;
        if (step == Step::transcribing)
            then();
        return;
    }
    // Every preset is measured once (kept by the AI service); afterwards only new or changed ones.
    const auto& device = instruments[index];
    const auto instrument = instrumentKey (device);
    const auto name = instrumentName (device);
    const bool surge = device.kind == model::Device::Kind::stock && device.stockType == "bundled.surge-xt";
    const auto next = [this, instruments, index, then] { measurePresets (instruments, index + 1, then); };
    // Said with the result when a stem was to play with one of its presets (a stem tuned from its closest
    // preset just starts from its default sound).
    const auto playsAsIs = [this, &instrument] (const juce::String& why)
    {
        for (auto& [stem, sound] : stemSounds)
            if (sound == Sounds::presets && stem != "drums" && instrumentKey (instrumentOf (stem)) == instrument)
            {
                if (! tuneNotes.contains (why))
                    tuneNotes.add (why);
                return;
            }
    };
    setStep (Step::transcribing, "Looking for " + name + "'s presets...");
    previews = std::make_unique<PresetPreviews> (session, device);
    auto* instance = previews->getInstance();
    if (instance == nullptr)
    {
        previews = nullptr;
        if (surge)
        {
            needsText.setText ("Closest presets need Surge XT: download it in Options > Plugins.",
                               juce::dontSendNotification);
            return fail ("Surge XT is not installed.");
        }
        playsAsIs (name + " could not be loaded to choose a preset; it plays its own sound.");
        return next();
    }
    auto& set = presetSets[instrument];
    set.name = name;
    set.library = InstrumentPresets::libraryOf (device);
    set.presets = InstrumentPresets::find (*instance, device);
    // Remembered only for the plugin itself: one run separately shows no programs.
    if (instance->getPluginDescription().pluginFormatName != plugins::sandbox::SandboxPluginFormat::formatName)
        rememberPresets (device, (int)set.presets.size());
    if (presetLimit >= 0 && (int)set.presets.size() > presetLimit)
        set.presets.resize ((size_t)presetLimit);
    if (set.presets.empty())
    {
        previews = nullptr;
        // OB-Xf downloaded before its patches came with it.
        playsAsIs (device.kind == model::Device::Kind::stock && device.stockType == "bundled.ob-xf"
                       ? "OB-Xf's factory patches are missing (remove OB-Xf in Options > Plugins and download it "
                         "again to get them); it plays its own sound."
                       : name + " has no presets Spinus can choose from; it plays its own sound." +
                             juce::String (device.kind == model::Device::Kind::plugin && device.plugin.format != "VST"
                                               ? " If it keeps them as files in a folder of its own, add that "
                                                 "folder: right-click its channel in the Channel Rack > Preset "
                                                 "files."
                                               : ""));
        return next();
    }

    juce::Array<juce::var> list;
    for (auto& p : set.presets)
        list.add (object ({ { "id", p.id }, { "version", p.version } }));
    setStep (Step::transcribing, "Checking which " + name + " presets are measured...");
    service->call ("ai.v1.presets.missing", object ({ { "library", set.library }, { "presets", list } }),
                   [this, a = alive, instrument, next] (const juce::var& result, const juce::String& error)
                   {
                       if (! *a)
                           return;
                       if (error.isNotEmpty())
                           return fail (error);
                       std::vector<juce::String> missing;
                       if (auto* ids = result["missing"].getArray())
                           for (auto& id : *ids)
                               missing.push_back (id.toString());
                       measureBatch (instrument, std::move (missing), 0, next);
                   });
}

void Analyzer::measureBatch (const juce::String& instrument, std::vector<juce::String> missing, size_t from,
                             const std::function<void()>& then)
{
    const auto set = presetSets.find (instrument);
    if (from >= missing.size() || step != Step::transcribing || set == presetSets.end() || previews == nullptr)
    {
        if (step == Step::transcribing)
            then();
        return;
    }
    // Spinus records a batch, then the AI service measures it (and deletes the recordings).
    constexpr size_t batch = 48;
    const auto folder = getCacheFolder().getChildFile ("preset-previews");
    std::map<juce::String, const InstrumentPreset*> byId;
    for (const auto& p : set->second.presets)
        byId[p.id] = &p;
    std::vector<PresetPreviews::Item> items;
    juce::Array<juce::var> sent;
    auto end = from;
    for (; end < missing.size() && items.size() < batch; ++end)
    {
        const auto found = byId.find (missing[end]);
        if (found == byId.end())
            continue;
        const auto output = folder.getChildFile (juce::String ((int)end) + ".wav");
        items.push_back ({ *found->second, output });
        sent.add (object (
            { { "id", missing[end] }, { "version", found->second->version }, { "file", output.getFullPathName() } }));
    }
    const auto total = (int)missing.size();
    setStep (Step::transcribing, "Listening to " + set->second.name + "'s presets, once: " + juce::String ((int)from) +
                                     " of " + juce::String (total) + "...");
    progress = (double)from / (double)total;
    previews->render (std::move (items), {},
                      [this, a = alive, instrument, library = set->second.library, missing, end, sent,
                       then] (const juce::Result& rendered)
                      {
                          if (! *a)
                              return;
                          if (rendered.failed())
                              return fail (rendered.getErrorMessage());
                          runJob ("ai.v1.presets.add", object ({ { "library", library }, { "previews", sent } }),
                                  "Measuring presets", [this, instrument, missing, end, then] (const juce::var&)
                                  { measureBatch (instrument, missing, end, then); });
                      });
}

bool Analyzer::useClosestPreset (const juce::String& stem, int index)
{
    if (! closest.contains (stem) || madeChannels[stem].empty() ||
        ! juce::isPositiveAndBelow (index, (int)closest[stem].size()))
        return false;
    auto result = juce::Result::ok();
    for (const auto channel : madeChannels[stem])
        if (result.wasOk())
            result = loadInstrumentPreset (session, channel, closest[stem][(size_t)index]);
    return result.wasOk();
}

void Analyzer::updatePresetChoices()
{
    for (auto& [name, box] : presetChoices)
        stemRows.removeChildComponent (box.get());
    presetChoices.clear();
    for (auto& [name, presets] : closest)
    {
        if (presets.empty())
            continue;
        auto box = std::make_unique<juce::ComboBox>();
        for (size_t i = 0; i < presets.size(); ++i)
            box->addItem (stemDisplayName (name) + ": " + presets[i].name +
                              (presets[i].category.isNotEmpty() ? " (" + presets[i].category + ")" : juce::String()),
                          (int)i + 1);
        box->setSelectedId (1, juce::dontSendNotification);
        const auto set = presetSets.find (instrumentKey (instrumentOf (name)));
        box->setTooltip ("The " + (set != presetSets.end() ? set->second.name : juce::String ("instrument's")) +
                         " presets that sound most like the " + stemDisplayName (name) + ", closest first");
        box->onChange = [this, n = name, b = box.get()] { useClosestPreset (n, b->getSelectedId() - 1); };
        stemRows.addAndMakeVisible (*box);
        presetChoices[name] = std::move (box);
    }
    for (auto& group : drumGroups)
    {
        const auto found = drumSuggestions.find (group.pad);
        if (found == drumSuggestions.end() || found->second.empty())
            continue;
        auto box = std::make_unique<juce::ComboBox>();
        for (size_t i = 0; i < found->second.size(); ++i)
        {
            const auto& file = found->second[i];
            box->addItem ("drums, " + group.name + ": " + file.getFileNameWithoutExtension() + " (" +
                              file.getParentDirectory().getFileName() + ")",
                          (int)i + 1);
        }
        box->setSelectedId (1, juce::dontSendNotification);
        box->setTooltip ("The drum samples that sound most like the song's " + group.name + ", closest first");
        box->onChange = [this, pad = group.pad, b = box.get()] { useDrumSuggestion (pad, b->getSelectedId() - 1); };
        stemRows.addAndMakeVisible (*box);
        presetChoices["drums " + juce::String (group.pad)] = std::move (box);
    }
    resized();
}

bool Analyzer::addNotesToProject()
{
    const auto title = songTitle();
    const auto barLength = session.getProject().settings.timeSignature.barTicks();
    model::Ticks end = barLength;
    for (auto& [name, notes] : transcribed)
        for (auto& n : notes)
            end = juce::jmax (end, n.start + n.length);
    const auto length = (end + barLength - 1) / barLength * barLength;

    Steps steps (session.getProject(), audioStems.isEmpty() ? "Notes from " + title : "Stems of " + title);
    // Nothing goes in when one step cannot be made; the status line says which and why.
    const auto failed = [this, &steps]
    {
        audioStems.clear();
        cannotAdd (steps.getError().isNotEmpty() ? steps.getError() : juce::String ("a stem's file is missing."));
        return false;
    };
    // The notes follow the song's beats: the project takes the song's tempo (and its tempo changes, for a song
    // whose tempo changes), so they and the stems played as audio line up throughout (one undo step with the rest).
    bool tempoSet = false;
    if (! addTempoSteps (steps, tempoSet))
        return failed();
    const auto tempo = steps.project().settings.tempoBpm;
    const auto tempoChanges = steps.project().settings.tempoChanges.size();
    int audioCount = 0;
    if (! addAudioSteps (steps, audioStems, audioCount))
        return failed();
    audioStems.clear();
    // The song's sections (markers on the ruler) and each stem's notes as patterns by section: loops placed
    // again, fills of their own, a section that comes back reusing its patterns (songsections).
    const auto sections = songsections::find (transcribed, barLength, (int)(length / barLength));
    const auto markers = songsections::markerNames (sections);
    for (size_t i = 0; i < sections.size(); ++i)
    {
        const auto at = (model::Ticks)sections[i].firstBar * barLength;
        const auto& existing = session.getProject().playlist.markers;
        if (std::none_of (existing.begin(), existing.end(), [&] (const model::Marker& m) { return m.at == at; }) &&
            steps.add ("marker.add", object ({ { "at", (juce::int64)at }, { "name", markers[(int)i] } })).isVoid())
            return failed();
    }
    int count = 0, patternCount = 0, channelCount = 0, curveCount = 0, filterCount = 0;
    // The stem's fades, swells and moves (stemautomation): volume and pan curves for its channel, each on a lane of
    // its own, or a fixed pan when it stays in one place; where its tone opens and closes, a Filter on its mixer
    // insert with a cutoff curve.
    const auto addDynamics =
        [&] (const juce::String& name, const juce::var& channel, const juce::var& insert, const juce::String& label)
    {
        const auto found = dynamics.find (name);
        if (found == dynamics.end())
            return true;
        const auto& curves = found->second;
        if (curves.steadyPan.has_value() &&
            steps.add ("channel.set", object ({ { "channel", channel }, { "pan", (double)*curves.steadyPan } }))
                .isVoid())
            return false;
        juce::var filter; // the Filter added for the cutoff curve
        for (const auto& [kind, points, what] : { std::tuple { "channelVolume", &curves.volume, " volume" },
                                                  std::tuple { "channelPan", &curves.pan, " pan" },
                                                  std::tuple { "deviceParameter", &curves.cutoff, " filter" } })
        {
            juce::Array<juce::var> list;
            for (const auto& p : *points)
                if (p.time < length)
                    list.add (object ({ { "time", (juce::int64)p.time }, { "value", (double)p.value } }));
            if (list.size() < 2)
                continue;
            auto target = object ({ { "kind", kind }, { "channel", channel } });
            if (points == &curves.cutoff)
            {
                if (insert.isVoid())
                    continue;
                filter = steps.add ("insert.addEffect",
                                    object ({ { "insert", insert },
                                              { "device", object ({ { "kind", "stock" },
                                                                    { "stockType", "spinus.filter" } }) } }))["device"];
                if (filter.isVoid())
                    return false;
                target = object ({ { "kind", kind }, { "device", filter }, { "parameterId", "cutoff" } });
            }
            const auto lane = label.upToFirstOccurrenceOf (" (", false, false) + what +
                              label.fromFirstOccurrenceOf (" (", true, false);
            if (steps
                    .add ("clip.addAutomation", object ({ { "laneName", lane },
                                                          { "start", 0 },
                                                          { "length", (juce::int64)length },
                                                          { "target", target },
                                                          { "points", list } }))
                    .isVoid())
                return false;
            ++(points == &curves.cutoff ? filterCount : curveCount);
        }
        return true;
    };
    std::map<juce::String, std::vector<model::ChannelId>> channels;
    juce::StringArray splitStems; // "the guitar into rhythm and lead"
    for (const auto& [name, found] : transcribed)
    {
        auto notes = found; // as heard, kept for adding again
        // Drums play on a Drum Machine (its pads match the hits) or a plugin's kit; the rest on 3x Osc (tuned or
        // not), on a Sampler with the stem's phrases, or on Surge XT with the closest preset (tuned or not).
        // Or on the instrument chosen for it (with its closest preset, tuned or not).
        const auto sound = soundOf (name);
        const auto chosen = stemInstruments.find (name);
        const auto device =
            name == "drums" && drumKit ? model::deviceToJson (drumKit->device)
            : name == "drums"          ? object ({ { "kind", "stock" }, { "stockType", "spinus.drum-machine" } })
            : (sound == Sounds::instrument || sound == Sounds::tunedInstrument || sound == Sounds::presets) &&
                    chosen != stemInstruments.end()
                ? model::deviceToJson (chosen->second)
                : object ({ { "kind", "stock" }, { "stockType", instrumentOf (name).stockType } });
        // On a plugin's kit, each hit moves from its Drum Machine pad to the key the kit plays that drum on.
        if (name == "drums" && drumKit)
        {
            std::map<int, juce::String> second; // the pads of a drum's second sound
            for (const auto& group : drumGroups)
                second[group.pad] = group.kind;
            for (auto& n : notes)
                if (const auto kitKey = drumKit->drumKeys.find (drumkeys::drumOfPad (n.pitch, second));
                    kitKey != drumKit->drumKeys.end())
                    n.pitch = kitKey->second;
        }
        // On an instrument whose keys Spinus has learned, each note goes on the key that sounds it: an octave up on
        // a bass that sounds an octave below its keys, and never on a key that switches how it plays or does
        // something else (moved by octaves onto one that plays).
        if (const auto keys = keysOf (name))
            for (auto& n : notes)
                n.pitch = keys->keyToSound (n.pitch);
        // A stem that holds several parts (two guitars) gets a channel and a track per part, on the same sound.
        const auto parts = stemparts::splits (name)
                               ? stemparts::split (notes, sections, barLength)
                               : std::vector<stemparts::Part> { { stemparts::Role::rhythm, notes } };
        if (parts.size() > 1)
        {
            juce::StringArray roles;
            for (const auto& part : parts)
                roles.add (stemparts::nameOf (part.role).toLowerCase());
            splitStems.add ("the " + stemDisplayName (name) + " into " +
                            roles.joinIntoString (", ", 0, roles.size() - 1) + " and " + roles[roles.size() - 1]);
        }
        for (const auto& part : parts)
        {
            const auto label =
                stemLabel (parts.size() > 1 ? name + " " + stemparts::nameOf (part.role).toLowerCase() : name, title);
            const auto added = steps.add ("channel.add", object ({ { "name", label }, { "instrument", device } }));
            const auto& channel = added["channel"];
            if (channel.isVoid())
                return failed();
            channels[name].push_back (model::ChannelId { (uint32_t)(int)channel });
            const auto lane = steps.add ("lane.add", object ({ { "name", label } }))["lane"];
            if (lane.isVoid())
                return failed();
            const auto split = songsections::split (part.notes, sections, barLength);
            std::vector<juce::var> patterns;
            for (const auto& piece : split.pieces)
            {
                const auto pattern = steps.add (
                    "pattern.add",
                    object ({ { "name", label.upToFirstOccurrenceOf (" (", false, false) + ": " + piece.name },
                              { "length", (juce::int64)piece.length } }))["pattern"];
                // As the notes command takes them (a note found at the very start, or one too short, still plays).
                juce::Array<juce::var> list;
                for (auto& n : piece.notes)
                    list.add (object ({ { "start", (juce::int64)juce::jmax<model::Ticks> (0, n.start) },
                                        { "length", (juce::int64)juce::jmax<model::Ticks> (1, n.length) },
                                        { "pitch", juce::jlimit (0, 127, n.pitch) },
                                        { "velocity", juce::jlimit (0.0f, 1.0f, n.velocity) } }));
                if (pattern.isVoid() ||
                    steps
                        .add ("pattern.setNotes",
                              object ({ { "pattern", pattern }, { "channel", channel }, { "notes", list } }))
                        .isVoid())
                    return failed();
                patterns.push_back (pattern);
            }
            for (const auto& placed : split.placed)
                if (steps
                        .add ("clip.addPattern", object ({ { "lane", lane },
                                                           { "pattern", patterns[(size_t)placed.piece] },
                                                           { "start", (juce::int64)placed.start } }))
                        .isVoid())
                    return failed();
            if (! addDynamics (name, channel, added["insert"], label))
                return failed();
            patternCount += (int)split.pieces.size();
            ++channelCount;
        }
        count += (int)notes.size();
    }
    auto result = steps.performOn (session.getHistory());
    if (result.failed())
    {
        cannotAdd (result.getErrorMessage());
        return false;
    }

    // The song's own sounds go into the new instruments' saved state (an undo keeps it).
    for (auto& [name, cut] : pieces)
        for (const auto channel : channels[name])
            if (result.wasOk())
                result = name == "drums" ? loadDrumPieces (session, channel, stems[name], cut)
                                         : loadSamplerPieces (session, channel, stems[name], cut);
    // A plugin's kit: its measured preset, or the sound the user saved (the plugin's state as they set it up).
    if (result.wasOk() && drumKit && drumKit->kitSound.isNotEmpty())
        for (const auto channel : channels["drums"])
        {
            parts::Choice kit;
            kit.source.name = drumKit->name;
            kit.preset = drumKit->kitSound;
            kit.name = drumKit->kitName;
            if (SavedSounds::isSaved (kit.preset))
                kit.state = SavedSounds::stateFileIn (SoundIndex::getDefaultFolder(), kit.preset);
            if (const auto loaded = parts::loadChoice (session, channel, kit); loaded.failed())
                tuneNotes.add ("The drums play " + instrumentName (drumKit->device) +
                               " as it is: " + loaded.getErrorMessage());
        }
    madeChannels = channels;
    // The closest presets: the best one now, the others offered beside the stem's name.
    for (auto& [name, presets] : closest)
        for (const auto channel : channels[name])
            if (result.wasOk() && ! presets.empty())
                result = loadInstrumentPreset (session, channel, presets.front());
    // The tuned settings, on top (the preset choices then start from the preset again).
    for (auto& [name, found] : tuned)
        for (const auto channel : channels[name])
            if (result.wasOk())
                SynthMatcher::apply (session, channel, found);
    for (auto it = closest.begin(); it != closest.end();)
        it =
            soundOf (it->first) == Sounds::presets ? std::next (it) : closest.erase (it); // tuned: a list would undo it
    // Drums: each group's closest sample on its pad; a second group without one starts from its kind's sound.
    if (result.wasOk() && ! channels["drums"].empty() && ! drumKit)
        for (auto& group : drumGroups)
        {
            if (auto found = drumSuggestions.find (group.pad);
                found != drumSuggestions.end() && ! found->second.empty())
                loadDrumPadFile (session, channels["drums"].front(), group.pad, found->second.front());
            else if (group.name.endsWith (" 2"))
                for (auto& first : drumGroups)
                    if (first.kind == group.kind && &first != &group)
                        copyDrumPad (session, channels["drums"].front(), first.pad, group.pad, group.name);
        }
    updatePresetChoices();
    status.setText (
        result.wasOk()
            ? juce::String (count) + " notes on " + juce::String (channelCount) + " new channels, in " +
                  juce::String (patternCount) + (patternCount == 1 ? " pattern" : " patterns") +
                  " placed by section (" + markers.joinIntoString (", ") + ")" +
                  (audioCount > 0
                       ? ", and " + juce::String (audioCount) + (audioCount == 1 ? " stem" : " stems") + " as audio"
                       : juce::String()) +
                  (curveCount > 0 ? ", with " + juce::String (curveCount) +
                                        (curveCount == 1 ? " volume or pan curve" : " volume and pan curves") +
                                        " from how the stems get louder, quieter or move"
                                  : juce::String()) +
                  (filterCount > 0
                       ? ", and a Filter with a cutoff curve on " + juce::String (filterCount) +
                             (filterCount == 1 ? " channel" : " channels") + " whose tone opens and closes (roughly)"
                       : juce::String()) +
                  (splitStems.isEmpty() ? juce::String()
                                        : ". Split by how they are played: " + splitStems.joinIntoString ("; ") +
                                              " (roughly where they play at the same moment)") +
                  (tempoSet ? ". The project's tempo is now the song's, " + juce::String (tempo, 2) + " BPM" +
                                  (tempoChanges == 0 ? juce::String()
                                                     : juce::String (" with ") + juce::String ((int)tempoChanges) +
                                                           (tempoChanges == 1 ? " tempo change" : " tempo changes") +
                                                           " where the song's tempo changes")
                            : juce::String()) +
                  (! playedLive() ? juce::String()
                   : timing == Timing::followBand
                       ? ". This song was played without a click: the project's tempo follows the band, bar by bar"
                       : ". This song was played without a click: the notes are counted on the band's beats at a "
                         "steady tempo, so the stems added as audio drift from them by up to " +
                             juce::String (songtempo::driftFrom (beatTimes,
                                                                 songtempo::sectionBeats (steadySections(), beatTimes)),
                                           1) +
                             " s") +
                  ". Ctrl+Z takes them away." +
                  (tuneNotes.isEmpty() ? juce::String() : " " + tuneNotes.joinIntoString (" "))
            : "Added, but not every sound could be loaded: " + result.getErrorMessage(),
        juce::dontSendNotification);
    return result.wasOk();
}

void Analyzer::cancel()
{
    if (step == Step::measuring)
    {
        styleAnalyzer.stop();
        stemTask = nullptr;
        progress = -1.0;
        return setStep (Step::done, "Separated. Its style was not measured (stopped). Choose what to do with each "
                                    "stem below, then click Add to the project.");
    }
    if (dynamicsTask != nullptr)
    {
        dynamicsTask = nullptr;
        return fail ("Stopped.");
    }
    if (stemTask != nullptr && step == Step::separating)
    {
        stemTask = nullptr;
        return fail ("Stopped.");
    }
    if (step == Step::preparing)
    {
        decoder = nullptr;
        return fail ("Stopped.");
    }
    if (previews != nullptr && previews->isRendering())
    {
        previews = nullptr;
        return fail ("Stopped.");
    }
    if (matcher != nullptr)
        return matcher->stop(); // keeps the best so far and carries on
    if (service != nullptr && job.isNotEmpty() && job != "starting")
        service->call ("ai.v1.job.cancel", object ({ { "job", job } }), {});
}

bool Analyzer::useTempo()
{
    if (! rhythm)
        return false;
    Steps steps (session.getProject(), "Use the tempo of " + songTitle());
    bool changed = false;
    if (! addTempoSteps (steps, changed))
        return false;
    // A bar of 2-12 beats: the song's time signature in quarter notes, unless it is already that long.
    const auto& sig = session.getProject().settings.timeSignature;
    if (sig.numerator * 4 / juce::jmax (1, sig.denominator) != rhythm->beatsPerBar)
    {
        if (steps
                .add ("project.setTimeSignature",
                      object ({ { "numerator", rhythm->beatsPerBar }, { "denominator", 4 } }))
                .isVoid())
            return false;
        changed = true;
    }
    return ! changed || steps.performOn (session.getHistory()).wasOk();
}

bool Analyzer::useKey()
{
    if (! key)
        return false;
    juce::String error;
    auto command = commands::CommandRegistry::get().create (
        "project.setKey", object ({ { "tonic", key->tonic }, { "scale", key->scale } }), error);
    return command != nullptr && session.getHistory().perform (std::move (command)).wasOk();
}

/** Each stem on a muted track of its own, the song's first downbeat on bar 1, as one undo step. */
bool Analyzer::addStemsAsAudio (const juce::StringArray& names)
{
    if (names.isEmpty() || isBusy())
        return false;
    Steps steps (session.getProject(), "Add the stems of " + songTitle());
    int added = 0;
    if (! addAudioSteps (steps, names, added))
    {
        cannotAdd (steps.getError().isNotEmpty() ? steps.getError() : juce::String ("a stem's file is missing."));
        return false;
    }
    const auto result = steps.performOn (session.getHistory());
    if (result.failed())
        cannotAdd (result.getErrorMessage());
    else
        status.setText ("Added " + juce::String (added) + (added == 1 ? " stem" : " stems") +
                            " to the Playlist as audio. Ctrl+Z takes them away.",
                        juce::dontSendNotification);
    return result.wasOk();
}

bool Analyzer::addAudioSteps (Steps& steps, const juce::StringArray& names, int& added)
{
    // Each on a track of its own, the song's first downbeat on bar 1, at the project's tempo (and through its
    // tempo changes) once the steps so far are done.
    const auto title = songTitle();
    const model::TempoMap tempoMap (steps.project().settings);
    const auto first = rhythm ? rhythm->firstDownbeat : 0.0;
    const auto offset =
        (model::Ticks)std::llround (first / model::TempoMap::secondsPerTick (steps.project().settings.tempoBpm));
    for (auto& name : names)
    {
        const auto found = stems.find (name);
        if (found == stems.end())
            return steps.fail ("this song has no " + stemDisplayName (name) + " stem; separate it again.");
        const auto& file = found->second;
        std::unique_ptr<juce::AudioFormatReader> reader (dsp::getAudioFormats().createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0.0)
            return steps.fail ("Spinus cannot read the " + stemDisplayName (name) + " stem (" + file.getFullPathName() +
                               "); separate the song again.");
        const auto length =
            (model::Ticks)std::llround (tempoMap.ticks ((double)reader->lengthInSamples / reader->sampleRate - first));
        juce::String path = file.getFullPathName();
        if (const auto folder = session.getProjectFolder(); folder != juce::File())
        {
            juce::String relative;
            if (project::importAudioFile (folder, file, relative).wasOk())
                path = relative;
        }
        const auto lane = steps.add ("lane.add", object ({ { "name", stemLabel (name + " stem", title) } }))["lane"];
        if (lane.isVoid())
            return false;
        if (steps
                .add ("clip.addAudio", object ({ { "lane", lane },
                                                 { "file", path },
                                                 { "start", 0 },
                                                 { "offset", (juce::int64)offset },
                                                 { "length", (juce::int64)juce::jmax<model::Ticks> (1, length) },
                                                 { "name", stemLabel (name + " stem", title) } }))
                .isVoid())
            return false;
        ++added;
    }
    return true;
}

void Analyzer::fail (const juce::String& message)
{
    job.clear();
    progress = -1.0;
    setStep (Step::idle, message);
}

void Analyzer::setStep (Step s, const juce::String& message)
{
    step = s;
    if (message.isNotEmpty())
        status.setText (message, juce::dontSendNotification);
    updateButtons();
}

void Analyzer::updateButtons()
{
    useTempoButton.setEnabled (rhythm.has_value() && ! isBusy());
    useKeyButton.setEnabled (key.has_value() && ! isBusy());
    // Separating needs the model files the Stems box names (and those for the song itself).
    const auto separating = juce::StringArray { beatModel, "basic_pitch", separationModel (stemCount.getSelectedId()) };
    // Without the song's file (openSaved) it stays on: it uses another kept separation, or says the file is needed.
    separateButton.setEnabled (! isBusy() && (withoutSong || (prepared.existsAsFile() &&
                                                              std::none_of (missingModels.begin(), missingModels.end(),
                                                                            [&separating] (const juce::String& m)
                                                                            { return separating.contains (m); }))));
    const auto uses = getChosenUses();
    addButton.setVisible (! rows.empty());
    addButton.setEnabled (
        ! isBusy() && std::any_of (uses.begin(), uses.end(), [] (auto& u) { return u.second != StemUse::leaveOut; }));
    // What plays a stem is chosen only when it is replicated, and how only when its source can play it in
    // more than one way.
    for (auto& [name, row] : rows)
    {
        const bool replicated = replicates (name);
        const auto* source = row.chosen();
        row.source->setVisible (replicated);
        row.way->setVisible (replicated && source != nullptr && source->ways.size() > 1);
        for (auto* box : { row.use.get(), row.source.get(), row.way.get() })
            box->setEnabled (! isBusy());
    }
    // Drum samples are suggested (from this folder too) when the drums play on the closest samples.
    const auto drums = rows.find ("drums");
    drumFolderButton.setVisible (drums != rows.end() && replicates ("drums") && drums->second.chosen() != nullptr &&
                                 drums->second.chosen()->kind == Source::Kind::drumMachine &&
                                 drums->second.chosenWay() == Way::closestPreset);
    drumFolderButton.setEnabled (! isBusy());
    chooseButton.setEnabled (! isBusy());
    styleToggle.setEnabled (! isBusy());
    continueButton.setVisible (hasEarlierAnalysis() && ! isBusy());
    anewButton.setVisible (continueButton.isVisible());
    downloadButton.setEnabled (! isBusy());
    bar.setVisible (isBusy());
    cancelButton.setVisible (isBusy() && step != Step::downloading);
    needsText.setVisible (needsText.getText().isNotEmpty());
    if (needsText.getText().isEmpty())
    {
        downloadButton.setVisible (false);
        engineButton.setVisible (false);
    }
    resized();
}

//==============================================================================
bool Analyzer::isInterestedInFileDrag (const juce::StringArray& files)
{
    return files.size() == 1 && isSongFile (juce::File (files[0]));
}

void Analyzer::filesDropped (const juce::StringArray& files, int, int)
{
    if (! files.isEmpty())
        analyze (juce::File (files[0]));
}

void Analyzer::paint (juce::Graphics& g)
{
    const auto& theme = themeOf (*this);
    g.fillAll (theme.get ("panel"));
    for (auto* l : { &intro, &songText, &tempoText, &keyText, &stemsText, &tempoLabel, &keyLabel, &stemsLabel })
        l->setColour (juce::Label::textColourId, theme.get ("text"));
    for (auto* l : { &status, &notice })
        l->setColour (juce::Label::textColourId, theme.get ("textDim"));
    needsText.setColour (juce::Label::textColourId, theme.get ("accent"));
}

void Analyzer::resized()
{
    auto area = getLocalBounds().reduced (10);
    {
        auto r = area.removeFromBottom (48);
        sourcesButton.setBounds (r.removeFromRight (180).withSizeKeepingCentre (180, 26));
        r.removeFromRight (8);
        fullDataToggle.setBounds (r.removeFromRight (230).withSizeKeepingCentre (230, 26));
        r.removeFromRight (8);
        notice.setBounds (r);
    }
    intro.setBounds (area.removeFromTop (36));
    auto top = area.removeFromTop (28);
    chooseButton.setBounds (top.removeFromLeft (140));
    top.removeFromLeft (8);
    libraryButton.setBounds (top.removeFromRight (140));
    top.removeFromRight (8);
    songText.setBounds (top);
    area.removeFromTop (6);
    if (continueButton.isVisible())
    {
        auto r = area.removeFromTop (28);
        continueButton.setBounds (r.removeFromLeft (260).reduced (0, 1));
        r.removeFromLeft (8);
        anewButton.setBounds (r.removeFromLeft (140).reduced (0, 1));
        area.removeFromTop (6);
    }

    if (needsText.isVisible())
    {
        needsText.setBounds (area.removeFromTop (36));
        auto row = area.removeFromTop (28);
        if (downloadButton.isVisible())
            downloadButton.setBounds (row.removeFromLeft (150));
        if (engineButton.isVisible())
            engineButton.setBounds (row.removeFromLeft (220));
        area.removeFromTop (6);
    }

    auto row = [&area] (juce::Label& label, juce::Component& value, juce::Component* button, int width = 140)
    {
        auto r = area.removeFromTop (28);
        label.setBounds (r.removeFromLeft (60));
        if (button != nullptr)
            button->setBounds (r.removeFromRight (width).reduced (0, 1));
        value.setBounds (r);
        area.removeFromTop (4);
    };
    row (tempoLabel, tempoText, &useTempoButton);
    if (timingChoice.isVisible())
    {
        auto r = area.removeFromTop (28);
        timingLabel.setBounds (r.removeFromLeft (60));
        timingChoice.setBounds (r.removeFromLeft (juce::jmin (r.getWidth(), 520)).reduced (0, 1));
        area.removeFromTop (4);
    }
    row (keyLabel, keyText, &useKeyButton);
    {
        auto r = area.removeFromTop (28);
        stemsLabel.setBounds (r.removeFromLeft (60));
        stemCount.setBounds (r.removeFromLeft (220).reduced (0, 1));
        r.removeFromLeft (8);
        separateButton.setBounds (r.removeFromLeft (100).reduced (0, 1));
        r.removeFromLeft (12);
        styleToggle.setBounds (r.removeFromLeft (juce::jmin (r.getWidth(), 200)).reduced (0, 1));
        area.removeFromTop (4);
    }
    {
        auto r = area.removeFromTop (28);
        r.removeFromLeft (60);
        if (addButton.isVisible())
            addButton.setBounds (r.removeFromRight (140).reduced (0, 1));
        stemsText.setBounds (r);
    }
    // The progress bar and the status line at the bottom; the stems' rows scroll in between.
    auto bottom = area.removeFromBottom (40 + 4 + (bar.isVisible() ? 26 : 0));
    status.setBounds (bottom.removeFromBottom (40));
    if (bar.isVisible())
    {
        auto r = bottom.removeFromTop (22);
        if (cancelButton.isVisible())
            cancelButton.setBounds (r.removeFromRight (80));
        bar.setBounds (r.withTrimmedRight (6));
    }
    stemsView.setVisible (! rows.empty());
    if (! rows.empty())
    {
        // One row per stem: what happens to it and, replicated, what plays it and how.
        area.removeFromTop (4);
        stemsView.setBounds (area);
        const auto width = juce::jmax (0, area.getWidth() - stemsView.getScrollBarThickness());
        const auto indent = width >= 600 ? 60 : 0;
        const auto useWidth = juce::jlimit (150, 210, (width - indent) * 34 / 100);
        const auto sourceWidth = juce::jlimit (120, 200, (width - indent - useWidth - 12) * 54 / 100);
        int y = 0;
        for (auto& [name, stem] : rows)
        {
            juce::Rectangle<int> r (0, y, width, 26);
            y += 26;
            r.removeFromLeft (indent);
            stem.use->setBounds (r.removeFromLeft (useWidth).reduced (0, 2));
            r.removeFromLeft (6);
            stem.source->setBounds (r.removeFromLeft (sourceWidth).reduced (0, 2));
            r.removeFromLeft (6);
            const auto wayBounds = r.removeFromLeft (juce::jmin (r.getWidth(), 170)).reduced (0, 2);
            stem.way->setBounds (wayBounds);
            // Beside the drums' way, on a line of its own: where the drum samples come from.
            if (name == "drums" && drumFolderButton.isVisible())
            {
                drumFolderButton.setBounds (wayBounds.withY (y + 2).withHeight (24).withWidth (130));
                y += 28;
            }
        }
        for (auto& [name, box] : presetChoices)
        {
            y += 2;
            box->setBounds (60, y, 360, 26);
            y += 26;
        }
        stemRows.setSize (width, y);
    }
}

} // namespace spinus::ui
