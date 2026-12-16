# Exporting audio (Ctrl+R)

**Ctrl+R** opens **Export audio**. Choose what to export and how, click **Export...**, and pick where to
save. The window shows progress, with **Cancel**, and doesn't lock Spinus: you can keep working, and play
the song, while it exports. Closing the window (or quitting Spinus) cancels the export.

Spinus suggests the project's name for the file, in the project's folder. A project you haven't saved yet
is suggested as `Untitled`, in your Music folder. If there is nothing to export (the playlist is empty,
or the pattern is), the window says so before asking for a file name.

During offline export, Spinus checks the processing delay of LV2 effects before the song starts
so tracks and stems stay in time. This happens automatically.

![Export audio](images/export.png)

| Setting | Choices |
|---|---|
| Export | **The song** (everything in the playlist, from the start to the end of the last clip), or **the current pattern** (once, as pattern mode plays it). |
| Format | **WAV 16-bit** (CD quality, with dither), **WAV 24-bit**, **WAV 32-bit float** (for further mixing), **FLAC** (lossless like WAV, about half the size), **MP3 320 or 192 kbit/s**, **Opus 160 kbit/s** (small files that sound very good), **AAC (M4A) 256 kbit/s** (for Apple devices and some video sites). |
| Sample rate | 44.1 kHz or 48 kHz. |
| At the end | **Let reverbs and echoes ring out** (the usual), **Stop exactly at the end**, or **Loop** (see [Loops](#music-that-repeats-loops)). |
| Stems | Also export **one file per mixer insert**, for mixing elsewhere or sharing parts. |
| Play while exporting | Hear the song while it is exported (see below). |

- After the end of the song, the export keeps going while reverbs, echoes and long notes ring out: at
  least two seconds, and until the sound has died away, at most 15 seconds (an echo that never fades, or
  an instrument that keeps droning, stops there). The file ends a moment after the last sound.
  This is **Let reverbs and echoes ring out**, the usual choice under **At the end**.
- Stems go in a folder next to the main file: exporting `My song.wav` also writes
  `My song stems/01 Drums.wav`, `My song stems/02 Bass.wav` and so on, numbered like the mixer.
- A stem is the insert's own output, with its effects and fader: what that insert plays into the
  Master (or into a bus) during the song, without the master's effects and fader. Inserts with nothing
  playing into them get no stem.
- A reverb or delay insert that other inserts **send** to gets its wet sound in its stem; the inserts
  that send keep only their own (dry) sound in theirs. So the stems of the inserts that play into the
  Master add up to the mix before the Master's effects. An insert that plays into a bus is in its own
  stem and in the bus's too.
- A muted insert's stem is silent, and so is the stem of an insert that only plays into a muted one,
  since you don't hear it either. **Solo** is ignored for stems: with an insert soloed, the main file
  has only what you hear, and the stems still have the whole song (they then take a second pass).
- The stems are made in the same pass as the main file, so exporting with stems takes about as long
  as without.
- If the **Master is muted**, the main file is silent, as with FL Studio: it is what you hear. The
  stems are not affected, since they don't go through the Master.
- Frozen channels and inserts ([Freeze](freeze.md)) are exported from their plugins, so the result is exact.
- Sidechains keep working in stems: if a [Sidechain Ducker](ducker.md) on the bass follows the kick,
  the bass's stem still dips with every kick, but the kick itself is not in it.
- The export sounds the same as playback: instruments and effects keep their settings from when you
  clicked **Export...**. Changes you make while it exports are not in the file (except with **Play while
  exporting**, below).
- If you cancel, or something fails, no half-written files are left behind.
- If files of an earlier export are in the way (its stems, or the file with the format's ending when you
  typed the name without one), Spinus asks before replacing them.
- **MP3** needs the `lame` program and **AAC** needs `ffmpeg`. If one is missing, its choices are greyed
  out and the window says what to install. FLAC and Opus need nothing extra.
  - On Arch Linux: `sudo pacman -S lame` for MP3, `sudo pacman -S ffmpeg` for AAC.
  - On Windows: install LAME (`lame.exe`) or FFmpeg (`ffmpeg.exe`) so that it is on the PATH.
  - The Flatpak version of Spinus comes with `lame`, so MP3 works there. It has no `ffmpeg`, so AAC stays
    greyed out there: use MP3, FLAC or Opus.
- MP3, Opus and AAC files get the project's name as their title tag.
- When it is done, **Show in folder** opens the folder in your file manager.

## Music that repeats (loops)

Music for a game, a menu or a video background plays over and over. Exported the usual way it has a few
seconds of ring-out at the end, so it doesn't repeat in time. Cutting that off makes the reverb stop dead
at the join. **At the end** has two choices for this:

- **Stop exactly at the end:** the file is exactly as long as the song, to the sample. Whatever was still
  ringing is cut off.
- **Loop: mix the ring-out into the start:** the file is exactly as long as the song too, and the reverbs
  and echoes that ring on after the end are mixed into its beginning. Played on repeat, the end runs into the
  start as if the song had been playing all along. Played once, it starts with that ring-out, so use this
  only for music that repeats.

If the song is already loud at its start, the added ring-out can push it over full scale there. Spinus says so
after the export, with how far over: lower the Master by that much and export again (WAV 32-bit float never
clips).

The stems get the same ending as the main file. For a loop without any gap, export **WAV** or **FLAC**: MP3,
Opus and AAC files add a few milliseconds of silence of their own that some players don't skip. **Loop** can't
be combined with **Play while exporting**.

## Play while exporting

Tick **Play while exporting (in real time)** to hear the song as it is saved, the way it would sound
on a recording: Spinus plays it once from the start through your speakers, and what the Master puts out
is saved, with two seconds at the end for reverbs to ring out (none with **Stop exactly at the end**). It
takes as long as the song.

- Changes you make while it plays (moving a fader, turning a knob) are in the file, like a live mix.
  Muting the Master silences the file too.
- It exports the song only, as one file, at your sound card's sample rate (see **Options ›
  Audio settings...**); stems and the sample rate choice are greyed out.
- The song loop and pattern mode are turned off while it plays and come back afterwards.
- **Cancel**, or stopping playback, stops the export; nothing is saved then.
- It needs a working sound card. If the computer is too busy to save the sound as fast as it plays,
  the export stops and says so: export without playing then.
