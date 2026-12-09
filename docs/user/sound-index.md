# The sound index

To choose sounds for you (the assistant and coding agents looking for "a warm pad", the
[Analyzer](analyzer.md)'s closest preset), Spinus first gets to know the sounds you have: it plays each preset of your
instruments and each of your samples once, in the background, and notes how it sounds. That list is the
**sound index**. Open it with **Options › Sound index...**.

![Options › Sound index](images/sound-index.png)

At the top: how big the index is, when it was updated and how many problems it has, with **Update sound
index**, **Stop**, **Measure again every silent or failed one**, **Save a sound...** and **Delete the index...**.
Below, three tabs.

## Instruments

Every instrument Spinus could measure, each with a tick box and what was measured:

- **Spinus's own and the downloaded ones** (3x Osc, the Drum Machine, Surge XT, Odin 2, OB-Xf, Six Sines) are
  always measured.
- **Your other instrument plugins** (CLAP, VST3, LV2, VST2, and Windows plugins added through Spinus) are
  measured only when you tick them. This keeps the first update quick, and Spinus loads none of your own
  plugins unless you ask.
- Under each name: how many presets were measured, and what went wrong: "Did not load", presets that crashed
  or froze it, presets that were silent. An instrument you uninstalled stays listed until the next update.

Select an instrument (or right-click it) for:

- **Measure again**: Spinus forgets what it heard from it and measures all its presets anew, at once (one of
  your plugins is ticked for it).
- **Forget its sounds**: its sounds leave the index and it is unticked.
- **Show its sounds**: the Sounds tab, showing only its presets.
- **Learn this instrument...**: tell Spinus which of its keys play notes and which switch what it plays or play
  effects (see [Learn this instrument](channel-rack.md#learn-this-instrument)).
- **Save a sound...**: set a sound up in the instrument's own window and keep it under a name (see
  [Save a sound](#save-a-sound)).

**Learned instruments are measured better.** To hear a preset, Spinus plays a few test notes on it, from a very
low C to a very high one. Many sampled instruments (guitars, basses, orchestral libraries) use some keys to switch
articulations or play effect noises (fret squeaks, body hits) instead of notes. A test note on such a key gives a
wrong picture, and a guitar can come out as "drums" or "fx". Once you have learned an instrument, Spinus plays its
test notes only on the keys that play notes, and the next update measures it again. Under one of your plugins
that isn't learned, the list says so; when its highest test notes played a loud noise instead of a note, it says
the instrument seems to have such keys, and learning it gives better guesses.

## Save a sound

Some instruments need you: a drum player that stays silent until you choose a kit in its own window, a synth
whose best sound is one you made yourself, an instrument whose presets Spinus can't list. **Save a sound...**
(the button at the top, beside **Delete the index...**: it offers the instrument selected on the Instruments tab
first, then every instrument; or right-click an instrument on the Instruments tab) opens that instrument in its
own window, outside your project. It works with any instrument in the list, Windows plugins
too, even one the index couldn't measure.

![Save a sound: the instrument's own window, with Play, a name and Save](images/save-sound.png)

1. Set the sound up in the instrument's window: choose a kit, a patch, turn its knobs. While the window is open,
   the instrument plays through your speakers, so clicking a drum or a key in its window is heard.
2. Click **Play** to hear a short phrase with the sound as it is now (a few notes and a chord; on a drum
   instrument, a short beat on the General MIDI drum keys: kick 36, snare 38, closed hat 42). If it makes no
   sound, the window says so: choose a kit or a patch, or wait a moment while a big one loads, and Play again.
   **Keys: any...** (beside **Play**) opens [Learn this instrument](channel-rack.md#learn-this-instrument):
   once it is saved, Play keeps to the keys that play, so the phrase doesn't hit keys that switch what the
   instrument plays.
3. Give it a name and click **Save**. Closing the window any other way (**Cancel**, or the window's own close
   button) keeps nothing.

**Several sounds from one window:** click **Save and keep open** instead of **Save**. The sound is kept under its
name, the window stays open and the name is ready for the next one ("Clean" becomes "Clean 2"): choose the next
preset or kit, name it and click **Save and keep open** again (or **Save** for the last one). **Close** then keeps
every sound you saved (not the one set up after the last save). This is the quick way to go through an
instrument's presets when Spinus can't list them itself (or, when its preset files are its settings, use them
directly: see [Preset files](channel-rack.md#preset-files)).

Spinus keeps each one as **your saved sound** and listens to it like any preset (in the separate helper
program, a few seconds; longer for a big instrument). The line under the buttons says when it is done. From
then on it is one of your sounds:

- it is in the instrument's preset list under **Your saved sounds** (right-click a channel's name ›
  **Presets**), and loads by its name, on any channel with that instrument;
- the Sounds tab lists it ("your saved sound"), so **Listen** plays it, and the assistant and coding agents can
  find it (`find_sounds`) and load it (`list_presets`, `device.loadPreset`);
- the [Analyzer](analyzer.md) offers a saved drum kit for a song's drums.

A channel that uses it plays the instrument exactly as you saved it. Saved sounds are kept beside the sound
index (`~/.config/Spinus DAW/ai/saved-sounds`), so they stay when the index is updated or deleted. Nothing in
your project changes until you load one.

If a saved sound made no sound when Spinus played it, the sound index lists it as a problem: open
it again and check the instrument's window.

## Sounds

Everything Spinus measured, with its guess and a few details ("attack 5 ms, sustained, brightness 820 Hz,
C1-C7, chords"), and a search box: type "bass", "pad", "Surge" or "kick sample" to check its guesses. When a
name says one thing and the sound another, both are shown ("sounds like pad").

Three menus beside the search narrow the list:

- **Show**: all sounds, only **Presets**, only **Samples**, only **Problems**, or what you **Left out**. Problems
  lists everything the index counts as one, and says what went wrong: which instrument and preset ("the
  instrument crashed on this preset, so it is left out"), or which sample file and why it could not be read.
- **From**: one instrument, or one sample folder (with the folders inside it).
- **Role**: only sounds of one role (bass, pad, lead...), or samples of one kind (kick, loop...).

Select a sound (Ctrl+click or Shift+click for several), or right-click it, for:

- **Listen** (or double-click it): a sample plays as it is. A preset is played by its instrument (C3, then a
  chord; a drum kit plays a short beat): the first time takes a few seconds, then it plays at once.
- **Leave out**: the sound leaves the index, and no update measures it again, so Spinus never suggests it.
  **Leave out all shown** does it for everything the search and menus show: for example Role "bass" and From
  "Surge XT" leaves out all of Surge XT's bass presets. Spinus asks first when there are several.
- **Use as** (presets): give it a role of your own ("Use as rhythm guitar"): Spinus uses yours before its own
  guess. With several presets selected, they all get it.

**Show › Left out** lists what you left out, with **Put back** and **Put back all shown**: they are measured
again by the update, which starts. What you left out stays left out even after you delete the index.

## Samples

The folders in the **Browser › Samples** list ("Add a folder of samples"), with how many of their files were
measured, and how many of them are problems. Select a folder for:

- **Measure again**: measures the whole folder anew.
- **Show its samples** (or double-click it): the Sounds tab, showing only this folder's samples.
- **Show its problems**: the Sounds tab, showing only the samples of this folder that could not be measured,
  and why.

To take a folder's samples out of the index, remove the folder from the **Browser › Samples** list: its
samples leave the index at the next update.

## Refresh from the Browser

Right-click an instrument, a sample or a sample folder in the [Browser](browser.md) and choose **Refresh sound
index** to measure just that again (one of your plugins is ticked for it). If an update is running, it waits
for it, then runs.

## What it measures

For each sound Spinus notes how it starts and fades, how bright it is, whether it has a clear pitch, which
notes it plays, whether it plays chords, and what it is probably for: **bass, lead, pad, pluck, keys,
drums** or **fx**. A sample gets a kind (**kick, snare, clap, hat, cymbal, tom, perc, bass** or
**other**), and a loop its tempo, length in bars and key where Spinus can tell. A preset or file whose name
says what it is ("Deep Sub Bass", a "Kicks" folder, "128 BPM", "D#min") is taken at its word. Files that are
not audio (MIDI files, project files, text, zip archives) are left out; an audio file named with the wrong
extension (an AIFF called .wav) is still read. Each preset plays a few short test notes, which nobody hears.

- It runs **in the background**, so you can keep working. **Stop** stops it: what was done is kept, and the
  next update carries on from there.
- Spinus listens to **several instruments at once** (up to 4, depending on how many processor cores your
  computer has), each in a helper of its own; Windows plugins go one at a time. The first time still takes a
  while (Surge XT alone has about 3,000 presets: about 20 minutes on a fast computer). After that, **only
  what is new or changed** is listened to: a new plugin, an updated one, new preset files, new or changed
  samples. Removed ones leave the index.
- **Plugins can't crash Spinus here**: the listening happens in a separate helper program. A preset that
  makes it crash or freeze is skipped and counted as a problem; so is a plugin that doesn't load (it is
  tried again once it's updated) and a preset that doesn't load.
- **Measured again by a newer Spinus:** when a newer version of Spinus listens better, the plugins an older
  version found silent, or that failed, are listened to again at the next update. The ones that worked are
  kept as they were, so the update stays quick.
- Some plugins stay silent until you choose a sound in their own window: a drum player that needs a kit
  picked first, for example. Set it up once and keep it with [Save a sound](#save-a-sound).
- It needs no AI connection and no analysis engine, and nothing is sent anywhere. The index is kept in
  Spinus's settings folder (`~/.config/Spinus DAW/ai/sounds`). **Delete the index...** deletes it (your saved
  sounds, the roles you gave and your preset folders stay); the next update measures everything again.

**How Spinus guesses a role.** When a preset's name or category says its role, that decides. For the others,
Spinus learns from your own presets: the ones whose names say "bass", "pad" and so on show it how each role
sounds, and a preset without such a name gets the role of the presets it sounds most like. (With fewer than
about 60 named presets, simple rules decide instead.) On Surge XT's own presets, each guessed without its
name, this gets the role right for 57 % of them, against 44 % with the rules alone; for basses 69 % instead
of 14 %. Plucks are still often taken for keys or pads.

The guesses are a program's, made from a few test notes: a bass preset that sounds bright can be called a
lead, and an unusual drum sample "perc" or "other". Treat them as a first sorting.
