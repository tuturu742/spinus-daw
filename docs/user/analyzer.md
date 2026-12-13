# The Analyzer

Drop a song into the Analyzer to learn from it: Spinus finds its **tempo**, **beats** and **key**, and can
split it into **stems** (vocals, drums, bass and the rest) that you can play along with, mute, solo and
study in the Playlist.

![The Analyzer](images/analyzer.png)

The Analyzer is **experimental**: it is still being worked on, and may change, be slow or not work well
for some songs. It is hidden until you turn it on: open **Options › AI...** and tick **Show experimental
features**. **View › Analyzer (experimental)** then opens it (no restart needed). Untick it again and the
Analyzer closes and disappears from the menus; a saved [window layout](main-window.md#layouts) doesn't
bring it back while it's off.

## What it needs

The Analyzer uses AI models that run on your computer; nothing is sent anywhere.

1. **AI turned on** in **Options › AI...**.
2. **The analysis engine** (PyTorch), installed once: the Analyzer offers a **Set up the analysis engine...**
   button that opens [the analysis engine page](analysis-engine.md).
3. **Model files**, downloaded once the first time: Beat This! (8 MB on the CPU, 81 MB with a graphics
   card), Basic Pitch (230 KB), the Inverse Drum Machine (2.5 MB, for the drums) and the separation model for the **Stems** choice: Demucs for 4 stems
   (84 MB) or 6 stems (55 MB), or MVSep for many instruments (1.4 GB). Basic Pitch also needs the
   `python-onnxruntime-cpu` package. The Analyzer says what it needs and how big it is; click
   **Download** to agree. What it lists always follows your choices: change the **Stems** choice and the
   list changes at once, before you download anything. Once the download is done, the Analyzer carries on
   with what you asked for (finding the beat, separating, or adding the stems).
   **Sources and licences...** (at the bottom of the Analyzer, always there) lists every model file it
   may use, with its licence, its size and whether it is downloaded; choose one to open its page and check
   for yourself where it comes from. These are freely available open-source models made by others, not
   affiliated with Spinus.
   Each model downloads from its authors' own servers only (Spinus keeps no copies). If those servers are
   busy, Spinus tries again a few times, then says that the authors' server isn't answering, to try again
   later. If the authors give a new link for a model (on its page, for example, when they move their
   files), use **Sources and licences... › Download from another link** and paste it: Spinus only keeps
   the file if it is exactly the same model (it checks the file's checksum).
   Closest presets and drum samples, and Surge XT tuned to a stem (it starts from its closest preset), also
   need CLAP (776 MB): it is listed as soon as you choose one of those for a stem. Tuning any other synth
   needs nothing more.

## Analyzing a song

1. Drag a song file onto the Analyzer, or click **Choose a song...**. It reads WAV, FLAC, Ogg, AIFF, MP3
   and Opus, and with ffmpeg installed (`sudo pacman -S ffmpeg`; on Windows `winget install ffmpeg`)
   also M4A/AAC, WebM, WMA and more.
2. Spinus prepares the song, then finds the beat and the key. Each step shows its progress; **Cancel**
   stops it.
3. **Tempo**: for example "98.0 BPM, 4 beats per bar". A song whose tempo changes shows each tempo from where
   it starts: "159.4 BPM, then 148.5 from 1:21". A tempo change counts when the band keeps the new tempo for at
   least 4 bars and it is more than 4% away from the old one. A fill, a break or a blast beat (where the beat
   seems twice as fast) doesn't count. Where the beat is hard to follow (fast, noisy stretches in metal), Spinus
   works the tempo out from the hits themselves. **Use for the song** sets your song's tempo, with
   [tempo changes](playlist.md) where the song's tempo changes (and the time signature, if the bars are not four
   beats), in one undo step. **Add to the project** sets them too.

   A song can often be counted at two speeds, such as 100 or 200 BPM; Spinus picks the slower one. Once the stems
   are separated, before their notes are made, it checks the drums of a song found at 140 BPM or faster: when the
   snare falls on only one beat of each bar, the beat was found twice too fast, and the tempo becomes half
   ("100.0 BPM, 4 beats per bar (half the beat found: the snare falls once a bar)"). A fast song whose snare
   falls on every other beat (punk, metal) keeps its tempo.
4. **Key**: for example "A minor". When it is not sure, it says what else it might be. **Use for the song**
   sets your song's key.
5. **Stems**: choose **4 stems** (vocals, drums, bass, other) or **6 stems** (also piano and guitar, less
   clean), and click **Separate**. A four-minute song takes about 15 seconds on a graphics card, longer on
   the CPU. While Spinus plays, it leaves some of the CPU free for the music.

   **Many instruments** tells apart up to 53 kinds of sound: lead and backing vocals, synth, organ,
   strings, flute, saxophone, accordion, electric and acoustic guitar and more. It keeps only the ones it
   hears in the song, and doesn't give the same sound twice (the drums stay one stem, for the Drum
   Machine). The first time it downloads a 1.4 GB model ([MVSep Mega 53 stems](https://github.com/ZFTurbo/Music-Source-Separation-Training/releases/tag/v1.0.21),
   MIT). It is slower than 4 or 6 stems and works best on a graphics card with 16 GB of memory. Its
   stems don't add up exactly to the song, and each is a little less clean than with 4 stems. With many
   stems, scroll the list of stems to see them all.
6. **Each stem**: beside each stem, choose what happens to it:
   - **Replicate**: Spinus turns it into notes on a new channel, played by the sound you choose beside it
     (see below).
   - **Add as audio**: the stem itself goes on a Playlist track of its own, named
     "Vocals stem (<song>)", lined up so that the song's first bar starts on bar 1.
   - **Leave out**: nothing is added for it.

   The drums and the bass start as **Replicate**, the other stems as **Add as audio**. Click **Add to the
   project**: everything chosen is added at once, and one **Ctrl+Z** takes it all away. If something
   cannot be added, nothing is, and the line under the buttons says why ("Nothing was added: ...").

7. **Replicated stems**: each becomes a new channel named after the stem and the song, such as "Bass (<song>)",
   with its own track on the Playlist. The notes are arranged the way a producer would build the song:
   - Spinus finds the song's **sections** by comparing its bars (the harmony and rhythm of the stems) and puts
     a marker at each one on the ruler: Intro, Verse 1, Chorus 1, Verse 2... The busiest part that comes back
     is taken as the chorus, another that comes back as the verse, a part heard once as the intro, the outro
     or a bridge. These are guesses: rename the markers if they are wrong.
   - Each stem's notes become short **patterns**: where a section repeats a loop (drums and bass often repeat
     every 1, 2, 4 or 8 bars), that loop is one pattern placed again and again ("Drums: Verse loop"); a bar that
     differs, such as a drum fill, gets a pattern of its own ("Drums: Verse fill"). The same notes anywhere in
     the song are the same pattern, so a chorus that comes back reuses its patterns: change the pattern once
     and every chorus changes. No note is left out.
   - A stem that holds more than one part, such as two guitars or a piano's chords and its tune, is **split
     by how it is played**: chords and steady playing are the **rhythm** part ("Guitar rhythm (<song>)"), single
     higher, freer lines the **lead** ("Guitar lead (<song>)"), and a lead heard in one section only the
     **solo**. Each part gets its own channel and track, with the same sound. Parts that take turns split well;
     where both play at the same moment the split is rough (notes struck together with a chord stay in the
     rhythm part). When Spinus is not sure, the stem stays one part. Drums, bass and vocals are never split.
   - Spinus also listens to **how each part gets louder, quieter or moves** between left and right over the song
     (fades, swells, drops, pans), smoothed over about a bar, and adds that as **volume and pan automation** for
     its channel, on Playlist tracks of their own ("Guitar volume (<song>)", "Guitar pan (<song>)"). The loud
     parts keep the channel's volume; quieter parts go below it. A part whose loudness hardly changes gets no
     volume curve, and one that stays in one place gets a fixed pan instead of a curve. Each note's own loudness
     is in its velocity. Drums get no curves.
   - Where a part's **tone opens and closes** over the song (a muffled intro that opens up, a filter sweep), by
     an octave or more for the notes it plays, Spinus puts a **Filter** (low pass) on its mixer track and adds a
     **cutoff curve** on a Playlist track of its own ("Guitar filter (<song>)"): open where the part is at its
     brightest, closing where it is duller. This is a rough guess at the effect, not the producer's own settings,
     and the instrument playing the notes has its own tone, so adjust the curve or delete the Filter to taste.

   Melodic stems play on **3x Osc**; the
   drums become steps on a **Drum Machine** (kick, snare, clap, hats, toms, rim, crash and ride on their
   own pads). Every note, hit and curve keeps its moment in the recording, at the song's tempo (and through its
   tempo changes), and snaps to sixteenths, so the notes line up with the stems added as audio.

   **A song played without a click** (a band playing live, most records before the 1990s) speeds up and slows
   down a little all the time. The tempo line then says "(played without a click: choose the timing)", and a
   **Timing** choice appears under it. **Add to the project** waits until you pick one:
   - **Follow the band**: the project's tempo changes a little at every bar, following the band. The notes land
     on the right sixteenths and stay in time with the stems added as audio. The Playlist shows many small tempo
     changes.
   - **One steady tempo**: one tempo (per section, if the song changes tempo). Each note keeps its place in the
     bar, counted on the band's own beats, so the notes are right musically, but the stems added as audio drift
     away from them, up to about a quarter of a second in places.

   The choice is kept with the song for the next time. Swap the instrument for the sound
   you want.

   The drums' hits, and which drum each one is, come from the **Inverse Drum Machine**, a small model
   trained on real drum kits. If you analyzed songs before downloading it, their drums are found again
   with it when you continue. Without it, Spinus uses its own drum finder, which needs no download (it spends
   a few seconds learning Spinus's drum sounds the first time) but hears hi-hats and snares less well.

   When the song has two clearly different sounds of one kind (a tight snare and a big one, say), each
   gets a pad of its own ("snare" and "snare 2"), so you can give them different samples. A drum that only
   sounds different because another drum plays with it (a hi-hat with or without the kick under it) stays on
   one pad. Each pad's loudest hit plays at full strength and the others keep their accents.

   Beside a replicated stem, two lists choose what plays its notes, then how; each stem can have a
   different choice. The second list shows only the ways the chosen sound can play it, and is hidden when
   there is just one.

   For a melodic stem (bass, vocals, guitar, accordion...), the first list, **what plays it**:
   - **Its own phrases (Sampler)**: the stem is cut into **phrases** where it goes quiet (at most 4 bars
     each, on sixteenths) and put into a **Sampler**, one key per phrase (C5, C#5, D5...), with a note
     for each phrase where it was in the song. Play the pattern and you hear the stem again; move, copy or
     delete the notes to rearrange it, or play the phrases from the keyboard. The sounds are saved inside
     the project, like any sample you drop onto the Channel Rack. These are the song's own recordings, so
     there is nothing to tune: there is no second list.
   - Then every instrument Spinus can use, in one list in alphabetical order: **3x Osc** (the default),
     **Surge XT**, **Odin 2** and **OB-Xf** once they are downloaded (Options › Plugins), and every
     instrument plugin the plugin scan found on your computer, Windows plugins included, the same ones as
     in the Browser (effects are not listed). Each instrument is listed once: Surge XT installed by your
     system as well as by Spinus shows only once.

   An instrument you have [taught Spinus](channel-rack.md#learn-this-instrument) (**Learn this instrument...**) gets each note on
   the key that sounds it: a bass that sounds an octave below its keys (Ample Bass P, for example) gets its notes
   an octave up, and no note lands on a switch key or another key that does not play a note; such a note moves
   by octaves onto one that does.

   The second list, **how**:
   - **As is (default sound)**: the notes on a new channel with that instrument as it sounds when added;
     choose a preset in its own window.
   - **Closest preset** (Surge XT, OB-Xf, Odin 2, and your installed instrument plugins): the instrument
     with the preset that sounds most like the stem. Under the stems, a list offers the next closest
     presets: pick one to hear it in place. The preset is set on the new channel's instrument, so it is
     saved with your project; open the instrument's window to change it further. It is a starting point
     to shape by ear, not a copy of the song's sound.

     Which presets:
     - **Surge XT**: every Surge XT preset (about 3,000), including your own patches in
       Documents/Surge XT/Patches.
     - **OB-Xf**: its 488 factory patches, which Spinus downloads with it, and your own in
       Documents/OB-Xf/Patches.
     - **Odin 2**: its 260 factory presets, which are built into the plugin.
     - **Your installed plugins** (experimental): the presets the plugin shows to programs like Spinus
       (its "programs", or for a CLAP plugin the presets it lists), up to the first 1,000. Placeholder
       names such as "Init", "Default" or "Program 12" don't count. Many plugins keep their presets in a
       browser of their own that Spinus can't see; Spinus finds that out only when it loads the plugin,
       so the choice is offered for every instrument plugin. If a plugin has none Spinus can choose from,
       it plays its own sound and the status line says so after adding ("... has no presets Spinus can
       choose from; it plays its own sound."); Spinus remembers this, and from then on that plugin doesn't
       offer Closest preset (until the plugin is updated, or you give Spinus a folder of its preset files).
       Plugins that keep their presets as files in a folder of their own: add that folder once (right-click
       the instrument's channel in the [Channel Rack](channel-rack.md#preset-files) › **Preset files**),
       and Closest preset chooses from those files. Windows plugins work the same way when they
       show their programs through the bridge; one set to run separately (after a crash) has none Spinus
       can see. **Save your project first:** the plugin plays its presets inside Spinus, so a plugin that
       crashes then closes Spinus with it.

     The first time, Spinus listens to each preset playing a short phrase and keeps what it measured, per
     preset; the status line shows how far it is. For Surge XT that takes a few minutes with a graphics
     card and around a quarter of an hour on the CPU only; OB-Xf's and Odin 2's presets take a few
     minutes on the CPU. **Cancel** stops it and it carries on from there next time. Afterwards only new
     or changed presets are measured (for a plugin, all of its presets again when the plugin is updated).
   - **Tuned to it (slow)** (3x Osc, Surge XT, Odin 2 and OB-Xf): the synth's main settings
     (oscillator shapes and levels, filter, envelopes) are tuned, try after try, until it sounds as close
     as it can to the stem's busiest few seconds playing the same notes. Surge XT starts from the closest
     preset (so it needs CLAP and the presets measured, as above); the others start from their default
     sound. It takes about half a minute per stem; **Cancel** stops tuning and keeps the best so far.
     Expect a good starting point to shape by ear, not a copy: effects, reverb and the mix around the stem
     are not part of the synth. The tuned settings are on the new channel's synth: open its window to see
     them and change them further. Which settings are tuned is set by a
     [synth profile](synth-profiles.md).
   - **Tuned to it (experimental)** (your installed instrument plugins, and other free synths): the same,
     for a synth Spinus has not tried. Spinus picks the settings to tune by their names (cutoff,
     resonance, attack, release, wave, pulse width, detune...) and leaves out volume, tuning, effects and
     switches; you can choose them yourself with a [synth profile](synth-profiles.md). How well it works
     depends on the plugin: a synth whose main sound is chosen from a list Spinus cannot see (some keep
     their oscillator type out of reach) only gets closer, not close. A plugin with too few such settings
     plays as it is, and the status line says so after adding ("... has no settings Spinus can tune; it
     plays its own sound."). **Save your project first:** the plugin is tuned inside Spinus, so a plugin
     that crashes while it is being tuned closes Spinus with it.

   For the drums, the first list:
   - **Drum Machine** (the default), with the second list:
     - **Synth Kit**: the steps play Spinus's own kit.
     - **Closest drum samples**: for each of the song's drum sounds, Spinus suggests samples that sound
       like it, from its own Synth Kit and from a folder of yours (click **Drum samples...** under the
       drums' row to choose it; subfolders are searched, sounds up to 3 seconds long, and Spinus remembers
       the folder). The closest one goes on the pad, and a list per drum sound offers the next four. The
       first time, Spinus listens to the samples once and keeps what it measured (it needs CLAP).
   - **Its own hits (Drum Machine)**: each pad gets the song's clearest hit of that drum (its kick, its
     snare...).
   - **A drum plugin's kit** (BFD Player, a drum sampler...): your drum kits the
     [sound index](sound-index.md) has measured (a kit you saved with [Save a sound](sound-index.md#save-a-sound) counts)
     and plugins whose role you set to drums. Each drum goes to the key that plays it in that kit, as the index
     heard it; for a plugin it hasn't measured, the General MIDI drum keys (kick 36, snare 38, closed hat 42...).
     The kit you saved is loaded on the new channel. A drum plugin that plays nothing until a kit is loaded
     needs such a saved sound.

Everything is kept in the project's `cache` folder: analyzing the same song again is instant.

Notes are found best on a clean single part (a bass line, a lead vocal). Chords and busy mixes give more
wrong notes: treat the result as a sketch to correct in the Piano Roll. On the bass stem, Spinus checks each
note's octave (a bass's low notes are easily heard an octave too high) and leaves out the overtones heard as
notes of their own. In a fast song, notes as short as a 16th are kept. Drums work best on a clear drum
stem: kick, snare and hi-hats are found well, crash and ride cymbals poorly. Very fast double bass drum
playing, heavily processed drums or sounds unlike a drum kit may be missed or land on the wrong pad.

If something goes wrong, the line under the buttons says what. Hover over it to read a long message in
full, and right-click it and choose **Copy message** to paste it into a bug report. The same works in the
Automixer, the analysis engine window and the AI settings.

**Also measure its style** (beside **Separate**, ticked at first): once the stems are there, Spinus also measures
the song's sections, chords per bar, drum groove, loudness and each part's range. That takes a minute or two more (it listens for the notes of every
stem), the line under the buttons says how far it is, and **Cancel** stops it and leaves the stems ready. The
style is kept with the song for [coding agents](agents.md#your-analyzed-songs). It is
measured on 6 stems: with 4 stems or many instruments chosen, the song is split into 6 stems as well. Untick it
to only separate the stems.

To analyze songs without the window, see [Spinus from the command line](command-line.md#analyzing-songs).

## A song analyzed before

What the Analyzer finds (tempo, key, the stems, the notes it heard in them and the style) is kept in Spinus's
[saved analyses](#saved-analyses), shared with `spinus --analyze` and coding agents and recognised by the
song's contents, whatever its name or project. When you drop a song that was analyzed before (here, from the
command line or by an agent), the Analyzer says what it has and offers:

- **Continue from the existing analysis**: the tempo, key and stems come back at once, without separating
  again, and notes already found are not listened for again. Stems come back for the same choice of stems:
  **Also measure its style** separates into **6 stems** (with guitar and piano), so choose 6 stems to reuse
  them.
- **Analyze anew**: everything is found again, as for a new song.

**Saved analyses...** (at the bottom) shows how much space this takes, lets you delete stems or whole
songs, and brings a song's analysis back without dropping the song again (**Open in Analyzer**): see
[Saved analyses](#saved-analyses).

## Saved analyses

**Saved analyses...** (at the bottom of the Analyzer) shows every song Spinus has analyzed, how much space each
takes and how much of that is stems, and the total. Stems take most of the space (a four-minute song's four stems
take in the order of 100 MB); what was measured takes a few kilobytes.

- **Open in Analyzer**: brings the selected song's analysis back into the Analyzer. See
  [Open a saved analysis](#open-a-saved-analysis).
- **Delete its stems**: the selected songs' stems go; what was measured stays. If you need them again, the
  song is split again.
- **Delete**: everything kept of the selected songs.
- **Delete all stems**: every song's stems; the measurements stay.
- **Delete everything**: the whole list, and your folders.

Hold Ctrl (or Shift) while clicking to select several songs.

### Open a saved analysis

To work with a song you analyzed before, you don't need to find its file and drop it again. Select the song
(one song) and click **Open in Analyzer**, or double-click it, or right-click it and choose **Open in
Analyzer**. The window closes and the Analyzer shows the song as after **Continue from the existing analysis**:
its tempo, key and stems, with the notes found before, ready for **Use for the song** and **Add to the
project**.

- **Which stems:** the ones the **Stems** box names, if Spinus kept those; otherwise the ones it has. The
  **Stems** box then shows which they are, so nothing is split again by surprise.
- **If the song's file is still where it was** when you last analyzed it, Spinus uses it, and everything works
  as if you had dropped it.
- **If the file was moved, renamed or deleted**, the analysis opens anyway, from what Spinus kept. The line
  with the song's name says "(from Saved analyses, without its file)". You can use the tempo and key, add the
  stems to the project and turn them into notes. **Separate** still switches to another set of stems that
  Spinus kept. What needs the song itself (splitting it into stems Spinus has not kept, finding a tempo or key
  that was not found before, measuring its style) says so: drop the song's file on the Analyzer or click
  **Choose a song...**, and Spinus carries on with it without asking again.
- Songs you analyzed before this button existed open from what Spinus kept, since Spinus did not yet remember
  where their files were. Dropping such a song once makes Spinus remember.
- **If nothing can be opened**, the window says why: the song's stems were deleted and its file is not where
  it was (drop the song into the Analyzer instead; what was measured is kept), the song was analyzed by another
  version of Spinus (analyze it again), or the Analyzer is still working on another song (wait, or click
  **Cancel** there).

### Folders

When the songs pile up, sort them into folders of your own. The folders are on the left, each with how many
songs are in it (counting the folders inside it):

![Saved analyses with folders](images/saved-analyses-folders.png)

- **All songs** lists every song; **Unsorted** the songs in no folder. Every song starts in Unsorted, including
  the songs you analyzed before folders existed, and Spinus never sorts them by itself.
- **New folder** makes a folder inside the folder you are looking at (at the top when you are looking at All
  songs or Unsorted). A folder can hold folders, as deep as you like.
- **Rename** gives the folder you are looking at a new name. To move a folder into another, drag it onto that
  folder; drag it onto **All songs** or **Unsorted** to bring it back to the top.
- **Delete** asks first, then removes the folder you are looking at. Its songs are kept: they move to the folder
  above it (or to Unsorted), and so do the folders inside it. No analysis is ever deleted with a folder.
- **Moving songs:** select them (several with Ctrl or Shift) and drag them onto a folder, or right-click them and
  choose **Move to folder** (with **New folder...** at the end of that menu, which makes one and moves them into
  it). Moving to **Unsorted** takes them out of every folder.
- A folder shows its own songs and the songs of the folders inside it. When a song is not right in the folder
  you are looking at, its folder is shown at the right of its line.
- **Search** (above the list) looks through every folder, by the song's name or its folder's; each song it finds
  says which folder it is in. Tick **Only this folder** to search only the folder you are looking at.

A song you analyze again stays in its folder. Coding agents see the folders too and can sort songs for you
([Your analyzed songs](agents.md#your-analyzed-songs)), and `spinus --songs` gives each song's folder.

Deleting never touches your own audio files, only what Spinus kept. The saved analyses are in Spinus's
settings folder (`~/.config/Spinus DAW/ai/library`), not in your projects. A song kept by an older version
of Spinus is shown as not used, and is analyzed again when you drop it here.

The window also shows how much space the [sound index](sound-index.md) takes, with **Delete the sound
index** (it is made again the next time you click **Update sound index**). If you have
[saved sounds](sound-index.md#save-a-sound), it asks first: **Keep my saved sounds** (they are listened to again
at the next update) or **Delete them too**.

## Sharing with coding agents

A [coding agent](agents.md#your-analyzed-songs) connected to Spinus can read what was measured of the songs
you analyzed: tempo, bars, key, loudness, sections, chords, groove and each part's range. The exact notes and
drum hits stay here unless you tick **Provide full data through MCP** (at the bottom, off at first). Spinus
asks before turning it on: melodies copied from other people's songs can be protected by copyright, and what
an agent reads goes to its AI provider. Untick it to stop sharing them.

## About other people's songs

The analysis and the separation use freely available open-source models made by others; they are not
affiliated with Spinus. Analyzing songs is for study and personal use. If you release music made from
someone else's song, you are responsible for the rights.
