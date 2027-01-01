#include "Playlist.h"
#include "Palette.h"
#include "dsp/slicer/Slicing.h"
#include "AskForName.h"
#include "ColourMenu.h"
#include "engine/Beats.h"

#include "dsp/sampler/SamplerProcessor.h"
#include "model/Automation.h"
#include "model/ModelJson.h"
#include "model/Tempo.h"
#include "project/AudioImport.h"
#include "session/AudioImports.h"
#include "session/MissingAudio.h"
#include "project/ProjectFiles.h"

#include "Browser.h"
#include "Theme.h"
#include "commands/CommandRegistry.h"

namespace spinus::ui
{

namespace
{
const Theme& themeOf (const juce::Component& c)
{
    static const Theme fallback = Theme::dark();
    auto* lf = dynamic_cast<SpinusLookAndFeel*> (&c.getLookAndFeel());
    return lf != nullptr ? lf->getTheme() : fallback;
}

/** A clip's name and signs: readable on the clip's colour, drawn at `alpha` over the panel. */
juce::Colour clipTextOn (const Theme& theme, juce::Colour colour, float alpha)
{
    return palette::textOn (theme.get ("panel").interpolatedWith (colour.withAlpha (1.0f), alpha));
}

juce::var object (std::initializer_list<std::pair<const char*, juce::var>> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items)
        o->setProperty (k, v);
    return juce::var (o);
}

model::Ticks barTicks (const model::Project& p)
{
    const auto& sig = p.settings.timeSignature;
    return model::ticksPerQuarterNote * 4 * sig.numerator / juce::jmax (1, sig.denominator);
}

/** The grid choices: name and ticks (-1: the song's bar, 0: none). */
const std::pair<const char*, model::Ticks> snapChoices[] = {
    { "Bar", -1 },
    { "Beat", model::ticksPerQuarterNote },
    { "1/2 beat", model::ticksPerQuarterNote / 2 },
    { "1/4 beat (step)", model::ticksPerQuarterNote / 4 },
    { "1/3 beat (triplet)", model::ticksPerQuarterNote / 3 },
    { "No grid", 0 },
};
} // namespace

//==============================================================================
class Playlist::Lanes final : public juce::Component, private juce::Timer
{
public:
    explicit Lanes (Playlist& p) : playlist (p) { setWantsKeyboardFocus (true); }

    juce::Rectangle<float> clipBounds (int row, model::Ticks start, model::Ticks length) const
    {
        const auto x = playlist.tickToX (start);
        return { x, (float)(row * playlist.rowHeight - playlist.scrollY) + 1.0f,
                 juce::jmax (4.0f, playlist.tickToX (start + length) - x - 1.0f), (float)playlist.rowHeight - 2.0f };
    }

    /** For a lane in a folded group: the row of the folded group it is shown in, or -1. */
    int rowOfFoldedGroup (model::LaneId lane) const
    {
        const auto& project = playlist.session.getProject();
        int depth = 0;
        for (const auto* l = project.findLane (lane); l != nullptr && l->group.isValid() && depth < 64;
             l = project.findLane (l->group), ++depth)
            if (const auto row = rowOfLane (l->group); row >= 0)
                return row;
        return -1;
    }

    /** The row a lane is shown on; -1 for one in a folded group. */
    int rowOfLane (model::LaneId lane) const
    {
        const auto& lanes = playlist.session.getProject().playlist.lanes;
        for (size_t i = 0; i < lanes.size(); ++i)
            if (lanes[i].id == lane)
                return playlist.rowOfLaneIndex ((int)i);
        return -1;
    }

    const model::Clip* clipAt (juce::Point<float> p) const
    {
        const auto& clips = playlist.session.getProject().playlist.clips;
        for (auto it = clips.rbegin(); it != clips.rend(); ++it)
            if (clipBounds (rowOfLane (it->lane), it->start, it->length).contains (p))
                return &*it;
        return nullptr;
    }

    void paintClip (juce::Graphics& g, const model::Clip& clip, juce::Rectangle<float> r, bool ghost)
    {
        if (std::holds_alternative<model::AudioClip> (clip.content))
            paintAudioClip (g, clip, r, ghost);
        else if (std::holds_alternative<model::AutomationClip> (clip.content))
            paintAutomationClip (g, clip, r, ghost);
        else if (std::holds_alternative<model::PatternClip> (clip.content))
            paintPatternClip (g, clip, r, ghost);
    }

    void paintAudioClip (juce::Graphics& g, const model::Clip& clip, juce::Rectangle<float> r, bool ghost)
    {
        const auto& project = playlist.session.getProject();
        const auto& audio = std::get<model::AudioClip> (clip.content);
        const auto* channel = project.findChannel (audio.channel);
        const auto* lane = project.findLane (clip.lane);
        const bool muted = clip.muted || (lane != nullptr && project.isLaneMuted (lane->id));
        const auto colour = channel != nullptr ? juce::Colour (channel->colour) : themeOf (*this).get ("accentAlt");
        const auto file = playlist.session.resolveAudioFile (audio.file);
        const bool missing = ! file.existsAsFile();
        // A missing file: red, as missing plugins are, with a flat line where the waveform would be.
        const auto fill = missing ? themeOf (*this).get ("danger") : colour;

        g.setColour (fill.withAlpha (ghost ? 0.4f : muted ? 0.3f : 0.75f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (fill.darker (0.6f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);

        const auto name = file.getFileNameWithoutExtension().isNotEmpty() ? file.getFileNameWithoutExtension()
                                                                          : juce::String ("Audio");
        if (missing)
        {
            const auto area = r.reduced (1.0f, 14.0f).withTrimmedBottom (-12.0f);
            g.setColour (palette::shade (0.6f));
            g.fillRect (area.getX(), std::round (area.getCentreY()) - 1.0f, area.getWidth(), 2.0f);
        }
        else if (auto* thumbnail = playlist.getThumbnail (file);
                 thumbnail != nullptr && thumbnail->getTotalLength() > 0.0)
        {
            // The part of the file the clip plays: from its offset, for its length, at its speed; a reversed
            // clip plays the file from the end, so it is drawn mirrored.
            // A tempo change inside the clip is drawn evenly.
            const model::TempoMap tempo (project.settings);
            const auto fileLength = thumbnail->getTotalLength();
            auto fileStart = model::secondsInFile (tempo, clip, audio, 0.0);
            auto fileEnd = model::secondsInFile (tempo, clip, audio, (double)clip.length);
            if (audio.reversed)
                std::tie (fileStart, fileEnd) = std::pair { fileLength - fileEnd, fileLength - fileStart };
            const auto area = r.reduced (1.0f, 14.0f).withTrimmedBottom (-12.0f);
            juce::Graphics::ScopedSaveState state (g);
            if (audio.reversed)
                g.addTransform (juce::AffineTransform::scale (-1.0f, 1.0f, area.getCentreX(), 0.0f));
            g.setColour (palette::shade (0.6f));
            thumbnail->drawChannels (g, area.toNearestInt(), fileStart, fileEnd,
                                     juce::Decibels::decibelsToGain (audio.gainDb));
        }

        // What is changed, after the name: "Vocal  <<  +5  x2".
        juce::StringArray changes;
        if (audio.reversed)
            changes.add (juce::String::fromUTF8 ("\u25c0"));
        if (audio.stretchMode != "off" && audio.stretchMode != "tempo-sync")
        {
            if (const auto st = juce::roundToInt (audio.pitchSemitones); st != 0)
                changes.add ((st > 0 ? "+" : "") + juce::String (st));
            if (std::abs (audio.speed - 1.0) > 0.001)
                changes.add (juce::String::fromUTF8 ("\u00d7") +
                             juce::String (audio.speed, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."));
        }
        g.setColour (clipTextOn (themeOf (*this), fill, ghost ? 0.4f : muted ? 0.3f : 0.75f));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText ((missing ? "Missing: " + name : name) +
                        (changes.isEmpty() ? "" : "   " + changes.joinIntoString ("  ")),
                    r.reduced (4.0f, 1.0f).withHeight (13.0f), juce::Justification::topLeft, true);
    }

    /** Where an automation point is drawn inside its clip's rectangle. */
    juce::Point<float> pointPosition (const model::Clip& clip, const model::AutomationPoint& point,
                                      juce::Rectangle<float> r) const
    {
        const auto area = r.reduced (2.0f, 4.0f).withTrimmedTop (12.0f);
        return { playlist.tickToX (clip.start + point.time), area.getBottom() - point.value * area.getHeight() };
    }

    std::pair<model::Ticks, float> pointAt (const model::Clip& clip, juce::Point<float> p, juce::Rectangle<float> r,
                                            bool free) const
    {
        const auto area = r.reduced (2.0f, 4.0f).withTrimmedTop (12.0f);
        auto time = playlist.xToTick (p.x) - clip.start;
        if (! free)
            time = playlist.snapTicks (time);
        return { juce::jlimit<model::Ticks> (0, clip.length, time),
                 juce::jlimit (0.0f, 1.0f, (area.getBottom() - p.y) / juce::jmax (1.0f, area.getHeight())) };
    }

    /** The point under the mouse (within 6 pixels), or -1. */
    int pointIndexAt (const model::Clip& clip, juce::Point<float> p) const
    {
        const auto* automation = std::get_if<model::AutomationClip> (&clip.content);
        if (automation == nullptr)
            return -1;
        const auto r = clipBounds (rowOfLane (clip.lane), clip.start, clip.length);
        for (size_t i = 0; i < automation->points.size(); ++i)
            if (pointPosition (clip, automation->points[i], r).getDistanceFrom (p) < 6.0f)
                return (int)i;
        return -1;
    }

    void paintAutomationClip (juce::Graphics& g, const model::Clip& clip, juce::Rectangle<float> r, bool ghost)
    {
        const auto& project = playlist.session.getProject();
        const auto& automation = std::get<model::AutomationClip> (clip.content);
        const auto* lane = project.findLane (clip.lane);
        const bool muted = clip.muted || (lane != nullptr && project.isLaneMuted (lane->id));
        const auto colour = themeOf (*this).get ("automation");

        g.setColour (colour.withAlpha (ghost ? 0.3f : muted ? 0.2f : 0.45f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (colour.darker (0.5f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);

        // The curve as it plays (bends included): held flat before the first point and after the last.
        const auto& points = automation.points;
        if (! points.empty())
        {
            juce::Path curve;
            const auto area = r.reduced (2.0f, 4.0f).withTrimmedTop (12.0f);
            const auto steps = juce::jmax (1, (int)(r.getWidth() / 2.0f));
            for (int i = 0; i <= steps; ++i)
            {
                const auto x = r.getX() + r.getWidth() * (float)i / (float)steps;
                const auto t = (double)(playlist.xToTick (x) - clip.start);
                const auto y = area.getBottom() - model::automationValueAt (points, t) * area.getHeight();
                if (i == 0)
                    curve.startNewSubPath (x, y);
                else
                    curve.lineTo (x, y);
            }

            g.setColour (themeOf (*this).get ("text").withAlpha (muted ? 0.4f : 0.9f));
            g.strokePath (curve, juce::PathStrokeType (1.5f));
            for (auto& point : points)
                if (point.time <= clip.length)
                    g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (pointPosition (clip, point, r)));
        }

        g.setColour (clipTextOn (themeOf (*this), colour, ghost ? 0.3f : muted ? 0.2f : 0.45f));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (playlist.session.describeTargetPlace (automation.target), r.reduced (4.0f, 1.0f).withHeight (13.0f),
                    juce::Justification::topLeft, true);
    }

    void paintPatternClip (juce::Graphics& g, const model::Clip& clip, juce::Rectangle<float> r, bool ghost)
    {
        const auto& theme = themeOf (*this);
        const auto& project = playlist.session.getProject();
        const auto& pc = std::get<model::PatternClip> (clip.content);
        const auto* pattern = project.findPattern (pc.pattern);
        const auto* lane = project.findLane (clip.lane);
        const bool muted = clip.muted || (lane != nullptr && project.isLaneMuted (lane->id));
        const auto colour = pattern != nullptr ? juce::Colour (pattern->colour) : theme.get ("accentAlt");

        g.setColour (colour.withAlpha (ghost ? 0.5f : muted ? 0.35f : 0.85f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (colour.darker (0.6f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);

        if (pattern == nullptr)
            return;

        // A small picture of the notes, so patterns can be told apart at a glance.
        int low = 127, high = 0;
        for (auto& [channel, notes] : pattern->notes)
            for (auto& n : notes)
            {
                low = juce::jmin (low, n.pitch);
                high = juce::jmax (high, n.pitch);
            }

        const auto notesArea = r.reduced (3.0f).withTrimmedTop (14.0f);
        g.setColour (palette::shade (0.55f));
        for (auto& [channel, notes] : pattern->notes)
            for (auto& n : notes)
            {
                if (n.start < pc.offset || n.start >= pc.offset + clip.length)
                    continue;
                const auto x = playlist.tickToX (clip.start + n.start - pc.offset);
                const auto w = juce::jmax (1.5f, playlist.tickToX (clip.start + n.start - pc.offset + n.length) - x);
                const auto y =
                    notesArea.getBottom() - 2.0f -
                    (high > low ? (float)(n.pitch - low) / (float)(high - low) : 0.5f) * (notesArea.getHeight() - 2.0f);
                g.fillRect (x, y, juce::jmin (w, r.getRight() - x), 2.0f);
            }

        g.setColour (clipTextOn (themeOf (*this), colour, ghost ? 0.5f : muted ? 0.35f : 0.85f));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (pattern->name, r.reduced (4.0f, 1.0f).withHeight (13.0f), juce::Justification::topLeft, true);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& theme = themeOf (*this);
        const auto& project = playlist.session.getProject();
        const auto w = (float)getWidth(), h = (float)getHeight();

        for (int row = 0, count = playlist.getNumRows(); row < count; ++row)
        {
            const auto y = (float)(row * playlist.rowHeight - playlist.scrollY);
            // Each track faintly in its colour.
            auto background = row % 2 == 0 ? theme.get ("panel") : theme.get ("panel").brighter (0.04f);
            if (const auto index = playlist.laneIndexOfRow (row); index < (int)project.playlist.lanes.size())
                background =
                    ColourMenu::tint (background, juce::Colour (project.playlist.lanes[(size_t)index].colour), 0.10f);
            g.setColour (background);
            g.fillRect (0.0f, y, w, (float)playlist.rowHeight);
            g.setColour (theme.get ("border"));
            g.drawHorizontalLine ((int)(y + (float)playlist.rowHeight) - 1, 0.0f, w);
        }

        const auto bar = barTicks (project);
        const auto grid = playlist.getGridStep();
        for (auto t = (playlist.xToTick (0.0f) / grid) * grid; playlist.tickToX (t) < w; t += grid)
        {
            g.setColour (theme.get ("border").withAlpha (t % bar == 0 ? 1.0f : 0.35f));
            g.drawVerticalLine ((int)playlist.tickToX (t), 0.0f, h);
        }

        // The loop region (right-drag on the ruler), faintly across the tracks.
        if (const auto region = playlist.getShownLoop())
        {
            const auto a = playlist.tickToX (region->start), b = playlist.tickToX (region->end);
            g.setColour (theme.get ("accentAlt").withAlpha (0.08f));
            g.fillRect (juce::Rectangle<float> (a, 0.0f, b - a, h));
            g.setColour (theme.get ("accentAlt").withAlpha (0.6f));
            g.drawVerticalLine ((int)a, 0.0f, h);
            g.drawVerticalLine ((int)b, 0.0f, h);
        }

        // Markers (on the ruler), as faint lines across the tracks.
        g.setColour (theme.get ("accent").withAlpha (0.35f));
        for (auto& marker : project.playlist.markers)
            g.drawVerticalLine ((int)playlist.tickToX (marker.at), 0.0f, h);

        // The playhead usually invalidates only two narrow strips. Skip the rest before looking up
        // tracks, sampling automation curves or drawing notes. Allow for the dots on automation clips.
        const auto dirty = g.getClipBounds().expanded (5).toFloat();
        const bool dragging = mode == Mode::move || mode == Mode::resize;
        for (auto& clip : project.playlist.clips)
        {
            if ((dragging && dragged.contains (clip.id)) || (mode == Mode::erase && erased.contains (clip.id)))
                continue;
            const auto span = clipBounds (0, clip.start, clip.length);
            if (span.getRight() < dirty.getX() || span.getX() > dirty.getRight())
                continue;
            const auto& shown = pointDrag.active && clip.id == pointDrag.id ? pointDrag.clip : clip;
            const auto row = rowOfLane (clip.lane);
            if (row < 0)
            {
                // In a folded group: faintly on the group's row, so the song can still be read.
                if (const auto groupRow = rowOfFoldedGroup (clip.lane); groupRow >= 0)
                    paintClip (g, shown, clipBounds (groupRow, clip.start, clip.length), true);
                continue;
            }
            const auto r = clipBounds (row, clip.start, clip.length);
            if (! g.clipRegionIntersects (r.getSmallestIntegerContainer().expanded (5)))
                continue;
            paintClip (g, shown, r, false);
            if (playlist.selection.contains (clip.id))
            {
                g.setColour (theme.get ("text"));
                g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 2.0f);
            }
        }

        // What the mouse is doing: the clips being moved or resized, a new clip, painted clips.
        for (auto& ghost : ghosts())
        {
            const auto r = clipBounds (ghost.row, ghost.clip.start, ghost.clip.length);
            paintClip (g, ghost.clip, r, true);
            if (playlist.selection.contains (ghost.clip.id))
            {
                g.setColour (theme.get ("text").withAlpha (0.8f));
                g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 2.0f);
            }
        }

        if (mode == Mode::selectBox)
        {
            g.setColour (theme.get ("accent").withAlpha (0.15f));
            g.fillRect (box);
            g.setColour (theme.get ("accent"));
            g.drawRect (box, 1.0f);
        }

        if (mode == Mode::slice)
        {
            const auto [first, last] = sliceRows();
            const auto x = playlist.tickToX (sliceAt);
            g.setColour (theme.get ("danger"));
            g.drawLine (x, (float)(first * playlist.rowHeight - playlist.scrollY), x,
                        (float)((last + 1) * playlist.rowHeight - playlist.scrollY), 2.0f);
        }

        if (playlist.playheadTicks >= 0.0)
        {
            g.setColour (theme.get ("text"));
            g.drawVerticalLine ((int)playlist.tickToX ((model::Ticks)playlist.playheadTicks), 0.0f, h);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto* clip = clipAt (e.position);
        const bool edge =
            clip != nullptr &&
            clipBounds (rowOfLane (clip->lane), clip->start, clip->length).getRight() - e.position.x < 6.0f;
        setMouseCursor (playlist.tool == Tool::slice ? juce::MouseCursor::IBeamCursor
                        : edge                       ? juce::MouseCursor::LeftRightResizeCursor
                        : clip != nullptr            ? juce::MouseCursor::DraggingHandCursor
                                                     : juce::MouseCursor::NormalCursor);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        mode = Mode::none;
        from = e.position;
        delta = {};
        const auto* clip = clipAt (e.position);

        // FL: a left click on a pattern clip makes its pattern the current one, whatever the tool, and the
        // click still does what the tool does (move, resize, slice, select). The toolbar's pattern list, the
        // Channel Rack and the Piano Roll follow it. It is view state, not an undo step.
        if (clip != nullptr && ! e.mods.isPopupMenu())
            if (auto* pc = std::get_if<model::PatternClip> (&clip->content))
                playlist.session.setCurrentPattern (pc->pattern);

        // Automation clips: double-click opens the Automation editor; right-click removes a point, drag
        // moves one.
        if (clip != nullptr && std::holds_alternative<model::AutomationClip> (clip->content) && ! e.mods.isCtrlDown() &&
            ! e.mods.isShiftDown() && playlist.tool != Tool::slice)
        {
            const auto index = pointIndexAt (*clip, e.position);
            if (e.mods.isPopupMenu() && index >= 0)
            {
                playlist.removeAutomationPoint (clip->id, index);
                return;
            }
            if (! e.mods.isPopupMenu() && e.getNumberOfClicks() > 1)
            {
                if (playlist.onOpenAutomationClip)
                    playlist.onOpenAutomationClip (clip->id);
                return;
            }
            if (! e.mods.isPopupMenu() && index >= 0)
            {
                pointDrag = { true, clip->id, index, *clip };
                return;
            }
        }

        // Shift+right-click: the clip's menu.
        if (e.mods.isPopupMenu() && e.mods.isShiftDown() && clip != nullptr)
        {
            showClipMenu (*clip);
            return;
        }

        // The right button deletes every clip it touches (FL).
        if (e.mods.isPopupMenu())
        {
            mode = Mode::erase;
            erased.clear();
            eraseAt (e.position);
            return;
        }

        if (clip != nullptr && e.getNumberOfClicks() > 1 &&
            ! std::holds_alternative<model::AutomationClip> (clip->content))
        {
            // A pattern clip's pattern is current already (above); an audio clip selects the channel it
            // plays through and opens it.
            if (auto* audio = std::get_if<model::AudioClip> (&clip->content))
            {
                playlist.session.setSelectedChannel (audio->channel);
                if (playlist.onOpenAudioClip)
                    playlist.onOpenAudioClip (clip->id);
            }
            return;
        }

        if (e.mods.isCtrlDown() || (playlist.tool == Tool::select && clip == nullptr))
        {
            mode = Mode::selectBox;
            box = {};
            return;
        }

        if (clip != nullptr && e.mods.isShiftDown())
        {
            auto selection = playlist.selection;
            if (! selection.erase (clip->id))
                selection.insert (clip->id);
            playlist.setSelection (selection);
            return;
        }

        if (playlist.tool == Tool::slice)
        {
            mode = Mode::slice;
            sliceAt = snapped (playlist.xToTick (e.position.x), e.mods);
            sliceTo = e.position;
            repaint();
            return;
        }

        if (clip != nullptr)
        {
            // A clip that is not selected moves on its own; a selected one moves the whole selection.
            if (! playlist.selection.contains (clip->id))
                playlist.setSelection ({ clip->id });
            dragged = playlist.selection;
            anchor = *clip;
            mode = clipBounds (rowOfLane (clip->lane), clip->start, clip->length).getRight() - e.position.x < 6.0f
                       ? Mode::resize
                       : Mode::move;
            stretching = mode == Mode::resize && e.mods.isAltDown(); // FL: Alt+drag the end stretches audio
            return;
        }

        // Empty space: the current pattern, placed here (Draw: one, dragged into place; Paint: one after
        // another as far as the mouse goes).
        // A new project has no pattern yet: the first click makes Pattern 1 (one bar) and places it, the way
        // FL Studio starts with one (one undo step with the clip).
        if (! playlist.ensurePattern())
            return;
        playlist.clearSelection();
        mode = playlist.tool == Tool::paint ? Mode::paint : Mode::add;
        addRow = playlist.rowAtY (e.position.y);
        addStart = juce::jmax<model::Ticks> (0, snapped (playlist.xToTick (e.position.x), e.mods));
        addEnd = addStart;
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        lastPosition = e.position;
        lastMods = e.mods;
        dragTo (e.position, e.mods);
        // Near an edge (or past it), the view follows: see timerCallback.
        if (mode != Mode::none && ! isTimerRunning())
            startTimerHz (30);
    }

    /** While something is dragged with the mouse near an edge of the grid or past it, the view scrolls that
        way, faster the further out the mouse is, and what is dragged goes on under the mouse. `from` (where
        the drag started, on screen) moves with the content, so every drag keeps measuring from the same place
        in the song. */
    void timerCallback() override
    {
        if (mode == Mode::none)
        {
            stopTimer();
            return;
        }
        const auto past = [] (float at, float size)
        {
            constexpr float margin = 24.0f;
            const auto out = at < margin ? at - margin : at > size - margin ? at - (size - margin) : 0.0f;
            return juce::jlimit (-48.0f, 48.0f, out * 0.5f); // pixels each time, 30 times a second
        };
        const bool rows = mode == Mode::move || mode == Mode::add || mode == Mode::selectBox || mode == Mode::slice ||
                          mode == Mode::erase;
        const auto moved = playlist.scrollBy (past (lastPosition.x, (float)getWidth()),
                                              rows ? past (lastPosition.y, (float)getHeight()) : 0.0f);
        if (moved.isOrigin())
            return;
        from -= moved;
        dragTo (lastPosition, lastMods);
    }

    void dragTo (juce::Point<float> position, juce::ModifierKeys mods)
    {
        if (pointDrag.active)
        {
            // Shown at once; written as one undo step on release.
            // The clip may have gone (Ctrl+Z during the drag) or lost the point: the drag ends.
            const auto* current = playlist.session.getProject().findClip (pointDrag.id);
            const auto* original =
                current != nullptr ? std::get_if<model::AutomationClip> (&current->content) : nullptr;
            auto* automation = std::get_if<model::AutomationClip> (&pointDrag.clip.content);
            if (original == nullptr || automation == nullptr || pointDrag.index < 0 ||
                pointDrag.index >= (int)original->points.size())
            {
                pointDrag = {};
                repaint();
                return;
            }
            automation->points = original->points;
            const auto [time, value] =
                pointAt (pointDrag.clip, position,
                         clipBounds (rowOfLane (pointDrag.clip.lane), pointDrag.clip.start, pointDrag.clip.length),
                         mods.isAltDown());
            automation->points[(size_t)pointDrag.index] = { time, value,
                                                            automation->points[(size_t)pointDrag.index].curve };
            pointDrag.moved = true;
            repaint();
            return;
        }

        const auto ticks = playlist.xToTick (position.x) - playlist.xToTick (from.x);
        switch (mode)
        {
        case Mode::move:
        {
            // The clip under the mouse lands on the grid; the others keep their distance to it.
            auto deltaTicks = snapped (anchor.start + ticks, mods) - anchor.start;
            auto deltaRows = playlist.rowAtY (position.y) - playlist.rowAtY (from.y);
            for (auto& clip : playlist.session.getProject().playlist.clips)
                if (dragged.contains (clip.id))
                {
                    deltaTicks = juce::jmax (deltaTicks, -clip.start);
                    if (const auto row = rowOfLane (clip.lane); row >= 0) // folded away: stays on its track
                        deltaRows = juce::jmax (deltaRows, -row);
                }
            delta = { deltaTicks, deltaRows };
            break;
        }
        case Mode::resize:
        {
            const auto end = snapped (anchor.start + anchor.length + ticks, mods);
            auto deltaTicks = end - (anchor.start + anchor.length);
            const auto minimum = mods.isAltDown() ? (model::Ticks)1 : playlist.getGridStep();
            for (auto& clip : playlist.session.getProject().playlist.clips)
                if (dragged.contains (clip.id))
                    deltaTicks = juce::jmax (deltaTicks, juce::jmin<model::Ticks> (0, minimum - clip.length));
            delta = { deltaTicks, 0 };
            break;
        }
        case Mode::add:
            addRow = playlist.rowAtY (position.y);
            addStart = juce::jmax<model::Ticks> (0, snapped (playlist.xToTick (position.x), mods));
            break;
        case Mode::paint:
            addEnd = juce::jmax<model::Ticks> (addStart, playlist.xToTick (position.x));
            break;
        case Mode::erase:
            eraseAt (position);
            break;
        case Mode::selectBox:
            box = juce::Rectangle<float> (from, position);
            break;
        case Mode::slice:
            sliceTo = position;
            break;
        case Mode::none:
            return;
        }
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (pointDrag.active)
        {
            const auto d = pointDrag;
            pointDrag = {};
            if (d.moved)
            {
                const auto& point = std::get<model::AutomationClip> (d.clip.content).points[(size_t)d.index];
                playlist.moveAutomationPoint (d.id, d.index, point.time, point.value);
            }
            repaint();
            return;
        }

        const auto m = std::exchange (mode, Mode::none);
        stopTimer();
        repaint();
        switch (m)
        {
        case Mode::add:
            playlist.placePattern (addRow, addStart);
            break;
        case Mode::paint:
            playlist.paintPattern (addRow, addStart, addEnd);
            break;
        case Mode::move:
            if (delta.ticks != 0 || delta.rows != 0)
                playlist.moveClips (dragged, delta.ticks, delta.rows);
            else if (e.mods.isAltDown() && playlist.hasOtherTakes (anchor.id))
                playlist.useTake (anchor.id); // comping: Alt+click a take
            break;
        case Mode::resize:
            if (delta.ticks != 0 && stretching)
                playlist.stretchClips (dragged, delta.ticks);
            else if (delta.ticks != 0)
                playlist.resizeClips (dragged, delta.ticks);
            break;
        case Mode::erase:
            playlist.deleteClips (erased);
            break;
        case Mode::selectBox:
        {
            const auto b = juce::Rectangle<float> (from, e.position);
            playlist.selectArea (playlist.xToTick (b.getX()), playlist.xToTick (b.getRight()),
                                 playlist.rowAtY (b.getY()), playlist.rowAtY (b.getBottom()), e.mods.isShiftDown());
            break;
        }
        case Mode::slice:
        {
            sliceTo = e.position;
            const auto [first, last] = sliceRows();
            playlist.slice (sliceAt, first, last);
            break;
        }
        case Mode::none:
            break;
        }
        dragged.clear();
        erased.clear();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
            return playlist.deleteSelection() || ! playlist.selection.empty();
        if (key == juce::KeyPress ('a', juce::ModifierKeys::ctrlModifier, 0))
        {
            playlist.selectAll();
            return true;
        }
        using KP = juce::KeyPress;
        constexpr auto ctrl = juce::ModifierKeys::ctrlModifier, shift = juce::ModifierKeys::shiftModifier;
        const auto step = playlist.getGridStep();
        // The clipboard, and Shift+arrows moving the selected clips a grid step or a track (FL Studio's keys).
        const std::pair<KP, std::function<void()>> edits[] = {
            { KP ('c', ctrl, 0), [this] { playlist.copySelection(); } },
            { KP ('x', ctrl, 0), [this] { playlist.cutSelection(); } },
            { KP ('v', ctrl, 0), [this] { playlist.paste(); } },
            { KP ('b', ctrl, 0), [this] { playlist.duplicateSelection(); } },
            { KP (KP::leftKey, shift, 0), [this, step] { playlist.moveClips (playlist.selection, -step, 0); } },
            { KP (KP::rightKey, shift, 0), [this, step] { playlist.moveClips (playlist.selection, step, 0); } },
            { KP (KP::upKey, shift, 0), [this] { playlist.moveClips (playlist.selection, 0, -1); } },
            { KP (KP::downKey, shift, 0), [this] { playlist.moveClips (playlist.selection, 0, 1); } },
        };
        for (auto& [edit, action] : edits)
            if (key == edit)
            {
                action();
                return true;
            }
        if ((key == KP::escapeKey || key == KP ('d', ctrl, 0)) && ! playlist.selection.empty())
        {
            playlist.clearSelection();
            return true;
        }
        return false;
    }

private:
    using Tool = Playlist::Tool;
    enum class Mode
    {
        none,
        add,
        paint,
        move,
        resize,
        erase,
        selectBox,
        slice
    };

    struct Ghost
    {
        model::Clip clip;
        int row = 0;
    };

    model::Ticks snapped (model::Ticks t, const juce::ModifierKeys& mods) const
    {
        return mods.isAltDown() ? t : playlist.snapTicks (t);
    }

    /** The rows the slice line crosses: from where the mouse went down to where it is. */
    std::pair<int, int> sliceRows() const
    {
        const auto a = playlist.rowAtY (from.y), b = playlist.rowAtY (sliceTo.y < 0.0f ? from.y : sliceTo.y);
        return { juce::jmin (a, b), juce::jmax (a, b) };
    }

    std::vector<Ghost> ghosts() const
    {
        std::vector<Ghost> result;
        const auto& project = playlist.session.getProject();
        if (mode == Mode::move || mode == Mode::resize)
            for (auto& clip : project.playlist.clips)
                if (dragged.contains (clip.id) && rowOfLane (clip.lane) >= 0)
                {
                    auto ghost = clip;
                    if (mode == Mode::move)
                        ghost.start += delta.ticks;
                    else
                        ghost.length += delta.ticks;
                    result.push_back ({ ghost, rowOfLane (clip.lane) + delta.rows });
                }

        if (mode == Mode::add || mode == Mode::paint)
            if (const auto* pattern = project.findPattern (playlist.session.getCurrentPattern()))
                for (auto start : playlist.paintPositions (addStart, mode == Mode::paint ? addEnd : addStart))
                    result.push_back (
                        { { {}, {}, start, pattern->length, false, model::PatternClip { pattern->id, 0 } }, addRow });
        return result;
    }

    void showClipMenu (const model::Clip& clip)
    {
        juce::PopupMenu menu;
        const auto id = clip.id;
        auto safe = juce::Component::SafePointer<Playlist> (&playlist);
        if (const auto* pc = std::get_if<model::PatternClip> (&clip.content))
        {
            const auto* pattern = playlist.session.getProject().findPattern (pc->pattern);
            menu.addSectionHeader (pattern != nullptr ? pattern->name : juce::String ("Pattern"));
            menu.addItem ("Make unique (a copy of the pattern for this clip)",
                          [safe, id]
                          {
                              if (safe != nullptr)
                                  safe->makeClipUnique (id);
                          });
        }
        else if (const auto* audio = std::get_if<model::AudioClip> (&clip.content))
        {
            if (! playlist.session.resolveAudioFile (audio->file).existsAsFile())
                menu.addItem ("Find missing audio files...",
                              [safe]
                              {
                                  if (safe != nullptr)
                                      safe->findMissingAudio();
                              });
            addAudioItems (menu, *audio, id);
        }
        else if (const auto show = playlist.getShowTargetText (id); show.isNotEmpty())
        {
            menu.addSectionHeader (
                playlist.session.describeTargetPlace (std::get<model::AutomationClip> (clip.content).target));
            menu.addItem (show,
                          [safe, id]
                          {
                              if (safe != nullptr)
                                  safe->showAutomationTarget (id);
                          });
        }
        menu.addItem ("Delete clip",
                      [safe, id]
                      {
                          if (safe != nullptr)
                              safe->deleteClip (id);
                      });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

    /** Reverse, pitch and speed for an audio clip. */
    void addAudioItems (juce::PopupMenu& menu, const model::AudioClip& audio, model::ClipId id)
    {
        auto safe = juce::Component::SafePointer<Playlist> (&playlist);
        auto set = [safe, id] (const juce::NamedValueSet& changes)
        {
            if (safe != nullptr)
                safe->setAudioPlayback (id, changes);
        };
        menu.addSectionHeader (juce::File (audio.file).getFileNameWithoutExtension());
        if (playlist.hasOtherTakes (id))
            menu.addItem ("Use this take here (Alt+click)",
                          [safe, id]
                          {
                              if (safe != nullptr)
                                  safe->useTake (id);
                          });
        menu.addItem ("Edit notes (Spinus Tune)...",
                      [safe, id]
                      {
                          if (safe != nullptr && safe->onOpenAudioClip)
                              safe->onOpenAudioClip (id);
                      });
        menu.addItem ("Reverse", true, audio.reversed,
                      [set, reversed = audio.reversed] { set ({ { "reversed", ! reversed } }); });
        menu.addItem ("Slice at hits",
                      [safe, id]
                      {
                          if (safe != nullptr && ! safe->sliceAtHits (id) && safe->onProblem)
                              safe->onProblem ("No hits were found in this clip to slice it at.");
                      });

        juce::PopupMenu pitch;
        for (int semitones : { 12, 7, 5, 2, 1, 0, -1, -2, -5, -7, -12 })
            pitch.addItem (semitones == 0 ? juce::String ("Original pitch")
                                          : (semitones > 0 ? "+" : "") + juce::String (semitones) +
                                                (std::abs (semitones) == 1 ? " semitone" : " semitones"),
                           true, juce::roundToInt (audio.pitchSemitones) == semitones,
                           [set, semitones] { set ({ { "pitch", semitones }, { "fit", true } }); });
        menu.addSubMenu ("Pitch", pitch);

        juce::PopupMenu speed;
        for (auto [label, value] :
             { std::pair { "Half speed (twice as long)", 0.5 }, std::pair { "Slower (3/4)", 0.75 },
               std::pair { "Original speed", 1.0 }, std::pair { "Faster (1.5x)", 1.5 },
               std::pair { "Double speed (half as long)", 2.0 } })
            speed.addItem (label, true, std::abs (audio.speed - value) < 0.001,
                           [set, value] { set ({ { "speed", value }, { "fit", true } }); });
        speed.addSeparator();
        speed.addItem ("Tip: Alt+drag the clip's end to stretch it to any length", false, false, nullptr);
        menu.addSubMenu ("Speed", speed);

        juce::PopupMenu how;
        for (auto [stretchMode, label] : { std::pair { "stretch", "Pitch and speed apart (stretch)" },
                                           std::pair { "stretch-drums", "Pitch and speed apart, for drums and hits" },
                                           std::pair { "resample", "Together, like a record (resample)" },
                                           std::pair { "off", "Off: as recorded" } })
        {
            const bool current = audio.stretchMode == stretchMode ||
                                 (audio.stretchMode == "tempo-sync" && juce::String (stretchMode) == "off");
            how.addItem (label, true, current,
                         [set, m = juce::String (stretchMode)] { set ({ { "stretch", m }, { "fit", true } }); });
        }
        menu.addSubMenu ("Pitch and speed", how);

        juce::PopupMenu tempo;
        tempo.addItem ("Fixed in time (vocals, recordings)", true, audio.onTempoChange == "time",
                       [set] { set ({ { "onTempoChange", "time" } }); });
        tempo.addItem ("On its beat (one-shots, chops)", true, audio.onTempoChange == "beat",
                       [set] { set ({ { "onTempoChange", "beat" } }); });
        tempo.addItem ("Stretch to tempo (loops)", true, audio.onTempoChange == "stretch",
                       [set] { set ({ { "onTempoChange", "stretch" } }); });
        tempo.addSeparator();
        if (audio.onTempoChange == "stretch")
        {
            const auto bpm = juce::String (audio.sourceBpm,
                                           juce::exactlyEqual (audio.sourceBpm, std::round (audio.sourceBpm)) ? 0 : 2);
            tempo.addItem ("The loop's own tempo: " + bpm + " BPM...",
                           [set, bpm]
                           {
                               askForName (
                                   "The loop's own tempo, in BPM", bpm,
                                   [set] (const juce::String& text)
                                   {
                                       const auto value = text.retainCharacters ("0123456789.").getDoubleValue();
                                       if (value > 0.0)
                                           set ({ { "sourceBpm", value } }); // out of range is refused, with why
                                   });
                           });
            tempo.addItem ("It follows the song's tempo, its pitch unchanged", false, false, nullptr);
        }
        else
            tempo.addItem ("Either way it plays as recorded, as long as before", false, false, nullptr);
        menu.addSubMenu ("When the tempo changes", tempo);
        menu.addSeparator();
    }

    void eraseAt (juce::Point<float> p)
    {
        if (const auto* clip = clipAt (p))
            erased.insert (clip->id);
        repaint();
    }

    struct Delta
    {
        model::Ticks ticks = 0;
        int rows = 0;
    };

    struct PointDrag
    {
        bool active = false;
        model::ClipId id;
        int index = -1;
        model::Clip clip; // a copy, with the point where the mouse is
        bool moved = false;
    };

    Playlist& playlist;
    Mode mode = Mode::none;
    juce::Point<float> from, sliceTo { -1.0f, -1.0f };
    model::Clip anchor; // the clip under the mouse when a move or resize started
    bool stretching = false;
    std::set<model::ClipId> dragged, erased;
    Delta delta;
    int addRow = 0;
    model::Ticks addStart = 0, addEnd = 0, sliceAt = 0;
    juce::Rectangle<float> box;
    PointDrag pointDrag;
    juce::Point<float> lastPosition; // the mouse in the drag going on, for scrolling at the edges
    juce::ModifierKeys lastMods;
};

//==============================================================================
class Playlist::Headers final : public juce::Component
{
public:
    explicit Headers (Playlist& p) : playlist (p)
    {
        setHelpText ("Playlist tracks: click the light to mute a track (Ctrl+click: solo), the arrow to fold a group, "
                     "drag a name to move the track; right-click a track to rename, colour, group, move or delete it");
    }

    /** How far a track's arrow and name are indented: 12 pixels per group it is in. */
    static float indentOf (int depth) { return 24.0f + 12.0f * (float)depth; }

    int countGroupedUnder (model::LaneId id) const
    {
        const auto& project = playlist.session.getProject();
        return (int)std::count_if (project.playlist.lanes.begin(), project.playlist.lanes.end(),
                                   [&] (const model::Lane& l) { return project.isLaneGroupedUnder (l.id, id); });
    }

    void paint (juce::Graphics& g) override
    {
        const auto& theme = themeOf (*this);
        const auto& project = playlist.session.getProject();
        const auto& lanes = project.playlist.lanes;
        g.fillAll (theme.get ("panelHeader"));

        for (int row = 0, count = playlist.getNumRows(); row < count; ++row)
        {
            const auto r = juce::Rectangle<float> (0.0f, (float)(row * playlist.rowHeight - playlist.scrollY),
                                                   (float)getWidth(), (float)playlist.rowHeight);
            const auto index = playlist.laneIndexOfRow (row);
            const bool real = index < (int)lanes.size();
            const auto* lane = real ? &lanes[(size_t)index] : nullptr;
            const bool muted = lane != nullptr && lane->muted;
            // Grey when muted by its group, or because other tracks are soloed; a soloed track's light is the accent
            // (as the Mixer's Solo).
            const bool mutedByGroup = lane != nullptr && ! muted && project.isLaneMuted (lane->id);
            g.setColour (real ? (muted || mutedByGroup ? theme.get ("textDim").withAlpha (muted ? 0.3f : 0.55f)
                                 : lane->solo          ? theme.get ("accent")
                                                       : theme.get ("success"))
                              : theme.get ("textDim").withAlpha (0.15f));
            g.fillEllipse (8.0f, r.getCentreY() - 5.0f, 10.0f, 10.0f);
            if (lane != nullptr && lane->solo)
            {
                g.setColour (theme.get ("accent"));
                g.drawEllipse (6.0f, r.getCentreY() - 7.0f, 14.0f, 14.0f, 1.2f);
            }

            auto x = 24.0f;
            juce::String name = "Track " + juce::String (row + 1);
            auto textColour = real ? theme.get ("text") : theme.get ("textDim");
            if (lane != nullptr)
            {
                // The track's header in its colour (right of the mute light); the group's line beside a
                // grouped track.
                const auto fill = ColourMenu::tint (theme.get ("panelHeader"), juce::Colour (lane->colour));
                g.setColour (fill);
                g.fillRect (r.withTrimmedLeft (22.0f).withTrimmedBottom (1.0f));
                textColour = ColourMenu::textOn (fill);
                const auto depth = project.getLaneDepth (lane->id);
                x = indentOf (depth);
                if (depth > 0)
                {
                    g.setColour (textColour.withAlpha (0.35f));
                    g.fillRect (juce::Rectangle<float> (x - 8.0f, r.getY(), 1.0f, r.getHeight()));
                }
                name = lane->name;
                if (const auto grouped = countGroupedUnder (lane->id); grouped > 0)
                {
                    // A group: an arrow that folds it.
                    juce::Path arrow;
                    const auto c = juce::Point<float> (x + 4.0f, r.getCentreY());
                    if (lane->collapsed)
                        arrow.addTriangle (c.translated (-3.0f, -4.0f), c.translated (-3.0f, 4.0f),
                                           c.translated (4.0f, 0.0f));
                    else
                        arrow.addTriangle (c.translated (-4.0f, -3.0f), c.translated (4.0f, -3.0f),
                                           c.translated (0.0f, 4.0f));
                    g.setColour (textColour);
                    g.fillPath (arrow);
                    if (lane->collapsed)
                        name << "  (" << grouped << ")";
                }
                x += 14.0f;
            }
            g.setColour (textColour);
            g.setFont (juce::FontOptions (12.0f));
            g.drawText (name, r.withTrimmedLeft (x), juce::Justification::centredLeft, true);
            g.setColour (theme.get ("border"));
            g.drawHorizontalLine ((int)r.getBottom() - 1, 0.0f, (float)getWidth());
        }

        // A track being dragged by its name: where it goes.
        if (dragging && dropRow >= 0)
        {
            const auto y = (float)((dropRow > dragRow ? dropRow + 1 : dropRow) * playlist.rowHeight - playlist.scrollY);
            g.setColour (theme.get ("text"));
            g.fillRect (juce::Rectangle<float> (0.0f, y - 1.0f, (float)getWidth(), 2.0f));
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto row = playlist.rowAtY (e.position.y);
        const auto& project = playlist.session.getProject();
        const auto index = playlist.laneIndexOfRow (row);
        if (index >= (int)project.playlist.lanes.size())
            return;
        if (e.mods.isPopupMenu())
            return showMenu (row);
        const auto& lane = project.playlist.lanes[(size_t)index];
        if (e.x < 22)
        {
            // FL: Ctrl+click the light solos the track.
            if (e.mods.isCommandDown())
                playlist.setLaneSolo (row, ! lane.solo);
            else
                playlist.setLaneMuted (row, ! lane.muted);
        }
        else if (const auto arrowX = indentOf (project.getLaneDepth (lane.id));
                 countGroupedUnder (lane.id) > 0 && e.position.x >= arrowX - 2.0f && e.position.x <= arrowX + 12.0f)
            playlist.setLaneCollapsed (row, ! lane.collapsed);
        else
            dragRow = row; // dragged by its name: moved up or down
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragRow < 0 || (! dragging && std::abs (e.getDistanceFromDragStartY()) < 4))
            return;
        dragging = true;
        const auto lanes = (int)playlist.getVisibleLanes().size();
        dropRow = juce::jlimit (0, juce::jmax (0, lanes - 1), playlist.rowAtY (e.position.y));
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        const auto from = dragRow, to = dropRow;
        const bool moved = dragging;
        dragRow = dropRow = -1;
        dragging = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint();
        if (moved && to >= 0 && to != from)
            playlist.moveLaneToRow (from, to);
    }

    void showMenu (int row)
    {
        const auto& project = playlist.session.getProject();
        const auto& lane = project.playlist.lanes[(size_t)playlist.laneIndexOfRow (row)];
        int clips = 0;
        for (const auto& clip : playlist.session.getProject().playlist.clips)
            clips += clip.lane == lane.id ? 1 : 0;
        const auto name = lane.name;
        auto safe = juce::Component::SafePointer<Playlist> (&playlist);
        juce::PopupMenu menu;
        menu.addSectionHeader (name);
        menu.addItem ("Rename...",
                      [safe, row, name]
                      {
                          askForName ("Rename track", name,
                                      [safe, row] (const juce::String& n)
                                      {
                                          if (safe != nullptr)
                                              safe->renameLane (row, n);
                                      });
                      });
        ColourMenu::addTo (menu, lane.colour,
                           [safe, row] (juce::uint32 c)
                           {
                               if (safe != nullptr)
                                   safe->setLaneColour (row, c);
                           });
        menu.addSeparator();
        if (row > 0)
            menu.addItem ("Group with the track above",
                          [safe, row]
                          {
                              if (safe != nullptr)
                                  safe->groupLaneWithAbove (row);
                          });
        if (lane.group.isValid())
            menu.addItem ("Ungroup",
                          [safe, row]
                          {
                              if (safe != nullptr)
                                  safe->ungroupLane (row);
                          });
        if (countGroupedUnder (lane.id) > 0)
            menu.addItem (lane.collapsed ? "Unfold group" : "Fold group",
                          [safe, row, folded = lane.collapsed]
                          {
                              if (safe != nullptr)
                                  safe->setLaneCollapsed (row, ! folded);
                          });
        menu.addSeparator();
        menu.addItem (lane.solo ? "Unsolo" : "Solo (Ctrl+click the light)",
                      [safe, row, soloed = lane.solo]
                      {
                          if (safe != nullptr)
                              safe->setLaneSolo (row, ! soloed);
                      });
        menu.addItem ("Move up", playlist.canMoveLane (row, -1), false,
                      [safe, row]
                      {
                          if (safe != nullptr)
                              safe->moveLane (row, -1);
                      });
        menu.addItem ("Move down", playlist.canMoveLane (row, 1), false,
                      [safe, row]
                      {
                          if (safe != nullptr)
                              safe->moveLane (row, 1);
                      });
        menu.addSeparator();
        menu.addItem ("Delete track" + (clips > 0 ? " (and its " + juce::String (clips) + " clips)" : juce::String()),
                      [safe, row]
                      {
                          if (safe != nullptr)
                              safe->removeLane (row);
                      });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

private:
    Playlist& playlist;
    int dragRow = -1, dropRow = -1;
    bool dragging = false;
};

//==============================================================================
class Playlist::Ruler final : public juce::Component
{
public:
    explicit Ruler (Playlist& p) : playlist (p)
    {
        setHelpText ("Timeline: click or drag to move the song position; right-drag to loop a part of the song, "
                     "right-click to stop looping. Double-click to add a marker; click a marker to jump to it, drag "
                     "it to move it, right-click it to rename or remove it. Double-click the bar numbers to change "
                     "the tempo from there; click a tempo change to change or remove it, drag it to move it");
    }

    void paint (juce::Graphics& g) override
    {
        const auto& theme = themeOf (*this);
        g.fillAll (theme.get ("panelHeader"));
        const auto bar = barTicks (playlist.session.getProject());
        g.setFont (juce::FontOptions (11.0f));
        const auto step =
            bar * juce::jmax<model::Ticks> (
                      1, (model::Ticks)(40.0 / (playlist.pixelsPerBeat * (double)bar / model::ticksPerQuarterNote)));
        for (auto t = (playlist.xToTick (0.0f) / step) * step; playlist.tickToX (t) < (float)getWidth(); t += step)
        {
            const auto x = playlist.tickToX (t);
            g.setColour (theme.get ("textDim"));
            g.drawVerticalLine ((int)x, 0.0f, (float)getHeight());
            g.setColour (theme.get ("text"));
            g.drawText (juce::String (t / bar + 1),
                        juce::Rectangle<float> (x + 3.0f, 0.0f, 40.0f, (float)numbersHeight),
                        juce::Justification::centredLeft, false);
        }

        // Markers: a flag with the name along the bottom.
        for (auto& marker : playlist.session.getProject().playlist.markers)
        {
            const auto flag = markerBounds (marker);
            const bool dragged = draggedMarker && *draggedMarker == marker.id;
            g.setColour (theme.get ("accent").withAlpha (dragged ? 0.6f : 1.0f));
            g.drawVerticalLine ((int)flag.getX(), (float)numbersHeight, (float)getHeight());
            g.fillRoundedRectangle (flag.toFloat(), 2.0f);
            g.setColour (theme.get ("panel"));
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (marker.name, flag.reduced (4, 0), juce::Justification::centredLeft, true);
        }

        // Tempo changes: a tag with the tempo along the bar numbers.
        for (auto& change : playlist.session.getProject().settings.tempoChanges)
        {
            const auto tag = tempoBounds (change);
            const bool dragged = draggedTempo && *draggedTempo == change.at;
            g.setColour (theme.get ("accentAlt").withAlpha (dragged ? 0.6f : 1.0f));
            g.drawVerticalLine (tag.getX(), 0.0f, (float)getHeight());
            g.fillRoundedRectangle (tag.toFloat(), 2.0f);
            g.setColour (theme.get ("panel"));
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.drawText (tempoText (change.bpm), tag.reduced (3, 0), juce::Justification::centredLeft, false);
        }

        if (playlist.playheadTicks >= 0.0)
        {
            const auto x = playlist.tickToX ((model::Ticks)playlist.playheadTicks);
            juce::Path marker;
            marker.addTriangle (x - 5.0f, 0.0f, x + 5.0f, 0.0f, x, 8.0f);
            g.setColour (theme.get ("accent"));
            g.fillPath (marker);
        }

        // The loop region (right-drag here): a band.
        if (const auto region = playlist.getShownLoop())
        {
            const auto a = playlist.tickToX (region->start), b = playlist.tickToX (region->end);
            g.setColour (theme.get ("accentAlt").withAlpha (0.35f));
            g.fillRect (juce::Rectangle<float> (a, 0.0f, b - a, (float)getHeight()));
            g.setColour (theme.get ("accentAlt"));
            g.drawVerticalLine ((int)a, 0.0f, (float)getHeight());
            g.drawVerticalLine ((int)b, 0.0f, (float)getHeight());
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (const auto* change = tempoAt (e.position))
        {
            draggedTempo = change->at;
            draggedTo = change->at;
            return;
        }
        if (const auto* marker = markerAt (e.position))
        {
            if (e.mods.isPopupMenu())
                return showMarkerMenu (*marker);
            draggedMarker = marker->id;
            draggedTo = marker->at;
            return;
        }
        settingLoop = e.mods.isPopupMenu();
        mouseDrag (e);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || tempoAt (e.position) != nullptr)
            return;
        const auto at = juce::jmax<model::Ticks> (0, playlist.snapTicks (playlist.xToTick (e.position.x)));
        if (e.position.y < (float)numbersHeight)
        {
            if (at > 0) // the tempo at the start is the song's tempo
                askForTempo (at, {});
            return;
        }
        if (markerAt (e.position) == nullptr)
            playlist.addMarker (at);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (auto from = std::exchange (draggedTempo, std::nullopt))
        {
            // Dragged: moved there (not to the start, which is the song's tempo). Clicked: its menu.
            if (e.mouseWasDraggedSinceMouseDown())
            {
                if (draggedTo != *from && draggedTo > 0)
                    if (const auto bpm = tempoOf (*from))
                        playlist.setTempoChange (draggedTo, *bpm, from);
            }
            else
                showTempoMenu (*from);
            repaint();
            return;
        }
        if (auto marker = std::exchange (draggedMarker, std::nullopt))
        {
            // Dragged: moved there. Clicked: the song jumps to it.
            const auto* m = playlist.findMarker (*marker);
            if (m != nullptr && e.mouseWasDraggedSinceMouseDown() && draggedTo != m->at)
                playlist.moveMarker (*marker, draggedTo);
            else if (m != nullptr)
                playlist.jumpTo (m->at);
            repaint();
            return;
        }
        if (! std::exchange (settingLoop, false))
            return;
        const auto pending = std::exchange (playlist.pendingLoop, std::nullopt);
        const bool dragged = e.mouseWasDraggedSinceMouseDown() && pending && pending->end > pending->start;
        // A right-click: it stops the looping when a part is looped, and else opens the ruler's menu.
        const bool wasLooping = playlist.session.getLoopRegion (Session::Mode::song).has_value();
        playlist.session.setLoopRegion (Session::Mode::song, dragged ? pending : std::nullopt);
        repaint();
        playlist.lanes->repaint();
        if (! dragged && ! wasLooping)
            showRulerMenu (juce::jmax<model::Ticks> (0, playlist.xToTick (e.position.x)));
    }

    /** The menu of an empty place in the ruler: room for new bars before the bar clicked. */
    void showRulerMenu (model::Ticks clicked)
    {
        const auto bar = barTicks (playlist.session.getProject());
        const auto at = clicked / bar * bar;
        const auto number = juce::String (at / bar + 1);
        juce::PopupMenu menu;
        auto safe = juce::Component::SafePointer<Playlist> (&playlist);
        menu.addItem ("Insert bars before bar " + number + "...",
                      [safe, at, number]
                      {
                          askForName ("Insert how many empty bars before bar " + number + "?", "4",
                                      [safe, at] (const juce::String& text)
                                      {
                                          const auto bars = text.retainCharacters ("0123456789").getIntValue();
                                          if (safe != nullptr && bars > 0)
                                              safe->insertBars (at, juce::jmin (bars, 999));
                                      });
                      });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (draggedMarker || draggedTempo)
        {
            draggedTo = juce::jmax<model::Ticks> (0, playlist.snapTicks (playlist.xToTick (e.position.x)));
            repaint();
            return;
        }
        if (settingLoop)
        {
            auto a = playlist.snapTicks (playlist.xToTick ((float)e.getMouseDownX()));
            auto b = playlist.snapTicks (playlist.xToTick (e.position.x));
            if (b < a)
                std::swap (a, b);
            playlist.pendingLoop =
                Session::LoopRegion { juce::jmax<model::Ticks> (0, a), juce::jmax<model::Ticks> (0, b) };
            repaint();
            playlist.lanes->repaint();
            return;
        }
        auto& edit = playlist.session.getEdit();
        const auto tick = juce::jmax<model::Ticks> (0, playlist.snapTicks (playlist.xToTick (e.position.x)));
        edit.getTransport().setPosition (engine::ticksToTime (edit, (double)tick));
        playlist.timerCallback();
    }

private:
    static constexpr int numbersHeight = 16;

    static juce::String tempoText (double bpm)
    {
        return juce::String (bpm, juce::exactlyEqual (bpm, std::round (bpm)) ? 0 : 2) + " BPM";
    }

    juce::Rectangle<int> tempoBounds (const model::TempoChange& change) const
    {
        const auto at = draggedTempo && *draggedTempo == change.at ? draggedTo : change.at;
        const auto width = juce::GlyphArrangement::getStringWidthInt (juce::FontOptions (10.0f, juce::Font::bold),
                                                                      tempoText (change.bpm)) +
                           8;
        return { (int)playlist.tickToX (at), 1, width, numbersHeight - 2 };
    }

    const model::TempoChange* tempoAt (juce::Point<float> position) const
    {
        const auto& changes = playlist.session.getProject().settings.tempoChanges;
        for (auto it = changes.rbegin(); it != changes.rend(); ++it)
            if (tempoBounds (*it).toFloat().contains (position))
                return &*it;
        return nullptr;
    }

    std::optional<double> tempoOf (model::Ticks at) const
    {
        for (auto& change : playlist.session.getProject().settings.tempoChanges)
            if (change.at == at)
                return change.bpm;
        return std::nullopt;
    }

    /** Asks for the tempo from `at` on: a new tempo change, or the one at `from` changed. */
    void askForTempo (model::Ticks at, std::optional<model::Ticks> from)
    {
        const auto& project = playlist.session.getProject();
        const auto now = model::TempoMap (project.settings).bpmAt ((double)at);
        const auto bar = barTicks (project);
        const auto where = juce::String (at / bar + 1) + (at % bar != 0 ? " (after its start)" : "");
        askForName ("Tempo from bar " + where + ", in BPM",
                    juce::String (now, juce::exactlyEqual (now, std::round (now)) ? 0 : 2),
                    [safe = juce::Component::SafePointer<Playlist> (&playlist), at, from] (const juce::String& text)
                    {
                        const auto bpm = text.retainCharacters ("0123456789.").getDoubleValue();
                        if (safe != nullptr && bpm > 0.0)
                            safe->setTempoChange (at, bpm, from); // a tempo out of range is refused, with why
                    });
    }

    void showTempoMenu (model::Ticks at)
    {
        const auto bpm = tempoOf (at);
        if (! bpm)
            return;
        juce::PopupMenu menu;
        menu.addSectionHeader ("Tempo change: " + tempoText (*bpm));
        auto safe = juce::Component::SafePointer<Ruler> (this);
        menu.addItem ("Change tempo...",
                      [safe, at]
                      {
                          if (safe != nullptr)
                              safe->askForTempo (at, at);
                      });
        menu.addItem ("Remove tempo change",
                      [safe, at]
                      {
                          if (safe != nullptr)
                              safe->playlist.removeTempoChange (at);
                      });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

    juce::Rectangle<int> markerBounds (const model::Marker& marker) const
    {
        const auto at = draggedMarker && *draggedMarker == marker.id ? draggedTo : marker.at;
        const auto x = (int)playlist.tickToX (at);
        const auto width = juce::jmin (
            140,
            juce::GlyphArrangement::getStringWidthInt (juce::FontOptions (11.0f, juce::Font::bold), marker.name) + 10);
        return { x, numbersHeight + 1, width, getHeight() - numbersHeight - 2 };
    }

    const model::Marker* markerAt (juce::Point<float> position) const
    {
        const auto& markers = playlist.session.getProject().playlist.markers;
        for (auto it = markers.rbegin(); it != markers.rend(); ++it) // the later one is drawn on top
            if (markerBounds (*it).toFloat().contains (position))
                return &*it;
        return nullptr;
    }

    void showMarkerMenu (const model::Marker& marker)
    {
        juce::PopupMenu menu;
        menu.addSectionHeader (marker.name);
        auto safe = juce::Component::SafePointer<Playlist> (&playlist);
        menu.addItem ("Rename...",
                      [safe, id = marker.id, name = marker.name]
                      {
                          askForName ("Rename marker", name,
                                      [safe, id] (const juce::String& n)
                                      {
                                          if (safe != nullptr)
                                              safe->renameMarker (id, n);
                                      });
                      });
        menu.addItem ("Remove marker",
                      [safe, id = marker.id]
                      {
                          if (safe != nullptr)
                              safe->removeMarker (id);
                      });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition());
    }

    Playlist& playlist;
    bool settingLoop = false;
    std::optional<model::MarkerId> draggedMarker;
    std::optional<model::Ticks> draggedTempo; // the position of the tempo change being dragged
    model::Ticks draggedTo = 0;
};

//==============================================================================
Playlist::Playlist (Session& s)
    : Panel ("playlist", "Playlist"), session (s),
      timelineControls (&s.getEdit().engine.getPropertyStorage().getPropertiesFile(), "playlistFollows")
{
    setHelpText ("Playlist (F5): click to place the current pattern, click a pattern clip to make it current, drag "
                 "to move, drag the right edge to resize, right-click to delete, double-click to open a clip (audio "
                 "or automation). Wheel: scroll, Ctrl+wheel: zoom, Ctrl+Shift+wheel: track height");

    lanes = std::make_unique<Lanes> (*this);
    headers = std::make_unique<Headers> (*this);
    ruler = std::make_unique<Ruler> (*this);
    for (auto* c : { (juce::Component*)lanes.get(), (juce::Component*)headers.get(), (juce::Component*)ruler.get(),
                     (juce::Component*)&horizontal, (juce::Component*)&vertical })
        addAndMakeVisible (c);

    horizontal.setAutoHide (false);
    vertical.setAutoHide (false);
    horizontal.addListener (this);
    vertical.addListener (this);

    const char* toolNames[] = { "Draw", "Paint", "Slice", "Select" };
    const char* toolHelp[] = {
        "Draw: click to place the current pattern, drag clips to move them, drag their end to resize them",
        "Paint: drag along a track to place the current pattern again and again",
        "Slice: drag a line down across clips to cut them in two there",
        "Select: drag a box around clips to select them; then drag, resize or Delete them together",
    };
    for (int i = 0; i < 4; ++i)
    {
        auto& b = toolButtons[i];
        b.setButtonText (toolNames[i]);
        b.setHelpText (toolHelp[i]);
        b.setClickingTogglesState (true);
        b.setRadioGroupId (0x5172);
        // Choosing a tool also "clicks" the one switched off: only the one switched on counts.
        b.onClick = [this, i]
        {
            if (toolButtons[i].getToggleState())
                setTool ((Tool)i);
        };
        addAndMakeVisible (b);
    }
    setTool (Tool::draw);

    for (int i = 0; i < (int)std::size (snapChoices); ++i)
        snapChoice.addItem (snapChoices[i].first, i + 1);
    snapChoice.setSelectedId (2, juce::dontSendNotification); // a beat
    snapChoice.setTooltip ("The grid that clips snap to (hold Alt to place freely)");
    snapChoice.onChange = [this]
    {
        const auto i = snapChoice.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (i, (int)std::size (snapChoices)))
            setSnap (snapChoices[i].second < 0 ? barTicks (session.getProject()) : snapChoices[i].second);
    };
    addAndMakeVisible (snapChoice);

    timelineControls.onZoom = [this] (double factor) { zoom (factor); };
    timelineControls.onFit = [this] { fitSong(); };
    addAndMakeVisible (timelineControls);

    session.addChangeListener (this);
    historyListener = session.getHistory().addListener ([this] (const commands::ChangeSet&) { triggerAsyncUpdate(); });
    startTimerHz (30);
}

Playlist::~Playlist()
{
    session.setHighlightedTargets (Session::HighlightSource::playlist, {});
    cancelPendingUpdate();
    session.getHistory().removeListener (historyListener);
    session.removeChangeListener (this);
}

//==============================================================================
int Playlist::getNumRows() const
{
    return juce::jmax (minimumRows, (int)getVisibleLanes().size() + 4,
                       (int)((scrollY + (lanes != nullptr ? lanes->getHeight() : 0)) / rowHeight) + 1);
}

//==============================================================================
bool Playlist::isAudioFileMissing (model::ClipId id) const
{
    const auto* clip = session.getProject().findClip (id);
    const auto* audio = clip != nullptr ? std::get_if<model::AudioClip> (&clip->content) : nullptr;
    return audio != nullptr && ! session.resolveAudioFile (audio->file).existsAsFile();
}

juce::AudioThumbnail* Playlist::getThumbnail (const juce::File& file)
{
    auto& thumbnail = thumbnails[file.getFullPathName()];
    if (thumbnail == nullptr)
    {
        thumbnail = std::make_unique<juce::AudioThumbnail> (512, dsp::SamplerProcessor::getFormats(), thumbnailCache);
        thumbnail->setSource (new juce::FileInputSource (file));
        thumbnail->addChangeListener (this);
    }
    return thumbnail.get();
}

bool Playlist::addRecordedTake (const juce::File& file, double startSeconds, std::optional<model::ChannelId> into)
{
    const auto& project = session.getProject();
    const model::TempoMap tempo (project.settings);
    // Recorded before the song's start (a count-in): that part is cut, as an offset at the start's tempo.
    const auto start = (model::Ticks)std::llround (tempo.ticks (juce::jmax (0.0, startSeconds)));
    const auto offset = (model::Ticks)std::llround (juce::jmax (0.0, -startSeconds) /
                                                    model::TempoMap::secondsPerTick (tempo.bpmAt (0.0)));
    if (! into || project.findChannel (*into) == nullptr)
        return addAudioFile (getFirstFreeRow(), start, file, offset);

    // Into an audio track: as another take where it already has audio, otherwise on its first take's track.
    juce::String path;
    double seconds = 0.0;
    if (! importAudio (file, path, seconds))
        return false;
    const auto end = start + clipLength (start, offset, seconds);
    const model::Clip* first = nullptr;
    bool overlaps = false;
    for (const auto& clip : project.playlist.clips)
        if (const auto* audio = std::get_if<model::AudioClip> (&clip.content);
            audio != nullptr && audio->channel == *into)
        {
            if (first == nullptr || clip.id.value < first->id.value)
                first = &clip;
            overlaps = overlaps || (clip.start < end && start < clip.start + clip.length);
        }
    auto params = object ({ { "channel", (int)into->value },
                            { "file", path },
                            { "start", (juce::int64)start },
                            { "offset", (juce::int64)offset },
                            { "length", (juce::int64)(end - start) } });
    if (overlaps)
        return perform ("clip.addTake", params);
    const auto lane = first != nullptr ? first->lane : ensureLane (getFirstFreeRow());
    if (! lane.isValid())
        return false;
    params.getDynamicObject()->setProperty ("lane", (int)lane.value);
    return perform ("clip.addAudio", params);
}

bool Playlist::useTake (model::ClipId clip)
{
    return perform ("clip.useTake", object ({ { "clip", (int)clip.value } }));
}

bool Playlist::hasOtherTakes (model::ClipId id) const
{
    const auto& project = session.getProject();
    const auto* clip = project.findClip (id);
    const auto* audio = clip != nullptr ? std::get_if<model::AudioClip> (&clip->content) : nullptr;
    if (audio == nullptr)
        return false;
    return std::any_of (project.playlist.clips.begin(), project.playlist.clips.end(),
                        [&] (const model::Clip& other)
                        {
                            const auto* a = std::get_if<model::AudioClip> (&other.content);
                            return other.id != id && a != nullptr && a->channel == audio->channel &&
                                   other.start < clip->start + clip->length && clip->start < other.start + other.length;
                        });
}

bool Playlist::importAudio (const juce::File& file, juce::String& path, double& seconds)
{
    // Into the project first (decoded to FLAC if the engine cannot play it as it is).
    const auto folder = session.getProjectFolder();
    if (! project::isImportableAudio (file))
        return false;
    if (auto result = project::importAudio (file, folder, path); result.failed())
    {
        if (onProblem)
            onProblem (result.getErrorMessage());
        return false;
    }
    const auto imported = folder != juce::File() && ! juce::File::isAbsolutePath (path)
                              ? folder.getChildFile ("audio").getChildFile (path)
                              : juce::File (path);
    std::unique_ptr<juce::AudioFormatReader> reader (dsp::SamplerProcessor::getFormats().createReaderFor (imported));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return false;

    seconds = (double)reader->lengthInSamples / reader->sampleRate;
    return true;
}

model::Ticks Playlist::clipLength (model::Ticks start, model::Ticks offset, double seconds) const
{
    // The file from its offset (ticks at the tempo where the clip starts), through the song's tempo changes.
    model::AudioClip audio;
    audio.offset = offset;
    return model::audioClipLength (model::TempoMap (session.getProject().settings), start, audio, seconds);
}

juce::StringArray Playlist::getMissingAudioFiles() const
{
    return missingaudio::find (session.getProject(), session.getProjectFolder());
}

int Playlist::findMissingAudioIn (const juce::File& folder)
{
    const auto missing = getMissingAudioFiles();
    if (missing.isEmpty())
    {
        if (onProblem)
            onProblem ("No audio files are missing.");
        return 0;
    }

    // Copied into the project, as a dropped file is (decoded first if it needs to be).
    juce::MouseCursor::showWaitCursor();
    juce::Array<juce::var> files;
    juce::StringArray stillMissing;
    const auto found = missingaudio::search (missing, folder);
    for (auto& file : missing)
    {
        juce::String path;
        double seconds = 0.0;
        if (auto f = found.find (file); f != found.end() && importAudio (f->second, path, seconds))
            files.add (object ({ { "from", file }, { "to", path } }));
        else
            stillMissing.add (file.fromLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("\\", false, false));
    }
    juce::MouseCursor::hideWaitCursor();

    if (! files.isEmpty() && ! perform ("project.relocateAudio", object ({ { "files", files } })))
        return 0;
    if (onProblem)
    {
        const auto total = juce::String (missing.size()) + " missing audio file" + (missing.size() == 1 ? "" : "s");
        if (stillMissing.isEmpty())
            onProblem ("Found " + (missing.size() == 1 ? juce::String ("the ") : "all ") + total + " in " +
                       folder.getFileName() + ", and copied them into the project.");
        else
            onProblem ("Found " + juce::String (files.size()) + " of " + total + " in " + folder.getFileName() +
                       ". Still missing: " + stillMissing.joinIntoString (", ") +
                       ". Try another folder: File > Find missing audio files...");
    }
    return files.size();
}

void Playlist::findMissingAudio()
{
    folderChooser = std::make_unique<core::FileDialog> (
        "Find missing audio files: choose a folder to look in (and the folders inside it)",
        juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    folderChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe = juce::Component::SafePointer<Playlist> (this)] (const core::FileDialog& fc)
                                {
                                    if (safe != nullptr && fc.getResult().isDirectory())
                                        safe->findMissingAudioIn (fc.getResult());
                                });
}

bool Playlist::addAudioFile (int row, model::Ticks start, const juce::File& file, model::Ticks offset)
{
    juce::String path;
    double seconds = 0.0;
    if (! importAudio (file, path, seconds))
        return false;

    return placeAudio (row, start, file, offset, path, seconds);
}

bool Playlist::placeAudio (int row, model::Ticks start, const juce::File& file, model::Ticks offset,
                           const juce::String& path, double seconds)
{
    const auto lane = ensureLane (row);
    if (! lane.isValid())
        return false;
    start = juce::jmax<model::Ticks> (0, start);
    auto params = object ({ { "lane", (int)lane.value },
                            { "file", path },
                            { "start", (juce::int64)start },
                            { "offset", (juce::int64)offset },
                            { "length", (juce::int64)clipLength (start, offset, seconds) } });

    // A loop whose name gives its tempo ("drums_120bpm.wav") is stretched to the song's, its length in its beats.
    if (const auto bpm = model::bpmFromFileName (file.getFileName()))
    {
        model::AudioClip loop;
        loop.offset = offset;
        loop.onTempoChange = "stretch";
        loop.sourceBpm = *bpm;
        auto* o = params.getDynamicObject();
        o->setProperty ("onTempoChange", "stretch");
        o->setProperty ("sourceBpm", *bpm);
        o->setProperty ("length", (juce::int64)model::audioClipLength (model::TempoMap (session.getProject().settings),
                                                                       start, loop, seconds));
    }
    return perform ("clip.addAudio", params);
}

bool Playlist::setPoints (model::ClipId id, const std::vector<model::AutomationPoint>& points)
{
    juce::Array<juce::var> list;
    for (auto& p : points)
        list.add (model::pointToJson (p));
    return perform ("clip.setPoints", object ({ { "clip", (int)id.value }, { "points", list } }));
}

static const std::vector<model::AutomationPoint>* pointsOf (const model::Project& p, model::ClipId id)
{
    auto* clip = p.findClip (id);
    auto* automation = clip != nullptr ? std::get_if<model::AutomationClip> (&clip->content) : nullptr;
    return automation != nullptr ? &automation->points : nullptr;
}

bool Playlist::addAutomationPoint (model::ClipId id, model::Ticks time, float value)
{
    auto* points = pointsOf (session.getProject(), id);
    if (points == nullptr)
        return false;
    auto changed = *points;
    changed.push_back ({ time, value, 0.0f });
    return setPoints (id, changed);
}

bool Playlist::moveAutomationPoint (model::ClipId id, int index, model::Ticks time, float value)
{
    auto* points = pointsOf (session.getProject(), id);
    if (points == nullptr || ! juce::isPositiveAndBelow (index, (int)points->size()))
        return false;
    auto changed = *points;
    changed[(size_t)index].time = time;
    changed[(size_t)index].value = value;
    return setPoints (id, changed);
}

bool Playlist::removeAutomationPoint (model::ClipId id, int index)
{
    auto* points = pointsOf (session.getProject(), id);
    // The last point stays: a clip without points does nothing.
    if (points == nullptr || points->size() < 2 || ! juce::isPositiveAndBelow (index, (int)points->size()))
        return false;
    auto changed = *points;
    changed.erase (changed.begin() + index);
    return setPoints (id, changed);
}

bool Playlist::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (project::isImportableAudio (juce::File (f)))
            return true;
    return false;
}

void Playlist::filesDropped (const juce::StringArray& files, int x, int y)
{
    // Several files go on consecutive tracks, all starting where they were dropped.
    const auto p = lanes->getLocalPoint (this, juce::Point<int> (x, y)).toFloat();
    addAudioFiles (files, rowAtY (p.y), juce::jmax<model::Ticks> (0, snapTicks (xToTick (p.x))));
}

bool Playlist::isInterestedInDragSource (const SourceDetails& details)
{
    return Browser::sampleFromDrag (details.description).has_value();
}

void Playlist::itemDropped (const SourceDetails& details)
{
    if (const auto sample = Browser::sampleFromDrag (details.description))
        filesDropped ({ sample->getFullPathName() }, details.localPosition.x, details.localPosition.y);
}

void Playlist::addAudioFiles (const juce::StringArray& files, int row, model::Ticks start,
                              std::function<void (int)> done)
{
    if (files.isEmpty())
        return;
    if (onProblem)
        onProblem ("Importing " + juce::File (files[0]).getFileName() + "...");
    const auto safe = juce::Component::SafePointer<Playlist> (this);
    const auto added = std::make_shared<int> (0);
    std::vector<model::LaneId> lanesAtDrop;
    if (row >= 0)
    {
        const auto visible = getVisibleLanes();
        for (int i = row; i < (int)visible.size() && i < row + files.size(); ++i)
            lanesAtDrop.push_back (session.getProject().playlist.lanes[(size_t)visible[(size_t)i]].id);
    }
    session.getAudioImports().clips (
        files,
        [safe, row, start, done = std::move (done), added, error = juce::String()] (const AudioImports::Item& item,
                                                                                    bool last) mutable
        {
            if (safe == nullptr)
                return;
            if (item.error.isNotEmpty())
                error = item.error;
            else if (safe->placeAudio (row < 0 ? safe->getFirstFreeRow() : row + *added, start, item.source, 0,
                                       item.path, item.seconds))
                ++*added;
            else
                error = "Could not place " + item.source.getFileName() + " on the Playlist.";
            if (last)
            {
                if (done && ! item.cancelled)
                    done (*added);
                if (safe != nullptr && safe->onProblem && (error.isNotEmpty() || ! done))
                    safe->onProblem (error.isNotEmpty() ? error
                                                        : "Imported " + juce::String (*added) +
                                                              (*added == 1 ? " audio clip." : " audio clips."));
            }
        },
        [safe, row, added, lanesAtDrop = std::move (lanesAtDrop)]
        {
            if (safe == nullptr)
                return false;
            if (*added >= (int)lanesAtDrop.size())
                return true;
            const auto index = safe->laneIndexOfRow (row + *added);
            const auto& existing = safe->session.getProject().playlist.lanes;
            return index < (int)existing.size() && existing[(size_t)index].id == lanesAtDrop[(size_t)*added];
        });
}

int Playlist::getFirstFreeRow() const
{
    const auto& project = session.getProject();
    const auto visible = getVisibleLanes();
    int free = 0;
    for (size_t row = 0; row < visible.size(); ++row)
        if (std::any_of (project.playlist.clips.begin(), project.playlist.clips.end(),
                         [&] (auto& clip) { return clip.lane == project.playlist.lanes[(size_t)visible[row]].id; }))
            free = (int)row + 1;
    return free;
}

float Playlist::tickToX (model::Ticks t) const
{
    return (float)(((double)t - scrollTicks) / model::ticksPerQuarterNote * pixelsPerBeat);
}

model::Ticks Playlist::xToTick (float x) const
{
    return (model::Ticks)std::floor ((double)x / pixelsPerBeat * model::ticksPerQuarterNote + scrollTicks);
}

int Playlist::rowAtY (float y) const { return juce::jmax (0, (int)std::floor (((double)y + scrollY) / rowHeight)); }

model::Ticks Playlist::snapTicks (model::Ticks t) const
{
    return snap > 0 ? (model::Ticks)std::llround ((double)t / (double)snap) * snap : t;
}

void Playlist::setSnap (model::Ticks s)
{
    snap = juce::jmax<model::Ticks> (0, s);
    lanes->repaint();
}

void Playlist::setTool (Tool t)
{
    tool = t;
    toolButtons[(int)t].setToggleState (true, juce::dontSendNotification);
}

//==============================================================================
void Playlist::setSelection (std::set<model::ClipId> s)
{
    std::erase_if (s, [this] (model::ClipId id) { return session.getProject().findClip (id) == nullptr; });
    selection = std::move (s);
    updateHighlight();
    lanes->repaint();
}

void Playlist::updateHighlight()
{
    // The selected automation clips' targets are outlined in the Mixer and the Channel Rack.
    std::vector<model::ParameterTarget> targets;
    for (auto id : selection)
        if (const auto* clip = session.getProject().findClip (id))
            if (const auto* automation = std::get_if<model::AutomationClip> (&clip->content))
                if (std::find (targets.begin(), targets.end(), automation->target) == targets.end())
                    targets.push_back (automation->target);
    session.setHighlightedTargets (Session::HighlightSource::playlist, std::move (targets));
}

juce::String Playlist::getShowTargetText (model::ClipId id) const
{
    const auto* clip = session.getProject().findClip (id);
    const auto* automation = clip != nullptr ? std::get_if<model::AutomationClip> (&clip->content) : nullptr;
    if (automation == nullptr)
        return {};
    const auto place = session.findTargetPlace (automation->target);
    if (place.where.isEmpty())
        return {};
    if (place.device.isValid())
        return "Show " + place.deviceName + " on " + place.where;
    if (place.insert.isValid())
        return "Show " + place.where + " in the Mixer";
    const auto* channel = session.getProject().findChannel (place.channel);
    return "Show " + place.where +
           (channel != nullptr && channel->audioTrack ? " in Audio tracks" : " in the Channel Rack");
}

bool Playlist::showAutomationTarget (model::ClipId id)
{
    const auto* clip = session.getProject().findClip (id);
    const auto* automation = clip != nullptr ? std::get_if<model::AutomationClip> (&clip->content) : nullptr;
    if (automation == nullptr || getShowTargetText (id).isEmpty() || ! onShowAutomationTarget)
        return false;
    setSelection ({ id }); // its target stays outlined where it opens
    onShowAutomationTarget (automation->target);
    return true;
}

void Playlist::selectAll()
{
    std::set<model::ClipId> all;
    for (auto& clip : session.getProject().playlist.clips)
        all.insert (clip.id);
    setSelection (std::move (all));
}

void Playlist::selectArea (model::Ticks from, model::Ticks to, int firstRow, int lastRow, bool add)
{
    auto s = add ? selection : std::set<model::ClipId>();
    const auto& lanesList = session.getProject().playlist.lanes;
    for (auto& clip : session.getProject().playlist.clips)
    {
        // The row it is shown on (folded groups hide rows, so not its track's index); -1 when folded away.
        const auto index =
            (int)std::distance (lanesList.begin(), std::find_if (lanesList.begin(), lanesList.end(),
                                                                 [&] (auto& lane) { return lane.id == clip.lane; }));
        const auto row = index < (int)lanesList.size() ? rowOfLaneIndex (index) : -1;
        if (row >= 0 && row >= firstRow && row <= lastRow && clip.start < to && clip.start + clip.length > from)
            s.insert (clip.id);
    }
    setSelection (std::move (s));
}

//==============================================================================
bool Playlist::performAll (const juce::String& description, const juce::Array<juce::var>& steps)
{
    if (steps.isEmpty())
        return false;
    juce::String error;
    return performJoiningMade (commands::CommandRegistry::get().createTransaction (
        object ({ { "description", description }, { "commands", steps } }), error));
}

static juce::var step (const juce::String& command, const juce::var& parameters)
{
    return object ({ { "command", command }, { "parameters", parameters } });
}

bool Playlist::moveClips (const std::set<model::ClipId>& ids, model::Ticks deltaTicks, int deltaRows)
{
    const auto rowOf = [this] (model::LaneId lane)
    {
        const auto& existing = session.getProject().playlist.lanes;
        for (size_t i = 0; i < existing.size(); ++i)
            if (existing[i].id == lane)
                return rowOfLaneIndex ((int)i);
        return -1;
    };

    // Where each clip goes; the tracks below the last one are made first. A clip in a folded group (no row
    // of its own) moves in time with the others and stays on its track (row -1 here).
    std::vector<std::tuple<model::ClipId, int, model::Ticks>> moves;
    int lowest = 0;
    for (auto& clip : session.getProject().playlist.clips)
        if (ids.contains (clip.id))
        {
            const auto shown = rowOf (clip.lane);
            const auto row = shown < 0 ? -1 : shown + deltaRows;
            const auto start = clip.start + deltaTicks;
            if ((shown >= 0 && row < 0) || start < 0)
                return false;
            moves.emplace_back (clip.id, row, start);
            lowest = juce::jmax (lowest, row);
        }
    if (moves.empty() || ! ensureLane (lowest).isValid())
        return false;

    juce::Array<juce::var> steps;
    for (auto& [id, row, start] : moves)
    {
        auto parameters = object ({ { "clip", (int)id.value }, { "start", (juce::int64)start } });
        if (row >= 0)
            parameters.getDynamicObject()->setProperty (
                "lane", (int)session.getProject().playlist.lanes[(size_t)laneIndexOfRow (row)].id.value);
        steps.add (step ("clip.set", parameters));
    }
    return performAll (moves.size() == 1 ? "Move clip" : "Move clips", steps);
}

bool Playlist::resizeClips (const std::set<model::ClipId>& ids, model::Ticks deltaTicks)
{
    juce::Array<juce::var> steps;
    for (auto& clip : session.getProject().playlist.clips)
        if (ids.contains (clip.id))
        {
            if (clip.length + deltaTicks <= 0)
                return false;
            steps.add (step ("clip.set", object ({ { "clip", (int)clip.id.value },
                                                   { "length", (juce::int64)(clip.length + deltaTicks) } })));
        }
    return performAll (steps.size() == 1 ? "Resize clip" : "Resize clips", steps);
}

bool Playlist::setAudioPlayback (model::ClipId clip, const juce::NamedValueSet& changes)
{
    auto* params = new juce::DynamicObject();
    params->setProperty ("clip", (int)clip.value);
    for (const auto& change : changes)
        params->setProperty (change.name, change.value);
    return perform ("clip.setAudio", juce::var (params));
}

bool Playlist::stretchClips (const std::set<model::ClipId>& ids, model::Ticks deltaTicks)
{
    juce::Array<juce::var> steps;
    for (auto& clip : session.getProject().playlist.clips)
        if (ids.contains (clip.id))
        {
            if (clip.length + deltaTicks <= 0)
                return false;
            if (const auto* audio = std::get_if<model::AudioClip> (&clip.content))
            {
                // Faster to fit a shorter clip; resampled clips get higher too, like a record.
                const auto speed =
                    juce::jlimit (0.25, 4.0, audio->speed * (double)clip.length / (double)(clip.length + deltaTicks));
                steps.add (step ("clip.setAudio",
                                 object ({ { "clip", (int)clip.id.value }, { "speed", speed }, { "fit", true } })));
            }
            else
            {
                steps.add (step ("clip.set", object ({ { "clip", (int)clip.id.value },
                                                       { "length", (juce::int64)(clip.length + deltaTicks) } })));
            }
        }
    return performAll (steps.size() == 1 ? "Stretch clip" : "Stretch clips", steps);
}

bool Playlist::deleteClips (const std::set<model::ClipId>& ids)
{
    juce::Array<juce::var> steps;
    for (auto& clip : session.getProject().playlist.clips)
        if (ids.contains (clip.id))
            steps.add (step ("clip.remove", object ({ { "clip", (int)clip.id.value } })));
    return performAll (steps.size() == 1 ? "Delete clip" : "Delete clips", steps);
}

namespace
{
std::vector<model::Clip>& copiedClips()
{
    static std::vector<model::Clip> clips;
    return clips;
}

/** How far to move clips so that they come right after themselves: their span, rounded up to whole bars. */
model::Ticks spanAfter (const std::vector<model::Clip>& clips, model::Ticks bar)
{
    model::Ticks from = std::numeric_limits<model::Ticks>::max(), to = 0;
    for (const auto& c : clips)
    {
        from = std::min (from, c.start);
        to = std::max (to, c.start + c.length);
    }
    const auto unit = juce::jmax<model::Ticks> (1, bar);
    return (juce::jmax<model::Ticks> (1, to - from) + unit - 1) / unit * unit;
}
} // namespace

const std::vector<model::Clip>& Playlist::getCopiedClips() { return copiedClips(); }

std::vector<model::Clip> Playlist::getSelectedClips() const
{
    std::vector<model::Clip> chosen;
    for (auto& clip : session.getProject().playlist.clips)
        if (selection.contains (clip.id))
            chosen.push_back (clip);
    return chosen;
}

bool Playlist::copySelection()
{
    auto chosen = getSelectedClips();
    if (chosen.empty())
        return false;
    copiedClips() = std::move (chosen);
    return true;
}

bool Playlist::cutSelection()
{
    if (! copySelection())
        return false;
    const auto count = selection.size();
    juce::Array<juce::var> steps;
    for (auto& clip : copiedClips())
        steps.add (step ("clip.remove", object ({ { "clip", (int)clip.id.value } })));
    return performAll (count > 1 ? "Cut clips" : "Cut clip", steps);
}

bool Playlist::placeCopies (std::vector<model::Clip> clips, const juce::String& description)
{
    if (clips.empty())
        return false;
    const auto& project = session.getProject();
    std::set<model::ClipId> before;
    for (auto& clip : project.playlist.clips)
        before.insert (clip.id);

    juce::Array<juce::var> steps;
    for (auto& clip : clips)
    {
        // A track removed since copying: the copy goes on the first track.
        if (project.findLane (clip.lane) == nullptr && ! project.playlist.lanes.empty())
            clip.lane = project.playlist.lanes.front().id;
        auto json = model::clipToJson (clip);
        json.getDynamicObject()->removeProperty ("id");
        steps.add (step ("clip.add", object ({ { "clip", json } })));
    }
    if (! performAll (description, steps))
        return false;

    std::set<model::ClipId> made;
    for (auto& clip : session.getProject().playlist.clips)
        if (! before.contains (clip.id))
            made.insert (clip.id);
    setSelection (std::move (made));
    return true;
}

bool Playlist::paste()
{
    auto pasted = copiedClips();
    if (pasted.empty())
        return false;
    // Pasting onto the very same clips (not cut, not moved since): right after them instead.
    const auto& project = session.getProject();
    const bool samePlace =
        std::all_of (pasted.begin(), pasted.end(),
                     [&project] (const model::Clip& c)
                     {
                         return std::find (project.playlist.clips.begin(), project.playlist.clips.end(), c) !=
                                project.playlist.clips.end();
                     });
    if (samePlace)
    {
        const auto shift = spanAfter (pasted, barTicks (project));
        for (auto& c : pasted)
            c.start += shift;
    }
    const auto description = pasted.size() > 1 ? "Paste clips" : "Paste clip";
    return placeCopies (std::move (pasted), description);
}

bool Playlist::duplicateSelection()
{
    auto copies = getSelectedClips();
    if (copies.empty())
        return false;
    const auto shift = spanAfter (copies, barTicks (session.getProject()));
    for (auto& c : copies)
        c.start += shift;
    const auto description = copies.size() > 1 ? "Duplicate clips" : "Duplicate clip";
    return placeCopies (std::move (copies), description);
}

bool Playlist::slice (model::Ticks at, int firstRow, int lastRow)
{
    const auto& project = session.getProject();
    juce::Array<juce::var> steps;
    for (int row = juce::jmax (0, firstRow);
         row <= lastRow && laneIndexOfRow (row) < (int)project.playlist.lanes.size(); ++row)
        for (auto& clip : project.playlist.clips)
            if (clip.lane == project.playlist.lanes[(size_t)laneIndexOfRow (row)].id && clip.start < at &&
                at < clip.start + clip.length)
                steps.add (step ("clip.split", object ({ { "clip", (int)clip.id.value }, { "at", (juce::int64)at } })));
    return performAll (steps.size() == 1 ? "Slice clip" : "Slice clips", steps);
}

std::vector<model::Ticks> Playlist::findHits (model::ClipId id, float sensitivity) const
{
    const auto& project = session.getProject();
    const auto* clip = project.findClip (id);
    const auto* audio = clip != nullptr ? std::get_if<model::AudioClip> (&clip->content) : nullptr;
    if (audio == nullptr || clip->length <= 1)
        return {};
    std::unique_ptr<juce::AudioFormatReader> reader (
        dsp::SamplerProcessor::getFormats().createReaderFor (session.resolveAudioFile (audio->file)));
    constexpr double longest = 20.0 * 60.0; // seconds: longer files are not read whole for this
    if (reader == nullptr || reader->sampleRate <= 0.0 ||
        (double)reader->lengthInSamples / reader->sampleRate > longest)
        return {};

    // The part of the file the clip plays, as heard (a reversed clip plays its file backwards).
    const model::TempoMap map (project.settings);
    const auto rate = reader->sampleRate;
    const auto total = (juce::int64)reader->lengthInSamples;
    juce::AudioBuffer<float> file ((int)reader->numChannels, (int)total);
    reader->read (&file, 0, (int)total, 0, true, true);
    if (audio->reversed)
        file.reverse (0, (int)total);
    const auto from =
        juce::jlimit<juce::int64> (0, total, (juce::int64)(model::secondsInFile (map, *clip, *audio, 0.0) * rate));
    const auto to = juce::jlimit<juce::int64> (
        from, total, (juce::int64)(model::secondsInFile (map, *clip, *audio, (double)clip->length) * rate));
    if (to - from < (juce::int64)(rate * 0.05))
        return {};
    juce::AudioBuffer<float> played (file.getNumChannels(), (int)(to - from));
    for (int c = 0; c < file.getNumChannels(); ++c)
        played.copyFrom (c, 0, file, c, (int)from, (int)(to - from));

    // Each hit back to song ticks: secondsInFile grows with the ticks, so search for it.
    std::vector<model::Ticks> hits;
    for (auto point : dsp::slicing::byTransients (played, rate, sensitivity))
    {
        if (point <= 0)
            continue;
        const auto seconds = (double)(from + point) / rate;
        model::Ticks low = 0, high = clip->length;
        while (high - low > 1)
        {
            const auto middle = (low + high) / 2;
            (model::secondsInFile (map, *clip, *audio, (double)middle) < seconds ? low : high) = middle;
        }
        if (high > 0 && high < clip->length && (hits.empty() || high > hits.back()))
            hits.push_back (high);
    }
    return hits;
}

bool Playlist::sliceAtHits (model::ClipId id, float sensitivity)
{
    const auto hits = findHits (id, sensitivity);
    const auto* clip = session.getProject().findClip (id);
    if (hits.empty() || clip == nullptr)
        return false;
    // The latest cut first: the clip keeps its id as the part before each cut.
    juce::Array<juce::var> steps;
    for (auto it = hits.rbegin(); it != hits.rend(); ++it)
        steps.add (
            step ("clip.split", object ({ { "clip", (int)id.value }, { "at", (juce::int64)(clip->start + *it) } })));
    return performAll ("Slice clip at hits", steps);
}

std::vector<model::Ticks> Playlist::paintPositions (model::Ticks from, model::Ticks to) const
{
    std::vector<model::Ticks> positions;
    const auto* pattern = session.getProject().findPattern (session.getCurrentPattern());
    if (pattern == nullptr || pattern->length <= 0)
        return positions;
    for (auto start = from; positions.empty() || start < to; start += pattern->length)
        positions.push_back (start);
    return positions;
}

bool Playlist::paintPattern (int row, model::Ticks from, model::Ticks to)
{
    const auto pattern = session.getCurrentPattern();
    const auto positions = paintPositions (from, to);
    if (positions.empty() || row < 0)
        return false;
    if (positions.size() == 1)
        return placePattern (row, from);

    const auto lane = ensureLane (row);
    if (! lane.isValid())
        return false;
    juce::Array<juce::var> steps;
    for (auto start : positions)
        steps.add (step ("clip.addPattern", object ({ { "lane", (int)lane.value },
                                                      { "pattern", (int)pattern.value },
                                                      { "start", (juce::int64)start } })));
    return performAll ("Paint pattern", steps);
}

//==============================================================================
bool Playlist::perform (const juce::String& command, const juce::var& parameters)
{
    juce::String error;
    return performJoiningMade (commands::CommandRegistry::get().create (command, parameters, error));
}

void Playlist::madeForNext (uint64_t stateBefore)
{
    // Steps already waiting right before these stay in (the first pattern, then the tracks for its clip).
    if (madeForNextEdit && madeForNextEdit->second == stateBefore)
        stateBefore = madeForNextEdit->first;
    madeForNextEdit = { stateBefore, session.getHistory().getStateId() };
}

bool Playlist::performJoiningMade (std::unique_ptr<commands::Command> command)
{
    auto& history = session.getHistory();
    // One click, one undo step: the tracks (and the pattern) made for this edit join it, if nothing else
    // happened in between.
    std::optional<uint64_t> joinSince;
    if (const auto made = std::exchange (madeForNextEdit, std::nullopt); made && made->second == history.getStateId())
        joinSince = made->first;
    if (command == nullptr || history.perform (std::move (command)).failed())
        return false;
    if (joinSince)
        history.joinStepsSince (*joinSince);
    return true;
}

bool Playlist::ensurePattern()
{
    if (session.getProject().findPattern (session.getCurrentPattern()) != nullptr)
        return true;
    juce::String error;
    auto command = commands::CommandRegistry::get().create (
        "pattern.add", object ({ { "length", (int)session.getProject().settings.timeSignature.barTicks() } }), error);
    auto& history = session.getHistory();
    const auto state = history.getStateId();
    if (command == nullptr || history.perform (std::move (command)).failed())
        return false;
    madeForNext (state);
    return session.getProject().findPattern (session.getCurrentPattern()) != nullptr;
}

model::LaneId Playlist::ensureLane (int row)
{
    const auto& existing = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    if (index < (int)existing.size())
        return existing[(size_t)index].id;

    // Rows below the last lane are empty tracks waiting to be used: create them (one undo step).
    juce::Array<juce::var> steps;
    for (auto i = (int)existing.size(); i <= index; ++i)
        steps.add (object ({ { "command", "lane.add" }, { "parameters", object ({}) } }));

    juce::String error;
    auto transaction = commands::CommandRegistry::get().createTransaction (
        object ({ { "description", "Add playlist tracks" }, { "commands", steps } }), error);
    auto& history = session.getHistory();
    const auto state = history.getStateId();
    if (transaction == nullptr || history.perform (std::move (transaction)).failed())
        return {};
    madeForNext (state); // the clip that goes there joins this step

    return session.getProject().playlist.lanes[(size_t)index].id;
}

bool Playlist::placePattern (int row, model::Ticks start)
{
    const auto pattern = session.getCurrentPattern();
    if (! pattern.isValid() || row < 0)
        return false;

    const auto lane = ensureLane (row);
    return lane.isValid() && perform ("clip.addPattern", object ({ { "lane", (int)lane.value },
                                                                   { "pattern", (int)pattern.value },
                                                                   { "start", (juce::int64)start } }));
}

bool Playlist::moveClip (model::ClipId clip, int row, model::Ticks start)
{
    const auto lane = ensureLane (row);
    return lane.isValid() &&
           perform (
               "clip.set",
               object ({ { "clip", (int)clip.value }, { "lane", (int)lane.value }, { "start", (juce::int64)start } }));
}

bool Playlist::resizeClip (model::ClipId clip, model::Ticks length)
{
    return perform ("clip.set", object ({ { "clip", (int)clip.value }, { "length", (juce::int64)length } }));
}

bool Playlist::insertBars (model::Ticks at, int bars)
{
    if (at < 0 || bars < 1)
        return false;
    auto params = std::make_unique<juce::DynamicObject>();
    params->setProperty ("at", (juce::int64)at);
    const model::Ticks length = barTicks (session.getProject()) * (model::Ticks)bars;
    params->setProperty ("length", (juce::int64)length);
    return perform ("playlist.insertTime", juce::var (params.release()));
}

bool Playlist::addMarker (model::Ticks at, const juce::String& name)
{
    auto params = object ({ { "at", (juce::int64)at } });
    if (name.isNotEmpty())
        params.getDynamicObject()->setProperty ("name", name);
    return perform ("marker.add", params);
}

bool Playlist::renameMarker (model::MarkerId id, const juce::String& name)
{
    return perform ("marker.set", object ({ { "marker", (int)id.value }, { "name", name } }));
}

bool Playlist::moveMarker (model::MarkerId id, model::Ticks at)
{
    return perform ("marker.set", object ({ { "marker", (int)id.value }, { "at", (juce::int64)at } }));
}

bool Playlist::removeMarker (model::MarkerId id)
{
    return perform ("marker.remove", object ({ { "marker", (int)id.value } }));
}

bool Playlist::setTempoChange (model::Ticks at, double bpm, std::optional<model::Ticks> from)
{
    auto params = object ({ { "at", (juce::int64)at }, { "bpm", bpm } });
    if (from)
        params.getDynamicObject()->setProperty ("from", (juce::int64)*from);
    return perform ("project.setTempoChange", params);
}

bool Playlist::removeTempoChange (model::Ticks at)
{
    return perform ("project.removeTempoChange", object ({ { "at", (juce::int64)at } }));
}

const model::Marker* Playlist::findMarker (model::MarkerId id) const
{
    for (auto& m : session.getProject().playlist.markers)
        if (m.id == id)
            return &m;
    return nullptr;
}

void Playlist::jumpTo (model::Ticks at)
{
    auto& edit = session.getEdit();
    edit.getTransport().setPosition (engine::ticksToTime (edit, (double)at));
    timerCallback();
}

bool Playlist::makeClipUnique (model::ClipId clip)
{
    juce::String error;
    auto command =
        commands::CommandRegistry::get().create ("clip.makeUnique", object ({ { "clip", (int)clip.value } }), error);
    auto* raw = command.get();
    if (command == nullptr || ! session.getHistory().perform (std::move (command)).wasOk())
        return false;
    // The copy is what the Piano Roll and Channel Rack edit now.
    session.setCurrentPattern (model::PatternId { (uint32_t)(int)raw->getResult()["pattern"] });
    return true;
}

bool Playlist::deleteClip (model::ClipId clip)
{
    return perform ("clip.remove", object ({ { "clip", (int)clip.value } }));
}

bool Playlist::setLaneMuted (int row, bool muted)
{
    const auto& existing = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return row >= 0 && index < (int)existing.size() &&
           perform ("lane.set", object ({ { "lane", (int)existing[(size_t)index].id.value }, { "muted", muted } }));
}

bool Playlist::renameLane (int row, const juce::String& newName)
{
    const auto& existing = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return row >= 0 && index < (int)existing.size() &&
           perform ("lane.set", object ({ { "lane", (int)existing[(size_t)index].id.value }, { "name", newName } }));
}

bool Playlist::setLaneColour (int row, juce::uint32 argb)
{
    const auto& existing = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return row >= 0 && index < (int)existing.size() &&
           perform ("lane.set", object ({ { "lane", (int)existing[(size_t)index].id.value },
                                          { "colour", ColourMenu::toText (argb) } }));
}

bool Playlist::removeLane (int row)
{
    const auto& existing = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return row >= 0 && index < (int)existing.size() &&
           perform ("lane.remove", object ({ { "lane", (int)existing[(size_t)index].id.value } }));
}

std::vector<int> Playlist::getVisibleLanes() const
{
    const auto& project = session.getProject();
    std::vector<int> visible;
    for (size_t i = 0; i < project.playlist.lanes.size(); ++i)
        if (! project.isLaneHidden (project.playlist.lanes[i].id))
            visible.push_back ((int)i);
    return visible;
}

int Playlist::laneIndexOfRow (int row) const
{
    const auto visible = getVisibleLanes();
    if (row < (int)visible.size())
        return visible[(size_t)juce::jmax (0, row)];
    return (int)session.getProject().playlist.lanes.size() + row - (int)visible.size();
}

int Playlist::rowOfLaneIndex (int laneIndex) const
{
    const auto visible = getVisibleLanes();
    const auto it = std::find (visible.begin(), visible.end(), laneIndex);
    return it != visible.end() ? (int)(it - visible.begin()) : -1;
}

bool Playlist::groupLaneWithAbove (int row)
{
    const auto& all = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row), above = laneIndexOfRow (row - 1);
    if (row <= 0 || index >= (int)all.size())
        return false;
    // Under the track above; if that one is itself in a group with others like this one, into its group.
    const auto& upper = all[(size_t)above];
    const auto& lane = all[(size_t)index];
    const auto target = upper.group == lane.group || upper.group.isValid() == false ? upper.id : upper.group;
    return perform ("lane.set", object ({ { "lane", (int)lane.id.value }, { "group", (int)target.value } }));
}

bool Playlist::ungroupLane (int row)
{
    const auto& project = session.getProject();
    const auto index = laneIndexOfRow (row);
    if (index >= (int)project.playlist.lanes.size())
        return false;
    const auto& lane = project.playlist.lanes[(size_t)index];
    const auto* parent = project.findLane (lane.group);
    return parent != nullptr &&
           perform ("lane.set", object ({ { "lane", (int)lane.id.value }, { "group", (int)parent->group.value } }));
}

bool Playlist::setLaneSolo (int row, bool solo)
{
    const auto& all = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return row >= 0 && index < (int)all.size() &&
           perform ("lane.set", object ({ { "lane", (int)all[(size_t)index].id.value }, { "solo", solo } }));
}

namespace
{
/** The end of the tracks that move with lane `index`: it, and the tracks grouped under it right below it. */
int blockEnd (const model::Project& project, int index)
{
    const auto& lanes = project.playlist.lanes;
    auto end = index + 1;
    while (end < (int)lanes.size() && project.isLaneGroupedUnder (lanes[(size_t)end].id, lanes[(size_t)index].id))
        ++end;
    return end;
}

/** Where lane `index` goes (lane.move's index) to take the place of `sibling`, a track of its group. */
int indexToTakePlaceOf (const model::Project& project, int index, int sibling)
{
    return sibling < index ? sibling : blockEnd (project, sibling) - (blockEnd (project, index) - index);
}
} // namespace

int Playlist::siblingForMove (int row, int direction) const
{
    const auto& project = session.getProject();
    const auto& trackList = project.playlist.lanes;
    const auto index = laneIndexOfRow (row);
    if (row < 0 || index >= (int)trackList.size() || direction == 0)
        return -1;
    const auto group = trackList[(size_t)index].group;
    if (direction < 0)
    {
        for (auto i = index - 1; i >= 0; --i)
        {
            if (trackList[(size_t)i].id == group)
                return -1; // the group's own track: first in it
            if (trackList[(size_t)i].group == group)
                return i;
        }
        return -1;
    }
    const auto next = blockEnd (project, index);
    return next < (int)trackList.size() && trackList[(size_t)next].group == group ? next : -1;
}

bool Playlist::canMoveLane (int row, int direction) const { return siblingForMove (row, direction) >= 0; }

bool Playlist::moveLane (int row, int direction)
{
    const auto sibling = siblingForMove (row, direction);
    if (sibling < 0)
        return false;
    const auto& project = session.getProject();
    const auto index = laneIndexOfRow (row);
    return perform ("lane.move", object ({ { "lane", (int)project.playlist.lanes[(size_t)index].id.value },
                                           { "index", indexToTakePlaceOf (project, index, sibling) } }));
}

bool Playlist::moveLaneToRow (int row, int toRow)
{
    const auto& project = session.getProject();
    const auto& trackList = project.playlist.lanes;
    const auto index = laneIndexOfRow (row), target = laneIndexOfRow (toRow);
    if (row < 0 || toRow < 0 || index >= (int)trackList.size() || target >= (int)trackList.size())
        return false;
    // The track of its group at the drop: the one there, or the group (of its group) that one is in.
    const auto group = trackList[(size_t)index].group;
    auto sibling = target;
    for (int depth = 0; sibling >= 0 && trackList[(size_t)sibling].group != group && depth < 64; ++depth)
    {
        const auto up = trackList[(size_t)sibling].group;
        if (! up.isValid())
            return false; // outside its group
        const auto found =
            std::find_if (trackList.begin(), trackList.end(), [&] (const model::Lane& l) { return l.id == up; });
        sibling = found != trackList.end() ? (int)(found - trackList.begin()) : -1;
    }
    if (sibling < 0 || sibling == index || (sibling > index && sibling < blockEnd (project, index)))
        return false;
    return perform ("lane.move", object ({ { "lane", (int)trackList[(size_t)index].id.value },
                                           { "index", indexToTakePlaceOf (project, index, sibling) } }));
}

bool Playlist::setLaneCollapsed (int row, bool collapsed)
{
    const auto& all = session.getProject().playlist.lanes;
    const auto index = laneIndexOfRow (row);
    return index < (int)all.size() &&
           perform ("lane.set", object ({ { "lane", (int)all[(size_t)index].id.value }, { "collapsed", collapsed } }));
}

//==============================================================================
void Playlist::handleAsyncUpdate()
{
    // Deleted clips (or undone ones) leave the selection.
    if (std::any_of (selection.begin(), selection.end(),
                     [this] (model::ClipId id) { return session.getProject().findClip (id) == nullptr; }))
        setSelection (selection);
    updateHighlight(); // a clip's target may have gone or come back (undo)
    updateScrollBars();
    repaint();
}

void Playlist::paint (juce::Graphics& g) { g.fillAll (themeOf (*this).get ("panelHeader")); }

void Playlist::resized()
{
    auto area = getLocalBounds();
    auto toolbar = area.removeFromTop (toolbarHeight).reduced (4, 3);
    for (auto& b : toolButtons)
        b.setBounds (toolbar.removeFromLeft (58));
    toolbar.removeFromLeft (8);
    snapChoice.setBounds (toolbar.removeFromLeft (150));
    toolbar.removeFromLeft (8);
    timelineControls.setBounds (toolbar.removeFromLeft (timelineControls.getPreferredWidth()));

    const int bar = 12;
    vertical.setBounds (area.removeFromRight (bar).withTrimmedTop (rulerHeight).withTrimmedBottom (bar));
    horizontal.setBounds (area.removeFromBottom (bar).withTrimmedLeft (headerWidth));
    ruler->setBounds (area.removeFromTop (rulerHeight).withTrimmedLeft (headerWidth));
    headers->setBounds (area.removeFromLeft (headerWidth));
    lanes->setBounds (area);
    updateScrollBars();
}

void Playlist::updateScrollBars()
{
    model::Ticks end = barTicks (session.getProject()) * 16;
    for (auto& clip : session.getProject().playlist.clips)
        end = juce::jmax (end, clip.start + clip.length + barTicks (session.getProject()) * 8);

    const auto visibleTicks = lanes->getWidth() / pixelsPerBeat * model::ticksPerQuarterNote;
    horizontal.setRangeLimits (0.0, juce::jmax ((double)end, scrollTicks + visibleTicks));
    horizontal.setCurrentRange (scrollTicks, visibleTicks, juce::dontSendNotification);
    vertical.setRangeLimits (0.0, juce::jmax ((double)getNumRows() * rowHeight, scrollY + lanes->getHeight()));
    vertical.setCurrentRange (scrollY, lanes->getHeight(), juce::dontSendNotification);
}

juce::Point<float> Playlist::scrollBy (float dx, float dy)
{
    const auto pixelsPerTick = pixelsPerBeat / model::ticksPerQuarterNote;
    const auto ticksBefore = scrollTicks;
    const auto yBefore = scrollY;
    scrollTicks = juce::jmax (0.0, scrollTicks + (double)dx / pixelsPerTick);
    const auto lowest = juce::jmax (scrollY, (double)getNumRows() * rowHeight - lanes->getHeight());
    scrollY = juce::jlimit (0.0, juce::jmax (0.0, lowest), scrollY + (double)dy);
    if (juce::exactlyEqual (scrollTicks, ticksBefore) && juce::exactlyEqual (scrollY, yBefore))
        return {};
    updateScrollBars();
    repaint();
    return { (float)((scrollTicks - ticksBefore) * pixelsPerTick), (float)(scrollY - yBefore) };
}

void Playlist::scrollBarMoved (juce::ScrollBar* bar, double start)
{
    (bar == &horizontal ? scrollTicks : scrollY) = start;
    repaint();
}

void Playlist::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCtrlDown())
    {
        const auto factor = timeline::wheelZoomFactor (wheel);
        if (e.mods.isShiftDown())
            zoomRows (factor);
        else
            zoom (factor, e.getEventRelativeTo (lanes.get()).position.x);
        return;
    }
    if (e.mods.isShiftDown() || std::abs (wheel.deltaX) > std::abs (wheel.deltaY))
        scrollTicks =
            juce::jmax (0.0, scrollTicks - (double)(wheel.deltaX + (e.mods.isShiftDown() ? wheel.deltaY : 0.0f)) *
                                               16.0 * model::ticksPerQuarterNote);
    else
        scrollY = juce::jmax (0.0, scrollY - (double)wheel.deltaY * 3.0 * rowHeight);

    updateScrollBars();
    repaint();
}

void Playlist::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    zoom (scale, e.getEventRelativeTo (lanes.get()).position.x);
}

bool Playlist::keyPressed (const juce::KeyPress& key)
{
    switch (timeline::zoomKeyOf (key))
    {
    case timeline::ZoomKey::in:
        zoom (timeline::zoomStep);
        return true;
    case timeline::ZoomKey::out:
        zoom (1.0 / timeline::zoomStep);
        return true;
    case timeline::ZoomKey::fit:
        fitSong();
        return true;
    case timeline::ZoomKey::none:
        break;
    }
    return false;
}

void Playlist::zoom (double factor, std::optional<float> aroundX)
{
    const auto x = aroundX.value_or ((float)lanes->getWidth() * 0.5f);
    scrollTicks = timeline::zoomAround (pixelsPerBeat, scrollTicks, (double)x, factor, { 2.0, 400.0 },
                                        model::ticksPerQuarterNote);
    updateScrollBars();
    repaint();
}

void Playlist::zoomRows (double factor)
{
    // The track under the middle of the view stays there.
    const auto middle = (scrollY + lanes->getHeight() * 0.5) / rowHeight;
    rowHeight = juce::jlimit (22, 160, juce::roundToInt (rowHeight * factor));
    scrollY = juce::jmax (0.0, middle * rowHeight - lanes->getHeight() * 0.5);
    updateScrollBars();
    repaint();
}

void Playlist::fitSong()
{
    model::Ticks end = 0;
    for (const auto& clip : session.getProject().playlist.clips)
        end = juce::jmax (end, clip.start + clip.length);
    if (end <= 0)
        end = barTicks (session.getProject()) * 16;
    pixelsPerBeat = juce::jlimit (
        2.0, 400.0, juce::jmax (1, lanes->getWidth()) * 0.97 / ((double)end / model::ticksPerQuarterNote));
    scrollTicks = 0.0;
    updateScrollBars();
    repaint();
}

double Playlist::getVisibleTicks() const { return lanes->getWidth() / pixelsPerBeat * model::ticksPerQuarterNote; }

void Playlist::follow (double ticks)
{
    if (! isFollowing())
        return;
    // Not while the mouse is busy in the Playlist (a drag would jump away under it).
    if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown() && isMouseOverOrDragging (true))
        return;
    if (const auto start = timeline::followPlayhead (ticks, scrollTicks, getVisibleTicks()))
    {
        scrollTicks = *start;
        updateScrollBars();
        repaint();
    }
}

void Playlist::timerCallback()
{
    // The song position is shown in song mode, playing or not.
    double ticks = -1.0;
    if (session.getMode() == Session::Mode::song)
    {
        auto& edit = session.getEdit();
        ticks = engine::timeToTicks (edit, edit.getTransport().getPosition());
    }

    if (std::abs (ticks - playheadTicks) > 1.0)
    {
        // Erase the previous line and ruler triangle, then draw them at the new position.
        // follow() requests a full repaint itself when it scrolls the view.
        const auto repaintHead = [this] (double position)
        {
            if (position < 0.0)
                return;
            const auto x = (int)tickToX ((model::Ticks)position);
            lanes->repaint (x - 1, 0, 3, lanes->getHeight());
            ruler->repaint (x - 6, 0, 13, ruler->getHeight());
        };
        repaintHead (playheadTicks);
        playheadTicks = ticks;
        if (session.isPlaying())
            follow (ticks);
        repaintHead (ticks);
    }
}

} // namespace spinus::ui
