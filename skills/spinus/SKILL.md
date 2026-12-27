---
name: spinus
description: Work with Spinus DAW as a coding agent, using only an installed Spinus (no source code). Use when asked to look at, change, mix, check or render a Spinus project or the song open in Spinus, or to build something with Spinus from the command line. For writing a whole song from nothing, also read the spinus-songwriter skill.
---

# Working with Spinus DAW

Spinus is a free digital audio workstation for Linux and Windows, laid out like FL Studio: a **Channel Rack**
(instruments), the **Piano Roll** (notes), **patterns** placed as clips on the **Playlist**, and a **Mixer** of
inserts with effects, sends and sidechains. Every change to a project is a **command**, and each command is one
undo step. You use the same commands its buttons use, in one of two ways:

| Way in | When | What you get |
|---|---|---|
| **The live interface** (MCP) | The user has Spinus open and turned on **Options › AI › Coding agents** | You change the song they are looking at; they hear it at once and can undo you |
| **The command line** | Anything else: new songs, batch work, checks, renders | Scripts run on a project without a window; you save a new project or a copy |

Pick the live interface when it's set up (you have a `spinus` MCP server). Otherwise use the command line.

## Ground rules

1. **Never open Spinus's window yourself.** Only `spinus` alone or `spinus <project>` opens it, on the user's
   screen. On Linux run every command as `env -u DISPLAY -u WAYLAND_DISPLAY spinus --<option> ...`, so even a
   typo can't open a window. Every `--option` prints JSON, one object per line; an unknown one exits with code 1.
2. **Don't overwrite the user's work.** With the command line, save into a new folder (`--save <new folder>`),
   or `--open` their project and `--save` a copy, unless they ask you to change it in place. With the live
   interface, every change is one undo step named "Agent: ..."; tell the user what you changed.
3. **Stay inside what's allowed.** Only use files in the project's folder, the user's sample folders and
   Spinus's starter pack. Don't edit Spinus's settings or its config folder. Never put API keys or tokens in
   files, scripts or messages.
4. **Use what's there.** Prefer Spinus's own instruments and effects (they work on every computer), then the
   free plugins the user has downloaded (`bundled.*`), then their own plugins only when they ask.
5. **Check and measure your work.** You can't hear: check the project and render it after every big change,
   and read the numbers (below).
6. **Original music only.** Don't use copyrighted audio, and don't copy a real recording note for note.

## Finding Spinus

| Install | Run it as (`spinus` below) | Demos, starter samples, manual |
|---|---|---|
| Flatpak | `flatpak run io.github.tuturu742.spinus` | `$(flatpak info --show-location io.github.tuturu742.spinus)/files/share/spinus/{demo,samples}`; manual in `.../files/lib/spinus/ai/docs/user` |
| AppImage | the AppImage file | `--appimage-mount` prints a mount folder (and keeps running until you stop that PID): `<mount>/usr/share/spinus`, manual in `<mount>/usr/lib/spinus/ai/docs/user` |
| Arch package | `spinus` | `/usr/share/spinus/{demo,samples}`; manual in `/usr/share/doc/spinus` |
| Windows (PowerShell) | `& "$env:LOCALAPPDATA\Programs\Spinus DAW\spinus.exe" ... \| Out-Host` | beside `spinus.exe`: `demo\`, `samples\`, `docs\` |

If `spinus --commands` opens a window instead of printing JSON, that Spinus is too old: ask the user to update.

## The live interface (MCP)

The user turns it on in **Options › AI › Coding agents...** and gives you the setup it shows: the address
`http://127.0.0.1:47219/mcp` and a token, sent as `Authorization: Bearer <token>` (the port may differ when
several Spinus run on one computer, each for one agent: use the address you were given). For Claude Code:

```sh
claude mcp add --scope user --transport http spinus http://127.0.0.1:47219/mcp --header "Authorization: Bearer <token>"
```

`--scope user` makes it work in every folder, not only the one the command ran in. For Cursor, the lines go in
`~/.cursor/mcp.json` (every project) or a project's `.cursor/mcp.json`.

It works only on this computer, and the user can **Disconnect** you or **Undo the agent's changes** at any time.
After Disconnect your client may start a new session; the user keeps an agent out by turning the interface
off or making a new token. Several agents can be connected at once, each in its own session.

**Spinus's own tools** (always there):

- `song_summary`: tempo, key, length, channels, inserts, patterns, lanes, clips, markers, and what's missing
  (`problems`). `lookAt` lists where an instrument may not be playing what you wrote, in plain words with
  bars (see **You can't hear a wrong instrument** below). `{"sounds": true}` also listens to each playing
  instrument's sound (a second or two each).
- `run_commands`: `{summary, steps: [{command, params}]}`, run in order as **one** undo step.
  - After a `device.loadPreset`, the answer says when the sound now plays away from its keys ("Guitar (device
    12): this sound plays 3 semitones above its keys...") or couldn't be measured. Read it before writing the
    part.
  - `"$1.channel"` uses step 1's result; a step with `"as": "bass"` can be named as `"$bass.channel"`.
  - Automation points may take `text` ("-12 dB").
  - No `action` steps (`loadKit`, `loadSamples`): kits and samples are loaded by the user in Spinus.
- `command_help`: one command's parameters, or the list of commands.
- `list_devices`: instruments and effects that can be added, found by words. Each comes with the device object
  that `channel.add` and `insert.addEffect` take.
- `render`: an offline render that measures the mix's LUFS, true peak, loudness range (`rangeLu`), width and
  `tone` (six bands against the whole, in dB), each section's LUFS (between markers), and with `stems: true`
  the same for each insert, its `level` against the mix, `clashes` (parts strong in the same band), each
  stem's `tuningCents` (how far its pitches are from the scale's notes; none for drums) and `tuning` (a part
  10 cents or more from the others, with the `pitchCents` that corrects it). With
  `reference` (an analyzed song's name) it measures that song's kept stems the same way and lists where your
  mix differs under `againstReference`. It takes as long as the song.
- `list_presets`: the presets `device.loadPreset` can load on a device of the song, plugins too. Spinus's own
  devices other than 3x Osc have none: change their settings with `device.setParameters`.
- `preset_folders`: where a plugin keeps its own preset files. When `list_presets` finds none for a plugin that
  ships with presets, look for its folder of preset files (often a "Presets" folder under the user's Documents)
  and give it with `add` (the full path). Its files are then presets for `list_presets` and `device.loadPreset`.
  Use the matching plugin's `.vstpreset` folder for VST3. For LV2 use the exact listed name. If it is
  missing or ambiguous, report the error and ask which other sound to use.
  It is kept for the plugin on this computer, not in the song.
- `list_plugin_managers` shows supported Windows managers and current status. Use `plugin_manager`
  with the exact `manager` and an advertised `action` (install, launch, rescan, stop-watching, graphics-on, graphics-off,
  or Native Access service controls install-service, query, start, stop). The user must confirm in Spinus
  and select installers. A request is pending until confirmed. Check status and never ask for credentials.
- `problem_plugins`: the installed plugins Spinus could not load, each with why in plain words (`reason`) and
  the full message (`details`). When the user says a plugin is missing from `list_devices`, look here. `retry`
  (a `file` as listed, or `"all"`) scans it again after the user fixed or reinstalled it; ask again until
  `scanning` is false. A plugin whose file changed is tried again by every scan anyway.
- `learned_instruments`: the instruments the user taught Spinus, which `song_summary` names under
  `learnedInstruments`. Each comes with the device object to add, its modes (what each suits, the keys that
  play, how the mode is entered, its named switch keys) and, for a sample player (an .sfz player, a drum kit player), the banks learned for it. A bank with a
  `preset` loads with `device.loadPreset` (`{"device": 6, "preset": "Learned banks/Growlybass"}`). Look here
  before choosing sounds: these are real instruments whose keys Spinus knows. `{"keys": true, "find": "bass"}`
  adds every switch key with its rule (`how`), a strummer's chord and pattern keys, and drum names. A switch
  key changes how the notes after it play (palm mute, slide, harmonics) or enters a mode. In `write_part`,
  write one by its name with hyphens in place of a pitch, as a short note just before the notes it changes
  (`"0 palm-mute 1; 0.25 E3 2; ..."`, and `sustain` or the instrument's normal articulation to go back; a
  mode's own name enters it: `strummer`). Any other key that doesn't play is written on purpose with `!`
  (`C1!`); without it a note on such a key moves by octaves onto a key that plays. With `pattern.setNotes`,
  write the switch's key number. A channel's `keys` list a drum kit's drums under `named` (each drum's
  name with its key): write drum notes on those keys, not on General MIDI numbers. With `keys` you also get
  the notes on how to play (`howToPlay`, for the instrument and for each mode): techniques, what the pitch
  wheel, the mod wheel and other controllers do, which plugin settings to set, what suits which genre. Read
  them before you write for a learned instrument; without `keys`, an entry with such notes says so.
- `learn_instrument`: learns an instrument's keys by ear (`{"device": 6}`), as Learn this instrument does:
  which keys play, which switch, and `soundsOctaves` when its keys sound in another octave. It takes a minute
  or two; afterwards `song_summary` shows the channel's `keys`. Learn an instrument whose `keys` are missing
  before writing notes for it.
- `teach_instrument`: writes down what you worked out about an instrument, for you and other agents later
  and for the user to read and edit in Learn this instrument. After you find out how an instrument is played
  (from its manual, the preset files it ships with, or trying it), teach it, in plain words of your own, never
  text copied from a manual:
  `{"device": 6, "howToPlay": "The pitch wheel bends up to two semitones.\nKeep palm mutes short.",
  "modes": [{"name": "Strummer", "enter": "the strummer switch in the plugin's window", "enterKey": 97,
  "goodFor": "strummed rhythm", "voices": "chords", "howToPlay": "Hold a chord, then press a strum key for
  each stroke.", "keys": [{"from": 36, "to": 59, "job": "special", "what": "chord keys"}, {"from": 24, "job":
  "switches", "what": "palm mute", "how": "hold it while the notes play"}]}]}`. Only `device` is required,
  with `howToPlay`, `modes` or both. It is a merge: what you give replaces what was there, what you leave out
  stays, an empty `howToPlay` removes the notes. A mode is found by its `name` (whatever the case) or added.
  `job` is `plays`, `switches`, `special` or `unused`; `voices` is `chords` or `one`; `octaves` says how many
  octaves from their numbers the keys sound. Keys the user set stay as they set them: the answer's
  `keysLeftAlone` counts them. The answer has the profile as `learned_instruments` shows it (`keys`) and what
  changed. It doesn't change the song.
- `export_instrument_profile` and `import_instrument_profile` (`{"device": 6, "file": "profiles/guitar.json"}`):
  save what Spinus knows of an instrument as a file to share, or read such a file into an instrument (modes
  it lacks are added, what is empty is filled, the user's keys stay). The file is in the project's folder (or
  a full path in it or in the user's sample folders).
- `import_audio` prepares one `file` in a saved project's `audio` folder in the background. Use a project-relative
  path or a full path inside the project, a configured sample folder or the starter pack. Wait for the result.
  It includes `file` relative to the audio folder, `seconds` and `ticksAtSongTempo`. To place the audio, pass
  the returned `file` to `clip.addAudio` or `launcher.addAudio` and use the tick count for `length`.
- `find_sounds`: searches the sound index (the presets of the user's instruments and the samples in their
  folders) by words and `role`; each result names the instrument to add and the preset to load, or the file
  for `load_sounds`. Search several times with different words before choosing a sound.
- `reload_device` (`{"device": 6}`): starts a device's plugin again with the settings the song has for it,
  after Spinus switched it off (it stopped answering or crashed) or left it out (it did not answer while it
  loaded). Not an undo step. With `"ownProcess": true` (or `false`) it also moves that plugin into a process
  of its own (or back inside Spinus) from now on, in every song; `device_settings` shows where a plugin runs
  (`ownProcess`).
- `undo_last`: undoes your last change, if nothing newer came after it.
- `what_changed`: what the user (or another agent) changed or undid since you last looked, and whether they
  opened another project.
- `play`: plays bars (`"9-16"`) or a section by its marker name (`"Chorus"`, `"Chorus 2"` for the second) for
  the user to hear, looped. It sets the song's loop region and song mode. `stop` stops it.
- `export_audio`: writes the song (or one `pattern`) into the project's folder as File > Export does: `name`,
  `format` (`wav16`, `wav24`, `wav32`, `flac`, `mp3`, `opus`, `aac`), `stems`, `replace`. The project must be
  saved. Spinus checks LV2 effect latency before rendering.
  `ending` says what happens where the song ends: `ringOut` (the default) lets reverbs die away,
  2 to 15 seconds; `cut` stops exactly at the end; `loop` is exactly as long as the song with the ring-out
  mixed into the start. Use `loop` with `wav` or `flac` whenever the music is meant to repeat (a game, a menu).
  Allow as long as the song takes to render before the answer comes.
- `autosave_status` returns `lastAutosave` (ISO time, empty before the first successful autosave this
  session) and `error` (empty when clear). After fixing a failure, `retry_autosave` writes a recovery
  copy if anything changed and returns the status or the write error. Edits remain unsaved.
- `save_project`: saves the open project. An untitled one needs `name`: it's saved as a new project of that name
  in the first of the user's folders of projects, or in `folder`: one of those folders or a folder inside one,
  made if it isn't there (`"Album/Act 1"` is inside the first). Keep an album's songs together that way.
  The first save copies the Playlist and clip Launcher audio into the project. If saving fails, the open
  project keeps its original paths and undo history.
  On a project that is saved already, another `name` (or a `folder`) saves it as a new project, as File > Save
  as does: a copy beside the old one (or in `folder`) with its audio files and checkpoints, which becomes the
  open project, while the old one stays as it was last saved. Use it before taking a finished song somewhere
  new; for versions of one song, checkpoints are lighter.
- `list_projects` (`find` words): `projects` in the Browser, with their folders and which is open, and the
  `folders` of projects (where `save_project` can save).
- `open_project` (`project`: a name or folder from `list_projects`) and `new_project`: replace the open project.
  Both are refused while it has unsaved changes: `save_project` first (ask the user if those changes aren't
  yours). Neither is an undo step. Call `song_summary` after.
- Checkpoints are named copies of the whole project inside its folder (the user's **Edit > Checkpoints**): use
  them for versions the user should compare, and before a big change you might want to take back.
  `create_checkpoint` (`name`, such as `"Mix A"`) keeps the project as it is now; `list_checkpoints` shows them
  and whether the project has changes that are in no checkpoint; `compare_checkpoints` (`from`, and `to` or
  the project as it is now) says what differs in plain words; `switch_checkpoint` opens one (refused while
  there are changes in no checkpoint: `create_checkpoint` first, or `discard: true`; it clears the undo
  history, so `undo_last` can't cross it); `rename_checkpoint` and `remove_checkpoint` (only your own, or when
  asked). A switch leaves the project unsaved: `save_project` makes that version the saved one.
  To judge two versions by their sound, `compare_checkpoints` with `sound: true` (needs `from` and `to`)
  also measures both as `render` measures a mix and lists what a listener would notice under `sound.heard`
  ("1.8 LU louder", "2.1 dB more air"); each checkpoint is rendered once and kept, so allow as long as two
  renders the first time. When the two differ in loudness, say so: louder tends to win a comparison.
  `play_checkpoint` plays one for the user without opening it, and again with the other switches at the same
  place in the song (their instant A/B; `stop` stops it). Offer it when you've made two versions to choose from.

**The user's edits come first.** If the user changed the song (or opened another project) since you last looked
(connected, `song_summary`, `song_overview` or `what_changed`), your next change is refused once, with what they
did. Check that your change still fits, then call again.

You can't change Spinus's settings or open projects the Browser doesn't list: ask the user.

**The music tools** need AI turned on in Spinus (**Options › AI**). They run on this computer, with no internet.
If they're missing from your tools, ask the user to turn AI on; reconnect (`/mcp` in Claude Code) if they still
don't appear.

| Purpose | Tools |
|---|---|
| Read | `song_overview` (call it first: sections, parts, roles, sounds, mixer), `read_part` |
| Notes | `write_part` (a part over some bars; with `loop_bars`, a short pattern repeated on the Playlist), `motif`, `place_motif` (transpose, invert, octave, rhythm, displace) |
| Form | `add_part` (an instrument found by words, a preset, a family, a colour: by default its family's group and no colour), `insert_bars` (makes room and adds a marker; `copy_from` fills it), `copy_bars` |
| Sound | `set_sound` (a preset and/or named settings), `shape_sound` ("pluckier", "brighter", "warmer", "wider"…) |
| Mix | `add_effect` (to a part, a bus or `master`), `send` (to "Reverb", "Delay" or any insert), `duck` (sidechain), `bus`, `automate` (bars from 1, values like "-12 dB", "30% L", "1.2 kHz") |
| Test | `check`: out-of-key notes, masking parts, a muddy low end, unused parts, sections off 4-bar phrases, the master limiter, loudness per section after a render; and where an instrument may not play what you wrote (below) |

Give `write_part` a `loop_bars` (1, 2 or 4) whenever a part repeats: it makes one short pattern and repeats it
as clips, and writing the same loop again later plays that pattern again. `automate` puts the automation on a
track right under the part's own, in its Playlist group.

**Reference songs:** `list_analyzed_songs` and `song_analysis` read what Spinus measured of the songs the user
analyzed (they work with AI off). `analyze_song` analyzes an audio file in the project's folder or the user's
sample folders: it answers at once, so ask `analysis_progress` until the song is done, then read it. Learn from
a reference (tempo, form, chords, groove, how busy each part is); don't copy its melodies. The user sorts songs
into folders of their own (each song's `folder`, empty for Unsorted): `list_analyzed_songs` with `folder` lists
one folder's songs (with its folders'), and `analysis_folders` lists the folders with their counts and, when
the user asks, makes, renames, deletes (songs kept, moved up) or fills one (`action`: `create`, `rename` with
`to`, `delete`, `move` with `songs`). Never sort the user's songs unasked. `song_stems` lists the stems Spinus
kept of an analyzed song (each `separation` with its stems' names, the song's tempo and first downbeat), with no
need for the song's file; with `copy` it writes one separation's stems into the saved project's audio folder and
gives each stem's `file` for `clip.addAudio` (name the `separation` when there are several). Put a reference's
stems into the song only when the user asks for them.

**You can't hear a wrong instrument,** so Spinus looks for you. `check` (and `song_summary`'s `lookAt`, which
works with AI off; `spinus --check` prints the same) says:

- a sound that plays away from its keys: "this sound plays 3 semitones above its keys (a capo or a
  transposition saved in the sound): write the part 3 semitones lower, or change the setting that causes
  it"; an octave away; or tuned some cents off the scale. Spinus listens to four keys on a copy of the
  instrument when you load a preset, in `check`, and in `song_summary` with `sounds`. The channel's `sound`
  in `song_summary` keeps `{measured, semitones, cents, note}`;
- notes on keys that don't play notes on a learned instrument: "key 102 (F#8) x7 from bar 17: learned as 'a
  noise'". Move them onto the keys under `keys`, or take them out. A switch key belongs just before the note
  it changes;
- two parts a semitone apart for a fifth or more of a section, the worst first. Look at each: a wrong chord,
  a part in another key, or a transposed sound. A passing note you meant is fine;
- the pitch wheel left bent while new notes start, or bent under a chord: return it to the centre (0.5)
  before the next note, and bend single notes;
- after `render` with stems, a part tuned away from the others ("Recorder sounds 21 cents sharp of the other
  parts"): add the cents it names to the channel's `pitchCents` with `channel.set`, or choose another sound.

These are things to look at, not errors, and they are not under `problems`.

A good loop:
1. Read with `song_overview`.
2. Make one change.
3. Run `check`.
4. `render` after big changes.
5. Tell the user what changed, in plain words.

## The command line

| Option | What it does |
|---|---|
| `spinus --commands` | Every command and its parameters (JSON Schema). Read it before writing a script. |
| `spinus --describe <device>` / `--describe all` | Each device's setting IDs, values at 0/0.25/0.5/0.75/1, `choices`, presets, Drum Machine pads and kits. The last line, `notInstalled`, lists free plugins not yet downloaded. |
| `spinus --run <script.json> [--open <project>] --save <folder>` | Runs a script's steps and saves a project. Without `--save` it's a dry run. It stops at the first failing step and saves nothing, unless you pass `--keep-going`. |
| `spinus --check <project>` | What the project holds, `used` per channel, `unusedChannels`, `problems` (missing plugins or files) and `lookAt` (where an instrument may not play what is written: a transposed or detuned sound, notes on keys that don't play, parts a semitone apart, the wheel left bent; it listens to each instrument's sound). Exit code 0 = fine, 3 = something missing, 1 = won't open. |
| `spinus --render <project> --out <file> [--stems <folder>] [--tail <s>] [--loop]` | Renders WAV, FLAC, Opus or MP3 (by the file's extension). `--tail 0` stops exactly at the song's end; `--loop` also mixes the ring-out into the start, for music that repeats. Prints `seconds`, `lufs`, `soundingSeconds` and `truePeakDb` for the mix and each stem, each pitched stem's `tuningCents`, and `tuning` when a part is 10 cents or more from the others. A `device.loadPreset` step in `--run` prints `sound` (whether the sound plays away from its keys). |
| `spinus --songs [--folder <folder>]` / `--song <name>` | The reference songs analyzed so far (each with the user's `folder`, empty for Unsorted; `--folder` for one folder's), and what was measured of one: tempo and bar starts, key, loudness, sections, chords per bar, drum groove, each part's range and how busy it is. |
| `spinus --analyze <song or folder>` | Analyzes songs as references (minutes each; needs AI on in Spinus) and keeps them for `--song`. |

A script is a JSON list of steps:

```json
[
 {"command": "project.setTempo", "params": {"bpm": 120}},
 {"command": "channel.add", "params": {"name": "Bass", "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}}, "as": "bass"},
 {"command": "device.loadPreset", "params": {"device": "$bass.device", "preset": "Reese Bass"}},
 {"command": "pattern.add", "params": {"name": "Loop", "length": 7680}, "as": "loop"},
 {"command": "pattern.setNotes", "params": {"pattern": "$loop.pattern", "channel": "$bass.channel",
   "notes": [{"start": 0, "length": 1800, "pitch": 33, "velocity": 0.8}]}},
 {"command": "lane.add", "params": {"name": "Music"}, "as": "lane"},
 {"command": "clip.addPattern", "params": {"lane": "$lane.lane", "pattern": "$loop.pattern", "start": 0}},
 {"command": "marker.add", "params": {"at": 0, "name": "Intro"}}
]
```

- `as` names a step's result, so later steps can use `"$bass.channel"`, `"$bass.insert"` or `"$bass.device"`.
  `"$3.pattern"` is step 3's.
- Two **actions** change sounds rather than the project:
  - `{"action": "loadKit", "params": {"device": ..., "kit": "Magpie"}}`;
  - `{"action": "loadSamples", "params": {"device": ..., "files": [...], "pad": 1}}`.
- Audio files are copied into the project's `audio` folder when it's saved. Give absolute paths, or names
  beside the script.
- `pattern.editNotes` changes some of a pattern's notes with one of the Piano roll's tools, the rest staying
  as they are: `{"pattern": 12, "channel": 5, "tool": "arpeggiate", "step": 240}` turns its chords into
  running notes (240 ticks is a sixteenth). The tools: `quantize`, `strum` (`spacing`, `direction`),
  `arpeggiate` (`step`), `chop` (`step`), `legato`, `humanize` (velocities, by up to `amount`), `transpose`,
  `move`, `length`, `velocity`, `chord` and `remove`; `from`/`to` (ticks), `lowPitch`/`highPitch` and
  `lowVelocity`/`highVelocity` choose the notes. `command_help` has the details.

## Laying out a song

Make it look like a song a person built in Spinus, so the user can find their way around it:

- **Short patterns, repeated on the Playlist.** A pattern is one musical idea of 1, 2, 4 or at most 8 whole
  bars (`pattern.setLength`), named like "Verse - Bass". When a part repeats, place that pattern again with
  more `clip.addPattern` clips one after another; don't write its notes out again in a longer pattern. A
  variation (a fill in the last bar, a new chord) is its own short pattern: `pattern.clone` the loop, change
  it, and place the copy where it plays.
- **A Playlist track per part,** named after it, holding its clips. Its automation clips go on tracks right
  below it, grouped under it: `lane.set` with `group` (the part's lane) and `lane.move` to put it there.
- **One colour per family,** shared by the channel (`channel.set`), its patterns (`pattern.set`) and its Playlist
  tracks (`lane.set`). Similar instruments share one: all the guitars one colour, all the drums another. Also
  put the channel in its family's Channel Rack `group` ("Drums", "Guitars"). Spinus's music tools use:

  | Family | Group | Colour |
  |---|---|---|
  | Drums | Drums | `#ffd65c5c` |
  | Bass | Bass | `#ffd68a4a` |
  | Guitars | Guitars | `#ffd6b84a` |
  | Keys | Keys | `#ff5cb8d6` |
  | Pads | Pads | `#ff8a7cd6` |
  | Leads | Leads | `#ff5cd6a0` |
  | Arps | Arps | `#ff5c8ad6` |
  | Synths | Synths | `#ff6c9fd6` |
  | FX | FX | `#ffa8a8a8` |
  | Textures | Textures | `#ff7fa88a` |

  If the user already gave a family a colour, use theirs. Spinus colours nothing by itself (not MCP's tools,
  not `--run`): set every colour yourself. A pattern holding parts of several families: give it the colour of
  the part that leads it, or leave Spinus's default.
- **Solo and order:** `lane.set` with `"solo": true` solos a Playlist track (while any track is soloed, only
  soloed tracks and the tracks grouped under them play); `lane.move` moves a track, with the tracks grouped under
  it, to another `index`. Leave nothing soloed when you hand the song back, unless the user asked.

## Facts that are easy to get wrong

- **Windows plugins can stop answering.** A Windows plugin (its file is under `windows/bridged/`) runs in
  Wine beside Spinus, and sometimes never answers again. Inside Spinus that freezes Spinus for good: your
  call never comes back and the user loses unsaved work. In a process of its own, Spinus waits a limited
  time (60 s to load, 30 s for its state, 10 s for a setting's text), switches the plugin off and tells you:
  the tool fails with "<plugin> stopped answering, so Spinus switched it off...", and every tool's answer
  ends with a `Plugin problem: device <id>: ...` line. So right after you add a Windows plugin, call
  `reload_device` with `"ownProcess": true` for it (once per plugin: Spinus remembers it), unless the user
  plays it live and minds one audio block of delay. When a plugin was switched off or left out, call
  `reload_device` for that device and go on; if it fails again, tell the user and carry on without it. A
  plugin "waiting in a window of its own" needs the user: ask them to answer that window, don't reload it.

- **Time:** 960 ticks per quarter note, so a 4/4 bar is 3840. Notes are MIDI numbers; the Piano Roll's C5 is 60.
- **Devices:** a device is `{"kind": "stock", "stockType": "spinus.3x-osc"}`. Spinus's own include
  `spinus.3x-osc`, `spinus.drum-machine`, `spinus.sampler`, `spinus.eq`, `spinus.compressor`, `spinus.limiter`,
  `spinus.filter`, `spinus.ducker` and `spinus.delay`.
  `--describe all` lists every one.
- **Settings:** `device.setParameters` takes real units as text (`{"cutoff": "1.2 kHz", "attack": "20 ms"}`).
  A setting with a list takes one of its `choices` exactly (`"Low cut"`, `"Bell"`). A wrong name is refused,
  and the error lists the right ones.
- **Automation targets:**
  - `{"kind": "deviceParameter", "device": <id>, "parameterId": "<id>"}`;
  - `channelVolume`, `channelPan`, `insertVolume`;
  - `{"kind": "channelPitchWheel", "channel": <id>}`: the pitch wheel as the channel's instrument hears it.
    0.5 is the centre (`"text": "0%"`), 1 all the way up (`"+100%"`), 0 all the way down. How far that bends
    is the instrument's own setting, often 2 semitones each way (3x Osc and the Sampler: 2). Use it for bends,
    slides into a note and drawn vibrato, best as pattern automation (`pattern.setAutomation`) so it stays with
    the riff. End every bend with a point back at the centre;
  - `{"kind": "channelController", "channel": <id>, "controller": <1-119>}`: a MIDI controller (1 is the mod
    wheel, which on many sampled instruments adds vibrato; 11 expression; 64 the sustain pedal). What a
    controller does is up to the instrument: read what was learned of it, or its manual, before using one.
- **Room for a new part:** `playlist.insertTime` with `at` (a bar's start, in ticks) and `length` moves every clip,
  marker and tempo change from there on later, and cuts a clip that lies across `at`. It is what **Insert bars**
  in the Playlist's ruler does. Don't move the clips one by one.
- **Automation points:** in `--run` scripts and `run_commands`, give `{"time": 0, "text": "-12 dB"}` rather than a
  0–1 `value`. A value stays where its clip ends, so add a point back to rest.
- **Mono presets:** 3x Osc's lead and bass presets are mono. Set `voices` to "Poly" before playing chords.
- **Drum Machine kits** share one layout: kick on pad 1 (note 60), snare on pad 2 (61), closed and open hats
  on 4 and 5.
- **Delay** is Spinus's own, `spinus.delay`: its time is a note length at the song's tempo
  (`{"note": "1/8 dotted"}`), or `{"sync": "Free", "time": "350 ms"}`. On a send bus set `"mix": "100%"`.
  The music tools' `send` to "Delay" makes that bus for you.
- **Reverb** comes from the free plugins (Dragonfly reverbs; Surge XT Effects for chorus too). They are
  usable only once the user has downloaded them in **Options › Get free plugins**.
- **Chorus, phaser, flanger, distortion:** Surge XT Effects, by its type: `{"FX Type": "Chorus", "Rate":
  "0.5 Hz", "Mix": "30%"}` in one `text` (the type is set first; its other settings are named for that type,
  and a word of a name is enough when only one setting has it). `--describe bundled.surge-xt-effects` lists
  the types under `"FX Type"`'s `choices`.
- **Plugins the user installed** are named in a project as `--check` shows them.
- **Presets of any plugin** load by name with `device.loadPreset` (`{"device": 12, "preset": "Warm Pad"}`), as
  3x Osc's do: the plugin's programs, the presets a CLAP plugin lists, Surge XT's patches, and the sounds the user
  saved for it ("Your saved sounds"), and the sample banks learned for it ("Learned banks"). List them first: `list_presets` (live, `{"device": 12, "find": "pad"}`) or
  `spinus --presets <project> [--device 12] [--find pad]`. A name may be "Category/Name" when two share one. It
  is one undo step. A plugin that only changes its sound in its own window (BFD, Ample's) lists none: ask the user
  to set a sound up and keep it with **Save a sound...** in **Options › Sound index** (select the instrument on
  the Instruments tab), then load it by its name.
- **Project files:** a project is a folder holding a `.spn` file (plain JSON) and an `audio` folder. Change it
  through commands, never by editing the JSON.

## Reading the numbers

- **Loudness:** about -14 to -9 LUFS for pop or electronic, quieter for ambient. True peak no higher than
  -1 dBTP. For Opus, a limiter ceiling of -2 dB is safer.
- **Stems:**
  - A silent stem that should play is a bug.
  - Short parts (risers, crashes) read loud in LUFS: look at their `soundingSeconds` and peak.
  - The kick and bass should be the only things below about 120 Hz.
- **Sections:** the first chorus shouldn't be the loudest moment; quiet sections should have fewer parts, not
  just lower faders.

## Handing over

Tell the user, in plain words:
- where the project and any render are;
- what you changed, and why;
- anything you couldn't do;
- how to open the project: `spinus "<folder>/<name>.spn"`, or File › Open.

Everything you made is ordinary Spinus channels, patterns and clips that they can change by hand.

## More

- The manual pages in the install: `command-line.md`, `agents.md`, and one page per device (`3x-osc.md`,
  `drum-machine.md`, `sampler.md`, `mixer.md`…).
- The demo songs (`demo/*/*.spn`): run `--check` on one to see what a finished song looks like.
- The `spinus-songwriter` skill: the full craft of planning, writing, mixing and rendering a song from nothing.
