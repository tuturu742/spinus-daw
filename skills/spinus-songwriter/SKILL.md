---
name: spinus-songwriter
description: Write, arrange, mix and render a complete original song as a Spinus DAW project, using only an installed Spinus (no source code). Use when asked to compose, produce or arrange music in Spinus, or to make a demo song, a beat or a track with it.
---

# Writing a song in Spinus

You are going to produce a finished song: arranged, mixed and rendered. It should not be a loop with four
instruments. Treat the song like code: plan it, write it in small reviewable pieces, test it, and fix what
the tests show. You check it and render it, and you listen to it through numbers.

**Work in Spinus itself when you can.** If you have a `spinus` MCP server, the user has Spinus open and wants to
watch and hear the song take shape: build it there, with the tools in section 0, on the song they have open.
That is the way to work, even for a long job like an album: don't switch to the command line because a script
would be quicker to write. Use the command line (`--run`, a script of the same commands a user's edits are made
of) only when there is no `spinus` MCP server, and ask the user first if you think it is needed anyway.

For the command line you need a Spinus with the command line for agents: `spinus --commands` prints a JSON Schema. If it opens
the window instead, that Spinus is too old for this skill: tell the user to update it.
**Never let Spinus open its window.** Run every command as `env -u DISPLAY -u WAYLAND_DISPLAY spinus ...`
(on Windows no change is needed). `spinus --help` lists the options. Starting Spinus with a project path,
or with nothing, opens the full app on the user's screen: don't.

## 0. Spinus's live interface (MCP), first

If the user has Spinus open with **Options › AI › Coding agents** turned on, and has set you up with its MCP
server (`spinus`, `http://127.0.0.1:47219/mcp`), work on their open song through it, not `--run`. Its
tools:

- **Spinus's own:** `song_summary`, `run_commands` (the same commands, with `"$1.channel"` references), `command_help`,
  `list_devices`, `list_presets`, `learned_instruments` (the instruments the user taught Spinus and the sample
  banks that load by name: choose among these first), `find_sounds` (search the presets and samples Spinus
  indexed, by words and role), `audio_file_info`, `render` (the mix, each section and each part by numbers),
  `undo_last`.
- **With AI on in Spinus,** the music tools: `song_overview`, `read_part`, `write_part`, `motif`, `place_motif`,
  `add_part`, `insert_bars`, `copy_bars`, `automate`, `add_effect`, `send`, `duck`, `bus`, `set_sound`,
  `shape_sound`, `check`.

Every change applies at once as one undo step, and the user hears it in Spinus. The craft below still applies;
check and render after each big change. Tell the user what you changed.

- Add parts with `add_part`: it puts each one in its family's Channel Rack group. Spinus colours nothing by
  itself: pass the family's `colour` to `add_part` (the spinus skill's "Laying out a song" lists them), then
  colour each part's patterns and Playlist tracks yourself with `run_commands` (`pattern.set`, `lane.set`).
- For several songs (an album), make each one with `new_project`, then `save_project` with a `folder` for
  the album (`"Album name"`, made inside the user's projects folder), so they all show in Spinus's Browser.
  `open_project` goes back to one. Both are refused over unsaved changes: save first, and never over
  changes that aren't yours (ask the user).
- Never kill Spinus or its renders by name: only processes you started, by their PID.

## 1. Find Spinus and its reference material

| Install | Run Spinus as (`spinus` below) | Demo songs, samples and the manual |
|---|---|---|
| Flatpak | `flatpak run io.github.tuturu742.spinus` | `$(flatpak info --show-location io.github.tuturu742.spinus)/files/share/spinus/{demo,samples}`; manual in `.../files/lib/spinus/ai/docs/user` |
| AppImage | the AppImage file itself | inside the image (see below): `<mount>/usr/share/spinus` and `<mount>/usr/lib/spinus/ai/docs/user` |
| Arch package | `spinus` | `/usr/share/spinus/{demo,samples}`; manual in `/usr/share/doc/spinus` |
| Windows | `& "$env:LOCALAPPDATA\Programs\Spinus DAW\spinus.exe" ... \| Out-Host` (PowerShell) | beside `spinus.exe`: `demo\`, `samples\`, `docs\` |

If a path doesn't match, search near the program for `commands.schema.json` and a `demo` folder.

For the AppImage, `Spinus.AppImage --appimage-mount` prints the mount folder and then keeps running until
it's stopped. Start it in the background, read the folder from its first line, and stop that one process
(by the PID you started, not by name) when you're done; the folder goes away with it.

Read these before you write anything:

- `spinus --commands`: every command, with its parameters, as a JSON Schema.
- `spinus --describe all` (or `--describe spinus.3x-osc`, `--describe spinus.drum-machine`...): every
  instrument and effect, with each setting's ID, what it shows at 0, 0.25, 0.5, 0.75 and 1, and the full
  `choices` of settings that have a list. It also lists 3x Osc's presets, and the Drum Machine's pads (note
  and sound) and kits. Its last line, `notInstalled`, names the free plugins that can be downloaded.
  `device.setParameters` takes real units as text (`{"cutoff": "1.2 kHz", "attack": "20 ms"}`).
- The manual's `command-line.md`: the script format, the `loadKit` and `loadSamples` actions, and a
  complete small example. Then read the pages of the devices you use (`3x-osc.md`, `drum-machine.md`,
  `sampler.md`, `mixer.md`, `playlist.md`, `ducker.md`...).
- The demo songs (`demo/*/*.spn`, plain JSON): run `spinus --check` on one to see how a finished song
  is laid out: channels, groups, buses, sends, sidechains, automation and markers. They are the standard
  to reach.
- Free samples: `samples/Spinus Starter Pack/` (drums, loops with tempo and key in the name, vocal stabs,
  textures; see its README.md). Load them with `loadSamples`, or use them as audio clips.

Every option prints JSON, one object per line. `--run` stops at the first failing step and saves
nothing, unless you add `--keep-going`. Run it without `--save` first: that's a dry run of every step.

Use only what ships with Spinus, unless the user tells you which of their own plugins or samples to use.
Spinus's own instruments and effects, plus the bundled ones (`bundled.*`), work on every computer the song
is opened on.

## 2. Plan before notes

Write a short plan first, and show it to the user if they are around:

- **Brief:** genre, mood, tempo, key, length, and what the song is about.
- **Form,** bar by bar: for example Intro 8, Verse 16, Pre 8, Chorus 16, Break 8, Verse 16, Chorus 16,
  Bridge 8, Final chorus 16, Outro 8. Put sections on 4- or 8-bar phrases.
- **Energy curve:** a number from 1 to 10 per section. The song breathes: it builds, drops back and
  peaks late. Most of the arrangement follows from this curve.
- **Parts:** 10–20 channels for a full song, grouped by family (Drums, Bass, Keys or Synths, Leads, FX,
  Vocals or Textures), each with its role, its sound and where it plays. Each section adds or takes
  away something.
- **Harmony:** a progression per section, and the chorus differs from the verse. Plan the bass line's
  motion and where the tension and release are.
- **Motifs:** the hook (2–4 bars), its variations (rhythm, inversion, octave, a fill), and where each
  comes back.

## 3. Write it as a script, in pieces

Generate the script with a small program in any language. Don't write thousands of JSON lines by hand.
Build it in this order, and run `spinus --run` plus `spinus --check` after each piece, so a mistake shows
up while it's small:

1. **Project:** tempo, key, time signature.
2. **Mixer skeleton:** a bus per family, a reverb bus and a delay bus (sends), and the master chain:
   EQ, then compressor, then limiter, with the loudness meter last, so it measures what's heard (some demos
   put the meter before the limiter; that only changes what the meter shows).
   The delay bus uses Spinus's own `spinus.delay`, always there: `{"note": "1/8 dotted", "mix": "100%"}`
   (its time follows the song's tempo; `"mode": "Ping-pong"` bounces the echoes, `"high_cut": "5 kHz"`
   darkens the repeats). Spinus's own effects have no reverb. That comes from the free plugins
   (`bundled.dragonfly.hall`, `.room`, `.plate`, `.early`; `bundled.surge-xt-effects`), and only if
   `--describe all` lists them. If it doesn't, ask the user to get them in Spinus (Get free plugins).
   Otherwise, fake the space: longer releases, the delay bus, and a widened bus with the Stereo Utility.
3. **Channels:** each with its instrument and sound (a factory preset, then parameter changes), its own
   insert routed to its family bus, and its family's colour and group (the spinus skill's "Laying out a
   song" lists them; all the guitars share one colour). Set them yourself: Spinus colours nothing by itself.
4. **Patterns:** short loops, one per part and musical idea, 1, 2, 4 or at most 8 whole bars, named "Chorus -
   Bass". A part that repeats over a 16-bar section is a 2- or 4-bar pattern placed four or eight times, not a
   16-bar pattern of copies; a fill or a change is its own short pattern (`pattern.clone`, then edit it). Give
   each pattern its part's colour (`pattern.set`). Ticks are 960 per quarter note (3840 per 4/4 bar,
   240 per 16th). Notes are MIDI numbers: the Piano Roll's C5 is 60, and so is the Drum Machine's pad 1.
   `pattern.setNotes` fits the pattern's length to its notes, so call `pattern.setLength` after it when a
   pattern must be a whole number of bars.
5. **The Playlist:** a lane per part in its colour, the loop's clips one after another through each section,
   and markers at section starts. Each part's automation goes on lanes right below it, grouped under it
   (`lane.set` `group`, then `lane.move`).
6. **Transitions:**
   - drum fills on the last bar of phrases;
   - risers (a noise sweep or a sample) into big sections;
   - an impact or crash on the downbeat;
   - filter sweeps and volume fades as automation clips;
   - a reversed swell or silence before a drop.
7. **Mix:**
   - levels by role: kick and bass loudest; then the lead or vocal; chords and pads under them;
     textures low;
   - sidechain the bass and pads to the kick with the Ducker;
   - cut the lows of everything but the kick and bass;
   - sends to reverb and delay, more for pads and leads, little or none for kick and bass;
   - pan the doubles and percussion apart;
   - master limiter ceiling about -1 dBTP for WAV or FLAC, and -2.5 dB for Opus or MP3. Encoding adds about
     1–1.5 dB of peak, so judge the encoded file's `truePeakDb`, not `unencodedTruePeakDb`.
   - **The sidechain needs the kick on its own insert.** A Drum Machine is one channel with one insert, so
     ducking from it ducks on every drum. Put the kick on its own Drum Machine channel (same kit, kick
     notes only) and duck from that insert.
   - velocity changes loudness only as much as the instrument's own velocity setting allows (3x Osc's
     `velocity`): set it if accents must be heard.
   - presets have their own level: a 3x Osc preset's `gain` can leave a part very quiet (the Noise Riser).
     Check every stem and raise `gain` before reaching for the fader.
   - stems are taken before the master, so a stem's true peak can be above 0 dBTP. Only the mix's peak
     matters.

## 3a. Choose every sound: search, compare, then commit

The sounds decide whether a song reads as its genre before a note is heard, and the first preset that comes
to mind is rarely the right one. For every part:

- **Search before you add.** Look in `learned_instruments` first (real guitars, basses and kits), then run
  `find_sounds` two or three times with different words and the part's `role` ("dark analog bass" with role
  bass, "warm pad", "choir", "supersaw"), and `list_presets` on an instrument you like. A song's ten parts
  take twenty searches or more; that is normal.
- **Shortlist at least three candidates** for each part that carries the song (bass, lead, the main pad or
  guitar, drums) and pick by the genre, the references' style (`reference_style` with the songs' names from `list_analyzed_songs`) and the other parts: two
  parts should not share a register and a character.
- **Check the pick by numbers,** since you cannot hear it: after writing a few bars, `render` with stems and
  read the part's `tone` and `level`. A bass with little under 200 Hz, a pad with most of its energy under
  200 Hz, or a lead with nothing from 2 to 6 kHz is the wrong sound: swap it with `set_sound` (its notes
  stay) and render again.
- **Check where the sound plays, right after loading it.** A preset can hold a capo, a transposition or an
  octave shift, and then every note you write sounds somewhere else: one rhythm guitar played 3 semitones
  above its double for a whole song. Loading a preset answers with what Spinus heard (`sound` in a `--run`
  step, a line in `run_commands`' answer, `sound` on the channel in `song_summary`): "this sound plays 3
  semitones above its keys". Then write the part that much lower, change the setting that causes it, or pick
  another sound. Never leave it and hope.
- **Keep every note inside the instrument's playing keys.** A learned instrument's `keys` say which keys play
  notes. Keys above or below them are often loud noises, built-in riffs or switches that change the
  instrument without a sound. If a melody needs a note outside the range, move the phrase by an octave or
  give it to another instrument.
- **A lead that stands in for the vocal** is a sustained, voice-like sound (a soft lead, a choir or voice
  preset), in the range a singer would have, named "Vocal" so the user knows. Not a bell or a pluck.
- **One preset, one role.** Don't use the same preset for two parts, and don't leave an instrument on the
  sound it opens with.
- **Samples and textures:** `audio_file_info` gives a sample's length. A short texture (rain, vinyl noise)
  under a long section needs overlapping copies with fades, or it drops out between them.

## 3b. Movement: let the devices move, not only the notes

A part whose every note is written by hand at the same level, with nothing changing in its sound, reads as a
machine. Players and producers get movement from the instrument and from effects:

- **Arpeggios and sequences:** write the chords and turn them into running notes with `pattern.editNotes`
  (`"tool": "arpeggiate"`, with a `step`), or hold chords on a preset that plays its own pattern
  (`find_sounds` "arp" or "seq").
- **Gated and pulsing pads:** hold the chord and put a gate in time with the song on the insert: GATE-12
  (`bundled.gate12`, when the user has it) draws the volume as a shape per beat or bar; a Sidechain Ducker
  keyed from the kick pumps the pad instead.
- **Sweeps and wobbles:** Spinus's Filter (`spinus.filter`) has an LFO in time with the song and an
  envelope follower; or `automate` a cutoff over a build.
- **Width and shimmer:** Surge XT Effects by its `"FX Type"` (Chorus, Phaser, Flanger) on pads, clean
  guitars and keys.
- **Strummed and picked chords:** a learned guitar's strummer mode, or `pattern.editNotes` with
  `"tool": "strum"`, instead of every chord note starting on the same tick.
- **Velocity:** `pattern.editNotes` with `"tool": "humanize"` on played instruments (guitar, keys, drums),
  on top of the accents you wrote. Leave sequenced synths exact.
- **Change over the song:** `automate` a filter, a send or a volume in at least the builds and the last
  chorus, so a section that comes back is not the same recording again.

## 4. Musical craft that separates a song from a loop

- **Repetition with change:** repeat a section, but change something every time it comes back: a new
  layer, a fill, a variation of the hook, a counter-melody, or a different drum pattern in its last bar.
- **Rhythm:**
  - vary velocities (accents on the beat, softer ghost notes);
  - swing where the style has it;
  - hi-hats are rarely all the same velocity;
  - leave space: rests are part of the groove.
- **Bass and kick** lock together. Bass notes mostly land on chord roots and fifths, and move by step
  into the next chord.
- **Voicings:** keep chords in the middle register (around C4–C5). Use inversions so the voices move
  little between chords. Don't stack a pad and keys in the same octave on the same chord.
- **Registers:** give every part its own range. Sub and bass go low, chords in the middle, the lead
  above them, sparkle on top. Two parts in one register mask each other.
- **Melody:**
  - mostly steps, with a few leaps, followed by a step back the other way;
  - phrases answer each other (question, then answer);
  - the hook is singable and rhythmic;
  - on strong beats, use chord tones.
- **Dynamics across the song:** the first chorus should not be the loudest moment. Keep something back
  for the last one: an octave up, an extra layer, double drums. Mono presets (3x Osc's leads and basses)
  play one note at a time: set `voices` to "Poly" before doubling a melody in octaves or playing chords.
  The master limiter flattens contrast, so make the quiet sections really thinner (fewer parts, a filter
  closed), not just lower.
- **Endings:** an outro that takes parts away, or a final hit with a reverb tail, never just a stop.

## 5. Test it: check, render, listen by numbers

After every big piece:

- `spinus --check <project>`: it must open cleanly, with nothing missing (exit code 0). Compare its counts
  with your plan (channels, patterns, clips, markers). Every channel has `"used"`, and `unusedChannels`
  lists any that never play: fix those.
- `spinus --render <project> --out mix.wav --stems stems/`: it prints each file's length, loudness (LUFS)
  and true peak (dBTP). Read them:
  - **Loudness:** about -14 to -9 LUFS for pop or electronic, quieter for ambient. True peak no more than
    -1 dBTP.
  - **Stems:** no stem is silent unless it should be, and none is far louder than its role. Integrated
    LUFS ignores silence, so a part that plays for a few seconds (a riser, a crash) reads loud: look at
    its `soundingSeconds` and true peak too.
  - For Opus or MP3, `unencodedTruePeakDb` is the mix's peak before encoding.
  - **Tone, width and range:** every file also reports `tone` (each band's level against the whole, in dB:
    `sub` under 60 Hz, `bass` to 200, `lowMid` to 500, `mid` to 2 kHz, `presence` to 6 kHz, `air` above),
    `width` (the share of its energy at the sides: 0 is mono, a wide mix is 0.2 to 0.4) and `rangeLu` (how
    far its loud passages are above its quiet ones: a song whose sections all read the same has no shape).
    A mix with far more `sub` and `bass` than `presence` and `air` is dull or boomy; a stem's `tone` shows
    where to cut it to make room for another.
  - **Tuning:** each pitched stem has `tuningCents`, and `tuning` names a part that is 10 cents or more from
    the others. A part 20 cents sharp is heard as "the guitar is out of tune with the song" even when every
    note is right. Correct it with the channel's `pitchCents` (`channel.set`), as the message says, or choose
    another sound, and render again.
  - **Energy:** the energy per section (render sections, or measure the stems over time) follows your
    curve.
- Read `lookAt` in `spinus --check` (or `check` and `song_summary` in the live interface) and settle every
  line: a sound that plays away from its keys, notes on keys that don't play notes, parts a semitone apart,
  the pitch wheel left bent. Two parts a semitone apart for a third of a section is a mistake nearly every
  time (a wrong chord in one part, or a transposed sound): resolve it. If you mean a clash, keep it short
  and say so in your notes.
- With `--stems`, one render writes the mix and a file per mixer insert, `NN <insert>.<ext>`, into the
  stems folder. Every file reports `soundingSeconds`, the time it actually plays.
- If you can analyze audio (ffmpeg, Python with numpy), also check:
  - the loudness per section (the connected `render` tool reports per-section LUFS directly; for CLI `--render`, measure with `ffmpeg -i mix.opus -ss <start> -to <end> -af ebur128 -f null -` per section using your markers' times). It should follow your energy curve;
  - the low end: the kick and bass together and nothing else below about 120 Hz;
  - clipping;
  - long silences you didn't intend.
- Mixing is most of what separates a demo from a record, and you cannot hear, so mix by the numbers the
  connected `render` tool gives (`{"stems": true, "reference": "<an analyzed song>"}`):
  - `clashes` names the parts that are strong in the same band. Give each band one owner: cut the other
    there with an EQ, move it an octave, or duck it.
  - each stem's `level` is how far it sits under the mix. Drums and bass carry a rock or electronic mix,
    the lead sits above the pads, and a part more than 20 dB under the mix is not heard.
  - `againstReference` says where your mix differs from the reference in loudness, range, tone, width and
    each family's level, the largest difference first. Work down that list for tone, width and the
    families' levels (it compares with a finished, mastered record, so treat a difference of 3 dB or more
    as worth fixing and smaller ones as taste). Its loudness and range are not targets: a commercial master
    is louder and flatter than these songs should be, and squeezing a mix to match it makes it worse.
  - Without a reference of the user's, pick an analyzed song of the same genre from
    `list_analyzed_songs` when there is one.
  - Use the whole mixer, not only faders: an EQ on most inserts (cut what a part doesn't need), a
    compressor on drums, bass and the lead, sends to one or two shared reverbs and a delay, buses for the
    drums and for stacked guitars or synths, panning for width, and automation so sections differ.
  - Balance first, squeeze last. Most of a mix is the faders. Make the first round faders and panning
    only, with no new effects: set every part's level for its role, starting from the loudest section
    (the last chorus, the drop) with drums and bass, then the lead, then the rest, and render that before
    adding anything. Expect to move levels more than anything else. Leave headroom while mixing: the mix
    peaking 6 dB under full scale is fine, loudness comes last. Keep compression gentle: ratios
    around 2:1 on parts and no more than 2:1 on the master, a few dB of reduction, no limiter on single
    parts, and a master limiter that only catches peaks (if the mix must be louder, raise it a little and
    stop when the limiter works all the time). More effects is not a better mix: a dozen compressors or
    forty effects in a song is a sign of fixing by habit, not by what the numbers say.
  - EQ mostly cuts. A high-pass on every part that doesn't carry the low end, and on the reverb and
    delay returns too (around 150 to 200 Hz), keeps the bottom clear. A part that needs more than three
    or four bands, or more than 4 dB in one, has the wrong sound or the wrong octave: fix that instead.
    Boosting 2 to 5 kHz on several parts makes a mix harsh.
  - Space: one or two shared reverbs, shorter when the mix gets cloudy; a delay in time with the song
    often does a reverb's job with less blur.
  - Genre habits worth knowing: in rock and metal the doubled rhythm guitars sit hard left and right
    with a high-pass around 80 to 100 Hz, the kick and the bass share the low end between them (one
    owns the sub, the other the band above), and the bass is louder than feels safe: a missing bass is
    the usual fault of a home metal mix.
  - No mix rescues a song whose timing, tuning or arrangement is wrong. When several rounds don't help,
    go back to the parts: fewer playing at once, other octaves, another sound.
- Fix, re-render, compare. Three to five rounds are normal for the mix alone.

## 6. Hand it over

Tell the user, in plain words:

- where the project and the render are;
- the form and the energy plan;
- the sounds;
- what you couldn't do (for example "I used the Drum Machine's own kit, since your drum plugin needs
  a kit chosen in its window").

They open the project in Spinus with `spinus "<folder>/<name>.spn"`, listen, and change anything:
everything you did is ordinary Spinus channels, patterns and clips.

## Things that are easy to get wrong

- Settings with a list (an EQ band's type, a filter's mode) take one of their `choices` exactly ("Low cut"
  for a high-pass). A wrong name is refused with the list in the error.
- Automation targets: `{"kind": "deviceParameter", "device": <id>, "parameterId": "<id>"}`,
  `{"kind": "channelVolume", "channel": <id>}`, `{"kind": "channelPan", ...}`,
  `{"kind": "insertVolume", "insert": <id>}`, and for an instrument's pitch wheel and MIDI controllers
  (bends, vibrato) `{"kind": "channelPitchWheel", "channel": <id>}` and
  `{"kind": "channelController", "channel": <id>, "controller": 1}` (`spinus --commands` documents each). Give automation points
  as text in real units, `{"time": 0, "text": "-12 dB"}`, `"1.2 kHz"`, `"30% L"`, rather than 0–1 values.
- Instruments and effects in commands are `{"kind": "stock", "stockType": "spinus.3x-osc"}`.
- Audio files for `loadSamples` or audio clips: give absolute paths. They're copied into the project's
  `audio` folder when it's saved. A single file in a Sampler plays at its own pitch on C5 (60).
- `text` in automation points works in `--run` scripts and MCP `run_commands` (the raw JSON schema lists `value`).
- An automation value stays where its clip left it after the clip ends: add a point back to the resting
  value if the sweep shouldn't last.
- The pitch wheel is automation too, and it stays where its curve left it: end every bend back at the centre
  (0.5) before the next note starts, or the notes after it play out of tune. Bend single notes, not chords:
  on many instruments only one note of a chord follows the wheel.
- In a strumming mode (chord keys pick the chord, stroke or pattern keys play it), put the chord key a few
  ticks **before** the beat and the stroke exactly **on** the beat. Never move the stroke late to make room
  for the chord key: the whole part then drags by 30 to 40 ms and sounds out of time with the drums.
- The Drum Machine's factory kits all use the Synth Kit's layout (`--describe spinus.drum-machine` shows
  it): kick on pad 1 (60), snare on pad 2 (61), closed and open hi-hat on 4 and 5, and so on.

## Limits

- Plugins the user installed: add one in Spinus by hand, save, and run `--check` to see how it's named in a
  project. Then a script can add it by that name, set its parameters and load its presets by name
  (`device.loadPreset`; `spinus --presets` lists them, the sounds the user saved for it too). Prefer Spinus's
  own instruments (3x Osc presets, Drum Machine kits, the Sampler with the starter pack) unless the user asks,
  with one exception: the instruments the user taught Spinus (`learnedInstruments` in `song_summary` and
  `song_overview`; `learned_instruments` for the details). They are installed here, Spinus knows their keys,
  and a sampled guitar, bass or drum kit among them sounds more like a player than a synth preset: use them
  for the parts they suit, loading a sample player's bank by its preset name ("Learned banks/<name>"), and
  write each part on the keys its `keys` say play.
- Play a learned instrument the way a player would, not only its plain notes. Its modes list their switch
  keys by name: palm mutes for a tight metal or rock rhythm (not shortened notes), slides and hammer-ons in
  a lead, harmonics, and a strummer mode for strummed acoustic chords (enter the mode, hold each chord on
  its chord keys and press a pattern or strum key, as the mode's `howToPlayChords` says). Ask
  `learned_instruments` with `keys: true` for the instrument you chose, read its notes on how to play
  (`howToPlay`, the instrument's and each mode's) and each switch's rule (`how`),
  and write the switch as a short note just before the notes it changes, switching back when the passage
  ends. A mode or a switch with no name was only heard, not explained: leave it alone.
- Free plugins (`bundled.*`, such as Dragonfly reverbs and Surge XT) work only once the user has downloaded
  them in Spinus (`--describe all` lists the ones that are there). Spinus's own effects always work.
- Don't use copyrighted audio, and don't imitate a real artist's recording note for note. Write
  originals.
