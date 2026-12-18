#include "InstrumentBanks.h"
#include "Wingfret.h"

#include "InstrumentPresets.h"
#include "PluginKeyNames.h"
#include "Session.h"
#include "engine/EngineAdapter.h"
#include "model/ModelJson.h"
#include "plugins/DeviceList.h"

#include <set>

#include <tracktion_engine/tracktion_engine.h>

namespace spinus::instrumentbanks
{

namespace
{
constexpr int deepest = 4; // wrappings looked through (a host's XML around base64 around the plugin's own data)
constexpr size_t largestXml = 67'108'864, longestRun = 16'777'216; // bytes read as one XML text or one string

bool isPathChar (juce::juce_wchar c)
{
    return c >= 0x20 && c != '"' && c != '<' && c != '>' && c != '|' && c != '*' && c != '?' && c != 0x7f;
}

/** A path's end trimmed to its file: no trailing spaces, quotes or punctuation; it must end in ".ext". */
juce::String asFile (juce::String path)
{
    path = path.trimEnd();
    while (path.isNotEmpty() && juce::String (" ,;:)]}'").containsChar (path.getLastCharacter()))
        path = path.dropLastCharacters (1);
    path = path.replaceCharacter ('\\', '/');
    const auto name = path.fromLastOccurrenceOf ("/", false, false);
    const auto dot = name.lastIndexOfChar ('.');
    if (dot <= 0 || name.length() - dot - 1 < 1 || name.length() - dot - 1 > 10)
        return {};
    if (! name.substring (dot + 1).containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"))
        return {};
    if (path.retainCharacters ("/").length() < 2)
        return {}; // "/x.sfz" alone is too little to be a real file's place
    return path;
}

/** Paths in text: "/home/...", "C:\...", "file:///...". */
void pathsInText (const juce::String& text, juce::StringArray& found)
{
    const auto length = text.length();
    for (int i = 0; i < length; ++i)
    {
        int start = -1;
        if (text.substring (i, i + 7).equalsIgnoreCase ("file://"))
        {
            start = i + 7;
            if (start + 2 < length && text[start + 2] == ':' && text[start] == '/')
                ++start; // file:///C:/...
        }
        else
        {
            const bool unixPath =
                text[i] == '/' && (i == 0 || ! isPathChar (text[i - 1]) || text[i - 1] == ' ' || text[i - 1] == '=');
            const bool windowsPath = juce::CharacterFunctions::isLetter (text[i]) && i + 2 < length &&
                                     text[i + 1] == ':' && (text[i + 2] == '\\' || text[i + 2] == '/') &&
                                     (i == 0 || ! juce::CharacterFunctions::isLetterOrDigit (text[i - 1]));
            if (unixPath || windowsPath)
                start = i;
        }
        if (start < 0)
            continue;
        int end = start;
        while (end < length && isPathChar (text[end]))
            ++end;
        auto path = text.substring (start, end);
        if (text.substring (i, i + 7).equalsIgnoreCase ("file://"))
            path = juce::URL::removeEscapeChars (path);
        // A path may run into the next one's text: cut at the last extension that makes a file.
        for (auto candidate = path; candidate.isNotEmpty();)
        {
            if (const auto file = asFile (candidate); file.isNotEmpty())
            {
                found.addIfNotAlreadyThere (file);
                break;
            }
            const auto space = candidate.lastIndexOfChar (' ');
            if (space <= 0)
                break;
            candidate = candidate.substring (0, space);
        }
        i = juce::jmax (i, end - 1);
    }
}

bool looksLikeBase64 (const juce::String& text)
{
    const auto t = text.trim();
    return t.length() >= 24 &&
           t.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=.\r\n");
}

void look (const juce::MemoryBlock& block, juce::StringArray& found, int depth);

/** How many bytes the character at `at` takes when it is readable text: printable ASCII, or a whole, valid UTF-8
    sequence of 2 to 4 bytes that fits before `size` (a path can hold any letters); 0 for anything else. Only text
    made of these is turned into a String: JUCE reads past the end of a truncated sequence. */
size_t readableAt (const char* bytes, size_t at, size_t size)
{
    const auto b = (unsigned)(unsigned char)bytes[at];
    if (b >= 0x20 && b < 0x7f)
        return 1;
    const size_t length = (b & 0xe0u) == 0xc0u ? 2 : (b & 0xf0u) == 0xe0u ? 3 : (b & 0xf8u) == 0xf0u ? 4 : 0;
    if (length == 0 || b == 0xc0u || b == 0xc1u || b > 0xf4u || at + length > size)
        return 0;
    for (size_t k = 1; k < length; ++k)
        if (((unsigned)(unsigned char)bytes[at + k] & 0xc0u) != 0x80u)
            return 0;
    return length;
}

/** Bytes as text, when all of them are (readableAt, or whitespace); empty otherwise. */
juce::String asText (const char* bytes, size_t size)
{
    for (size_t i = 0; i < size;)
    {
        if (bytes[i] == '\n' || bytes[i] == '\r' || bytes[i] == '\t' || (bytes[i] == 0 && i + 1 == size))
        {
            ++i;
            continue;
        }
        const auto step = readableAt (bytes, i, size);
        if (step == 0)
            return {};
        i += step;
    }
    return juce::String::fromUTF8 (bytes, (int)size);
}

/** Base64 text decoded: JUCE's own form ("size.chars", MemoryBlock::toBase64Encoding, as hosts built on JUCE
    write a plugin's state in their XML) or the standard one. */
bool decodeBase64 (const juce::String& text, juce::MemoryBlock& out)
{
    const auto t = text.trim().removeCharacters ("\r\n");
    if (t.upToFirstOccurrenceOf (".", false, false).containsOnly ("0123456789") && t.containsChar ('.'))
        return out.fromBase64Encoding (t) && out.getSize() > 0;
    juce::MemoryOutputStream stream (out, false);
    return juce::Base64::convertFromBase64 (stream, t) && stream.getDataSize() > 0;
}

bool isBase64Char (char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' ||
           c == '=';
}

/** Standard base64 inside other text, as a plugin's data in an LV2 host's preset (Turtle, its lines 76 long):
    each long run of base64 characters, across line breaks, decoded and looked into. */
void lookInBase64Runs (const juce::String& text, juce::StringArray& found, int depth)
{
    const auto* bytes = text.toRawUTF8();
    const auto size = text.getNumBytesAsUTF8();
    for (size_t i = 0; i < size;)
    {
        if (! isBase64Char (bytes[i]))
        {
            ++i;
            continue;
        }
        juce::MemoryOutputStream run;
        auto end = i;
        for (; end < size && (isBase64Char (bytes[end]) || bytes[end] == '\n' || bytes[end] == '\r'); ++end)
            if (isBase64Char (bytes[end]))
                run.writeByte (bytes[end]);
        if (run.getDataSize() >= 64)
        {
            juce::MemoryOutputStream decoded;
            if (juce::Base64::convertFromBase64 (decoded, run.toString()) && decoded.getDataSize() > 0)
                look (decoded.getMemoryBlock(), found, depth + 1);
        }
        i = end;
    }
}

/** Text that may be base64, or hold some: looked into as well as read. */
void lookInText (const juce::String& text, juce::StringArray& found, int depth)
{
    pathsInText (text, found);
    if (looksLikeBase64 (text))
    {
        if (juce::MemoryBlock decoded; decodeBase64 (text, decoded))
            look (decoded, found, depth + 1);
    }
    else if (depth < deepest)
        lookInBase64Runs (text, found, depth);
}

void lookInXml (const juce::XmlElement& xml, juce::StringArray& found, int depth)
{
    for (int i = 0; i < xml.getNumAttributes(); ++i)
        lookInText (xml.getAttributeValue (i), found, depth);
    for (auto* child : xml.getChildIterator())
    {
        if (child->isTextElement())
            lookInText (child->getText(), found, depth);
        else
            lookInXml (*child, found, depth);
    }
}

void look (const juce::MemoryBlock& block, juce::StringArray& found, int depth)
{
    if (depth > deepest || block.getSize() == 0)
        return;
    const auto* bytes = static_cast<const char*> (block.getData());
    const auto size = block.getSize();

    // A host's binary XML (JUCE's copyXmlToBinary: a magic number, the size, then the text).
    if (size > 8 && juce::ByteOrder::littleEndianInt (bytes) == 0x21324356)
    {
        const auto length = juce::jmin ((size_t)juce::ByteOrder::littleEndianInt (bytes + 4), size - 8);
        if (auto xml = juce::parseXML (asText (bytes + 8, length)))
        {
            lookInXml (*xml, found, depth);
            return;
        }
    }
    // XML text.
    size_t first = 0;
    while (first < size && juce::CharacterFunctions::isWhitespace ((juce::juce_wchar)(unsigned char)bytes[first]))
        ++first;
    if (first < size && bytes[first] == '<' && size < largestXml)
        if (auto xml = juce::parseXML (asText (bytes, size)))
        {
            lookInXml (*xml, found, depth);
            return;
        }
    // Anything else: the readable runs in it (binary data with strings inside, JSON, a plugin's own text), its
    // lines together (base64 can run across them).
    const auto inRun = [bytes, size] (size_t at) -> size_t
    { return bytes[at] == '\n' || bytes[at] == '\r' || bytes[at] == '\t' ? 1 : readableAt (bytes, at, size); };
    for (size_t i = 0; i < size;)
    {
        if (readableAt (bytes, i, size) == 0)
        {
            ++i;
            continue;
        }
        auto end = i;
        while (end < size && end - i < longestRun)
            if (const auto step = inRun (end); step > 0 && end + step - i <= longestRun)
                end += step;
            else
                break;
        if (end - i >= 4)
            lookInText (juce::String::fromUTF8 (bytes + i, (int)(end - i)), found, depth);
        i = end;
    }
}
} // namespace

juce::StringArray filesNamedIn (const juce::MemoryBlock& state)
{
    juce::StringArray found;
    look (state, found, 0);
    return found;
}

InstrumentBank fromState (const juce::MemoryBlock& state)
{
    const auto files = filesNamedIn (state);
    if (files.isEmpty())
        return {};
    return { files.joinIntoString ("\n"),
             files[0].fromLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf (".", false, false) };
}

InstrumentBank fromStateFile (const juce::File& state)
{
    juce::MemoryBlock block;
    if (state == juce::File() || ! state.loadFileAsData (block))
        return {};
    return fromState (block);
}

InstrumentBank named (const juce::String& name)
{
    const auto n = name.trim();
    if (n.isEmpty())
        return {};
    return { "named:" + n, n };
}

InstrumentBank fromProgram (const juce::String& programName)
{
    const auto n = programName.trim();
    if (n.isEmpty())
        return {};
    return { "program:" + n, n };
}

InstrumentBank of (Session& session, const model::Channel& channel)
{
    if (channel.bank.trim().isNotEmpty())
        return named (channel.bank);
    if (! channel.instrument)
        return {};
    auto* plugin =
        dynamic_cast<tracktion::ExternalPlugin*> (session.getAdapter().getDevicePlugin (channel.instrument->id));
    auto* instance = plugin != nullptr ? plugin->getAudioPluginInstance() : nullptr;
    if (instance == nullptr)
        return {};
    juce::MemoryBlock state;
    instance->getStateInformation (state);
    if (auto bank = fromState (state); bank.isKnown())
        return bank;
    if (instance->getNumPrograms() > 1)
        return fromProgram (instance->getProgramName (instance->getCurrentProgram()));
    return {};
}

std::array<InstrumentProfiles::Key, 128> keyNamesIn (const InstrumentBank& bank)
{
    std::array<InstrumentProfiles::Key, 128> keys {};
    const auto name = [&] (int key, juce::String said)
    {
        said = said.replaceCharacters ("_", " ").trim();
        if (key < 0 || key > 127 || said.isEmpty() || pluginkeys::isNoteName (said))
            return;
        auto& k = keys[(size_t)key];
        if (k.job == InstrumentProfiles::Job::unknown) // the first file that names a key wins
            k = { InstrumentProfiles::Job::plays, said, InstrumentProfiles::Source::manual };
    };
    const auto numberIn = [] (const juce::XmlElement& e) -> int
    {
        for (const auto* attribute : { "note", "key", "pitch", "midinote" })
            if (e.hasAttribute (attribute))
            {
                const auto text = e.getStringAttribute (attribute).trim();
                if (text.isNotEmpty() && text.containsOnly ("0123456789"))
                    return text.getIntValue();
            }
        return -1;
    };
    const std::function<void (const juce::XmlElement&)> walk = [&] (const juce::XmlElement& e)
    {
        if (const auto key = numberIn (e); key >= 0)
            for (const auto* attribute : { "name", "instr", "instrument", "label" })
                if (e.hasAttribute (attribute))
                {
                    name (key, e.getStringAttribute (attribute));
                    break;
                }
        for (const auto* child : e.getChildIterator())
            walk (*child);
    };
    for (const auto& path : juce::StringArray::fromLines (bank.id))
    {
        if (! juce::File::isAbsolutePath (path))
            continue; // a bank the user named, or a program's name: no files
        const juce::File file (path);
        if (! file.existsAsFile() || file.getSize() > (juce::int64)4 * 1024 * 1024)
            continue;
        const auto text = file.loadFileAsString();
        if (text.trimStart().startsWithChar ('<'))
            if (const auto xml = juce::parseXML (text))
            {
                walk (*xml);
                continue;
            }
        for (const auto& line : juce::StringArray::fromLines (text))
        {
            const auto at = line.indexOfIgnoreCase ("label_key");
            if (at < 0)
                continue;
            const auto rest = line.substring (at + 9);
            const auto number = rest.upToFirstOccurrenceOf ("=", false, false).trim();
            if (number.isNotEmpty() && number.containsOnly ("0123456789") && rest.containsChar ('='))
                name (number.getIntValue(), rest.fromFirstOccurrenceOf ("=", false, false));
        }
    }
    return keys;
}

juce::var keysForAgents (const InstrumentProfiles& profiles, const juce::String& instrument, const InstrumentBank& bank)
{
    if (const auto profile = profiles.get (instrument, bank))
        return InstrumentProfiles::describeForAgents (*profile);
    if (! profiles.byBank (instrument))
        return {};
    auto* o = new juce::DynamicObject();
    o->setProperty ("bank", bank.isKnown() ? bank.name : juce::String ("not known"));
    o->setProperty ("learned", false);
    o->setProperty ("note", bank.isKnown()
                                ? "what this instrument's keys do depends on the bank it plays, and this bank isn't "
                                  "learned yet: any key may play (learn it with learn_instrument)"
                                : "what this instrument's keys do depends on the bank it plays, and Spinus can't "
                                  "tell which bank this channel plays: any key may play (the user can name it: "
                                  "channel.set bank)");
    return juce::var (o);
}

namespace
{
/** The modes of a profile in a few words: name, what it suits, the keys that play. */
juce::Array<juce::var> modesInShort (const InstrumentProfiles::Profile& profile)
{
    juce::Array<juce::var> modes;
    for (const auto& mode : profile.modes)
    {
        auto* m = new juce::DynamicObject();
        m->setProperty ("name", mode.name);
        if (mode.goodFor.isNotEmpty())
            m->setProperty ("goodFor", mode.goodFor);
        if (const auto keys = mode.playable())
            m->setProperty ("plays", keys->describe());
        if (mode.enter.isNotEmpty())
            m->setProperty ("enter", mode.enter);
        if (mode.enterKey >= 0)
            m->setProperty ("enterKey", keyName (mode.enterKey));
        // The switch keys that have a name of their own (from the manual, the plugin or the user): what an agent
        // can ask for by name. Those only heard to change something say nothing worth listing here.
        juce::StringArray switches;
        for (int n = 0; n < 128; ++n)
            if (const auto& key = mode.keys[(size_t)n];
                key.job == InstrumentProfiles::Job::switches && key.what.isNotEmpty() &&
                key.source != InstrumentProfiles::Source::probing && n != mode.enterKey)
                switches.addIfNotAlreadyThere (key.what + " (" + keyName (n) + ")");
        if (! switches.isEmpty())
            m->setProperty ("switches", switches.joinIntoString (", "));
        modes.add (juce::var (m));
    }
    return modes;
}

/** In the short list, where an instrument's notes on how to play would make it long: that there are some. */
const char* const notesHint = "there are notes on how to play it: read them with 'keys': true (narrow with 'find')";

bool hasWords (const juce::String& text, const juce::StringArray& words)
{
    const auto hay = text.toLowerCase();
    for (const auto& w : words)
        if (! hay.contains (w))
            return false;
    return true;
}
} // namespace

juce::var learnedForAgents (const InstrumentProfiles& profiles, Session& session, const juce::String& find,
                            bool withKeys)
{
    const auto words = juce::StringArray::fromTokens (find.toLowerCase(), true);
    juce::Array<juce::var> learned;
    std::set<juce::String> listed;
    for (const auto& entry : session.getDeviceList().getEntries())
    {
        if (! entry.instrument || ! entry.available)
            continue;
        const auto key = InstrumentPresets::libraryOf (entry.device);
        if ((! profiles.hasOwn (key) && wingfret::profileKey (key).isEmpty()) || ! listed.insert (key).second)
            continue;
        const auto profile = profiles.get (key);
        if (! profile.has_value())
            continue;
        const auto instrumentFits = hasWords (entry.name + " " + entry.maker, words);

        juce::DynamicObject::Ptr o = new juce::DynamicObject(); // freed when left out below
        o->setProperty ("instrument", entry.name);
        auto device = model::deviceToJson (entry.device);
        if (auto* d = device.getDynamicObject())
        {
            d->removeProperty ("id");
            d->removeProperty ("bypassed");
        }
        o->setProperty ("device", device);
        if (! profile->byBank)
        {
            if (! instrumentFits)
                continue;
            o->setProperty ("modes", modesInShort (*profile));
            if (withKeys)
            {
                if (auto keys = InstrumentProfiles::describeForAgents (*profile); ! keys.isVoid())
                    o->setProperty ("keys", keys);
            }
            else if (profile->hasHowToPlay())
                o->setProperty ("howToPlay", notesHint);
            learned.add (juce::var (o.get()));
            continue;
        }

        // A sample player: the banks learned for it, those that load by name first.
        auto banks = profiles.banksOf (key);
        const auto loads = [&] (const InstrumentBank& bank)
        { return profiles.bankSoundFile (InstrumentProfiles::keyForBank (key, bank)).existsAsFile(); };
        std::stable_sort (banks.begin(), banks.end(),
                          [&] (const auto& a, const auto& b) { return loads (a) && ! loads (b); });
        juce::Array<juce::var> list;
        std::set<juce::String> names;
        for (const auto& bank : banks)
        {
            if (! (instrumentFits || hasWords (bank.name, words)) || ! names.insert (bank.name.toLowerCase()).second)
                continue;
            auto* b = new juce::DynamicObject();
            b->setProperty ("bank", bank.name);
            if (loads (bank))
                b->setProperty ("preset", juce::String (InstrumentProfiles::bankCategory) + "/" + bank.name);
            else
                b->setProperty ("note", "learned before Spinus kept a bank's sound: it can't be loaded by name "
                                        "(the user loads it in the plugin's window, or learns it again)");
            if (const auto own = profiles.get (key, bank))
            {
                if (! own->modes.empty())
                    if (const auto keys = own->modes.front().playable())
                        b->setProperty ("plays", keys->describe());
                if (withKeys)
                {
                    if (auto keys = InstrumentProfiles::describeForAgents (*own); ! keys.isVoid())
                        b->setProperty ("keys", keys);
                }
                else if (own->hasHowToPlay())
                    b->setProperty ("howToPlay", notesHint);
            }
            list.add (juce::var (b));
        }
        if (list.isEmpty())
            continue;
        o->setProperty ("banks", list);
        learned.add (juce::var (o.get()));
    }
    return learned;
}

juce::var learnedInShort (const InstrumentProfiles& profiles, Session& session)
{
    juce::Array<juce::var> learned;
    const auto all = learnedForAgents (profiles, session);
    if (const auto* list = all.getArray())
        for (const auto& one : *list)
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject(); // freed when left out below
            o->setProperty ("instrument", one["instrument"]);
            if (const auto* banks = one["banks"].getArray())
            {
                juce::Array<juce::var> names;
                for (const auto& bank : *banks)
                    if (bank.hasProperty ("preset"))
                        names.add (bank["bank"]);
                if (names.isEmpty())
                    continue; // a sample player none of whose banks loads by name: nothing to choose
                o->setProperty ("banks", names);
            }
            learned.add (juce::var (o.get()));
        }
    return learned;
}

std::optional<InstrumentProfiles::Profile> forChannel (const InstrumentProfiles& profiles, Session& session,
                                                       const model::Channel& channel)
{
    if (! channel.instrument)
        return {};
    const auto key = InstrumentPresets::libraryOf (*channel.instrument);
    auto profile = profiles.get (key);
    if (profile && profile->byBank)
        return profiles.get (key, of (session, channel));
    if (! profile || profiles.hasOwn (key) || wingfret::profileKey (key).isEmpty())
        return profile;

    auto* plugin =
        dynamic_cast<tracktion::ExternalPlugin*> (session.getAdapter().getDevicePlugin (channel.instrument->id));
    if (auto* instance = plugin != nullptr ? plugin->getAudioPluginInstance() : nullptr)
        wingfret::select (*profile, wingfret::readSettings (*instance));
    return profile;
}

juce::var keysForAgents (const InstrumentProfiles& profiles, Session& session, const model::Channel& channel)
{
    if (! channel.instrument)
        return {};
    const auto instrument = InstrumentPresets::libraryOf (*channel.instrument);
    if (profiles.byBank (instrument))
        return keysForAgents (profiles, instrument, of (session, channel));
    if (const auto profile = forChannel (profiles, session, channel))
        return InstrumentProfiles::describeForAgents (*profile);
    return {};
}

} // namespace spinus::instrumentbanks
