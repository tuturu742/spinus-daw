# Spinus from the command line

Spinus can make, check and render songs without its window, from a terminal. This is for scripts and for
AI coding agents: they write a song as a list of steps, and Spinus carries the steps out with the same
commands its own buttons use, then saves an ordinary project you open as usual.

None of these use a sound card or open a window, and none of them change your settings, your recent
projects or your logs. The exceptions are `--learn`, which keeps what it learns of an instrument, as
**Learn this instrument** does, and `--analyze`, which keeps what it measures of a song with your analyzed songs.

| Option | What it does |
|---|---|
| `spinus --run <script.json> --save <folder>` | Runs a script's steps on a new project (or on `--open <project>`) and saves it into the folder. |
| `spinus --check <project>` | Opens a project and prints what it holds, and what is missing on this computer. |
| `spinus --render <project> --out <file>` | Renders the song, as File › Export does, and prints how loud it is. |
| `spinus --describe <device>` | Prints a device's settings, presets, pads and kits. `--describe all` covers every one. |
| `spinus --learn <project> --device <id>` | Learns the instrument of one of the project's devices by ear ([below](#learning-an-instrument)) and keeps what it learns. |
| `spinus --presets <project>` | Prints the presets `device.loadPreset` can load on each of the project's devices, plugins too. `--device <id>` for one, `--find <words>` to narrow them. |
| `spinus --analyze <song or folder>` | Analyzes songs as references ([below](#analyzing-songs)) and keeps what it measures. |
| `spinus --songs` | Lists the songs analyzed so far, each with its folder (`--folder <folder>` for one folder's). `spinus --song <name>` prints what was measured of one. |
| `spinus --commands` | Prints every command and its parameters (JSON Schema). |
| `spinus --help` | Lists these options. |

Each option prints JSON, one object per line, so a program can read it. An option Spinus doesn't know
(`--hepl`, `--list`) is refused with "unknown option" and the list above, exit code 1: none of these ever
opens Spinus's window. Only `spinus` alone, `spinus <project>` or `spinus --no-audio` does.

A few more options, for checking and for tools:

| Option | What it does |
|---|---|
| `spinus --version` | Prints Spinus's version and ends. |
| `spinus --no-audio` | Opens Spinus's window as usual, but without a sound card: nothing plays out loud. Useful when the sound card stops Spinus from starting. Add a project to open it too. |
| `spinus --agent-port <port>` | Opens Spinus's window as usual with the [live interface for agents](agents.md) on at this port (1024 to 65535) for this run only, with the saved token: for a second Spinus beside your own, each agent with its own. Nothing is saved: your own Spinus keeps its port and switch. The environment variable `SPINUS_AGENT_PORT` does the same where the command line is fixed; the option wins. A value that isn't such a port is refused, exit code 1. |
| `spinus --snapshot <file.png>` | Draws an empty Spinus main window (1280 by 800, with the Mixer and Piano Roll open) into a picture and ends, without showing the window or opening a sound card. For screenshots and tools. |
| `spinus --self-test [<folder>]` | Checks that Spinus works on this computer ([Troubleshooting](troubleshooting.md)). |

**In the Flatpak**, start Spinus as `flatpak run io.github.tuturu742.spinus` followed by the option:

```sh
flatpak run io.github.tuturu742.spinus --check ~/Music/Song
```

From the **AppImage**, run the AppImage file with the option. **On Windows**, use
`"$env:LOCALAPPDATA\Programs\Spinus DAW\spinus.exe"` in PowerShell, and add `| Out-Host` so the output
shows.

## A script

A script is a JSON file holding a list of steps. Most steps are a **command**: its name and its parameters,
as `spinus --commands` lists them.

```json
{"command": "channel.add", "params": {"name": "Bass", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "bass"}
```

**`as` names the step's result.** `channel.add`'s result is the new channel's IDs: `{"channel": 5,
"insert": 7, "device": 6}`. A later step writes `"$bass.channel"`, `"$bass.insert"` or `"$bass.device"`
where it needs one of them. `"$3.pattern"` is the third step's result. `channel.replaceInstrument` (another
instrument on a channel, keeping its notes) gives the new instrument's `"device"` the same way.

Without `--save`, nothing is saved: a dry run that checks every step. Each command is one undo step, exactly
as if you had done it yourself. A step that fails stops the script:
nothing after it runs, and nothing is saved. Add `--keep-going` to run the rest anyway and save what
worked.

Spinus colours nothing by itself: channels, patterns and Playlist tracks keep Spinus's default colours unless
the script sets them (`channel.set`, `pattern.set`, `lane.set` with a `colour`). The Spinus skills for coding
agents say which colour each family of instruments gets.

Times are in **ticks**: 960 per quarter note, so a 4/4 bar is 3840. Notes are MIDI numbers: the Piano Roll's
C5 is 60.

Two steps change a device's sounds rather than the project. They are **actions**:

| Action | Parameters | What it does |
|---|---|---|
| `loadKit` | `device`, `kit` | Loads a Drum Machine kit: "Spinus Synth Kit", a [factory kit](starter-pack.md) ("Shrike", "Starling", "Magpie", "Raven"), or a `.spinuskit` file. |
| `loadSamples` | `device`, `files`, `pad` | Loads audio files into a [Sampler](sampler.md) (all of them, as a new set of zones), or into a Drum Machine's pads, one per pad from `pad` (1 to 16). |

```json
{"action": "loadKit", "params": {"device": "$drums.device", "kit": "Magpie"}}
```

A file named without a folder (`"loop.flac"`) is looked for beside the script first. Audio files a song uses
are copied into the project's `audio` folder when it is saved, as when you save a project yourself.

## An example song

This script makes two bars of drums, a Reese bass and a warm pad. The pad dips on every kick and goes to
a reverb on a send. It plays twice on the Playlist, with a filter sweep, a little faster the second time
(a tempo change at bar 3).

```json
[
 {"command": "project.setTempo", "params": {"bpm": 120}},
 {"command": "channel.add", "params": {"name": "Drums", "instrument": {"kind": "stock", "stockType": "spinus.drum-machine"}}, "as": "drums"},
 {"action": "loadKit", "params": {"device": "$drums.device", "kit": "Magpie"}},
 {"command": "channel.add", "params": {"name": "Bass", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "bass"},
 {"command": "device.loadPreset", "params": {"device": "$bass.device", "preset": "Reese Bass"}},
 {"command": "channel.add", "params": {"name": "Pad", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "pad"},
 {"command": "device.loadPreset", "params": {"device": "$pad.device", "preset": "Warm Pad"}},

 {"command": "insert.add", "params": {"name": "Reverb"}, "as": "reverb"},
 {"command": "insert.addEffect", "params": {"insert": "$reverb.insert", "device": {"kind": "stock", "stockType": "bundled.dragonfly.hall"}}},
 {"command": "insert.setSend", "params": {"insert": "$pad.insert", "target": "$reverb.insert", "levelDb": -12}},
 {"command": "insert.addEffect", "params": {"insert": "$pad.insert", "device": {"kind": "stock", "stockType": "spinus.ducker"}}},
 {"command": "insert.setSidechain", "params": {"insert": "$pad.insert", "source": "$drums.insert"}},
 {"command": "insert.addEffect", "params": {"insert": "$pad.insert", "device": {"kind": "stock", "stockType": "spinus.filter"}}, "as": "filter"},

 {"command": "pattern.add", "params": {"name": "Loop", "length": 7680}, "as": "loop"},
 {"command": "pattern.setNotes", "params": {"pattern": "$loop.pattern", "channel": "$drums.channel", "notes": [
   {"start": 0, "length": 240, "pitch": 60, "velocity": 0.9}, {"start": 960, "length": 240, "pitch": 61, "velocity": 0.8},
   {"start": 1920, "length": 240, "pitch": 60, "velocity": 0.9}, {"start": 2880, "length": 240, "pitch": 61, "velocity": 0.8},
   {"start": 3840, "length": 240, "pitch": 60, "velocity": 0.9}, {"start": 4800, "length": 240, "pitch": 61, "velocity": 0.8},
   {"start": 5760, "length": 240, "pitch": 60, "velocity": 0.9}, {"start": 6720, "length": 240, "pitch": 61, "velocity": 0.8}]}},
 {"command": "pattern.setNotes", "params": {"pattern": "$loop.pattern", "channel": "$bass.channel", "notes": [
   {"start": 0, "length": 1800, "pitch": 33, "velocity": 0.8}, {"start": 1920, "length": 1800, "pitch": 33, "velocity": 0.8},
   {"start": 3840, "length": 1800, "pitch": 29, "velocity": 0.8}, {"start": 5760, "length": 1800, "pitch": 31, "velocity": 0.8}]}},
 {"command": "pattern.setNotes", "params": {"pattern": "$loop.pattern", "channel": "$pad.channel", "notes": [
   {"start": 0, "length": 3840, "pitch": 57, "velocity": 0.6}, {"start": 0, "length": 3840, "pitch": 60, "velocity": 0.6},
   {"start": 0, "length": 3840, "pitch": 64, "velocity": 0.6}, {"start": 3840, "length": 3840, "pitch": 53, "velocity": 0.6},
   {"start": 3840, "length": 3840, "pitch": 57, "velocity": 0.6}, {"start": 3840, "length": 3840, "pitch": 60, "velocity": 0.6}]}},

 {"command": "lane.add", "params": {"name": "Music"}, "as": "lane"},
 {"command": "clip.addPattern", "params": {"lane": "$lane.lane", "pattern": "$loop.pattern", "start": 0}},
 {"command": "clip.addPattern", "params": {"lane": "$lane.lane", "pattern": "$loop.pattern", "start": 7680}},
 {"command": "clip.addAutomation", "params": {"laneName": "Filter sweep", "start": 0, "length": 15360,
   "target": {"kind": "deviceParameter", "device": "$filter.device", "parameterId": "cutoff"},
   "points": [{"time": 0, "value": 0.3}, {"time": 15360, "value": 1.0}]}},
 {"command": "marker.add", "params": {"at": 0, "name": "Intro"}},
 {"command": "project.setTempoChange", "params": {"at": 7680, "bpm": 126}}
]
```

Dragonfly Hall is one of the [free plugins](free-plugins.md): get it first, or use Spinus's own effects only.

```sh
spinus --run song.json --save ~/Music/Example
spinus --check ~/Music/Example
spinus --render ~/Music/Example --out ~/Music/Example.wav --stems ~/Music/Example-stems
```

`--run` prints a line per step, such as `{"step": 4, "command": "channel.add", "ok": true, "result":
{"channel": 5, "insert": 7, "device": 6}}`, then `{"saved": "..."}`.

A `device.loadPreset` step on a channel's instrument also has `"sound"`: Spinus plays four keys on a copy of
the instrument nobody hears and says whether the sound now plays away from its keys, since a preset can hold a
capo, a transposition or an octave: `{"measured": true, "semitones": 3, "cents": 0.4, "note": "this sound plays
3 semitones above its keys (a capo or a transposition saved in the sound): write the part 3 semitones lower, or
change the setting that causes it"}`. There is no `note` when it plays at its keys, and `{"measured": false,
"notMeasured": "..."}` when it couldn't be heard (a sampler still loading). It takes a second or two.

A step's line also has `"problems"` when a plugin got into trouble during it: one
[in a separate process](plugins.md#when-a-plugin-stops-answering) that stopped answering and was switched
off, or one that could not be loaded (`"device 6: <plugin> did not answer while it loaded (60 s), so Spinus
ended its process and left it out..."`). The step itself may still be `"ok": true`: the channel is there,
with its instrument missing. A script runs with nobody at the screen, so a plugin that asks something in a
window of its own is waited for no longer than one that says nothing.

### Automation in the control's units

An automation point takes `text` instead of `value`, in the units the control shows: `"-6 dB"` for a
volume, `"30% L"` for a pan, `"1.2 kHz"` or `"Low cut"` for a device's setting. This works in scripts run
with `--run` (the plain commands take `value`, 0 to 1):

```json
{"command": "clip.addAutomation", "params": {"laneName": "Fade out", "start": 0, "length": 15360,
  "target": {"kind": "channelVolume", "channel": "$pad.channel"},
  "points": [{"time": 0, "text": "0 dB"}, {"time": 15360, "text": "-40 dB"}]}}
```

A pan's text is `"30% L"`, `"20% R"` or `"C"` (the middle). As `value`, a pan is 0 (left) to 1 (right),
0.5 in the middle, and a volume is 6 dB at 1, then dB = 20 × ln(value) + 6: 0 dB is 0.741, -6 dB 0.549,
-12 dB 0.407, -24 dB 0.223.

## Checking a project

`spinus --check <project>` prints the project's tempo, key, length in bars and seconds, its channels
(instrument, the Drum Machine's kit, how many samples a Sampler has), its inserts (effects, with what a
[learned effect](mixer.md#learn-this-effect) is good for and what its settings do under `learned`, sends, where a
sidechain comes from), its patterns (bars, how many notes), lanes with their clips (each clip's number, the bar it starts on, its
length in bars and what it plays: a pattern, an audio file or automation), how many clips of each kind, and
markers. Under `problems`
it lists what is missing here: a plugin that isn't installed (or that did not answer while it loaded, with
what happened), an audio file that isn't there. It ends with
code 0 when nothing is missing, 3 when something is, and 1 when the project doesn't open.

Under `lookAt` it lists, in plain words with bars, where an instrument may not be playing what is written:
a sound that plays some semitones or an octave away from its keys or is tuned off the scale (`--check` listens
to each playing instrument for this, a second or two each and about ten seconds in all at most; the channel
also has it under `sound`), notes on keys that a [learned instrument](channel-rack.md#learn-this-instrument)
doesn't play as notes, two parts a semitone apart for a fifth or more of a section, and a pitch wheel left
bent while new notes start or bent under a chord. These are things to look at, not errors: they don't change
the exit code. [Coding agents](agents.md#when-an-instrument-doesnt-play-what-was-written) has an example of
each.

Each channel says whether anything plays it (`"used"`): a clip on the Playlist or in the launcher with
notes for it, or an audio clip on it. `unusedChannels` lists the ones nothing plays. That isn't a problem
(the exit code stays 0), but it's often a mistake in a script.

A channel whose instrument Spinus has learned (**Learn this instrument...** in the channel's menu) also has
`keys`: each of the instrument's modes, with how to enter it, the keys that play (`plays`, as runs of key
numbers, and `playsInWords`: "E2 to G6") and its `switches` and `special` keys by number, name and what they
do ("palm mute"). Write notes only on keys that play: a note on a switch key changes the instrument instead of
sounding. A mode that plays chords from chord keys (a guitar's strummer) has no `plays`: it has `chordKeys` (the
lowest and highest), its `patterns` (the keys that play the chord held, by number, name and what they do) and
`howToPlayChords`, which says how to hold each chord and press a pattern key with it. Notes on how to play,
written by you or an agent in Learn this instrument, are under `howToPlay` (the instrument's, and each mode's). Instruments that play every key (Spinus's own synths, Surge XT, OB-Xf, Odin 2) have no `keys`.
Outside agents get the same in `song_summary`.

## Rendering

`spinus --render <project> --out <file>` writes the song as WAV (24-bit), FLAC, Opus or MP3, by the file's
extension. `--stems <folder>` also writes one file per mixer insert that has sound, straight into that
folder, named by the insert's number and name (`04 Bass.opus`), in the same format. The mix and its stems
come from one render. `--tail <seconds>` sets how long reverbs ring out after the end (2 by default; 0 stops exactly at
the end). `--loop` makes [music that repeats](export.md#music-that-repeats-loops): the files are exactly as long
as the song, with the ring-out mixed into their start.

It prints, for the mix and each stem:

- `seconds`: its length.
- `lufs`: its integrated loudness. This is measured only where it sounds (that's how loudness is measured),
  so a short crash can read as loud as a part playing all song.
- `soundingSeconds`: how long it actually sounds, to tell those apart.
- `truePeakDb`: its true peak. For Opus and MP3 it's the encoded file's peak, and `unencodedTruePeakDb` is
  the render's before encoding: encoding can raise peaks by about 1 dB, so for Opus a limiter ceiling of
  -2 dB is safer than -1 dB.
- `rangeLu`: its loudness range, how far its loud passages are above its quiet ones.
- `width`: the share of its energy at the sides (0 is mono; a wide mix is about 0.2 to 0.4).
- `tone`: where its energy is, as each band's level against the whole in dB: `sub` (under 60 Hz), `bass`
  (60 to 200 Hz), `lowMid` (200 to 500 Hz), `mid` (500 Hz to 2 kHz), `presence` (2 to 6 kHz) and `air`
  (above 6 kHz).
- `tuningCents`, for each stem that has clear pitches (not drums or noise): how far its pitches are from the
  notes of the scale at A = 440 Hz, in cents (above zero is sharp). With it, `tuning` lists each part that is
  10 cents or more from the others, with how to correct it: "Recorder sounds 21 cents sharp of the other
  parts: tune it with its channel's pitch (channel.set with pitchCents -21 added to what it has; the channel's
  Pitch setting in the window) or choose another sound". Instruments played together sound in tune with each
  other up to about 10 cents apart; 20 is heard as an out-of-tune part.

That is how a script can tell that a part is silent, too quiet, or clipping: see
[Loudness Meter](loudness-meter.md) for the numbers streaming services aim for.

## Settings of a device

`spinus --describe spinus.3x-osc` prints every setting of 3x Osc with its ID (the one `device.setParameters`
and automation use), its name, and what it shows at 0, 0.25, 0.5, 0.75 and 1 of its range, plus 3x Osc's
presets. For the Drum Machine it lists the pads, with each pad's note and sound, and the kits. `--describe all`
prints Spinus's own devices and the free plugins installed here, one per line.

A setting with a fixed list of values (a filter type, a mode, a switch) also has `choices`: every value by
name, as `text` takes it (`"Low cut"`, `"Bell"`). So does a plugin's setting that shows only names, such as
Surge XT Effects' `"FX Type"` (`"Delay"`, `"Chorus"`, `"Phaser"`, `"Flanger"`, `"Distortion"`...).

Some effects have a type that decides what their other settings are: Surge XT Effects' settings are named
"FX Parameter 0" to "FX Parameter 11" until a type is chosen, then "Modulation Rate", "Output Mix" and so on
for that type. Give the type in the same `text` (Spinus sets a choice first, then reads the rest as the
effect shows them for it) or in an earlier step: `{"FX Type": "Chorus", "Modulation Rate": "0.5 Hz",
"Output Mix": "30%"}`. A few words of a setting's name are enough when only one setting has them (`"Rate"`,
`"Mix"`), and a name it doesn't have gets an error that lists the settings it has now. The project saves the
type with the settings.

`device.setParameters` also takes settings in their own units through `text`: `{"cutoff": "1.2 kHz",
"attack": "20 ms"}`, so a script rarely needs the 0 to 1 values. This works for any plugin too, VST3,
CLAP, LV2 or VST (the free reverbs, a limiter, Windows plugins): `{"Decay": "2.5 s", "Threshold": "-12 dB"}`,
by the setting's name as the plugin shows it, with the value as it shows it. Spinus reads where on the
setting's range the plugin shows that value. When a plugin can't be read that way, the error says what it
shows at a few points ("-60.0 dB" at 0 ... "0.0 dB" at 1); use `values` (0 to 1) for it then.

The last line of `--describe all` lists the free plugins that aren't installed here (`notInstalled`).
Spinus's own effects have no reverb: that comes from the free plugins (the Dragonfly reverbs; Surge XT
Effects for chorus, phaser, flanger, distortion and more, by its `"FX Type"`). Get them in Spinus with Options › Get free plugins, then scripts can use them.
Echoes need no download: the [Spinus Delay](delay.md) (`spinus.delay`) is Spinus's own, with its time as a
note length at the song's tempo (`{"note": "1/8 dotted", "mix": "100%"}` on a send bus). Without the free
plugins, Spinus's own effects still make a full mix.

## For AI coding agents

To let an agent work on the song **open in Spinus** instead, while you watch, turn on the live interface: see
[Let a coding agent work on your project](agents.md).


Spinus comes with a skill for coding agents (Claude Code, Codex, Cursor and others that read skill
files): [`skills/spinus-songwriter/SKILL.md`](https://github.com/tuturu742/spinus-daw/blob/main/skills/spinus-songwriter/SKILL.md).
It teaches an agent to plan, write, mix, check and render a whole song with these options, using only an
installed Spinus. To use it, copy the `spinus-songwriter` folder into your agent's skills folder (for
Claude Code: `~/.claude/skills/`), then ask the agent for a song.

A shorter, general guide for agents, [`skills/spinus/SKILL.md`](https://github.com/tuturu742/spinus-daw/blob/main/skills/spinus/SKILL.md),
covers both ways in (the live interface and the command line), the rules an agent should keep, and the
facts that are easy to get wrong. Install it the same way, or give it to an agent that reads plain
Markdown files (an `AGENTS.md`, for example).

## Things to know

- Plugins you installed yourself work in scripts by their name and file, as `--describe` can't list them:
  add one in Spinus, save, and look at the project with `--check` to see how it is named.
- A plugin's presets load by name with `device.loadPreset`, like 3x Osc's: its programs, the presets a CLAP
  plugin lists, Surge XT's patches, OB-Xf's and Odin 2's, and the sounds you saved for it with
  [Save a sound](sound-index.md#save-a-sound). `spinus --presets <project>` lists them. It is one undo step, like any command. Some plugins
  only change their sound in their own window (BFD, Ample's): save a sound for them first, then load it by name.
- `--run` and `--render` load Spinus's instruments and effects, and Windows plugins through Wine, as
  Spinus does. A slow plugin makes them slow too.

## Learning an instrument

`spinus --learn <project> --device <id>` does what **Ask the plugin** and **Listen to every key** do in
[Learn this instrument](channel-rack.md#learn-this-instrument), without the window. It loads the instrument with
the sound that device has in the project, asks it for its keys' names, plays every key one at a time and
listens, then keeps what it found for that instrument, on every channel and in every project that uses it. Keys
you marked yourself stay as you set them. `spinus --check` lists the devices' ids.

It prints a `progress` line now and then, and at the end what it learned: `named` (keys the plugin named),
`heard` (keys that did something), `changed`, and `keys` as `--check` shows them. That includes
`soundsOctaves` when the keys sound in another octave: -1 for a bass whose key 40 plays the low E (E1, MIDI
28), and `bank` for a sample player whose loaded bank decides its keys ([Sample banks](channel-rack.md#sample-banks)):
that bank is the one learned. It takes a minute or two. It doesn't read the manual, which needs the AI: use the window for that.

```sh
spinus --learn ~/Music/Song --device 6
```

## Analyzing songs

`spinus --analyze <song or folder>` measures songs as the [Analyzer](analyzer.md) does,
without the window: tempo and bars, key, loudness, the stems, the notes
and drum hits, and the style (sections, chords per bar, drum groove, each part's range). You can name several
songs; a folder means its songs and those one folder down (an album with CD 1 and CD 2). What it measures is
kept with your [saved analyses](analyzer.md#saved-analyses), so the songs then show as analyzed in the
Analyzer, and coding agents can read them.

It needs AI turned on in Spinus (Options › AI) and the analysis engine installed, as the Analyzer does, and it
runs on this computer. A song takes a few minutes; one analyzed before is ready at once. If model files are
missing it says which and how big they are: add `--download-models` to download them first (open-source models
made by others, downloaded once).

It prints a line as each step starts, a line per song at the end (`ok`, and its `key` in the library or the
`error`), and a last line with how many were analyzed.

```sh
spinus --analyze ~/Music/References/Song.flac
spinus --analyze ~/Music/Album --download-models
```

`spinus --songs` lists the analyzed songs, each with the [folder](analyzer.md#folders) you sorted it into
(`folder`, empty for Unsorted); `--folder <folder>` lists only that folder's songs (with the folders inside it),
or `--folder Unsorted` the songs in none. `spinus --song <name>` prints what was measured of one (its
name, part of it, or its key). The exact notes and drum hits of one part come with `--part` (`bass`, `drums`,
`htdemucs_6s/vocals`), between `--from` and `--to` seconds if you like, and only when **Provide full data
through MCP** is ticked in the Analyzer ([why](agents.md#your-analyzed-songs)).

```sh
spinus --songs
spinus --songs --folder "Metal/Power"
spinus --song "Song"
spinus --song "Song" --part bass --from 30 --to 60
```
