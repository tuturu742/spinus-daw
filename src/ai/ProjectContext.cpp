#include "ProjectContext.h"

#include "model/ModelJson.h"
#include "model/StockDevices.h"
#include "session/EffectProfiles.h"
#include "session/InstrumentBanks.h"
#include "session/InstrumentPresets.h"
#include "session/InstrumentProfiles.h"
#include "session/Session.h"
#include "session/SongChecks.h"
#include "session/SoundIndex.h"

namespace spinus::ai
{
namespace
{
juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    auto* o = new juce::DynamicObject();
    for (auto& [name, value] : properties)
        o->setProperty (name, value);
    return juce::var (o);
}

// The most settings sent for one device. The model sees them only through the harness's tools (sound_settings
// pages and searches them), but some plugins have tens of thousands, and every tool call sends them again.
constexpr int mostParameters = 2000;
} // namespace

juce::var projectContext (Session& session, const ContextOptions& options)
{
    const auto& project = session.getProject();
    auto* context = new juce::DynamicObject();
    juce::Array<juce::var> chips;
    for (auto& chip : options.chips)
        chips.add (chip);
    context->setProperty ("chips", chips);
    if (options.project)
        context->setProperty ("project", model::toJson (project));

    auto* selection = new juce::DynamicObject();
    if (options.channel.isValid())
        selection->setProperty ("channel", (int)options.channel.value);
    if (options.pattern.isValid())
        selection->setProperty ("pattern", (int)options.pattern.value);
    if (options.insert.isValid())
        selection->setProperty ("insert", (int)options.insert.value);
    context->setProperty ("selection", juce::var (selection));

    // What each learned instrument's keys do (Learn this instrument), so notes go on keys that play.
    InstrumentProfiles profiles (options.profilesFolder != juce::File() ? options.profilesFolder
                                                                        : SoundIndex::getDefaultFolder());
    profiles.load();
    const auto keysOf = [&] (const model::Device& device) -> juce::var
    {
        const auto profile = profiles.get (InstrumentPresets::libraryOf (device));
        return profile ? InstrumentProfiles::describeForAgents (*profile) : juce::var();
    };
    auto* instrumentKeys = new juce::DynamicObject();
    for (auto& channel : project.channels)
        if (channel.instrument)
            if (auto keys = instrumentbanks::keysForAgents (profiles, session, channel); ! keys.isVoid())
                instrumentKeys->setProperty (juce::String ((int)channel.instrument->id.value), keys);
    context->setProperty ("instrumentKeys", juce::var (instrumentKeys));
    // Where an instrument may not play what is written (SongChecks), for the harness's check: from the notes and
    // what was heard of the sounds before; nothing is played here (the live interface's check listens first).
    if (options.project)
        context->setProperty ("songChecks", songchecks::toVar (songchecks::find (session, profiles, false)));
    // The instruments the user taught Spinus, to choose from first.
    if (options.deviceChoices)
        context->setProperty ("learnedInstruments", instrumentbanks::learnedInShort (profiles, session));

    // What each learned effect is good for and what its settings do (Learn this effect).
    EffectProfiles effectProfiles (options.profilesFolder != juce::File() ? options.profilesFolder
                                                                          : SoundIndex::getDefaultFolder());
    effectProfiles.load();
    auto* effectGoodFor = new juce::DynamicObject();

    // Device names as Spinus shows them (the project file only has types), and each device's settings as they
    // show now, with what a learned effect's settings do.
    auto* names = new juce::DynamicObject();
    auto* parameters = new juce::DynamicObject();
    auto* counts = new juce::DynamicObject();
    const auto add = [&] (const model::Device& device)
    {
        const auto key = juce::String ((int)device.id.value);
        names->setProperty (key, model::getDeviceDisplayName (device));
        if (! options.project)
            return;
        juce::Array<juce::var> list;
        const auto all = session.getDeviceParameterTexts (device.id);
        const auto learned = effectProfiles.get (InstrumentPresets::libraryOf (device));
        if (learned.has_value() && learned.value().goodFor.isNotEmpty())
            effectGoodFor->setProperty (key, learned.value().goodFor);
        for (auto& p : all)
        {
            if (list.size() >= mostParameters)
                break;
            auto entry = object ({ { "id", p.id }, { "name", p.name }, { "text", p.text } });
            if (const auto* s = learned.has_value() ? learned.value().find (p.id, p.name) : nullptr)
            {
                // Its range as the plugin shows it too, so a value can be chosen inside it.
                const auto told = EffectProfiles::describeForAgents ({ {}, { *s }, {} });
                if (const auto& one = told["settings"][0]; one.isObject())
                    for (const auto* field : { "what", "safeRange", "matters" })
                        if (one.hasProperty (field))
                            entry.getDynamicObject()->setProperty (field, one[field]);
                entry.getDynamicObject()->setProperty ("range", p.low + " to " + p.high);
            }
            list.add (entry);
        }
        if (! list.isEmpty())
            parameters->setProperty (key, list);
        if ((int)all.size() > list.size())
            counts->setProperty (key, (int)all.size()); // only some were sent
    };
    for (auto& channel : project.channels)
        if (channel.instrument)
            add (*channel.instrument);
    const auto addEffects = [&] (const model::Insert& insert)
    {
        for (auto& slot : insert.effects)
            add (slot.device);
    };
    addEffects (project.mixer.master);
    for (auto& insert : project.mixer.inserts)
        addEffects (insert);
    context->setProperty ("deviceNames", juce::var (names));
    context->setProperty ("deviceParameters", juce::var (parameters));
    context->setProperty ("deviceParameterCounts", juce::var (counts));
    context->setProperty ("effectGoodFor", juce::var (effectGoodFor));

    // What can be added: Spinus's devices, the free plugins and the installed plugins, each with the device
    // JSON the commands take (so a model never guesses an ID).
    juce::Array<juce::var> devices;
    for (auto& entry : session.getDeviceList().getEntries())
    {
        auto device = model::deviceToJson (entry.device);
        if (auto* o = device.getDynamicObject())
        {
            o->removeProperty ("id");
            o->removeProperty ("bypassed");
        }
        auto listed = object ({ { "name", entry.name },
                                { "maker", entry.maker },
                                { "type", entry.instrument ? "instrument" : "effect" },
                                { "format", entry.badge.isNotEmpty() ? entry.badge : juce::String ("Spinus") },
                                { "available", entry.available },
                                { "device", device } });
        if (entry.instrument)
        {
            if (auto keys = keysOf (entry.device); ! keys.isVoid())
                listed.getDynamicObject()->setProperty ("keys", keys);
        }
        else if (const auto learned = effectProfiles.get (InstrumentPresets::libraryOf (entry.device));
                 learned.has_value() && learned.value().goodFor.isNotEmpty())
            listed.getDynamicObject()->setProperty ("goodFor", learned.value().goodFor);
        // An effect of Spinus's or a free one that picks its kind by name (a type "Chorus", "Phaser"...): those
        // names, so a chorus is found in it. Not for the computer's own plugins (each would be loaded to see).
        if (options.deviceChoices && ! entry.instrument && entry.available &&
            entry.origin != plugins::DeviceList::Origin::installed)
            if (const auto choices = session.getDeviceChoices (entry.device); ! choices.empty())
            {
                auto* modes = new juce::DynamicObject();
                for (auto& [setting, each] : choices)
                {
                    juce::Array<juce::var> list;
                    for (auto& n : each)
                        list.add (n);
                    modes->setProperty (setting, list);
                }
                listed.getDynamicObject()->setProperty ("modes", juce::var (modes));
            }
        devices.add (listed);
    }
    context->setProperty ("devices", devices);
    return juce::var (context);
}

} // namespace spinus::ai
