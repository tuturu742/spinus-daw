#include <catch2/catch_test_macros.hpp>

#include "commands/CommandRegistry.h"
#include "engine/BundledDevices.h"
#include "engine/DeviceFactory.h"
#include "engine/EngineHost.h"
#include "session/ProjectDocument.h"
#include "ui/ColourMenu.h"
#include "ui/MainView.h"
#include "ui/Palette.h"
#include "ui/Theme.h"
#include "../model/ExampleProject.h"

#include <regex>

using namespace spinus;
using namespace spinus::ui;

namespace
{
const juce::File sourceRoot() { return juce::File (SPINUS_TEST_FILES_DIR).getParentDirectory(); }

/** What the colour check reports for a line: the kinds of literal colour in it. */
juce::StringArray literalColoursIn (const juce::String& line)
{
    // Comments are not code.
    const auto code = line.upToFirstOccurrenceOf ("//", false, false).toStdString();
    static const std::pair<const char*, std::regex> kinds[] = {
        { "a hex colour", std::regex (R"(0x[0-9a-fA-F]{8}\b)") },
        { "juce::Colour (numbers)", std::regex (R"(\bColour\s*[({]\s*[0-9(])") },
        { "a named juce::Colours", std::regex (R"(\bColours::(?!transparentBlack\b|transparentWhite\b)\w+)") },
        { "Colour::from...", std::regex (R"(\bColour::from(RGB|RGBA|HSV|HSL|FloatRGBA|String)\b)") },
        { "Colour::greyLevel", std::regex (R"(\bColour::greyLevel\b)") },
    };
    juce::StringArray found;
    for (const auto& [kind, pattern] : kinds)
        if (std::regex_search (code, pattern))
            found.add (kind);
    return found;
}

struct Allowed
{
    juce::String file, snippet, reason;
    bool used = false;
};

/** src/ui/colour-allowlist.txt: "File.cpp | text on the line | why". */
std::vector<Allowed> readAllowList()
{
    std::vector<Allowed> list;
    juce::StringArray lines;
    sourceRoot().getChildFile ("src/ui/colour-allowlist.txt").readLines (lines);
    for (auto& line : lines)
    {
        if (line.trim().isEmpty() || line.trim().startsWith ("#"))
            continue;
        juce::StringArray parts;
        parts.addTokens (line, "|", {});
        REQUIRE (parts.size() == 3);
        list.push_back ({ parts[0].trim(), parts[1].trim(), parts[2].trim() });
        REQUIRE (list.back().reason.isNotEmpty());
    }
    return list;
}

float contrastOnto (juce::Colour text, juce::Colour background)
{
    return palette::contrast (background.overlaidWith (text), background);
}
} // namespace

TEST_CASE ("The UI draws only palette colours", "[palette][ui]")
{
    // The palette is Theme.cpp (theme roles), Palette.h (fixed colours) and ColourMenu.h (the colours a user
    // picks). Anywhere else in src/ui a literal colour needs an entry in src/ui/colour-allowlist.txt with a
    // reason (docs/dev/colours.md).
    const juce::StringArray palette { "Theme.cpp", "Palette.h", "ColourMenu.h" };
    auto allowed = readAllowList();
    juce::StringArray problems;
    for (const auto& file :
         sourceRoot().getChildFile ("src/ui").findChildFiles (juce::File::findFiles, true, "*.cpp;*.h"))
    {
        if (palette.contains (file.getFileName()))
            continue;
        juce::StringArray lines;
        file.readLines (lines);
        for (int i = 0; i < lines.size(); ++i)
        {
            const auto kinds = literalColoursIn (lines[i]);
            if (kinds.isEmpty())
                continue;
            const auto name =
                file.getRelativePathFrom (sourceRoot().getChildFile ("src/ui")).replaceCharacter ('\\', '/');
            auto entry = std::find_if (allowed.begin(), allowed.end(), [&] (const Allowed& a)
                                       { return a.file == name && lines[i].contains (a.snippet); });
            if (entry != allowed.end())
                entry->used = true;
            else
                problems.add ("src/ui/" + name + ":" + juce::String (i + 1) + ": " + kinds.joinIntoString (", ") +
                              ": " + lines[i].trim());
        }
    }
    for (const auto& a : allowed)
        if (! a.used)
            problems.add ("colour-allowlist.txt: nothing matches '" + a.file + " | " + a.snippet + "'");

    INFO ("Use a theme role (Theme::of (*this).get (\"...\")) or a palette:: colour instead, see "
          "docs/dev/colours.md:\n"
          << problems.joinIntoString ("\n"));
    CHECK (problems.isEmpty());
}

TEST_CASE ("The check finds literal colours", "[palette][ui]")
{
    CHECK (literalColoursIn ("g.setColour (juce::Colour (0xff6ccf6a));").contains ("a hex colour"));
    CHECK (literalColoursIn ("g.setColour (juce::Colours::white);").contains ("a named juce::Colours"));
    CHECK (literalColoursIn ("const juce::Colour c { 0xff112233 };").contains ("a hex colour"));
    CHECK (literalColoursIn ("auto c = juce::Colour::fromRGB (1, 2, 3);").contains ("Colour::from..."));
    CHECK (literalColoursIn ("auto c = juce::Colour ((juce::uint8) 1, 2, 3);").contains ("juce::Colour (numbers)"));
    CHECK (literalColoursIn ("list.setColour (id, juce::Colours::transparentBlack);").isEmpty());
    CHECK (literalColoursIn ("g.setColour (theme.get (\"text\")); // not juce::Colours::white").isEmpty());
    CHECK (literalColoursIn ("playlist->setLaneColour (0, ColourMenu::named (\"Blue\").getARGB());").isEmpty());
    CHECK (literalColoursIn ("juce::Colour (channel.colour)").isEmpty());
}

TEST_CASE ("Theme text is readable", "[palette][ui]")
{
    // WCAG AA: body text at least 4.5:1 against what it is drawn on.
    const auto theme = Theme::dark();
    {
        for (const auto* text : { "text", "textDim", "dangerText" })
            for (const auto* surface : { "background", "panel", "panelHeader" })
            {
                INFO (theme.getName() << ": " << text << " on " << surface);
                CHECK (contrastOnto (theme.get (text), theme.get (surface)) >= 4.5f);
            }
        INFO (theme.getName());
        CHECK (contrastOnto (theme.get ("textDim"), theme.get ("hintBar")) >= 4.5f);
        CHECK (contrastOnto (theme.get ("dangerText"), theme.get ("dangerSurface")) >= 4.5f);
        CHECK (contrastOnto (theme.get ("text"), theme.get ("panelHeader")) >= 4.5f); // buttons
        SpinusLookAndFeel lf { theme };
        CHECK (contrastOnto (lf.findColour (juce::TextButton::textColourOnId),
                             lf.findColour (juce::TextButton::buttonOnColourId)) >= 4.5f); // a button that is on
        CHECK (contrastOnto (lf.findColour (juce::PopupMenu::highlightedTextColourId),
                             lf.findColour (juce::PopupMenu::highlightedBackgroundColourId)) >= 4.5f); // menu item
        CHECK (contrastOnto (lf.findColour (juce::PopupMenu::textColourId),
                             lf.findColour (juce::PopupMenu::backgroundColourId)) >= 4.5f);
        CHECK (contrastOnto (palette::textOn (theme.get ("accentAlt")), theme.get ("accentAlt")) >= 4.5f);
    }
}

TEST_CASE ("Names on the colours a user picks are readable", "[palette][ui]")
{
    // The user's colours are theirs, so the name's colour adapts: ink or paper, whichever stands out more. A
    // mid colour (red, blue, brown) cannot reach 4.5:1 with any text colour; these names are bold and short.
    const auto theme = Theme::dark();
    for (const auto& choice : ColourMenu::getChoices())
    {
        const juce::Colour colour (choice.argb);
        for (const auto& surface : { colour, ColourMenu::tint (theme.get ("panelHeader"), colour),
                                     theme.get ("panel").interpolatedWith (colour, 0.85f) })
        {
            INFO (choice.name << " " << surface.toDisplayString (false));
            CHECK (palette::contrast (palette::textOn (surface), surface) >= 4.0f);
        }
    }
    // The pick is the better of the two.
    CHECK (palette::textOn (juce::Colour (0xffd8c04a)) == juce::Colour (palette::ink));
    CHECK (palette::textOn (juce::Colour (0xff3d4450)) == juce::Colour (palette::paper));
    CHECK (palette::contrast (juce::Colours::black, juce::Colours::white) > 20.9f);
}

TEST_CASE ("The family colours are the ones the spinus skill tells agents", "[palette][ui]")
{
    juce::StringArray lines;
    sourceRoot().getChildFile ("skills/spinus/SKILL.md").readLines (lines);
    for (const auto& family : palette::families)
    {
        INFO (family.name);
        const auto row =
            "| " + juce::String (family.name) + " | " + family.name + " | `" + ColourMenu::toText (family.argb) + "` |";
        CHECK (std::any_of (lines.begin(), lines.end(), [&] (const juce::String& l) { return l.trim() == row; }));
    }
}

TEST_CASE ("Palette swatch for the colour guide", "[.screenshot][palette]")
{
    // docs/dev/images/palette.png: every theme role (dark theme), the colours a user picks, the family colours.
    const auto theme = Theme::dark();
    constexpr int rowHeight = 26, columnWidth = 300, swatch = 40;
    const auto& roles = Theme::roles();
    const auto rows = juce::jmax (roles.size(), (int)ColourMenu::getChoices().size(), (int)palette::families.size());
    juce::Image image (juce::Image::ARGB, 3 * columnWidth, 40 + rows * rowHeight + 10, true);
    juce::Graphics g (image);
    g.fillAll (theme.get ("background"));

    const auto row = [&] (int column, int index, juce::Colour colour, const juce::String& name)
    {
        const auto y = 40 + index * rowHeight;
        const auto x = 12 + column * columnWidth;
        g.setColour (colour);
        g.fillRoundedRectangle ((float)x, (float)y + 3.0f, (float)swatch, (float)rowHeight - 6.0f, 3.0f);
        g.setColour (theme.get ("border"));
        g.drawRoundedRectangle ((float)x, (float)y + 3.0f, (float)swatch, (float)rowHeight - 6.0f, 3.0f, 1.0f);
        g.setColour (theme.get ("text"));
        g.setFont (juce::FontOptions (13.0f));
        g.drawText (name, x + swatch + 8, y, 140, rowHeight, juce::Justification::centredLeft);
        g.setColour (theme.get ("textDim"));
        g.setFont (juce::FontOptions (12.0f));
        g.drawText ("#" + colour.toDisplayString (false).toLowerCase(), x + swatch + 150, y, 90, rowHeight,
                    juce::Justification::centredLeft);
    };
    g.setColour (theme.get ("text"));
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    for (const auto& [column, title] : { std::pair { 0, "Theme roles (dark)" }, std::pair { 1, "Colour menu" },
                                         std::pair { 2, "Families (agents)" } })
        g.drawText (title, 12 + column * columnWidth, 8, columnWidth, 24, juce::Justification::centredLeft);
    for (int i = 0; i < roles.size(); ++i)
        row (0, i, theme.get (roles[i]), roles[i]);
    for (size_t i = 0; i < ColourMenu::getChoices().size(); ++i)
        row (1, (int)i, juce::Colour (ColourMenu::getChoices()[i].argb), ColourMenu::getChoices()[i].name);
    for (size_t i = 0; i < palette::families.size(); ++i)
        row (2, (int)i, juce::Colour (palette::families[i].argb), palette::families[i].name);

    const auto file = sourceRoot().getChildFile ("docs/dev/images/palette.png");
    REQUIRE (file.getParentDirectory().createDirectory().wasOk());
    file.deleteFile();
    juce::FileOutputStream stream (file);
    REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
}

TEST_CASE ("Colours in use, for before and after pictures", "[.screenshot][palette-shots]")
{
    // Writes compose.png, arrange.png and mix.png to SPINUS_SHOT_DIR: a song with channels, patterns and
    // tracks in light, mid and dark colours, a soloed track, record armed.
    const auto out = juce::File (juce::SystemStats::getEnvironmentVariable ("SPINUS_SHOT_DIR", {}));
    if (out == juce::File())
        SKIP ("set SPINUS_SHOT_DIR");
    REQUIRE (out.createDirectory().wasOk());

    auto p = test::makeExample();
    p.channels[0].colour = ColourMenu::named ("Yellow").getARGB();
    p.channels[1].colour = ColourMenu::named ("Cyan").getARGB(); // Surge XT: missing here
    for (const auto* name : { "Lime", "Cyan", "Indigo" })
    {
        auto channel = p.channels[0];
        channel.id = p.allocateId<model::ChannelId>();
        channel.instrument.value().id = p.allocateId<model::DeviceId>();
        channel.name = name;
        channel.colour = ColourMenu::named (name).getARGB();
        p.channels.push_back (channel);
    }
    p.playlist.lanes[0].colour = ColourMenu::named ("Yellow").getARGB();
    p.playlist.lanes[1].muted = false;
    auto beat = p.patterns[0];
    for (const auto* name : { "Slate", "Yellow", "Indigo", "Cyan" })
    {
        auto pattern = beat;
        pattern.id = p.allocateId<model::PatternId>();
        pattern.name = name;
        pattern.colour = ColourMenu::named (name).getARGB();
        p.patterns.push_back (pattern);
        model::Lane lane { p.allocateId<model::LaneId>(), name, pattern.colour, false };
        lane.solo = juce::String (name) == "Indigo";
        p.playlist.lanes.push_back (lane);
        p.playlist.clips.push_back (
            { p.allocateId<model::ClipId>(), lane.id, 0, pattern.length, false, model::PatternClip { pattern.id, 0 } });
        p.playlist.clips.push_back ({ p.allocateId<model::ClipId>(), lane.id, pattern.length, pattern.length, false,
                                      model::PatternClip { pattern.id, 0 } });
    }

    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("spinus-palette-shots-" + juce::Uuid().toString());
    {
        EngineHost host { { .openAudioDevice = false } };
        auto devices = std::make_unique<engine::DefaultDeviceFactory>();
        engine::registerSpinusDevices (*devices, host.getEngine()); // the Sampler; Surge XT stays missing
        Session session (host.getEngine(), std::move (devices));
        session.getHistory().reset (p);
        ProjectDocument document (session, root.getChildFile ("settings"));
        MainView view (session, &document);
        view.setMessageBoxHandler ([] (const juce::MessageBoxOptions&, const std::function<void (int)>&) {});
        view.setSize (1280, 800);
        juce::String error;
        auto rename = commands::CommandRegistry::get().create (
            "pattern.set",
            juce::JSON::parse (R"({"pattern": )" + juce::String (beat.id.value) + R"(, "name": "Beat 2"})"), error);
        REQUIRE (rename != nullptr);
        REQUIRE (session.getHistory().perform (std::move (rename)).wasOk());
        session.setRecordArmed (true);
        session.setSelectedChannel (p.channels[2].id);

        for (const auto* layout : { "Compose", "Arrange", "Mix" })
        {
            REQUIRE (view.useLayout (layout));
            view.getCommandManager().commandStatusChanged();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
            const auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
            const auto file = out.getChildFile (juce::String (layout).toLowerCase() + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            REQUIRE (juce::PNGImageFormat().writeImageToStream (image, stream));
        }

        // menu.png: a menu as Spinus draws it, the second item under the mouse.
        auto& lf = dynamic_cast<SpinusLookAndFeel&> (view.getLookAndFeel());
        juce::Image menu (juce::Image::ARGB, 220, 4 * 26 + 8, true);
        {
            juce::Graphics g (menu);
            lf.drawPopupMenuBackground (g, menu.getWidth(), menu.getHeight());
            const char* items[] = { "New pattern", "Clone", "Rename...", "Delete" };
            for (int i = 0; i < 4; ++i)
                lf.drawPopupMenuItem (g, { 0, 4 + i * 26, menu.getWidth(), 26 }, false, true, i == 1, i == 0, false,
                                      items[i], i == 2 ? "F2" : "", nullptr, nullptr);
        }
        const auto file = out.getChildFile ("menu.png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (menu, stream));
    }
    root.deleteRecursively();
}
