# Colours

Every colour Spinus draws comes from one of three places. Code anywhere else in `src/ui/` asks them for a
colour by its role; it never writes a colour value itself.

| Where | What | How code gets one |
|---|---|---|
| **Theme** (`src/ui/Theme.cpp`) | Colours by role: backgrounds, text, accent, states. A user can change them in a theme file (DESIGN.md §8.3). | `Theme::of (*this).get ("panel")`, or `themeOf (*this)` in files that have it; `Theme::current()` for a window being made |
| **Palette** (`src/ui/Palette.h`) | Fixed colours that are the same in every theme: piano keys, text on a user's colour, shading, the family colours. | `palette::textOn (surface)`, `palette::shade (0.3f)`, `palette::keys::white` |
| **Colour menu** (`src/ui/ColourMenu.h`) | The 14 colours a user picks for channels, patterns, Playlist tracks and inserts. | `ColourMenu::named ("Blue")`; the user's own colour is in the model (`channel.colour`) |

![The palette](images/palette.png)

(The picture is made by a test: `spinus_tests "Palette swatch for the colour guide"` writes
`docs/dev/images/palette.png`.)

## Theme roles

Spinus has one theme, the dark one; a theme file can change any role (`Theme::fromJson`).

### Backgrounds, by depth

| Role | Value | Use for |
|---|---|---|
| `hintBar` | `#16191d` | The hint bar along the bottom. |
| `border` | `#14171b` | Separators, outlines, grid lines (bar lines at full strength, beats and steps with alpha). |
| `background` | `#1e2227` | Behind the panels; windows of their own; text boxes and lists; meter wells; the darker rows of the Piano Roll. |
| `panel` | `#2a2f36` | A panel's content. |
| `panelHeader` | `#343a42` | Title bars, the top bar, buttons, menus, a track's or channel's name box (plain while the channel's instrument is missing, so its red name reads). |

### Text

| Role | Value | Use for |
|---|---|---|
| `text` | `#e6e9ec` | Normal text, menu items included (the accent is only for what is selected or on). Also the playhead and the outline of selected clips and notes. |
| `textDim` | `#9da6b0` | Secondary text: hints, counts, placeholders in empty text boxes ("Search"), things that are off. |
| `dangerText` | `#f58585` | Error text: "Missing: ...", "Stopped: ...", a failed command, an armed record button's dot. |

There is no "disabled" role: something unavailable is `textDim` at alpha 0.5 to 0.6.

### Accent, selection, focus

| Role | Value | Use for |
|---|---|---|
| `accent` | `#e8c547` | The Spinus yellow: buttons that are on, the panel in front (its title bar's line), the selected automation point, what the selected automation clip moves, scroll bars, **solo** (the Mixer's Solo buttons and a soloed Playlist track's light). Text on it: `palette::textOn (accent)` (dark). |
| `accentAlt` | `#5c8dd6` | The second highlight: the selected channel's outline, the current history step, the loop range, tempo changes, patterns without a colour of their own. |

### States

| State | Role | Value | Notes |
|---|---|---|---|
| Playing, on | `success` | `#6ccf6a` | The light of a channel, track or effect that plays; meters below the red zone. |
| Muted | `textDim` at alpha 0.3 | | A light that is off. Muted clips keep their colour at lower alpha. |
| Solo | `accent` | `#e8c547` | |
| Armed / recording | `danger` fill, or `dangerText` on `dangerSurface` | `#e05252`, `#f58585` on `#5a2a2a` | The top bar's record button and audio tracks' arm buttons look the same. |
| Error | `danger` (fills, icons, lines), `dangerText` (text) | `#e05252`, `#f58585` | Missing files and plugins, failed freezes, clipping meters, the slice line. |
| Warning | `warning` | `#e0894a` | Also what turns the sound down: gain reduction, sidechain routes. |
| Success | `success` | `#6ccf6a` | |
| Frozen | `frozen` | `#7cc6e6` | The Freeze snowflake and its progress. |

### Meters, grid, playhead, automation

- **Meters:** `background` well, `success` level, `danger` above the clip point; gain reduction `warning`.
- **Grid:** `border` with alpha by weight (bar 1.0, beat about 0.5, step about 0.2).
- **Playhead:** `text`, one pixel wide.
- **Automation:** `automation` (`#9a7ad6`) for automation clips and curves.

## Palette (fixed colours)

| Name | Value | Use for |
|---|---|---|
| `palette::textOn (surface)` | `ink` `#15171b` or `paper` `#f3f4f6` | Text on any coloured surface: a channel's name box, a clip, a badge, the current history step. It picks whichever stands out more (WCAG contrast). |
| `palette::shade (alpha)` | black at `alpha` | Darkening what is under it whatever its colour: a clip's waveform and note picture, the area outside a clip or pattern, a drop shadow. |
| `palette::keys::white`, `black` | `#e8e8e8`, `#1a1a1a` | Piano keys (Piano Roll, Spinus Tune, Learn this instrument). Note names on white keys are `ink`. |
| `palette::keys::unused`, `unusedBlack` | `#7a7a7a`, `#303030` | Keys that play nothing. |
| `palette::families` | see below | Family colours for agents. |

## Colours a user picks

The **Colour** menu (`ColourMenu::getChoices`): Red `#d65c5c`, Orange `#e0894a`, Yellow `#d8c04a`, Lime
`#9ccc4e`, Green `#6aa84f`, Teal `#4fb3a0`, Cyan `#4fb8d6`, Blue `#5c8dd6`, Indigo `#6f6fd6`, Purple `#9a7ad6`,
Pink `#d67ab8`, Brown `#a0785a`, Grey `#8a8f99`, Slate `#3d4450`.

New items take Blue (channels), Green (patterns), Slate (Playlist and Launcher tracks) and Grey (inserts):
the model's defaults in `src/model/Model.h`. Other places that need a colour of the same kind (the
Browser's format badges) take one of these by name. A user's saved colour is theirs: Spinus never changes it,
and draws text on it with `palette::textOn`.

**Families** (`palette::families`): the colours agents give each family of parts, as the spinus skill tells
them (`skills/spinus/SKILL.md`, "Laying out a song"; a test keeps the two equal). Spinus itself colours
nothing by family.

| Drums | Bass | Guitars | Keys | Pads | Leads | Arps | Synths | FX | Textures |
|---|---|---|---|---|---|---|---|---|---|
| `#d65c5c` | `#d68a4a` | `#d6b84a` | `#5cb8d6` | `#8a7cd6` | `#5cd6a0` | `#5c8ad6` | `#6c9fd6` | `#a8a8a8` | `#7fa88a` |

## Spinus's own devices

The windows of Spinus's own devices (Compressor, EQ, Drum Machine...) also run in other hosts, so they cannot
use the theme. They have a fixed palette of their own, `look` in `src/dsp/DeviceControls.h`, close to the
dark theme. Its `warning` is the theme's, so gain reduction is the same orange in the device and the Mixer.

## Rules

1. **No literal colours in `src/ui/` outside the palette.** No `juce::Colour (0x...)`, `juce::Colours::...`,
   `Colour::fromRGB` and the like. Ask the theme or the palette. `juce::Colours::transparentBlack` is allowed
   (it means "no colour"). The `[palette]` tests (`tests/ui/PaletteTests.cpp`, run in CI) fail on a new one
   and print where it is.
2. **A justified one-off** goes in `src/ui/colour-allowlist.txt` with its reason (`File.cpp | text on the
   line | why`). An entry that no longer matches anything fails the test too.
3. **Alpha:** derive shades from a role with `withAlpha` instead of adding a role. Conventions: 0.08 to 0.15 for
   a tint behind something (a highlighted row, the loop range), 0.3 to 0.45 for "off" or ghosted, 0.6 for
   dragged or secondary, 0.85 to 0.9 for a clip's body. `brighter`, `darker` and `interpolatedWith` on a role
   are fine too.
4. **Contrast:** body text needs at least 4.5:1 against what it is drawn on (WCAG AA). The tests check every
   text role on every background, buttons, menus, and text on the colours a user picks. On a user's colour the
   best text colour reaches at least 4:1: mid colours (red, blue, brown) cannot reach 4.5 with any text colour,
   so names drawn on them are short and bold.
5. **Colour is never the only signal.** Pair it with text or a sign: "Missing:" before a red name, the ● on the
   record button, the snowflake for Freeze, an outline for the selected channel, the light's place for solo
   and mute (and their help text).
6. **Meaning stays put.** A role means one thing everywhere: red is an error or recording, never "selected".

## Adding a role

1. Add it to `builtIn` in `src/ui/Theme.cpp` with its value and a short comment. A theme file that leaves it
   out gets that value.
2. Check its contrast if text is drawn in it or on it (add it to "Theme text is readable" in
   `tests/ui/PaletteTests.cpp`).
3. Add it to the tables above, and regenerate the swatch:
   `spinus_tests "Palette swatch for the colour guide"` (run it hidden, as the other screenshot tests).

A fixed colour that must not follow the theme goes in `src/ui/Palette.h` instead, with a comment saying why.
