# Plugins

Spinus loads VST3, CLAP, LV2 and VST2 plugins made for Linux. It can also download a set of free,
open-source plugins for you (Surge XT, Surge XT Effects, LSP Plugins, Dragonfly Reverb, Odin 2, OB-Xf,
PeakEater, Six Sines, TIME-12 and GATE-12; on Windows, those published for Windows): see [Get free plugins](free-plugins.md).

## Where Spinus looks

| Format | Folders |
|---|---|
| VST3 | `~/.vst3`, `/usr/lib/vst3`, `/usr/local/lib/vst3` |
| CLAP | `~/.clap`, `/usr/lib/clap`, `/usr/local/lib/clap`, and folders in `$CLAP_PATH` |
| LV2 | `~/.lv2`, `/usr/lib/lv2`, `/usr/local/lib/lv2` |
| VST2 | `~/.vst`, `/usr/lib/vst`, `/usr/local/lib/vst` |

The free plugins Spinus downloads are kept in `~/.local/share/Spinus DAW/plugins` and are found
automatically; they are not scanned.

## Scanning

Spinus checks each new or changed plugin file in a separate helper program. If a plugin crashes, does
not finish loading within 60 seconds or cannot be loaded at all, Spinus is not affected: the plugin goes on
the **Problem plugins** list with the reason (see [Problem plugins](#problem-plugins) below).

Click **Scan plugins** at the bottom of the [Browser](browser.md) to scan. You can also scan from a
terminal:

```sh
./build/release/spinus --scan-plugins
```

It prints the plugins found and any problem plugins, each with the reason in plain words and the full
message under it. The results are saved in `~/.config/Spinus DAW/` (`plugin-list.xml`,
`problem-plugins.xml`). The next scan only checks new or changed files, and problem plugins whose file
changed.

## Problem plugins

![Problem plugins in the Browser, each with why it did not load](images/browser-problem-plugins.png)

**Problem plugins**, at the bottom of the [Browser](browser.md), lists the plugin files Spinus could not
load: each one's name and format, and why, in plain words. When a scan finds a new one, the list opens by
itself and the line under **Scan plugins** says how many could not be loaded. When there are none, the list
isn't shown at all.

Point at a problem plugin to see its file and the full message in the hint bar. Right-click it for:

- **Why** and **Details**: the reason in plain words, and the full message the plugin's loader gave.
- **Try again**: takes it off the list and scans again at once. Use it after you fixed what was wrong
  (installed a missing library, for example).
- **Try all again**: the same for every problem plugin. **Try all again** is also the last line of the list,
  and in the menu of the **Problem plugins** heading.
- **Show in the file manager**.

Scans skip a problem plugin, so a plugin that crashes doesn't slow every scan down, **until its file
changes**. When you install a new version of a plugin (or the same one rebuilt), the next scan tries it
again by itself: if it loads now, it leaves the list and appears with your other plugins; if it still
doesn't, it stays on the list with the new reason. For a plugin that is a folder (a `.vst3` bundle), Spinus
looks at the newest file inside it.

What the reasons mean:

| Reason | What it means | What you can do |
|---|---|---|
| needs a newer system library (GLIBC_2.43) than this Spinus has | The plugin was built on a newer Linux than the one Spinus runs on. In the Flatpak, that's the Flatpak's own libraries. | Get a build of the plugin made for older systems, or use the native version of Spinus, which uses your computer's libraries. |
| needs a library that isn't available: libfftw3f.so.3 | The plugin uses a library that isn't installed (or, in the Flatpak, that the Flatpak doesn't have). | Install the package that has that library, then **Try again**. |
| was made for another version of a library it uses | A library is there, but not the version the plugin was built for. | Update the plugin or the library. |
| is not a plugin this computer can run | The file is for another system (Windows, macOS, 32-bit) or damaged. | Install the Linux version; Windows plugins go through [Windows plugins](windows-plugins.md). |
| crashed while loading | The plugin crashed while Spinus opened it in the helper program. | Update the plugin; **Try again** after. |
| did not finish loading within 60 s | The plugin hung while it loaded. | The same. A plugin that asks something in a window of its own while it loads may need you to answer it. |

## When a plugin crashes

If Spinus closes unexpectedly because of a plugin, the next start says which one and offers to **run it
in a separate process**. There, if it crashes or stops responding again, only that plugin stops:

- Spinus and the rest of the song keep playing. An effect lets the sound through unchanged; an
  instrument goes silent.
- A message says which plugin stopped. **Reload** starts it again with its settings.
- Until it is reloaded, the Mixer shows the effect as **Stopped** in red (an instrument's name turns red in
  the Channel Rack), and its window closes. To reload it later, right-click it in the Channel Rack or the
  Mixer › **Reload the plugin (Spinus switched it off)**.
- If it stops during an **export**, the export still finishes, but the Export window says which plugin
  crashed and where, for example "Exported, but Surge XT on Lead crashed during the export and is missing from
  the file". The file is made without that plugin's sound. Export again; if it keeps happening, bypass the
  plugin and export without it.

### When a plugin stops answering

A plugin can also go silent without crashing: Spinus asks it something (to load, for a setting's text, for
its settings when you save) and no answer ever comes. Inside Spinus, that freezes Spinus for good, and the
only way out is to end Spinus. In a separate process, Spinus waits only so long, then gives up on that plugin
alone:

| Spinus asked the plugin | It waits |
|---|---|
| to load | 60 seconds |
| for its settings (saving, a preset), or to take them | 30 seconds |
| to get ready to play, or to open its window | 20 seconds |
| anything small (what a setting shows, its delay) | 10 seconds |

After that the plugin is switched off as after a crash, its process is ended, and a message says so with
**Reload**. The song keeps the plugin and its settings. Spinus waits only once: everything else it would
have asked that plugin comes back at once. A plugin that did not answer while it **loaded** is left out
(its slot shows it as missing) and isn't tried again by itself, since every change to the song would wait
for it again; **Reload** tries it. An export that had to go without it says so: "Exported, but <plugin> on
<channel> did not answer while it loaded and is missing from the file."

A plugin that shows a window of its own and waits for you (a registration box) isn't given up on while that
window is on screen: answer it and Spinus goes on. See
[Windows plugins](windows-plugins.md#when-a-plugin-asks-something-in-a-window-of-its-own).

Running separately costs a little more CPU and adds one audio block of delay (Spinus lines up the
rest of the song with it). Playing that instrument live from a keyboard feels that block. Its window
looks and works as before.

You can switch any plugin in or out of a separate process yourself. Right-click it in the
[Channel Rack](channel-rack.md) (an instrument) or the [Mixer](mixer.md) (an effect) and tick **Run in a
separate process (safe from crashes)**. The choice is for the plugin on this computer: it applies in
every project.

Not yet supported in a separate process: sidechain inputs, MIDI a plugin sends out, and more than 32
channels. Plugins needing those run inside Spinus.

## Instruments with many outputs

Some instruments put each part of their sound on an output of its own: DrumGizmo gives each microphone of a
drum kit its own (kick, snare, overheads, room). Spinus mixes them all into the channel's stereo sound, so you
hear the whole kit: an output the plugin calls left goes left, a right one goes right, and any other (a
numbered output, as DrumGizmo's are) goes to the middle. An instrument with a plain stereo output plays as it
always did. Balance the outputs in the plugin itself; sending each to a mixer track of its own is planned.

## When a plugin makes invalid sound

Spinus checks every plugin's sound as it plays. If a plugin sends out broken numbers or something far
louder than any real sound (over +40 dB above full scale: a bug in the plugin), Spinus mutes it for that
moment, so you don't hear a loud crack and the rest of the song keeps playing. It fades back in a tenth of
a second after the plugin behaves again. The bar at the bottom of the window says which plugin it was,
once per session.

A plugin that does this all the time stays silent. Remove it, or tell its makers.

## Plugin windows

Double-click a channel's name in the Channel Rack, or an effect in the Mixer, to open its window.

- The window shows the plugin's own controls. A plugin without its own window gets a simple one with a
  slider for each setting.
- Some LV2 plugins draw their window as a separate window of their own (an "external" window, as the x42
  meters do, such as the Stereo Phase Scope). Spinus opens that window as it is, titled like any other plugin
  window ("Stereo Phase Scope - Master"); closing it with its own close button is the same as closing any
  plugin window. When a plugin has both kinds, Spinus shows the one that sits inside a Spinus window.
- Plugin windows stay above the Spinus main window, but not above other programs.
- A window reopens where you last closed it.
- Removing the instrument or effect closes its window. Reordering effects keeps it open.
- Turning a knob or moving a slider in the window is one undo step: **Ctrl+Z** puts it back where it was
  before you grabbed it. This works when the plugin says when you start and stop dragging, which almost all
  do (VST3 and CLAP plugins and Spinus's own devices); picking a preset in the plugin's own browser is not an
  undo step. While you hold a knob that has automation, your hand wins over the automation until you let go.
- What you change in the window, a preset picked in the plugin's own browser too, is saved with the project
  and is what plays when you open it again, also for settings you had set earlier with Spinus's knobs or the
  assistant.
- The title says what it is and where: for example, "Hall Reverb - 4 Reverb".
