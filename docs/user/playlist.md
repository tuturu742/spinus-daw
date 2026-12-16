# Playlist (F5)

![The Playlist](images/playlist.png)

The Playlist is your song: patterns placed on tracks. As in FL Studio, tracks are not tied to channels;
any pattern can go on any track. Switch to **song mode** (the PAT/SONG button, or **L**) to play it.

| Action | How |
|---|---|
| Place the current pattern | Click an empty spot. Keep the mouse down and drag to place it. In a new project with no pattern yet, the first click makes **Pattern 1** (one bar long) and places it. |
| Switch to a clip's pattern | Click a pattern clip (with any tool): its pattern becomes the current pattern, as in FL Studio. The pattern list in the top bar, the Channel Rack and the Piano Roll show it, and clicking an empty spot places it. The click still does what the tool does (move, resize, slice, select). In pattern mode, the new current pattern is what plays. Clicking an audio or automation clip leaves the current pattern as it is. |
| Move a clip | Drag it, also onto another track. |
| Change a clip's length | Drag its right edge. A shorter clip plays only the start of the pattern. |
| Delete clips | Right-click a clip, or hold the right button and drag over several: every clip it touches goes. |
| Make a clip unique | **Shift**+right-click a pattern clip › **Make unique**: the clip gets a copy of its pattern of its own ("Verse 2"), so you can change it without changing the pattern's other clips. The copy becomes the current pattern. |
| Select clips | **Ctrl**+drag a box around them (add **Shift** to keep what is already selected), or **Shift**+click clips one by one. **Ctrl+A** selects all, **Escape** or **Ctrl+D** none. Selected clips have a white outline. |
| Move or resize several | Drag one of the selected clips: they all move together, also across tracks. Drag the right edge of a selected clip: they all get longer or shorter by the same amount. A clip that is not selected moves on its own. |
| Drag past what you see | Keep dragging at an edge of the tracks (or past it): the view scrolls that way, faster the further out the mouse is, and the clip, the clip's end or the selection box goes along. |
| Delete the selection | **Delete** (or **Backspace**). |
| Copy, cut, paste | **Ctrl+C** copies the selected clips (pattern, audio and automation clips, with their settings), **Ctrl+X** cuts them. **Ctrl+V** puts them back where they were copied from, or right after them when they are still there. The pasted clips are selected, ready to move. |
| Duplicate | **Ctrl+B** puts the selection again right after itself (rounded up to whole bars). A pattern clip's copy plays the same pattern. |
| Move with the keys | **Shift+Left** / **Shift+Right** move the selected clips a grid step, **Shift+Up** / **Shift+Down** a track up or down. Each press is one undo step. |
| Open a clip | Double-click it: an audio clip opens in [Spinus Tune](spinus-tune.md); an automation clip opens in the [Automation editor](#the-automation-editor). |
| Mute a track | Click the light next to its name. |
| Solo a track | **Ctrl+click** the light (or right-click the track › **Solo**): only soloed tracks play, the others' lights turn grey and the soloed one's turns yellow, like the Mixer's solo buttons. Solo more tracks to hear them together; Ctrl+click again to unsolo. Soloing a group plays everything in it. The song exports as you hear it. |
| Move a track up or down | Drag it by its name, or right-click it › **Move up** / **Move down**. Its clips go with it, and a group moves with the tracks in it. |
| Rename, colour or delete a track | Right-click its name. The track's name is drawn on its colour, and the track itself is faintly tinted with it. Deleting a track also removes its clips. |
| Group tracks | Right-click a track › **Group with the track above** (see [Track groups](#track-groups)). |
| Choose a take | **Alt+click** an audio clip that has other takes at the same time: it plays, they are muted there (see [Takes and comping](audio-tracks.md#takes-and-comping)). |
| Move the song position | Click or drag in the ruler. In pattern mode this moves the playhead too, but Play still starts the current pattern from its beginning: switch to song mode (**L**) to play the song from there. |
| Markers | **Double-click** the ruler to put a marker there ("Marker 1"): a named point to see the song's parts. **Click** a marker to jump to it, **drag** it to move it, **right-click** it to rename or remove it. Its line shows faintly across the tracks. |
| Tempo changes | **Double-click** the bar numbers at the top of the ruler to change the tempo from there: type the new tempo in BPM. A tag such as **140 BPM** marks it. **Click** the tag to change or remove it, **drag** it to move it. The tempo jumps there (gradual changes come later). Patterns, notes and automation stay on their beats; audio clips follow their own setting (see [Audio clips](#audio-clips)). The tempo box at the top is the tempo at the song's start. |
| Insert empty bars | **Right-click** the ruler › **Insert bars before bar N...** and type how many. Everything from that bar on moves later: clips, markers and tempo changes. A clip that lies across the bar is cut there, and its second part moves along. One undo step. (While a part of the song is looped, the right-click stops the looping instead: click again for the menu.) |
| Loop part of the song | Hold the right mouse button and drag across the ruler: song mode then plays that part over and over (it starts there if the position is outside it). The part is shaded across the tracks too. Right-click the ruler to stop looping. |
| Grid | The list next to the tools: bar, beat (the default), 1/2 or 1/4 beat, triplets, or no grid. Hold **Alt** while dragging to place freely. |
| Scroll | Mouse wheel, **Shift**+wheel sideways, or the scroll bars. |
| Zoom | The **−**, **+** and **Fit** buttons next to the grid list (Fit shows the whole song), **Ctrl+=** and **Ctrl+-** or **Page Up** and **Page Down** (**Ctrl+0**: fit), or **Ctrl**+wheel, which zooms around the mouse. **Ctrl+Shift**+wheel makes the tracks taller or shorter. |
| Follow the song | **Follow** next to the zoom buttons: while the song plays, the view turns the page when the song position reaches its edge. On by default; Spinus remembers your choice. |

**Tools** (the buttons at the top, as in the Piano Roll; the keys in brackets pick one when the Playlist is in front):

| Tool | What it does |
|---|---|
| **Draw** (**P**) | Places the current pattern where you click, and moves and resizes clips (the default). |
| **Paint** (**B**) | Drag along a track: the current pattern is placed again and again, one after another, as far as you drag. |
| **Slice** (**C**) | Drag a line down across clips: each clip it crosses is cut in two there (on the grid; **Alt** for anywhere). The second part plays on from the cut. |
| **Select** (**E**) | Drag a box around clips to select them, without holding **Ctrl**. |

- Each clip shows its pattern's name and a small picture of its notes.
- A clip is as long as its pattern (a 3/4 pattern makes a three-beat clip). When the pattern gets longer
  or shorter, its clips follow, except clips whose length you changed by hand.
- Empty tracks below the last one are created the first time you place something on them.
- Every change is one undo step (**Ctrl+Z**), however many clips it touches, including the tracks (and the
  first pattern) it had to create.

## Track groups

Put tracks that belong together (the drums, the synths) in a group, as in FL Studio:

- Right-click a track › **Group with the track above**: it goes under that track, indented. Do the same
  for the next track and it joins the same group. Groups can hold groups.
- Click the arrow next to a group's name to **fold** it: the tracks in it are hidden, and their clips show
  faintly on the group's row, so you can still see the song. The name says how many tracks are hidden.
  Click again to unfold. A selection box picks only clips on the rows you can see. Clips in a folded group
  that are selected anyway (**Ctrl+A**) move in time with the others but stay on their own tracks.
- **Muting** a group mutes everything in it (their lights turn grey). **Soloing** it (Ctrl+click its light)
  plays everything in it and silences the rest.
- **Moving** a group (drag its name, or Move up / Move down) moves the tracks in it too. A track in a group
  moves among the tracks of its group; to move it out, **Ungroup** it first.
- **Ungroup** (right-click a grouped track) takes a track out of its group. Deleting a group's track
  keeps the tracks that were in it.

## Audio clips

Drag audio files (WAV, AIFF, FLAC, Ogg, MP3, Opus, and with ffmpeg installed (`sudo pacman -S ffmpeg`)
also M4A/AAC, WebM, WMA and more) from your file manager onto the Playlist. Each becomes an **audio clip**
where you dropped it, showing its waveform; several files go on tracks one below the other.

Spinus loads files in the background in drop order. You can keep editing. If a file fails, Spinus skips
it and reports the problem in the hint bar. Wait for the clips to appear before saving or exporting.
Opening another project, starting a new one or changing the project folder stops pending imports.
Clips already placed stay in the project where you added them.

- Compressed files (everything but WAV, AIFF and FLAC) are turned into a FLAC file first, which takes a
  second or two for a song. The FLAC is the same sound and is what the project keeps; it is larger than
  an MP3, but plays reliably.
- Each audio clip plays through an **audio track** named after the file, with its own mixer insert. The
  [Audio tracks](audio-tracks.md) panel (**Shift+F6**) lists them, apart from the Channel Rack's
  instruments: use a track's volume and pan there, and its insert's effects in the Mixer.
  Double-click the clip to select its channel and open it in [Spinus Tune](spinus-tune.md#editing-a-vocal-note-by-note)
  (to fix a vocal note by note).
- Move, resize, mute and delete audio clips like pattern clips. Making a clip shorter plays only the start
  of the file.
- Audio plays at its own speed: changing the song's tempo does not stretch it (set its speed instead, below),
  unless the clip is set to **Stretch to tempo** (loops, below).
- **When the tempo changes** (the song's tempo, or a tempo change before or under the clip): right-click the
  clip › **When the tempo changes**:
  - **Fixed in time**: the clip stays at the same second, as it was recorded. For vocals, recordings,
    stems and whole songs. If the song gets slower, the beat moves away from the clip; that is expected.
  - **On its beat**: the clip stays on its bar and beat, and still plays at its own speed. For one-shots,
    chops and risers.
  - **Stretch to tempo**: for loops. The clip stays on its bars and beats and is sped up or slowed down
    to the song's tempo (its pitch stays the same), so a drum loop keeps in time through every tempo
    change. It needs to know the loop's own tempo: Spinus reads it from the file name when it's there
    (`drums_120bpm.wav`, `Bass Loop 92 BPM.flac`), and otherwise takes the song's tempo where the clip
    is. If it's wrong, fix it under **The loop's own tempo**. Choosing it keeps the same audio in the clip.

  **Fixed in time** and **On its beat** play the clip exactly as long as before. New clips longer than
  20 seconds and recorded takes are **Fixed in time**; shorter ones are **On its beat**; a file whose name
  gives its tempo is **Stretch to tempo** (and fits the song's tempo when you drop it in). Projects saved
  before this get the same choice when they open, except that nothing is stretched.
- Audio clips play in song mode only.

### Reverse, pitch and speed

**Shift**+right-click an audio clip (a plain right-click deletes clips):

| Item | What it does |
|---|---|
| **Edit notes (Spinus Tune)...** | Opens the vocal's notes in [Spinus Tune](spinus-tune.md#editing-a-vocal-note-by-note), as a double-click does. |
| **Reverse** | Plays the clip backwards (for reverse cymbals and risers). The waveform turns round too. |
| **Slice at hits** | Cuts the clip at each drum hit or note start it finds (like FL Studio's Chop), so each hit is a clip of its own to move, delete or repeat. The cuts fall just before each hit, not on the grid. One undo step. |
| **Pitch** | Up or down by up to an octave, keeping its length. |
| **Speed** | Half speed to double speed, keeping its pitch. The clip grows or shrinks so the same audio still fits. |
| **Pitch and speed** | **Apart (stretch)**, the default: pitch and speed change separately. **For drums and hits**: the same, keeping drum hits sharp. **Together, like a record (resample)**: faster is higher and higher is faster, as on a turntable. **Off**: as recorded. |

**Alt+drag the end** of an audio clip to stretch it to any length: it plays faster or slower to fill it,
at the same pitch (from a quarter to four times as fast). The clip's name shows what is changed, for
example **Vocal +5 ×1.5** or **◀** when reversed. Each change is one undo step.

- Stretching runs as the song plays, so it is heard at once; each stretched clip uses a little more
  CPU. [Freeze](freeze.md) its track if you have many.
- Reversing makes a reversed copy first: a long clip may be silent for a moment after you reverse it.
- Exports sound the same.

**Your audio stays with the project.** In a saved project, a dropped file is copied into the project's
`audio` folder during import. In a project you have not saved yet, the file is used where it is and copied when
you first save. If a file is missing (for example, deleted outside Spinus, or a project copied from another
computer without its audio), its clip turns red and says "Missing", and opening the project says how many are
missing.

**Finding missing files.** Choose **File › Find missing audio files...** (or right-click a red clip). Pick a
folder: Spinus looks in it and in every folder inside it for files with the same names, copies the ones it
finds into the project's `audio` folder and plays them again (one undo step). It then says how many it found
and which are still missing; choose another folder for those.

## Automation clips

An **automation clip** changes a setting over time: a fade-in, a filter sweep, a volume dip before the drop.

**Make one:** right-click

- a mixer strip's name, and choose **Create automation clip: volume** or **pan**;
- a send's knob in the Mixer, and choose **Create automation clip: send level** (for example, more reverb in the chorus);
- a channel's name in the Channel Rack, for the channel's **volume**, **pan**, any **instrument** setting, or the
  instrument's **pitch wheel**, **mod wheel** or another **MIDI controller** (see
  [Pitch wheel and MIDI controllers](#pitch-wheel-and-midi-controllers));
- an effect in the Mixer's slots, and choose **Create automation clip** and the setting.

**The easy way** (FL's "last tweaked"): move the knob or fader you want to automate, in a plugin's
window, the Mixer or the Channel Rack, then press **Ctrl+Shift+L** or choose **Edit › Create automation
clip for the last moved control**. The menu item names the control and where it is, so you can check it is
the right one. In the right-click menus above, a plugin knob you moved last is also listed first, as **Last
moved: ...**.

In those menus every setting shows its current value next to its name, for example **Cutoff (1.20
kHz)**, which helps to tell the plugin's settings apart.

The clip appears on a new Playlist track named after the setting, as a flat line at the setting's current
value. If an area of the Playlist is selected (right-drag in the timeline above the tracks), the clip fills
exactly that area. If not, it is four bars long and starts where the song position is (the playhead line). The **Automation editor** opens to show it. A flat line changes nothing yet:
shape it first.

Before a setting's first clip and after its last one, the setting is where you leave its knob, and you can
turn it as usual. Between two clips it holds the value the first one ended on, as in FL Studio. While you hold a knob in a plugin's window, the knob
wins even during a clip; let go and the clip takes over again.

A clip plays its line just as it is drawn: flat at its first point's value from the clip's start, and flat at
its last point's value to its end. Make a clip shorter and it stops where its line is at the new end; make it
longer again and the rest of the line comes back. If two clips for the same setting overlap (on different
tracks), the one that starts later plays until it ends; then the other one goes on from where its line is by
then.

### Pitch wheel and MIDI controllers

Many instruments, sampled guitars and basses above all, bend notes with the **pitch wheel** and add vibrato
with the **mod wheel**. Both can be drawn as automation for a channel's instrument, and so can any other
**MIDI controller** (expression, the sustain pedal...): right-click the channel's name in the Channel Rack and
choose **Create automation clip: pitch wheel**, **mod wheel** or **MIDI controller**. In the Piano Roll they are
under **Automate...** as [pattern automation](piano-roll.md#pattern-automation), which is the handier place
for a bend that belongs to one riff.

- **Pitch wheel:** the middle of the lane (0%) is no bend, the top (+100%) is all the way up and the bottom
  (-100%) all the way down. How far that bends is the instrument's own setting, very often two semitones each
  way; look for "pitch bend range" in the instrument's window. Spinus's own 3x Osc and Sampler bend two
  semitones.
- **Mod wheel and other controllers:** 0% to 100%. What they do is up to the instrument.
- After the last clip, the wheel goes back to the middle and a controller to where it rests (0%; volume and
  expression 100%). Between two clips the value holds, as for other automation.
- They work with every kind of instrument (Spinus's own, CLAP, VST3, LV2, VST2 and Windows plugins). An
  instrument that does not listen to a controller ignores it.

### The Automation editor

Double-click an automation clip on the Playlist to edit it in the **Automation editor** (also in
**View › Automation editor**). It shows the clip large, with the bars and beats of the song above and the
setting's real values at the left (for example dB for a volume). Hold the mouse over the curve to see
the time and value there.

| Action | How |
|---|---|
| Add a point | Click an empty spot. Keep the button down and drag to place it. |
| Move points | Drag a point (with every selected point, when it is selected). Press **Shift** while dragging to move it ten times more finely. |
| Bend the curve | Each part between two points has a small diamond in its middle: drag it up or down to curve that part. Double-click the diamond to make it straight again. |
| Type an exact value | Double-click a point and type the value in the units the control shows (for example `-6 dB` for a volume, `35%` for a Ducker's amount, `220 ms` for a release, `1.2 kHz` for a cutoff, or the name of a choice such as `High pass`) and its position as bar.beat.tick (for example `2.3.000`). See [Typing values](mixer.md#typing-values). |
| Delete points | Right-click a point, or hold the right button and drag over several. |
| Select points | **Ctrl**+drag a box around them (add **Shift** to keep the ones already selected), or **Shift**+click. **Ctrl+A** selects all, **Escape** none, **Delete** removes them. |
| Nudge the selection | **Up**/**Down**: 1% (with **Shift**: 0.1%). **Left**/**Right**: one grid step (with **Alt**: the smallest step). |
| Grid | The list next to the tools: bar, beat, down to 1/8 beat, triplets, or no grid. Hold **Alt** to place a point off the grid. |
| Scroll and zoom | Mouse wheel scrolls; **Ctrl**+wheel zooms around the mouse. The **−**, **+** and **Fit** buttons (Fit shows the whole clip), **Ctrl+=**, **Ctrl+-** and **Ctrl+0** zoom too. |
| Follow the song | **Follow**: while the song plays through the clip, the view turns the page to keep the position in sight. |

**Tools:**

| Tool | What it does |
|---|---|
| **Draw** | Adds and moves points (the default). |
| **Line** | Drag from one place to another: a straight ramp between them. The points in between are replaced. |
| **Paint** | Drag to draw the curve freehand, one point per grid step. |
| **Select** | Drag a box around points to select them, without holding **Ctrl**. |

**Shapes** writes a ramp up or down, or a sine, triangle, square or saw wave (every 2 bars down to every
1/4 beat). With two or more points selected, it fills the time between the first and the last selected
point, between their lowest and highest values; otherwise it fills the whole clip from 0 to 100%.

### What a clip moves

An automation clip's label says what it moves and where that is: **Filter (Master): Cutoff** is the
Cutoff of the Filter on the Master, **3 Drums: Volume** the volume of mixer insert 3, **Bass: Pan** the
pan of the Bass channel.

Click an automation clip to select it, and what it moves is outlined in yellow:

- in the **Mixer**, the strip of the insert (for its volume, its pan or one of its effects), and the effect's
  slot while that insert is selected;
- in the **Channel Rack**, the channel (for its volume, its pan or its instrument).

Select several clips to see all their targets. The clip shown in the Automation editor stays outlined while
the editor is open. The outline goes when the clip is no longer selected.

**Shift+right-click** an automation clip for **Show ...**, for example **Show Filter on Master**: it
opens the Mixer with that insert selected, or the Channel Rack with that channel selected, and opens the
device's own window when the clip moves one of its settings.

**On the Playlist itself** you can still drag a clip's points up, down and sideways (hold **Alt** to place
off the grid) and right-click a point to remove it. Move, resize and delete the clip as other clips
(right-click away from the points deletes it).

- Automation clips play in song mode. In pattern mode the settings stay where you left them, except for
  the pattern's own automation (below).
- **A pattern's own automation** plays wherever the pattern is placed, and in pattern mode. Where an
  automation clip on the Playlist moves the same setting, the Playlist's clip wins; before and after it,
  the pattern's line plays again. Where two placed patterns move the same setting at once, the one that
  starts later wins. Draw it in the lane under the
  [Piano Roll](piano-roll.md#pattern-automation); agents write it with `pattern.setAutomation`.
- A setting with steps (a switch, or a choice such as the Filter's Slope) follows the line and takes the
  nearest step, as in FL Studio: on a slope between two points it changes halfway. To change exactly on a
  point, make the line jump there (the **Square** shape, or two points at the same place).
- While automation plays, the Mixer's faders and knobs and the Channel Rack's knobs move with it. In
  pattern mode, or without automation, they show their own setting again.
- Several clips for the same setting can sit one after another; between them the setting holds the last
  clip's final value.
- Every edit is one undo step.
