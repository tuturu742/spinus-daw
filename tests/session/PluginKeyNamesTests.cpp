#include <catch2/catch_test_macros.hpp>

#include "session/PartSounds.h"
#include "session/PluginKeyNames.h"

using namespace spinus;
using Job = InstrumentProfiles::Job;

TEST_CASE ("Plugin key names: plain note names say nothing", "[instruments][pluginkeys]")
{
    for (const auto* name : { "C3", "C#-1", "Db5", "g9", "F#10", " A0 " })
        CHECK (pluginkeys::isNoteName (name));
    for (const auto* name : { "Kick", "C", "Crash", "Bass Drum 1", "C3 Kick", "A0b", "" })
        CHECK_FALSE (pluginkeys::isNoteName (name));
}

TEST_CASE ("Plugin key names: generic words say a key switches", "[instruments][pluginkeys]")
{
    for (const auto* name : { "KS Legato", "Legato (KS)", "Keyswitch: palm mute", "Articulation 2", "Switch to slide" })
        CHECK (pluginkeys::namesASwitch (name));
    // Words that only contain the letters: not switches.
    for (const auto* name : { "Kick", "Snare", "Kshaker", "Masks", "Palm mute" })
        CHECK_FALSE (pluginkeys::namesASwitch (name));
}

TEST_CASE ("Plugin key names: as a profile's keys, from the plugin", "[instruments][pluginkeys]")
{
    const auto keys = pluginkeys::asKeys ({ { 24, "Palm mute", true }, { 36, "Kick", false }, { 200, "Out", false } });
    CHECK (keys[24].job == Job::switches);
    CHECK (keys[24].what == "Palm mute");
    CHECK (keys[24].source == InstrumentProfiles::Source::plugin);
    CHECK (keys[36].job == Job::plays);
    CHECK (keys[36].what == "Kick");
    CHECK (keys[60].job == Job::unknown);
    CHECK (std::count_if (keys.begin(), keys.end(), [] (const auto& k) { return k.job != Job::unknown; }) == 2);
}

//==============================================================================
#if defined(SPINUS_PLUGIN_SCANNER) && defined(SPINUS_BROKEN_PLUGINS_DIR)
namespace
{
SoundSource testSynth (const juce::String& file = "test-synth.clap", const juce::String& name = "Spinus Test Synth")
{
    SoundSource s;
    s.key = "plugin-" + file;
    s.name = s.pluginName = name;
    s.format = "CLAP";
    s.file = juce::File (SPINUS_BROKEN_PLUGINS_DIR).getChildFile (file).getFullPathName();
    s.fingerprint = "1";
    return s;
}

SoundIndexer::Options helper()
{
    SoundIndexer::Options o;
    o.helper = juce::File (SPINUS_PLUGIN_SCANNER);
    o.soundTimeoutMs = o.loadTimeoutMs = 60000;
    return o;
}
} // namespace

TEST_CASE ("Learn this instrument: the plugin's own key names, read in the helper", "[instruments][helper]")
{
    juce::String problem;
    // The test synth names two key switches (CLAP note names); a name for every key and a plain note name say
    // nothing.
    const auto synth = parts::keyNamesInHelper (helper(), testSynth(), {}, {}, {}, problem);
    INFO (problem);
    REQUIRE (synth.has_value());
    const auto& synthKeys = synth.value();
    CHECK (synthKeys[12].job == Job::switches);
    CHECK (synthKeys[12].what == "KS Soft");
    CHECK (synthKeys[12].source == InstrumentProfiles::Source::plugin);
    CHECK (synthKeys[13].job == Job::switches);
    CHECK (synthKeys[60].job == Job::unknown);
    CHECK (std::count_if (synthKeys.begin(), synthKeys.end(), [] (const auto& k) { return k.job != Job::unknown; }) ==
           2);

    // The organ names none: asked, and nothing to say.
    const auto organ =
        parts::keyNamesInHelper (helper(), testSynth ("test-synth.clap", "Spinus Test Organ"), {}, {}, {}, problem);
    REQUIRE (organ.has_value());
    const auto& organKeys = organ.value();
    CHECK (std::all_of (organKeys.begin(), organKeys.end(), [] (const auto& k) { return k.job == Job::unknown; }));

    // Spinus's Drum Machine names its pads' keys by their sounds (its Synth Kit).
    SoundSource drums;
    drums.key = "stock-spinus.drum-machine";
    drums.name = "Drum Machine";
    drums.format = "Spinus";
    drums.file = "spinus:drum-machine";
    drums.stockType = "spinus.drum-machine";
    const auto pads = parts::keyNamesInHelper (helper(), drums, {}, {}, {}, problem);
    INFO (problem);
    REQUIRE (pads.has_value());
    const auto& padsKeys = pads.value();
    CHECK (padsKeys[60].job == Job::plays);
    CHECK (padsKeys[60].what.isNotEmpty());
    CHECK (std::count_if (padsKeys.begin(), padsKeys.end(), [] (const auto& k) { return k.job == Job::plays; }) >= 8);
}
#endif
