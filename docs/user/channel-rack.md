# Channel Rack (F6)

![The Channel Rack](images/channel-rack.png)

The Channel Rack lists your channels: each one is an instrument. Next to each channel is its **step
sequencer** for the current pattern (chosen in the top bar, or by clicking a pattern clip in the
[Playlist](playlist.md)). A new, empty project has no channels: the Channel Rack then says how to add
the first one (**+ Add channel**, or drag an instrument in from the [Browser](browser.md)).

| Part | What it does |
|---|---|
| Green light | Click to mute or unmute the channel. |
| Name | Click to select the channel for the Piano Roll (it gets a blue outline). Double-click to open the instrument's window. The name button is drawn in the channel's colour. Right-click for options: **Rename...**, **Colour**, **Group** (see below), Open instrument window, **Learn this instrument...** (see below), **Bank** (for a sample player, see [Sample banks](#sample-banks)), **Preset files** (see below), **Replace instrument** (see below), Create automation clip (volume, pan, or an instrument setting; see [Automation clips](playlist.md#automation-clips)), **Slices to pattern** for a [Beat Slicer](beat-slicer.md) with a loop, **Freeze** / **Unfreeze** (play the channel as audio to save CPU, see [Freeze](freeze.md); a frozen channel shows a blue snowflake), Delete channel (its mixer insert goes too, with its effects, unless another channel plays into it or another insert sends to it; Ctrl+Z brings both back). |
| Two knobs | Volume and pan. Drag to change; double-click to reset. |
| Steps | Each box is a sixteenth note. Click a box to add a note (C5), click again to remove it. Boxes are grouped by beat. There is one bar of steps in the pattern's time signature: 16 in 4/4, 12 in 3/4 or 6/8. |
| **Triplet steps** | Switches the current pattern's boxes to sixteenth-note triplets: six per beat, 24 in a 4/4 bar, for shuffles and triplet hi-hats. Click again for sixteenths. Your notes stay where they are; ones that no longer fit the boxes show as a note picture. |
| **Swing** | The knob beside Triplet steps: every second step plays a little later, for a shuffled groove. 0% is straight; about 67% is a triplet feel; 100% is half a step late (dotted). It is the pattern's: the notes stay where they are, only how they play changes. Double-click the knob for straight. |
| Note picture | When a channel has notes the steps cannot show (other pitches, longer notes, notes between steps, notes after the first bar), its row shows a small picture of them instead, as in FL Studio. Click it to edit them in the Piano Roll. |
| Audio | Vocals, stems and other audio on the Playlist are not here: they have their own [Audio tracks](audio-tracks.md) panel. |
| **+ Add channel** | Add a channel with an instrument (the Sampler, the Drum Machine, 3x Osc, the Beat Slicer, [Surge XT](surge-xt.md), or an installed plugin), or an empty one. You can also drag an instrument from the [Browser](browser.md) onto the Channel Rack, or audio files from your file manager: each becomes a [Sampler](sampler.md) channel. A file longer than 20 seconds (a vocal, a song) becomes an [audio track](audio-tracks.md) instead; hold **Shift** while dropping to make it a Sampler channel all the same. |

Dropped files load in the background. You can keep working while the channels appear.
Spinus checks whether you held **Shift** at the moment you dropped the files.

## Groups

With many channels, sort them into groups (FL's filter groups): right-click a channel › **Group** › **New
group...** and type a name ("Drums"), or choose a group you made before. Once there is a group, a list
appears next to **Swing**: show **All channels**, one group, or the channels **Not in a group**.

**Group › Send group "Drums" through a new mixer bus** adds a mixer insert named after the group and
plays the group's channels through it: one fader and one set of effects for all the drums (see the
[Mixer](mixer.md)). It is one undo step.

## Learn this instrument

Many sampled instruments, guitars and basses especially, use some keys as switches: a low key changes the
guitar to palm mutes instead of playing a note, and a strummer mode plays chords from its own keys. Right-click
a channel's name › **Learn this instrument...** to tell Spinus what each key of its instrument does: which keys
play, which switch what it plays, and its modes. Spinus can also listen to every key itself (with the sound the
channel has now), ask the plugin, or read its manual with the AI. What you set is kept for that instrument, on
every channel and in every project that uses it, and you can export it as a file to share. Scripts and coding
agents can learn an instrument too, without the window: `spinus --learn` on the
[command line](command-line.md#learning-an-instrument), and the `learn_instrument` tool for
[agents](agents.md). The window also has two **How to play** boxes for notes in your own words (techniques,
what the wheels do, which settings to set); agents read them, and can write down what they work out with
`teach_instrument`. It also opens from **Options › Sound index**. Spinus's own instruments that play every key (3x Osc, the Sampler) and the free synths it gets (Surge XT,
OB-Xf, Odin 2, Six Sines) come with what it knows of them: every key plays, with a few words on what they suit.
The Drum Machine and the Beat Slicer don't: you choose which key plays each pad or slice, and they tell Spinus
the names themselves.

**Wingfret Guitars and Wingfret Bass** come with playing instructions for the CLAP and VST3 plugins.
Choose a model in the learning window to see its open strings, range, factory sounds and playing tips.
Choose **Strummer** to see the extra stroke keys. Changing this view leaves the plugin alone.
Pick the sound in Wingfret or load a preset from the channel menu.

For example, load **Noctule DI** and play MIDI 25. That note is below Wren's range. With the default
switches, tap MIDI 1 before a riff for palm mute and MIDI 0 to return to normal. If an older song uses
base key 24, MIDI 25 switches to palm mute instead. Set **Keyswitch Base Key** to 0 in Wingfret to free
the low notes. With **Keyboard** input and the strummer on, hold a chord and tap 10 for a downstroke,
11 for an upstroke, 12 for a chuck or 13 to mute.

The learning window shows the factory maps. Song checks and agents read the current channel's model,
capo and switch settings when the plugin exposes them. A profile you apply yourself takes priority.
To restore the built-in profile, click **Forget this instrument** and then **Save**.

The window in full:

- **The keyboard.** All 128 keys. Drag across keys to select them, then mark them **Plays** (sounds as a note),
  **Switch** (changes the articulation or the mode), **Special** (another job, such as a strummer's chord keys),
  **Unused** or **Not known**; for switch and special keys, type what they do ("palm mute") before marking. Keys
  are named as the Piano roll names them, middle C being C5; hover a key to see its MIDI number too (instruments'
  manuals number octaves differently), what it does and where Spinus learned it. From then on **Play** in
  [Save a sound](sound-index.md#save-a-sound), the sound index's test notes, the [Analyzer](analyzer.md)'s notes
  and coding agents' notes play only on the keys marked Plays, moving a note up or down by octaves (as few as it
  takes) onto one. An instrument with no keys marked Plays plays any note.
- **Listen to every key** lets Spinus find out for you: it plays every key of the mode shown, one at a time (in
  its separate helper program, a few minutes), and listens. A key that sounds at its own pitch plays; one that
  sounds at another pitch or plays a chord is special; a silent key after which notes sound different is a switch
  key; a silent one that changes nothing is unused. A drum kit works too: each drum is a special key (a sound, not
  a note), and Spinus waits for a cymbal to stop ringing before the next key, so the keys after it aren't taken
  for drums. A cymbal's choke key (it stops the cymbal) makes no sound of its own, so it shows as unused. For a
  mode entered by a key, set that key under **How to enter it** first: Spinus plays it before every key. What it
  heard is shown as a proposal: the keys that would change get a dot of their new colour, and nothing changes
  until **Apply** (**Discard** drops it). Keys you marked yourself stay as you set them, and so do keys a manual
  or an imported file named: listening only fills in the keys they don't mention. So when listening gets an
  instrument wrong (one that plays a slightly different recording on every hit can fool it into hearing switch
  keys that aren't there), mark those keys yourself or read its manual, and listening again won't undo it. It
  listens to the sound the channel has (or the instrument as it opens, from the sound index); **Stop listening**
  keeps nothing. Then **Save**. It also notes the octave the keys sound in: some basses sound an octave under
  their keys (key 40 plays the low E that sounds as E1), and the Analyzer and coding agents then write notes on
  the keys that sound the pitches meant.
- **Ask the plugin** reads the names the instrument gives its keys itself, in a few seconds: a drum machine's
  "Kick" and "Snare", a sampled instrument's key switches ("Palm mute"). A key the instrument calls a key switch
  (or whose name says so, such as "KS Legato" or "Articulation 2") is proposed as a switch with that name; any
  other named key as one that plays, with its name. Few instruments name their keys (most commercial sampled
  instruments don't), so it often says the instrument names none; Listen to every key works on any instrument.
  What it says is a proposal like a listening's: **Apply** or **Discard**. When they disagree, what counts most is
  what you marked yourself, then a manual or an imported file, then the plugin's own names, then listening.
  Spinus's own Drum Machine names its pads by their sounds.
- **Read the manual** has the AI read the instrument's manuals and propose what they say: its modes (a guitar's
  normal and strummer modes), how to enter each (a button, or the key that switches to it), what each suits,
  whether it plays chords, and what the keys of each mode do: each switch key gets a short name ("palm mute")
  and, where the manual gives one, its rule (when to press it, what its velocity does), which you see when you
  point at the key and which agents read before they use it. Add manuals on the **Manuals** row: type or paste
  a web page's address and press **Add**, or **Choose file...** for a PDF (or a page saved as a file) on this
  computer. Add as many as you have, official or not, one per mode if that is how they come; a manual behind a
  login or a paywall can be downloaded and added as a file. Then press **Read the manual**. What it says is a
  proposal: the keys that would change get a dot, and **Apply** adds the modes it names, fills in what a mode
  doesn't say yet and marks the keys, leaving everything you set yourself as it is (**Discard** drops it).
  Manuals number octaves differently (middle C is C3 in many, C4 in others; Spinus calls it C5); when a manual
  doesn't say, Spinus moves its keys by octaves to fit what it heard with Listen to every key, so listening
  first helps. Each manual is noted with the instrument's version it was read for; after the instrument is
  updated, the list says it may be out of date, so you can read it again. Read the manual needs the AI turned
  on (Options > AI) and an AI connection; the manuals' text goes only to the AI you chose, and Spinus keeps
  only what they say about the keys (where the manuals are, not their text).
- **Modes.** An instrument can have several (a sampled guitar's normal and strummer modes): **Add mode**, name
  it, and say how to enter it (in words, or the key that switches to it), what it is good for ("strummed rhythm,
  country and folk") and whether it plays chords. Each mode has its own keyboard. A coding agent writing a part
  picks the mode that suits it.
- **How to play**: two text boxes for notes in your own words, over as many lines as you like. The left one is
  about the whole instrument: playing techniques, what the pitch wheel, the mod wheel and other MIDI
  controllers do and how far they go, which of the plugin's settings to set (to turn a strummer on, say), what
  suits which genre. The right one is about the mode shown: which keys to combine and when. Coding agents read
  these notes before they write for the instrument, and can add their own
  ([agents](agents.md#learning-an-instrument)); the notes are saved, exported and imported with the rest.
- Nothing is kept until **Save**; **Forget this instrument** removes what Spinus knew of it (for an instrument
  that came with a profile, it brings the original back). It is kept per instrument, beside the sound index.
- **Export...** saves what Spinus knows of the instrument as a file you can share (the facts about its keys
  and modes, the notes on how to play, and the manuals that are web pages; never the manuals' text).
  **Import...** reads such a file as a proposal, like a manual's: Apply takes it, the keys you marked yourself
  stay yours, and its notes on how to play fill only the boxes that are empty. Imported keys say
  "from an imported profile" when you hover them. Notes it plays, set in an earlier version, becomes the first
  mode's playing keys.

![Learn this instrument](images/learn-instrument.png)

### Sample banks

A sample player (sfizz, DrumGizmo, or a player like Kontakt) plays whatever bank you load into it: an .sfz guitar
with switch keys, a bass, a drum kit with its own key map. What its keys do depends on that bank, so tick **The
loaded bank decides what the keys do** at the top of Learn this instrument. Each bank then keeps its own keys and
modes, and the window learns the bank the channel plays now (its name is beside the tick box and in the window's
title). Other banks stay as they were. A bank not learned yet plays any key, as an instrument not learned does,
and coding agents are told it isn't learned.

Spinus finds the bank from the files the plugin's saved sound names (the .sfz file, the kit and its key map), so
loading another bank in the plugin's window is enough. Some plugins don't say: right-click the channel's name ›
**Bank** › **Name this bank...** and give it a name ("Strings legato"). The song keeps that name for the channel,
and the next channel with that plugin can pick it from the same menu. **As its sound says** goes back to finding
it from the plugin. Leave the tick box off for synths: their keys don't change with a preset.

When a bank is learned, Spinus also keeps the plugin's sound as it was then. The bank is then one of the plugin's
presets, under **Learned banks**, so it can be loaded again by its name, on this channel or a new one, by you or
by a [coding agent](agents.md#the-instruments-you-taught-spinus). Forgetting the bank's keys removes that sound
too. A bank learned in an older Spinus has no kept sound yet: learn it once more.

A bank's own files often say what its keys are: a drum kit's key map names the drum on each key. **Ask the
plugin** and learning without the window read those names too, and they count like a manual's, above what
listening heard. So a kit's keys show as "kick", "snare" and so on, and coding agents are told which is which.

DrumGizmo is a sample bank too: its kit and key map together make the bank, so DRSKit with its full key map and
with its minimal one are two banks. Listen to every key finds each kit's drums from its key map, and nothing else.

## Preset files

Many sampled instruments keep their presets as files in a folder of their own that no host can list (many sampled
guitars and basses keep them in a "Presets" folder under Documents). Right-click a channel's name › **Preset files** › **Add a folder of its
preset files...** and choose that folder: the assistant and coding agents can then list and load those presets
on any channel with that instrument (`list_presets`, `device.loadPreset`), the [sound index](sound-index.md)
measures them like any preset, and the [Analyzer](analyzer.md)'s **Closest preset** chooses from them. If the
files aren't the instrument's own settings, the sound index shows them as "(not measured)": keep the sounds with
[Save a sound](sound-index.md#save-a-sound) instead.
**Stop using** a folder in the same menu. It is there for plugins, but not VST2 plugins, which keep their sound in
a format Spinus can't write: use the instrument's VST3 version.

For a VST3 instrument, choose its folder of `.vstpreset` files. Spinus checks that each file belongs
to the plugin before loading it. For LV2, Spinus looks up the program by name each time it loads a
sound. If that name is missing or appears twice, the load fails and the current sound stays in place.

A coding agent does the same with the `preset_folders` tool ([agents](agents.md)): it lists the folders chosen for
a plugin, adds one or removes one.

## Replace instrument

To try another sound on a channel without redoing its notes (FL's **Replace**): right-click the channel's
name › **Replace instrument** and choose an instrument from the same list as **+ Add channel**. The new
instrument plays the channel's notes in every pattern, and the channel keeps its place in the Playlist, its
mixer insert, volume, pan, colour and group. Its name stays too, unless it was the old instrument's name
("3x Osc"): then the channel, and its own mixer insert, take the new instrument's name.

![Replace instrument in a channel's menu](images/channel-rack-replace.png)

- [Automation clips](playlist.md#automation-clips) of the old instrument's settings (a cutoff, say) are
  removed, since the new instrument has other settings; the hint bar says how many. Automation of the
  channel's volume and pan stays.
- A frozen channel is unfrozen: the new instrument plays live.
- It is one undo step: **Ctrl+Z** brings the old instrument back with all its settings, and its automation.
- A channel with no instrument shows **Choose instrument** instead.

## Good to know

- If there is no pattern yet, your first step creates **Pattern 1** (one bar long). So do **Triplet steps**
  and **Swing**. One **Ctrl+Z** takes back the step (or the change) and the new pattern together.
- Clicking a step changes only that step: the velocity, release, pan, fine pitch and volume you gave the
  other notes in the Piano Roll stay as they are.
- Every change can be undone with **Ctrl+Z**.
- Press **Space** in pattern mode to hear the pattern loop; the playing step is outlined.
- A channel outlined in yellow is what the automation clip selected in the Playlist moves (its volume, pan or
  an instrument setting; see [What a clip moves](playlist.md#what-a-clip-moves)).
- A new channel gets its own mixer insert automatically.

![A channel with steps, and one with Piano Roll notes](images/channel-rack-notes.png)
