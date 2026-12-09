# AGENTS.md: rules for coding agents working on Spinus DAW

Read `DESIGN.md` before starting any task. It is the source of truth. If your task conflicts with it, stop and open an issue labeled `owner-decision` instead of guessing.

## Non-negotiables

1. **Real-time safety.** On the audio thread: no heap allocation, no locks, no file or network I/O, no logging, no system calls, no Python, no AI. Use lock-free FIFOs to talk to the audio thread. Any change under `src/engine/` or `src/dsp/` must pass the real-time checklist in `docs/dev/realtime-checklist.md`.
2. **Command API only.** Every project change goes through a `Command`. UI code and AI code never mutate the model directly. New commands need: schema entry, undo, tests, and a manual page.
3. **AI proposes, the user decides.** AI features never apply changes without an explicit user Apply. Each applied proposal is one undo step. The one exception is the live interface for outside agents (DESIGN.md §12.12): the user turns it on, and while it is on, a connected agent's changes apply directly, each as an undo step, with the agent shown as connected and its changes undoable as a whole.
4. **The DAW works without AI.** Spinus must start, play, save and export with the `spinus-ai` service missing or crashed.
5. **Licenses.** The project is AGPL-3.0-or-later. Before adding any dependency or model, confirm its license is AGPLv3-compatible and add it to `THIRD_PARTY.md`. No non-commercial (NC) model weights as defaults.
6. **Never commit** API keys, model weights, copyrighted audio, or generated build output.
7. **Everything is reachable by agents.** Every feature of Spinus must also work through the live interface for outside agents (the MCP server, `src/ai/AgentInterface.cpp`, DESIGN.md §12.12): what a user can do, read or choose in the window, a connected agent can do, read or choose with a tool or a command. A pull request that adds or changes a feature adds or changes its tool in the same pull request, with tests, and documents it in `docs/user/agents.md` and `skills/spinus/SKILL.md`. Only the owner makes exceptions; so far: recording from a microphone or MIDI keyboard, and running the Analyzer (agents read saved analyses instead).

## Every pull request

- One task per branch, named `<area>/<short-task>` (e.g. `piano-roll/chord-stamp`).
- Description sections: **What changed**, **Why**, **Tests**, **How to test** (steps the owner can follow on Arch Linux with no programming), and screenshots or a short recording for UI changes.
- CI green: Release build, Debug + AddressSanitizer build, unit tests, `pluginval` for stock plugins, clang-tidy, `pytest`, docs check.
- Docs: update `docs/user/` for anything a user can see, and `DESIGN.md` for any architectural change.
- Agents: say in **What changed** which tool or command reaches the feature through MCP (rule 7).
- Hardware-dependent checks (GPU, audio latency, Windows plugins) go in `tools/owner-checks/` as a script; ask the owner to run it and paste the output.

## Code style

- C++20, JUCE conventions for classes and naming, `clang-format` config at repo root.
- Colours: only from the palette (theme roles, `src/ui/Palette.h`, `ColourMenu`), never a literal colour in UI code; see [docs/dev/colours.md](docs/dev/colours.md).
- Python 3.12, `ruff` + `mypy --strict` for `ai/`.
- Prefer small, testable units. Headless engine tests over UI tests where possible.

## Owner

The owner tests and steers; they do not write code. Write PR descriptions and questions in plain language.
