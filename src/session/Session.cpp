#include "Session.h"
#include "AudioImports.h"
#include "engine/MidiControlPlugin.h"
#include "engine/Beats.h"

#include "commands/CommandRegistry.h"
#include "dsp/ParameterText.h"
#include "dsp/sampler/SampleStorage.h"
#include "engine/ParameterIds.h"
#include "model/ModelJson.h"
#include "project/ProjectFiles.h"
#include "plugins/sandbox/SandboxPluginFormat.h"
#include "session/PluginPresets.h"

#include "engine/BundledDevices.h"

namespace spinus
{

namespace te = tracktion;

namespace
{
/** A device's plugin for reading its settings as text (device.setParameters): as it plays in the project, or a
    copy made for it, out of the project (a device added in the same proposal does not play yet). */
std::shared_ptr<juce::AudioProcessor> pluginForText (te::Engine& engine, engine::EngineAdapter& adapter,
                                                     engine::DeviceFactory& devices, const model::Device& device)
{
    // Changes made while it is not being played first: they may rename or redescribe its other settings.
    if (auto* external = dynamic_cast<te::ExternalPlugin*> (adapter.getDevicePlugin (device.id)))
        if (auto* instance = external->getAudioPluginInstance())
        {
            engine::letChangesTakeEffect (*instance);
            return { instance, [keep = te::Plugin::Ptr (external)] (juce::AudioProcessor*) {} };
        }

    struct Copy
    {
        std::unique_ptr<te::Edit> edit;
        te::Plugin::Ptr plugin;
        ~Copy() { plugin = nullptr; } // before its edit
    };
    auto copy = std::make_shared<Copy>();
    copy->edit = te::Edit::createSingleTrackEdit (engine);
    copy->plugin = devices.create (*copy->edit, device);
    auto* external = dynamic_cast<te::ExternalPlugin*> (copy->plugin.get());
    auto* instance = external != nullptr ? external->getAudioPluginInstance() : nullptr;
    if (instance == nullptr)
        return nullptr;
    // With the device's settings so far (an effect type chosen earlier in the same proposal).
    const engine::ParameterFinder finder (*instance);
    std::vector<std::pair<juce::AudioProcessorParameter*, float>> values;
    for (auto& [key, value] : device.parameters)
        if (auto* parameter = finder.findSaved (key))
            values.emplace_back (parameter, value);
    engine::setParameterValues (*instance, values);
    engine::letChangesTakeEffect (*instance);
    return { copy, instance };
}
} // namespace

Session::Session (te::Engine& engine, std::unique_ptr<engine::DeviceFactory> d)
    : devices (d != nullptr ? std::move (d) : std::make_unique<engine::DefaultDeviceFactory>()),
      edit (te::Edit::createSingleTrackEdit (engine)),
      adapter (std::make_unique<engine::EngineAdapter> (*edit, *devices))
{
    edit->clickTrackEnabled = false;
    edit->clickTrackEmphasiseBars = true; // a different click on the first beat of each bar
    suggestions.onPlaybackChanged = [this] { syncAdapter(); };
    freezer = std::make_unique<Freezer> (*this);
    tuner = std::make_unique<Tuner> (*this);
    preview = std::make_unique<engine::SamplePreview> (&engine.getDeviceManager());
    soundIndex.play = [this] (const juce::File& file) { preview->play (file, dsp::getAudioFormats()); };
    syncAdapter();
    recorder = std::make_unique<MidiRecorder> (*this);
    ideaRecorder = std::make_unique<IdeaRecorder> (*this);
    audioRecorder = std::make_unique<AudioRecorder> (*this);
    launcherRecorder = std::make_unique<LauncherRecorder> (*this);
    historyListener = history.addListener ([this] (const commands::ChangeSet& c) { projectChanged (c); });
    controlWatcher = std::make_unique<ControlWatcher> (*this);
    edit->getParameterChangeHandler().addListener (*controlWatcher);
    // A setting dragged in a device's own window is one undo step, which puts back where the drag started.
    adapter->onHandChange = [this] (model::DeviceId device, const juce::String& parameterId, float before, float after)
    {
        model::ParameterTarget moved;
        moved.kind = model::ParameterTarget::Kind::deviceParameter;
        moved.device = device;
        moved.parameterId = parameterId;
        lastMoved = moved; // what "Automate the last moved control" offers
        auto* values = new juce::DynamicObject();
        values->setProperty (parameterId, after);
        auto* previous = new juce::DynamicObject();
        previous->setProperty (parameterId, before);
        auto* params = new juce::DynamicObject();
        params->setProperty ("device", (int)device.value);
        params->setProperty ("values", juce::var (values));
        params->setProperty ("previous", juce::var (previous));
        juce::String error;
        if (auto command = commands::CommandRegistry::get().create ("device.setParameters", juce::var (params), error))
            history.perform (std::move (command));
    };
    commands::setPluginForText (this, [this] (const model::Device& device)
                                { return pluginForText (edit->engine, *adapter, *devices, device); });
    commands::setPluginForTextProblem (this, [this] (const model::Device& device)
                                       { return devices->getLoadProblem (device.id); });
    commands::setPresetLoader (this, [this] (const model::Device& device, const juce::String& preset,
                                             juce::MemoryBlock& state, juce::String& name)
                               { return pluginPresets::stateWith (*this, device, preset, state, name); });
}

void Session::ControlWatcher::pluginParameterChanged (te::AutomatableParameter& parameter, bool isFollowingAutomation)
{
    if (isFollowingAutomation)
        return;
    changed = &parameter; // only the pointer here: this may be the audio thread
    triggerAsyncUpdate();
}

void Session::ControlWatcher::handleAsyncUpdate()
{
    auto* parameter = changed.exchange (nullptr);
    if (parameter == nullptr)
        return;
    // Still one of the project's plugins? (It may have been removed meanwhile.)
    for (auto* plugin : te::getAllPlugins (session.getEdit(), false))
        for (int i = 0; i < plugin->getNumAutomatableParameters(); ++i)
            if (plugin->getAutomatableParameter (i).get() == parameter)
                if (auto device = session.adapter->findDevice (plugin))
                {
                    model::ParameterTarget target;
                    target.kind = model::ParameterTarget::Kind::deviceParameter;
                    target.device = *device;
                    target.parameterId = parameter->paramID;
                    session.lastMoved = target;
                    return;
                }
}

juce::String Session::describeLastMovedControl() const
{
    if (! lastMoved)
        return {};
    using K = model::ParameterTarget::Kind;
    const auto& p = getProject();
    switch (lastMoved->kind)
    {
    case K::channelVolume:
    case K::channelPan:
    case K::channelPitchWheel:
    case K::channelController:
        return p.findChannel (lastMoved->channel) != nullptr ? describeTarget (*lastMoved) : juce::String();
    case K::insertVolume:
    case K::insertPan:
        return p.findInsert (lastMoved->insert) != nullptr ? describeTarget (*lastMoved) : juce::String();
    case K::insertSend:
        return adapter->findParameter (*lastMoved) != nullptr ? describeTarget (*lastMoved) : juce::String();
    case K::deviceParameter:
        if (auto* parameter = adapter->findParameter (*lastMoved))
            return parameter->getParameterName() + " (" + getDeviceTitle (lastMoved->device) + ")";
        break;
    }
    return {};
}

AudioImports& Session::getAudioImports()
{
    if (! audioImports)
        audioImports = std::make_unique<AudioImports> (*this);
    return *audioImports;
}

Session::~Session()
{
    audioImports = nullptr;
    commands::clearPluginForText (this);
    commands::clearPresetLoader (this);
    edit->getParameterChangeHandler().removeListener (*controlWatcher);
    controlWatcher->cancelPendingUpdate();
    history.removeListener (historyListener);
    edit->getTransport().stop (false, true);
    soundIndex.play = nullptr;
    preview = nullptr;
    audioRecorder = nullptr;
    ideaRecorder = nullptr;
    launcherRecorder = nullptr;
    recorder = nullptr;
    tuner = nullptr;
    freezer = nullptr;
    adapter = nullptr;
    edit = nullptr;
}

void Session::setRunSeparately (model::DeviceId id, bool separately)
{
    const auto& project = getProject();
    const auto* device = project.findDevice (id);
    if (sandboxList == nullptr || device == nullptr || device->kind != model::Device::Kind::plugin)
        return;
    const auto key = plugins::SandboxList::keyOf (device->plugin.format, device->plugin.fileOrIdentifier);
    sandboxList->set (key, separately, device->plugin.name);
    devices->tryAgain (edit->engine, *device); // one that did not answer while it loaded gets another go

    std::vector<model::DeviceId> same;
    auto collect = [&] (const model::Device& d)
    {
        if (d.kind == model::Device::Kind::plugin &&
            plugins::SandboxList::keyOf (d.plugin.format, d.plugin.fileOrIdentifier) == key)
            same.push_back (d.id);
    };
    for (auto& channel : project.channels)
        if (channel.instrument)
            collect (*channel.instrument);
    for (auto& slot : project.mixer.master.effects)
        collect (slot.device);
    for (auto& insert : project.mixer.inserts)
        for (auto& slot : insert.effects)
            collect (slot.device);
    adapter->reloadDevices (same, project);
    sendChangeMessage();
}

void Session::reloadDevice (model::DeviceId id)
{
    // A plugin that did not answer while it loaded is not tried again by itself: this asks for it.
    if (const auto* device = getProject().findDevice (id))
        devices->tryAgain (edit->engine, *device);
    adapter->reloadDevices ({ id }, getProject());
    sendChangeMessage();
}

juce::String Session::getDeviceProblem (model::DeviceId id) const
{
    if (auto* external = dynamic_cast<te::ExternalPlugin*> (adapter->getDevicePlugin (id)))
        if (auto* instance = external->getAudioPluginInstance())
            return plugins::sandbox::problemOf (*instance);
    const auto missing = adapter->getMissingDevices();
    if (std::find (missing.begin(), missing.end(), id) != missing.end())
        return devices->getLoadProblem (id);
    return {};
}

std::vector<std::pair<model::DeviceId, juce::String>> Session::getDeviceProblems() const
{
    std::vector<std::pair<model::DeviceId, juce::String>> result;
    const auto missing = adapter->getMissingDevices();
    auto check = [&] (const model::Device& d)
    {
        juce::String problem;
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (adapter->getDevicePlugin (d.id)))
        {
            if (auto* instance = external->getAudioPluginInstance())
                problem = plugins::sandbox::problemOf (*instance);
        }
        else if (std::find (missing.begin(), missing.end(), d.id) != missing.end())
            problem = devices->getLoadProblem (d.id);
        if (problem.isNotEmpty())
            result.emplace_back (d.id, problem);
    };
    const auto& project = getProject();
    for (auto& channel : project.channels)
        if (channel.instrument)
            check (*channel.instrument);
    for (auto& slot : project.mixer.master.effects)
        check (slot.device);
    for (auto& insert : project.mixer.inserts)
        for (auto& slot : insert.effects)
            check (slot.device);
    return result;
}

void Session::retryMissingDevices()
{
    if (adapter->getMissingDevices().empty())
        return;
    adapter->sync (getProject()); // creates every device it can that is not there yet
    sendChangeMessage();
}

void Session::projectChanged (const commands::ChangeSet&)
{
    // The current pattern may have been removed (or the first one created).
    const auto& project = history.getProject();
    if (project.findPattern (currentPattern) == nullptr)
    {
        currentPattern = project.patterns.empty() ? model::PatternId() : project.patterns.front().id;
        sendChangeMessage();
    }

    if (project.findChannel (selectedChannel) == nullptr)
    {
        selectedChannel = project.channels.empty() ? model::ChannelId() : project.channels.back().id;
        sendChangeMessage();
    }

    if (loading == Loading::clearing)
    {
        freezer->clear();
        tuner->clear();
    }
    else if (loading == Loading::loading)
    {
        tuner->update();
        freezer->projectLoaded();
    }
    syncAdapter();

    // A pattern's length may have changed: keep looping over the whole pattern (or the region).
    applyLoop();

    // The selected channel's track may be new (or gone): the keyboard follows it.
    if (recorder != nullptr)
        recorder->updateRouting();
}

void Session::syncAdapter()
{
    applyMode();
    if (loading == Loading::no)
    {
        tuner->update(); // first: frozen renders use the tuned audio
        freezer->update();
    }
    adapter->sync (suggestions.isListening() ? suggestions.withSuggestion (history.getProject())
                                             : history.getProject());
}

void Session::refreshRenderedAudio()
{
    syncAdapter();
    sendChangeMessage();
}

bool Session::isDeviceFrozen (model::DeviceId id) const
{
    const auto& p = getProject();
    return model::getFrozenParts (p, model::getEffectiveFreezeTargets (p)).devices.contains (id);
}

void Session::applyMode()
{
    adapter->setPlayMode (mode == Mode::pattern ? engine::EngineAdapter::PlayMode::pattern
                                                : engine::EngineAdapter::PlayMode::song,
                          currentPattern);
}

project::ProjectData Session::captureProjectData() const { return { getProject(), adapter->captureDeviceStates() }; }

void Session::loadProject (project::ProjectData data)
{
    ++projectLoads; // Invalidate queued imports before plugin loading can dispatch messages.
    devicesShown.clear();
    auto& transport = edit->getTransport();
    transport.stop (false, true);
    transport.setPosition (te::TimePosition());
    playStart = te::TimePosition();

    // Remove the old project's devices first: device IDs repeat between projects, and a device must
    // be created fresh to receive its saved settings.
    suggestions.discard(); // they were for the old project

    // Plugins are created one by one below; say which, so a long load doesn't look like a hang.
    std::map<model::DeviceId, juce::String> where;
    for (auto& channel : data.project.channels)
        if (channel.instrument)
            where[channel.instrument->id] = channel.name;
    for (auto& slot : data.project.mixer.master.effects)
        where[slot.device.id] = "Master";
    for (auto& insert : data.project.mixer.inserts)
        for (auto& slot : insert.effects)
            where[slot.device.id] = insert.name;
    std::set<model::DeviceId> reported; // a missing plugin is tried again at each sync: report it once
    const int total = (int)where.size();
    adapter->onCreatingDevice = [this, &where, &reported, total] (const model::Device& device)
    {
        const auto it = where.find (device.id);
        if (! onLoadProgress || it == where.end() || ! reported.insert (device.id).second)
            return;
        onLoadProgress ((int)reported.size() - 1, total, model::getDeviceDisplayName (device) + " on " + it->second);
    };
    const juce::ScopeGuard stopReporting { [this] { adapter->onCreatingDevice = nullptr; } };

    loading = Loading::clearing;
    history.reset ({});
    adapter->setSavedDeviceStates (std::move (data.deviceStates));
    loading = Loading::loading;
    history.reset (std::move (data.project));
    loading = Loading::no;

    currentPattern = getProject().patterns.empty() ? model::PatternId() : getProject().patterns.front().id;
    selectedChannel = getProject().channels.empty() ? model::ChannelId() : getProject().channels.front().id;
    syncAdapter();
    recorder->updateRouting();
    sendChangeMessage();
}

void Session::setProjectFolder (const juce::File& folder)
{
    projectFolder = folder;
    adapter->setAudioFolder (folder == juce::File() ? juce::File() : folder.getChildFile ("audio"));
    freezer->setProjectFolder (folder);
    tuner->setProjectFolder (folder);
    syncAdapter();
    sendChangeMessage(); // Save As: what is kept beside the project follows it
}

//==============================================================================
bool Session::isPlaying() const { return edit->getTransport().isPlaying(); }

void Session::play()
{
    auto& transport = edit->getTransport();
    if (transport.isPlaying())
        return;

    applyLoop (true);
    if (mode == Mode::pattern)
    {
        // Pattern mode always plays the pattern (or its loop region) from its start, looping.
        transport.setPosition (patternLoop ? toTimeRange (*patternLoop).getStart() : te::TimePosition());
    }
    else if (songLoop && ! toTimeRange (*songLoop).contains (transport.getPosition()))
    {
        transport.setPosition (toTimeRange (*songLoop).getStart());
    }

    playStart = transport.getPosition();
    transport.play (false);
    if (recordArmed && mode == Mode::pattern)
        recorder->start();
    sendChangeMessage();
}

void Session::stop()
{
    auto& transport = edit->getTransport();
    if (! transport.isPlaying())
        return;

    if (recorder->isRecording())
        lastRecorded = recorder->stop();

    if (launcherRecorder->isArmed())
        lastLauncherRecorded = launcherRecorder->finish(); // before the launched clips stop
    adapter->stopLauncher (true);
    transport.stop (false, false);
    // After a plugin's delay changed while playing (an instrument that tells it only once its sounds are in),
    // Tracktion drops the whole playback graph at this stop and builds it again only at the next change. The
    // instruments were then never told to end their notes: they went quiet because nothing ran them, and the
    // next rebuild (an effect added or removed) woke them up still holding the notes under the play position,
    // which sounded on until Play was pressed. So the graph comes back at once, and every instrument is told
    // to end its notes.
    if (auto* context = transport.getCurrentPlaybackContext();
        context == nullptr || ! context->isPlaybackGraphAllocated())
    {
        transport.ensureContextAllocated();
        te::midiPanic (*edit, false);
    }
    applyLoop(); // stopped: no loop (see applyLoop)
    transport.setPosition (playStart);
    sendChangeMessage();
}

bool Session::launchClip (model::ClipId clip)
{
    if (! adapter->launch (clip))
        return false;
    if (! isPlaying())
        play();
    sendChangeMessage();
    return true;
}

void Session::launchScene (model::SceneId scene)
{
    adapter->launchScene (scene);
    if (! isPlaying())
        for (auto& clip : getProject().launcher.clips)
            if (clip.scene == scene && adapter->getLaunchState (clip.id) != engine::EngineAdapter::LaunchState::stopped)
            {
                play();
                break;
            }
    sendChangeMessage();
}

void Session::stopLauncherTrack (model::LauncherTrackId track)
{
    adapter->stopLauncherTrack (track);
    sendChangeMessage();
}

void Session::stopLauncher()
{
    adapter->stopLauncher (false);
    sendChangeMessage();
}

void Session::backToPlaylist()
{
    adapter->backToPlaylist();
    sendChangeMessage();
}

void Session::setLauncherRecording (bool record)
{
    if (record == launcherRecorder->isArmed())
        return;
    if (record)
        setMode (Mode::song); // what is launched is recorded at its song position
    else
        lastLauncherRecorded = launcherRecorder->finish();
    launcherRecorder->setArmed (record);
    sendChangeMessage();
}

void Session::togglePlay()
{
    if (isPlaying())
        stop();
    else
        play();
}

void Session::setMode (Mode newMode)
{
    if (mode == newMode)
        return;

    const bool wasPlaying = isPlaying();
    stop();
    mode = newMode;
    syncAdapter();
    applyLoop();

    if (wasPlaying)
        play();

    sendChangeMessage();
}

void Session::applyLoop (bool startingPlayback)
{
    // Tracktion's play head switches looping on before it takes the new loop range (PlayHead::setLoopRange),
    // so for a moment the audio thread can loop over the play head's old range. When that range is empty
    // (0..0: a play head that never looped, or one whose looping was switched off) the audio thread divides by
    // its length: SIGFPE, Spinus gone (seen adding a Windows plugin to a new project, whose empty pattern mode
    // looped while stopped). Tracktion's timer makes that switch whenever the transport says "loop" and the
    // play head does not loop yet. So:
    //  - the transport loops only while it plays: starting playback (PlayHead::play) sets the range before
    //    looping, and stopping switches looping off before clearing the range;
    //  - during playback looping is never switched off (that would leave the play head an empty range to loop
    //    the next time): a song loop region cleared while playing becomes a loop over the rest of the song
    //    until playback stops;
    //  - looping is never asked for over an empty range: without a pattern, pattern mode loops one bar.
    auto& transport = edit->getTransport();
    const bool playing = startingPlayback || transport.isPlaying();
    std::optional<te::TimeRange> loop;
    if (mode == Mode::pattern)
    {
        auto whole = adapter->getPatternLoopRange();
        if (whole.isEmpty())
        {
            const auto& signature = getProject().settings.timeSignature;
            whole = toTimeRange (LoopRegion { 0, model::ticksPerQuarterNote * 4 * juce::jmax (1, signature.numerator) /
                                                     juce::jmax (1, signature.denominator) });
        }
        const auto range = patternLoop ? toTimeRange (*patternLoop).getIntersectionWith (whole) : whole;
        loop = range.isEmpty() ? whole : range;
    }
    else if (songLoop)
    {
        loop = toTimeRange (*songLoop);
    }

    if (! playing)
    {
        if (loop)
            transport.setLoopRange (*loop);
        transport.looping = false;
        return;
    }
    if (loop)
    {
        transport.setLoopRange (*loop);
        transport.looping = true;
        return;
    }
    if (transport.looping.get())
        transport.setLoopRange ({ transport.getPosition(), te::Edit::getMaximumEditEnd() });
}

te::TimeRange Session::toTimeRange (LoopRegion region) const
{
    auto at = [this] (model::Ticks t) { return engine::ticksToTime (*edit, (double)t); };
    return { at (region.start), at (region.end) };
}

void Session::setLoopRegion (Mode forMode, std::optional<LoopRegion> region)
{
    if (region && region->end <= region->start)
        region.reset();
    (forMode == Mode::pattern ? patternLoop : songLoop) = region;
    applyLoop();
    sendChangeMessage();
}

void Session::toggleMode() { setMode (mode == Mode::pattern ? Mode::song : Mode::pattern); }

void Session::setCurrentPattern (model::PatternId id)
{
    if (id == currentPattern || (id.isValid() && history.getProject().findPattern (id) == nullptr))
        return;

    currentPattern = id;
    patternLoop.reset(); // it was for the other pattern
    syncAdapter();
    applyLoop();

    sendChangeMessage();
}

void Session::setSelectedChannel (model::ChannelId id)
{
    if (id == selectedChannel || history.getProject().findChannel (id) == nullptr)
        return;

    selectedChannel = id;
    recorder->updateRouting();
    sendChangeMessage();
}

void Session::setRecordArmed (bool armed)
{
    if (armed == recordArmed)
        return;

    recordArmed = armed;
    if (armed)
    {
        setMode (Mode::pattern); // notes are recorded into the current pattern
        if (isPlaying())
            recorder->start();
    }
    else if (recorder->isRecording())
    {
        lastRecorded = recorder->stop();
    }
    sendChangeMessage();
}

std::unique_ptr<engine::ExportJob>
Session::createExportJob (const juce::File& destination, engine::ExportSettings settings,
                          std::function<void (const engine::ExportJob::Result&)> onFinished)
{
    // Audio clips of a saved project name files in its audio/ folder.
    settings.audioFolder = projectFolder == juce::File() ? juce::File() : projectFolder.getChildFile ("audio");
    settings.tunedAudio = tuner->getRenderedFiles(); // Spinus Tune's corrections are part of the song
    auto project = getProject();
    project.settings = getSongInfo(); // the tags: the project's name when it has no title
    return std::make_unique<engine::ExportJob> (edit->engine, *devices, project, adapter->captureDeviceStates(),
                                                destination, settings, std::move (onFinished));
}

std::unique_ptr<engine::ExportJob>
Session::createExportJobFor (const project::ProjectData& version, const juce::File& destination,
                             engine::ExportSettings settings,
                             std::function<void (const engine::ExportJob::Result&)> onFinished)
{
    settings.audioFolder = projectFolder == juce::File() ? juce::File() : projectFolder.getChildFile ("audio");
    // Spinus Tune's renderings are the open project's: right for a clip the version tunes the same way.
    for (const auto& [id, file] : tuner->getRenderedFiles())
    {
        const auto* here = getProject().findClip (id);
        const auto* there = version.project.findClip (id);
        const auto* audioHere = here != nullptr ? std::get_if<model::AudioClip> (&here->content) : nullptr;
        const auto* audioThere = there != nullptr ? std::get_if<model::AudioClip> (&there->content) : nullptr;
        if (audioHere != nullptr && audioThere != nullptr && audioHere->file == audioThere->file &&
            audioHere->tune == audioThere->tune)
            settings.tunedAudio[id] = file;
    }
    return std::make_unique<engine::ExportJob> (edit->engine, *devices, version.project, version.deviceStates,
                                                destination, settings, std::move (onFinished));
}

model::ProjectSettings Session::getSongInfo() const
{
    auto song = getProject().settings;
    if (song.title.isEmpty() && projectFolder != juce::File())
        song.title = project::projectName (projectFolder);
    return song;
}

bool Session::showDeviceWindow (model::DeviceId id)
{
    if (isDeviceFrozen (id))
        return false;

    auto* plugin = adapter->getDevicePlugin (id);
    if (plugin == nullptr)
        return false;
    plugin->showWindowExplicitly();
    return plugin->windowState->isWindowShowing();
}

bool Session::isDeviceWindowShowing (model::DeviceId id) const
{
    auto* plugin = adapter->getDevicePlugin (id);
    return plugin != nullptr && plugin->windowState->isWindowShowing();
}

void Session::closeDeviceWindow (model::DeviceId id)
{
    if (auto* plugin = adapter->getDevicePlugin (id))
        plugin->windowState->closeWindowExplicitly();
}

model::ClipId Session::createAutomationClip (const model::ParameterTarget& target)
{
    auto* parameter = adapter->findParameter (target);
    // A channel's pitch wheel or controller is only in the engine once something automates it: the clip starts
    // flat at its resting value.
    const bool channelMidi = target.isChannelMidi() && getProject().findChannel (target.channel) != nullptr;
    if (parameter == nullptr && ! channelMidi)
        return {};

    const auto value = parameter != nullptr ? juce::jlimit (0.0f, 1.0f, parameter->getCurrentNormalisedValue())
                       : target.kind == model::ParameterTarget::Kind::channelPitchWheel
                           ? engine::MidiControlPlugin::wheelRest
                           : engine::MidiControlPlugin::restingValue (target.controller);
    const auto bar = getProject().settings.timeSignature.barTicks();

    // Over the Playlist's selected area when there is one; else four bars from where the song position is.
    model::Ticks start = 0, length = bar * 4;
    if (songLoop && songLoop->end > songLoop->start)
    {
        start = songLoop->start;
        length = songLoop->end - songLoop->start;
    }
    else if (mode == Mode::song)
        start = juce::jmax<model::Ticks> (
            0, (model::Ticks)std::floor (engine::timeToTicks (*edit, edit->getTransport().getPosition())));

    auto json = model::targetToJson (target);

    juce::Array<juce::var> points;
    for (auto time : { (model::Ticks)0, length })
        points.add (model::pointToJson ({ time, value, 0.0f }));

    auto* params = new juce::DynamicObject();
    params->setProperty ("laneName", describeTarget (target));
    params->setProperty ("start", (juce::int64)start);
    params->setProperty ("length", (juce::int64)length);
    params->setProperty ("target", json);
    params->setProperty ("points", points);

    juce::String error;
    auto command = commands::CommandRegistry::get().create ("clip.addAutomation", juce::var (params), error);
    auto* raw = command.get();
    if (command == nullptr || history.perform (std::move (command)).failed())
        return {};
    return model::ClipId { (uint32_t)(int)raw->getResult()["clip"] };
}

juce::String Session::describeTarget (const model::ParameterTarget& target) const
{
    using K = model::ParameterTarget::Kind;
    const auto& p = getProject();
    switch (target.kind)
    {
    case K::channelVolume:
    case K::channelPan:
        if (auto* c = p.findChannel (target.channel))
            return c->name + (target.kind == K::channelVolume ? " volume" : " pan");
        break;
    case K::channelPitchWheel:
    case K::channelController:
        if (auto* c = p.findChannel (target.channel))
            return c->name + " " + describeChannelMidi (target).toLowerCase();
        break;
    case K::insertVolume:
    case K::insertPan:
        if (auto* i = p.findInsert (target.insert))
            return i->name + (target.kind == K::insertVolume ? " volume" : " pan");
        break;
    case K::insertSend:
        if (auto* i = p.findInsert (target.insert))
            if (auto* to = p.findInsert (target.sendTo))
                return i->name + " send to " + to->name;
        break;
    case K::deviceParameter:
    {
        auto name = target.parameterId;
        if (auto* parameter = adapter->findParameter (target))
            name = parameter->getParameterName();
        auto title = getDeviceTitle (target.device);
        return (title.isNotEmpty() ? title.upToFirstOccurrenceOf (" - ", false, false) : juce::String ("Device")) +
               " " + name;
    }
    }
    return "Automation";
}

juce::String Session::describeChannelMidi (const model::ParameterTarget& target)
{
    if (target.kind == model::ParameterTarget::Kind::channelPitchWheel)
        return "Pitch wheel";
    return target.controller == 1 ? juce::String ("Mod wheel") : "Controller " + juce::String (target.controller);
}

juce::String Session::describeTargetValue (const model::ParameterTarget& target, float normalized) const
{
    normalized = juce::jlimit (0.0f, 1.0f, normalized);
    // The wheel and controllers read the same whether or not anything plays them yet.
    if (target.kind == model::ParameterTarget::Kind::channelPitchWheel)
    {
        const auto amount = juce::roundToInt ((normalized - 0.5f) * 200.0f);
        return juce::String (amount > 0 ? "+" : "") + juce::String (amount) + "%";
    }
    if (target.kind == model::ParameterTarget::Kind::channelController)
        return juce::String (juce::roundToInt (normalized * 100.0f)) + "%";
    if (auto* parameter = adapter->findParameter (target))
    {
        const auto value = parameter->valueRange.convertFrom0to1 (normalized);
        return (parameter->valueToString (value) + " " + parameter->getLabel()).trim();
    }
    return juce::String (juce::roundToInt (normalized * 100.0f)) + "%";
}

std::optional<float> Session::parseTargetValue (const model::ParameterTarget& target, const juce::String& text) const
{
    const auto trimmed = text.trim();

    // A plugin's setting: as the plugin's own parameter reads it (dsp/ParameterText.h's rule).
    if (target.kind == model::ParameterTarget::Kind::deviceParameter)
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (adapter->getDevicePlugin (target.device)))
            if (auto* instance = external->getAudioPluginInstance())
            {
                engine::letChangesTakeEffect (*instance); // what it shows after the changes made so far
                if (auto* parameter = engine::ParameterFinder (*instance).find (target.parameterId))
                    return dsp::param::normalisedForText (*parameter, trimmed);
            }

    // The pitch wheel: "+50%" is halfway up from its centre, whether or not anything plays it yet.
    if (target.kind == model::ParameterTarget::Kind::channelPitchWheel)
    {
        if (! trimmed.containsAnyOf ("0123456789") || ! dsp::param::unitsAgree (trimmed, "0%"))
            return std::nullopt;
        return juce::jlimit (0.0f, 1.0f,
                             0.5f + trimmed.upToFirstOccurrenceOf ("%", false, false).trim().getFloatValue() / 200.0f);
    }

    // Volume and pan: Tracktion's own reading, in the units they show.
    if (auto* parameter = adapter->findParameter (target))
    {
        const auto shown = (parameter->valueToString (parameter->getCurrentValue()) + " " + parameter->getLabel());
        if (! trimmed.containsAnyOf ("0123456789") || ! dsp::param::unitsAgree (trimmed, shown))
            return std::nullopt;
        return juce::jlimit (0.0f, 1.0f,
                             parameter->valueRange.convertTo0to1 (
                                 parameter->valueRange.getRange().clipValue (parameter->stringToValue (trimmed))));
    }

    // Not loaded: a percentage of the whole range, as describeTargetValue shows it.
    if (! trimmed.containsAnyOf ("0123456789") || ! dsp::param::unitsAgree (trimmed, "0%"))
        return std::nullopt;
    return juce::jlimit (0.0f, 1.0f, trimmed.upToFirstOccurrenceOf ("%", false, false).trim().getFloatValue() / 100.0f);
}

std::vector<std::pair<juce::String, juce::String>> Session::getDeviceParameters (model::DeviceId id) const
{
    std::vector<std::pair<juce::String, juce::String>> result;
    if (auto* plugin = adapter->getDevicePlugin (id))
        for (int i = 0; i < plugin->getNumAutomatableParameters(); ++i)
            if (auto parameter = plugin->getAutomatableParameter (i))
                result.emplace_back (parameter->paramID, parameter->getParameterName());
    return result;
}

juce::String Session::getDeviceParameterValueText (model::DeviceId id, const juce::String& parameterId) const
{
    if (auto* plugin = adapter->getDevicePlugin (id))
        for (int i = 0; i < plugin->getNumAutomatableParameters(); ++i)
            if (auto parameter = plugin->getAutomatableParameter (i);
                parameter != nullptr && parameter->paramID == parameterId)
                return parameter->getCurrentValueAsStringWithLabel().trim();
    return {};
}

std::vector<Session::ParameterText> Session::getDeviceParameterTexts (model::DeviceId id) const
{
    std::vector<ParameterText> result;
    if (auto* plugin = adapter->getDevicePlugin (id))
        for (int i = 0; i < plugin->getNumAutomatableParameters(); ++i)
            if (auto parameter = plugin->getAutomatableParameter (i))
            {
                const auto range = parameter->getValueRange();
                auto shown = [&] (float v)
                {
                    const auto label = parameter->getLabel();
                    auto text = parameter->valueToString (v).trim();
                    return label.isNotEmpty() && ! text.endsWithIgnoreCase (label) ? text + " " + label : text;
                };
                result.push_back ({ parameter->paramID, parameter->getParameterName(),
                                    parameter->getCurrentValueAsStringWithLabel().trim(), shown (range.getStart()),
                                    shown (range.getEnd()) });
            }
    return result;
}

std::vector<std::pair<juce::String, juce::StringArray>> Session::getDeviceChoices (const model::Device& device,
                                                                                   int most)
{
    auto key = device;
    key.id = {};
    key.parameters.clear();
    const auto name = juce::JSON::toString (model::deviceToJson (key), true);
    if (auto found = deviceChoices.find (name); found != deviceChoices.end())
        return found->second;
    std::vector<std::pair<juce::String, juce::StringArray>> choices;
    if (auto instance = pluginForText (edit->engine, *adapter, *devices, key))
        for (auto* parameter : instance->getParameters())
            if (const auto names = dsp::param::choicesOf (*parameter);
                names.size() >= 3 && (int)choices.size() < most &&
                std::all_of (names.begin(), names.end(), [] (auto& n) { return dsp::param::isName (n); }) &&
                std::none_of (choices.begin(), choices.end(), [&] (auto& c) { return c.second == names; }))
                choices.emplace_back (parameter->getName (200).trim(), names);
    deviceChoices[name] = choices;
    return choices;
}

juce::String Session::getDeviceTitle (model::DeviceId id) const
{
    auto nameOf = [] (const model::Device& d) { return model::getDeviceDisplayName (d); };

    const auto& p = getProject();
    for (auto& channel : p.channels)
        if (channel.instrument && channel.instrument->id == id)
            return nameOf (*channel.instrument) + " - " + channel.name;

    auto search = [&] (const model::Insert& insert, const juce::String& where) -> juce::String
    {
        for (auto& slot : insert.effects)
            if (slot.device.id == id)
                return nameOf (slot.device) + " - " + where;
        return {};
    };

    if (auto t = search (p.mixer.master, "Master"); t.isNotEmpty())
        return t;
    for (size_t i = 0; i < p.mixer.inserts.size(); ++i)
        if (auto t = search (p.mixer.inserts[i], juce::String ((int)i + 1) + " " + p.mixer.inserts[i].name);
            t.isNotEmpty())
            return t;
    return {};
}

Session::TargetPlace Session::findTargetPlace (const model::ParameterTarget& target) const
{
    using K = model::ParameterTarget::Kind;
    const auto& p = getProject();
    TargetPlace place;

    auto insertName = [&p] (model::InsertId id)
    {
        if (id == model::masterInsertId)
            return juce::String ("Master");
        for (size_t i = 0; i < p.mixer.inserts.size(); ++i)
            if (p.mixer.inserts[i].id == id)
                return juce::String ((int)i + 1) + " " + p.mixer.inserts[i].name;
        return juce::String();
    };

    switch (target.kind)
    {
    case K::channelVolume:
    case K::channelPan:
    case K::channelPitchWheel:
    case K::channelController:
        if (auto* c = p.findChannel (target.channel))
        {
            place.channel = c->id;
            place.where = c->name;
        }
        break;
    case K::insertVolume:
    case K::insertPan:
    case K::insertSend:
        if (p.findInsert (target.insert) != nullptr)
        {
            place.insert = target.insert;
            place.where = insertName (target.insert);
        }
        break;
    case K::deviceParameter:
        for (auto& channel : p.channels)
            if (channel.instrument && channel.instrument->id == target.device)
            {
                place.channel = channel.id;
                place.device = target.device;
                place.deviceName = model::getDeviceDisplayName (*channel.instrument);
                place.where = channel.name;
                return place;
            }
        {
            auto search = [&] (const model::Insert& insert)
            {
                for (auto& slot : insert.effects)
                    if (slot.device.id == target.device)
                    {
                        place.insert = insert.id;
                        place.device = target.device;
                        place.deviceName = model::getDeviceDisplayName (slot.device);
                        place.where = insertName (insert.id);
                        return true;
                    }
                return false;
            };
            if (! search (p.mixer.master))
                for (auto& insert : p.mixer.inserts)
                    if (search (insert))
                        break;
            break;
        }
    }
    return place;
}

juce::String Session::describeTargetPlace (const model::ParameterTarget& target) const
{
    using K = model::ParameterTarget::Kind;
    const auto place = findTargetPlace (target);
    if (place.where.isEmpty())
        return describeTarget (target);

    switch (target.kind)
    {
    case K::channelVolume:
    case K::insertVolume:
        return place.where + ": Volume";
    case K::channelPan:
    case K::insertPan:
        return place.where + ": Pan";
    case K::insertSend:
        if (auto* to = getProject().findInsert (target.sendTo))
            return place.where + ": Send to " + to->name;
        return place.where + ": Send";
    case K::channelPitchWheel:
    case K::channelController:
        return place.where + ": " + describeChannelMidi (target);
    case K::deviceParameter:
        break;
    }
    auto name = target.parameterId;
    if (auto* parameter = adapter->findParameter (target))
        name = parameter->getParameterName();
    return place.deviceName + " (" + place.where + "): " + name;
}

void Session::setHighlightedTargets (HighlightSource source, std::vector<model::ParameterTarget> targets)
{
    auto& current = highlighted[source];
    if (current == targets)
        return;
    current = std::move (targets);
    sendChangeMessage();
}

std::vector<model::ParameterTarget> Session::getHighlightedTargets() const
{
    std::vector<model::ParameterTarget> all;
    for (auto& [_, targets] : highlighted)
        for (auto& target : targets)
            if (std::find (all.begin(), all.end(), target) == all.end())
                all.push_back (target);
    return all;
}

bool Session::isInsertHighlighted (model::InsertId id) const
{
    const auto targets = getHighlightedTargets();
    return id.isValid() &&
           std::any_of (targets.begin(), targets.end(), [&] (auto& t) { return findTargetPlace (t).insert == id; });
}

bool Session::isChannelHighlighted (model::ChannelId id) const
{
    const auto targets = getHighlightedTargets();
    return id.isValid() &&
           std::any_of (targets.begin(), targets.end(), [&] (auto& t) { return findTargetPlace (t).channel == id; });
}

bool Session::isDeviceHighlighted (model::DeviceId id) const
{
    const auto targets = getHighlightedTargets();
    return id.isValid() &&
           std::any_of (targets.begin(), targets.end(), [&] (auto& t) { return findTargetPlace (t).device == id; });
}

bool Session::isMetronomeOn() const { return edit->clickTrackEnabled.get(); }

void Session::setMetronome (bool on)
{
    edit->clickTrackEnabled = on;
    sendChangeMessage();
}

juce::String Session::getPositionText() const
{
    // In the pattern's own bars in pattern mode (it may have its own time signature), the song's otherwise.
    const auto& project = history.getProject();
    const auto sig = mode == Mode::pattern ? project.getTimeSignature (currentPattern) : project.settings.timeSignature;
    const auto ticks = juce::jmax<model::Ticks> (
        0, (model::Ticks)std::floor (engine::timeToTicks (*edit, edit->getTransport().getPosition())));
    const auto bar = ticks / sig.barTicks() + 1;
    const auto inBar = ticks % sig.barTicks();
    const auto beat = inBar / sig.beatTicks() + 1;
    const auto step = (inBar % sig.beatTicks()) / (model::ticksPerQuarterNote / 4) + 1;
    return juce::String (bar) + ":" + juce::String (beat).paddedLeft ('0', 2) + ":" +
           juce::String (step).paddedLeft ('0', 2);
}

float Session::getCpuUsage() const { return (float)edit->engine.getDeviceManager().getCpuUsage(); }

} // namespace spinus
