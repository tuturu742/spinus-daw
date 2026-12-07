# The assistant and AI settings

![The assistant with a proposal](images/assistant.png)

The assistant answers questions about your song and about Spinus, and can propose changes. It never
changes anything by itself: every change comes as a **proposal** with **Apply** and **Reject**.

## AI is off until you turn it on

A new Spinus uses no AI at all: nothing runs, nothing is downloaded and nothing is sent anywhere. To
use the assistant, open **Options › AI...**, tick **Turn on AI features**, and add a connection.

![Options › AI](images/ai-settings.png)

When you ask the assistant something, Spinus sends your question, the layout of your song (channel,
pattern and mixer names, notes, effect names; never audio) and matching parts of this manual to the
connection you chose. Untick **Turn on AI features** at any time: the AI part stops, and your projects
work exactly as before.

**Show experimental features** (below the connections) shows features that are still being worked on and
may change, be slow or not work well. For now that is the [Analyzer](analyzer.md) and the
[Track creator](track-creator.md). It is off at first; tick it and **View › Analyzer (experimental)** and
**View › Track creator (experimental)** appear at once, untick it and they close. Spinus remembers the
choice.

**Wait for an answer** (just above it) is how long Spinus waits when the AI service says nothing: 3 minutes at
first. After that the assistant, **Generate**, **Record idea** and the other AI features stop waiting and say
"No answer from the AI service for 3 minutes. Try again, or raise the time limit in Options > AI." The time
counts from the last thing the service said, so a long job that keeps showing progress (a model download, a
song analysis) is not cut off. Pick a longer time if a slow model or a slow connection needs it, or **No
limit** to wait for ever (**Stop** still ends a wait at once). Spinus remembers the choice.

## Connections

Click **Add...**, choose a provider, and **Save and test**. You can add several and switch between them.

| Provider | What you need |
|---|---|
| **Anthropic (Claude)** | An API key from console.anthropic.com. |
| **OpenRouter** | One key from openrouter.ai for many models (Claude, GPT, open models). OpenRouter reports what each answer cost. |
| **OpenAI-compatible service** | Its address and key. Choose this for an OpenAI key (from platform.openai.com). Spinus talks to OpenAI's own address in OpenAI's newer way (its Responses API), which its newest models need. |
| **Local server** | Nothing leaves your computer and nothing costs money. Needs a model server running on this computer (below). No key. |

- Keys are stored in your system's keyring (the same safe store your desktop uses for Wi-Fi passwords),
  never in projects or settings files. A saved key is not shown again; to change it, add the connection
  again with the new key and remove the old one.
- **Test** checks the address and the key and lists the provider's models. The connection you just added is
  the one selected, so **Test** tests it.
- **A key for another provider:** Spinus can tell Anthropic, OpenRouter and OpenAI keys apart by how they
  start. If you paste one into a connection that sends it elsewhere (an OpenAI key with the Provider left at
  Anthropic, say), it isn't saved, and Spinus says which Provider to choose.
- **Assistant model**: choose the connection in the list, pick a model and click **Use for the
  assistant**. If that connection is down, busy or refuses the key, the assistant tries your other
  connections in the order you added them, and each answer says which model gave it.
- **"Reasoning was turned off for this answer"**: some services don't let a model that thinks before it
  answers (as OpenAI's newest models do) use Spinus's tools through their chat API. Spinus then asks again
  with the model's thinking off, and the assistant says so. The answer still comes, perhaps a little less
  considered. A model that can't stop thinking (gpt-6.1-sol, for example) can't use the tools there at all:
  the assistant says so; add it as a connection to OpenAI's own address (api.openai.com) instead.
- **Pattern generator model**: the Piano Roll's [Generate](piano-roll.md#generate) uses the assistant's
  model, or the one you pick with **Use for patterns**.
- **Used this month**, near the bottom of the window above the Manual search and Analysis engine
  buttons, shows how many tokens (pieces of text) each connection used, and the cost where the provider
  reports it.

### A local model with Ollama

1. In a terminal: `sudo pacman -S ollama` and then `ollama serve` (or enable its service:
   `sudo systemctl enable --now ollama`).
2. Get a model, for example `ollama pull qwen3` (a few GB). Larger models answer better; smaller ones
   answer faster.
3. In **Options › AI...**, click **Find local servers**. Spinus adds Ollama (and a llama.cpp server on
   port 8080, if one runs) and lists its models.

**The context is set for you.** Spinus talks to Ollama through Ollama's own API and tells it how much of
the conversation to keep for each request (at least 16k tokens, more as a conversation grows, up to what
the model allows), so long conversations and the Track creator's AI writer aren't cut off at Ollama's
default. Nothing needs changing in Ollama's settings. Other local servers (llama.cpp, LM Studio) are
asked through the OpenAI-compatible API; set their context length in the server itself.

Local models are good for questions about Spinus and simple changes. For complex requests a large
model (Claude through Anthropic or OpenRouter) does better.

### Manual search with a local model (optional)

To answer "how do I..." questions, the assistant searches this manual. By default it matches words. A
small **embedding model** on your computer lets it also find answers by meaning: "my bass should get
quieter when the kick plays" finds the Sidechain Ducker page even though it never says "duck".

![Manual search](images/manual-search.png)

1. Install what the model needs to run (once): `sudo pacman -S python-onnxruntime-cpu python-numpy`.
   If something is missing, the window says what.
2. In **Options › AI...**, click **Manual search...**.
3. Select **bge-small-en-v1.5** (recommended, 133 MB) and click **Download**. A bar shows the progress;
   **Cancel** stops it. Spinus checks every file it downloads. Each model shows its licence; hover over
   it to see where it comes from, or right-click it and choose **Open its page** to read about it.
4. Click **Use**. The first time, it reads the whole manual (a few seconds). The line above the list says
   "Manual search: keywords and bge-small-en-v1.5" when it is ready.

Other choices:

- **all-MiniLM-L6-v2** is smaller and faster; **bge-base-en-v1.5** answers a little better but is larger.
- **multilingual-e5-small** understands questions in about 100 languages. It also needs the `tokenizers`
  library (AUR: `python-tokenizers`).
- **Your own model**: paste a Hugging Face model link and click **Add**, or click **Add a folder...** and
  pick a folder with `model.onnx` and `vocab.txt` (or `tokenizer.json`). Spinus cannot check these files
  or their license; that is up to you.
- **Keywords only** goes back to matching words. **Remove** deletes a downloaded model (a folder of your
  own is only taken off the list, never deleted).

Downloaded models are kept in `~/.local/share/spinus/models`, shared by all your projects.

The model runs on your computer; nothing is sent anywhere. Downloads come from Hugging Face and only
happen when you click Download or Add.

### The analysis engine

**Analysis engine...** installs PyTorch, which song analysis needs, for your graphics card or the CPU.
See [The analysis engine](analysis-engine.md).

## Asking

Show the assistant with the **Assistant** button (top right) or **Ctrl+Shift+A**. Drag the thin bar on
its left edge to make it wider or narrower. Select text in an answer with the mouse and copy it with
**Ctrl+C** (or right-click › Copy). Type a question and press **Enter** (**Send**). Examples:

- "Why is my kick quiet?"
- "How do I sidechain the bass to the kick?"
- "Add a reverb bus for the snare."
- "Make the hi-hats in the first pattern quieter."
- "Add pads to the chorus."
- "Add a bridge after bar 20."
- "Make the bass pluckier."

The answer appears as it is written; the line under the conversation says what the assistant is doing
("Looking at the project", "Searching the manual"). **Stop** ends an answer early, at once, also when the AI
service doesn't answer at all; you can ask again right away. If it says nothing for 3 minutes, the assistant
stops waiting by itself and says so (see **Wait for an answer** above). If the AI service stops (crashes) while
it answers, the conversation says so, with the service's last words; your next question starts it again.

The buttons above the conversation say what the assistant sees: the **project**, the selected
**channel**, the current **pattern** and the **insert** selected in the Mixer. Click one to leave it out
of your next questions.

## Changing the song

To change your song, the assistant uses Spinus's music tools, the same ones the
[Track creator's AI writer](track-creator.md) composes with, working on your open project:

- **Reading it:** the song's sections (from the Playlist's markers), each part's notes, and each sound's
  settings with the values they show.
- **Writing notes:** a part's notes over some bars, a riff placed again (moved up or down, varied), what plays in
  some bars copied elsewhere.
- **Arranging:** a new part with an instrument and preset; room for a new section ("add a bridge after bar 20"
  moves everything after it later and marks the bridge).
- **Sound and mix:** automation (a fade, a filter sweep), effects with their settings (a chorus, phaser,
  flanger or distortion too, from Surge XT Effects once you have it: "add a chorus to the pad"), sends to a reverb or
  delay, sidechain ducking, buses, and a sound shaped in words: pluckier, punchier, softer, brighter, darker,
  warmer, longer, shorter, wider.
- **Checking:** notes outside the key (a section that changes key on purpose is named once), parts held in the
  same register that mask each other, a muddy low end, sections off the 4-bar phrases, no limiter on the master.
  Also where an instrument may not be playing what is written: notes on keys that a
  [learned instrument](channel-rack.md#learn-this-instrument) doesn't play as notes ("key 102 (F#8) x7 from bar
  17: learned as 'a noise'"), two parts a semitone apart for a fifth or more of a section, and a pitch wheel
  left bent while new notes start or bent under a chord. These describe the song as it was when you asked,
  before the assistant's own edits. They are things to look at, not errors.

Its changes collect into one **proposal** (below): nothing happens to your song until you click Apply.

## Proposals

A proposal lists its steps ("Add channel 'Reverb bus'", "Set send level"). Spinus checks every step on a
copy of your project before showing it; a step that cannot be done is shown with the reason, and the
proposal cannot be applied.

- **Apply** makes all the steps at once. **Ctrl+Z** undoes the whole proposal in one go.
- **Reject** leaves your project as it is. You can tell the assistant what to change and ask again.
- If you edit the project before clicking **Apply**, Spinus checks the proposal again first.

## Notes from the assistant

Ask for music ("write a bass line for the drums", "make the hi-hats busier") and the assistant has the
[pattern generator](piano-roll.md#generate) write it. The notes appear in the Piano Roll as a
[suggestion](piano-roll.md#suggestions), for the channel and pattern they are for: **Accept** or
**Discard** them there. The pattern generator uses its own model if you chose one with **Use for
patterns**.
