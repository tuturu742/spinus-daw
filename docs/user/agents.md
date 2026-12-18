# Let a coding agent work on your project

A coding agent on your computer (Claude Code, Codex, Cursor and others that speak MCP) can work on the song open in
Spinus, while you watch and play it here:

- **Reading the song:** its sections, parts, sounds and mix.
- **Changing it:** writing parts, adding a bridge, shaping a sound, automating, mixing.
- **Looking things up:** Spinus's manual, and what songs you analyzed have in common (tempo, key, chords,
  drums, parts), so "make it like these songs" works (see [Your analyzed songs](#your-analyzed-songs)).
- **Your analyzed songs:** what the [Analyzer](analyzer.md) and `spinus --analyze` measured of the songs you
  analyzed (tempo, bars, key, loudness, sections, chords, drum groove, each part's range), to work with one as
  a reference. This works with Spinus's AI off. The exact notes and drum hits only when you allow it (see
  [Your analyzed songs](#your-analyzed-songs)).
- **Listening by numbers:** rendering it to measure the mix's loudness and peaks, each section's loudness and
  each part's. An agent cannot hear, so the render also tells it the mix's tone (how much of it is in each of
  six bands, from the sub bass to the air), how wide it is, how much its loudness changes over the song, how
  far each part sits under the mix, and which parts are strong in the same band. Given one of your analyzed
  songs as a reference, it measures that song's kept stems the same way and says where the mix differs: "5 dB
  more under 60 Hz than the reference", "Drums together are 6 dB quieter in the mix than the reference's
  drums". Ask it to "mix this against <a song you analyzed>".
- **Whether the instruments play what it wrote:** an agent can't hear a guitar that is out of tune or a note
  that turned into a noise, so Spinus tells it (see
  [When an instrument doesn't play what was written](#when-an-instrument-doesnt-play-what-was-written)).

It uses the same music tools as Spinus's [assistant](assistant.md), plus Spinus's commands, through
**Spinus's live interface**. It's off until you turn it on.

## Turning it on

1. Open **Options › AI** and click **Coding agents...**.
2. Tick **Let coding agents work on the open project**. Spinus shows the address
   (`http://127.0.0.1:47219/mcp`) and a **token**, which works like a password.
3. Set your agent up with the text shown for it, using **Copy**:
   - **Claude Code:** run the command in a terminal:
     `claude mcp add --scope user --transport http spinus http://127.0.0.1:47219/mcp --header "Authorization: Bearer <token>"`.
     `--scope user` makes Spinus available in every folder you start Claude Code in. Without it, Claude Code
     only has Spinus in the folder where you ran the command.
   - **Codex:** add the lines to `~/.codex/config.toml`.
   - **Cursor:** put the lines in `~/.cursor/mcp.json` (the `.cursor` folder in your home folder) to have Spinus
     in every project, or in `.cursor/mcp.json` inside one project's folder to have it there only. If the file
     is already there, merge the `spinus` entry into its `mcpServers`.
   - On **Windows** the same text works: run the Claude Code command in PowerShell. Codex's file is
     `%USERPROFILE%\.codex\config.toml` and Cursor's is `%USERPROFILE%\.cursor\mcp.json`.
4. Ask your agent for something: "Look at my song in Spinus and add a bridge after the second chorus", "make the
   bass pluckier and duck it under the kick", "check the mix and fix what's muddy".

The music tools (write_part, insert_bars, shape_sound, check...) need AI turned on in Spinus (**Options › AI**).
They run in Spinus's own AI service on this computer, without any AI connection or internet. With AI off, the
agent still has Spinus's own tools: the song's summary, Spinus's commands, the devices that can be added, a
device's presets (plugins too: an agent can load them, and Ctrl+Z undoes it), and render. It's told so when it
connects, and the ready-made requests tell it how to do their job with those tools.

If you turn AI on or off while an agent is connected, Spinus tells the agent's app that its tools changed, the
next time the agent asks Spinus anything. Agents that listen for this pick the music tools up then. If your agent
doesn't show them, reconnect it: in Claude Code, type
`/mcp`, choose **spinus** and **Reconnect**; in other agents, restart them.

**A Flatpak Spinus and a native Spinus** on the same computer share these settings, including the port and the
token. Only one of them can have the interface on at a time: the other one says the port is in use. Close one,
or give one another port.

**More than one Spinus.** To give each of several agents a Spinus of its own, start the second (third...) one
with a port of its own: `spinus --agent-port 47301`, or set the environment variable `SPINUS_AGENT_PORT=47301`
where the command line is fixed (a Flatpak launcher); the option wins when both are there. That Spinus has
the interface on at that port for as long as it runs, with the same token as your own. Nothing of this is
saved: your own Spinus keeps its port and its on/off switch, and **Options › AI › Coding agents** in the
second one shows the port, says it was set at start, and doesn't let you change it. Give each Spinus a
different port (from 1024 to 65535); one that gets a port already taken says "Port 47301 is in use". Set each
agent up with its Spinus's port (the address in its setup is `http://127.0.0.1:<port>/mcp`). Open a project in
one Spinus only: two that have the same project open overwrite each other's saves.

What the music tools make looks like a song built by hand:
- **Short patterns:** a part that repeats is one short pattern (1, 2 or 4 bars) placed again and again on the
  Playlist, not one long pattern.
- **Family groups:** each new part goes in its family's Channel Rack group (Drums, Bass, Guitars...). Spinus
  colours nothing by itself: the agent chooses colours (the Spinus skills give each family's colour).
- **Automation:** a part's automation goes on a track right under the part's own track, in its group, so folding
  the part's track hides its automation too.

**Bends and vibrato:** an agent can move an instrument's pitch wheel, mod wheel and other MIDI controllers the
way you can, as automation: the commands `clip.addAutomation` and `pattern.setAutomation` take the targets
`channelPitchWheel` and `channelController` (see
[Pitch wheel and MIDI controllers](playlist.md#pitch-wheel-and-midi-controllers)).

## Ready-made requests

Agents that show an MCP server's prompts (in Claude Code, type `/mcp__spinus__` to see them) offer five
ready-made requests. Each starts the agent on a common job, with steps that work well in Spinus:

| Request | What you give it | What the agent does |
|---|---|---|
| **Start a song** | A description: genre, mood, tempo, instruments | Sets tempo and key, marks the sections, adds and writes the parts, checks and renders |
| **Make a beat** | The groove, and where it plays | Writes a drum loop with a fill at the end of each section |
| **Add a section** | What to add, and where | Makes room for it, fills it, builds into what follows |
| **Check and fix the mix** | A goal, if you have one | Measures, fixes one thing at a time, measures again, tells you the numbers before and after |
| **Shape a sound** | The part, and how it should sound | Changes its settings, a preset or adds an effect |

A plugin with hundreds of settings (a sampled guitar, a big synth) is read 80 settings at a time: the agent pages
through them or looks them up by name ("amp gain"), so it reaches every section of the plugin, not only the
first.

## Tools that only look

Each tool tells the agent's client what it does: **only looks** (the song's summary, a part's notes, a sound's
settings, a pattern's notes, a clip's or device's settings, the device and preset lists, the manual, the style songs share, check, render, a vocal's notes), **adds** (a part, an effect, a send, bars) or **may
replace** what is there (writing notes over a part's, copying bars, automation, a new sound, Spinus's
commands). Clients that use this can run the ones that only look without asking you each time and ask before
the rest. Every change is still one undo step.

## Reading the song in detail

These work with Spinus's AI off too:

- `song_summary`: the song at a glance. It covers tempo, key, channels, mixer inserts (volume, pan, mute, solo,
  effects, sends), patterns, Playlist tracks and their clips, markers and the clip launcher.
- `read_pattern`: a pattern's notes, per channel, exactly as Spinus keeps them, with its swing, time signature
  and the automation it carries.
- `read_clip`: one clip's settings. For an audio clip that's its file, offset, gain, pitch, speed, fades and
  stretch mode; for an automation clip, its points. Launcher clips work too.
- `device_settings`: an instrument's or effect's settings with the values it shows now ("-6 dB", "220 ms"),
  and the ends of each one's range. The agent can look for some by name ("cutoff"). For a plugin it also says
  whether the plugin runs in a process of its own (`ownProcess`).

## When a plugin stops answering

A plugin [in a separate process](plugins.md#when-a-plugin-stops-answering) that stops answering (or crashes)
is switched off after a limited wait, and the agent is told instead of waiting for ever:

- The tool that was waiting for the plugin fails with what happened, for example "<plugin> stopped
  answering, so Spinus switched it off: as an instrument it is silent, as an effect it lets the sound
  through. The song keeps its settings. Reload starts it again."
- Whatever tool the agent called, its answer ends with a **Plugin problem** line for each plugin that
  stopped, was left out because it did not answer while it loaded, or is waiting in a window of its own, with
  the device's id. `song_summary` lists them under `problems` until they are reloaded.
- `reload_device` starts a device's plugin again with the settings the song has for it. It isn't an undo
  step: the song doesn't change. With `ownProcess` (true or false) it also moves that plugin into a process of
  its own, or back inside Spinus, from now on and in every song, as **Run in a separate process** in the
  plugin's menu does.
- A plugin that asks something in a window of its own is not ended while that window shows. The agent's call
  comes back after the usual wait and says the plugin is waiting in a window of its own: answer that window,
  and the agent can go on. (While a plugin **loads**, Spinus can't leave it waiting: after 60 seconds it is
  left out, and the agent is told to have you add it in Spinus's window.)

A Windows plugin that runs **inside** Spinus and stops answering still freezes Spinus, and the agent with it.
Before you leave an agent working with Windows plugins, switch them to a separate process, or let the agent do
it with `reload_device`. See [Windows plugins](windows-plugins.md#when-a-windows-plugin-stops-answering).

## Plugins that don't load

`problem_plugins` gives an agent the Browser's [Problem plugins](plugins.md#problem-plugins) list: each plugin
file Spinus could not load when it scanned, with its name, format, file, why in plain words (`reason`, for
example "needs a newer system library (GLIBC_2.43) than this Spinus has") and the full message (`details`).
With `retry` (one plugin's `file`, or `"all"`) it does what **Try again** does: takes the plugin off the list
and starts a plugin scan in the background. The agent asks again until `scanning` is false; a plugin that
loads then is in `list_devices`. It doesn't change the song. Spinus doesn't scan while another scan runs.

## Your analyzed songs

An agent can list the songs you analyzed (`list_analyzed_songs`) and read what was measured of one
(`song_analysis`): its tempo and where the bars start, key, loudness and, when its style was measured,
its sections, chords per bar, drum groove, and each part's range and how busy it is. Songs are named by their
file name only: an agent never learns where they are on your computer.

Each song comes with the [folder](analyzer.md#folders) you sorted it into in **Saved analyses** (`folder`:
`"Metal/Power"`, or empty for Unsorted), and `list_analyzed_songs` can list just one folder (`folder`: that
folder and the folders inside it, or `"Unsorted"`). `analysis_folders` lists your folders with how many songs
are in each, and, when you ask the agent to, sorts them as you would in the window: `action` `create` (a
`folder`), `rename` (`folder` to `to`; a path such as `"Power"` moves `"Metal/Power"` to the top), `delete` (the
`folder`'s songs and folders move up a level; no analysis is deleted) or `move` (`songs`, by name or key, into
`folder`, made when missing; `"Unsorted"` takes them out of folders). It never changes the project.

An agent can use a saved analysis without the song's file, as you do with **Open in Analyzer** in
[Saved analyses](analyzer.md#open-a-saved-analysis). `song_stems` lists the stems Spinus kept of a song: each
way it was split (`separation`) with its stems' names, and the song's tempo and first downbeat. With `copy`,
it writes one separation's stems into the project's audio folder as WAV files (the project must be saved; it
takes a few seconds) and answers with each stem's `file`, which the agent puts on a Playlist track with
`clip.addAudio`. When the song was split in more than one way, the agent names the one to copy (`separation`:
as listed, or how many stems it has). Copying doesn't change the song, and the stems stay on your computer:
the agent gets file names, not the audio. The notes found in the stems are `song_analysis`'s `part` (when you
allow them, below). It works with Spinus's AI off.

An agent can also analyze a song itself with `analyze_song`, as the Analyzer does: an audio
file in the project's folder or your sample folders. It runs in the background on your computer and takes a few
minutes; the agent asks `analysis_progress` how it is going, then reads the song with `song_analysis`. It needs
Spinus's AI on, uses the model files you already downloaded (it never downloads any), and doesn't change the
project. The song then shows as analyzed in the Analyzer too.

To learn what several songs have in common, an agent names them to `reference_style` (as `list_analyzed_songs`
or `spinus --songs` names them, or by their song key): it gets what they share in plain words, their tempo, key,
chords, drum groove, parts, sections and loudness. Each song needs its style measured (the Analyzer's **Also
measure its style**, `spinus --analyze` or `analyze_song`); a name Spinus doesn't know gets the closest names it
has.

The **exact notes and drum hits** the Analyzer heard are not shared unless you tick **Provide full data
through MCP** at the bottom of the [Analyzer](analyzer.md#sharing-with-coding-agents). Spinus asks first,
because:

- melodies and riffs copied from other people's songs can be protected by copyright: use them to learn from
  a song, not to copy it into yours;
- what an agent reads goes to the company that runs it (its AI provider).

## Tuning a vocal

An agent can tune a sung vocal clip with [Spinus Tune](spinus-tune.md#editing-a-vocal-note-by-note), as you do in
its note editor:

- `listen_to_vocal`: Spinus listens to the vocal once to find its notes (this needs AI turned on in Spinus).
- `vocal_notes`: the sung notes, their pitch and how each is corrected; given a channel, also that channel's
  notes over the vocal (the melody).
- `match_vocal_to_melody`: fits the vocal to a channel's melody, in pitch and (unless told not to) in time, like
  **Match melody**. Notes with no melody note clearly theirs are left alone, and the agent is told which.
- Any note by hand (pitch, drift, vibrato, volume, formant, moving it in time, its length) through Spinus's
  `clip.setTune` command.

Each change is one undo step, and Spinus renders the tuned vocal in the background as usual.

## While an agent works

- **Changes apply at once,** with no proposal to accept, because an agent works in many small steps. Each change is one
  undo step, named "Agent: ...", so **Ctrl+Z** takes back its last one.
- **The top bar shows "Agent: <name>"** while an agent is connected. Click it for:
  - **Undo the agent's changes:** the song goes back to how it was when the agent connected (your own changes
    since then too).
  - **Disconnect:** the agent's session ends, and a new starting point for **Undo the agent's changes** begins.
    This doesn't lock the agent out: most agents connect again by themselves the next time they do something.
    To stop an agent from working on the song, untick **Let coding agents work on the open project**, or click
    **New token** (agents set up with the old token can't connect any more).
- **More than one agent** can be connected at once (two Claude Code windows, or Claude Code and Cursor). The top
  bar names them all. Each is told about the others' changes as it is told about yours. **Undo the agent's
  changes** goes back to when the first of them connected.
- **You can keep working on the song.** The agent is told what you changed (or undid) since it last looked. If
  you changed something, its next change isn't made: it's told what you did, so it can check its change still
  fits, and then makes it.
- **An agent's change while you drag a note** in the Piano Roll: both stay (your note moves, the agent's notes
  stay). If the agent removed or changed the very note you're holding, your drag isn't made, and the hint bar
  says so: drag it again on the notes as they are now.
- **Opening another project or starting a new one** (File › Open, File › New) while an agent is connected: the
  agent stays connected and is told that the song changed, before its next change. **Undo the agent's changes**
  then only goes back to how the new project was when you opened it.
- **It can play a part of the song for you:** "play the new chorus" plays that section, looped, in Spinus. Use
  "Chorus 2" for the second section named Chorus. The agent doesn't hear it; you do. Press Stop as usual, or ask
  the agent to stop. Playing doesn't change the song, but it switches Spinus to song mode and sets the loop
  region to the section, and it doesn't put them back afterwards.
  It can also play one pattern on its own, looped ("play the new groove": pattern mode, as the Channel Rack
  plays it), or launch a scene of the [clip launcher](launcher.md), which plays until you or the agent
  stop it.
- Rendering to listen takes as long as the song does to render. The agent sees the numbers; you hear the song in
  Spinus as usual.
- **It can save the project, start a new one, and open one of yours:** "save it", "start a new song", "open
  Summer Demo". It opens only projects listed in the Browser's **Projects** (the folders of projects you added).
  A new project it saves goes into the first of those folders, under the name it gives, and shows up there. It
  can also save into another of those folders, or into a new folder inside one ("save it as Cue 1 in Ashen
  Vigil" makes the folder Ashen Vigil for an album's songs), but never anywhere else. Asked to "save this as
  Summer Demo v2", it does what **File › Save as** does: a copy of the project under the new name, beside the
  old one, with its audio files and checkpoints. It carries on in the copy, and the old project stays as it
  was last saved. The first save collects audio from the Playlist and the clip Launcher, just like
  **File › Save**. It never throws away
  unsaved work: while the open project has unsaved changes, it can't open another project or start a new one
  until the project is saved. Opening and starting aren't undo steps, like File › Open and
  File › New.

An agent can check when Spinus last made a recovery copy and explain an autosave warning
(`autosave_status`). After you fix the problem, ask it to try again (`retry_autosave`).
A successful retry leaves your edits marked as unsaved. Ask the agent to save the project
(`save_project`) to keep them in the project file.

## Checkpoints

An agent can use [checkpoints](projects.md#checkpoints) as you do: "keep this as Mix A", "make a second mix
and keep it as Mix B", "what did you change between them?", "go back to Mix A". It makes, lists, compares,
renames and removes them, and switches the project to one (never over changes that are in no checkpoint,
unless you told it to drop them).

It can also play a checkpoint for you without opening it ("play Mix A, then Mix B"): the same instant
flipping as the **Listen** buttons of **Compare checkpoints**. And since it can't hear, it can ask how two
checkpoints sound: Spinus measures both (loudness, peaks, loudness range, stereo width, tone) and says what
differs, such as "1.8 LU louder, 2.1 dB more air".

## Editing notes

An agent changes some of a part's notes with the `pattern.editNotes` command, the Piano Roll's
[note tools](piano-roll.md#note-tools) on the notes it names by bars (ticks), pitches or velocities, the rest
staying as they are: quantize, strum, arpeggiate, chop, legato, humanize, transpose, move, set lengths or
velocities, turn each note or chord into a named chord (a power chord, a minor seventh...), or remove them.
For example "bars 9 to 12 of the guitar as power chords" or "remove the hi-hats under 30% velocity". Each
change is one undo step.

## When an instrument doesn't play what was written

Notes can be right on paper and wrong to the ear. Spinus finds four ways this happens and tells the agent in
plain words, with the bars. They are things to look at, not errors: a passing semitone or a held bend can be
meant.

- **A sound that plays away from its keys.** A preset can hold a capo or a transposition, so every key sounds
  a few semitones higher or lower; many bass sounds play an octave down; some sampled sounds are tuned a few
  cents sharp or flat. When an agent loads a preset (`device.loadPreset`, or the music tools' `add_part` and
  `set_sound`), Spinus plays four keys on a copy of the instrument that nobody hears and says what it found
  with the answer: "Rhythm Guitar (device 12): this sound plays 3 semitones above its keys (a capo or a
  transposition saved in the sound): write the part 3 semitones lower, or change the setting that causes it".
  This takes a second or two. `song_summary` keeps it for the channel under `sound` and lists it under
  `lookAt`; with `"sounds": true` it listens to every playing instrument that wasn't listened to yet (a sound
  you set up in the plugin's window, a project just opened), and so does `check`. When the instrument can't be
  heard that way (a sampler still loading, a sound that plays chords from one key), it says "not measured"
  and why. An octave that the instrument's [learned keys](channel-rack.md#learn-this-instrument) already tell
  of isn't said again. What was heard is kept only while Spinus runs, for that sound: change the sound and it
  is heard again.
- **A part tuned away from the others.** A render with stems (`render` with `"stems": true`) measures each
  stem's tuning against the notes of the scale at A = 440 Hz (`tuningCents`; none for drums and noise) and says
  when a part is 10 cents or more from the others: "Recorder sounds 21 cents sharp of the other parts: tune it
  with its channel's pitch (channel.set with pitchCents -21 added to what it has; the channel's Pitch setting
  in the window) or choose another sound". `check` repeats it until the song changes.
- **Notes on keys that don't play notes.** For a [learned instrument](channel-rack.md#learn-this-instrument),
  `song_summary`'s `lookAt` and `check` list the notes on keys that are learned as something else: "Guitar: 9
  notes on keys that do not play notes on its instrument (it plays E3 to E7): key 102 (F#8) x7 from bar 17:
  learned as 'a noise'; key 30 (F#2) x2 from bar 3: learned as doing nothing". It says "heard as" where Spinus
  only knows the key from **Listen to every key**, the least sure way of learning one. A switch key just before a
  note is as it should be; one that no note follows is listed. In a mode that plays chords from chord and
  pattern keys, those keys are how it's played. Nothing is said of an instrument Spinus hasn't learned.
- **Two parts a semitone apart.** For each pair of pitched parts and each section of 4 bars or more: "Rhythm
  and Double, Verse (bars 1-4): a semitone apart for 31% of the time they both play (first G# against G in bar
  1)", from a fifth of the time up, the worst first. Drums don't count, nor a chord that holds both notes
  itself (a major seventh).
- **The pitch wheel.** A wheel curve that ends away from the centre while new notes start ("return the wheel
  to the centre (0.5) before the next note"), and a bend drawn while two or more notes sound ("bend single
  notes; on many instruments only one note of a chord follows the wheel").

`lookAt` is separate from `problems` (what is missing on this computer), and works with Spinus's AI off.

## Finding sounds and reading audio files

These work with Spinus's AI off too:

- `find_sounds`: searches the [sound index](sound-index.md) (Options › Sound index), the presets of your
  instruments and the audio files in your sample folders, by words ("warm pad", "808"), role (bass, pad, lead...)
  or class (kick, snare, loop...). Each preset comes with the instrument to add for it and its name to load;
  each sample with its file, and its tempo and key when Spinus found them. When the index is empty, the agent
  is told to ask you to update it.
- `import_audio` prepares one `file` in a saved project's `audio` folder in the background. Use a project-relative
  path or a full path inside the project, a configured sample folder or the starter pack. Wait for the result.
  It includes `file` relative to the audio folder, `seconds` and `ticksAtSongTempo`. To place the audio, pass
  the returned `file` to `clip.addAudio` or `launcher.addAudio` and use the tick count for `length`.
- `audio_file_info`: an audio file's length (in seconds and in ticks at the song's tempo), sample rate and
  channels, and for a file up to a minute long what Spinus hears in it: one-shot or loop, its class, a loop's
  tempo and bars, and its key. Only files in the project's folder, your sample folders and the starter pack.

## Kits and samples

An agent loads a Drum Machine kit ("Magpie", "Spinus Synth Kit" or a `.spinuskit` file) or samples into a Sampler
or onto a Drum Machine's pads with `load_sounds`, as the device's window does. Like loading them yourself, this
isn't an undo step: load another kit to go back. It only takes files from your sample folders and the project's
folder.

## Learning an instrument

An agent can learn an instrument's keys with `learn_instrument`, as **Learn this instrument** does with **Ask
the plugin** and **Listen to every key** ([Learn this instrument](channel-rack.md#learn-this-instrument)): which
keys play, which switch what it plays, and the octave its keys sound in. It takes a minute or two, and Spinus
keeps what it learns for that instrument, as when you learn it yourself; keys you marked stay as you set them.
For a sample player whose keys depend on its bank ([Sample banks](channel-rack.md#sample-banks)), it learns
the bank the channel plays, and an agent is told which bank a channel's keys are for, or that its bank isn't
learned yet (any key may play). When Spinus can't tell the bank, an agent can name it with `channel.set`'s
`bank`, as **Bank › Name this bank...** does.
It doesn't change the song.

When a plugin's presets are files in a folder of its own, an agent can tell Spinus where with `preset_folders`
(the Channel Rack's **Preset files**, see [Channel Rack](channel-rack.md#preset-files)): `list_presets` and
`device.loadPreset` then offer them. Spinus remembers the folder for that plugin on this computer.
For VST3, use the matching plugin's `.vstpreset` files. LV2 programs are selected by name even
if the plugin changes their order. A missing or ambiguous LV2 name gives an error.

An agent can also write down what it worked out about an instrument with `teach_instrument`: how to play it
and what is possible, in its own words (playing techniques, which switch keys to combine and when, what the
pitch wheel, the mod wheel and other MIDI controllers do, which of the plugin's settings to set, what suits
which genre), and the instrument's modes with what their keys do. An agent might get this from the
instrument's manual or from the preset files it ships with. You see the notes in the two **How to play**
boxes of [Learn this instrument](channel-rack.md#learn-this-instrument) and can edit them there, and other
agents read them later. It adds to what Spinus knows: what the agent gives replaces what was there, what it
leaves out stays, and keys you marked yourself stay as you set them (the agent is told how many it had to
leave alone). Keys an agent taught say "taught by an agent" when you point at them.

`export_instrument_profile` saves what Spinus knows of an instrument as a file to share, as **Export...**
does, and `import_instrument_profile` reads such a file into an instrument, as **Import...** and **Apply** do:
keys you marked stay yours. Both only use files in the project's folder or your sample folders. None of the
three changes the song.

## The instruments you taught Spinus

For installed Wingfret Guitars and Bass, use `learned_instruments` with `find` set to `Wingfret` and
`keys` set to `true` for the full playing guide. After loading a preset, read the channel's `keys` in
`song_summary` again. The built-in profile follows the model, capo, input mode, switch base and strummer
when available. Write `palm-mute` just before the riff and `normal` to release it. With switches enabled
and the strummer on in Keyboard mode, use `downstroke`, `upstroke`, `chuck` and `mute` on a held chord.

When an agent first looks at the song (`song_summary`, or `song_overview` with AI on), the answer lists the
instruments you learned and installed Wingfret entries under `learnedInstruments`, and for a sample player the
banks learned for it. They are the instruments Spinus knows best, so an agent is told to choose among them
first. `learned_instruments` tells more: the device to add for each, its playing modes with what each suits and
the keys that play, how each mode is entered and its named switch keys (palm mute, slide), and with `keys`
every switch key with its rule, every drum name and the notes on how to play the instrument and each mode
(yours, or an agent's); `find` narrows it by the instrument's or a bank's name. It
works with AI off. An agent writes a switch key in `write_part` by its name in place of a pitch (`palm-mute`,
or a mode's name to enter it), as a short note just before the notes it changes; the names come from **Read
the manual** in Learn this instrument, so read an instrument's manuals for agents to play it as a player
would.

A learned bank loads by name. When a bank is learned, Spinus keeps the plugin's sound as it was then, and lists
the bank among that plugin's presets as **Learned banks/<name>**. An agent adds the player and loads the bank
with `device.loadPreset` (or `add_part` with that `preset`); the channel's keys are then that bank's. A bank
learned before Spinus kept these sounds is listed with a note instead: learn it once more (its keys stay) and it
loads by name too.

A drum kit's keys come with their names when the kit's own key map gives them: a channel's `keys` then list
`named` keys ("kick" on key 36), so an agent writes the kick on the kick's key.

## Exporting

An agent exports the song with `export_audio`, as **File › Export** does: the whole song or one pattern, in
WAV (16, 24 or 32-bit), FLAC, MP3, Opus or AAC, with reverbs and echoes ringing out, and with stems if asked
(a file per mixer track). It can also stop exactly at the song's end, or make a
[loop](export.md#music-that-repeats-loops) for music that repeats (`ending`). The file goes in the project's folder, so the project must be saved first; a file
already there is replaced only when the agent says so. Offline exports automatically account for
the delay LV2 effects report on their first block. This works with Spinus's AI off.

## What an agent can't do

- **Load presets on Spinus's own devices other than 3x Osc.** They have none: the agent changes their settings
  one by one instead.
- **Change Spinus's settings** (other than what it learns of an instrument) or use files outside the places
  listed under Safety.

## Safety

- **On this computer only:** the interface listens on this computer alone (127.0.0.1). Other computers can't
  reach it.
- **The token:** every request needs it. **New token** makes a new one; agents set up with the old one can't
  connect any more. Keep the token to yourself, like a password.
- **No web pages:** a web page in your browser can't use it.
- **Files:** an agent can only use files in the project's folder, your sample folders (Browser › Samples) and
  Spinus's starter pack. It writes files only into the project's folder (exports, saving the project). It can't change Spinus's settings.
- **Turning it off** (untick it) disconnects every agent at once, and none can connect until you turn it on
  again.

If you'd rather agents never touch the open project, leave it off: they can still make songs of their own with
[Spinus from the command line](command-line.md).
