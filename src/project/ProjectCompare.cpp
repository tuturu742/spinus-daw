#include "ProjectCompare.h"

#include "model/StockDevices.h"

namespace spinus::project
{

namespace
{
const char* const arrow = " -> ";

juce::String dB (float value) { return juce::String (value, 1) + " dB"; }

juce::String panText (float pan)
{
    const auto percent = juce::roundToInt (std::abs (pan) * 100.0f);
    return percent == 0 ? juce::String ("centre")
                        : juce::String (pan < 0 ? "left " : "right ") + juce::String (percent);
}

juce::String onOff (bool on) { return on ? "on" : "off"; }

juce::String count (int n, const char* one, const char* many) { return juce::String (n) + " " + (n == 1 ? one : many); }

juce::String keyText (const std::optional<model::Key>& key)
{
    static const char* const names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return key ? juce::String (names[((key->tonic % 12) + 12) % 12]) + " " + key->scale : juce::String ("none");
}

class Comparison
{
public:
    Comparison (const ProjectData& a, const ProjectData& b) : before (a), after (b) {}

    std::vector<Difference> run()
    {
        settings();
        channels();
        patterns();
        playlist();
        if (! (before.project.launcher == after.project.launcher))
            add ("Launcher", "clips, tracks or scenes changed");
        insert ("Mixer: Master", &before.project.mixer.master, &after.project.mixer.master);
        for (auto& i : before.project.mixer.inserts)
            insert ("Mixer: " + i.name, &i, after.project.findInsert (i.id));
        for (auto& i : after.project.mixer.inserts)
            if (before.project.findInsert (i.id) == nullptr)
                insert ("Mixer: " + i.name, nullptr, &i);
        return std::move (result);
    }

private:
    void add (const juce::String& where, const juce::String& what) { result.push_back ({ where, what }); }

    template <typename Value, typename Text>
    void changed (const juce::String& where, const char* what, const Value& a, const Value& b, Text&& text)
    {
        // As shown: a difference too small to read is none.
        if (const juce::String was = text (a), is = text (b); was != is)
            add (where, juce::String (what) + " " + was + arrow + is);
    }

    void settings()
    {
        const auto& a = before.project.settings;
        const auto& b = after.project.settings;
        changed ("Song", "tempo", a.tempoBpm, b.tempoBpm, [] (double v) { return juce::String (v, 1) + " BPM"; });
        if (! (a.tempoChanges == b.tempoChanges))
            add ("Song", "tempo changes along the song differ");
        changed ("Song", "time signature", a.timeSignature, b.timeSignature, [] (const model::TimeSignature& t)
                 { return juce::String (t.numerator) + "/" + juce::String (t.denominator); });
        changed ("Song", "key", a.key, b.key, keyText);
        changed ("Song", "title", a.title, b.title, [] (const juce::String& s) { return s.quoted(); });
    }

    juce::String insertName (const model::Project& project, model::InsertId id) const
    {
        if (id == model::masterInsertId)
            return "Master";
        const auto* i = project.findInsert (id);
        return i != nullptr ? i->name : juce::String ("nothing");
    }

    /** A device in both versions: what differs in it, or nothing. */
    juce::String deviceChanges (const model::Device& a, const model::Device& b) const
    {
        juce::StringArray parts;
        if (a.bypassed != b.bypassed)
            parts.add (b.bypassed ? "bypassed" : "no longer bypassed");

        juce::StringArray settings;
        std::set<juce::String> ids;
        for (auto& [id, value] : a.parameters)
            ids.insert (id);
        for (auto& [id, value] : b.parameters)
            ids.insert (id);
        auto valueText = [] (const std::map<juce::String, float>& map, const juce::String& id)
        {
            const auto it = map.find (id);
            return it == map.end() ? juce::String ("as loaded")
                                   : juce::String (juce::roundToInt (it->second * 100.0f)) + "%";
        };
        for (auto& id : ids)
            if (const auto was = valueText (a.parameters, id), is = valueText (b.parameters, id); was != is)
                settings.add (id + " " + was + arrow + is);
        constexpr int shown = 4;
        if (settings.size() > shown)
        {
            const auto more = settings.size() - shown;
            settings.removeRange (shown, more);
            settings.add ("and " + juce::String (more) + " more");
        }
        if (! settings.isEmpty())
            parts.add ("settings: " + settings.joinIntoString (", "));
        else if (stateOf (before, a.id) != stateOf (after, b.id))
            parts.add ("settings changed");
        return parts.joinIntoString ("; ");
    }

    static const juce::MemoryBlock& stateOf (const ProjectData& data, model::DeviceId id)
    {
        static const juce::MemoryBlock none;
        const auto it = data.deviceStates.find (id);
        return it == data.deviceStates.end() ? none : it->second;
    }

    void channels()
    {
        for (auto& a : before.project.channels)
        {
            const auto* b = after.project.findChannel (a.id);
            if (b == nullptr)
            {
                add ("Channel " + a.name, "removed");
                continue;
            }
            const auto where = "Channel " + b->name;
            changed (where, "renamed from", a.name, b->name, [] (const juce::String& s) { return s.quoted(); });
            changed (where, "volume", a.volumeDb, b->volumeDb, dB);
            changed (where, "pan", a.pan, b->pan, panText);
            changed (where, "pitch", a.pitchCents, b->pitchCents,
                     [] (float cents) { return juce::String (juce::roundToInt (cents)) + " cents"; });
            changed (where, "mute", a.muted, b->muted, onOff);
            changed (where, "solo", a.solo, b->solo, onOff);
            if (a.targetInsert != b->targetInsert)
                add (where, "goes to " + insertName (before.project, a.targetInsert) + arrow +
                                insertName (after.project, b->targetInsert));

            auto instrumentName = [] (const std::optional<model::Device>& device)
            { return device ? model::getDeviceDisplayName (*device) : juce::String ("none"); };
            if (const auto was = instrumentName (a.instrument), is = instrumentName (b->instrument); was != is)
                add (where, "instrument " + was + arrow + is);
            else if (a.instrument && b->instrument)
                if (const auto text = deviceChanges (*a.instrument, *b->instrument); text.isNotEmpty())
                    add (where, is + " " + text);
        }
        for (auto& b : after.project.channels)
            if (before.project.findChannel (b.id) == nullptr)
                add ("Channel " + b.name,
                     "added" +
                         (b.instrument ? " (" + model::getDeviceDisplayName (*b.instrument) + ")" : juce::String()));
    }

    juce::String channelName (model::ChannelId id) const
    {
        if (const auto* c = after.project.findChannel (id))
            return c->name;
        if (const auto* c = before.project.findChannel (id))
            return c->name;
        return "a removed channel";
    }

    /** Notes only in one of the two lists: a moved or edited note is one "changed", not one removed and one
        added. */
    static juce::String noteChanges (const std::vector<model::Note>& a, const std::vector<model::Note>& b)
    {
        auto remaining = b;
        int removed = 0;
        for (auto& note : a)
        {
            const auto it = std::find (remaining.begin(), remaining.end(), note);
            if (it != remaining.end())
                remaining.erase (it);
            else
                ++removed;
        }
        const auto added = (int)remaining.size();
        const auto edited = juce::jmin (added, removed);
        juce::StringArray parts;
        if (edited > 0)
            parts.add (count (edited, "note changed", "notes changed"));
        if (added > edited)
            parts.add (count (added - edited, "note added", "notes added"));
        if (removed > edited)
            parts.add (count (removed - edited, "note removed", "notes removed"));
        return parts.joinIntoString (", ");
    }

    void patterns()
    {
        static const std::vector<model::Note> none;
        for (auto& a : before.project.patterns)
        {
            const auto* b = after.project.findPattern (a.id);
            if (b == nullptr)
            {
                add ("Pattern " + a.name, "removed");
                continue;
            }
            const auto where = "Pattern " + b->name;
            changed (where, "renamed from", a.name, b->name, [] (const juce::String& s) { return s.quoted(); });
            changed (
                where, "length", a.length, b->length, [] (model::Ticks t)
                { return juce::String ((double)t / (double)(model::ticksPerQuarterNote * 4), 2) + " bars of 4/4"; });
            changed (where, "swing", a.swing, b->swing,
                     [] (float s) { return juce::String (juce::roundToInt (s * 100.0f)) + "%"; });

            std::set<model::ChannelId> ids;
            for (auto& [id, notes] : a.notes)
                ids.insert (id);
            for (auto& [id, notes] : b->notes)
                ids.insert (id);
            for (auto id : ids)
            {
                const auto inA = a.notes.find (id);
                const auto inB = b->notes.find (id);
                const auto text =
                    noteChanges (inA == a.notes.end() ? none : inA->second, inB == b->notes.end() ? none : inB->second);
                if (text.isNotEmpty())
                    add (where, channelName (id) + ": " + text);
            }
            if (! (a.automation == b->automation))
                add (where, "automation changed");
        }
        for (auto& b : after.project.patterns)
            if (before.project.findPattern (b.id) == nullptr)
                add ("Pattern " + b.name, "added");
    }

    void playlist()
    {
        const auto& a = before.project.playlist;
        const auto& b = after.project.playlist;
        auto findClip = [] (const model::Playlist& p, model::ClipId id) -> const model::Clip*
        {
            for (auto& c : p.clips)
                if (c.id == id)
                    return &c;
            return nullptr;
        };
        int added = 0, removed = 0, edited = 0;
        for (auto& clip : a.clips)
        {
            const auto* other = findClip (b, clip.id);
            removed += other == nullptr ? 1 : 0;
            edited += other != nullptr && ! (*other == clip) ? 1 : 0;
        }
        for (auto& clip : b.clips)
            added += findClip (a, clip.id) == nullptr ? 1 : 0;
        juce::StringArray parts;
        if (added > 0)
            parts.add (count (added, "clip added", "clips added"));
        if (removed > 0)
            parts.add (count (removed, "clip removed", "clips removed"));
        if (edited > 0)
            parts.add (count (edited, "clip moved or changed", "clips moved or changed"));
        if (! parts.isEmpty())
            add ("Playlist", parts.joinIntoString (", "));
        if (! (a.lanes == b.lanes))
            add ("Playlist", "tracks changed (" + juce::String ((int)a.lanes.size()) + arrow +
                                 juce::String ((int)b.lanes.size()) + ")");
        if (! (a.markers == b.markers))
            add ("Playlist", "markers changed");
    }

    void insert (const juce::String& where, const model::Insert* a, const model::Insert* b)
    {
        if (a == nullptr || b == nullptr)
        {
            add (where, a == nullptr ? "added" : "removed");
            return;
        }
        changed (where, "renamed from", a->name, b->name, [] (const juce::String& s) { return s.quoted(); });
        changed (where, "volume", a->volumeDb, b->volumeDb, dB);
        changed (where, "pan", a->pan, b->pan, panText);
        changed (where, "width", a->stereoWidth, b->stereoWidth,
                 [] (float w) { return juce::String (juce::roundToInt (w * 100.0f)) + "%"; });
        changed (where, "mute", a->muted, b->muted, onOff);
        changed (where, "solo", a->solo, b->solo, onOff);
        if (a->output != b->output)
            add (where,
                 "goes to " + insertName (before.project, a->output) + arrow + insertName (after.project, b->output));

        auto findSend = [] (const model::Insert& i, model::InsertId target) -> const model::Send*
        {
            for (auto& s : i.sends)
                if (s.target == target)
                    return &s;
            return nullptr;
        };
        for (auto& send : a->sends)
        {
            const auto* other = findSend (*b, send.target);
            const auto to = "send to " + insertName (before.project, send.target);
            if (other == nullptr)
                add (where, to + " removed");
            else if (dB (other->levelDb) != dB (send.levelDb))
                add (where, to + " " + dB (send.levelDb) + arrow + dB (other->levelDb));
        }
        for (auto& send : b->sends)
            if (findSend (*a, send.target) == nullptr)
                add (where, "send to " + insertName (after.project, send.target) + " added at " + dB (send.levelDb));
        if (a->sidechainSources != b->sidechainSources)
            add (where, "sidechain sources changed");

        auto findSlot = [] (const model::Insert& i, model::DeviceId id) -> const model::EffectSlot*
        {
            for (auto& s : i.effects)
                if (s.device.id == id)
                    return &s;
            return nullptr;
        };
        std::vector<model::DeviceId> orderA, orderB;
        for (auto& slot : a->effects)
        {
            const auto name = model::getDeviceDisplayName (slot.device);
            const auto* other = findSlot (*b, slot.device.id);
            if (other == nullptr)
            {
                add (where, name + " removed");
                continue;
            }
            orderA.push_back (slot.device.id);
            juce::StringArray parts;
            if (! juce::exactlyEqual (other->mix, slot.mix))
                parts.add ("mix " + juce::String (juce::roundToInt (slot.mix * 100.0f)) + "%" + arrow +
                           juce::String (juce::roundToInt (other->mix * 100.0f)) + "%");
            if (const auto text = deviceChanges (slot.device, other->device); text.isNotEmpty())
                parts.add (text);
            if (! parts.isEmpty())
                add (where, name + " " + parts.joinIntoString ("; "));
        }
        for (auto& slot : b->effects)
        {
            if (findSlot (*a, slot.device.id) == nullptr)
                add (where, model::getDeviceDisplayName (slot.device) + " added");
            else
                orderB.push_back (slot.device.id);
        }
        if (orderA != orderB)
            add (where, "effects are in another order");
    }

    const ProjectData& before;
    const ProjectData& after;
    std::vector<Difference> result;
};
} // namespace

std::vector<Difference> describeDifferences (const ProjectData& a, const ProjectData& b)
{
    return Comparison (a, b).run();
}

} // namespace spinus::project
