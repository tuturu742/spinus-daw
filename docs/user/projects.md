# Projects: new, open, save

A Spinus project is a **folder**, for example `My Song`. Inside it, `My Song.spn` is the project
file: double-click it in your file manager, or pick it in **Open**, to open the project. The folder
also holds every plugin's settings and the audio files the song uses. Keep the whole folder together
when you copy, share or back it up (to send it as one file, zip the folder in your file manager).

When you first save a song, Spinus copies the audio used by both the Playlist and the clip Launcher
into the project's `audio` folder. You can move the whole project without keeping the original recordings
beside it. Different takes with the same name get separate files. If you drop a file from a subfolder
of `audio`, Spinus keeps that path.

## The File menu

| Item | What it does | Shortcut |
|---|---|---|
| **New** | Starts an empty project. | **Ctrl+N** |
| **Open...** | Opens a project: pick its `.spn` file. | **Ctrl+O** |
| **Open recent** | The last 10 projects you opened or saved. | |
| **Save** | Saves the project. A project that was never saved asks for a name and a place first. | **Ctrl+S** |
| **Save as...** | Saves the project in a new folder with the name you type. The audio files it uses are copied along. Spinus will not save into a folder that already holds other files. | **Ctrl+Shift+S** |
| **Export audio...** | See [Exporting audio](export.md). | **Ctrl+R** |
| **Quit** | Closes Spinus. | **Ctrl+Q** |

In the **Open** window, go into the project's folder, pick the `.spn` file and click **Open**. On Linux
the Open and Save windows are your desktop's own file dialog (KDE's, GNOME's), with its places and
bookmarks; see [Troubleshooting](troubleshooting.md#the-file-dialog-doesnt-look-like-my-desktops) if
they aren't.

You can also open a project from a terminal: `spinus "My Song/My Song.spn"`.

While a project opens, Spinus shows a small card in the bottom right corner of the window: **Opening <name>**
with a bar and the plugin it is loading, for example "Loading Surge XT on Lead (3 of 12)". The rest of the window
stays in view, as it was when opening began, until the project is open. Big plugins can take a few seconds
each, so a project with many of them takes a while to open; the bar shows it is still working.
When the bar disappears and you’ve answered any prompts, click **Play** or press **Space** to start
the new project. Press **Space** again or click **Stop** to stop playback.

Every project you open or save is also listed in the [Browser](browser.md#projects) under **Projects**,
with the demo songs and folders of projects you add: double-click one there to open it.

## Missing plugins and audio files

A project opens even when something it uses isn't on this computer, and Spinus shows what is missing:

- A plugin that isn't installed shows as **Missing: <name>** in red, in the [Mixer](mixer.md) or the
  Channel Rack. It stays silent, keeps its settings, and plays again once the plugin is installed.
- An audio file that was moved or deleted: its clip in the [Playlist](playlist.md) turns red with a flat
  line instead of the waveform and **Missing:** before its name, and its track in
  [Audio tracks](audio-tracks.md) shows **Missing:** in red with the file's name. The clip stays silent.

Saving keeps the missing things in the project. Put the audio file back where it was (usually the
project's `audio` folder) and it plays again; reopen the project if it stays silent.

The Sampler, the Drum Machine and the Beat Slicer keep a copy of their sounds inside the project, so their
channels never miss a file, even after the original sample is deleted.

## Unsaved changes

The window title shows the project's name. A **\*** after the name means there are changes you have not
saved. Before New, Open or Quit, Spinus asks whether to save them:

- **Save** saves first (asking for a name if the project is new).
- **Don't save** throws the changes away.
- **Cancel** goes back to your project.

Changing a setting inside a plugin's own window does not add a \*, but Spinus still notices it and asks
before closing.

If Spinus runs out of space while writing a save, it keeps the previously saved files in place.
Free some space or use **Save as...** to save somewhere else. If **Save as...** fails, you can keep
working in the original project with the same audio paths and undo and redo history.
Choose a separate folder for the copy, such as a new folder beside the original project.
If Spinus closes partway through replacing a saved project, it restores the previous save when you
next open it. This includes the destination's checkpoints. Leave any hidden `.spinus-rollback`
folder in place so Spinus can finish recovery.

## Autosave and recovery

Every 2 minutes, if anything changed, Spinus saves a copy of your work in the project's `.autosave`
folder and keeps the newest 10 copies. A project that was never saved is autosaved too.

If a copy fails, **Autosave failed** stays at the bottom of the window with the time of the last
successful autosave in this session, if any. Hover over the message for details. Fix the problem
and click **Retry** to make a recovery copy, or use **Save As...** to save somewhere else.
After a successful retry, use **Save** as usual to keep your changes in the project.

![Autosave warning with Retry and Save As buttons](images/autosave-warning.png)

If Spinus closes unexpectedly (a crash, a power cut), it offers your autosaved work the next time you
start it, or when you open that project again:

- **Recover** opens the autosave. The title shows a \*: save to keep it.
- **Discard** keeps the last version you saved. For a saved project the autosave copies stay in its
  `.autosave` folder. For a project you never saved, Discard deletes them.

## Checkpoints

A checkpoint is a named copy of the whole project, kept inside the project's folder. Make one before you try
something (another mix, a different chorus), and you can come back to it, or compare the two versions, without
saving the song under several names. Checkpoints are in **Edit › Checkpoints**:

| Item | What it does | Shortcut |
|---|---|---|
| **Create new checkpoint...** | Keeps the project as it is right now under the name you type ("Mix A", "Before the new bridge"). The project does not have to be saved for this, but it needs a folder: a project that was never saved must be saved once first. | **Ctrl+Alt+S** |
| **Rename this checkpoint...** | Gives the checkpoint the project is at another name. | |
| **Remove this checkpoint...** | Deletes the checkpoint the project is at, after asking. The project stays as it is; only the kept copy goes. This can't be undone. | |
| **Compare checkpoints...** | Opens a window that lists what differs between two checkpoints (below). | |
| **Switch back** | Goes to the checkpoint you were at before the last switch. Press it again to return: this is the quick way to hear one version against the other. | **Ctrl+Alt+B** |
| *The list of checkpoints* | Every checkpoint with the time it was made, newest first. The one the project is at has a tick. Click another to switch to it. | |

**Switching** opens the checkpoint in place of what is open. If playback was running it carries on from the
same place in the song, so you hear the difference at once; a project with big plugins takes as long to switch
as it takes to open. If the project has changes that are in no checkpoint, Spinus asks first:

- **Create a checkpoint first** keeps them under a name, then switches.
- **Switch without keeping** throws them away.
- **Cancel** stays where you are.

After a switch the title shows a \*: the saved project file is still what you last saved, and **Save** makes
the checkpoint you are at the saved project. Switching clears the undo history. Autosave and crash recovery work
as always.

![The Compare checkpoints window: two checkpoints chosen, the first one playing, and the list of what changed between them](images/compare-checkpoints.png)

**Compare checkpoints** shows two boxes, **From** and **To**: pick two checkpoints, or a checkpoint and **The
project as it is now**. The list below says what changed, grouped by where: the song's tempo and key, each
channel (volume, pan, instrument), each pattern (notes added, removed or changed, per channel), the Playlist's
clips, and each Mixer insert (volume, pan, sends, effects added or removed, effect settings). A setting changed
inside a plugin's own window shows as "settings changed". **Switch to it** beside each box opens that
checkpoint in the project.

### Hearing one against the other, at once

**Listen** beside each box plays that checkpoint's sound without opening it. Click **Listen** on one, then on
the other, and the sound flips to the other version at the same place in the song, with no pause: this is the
way to judge two mixes by ear. The project you have open stays as it is the whole time.

- The first time you listen to a checkpoint, Spinus renders its song in the background, which takes as long
  as an export. The line under the buttons shows the progress, and you can keep working. What is playing
  plays on until the other is ready. After that the checkpoint plays at once, also the next time you open the
  project: the rendering is kept in the checkpoint.
- Keys **1** and **2** play the first and the second, so you can flip without looking. **Space** stops, and so
  does **Listen** on the one playing (it reads **Stop**).
- The slider shows where in the song you are. Drag it to jump.
- Pressing Play on the song stops the listening, and closing the window does too.
- Louder tends to sound better. When two mixes differ in loudness, bring them to about the same level before
  you decide which one you prefer.
- A vocal corrected with Spinus Tune plays corrected only if the checkpoint has the same corrections as the
  open project; otherwise it plays as recorded. Switch to the checkpoint to hear it exactly.

Good to know:

- A checkpoint holds the notes, the arrangement, the mixer and every plugin's settings. The audio files in the
  project's `audio` folder are shared by all checkpoints, not copied.
- Checkpoints live in the project's `checkpoints` folder and travel with it. **Save as...** copies them to the
  new project.
- Plugin settings that are the same in several checkpoints are stored once, so ten mix versions of a song do
  not take ten times the space.
- A checkpoint you listened to keeps its rendering (`mix.flac`, about 10 MB per minute of song) in its folder.
  Removing the checkpoint removes it.
- Two checkpoints of one project can't have the same name.

## A damaged project file

A project file can be damaged, for example cut off by a crash or a full disk while it was saved. Spinus
then opens as much of your work as it can, and tells you what happened:

- **Parts of the file are damaged:** Spinus opens everything it can read and lists what it left out, for
  example "a clip at bar 5 on 'Drums' (its pattern is missing)" or "channel 'Bass'". Routing that feeds
  an insert back into itself is set right the same way: "the send from 'B' to 'A' (it made a feedback loop)".
- **The file can't be read at all** (it is empty or cut off): Spinus opens the project's newest autosave
  instead and says so: "Song.spn was damaged and could not be read; Spinus opened the autosave from
  12 Nov 2026 14:05 instead."
- **Nothing can be read and there is no autosave:** Spinus says why it can't open the project, and your
  current project stays open.

The title shows a \* after a damaged project opens. **Save** to repair it. Nothing is written over the damaged
file until you save, and when you do, Spinus keeps a copy of it beside the project as `Song.spn.damaged`, in
case something you need was in it. You can delete that copy once the song is as it should be.

A project can be open in only one Spinus window at a time; Spinus tells you if it is already open
elsewhere.
