"""The project harness: the music harness's tools on the open project, turning edits into Spinus commands."""

from __future__ import annotations

import copy
import json
from pathlib import Path
from typing import Any

import httpx
import pytest
from test_service import anthropic_reply, collect, make_service

from spinus_ai import project_harness
from spinus_ai.manual import Manual
from spinus_ai.project_harness import Mistake, ProjectHarness, db_to_volume, moved_text, pan_value, pitch_of
from spinus_ai.project_tools import Snapshot, Tools
from spinus_ai.service import load_commands

ROOT = Path(__file__).resolve().parents[2]
EXAMPLE = json.loads((ROOT / "tests/model/files/example-v1.json").read_text())
COMMANDS = load_commands(ROOT / "docs/dev/commands.schema.json")
BAR = 3840


def device(name: str, kind: str, stock_type: str) -> dict[str, Any]:
    return {"name": name, "type": kind, "available": True, "device": {"kind": "stock", "stockType": stock_type}}


DEVICES = [
    device("3x Osc", "instrument", "spinus.3x-osc"),
    device("Sidechain Ducker", "effect", "spinus.ducker"),
    device("Limiter", "effect", "spinus.limiter"),
    device("Hall Reverb", "effect", "bundled.hall"),
]


def song() -> dict[str, Any]:
    """The example project with two sections marked, and a bass and a pad that play."""
    project = copy.deepcopy(EXAMPLE)
    project["settings"]["key"] = {"tonic": 9, "scale": "minor"}
    project["settings"]["timeSignature"] = {"numerator": 4, "denominator": 4}
    project["playlist"]["markers"] = [{"id": 90, "at": 0, "name": "Verse"}, {"id": 91, "at": 4 * BAR, "name": "Chorus"}]
    project["channels"] += [
        {
            "id": 30,
            "name": "Bass",
            "instrument": {"id": 31, "kind": "stock", "stockType": "spinus.3x-osc"},
            "targetInsert": 50,
        },
        {
            "id": 32,
            "name": "Pad",
            "instrument": {"id": 33, "kind": "stock", "stockType": "spinus.3x-osc"},
            "targetInsert": 51,
        },
        {
            "id": 34,
            "name": "Keys",
            "instrument": {"id": 35, "kind": "stock", "stockType": "spinus.3x-osc"},
            "targetInsert": 52,
        },
    ]
    project["mixer"]["inserts"] += [
        {"id": i, "name": n, "effects": [], "sends": [], "sidechainSources": []}
        for i, n in ((50, "Bass"), (51, "Pad"), (52, "Keys"))
    ]
    bass = [{"start": b * 960, "length": 480, "pitch": 33, "velocity": 0.8} for b in range(32)]
    held = [{"start": b * BAR, "length": BAR, "pitch": 69, "velocity": 0.7} for b in range(8)]
    project["patterns"].append(
        {
            "id": 40,
            "name": "Music",
            "length": 8 * BAR,
            "channels": [
                {"channel": 30, "notes": bass},
                {"channel": 32, "notes": held},
                {"channel": 34, "notes": [{**n, "pitch": 71} for n in held]},  # same register as the pad
            ],
        }
    )  # fmt: skip
    project["playlist"]["lanes"].append({"id": 41, "name": "Music"})
    project["playlist"]["clips"].append(
        {"id": 42, "lane": 41, "start": 0, "length": 8 * BAR, "type": "pattern", "pattern": 40, "offset": 0}
    )
    return project


def harness(project: dict[str, Any] | None = None, **extra: Any) -> ProjectHarness:
    return ProjectHarness({"project": project or song(), "devices": DEVICES, **extra})


def valid(steps: list[dict[str, Any]]) -> None:
    """The steps pass the assistant's own checks: known commands, parameters as their schemas say, references
    to earlier steps' results only."""
    tools = Tools(Snapshot({"project": EXAMPLE, "devices": DEVICES}), Manual(None), COMMANDS)
    text, failed = tools.propose({"summary": "x", "steps": steps})
    assert not failed, text


def test_the_song_is_read_with_its_sections_and_parts() -> None:
    h = harness()
    overview = json.loads(h.call("song_overview", {})[0])
    assert [s["name"] for s in overview["sections"]] == ["Verse", "Chorus"]
    assert overview["sections"][1]["bars"] == "5-8"
    assert overview["key"] == "A minor"
    parts = {p["name"]: p for p in overview["parts"]}
    assert parts["Bass"]["role"] == "bass" and parts["Bass"]["plays"] == "1-8"
    text, failed = h.call("read_part", {"part": "bass", "bars": "Chorus"})
    assert not failed and text.startswith("Bass, bars 5-8") and "0 33 2 102" in text


def test_sections_of_the_same_name_are_told_apart_by_number() -> None:
    project = song()
    project["playlist"]["markers"].append({"id": 92, "at": 6 * BAR, "name": "Chorus"})
    h = harness(project)
    assert h.bar_range("Chorus") == (4 * BAR, 6 * BAR)
    assert h.bar_range("chorus 2") == (6 * BAR, 8 * BAR)
    with pytest.raises(Mistake, match="Chorus 2"):
        h.bar_range("Bridge")


def test_writing_a_part_replaces_its_notes_there_through_commands() -> None:
    h = harness()
    text, failed = h.call(
        "write_part", {"part": "Bass", "bars": "5-8", "notes": "0 45 8 110; 8 43 8 90", "loop_bars": 1}
    )
    assert not failed, text
    assert "8 notes in bars 5-8 (a 1-bar pattern played over them)" in text and "16 old ones taken out" in text
    commands = [s["command"] for s in h.steps]
    # The pattern plays only here, so the bass's notes come out of it (its length and clip kept as they were); a new
    # one-bar pattern holds the new ones, played four times on the Playlist.
    assert commands == [
        "pattern.setNotes",
        "pattern.setLength",
        "clip.set",
        "pattern.add",
        "pattern.setNotes",
        "pattern.setLength",
        "lane.add",
        *["clip.addPattern"] * 4,
    ]
    assert len(h.steps[0]["parameters"]["notes"]) == 16  # the verse's bass stays
    assert h.steps[3]["parameters"] == {"name": "Bass 5", "length": BAR}
    assert len(h.steps[4]["parameters"]["notes"]) == 2
    assert [s["parameters"]["start"] for s in h.steps[-4:]] == [4 * BAR, 5 * BAR, 6 * BAR, 7 * BAR]
    valid(h.steps)
    # The working copy follows: the chorus reads as written.
    again = h.call("read_part", {"part": "Bass", "bars": "5"})[0]
    assert again.endswith("0 45 8 110; 8 43 8 90")


def test_a_loop_is_one_short_pattern_reused_and_trimmed_to_fit() -> None:
    h = harness()
    # A 2-bar loop over 5 bars: three clips, the last one bar long.
    assert not h.call("write_part", {"part": "Pad", "bars": "1-5", "notes": "0 A4 32", "loop_bars": 2})[1]
    clips = [s["parameters"] for s in h.steps if s["command"] == "clip.addPattern"]
    assert [(c["start"], c["length"]) for c in clips] == [(0, 2 * BAR), (2 * BAR, 2 * BAR), (4 * BAR, BAR)]
    # The same loop later: the pattern is played again, not made again.
    made = sum(s["command"] == "pattern.add" for s in h.steps)
    assert not h.call("write_part", {"part": "Pad", "bars": "7-8", "notes": "0 A4 32", "loop_bars": 2})[1]
    assert sum(s["command"] == "pattern.add" for s in h.steps) == made
    assert h.steps[-1]["parameters"]["pattern"] == clips[0]["pattern"]
    # Without a loop, one pattern over the bars, as before.
    assert not h.call("write_part", {"part": "Keys", "bars": "1-2", "notes": "0 C5 4"})[1]
    assert h.steps[-1]["command"] == "clip.addPattern" and h.steps[-1]["parameters"]["length"] == 2 * BAR
    valid(h.steps)


def test_parts_go_in_their_familys_group_uncoloured_and_automation_goes_in_the_parts_group() -> None:
    h = harness()
    assert not h.call("add_part", {"name": "Rhythm Guitar", "instrument": "3x osc"})[1]
    assert not h.call("add_part", {"name": "Lead Guitar", "instrument": "3x osc"})[1]
    looks = [s["parameters"] for s in h.steps if s["command"] == "channel.set"]
    assert looks[0]["group"] == looks[1]["group"] == "Guitars"
    assert "colour" not in looks[0] and "colour" not in looks[1]  # nothing coloured unless asked
    assert not h.call("add_part", {"name": "Drums", "instrument": "3x osc", "colour": "#112233"})[1]
    assert h.steps[-1]["parameters"]["colour"] == "#ff112233"
    # Its pattern and Playlist track aren't coloured either.
    assert not h.call("write_part", {"part": "Lead Guitar", "bars": "1-4", "notes": "0 E4 8", "loop_bars": 1})[1]
    assert not any(s["command"] == "pattern.set" for s in h.steps)
    assert not any("colour" in s["parameters"] for s in h.steps if s["command"] == "lane.set")
    # Its automation goes right under its track, in its group; more of it goes on the same track.
    lanes_before = len(h.project["playlist"]["lanes"])
    points = [{"bar": 1, "value": "-12 dB"}, {"bar": 4, "value": "0 dB"}]
    assert not h.call("automate", {"part": "Lead Guitar", "what": "volume", "points": points})[1]
    guitar_lane = next(x for x in h.project["playlist"]["lanes"] if x["name"] == "Lead Guitar")
    grouped = h.steps[-2]
    assert grouped["command"] == "lane.set" and grouped["parameters"] == {
        "lane": grouped["parameters"]["lane"],
        "group": guitar_lane["id"],
    }
    assert h.steps[-1]["command"] == "lane.move"
    lanes = [x["name"] for x in h.project["playlist"]["lanes"]]
    assert lanes.index("Lead Guitar volume") == lanes.index("Lead Guitar") + 1
    assert len(lanes) == lanes_before + 1
    assert not h.call("automate", {"part": "Lead Guitar", "what": "volume", "points": points})[1]
    assert h.steps[-1]["command"] == "clip.addAutomation" and "lane" in h.steps[-1]["parameters"]
    valid(h.steps)


def test_a_shared_pattern_is_copied_before_its_notes_change() -> None:
    project = song()
    project["playlist"]["clips"].append(
        {"id": 43, "lane": 41, "start": 8 * BAR, "length": 4 * BAR, "type": "pattern", "pattern": 40, "offset": 0}
    )
    h = harness(project)
    assert not h.call("write_part", {"part": "Bass", "bars": "1-2", "notes": "0 40 4"})[1]
    assert h.steps[0] == {"command": "clip.makeUnique", "parameters": {"clip": 42}}
    assert h.steps[1]["parameters"]["pattern"] == "$1.pattern"
    valid(h.steps)


def test_motifs_are_placed_repeated_moved_and_varied() -> None:
    h = harness()
    assert not h.call("motif", {"name": "hook", "notes": "0 C5 4; 4 E5 4; 8 G5 8", "bars": 1})[1]
    text, failed = h.call("place_motif", {"part": "Keys", "motif": "hook", "at_bar": 5, "times": 2, "transpose": 2})
    assert not failed, text
    assert h.call("read_part", {"part": "Keys", "bars": "6"})[0].endswith("0 62 4 100; 4 66 4 100; 8 69 8 100")
    valid(h.steps)


def test_a_new_part_and_a_bridge_inserted_after_a_bar() -> None:
    h = harness()
    assert not h.call(
        "add_part", {"name": "Strings", "instrument": "3x osc", "preset": "String Pad", "family": "Orchestra"}
    )[1]
    assert not h.call("write_part", {"part": "Strings", "bars": "5-8", "notes": "0 57 64"})[1]
    text, failed = h.call("insert_bars", {"after_bar": 4, "bars": 4, "name": "Bridge", "copy_from": "Verse"})
    assert not failed, text
    moved = [s for s in h.steps if s["command"] == "clip.set"]
    assert moved and all(s["parameters"]["start"] >= 8 * BAR for s in moved)
    assert any(s["command"] == "clip.split" and s["parameters"]["at"] == 4 * BAR for s in h.steps)
    assert {"command": "marker.set", "parameters": {"marker": 91, "at": 8 * BAR}} in h.steps
    assert any(s["command"] == "marker.add" and s["parameters"]["name"] == "Bridge" for s in h.steps)
    sections = json.loads(h.call("song_overview", {})[0])["sections"]
    assert [(s["name"], s["bars"]) for s in sections] == [("Verse", "1-4"), ("Bridge", "5-8"), ("Chorus", "9-12")]
    valid(h.steps)


def test_automation_effects_sends_and_ducking_in_real_units() -> None:
    h = harness()
    text, failed = h.call(
        "automate",
        {"part": "Pad", "what": "volume", "points": [{"bar": 1, "value": "-24 dB"}, {"bar": 5, "value": "0 dB"}]},
    )
    assert not failed, text
    points = h.steps[-1]["parameters"]["points"]
    assert points[0]["value"] == round(db_to_volume(-24), 4) and points[1]["time"] == 4 * BAR
    assert not h.call("add_effect", {"to": "master", "effect": "limiter", "settings": {"Ceiling": "-1 dB"}})[1]
    assert not h.call("send", {"part": "Pad", "to": "Reverb", "level": "-12 dB"})[1]
    assert not h.call("duck", {"part": "Pad", "source": "Kick", "amount": "40%"})[1]
    valid(h.steps)
    assert "master: no limiter" not in h.call("check", {})[0]


def test_a_delay_send_makes_a_delay_bus_with_spinus_delay_fully_wet() -> None:
    devices = [
        *DEVICES,
        device("Ping Pong Delay", "effect", "bundled.other-delay"),
        device("Spinus Delay", "effect", "spinus.delay"),
    ]
    h = ProjectHarness({"project": song(), "devices": devices})
    text, failed = h.call("send", {"part": "Pad", "to": "Delay", "level": "-14 dB"})
    assert not failed, text
    commands = [(s["command"], s["parameters"]) for s in h.steps]
    assert ("insert.add", {"name": "Delay"}) in commands
    added = next(p for c, p in commands if c == "insert.addEffect")
    assert added["device"] == {"kind": "stock", "stockType": "spinus.delay"}
    assert any(c == "device.setParameters" and p["text"] == {"mix": "100%"} for c, p in commands)
    assert commands[-1][0] == "insert.setSend" and commands[-1][1]["levelDb"] == -14.0
    tools = Tools(Snapshot({"project": EXAMPLE, "devices": devices}), Manual(None), COMMANDS)
    text, failed = tools.propose({"summary": "x", "steps": h.steps})
    assert not failed, text
    # A second send goes to the same bus.
    before = len(h.steps)
    assert not h.call("send", {"part": "Bass", "to": "Delay", "level": "-20 dB"})[1]
    assert [s["command"] for s in h.steps[before:]] == ["insert.setSend"]


def test_a_chorus_is_found_as_a_mode_of_an_effect_and_set_first() -> None:
    kinds = {"FX Type": ["Delay", "Phaser", "Distortion", "Chorus", "Flanger"]}
    fx = {**device("Surge XT Effects", "effect", "bundled.surge-xt-effects"), "modes": kinds}
    missing = {**device("Other Effects", "effect", "bundled.other"), "modes": {"Kind": ["Wobble"]}, "available": False}
    h = ProjectHarness({"project": song(), "devices": [*DEVICES, fx, missing]})
    text, failed = h.call("add_effect", {"to": "Pad", "effect": "chorus", "settings": {"Rate": "0.5 Hz", "Mix": "30%"}})
    assert not failed and "as Chorus" in text, text
    added = next(s["parameters"] for s in h.steps if s["command"] == "insert.addEffect")
    assert added["device"] == {"kind": "stock", "stockType": "bundled.surge-xt-effects"}
    settings = h.steps[-1]["parameters"]["text"]
    assert next(iter(settings.items())) == ("FX Type", "Chorus") and settings["Mix"] == "30%"
    assert h.call("add_effect", {"to": "Pad", "effect": "distortion"})[0].endswith("as Distortion to Pad.")
    assert h.steps[-1]["parameters"]["text"] == {"FX Type": "Distortion"}
    text, failed = h.call("add_effect", {"to": "Pad", "effect": "wobble"})
    assert failed and "not downloaded" in text
    assert h.call("add_effect", {"to": "Pad", "effect": "tremolo"})[1]  # nothing has it
    # By name first: the limiter is Spinus's, not a mode of another effect.
    assert h.call("add_effect", {"to": "master", "effect": "limiter"})[0] == "Added Limiter to Master."
    tools = Tools(Snapshot({"project": song(), "devices": [*DEVICES, fx]}), Manual(None), COMMANDS)
    assert "bundled.surge-xt-effects" in tools.call("find_devices", {"query": "phaser", "type": "effect"})[0]


def test_shaping_a_sound_moves_its_settings_as_they_show() -> None:
    h = harness(
        deviceParameters={
            "31": [
                {"id": "attack", "name": "Attack", "text": "20 ms"},
                {"id": "decay", "name": "Decay", "text": "400 ms"},
                {"id": "sustain", "name": "Sustain", "text": "80%"},
                {"id": "cutoff", "name": "Cutoff", "text": "2.0 kHz"},
            ]
        }
    )
    text, failed = h.call("shape_sound", {"part": "Bass", "words": ["pluckier"]})
    assert not failed, text
    changed = h.steps[-1]["parameters"]["text"]
    assert changed == {"Attack": "4 ms", "Decay": "180 ms", "Sustain": "20 %"}
    assert h.call("shape_sound", {"part": "Bass", "words": ["brighter"]})[0].endswith("Cutoff -> 3.2 kHz")
    valid(h.steps)
    assert "didn't send" in h.call("shape_sound", {"part": "Pad", "words": ["darker"]})[0]


def test_a_plugin_with_many_settings_is_read_in_pages_and_by_name() -> None:
    eq = [{"id": f"eq{i}", "name": f"EQ Band {i}", "text": "0 dB"} for i in range(1, 251)]
    amp = [{"id": f"amp{i}", "name": f"Amp {n}", "text": "5"} for i, n in enumerate(["Gain", "Bass", "Treble"])]
    h = harness(deviceParameters={"31": [*eq, *amp]}, deviceParameterCounts={"31": 900})

    first = json.loads(h.call("sound_settings", {"part": "Bass"})[0])
    assert len(first["settings"]) == project_harness.MOST_SETTINGS
    assert first["shown"] == "settings 1-80 of 253" and "start=81" in first["more"]
    assert "900 settings" in first["note"] and "first 253" in first["note"]

    last = json.loads(h.call("sound_settings", {"part": "Bass", "start": 241})[0])
    assert list(last["settings"])[-3:] == ["Amp Gain", "Amp Bass", "Amp Treble"]
    assert last["shown"] == "settings 241-253 of 253" and "more" not in last

    amp_only = json.loads(h.call("sound_settings", {"part": "Bass", "find": "amp"})[0])
    assert amp_only["settings"] == {"Amp Gain": "5", "Amp Bass": "5", "Amp Treble": "5"}
    assert amp_only["shown"] == "settings matching 'amp' 1-3 of 3" and "note" not in amp_only
    assert json.loads(h.call("sound_settings", {"part": "Bass", "find": "band 250"})[0])["settings"] == {
        "EQ Band 250": "0 dB"
    }
    assert json.loads(h.call("sound_settings", {"part": "Bass", "find": "reverb"})[0])["shown"] == (
        "no settings matching 'reverb'"
    )


def test_a_learned_effect_says_what_it_suits_and_what_its_settings_do() -> None:
    project = song()
    squash = {"id": 60, "kind": "plugin", "plugin": {"name": "Bus Squasher", "format": "LV2", "identifier": "urn:sq"}}
    next(i for i in project["mixer"]["inserts"] if i["id"] == 50)["effects"].append({"device": squash})
    learned = {
        **device("Bus Squasher", "effect", "x"),
        "device": {k: v for k, v in squash.items() if k != "id"},
        "goodFor": "glue on drum buses",
    }
    h = ProjectHarness(
        {
            "project": project,
            "devices": [*DEVICES, learned],
            "effectGoodFor": {"60": "glue on drum buses"},
            "deviceParameters": {
                "60": [
                    {"id": "p7", "name": "Param 7", "text": "40 %", "what": "dry to wet"},
                    {"id": "p1", "name": "Thresh", "text": "-12 dB", "what": "where it starts to squash",
                     "safeRange": "-30 dB to -6 dB", "range": "-60 dB to 0 dB", "matters": True},
                    {"id": "p3", "name": "Attack", "text": "10 ms"},
                ]
            },
        }
    )  # fmt: skip
    read = json.loads(h.call("sound_settings", {"part": "Bass", "effect": "Bus Squasher"})[0])
    assert read["goodFor"] == "glue on drum buses"
    assert list(read["settings"]) == ["Thresh", "Param 7", "Attack"]  # what matters first
    assert read["settings"]["Thresh"] == {
        "now": "-12 dB",
        "what": "where it starts to squash",
        "safeRange": "-30 dB to -6 dB",
        "range": "-60 dB to 0 dB",
        "matters": True,
    }
    assert read["settings"]["Attack"] == "10 ms"  # nothing learned of it
    found = json.loads(h.call("sound_settings", {"part": "Bass", "effect": "Bus Squasher", "find": "wet"})[0])
    assert list(found["settings"]) == ["Param 7"]  # found by what it does
    overview = json.loads(h.call("song_overview", {})[0])
    bass = next(i for i in overview["mixer"] if "Bus Squasher" in i["effects"])
    assert bass["goodFor"] == {"Bus Squasher": "glue on drum buses"}
    # Asked for by what it suits, when no effect has that name or mode.
    assert h.call("add_effect", {"to": "Pad", "effect": "tape glue"})[1]  # not every word is in it
    text, failed = h.call("add_effect", {"to": "Pad", "effect": "drum glue"})
    assert not failed and text == "Added Bus Squasher to Pad.", text


def test_the_checks_find_masking_and_a_missing_limiter() -> None:
    issues = harness().call("check", {})[0]
    assert "Keys and Pad, Verse: both held in the same register" in issues
    assert "master: no limiter" in issues


def test_the_checks_say_what_spinus_found_of_instruments_not_playing_what_is_written() -> None:
    found = [
        {"text": "Bass: this sound plays 3 semitones above its keys: write the part 3 semitones lower"},
        {"text": "Bass: 7 notes on keys that do not play notes on its instrument: key 102 (F#8) x7", "bars": [17, 18]},
        {"text": "Keys and Pad, Verse (bars 1-4): a semitone apart for 31% of the time", "bars": [1, 4]},
    ]
    measured = {"tuning": ["Pad sounds 21 cents sharp of the other parts: tune it with its channel's pitch"]}
    h = harness(instrumentKeys={"31": GUITAR_KEYS}, songChecks=found, measured=measured)
    issues = h.call("check", {})[0]
    for each in found:
        assert each["text"] in issues
    assert "Pad sounds 21 cents sharp" in issues
    # Spinus's own check of the keys is the one said: not the harness's shorter one beside it.
    assert "doesn't play as notes" not in issues
    # Only the bars asked for; what is about the whole song stays.
    some = h.call("check", {"bars": "1-4"})[0]
    assert "a semitone apart" in some and "key 102" not in some and "3 semitones above" in some
    # After an edit of its own the song is no longer as Spinus checked it: its findings are left out.
    assert not h.call("write_part", {"part": "Bass", "bars": "1", "notes": "0 52 4"})[1]
    after = h.call("check", {})[0]
    assert "a semitone apart" not in after and "3 semitones above" not in after


def test_a_mistake_changes_nothing_and_says_how() -> None:
    h = harness()
    text, failed = h.call("write_part", {"part": "Bass", "bars": "1", "notes": "zero C5 4"})
    assert failed and "could not be read" in text and not h.steps
    assert h.call("write_part", {"part": "Nobody", "bars": "1", "notes": "0 60 4"})[0].startswith(
        "Not done: there is no part"
    )
    assert "neither bars" in h.call("read_part", {"part": "Bass", "bars": "Solo"})[0]


def test_reading_values() -> None:
    assert pitch_of("C5") == 60 and pitch_of("Eb3") == 39 and pitch_of("60") == 60 and pitch_of("H2") is None
    assert pan_value("30% L") == 0.35 and pan_value("C") == 0.5
    assert moved_text("400 ms", "scale", 0.5, 1.0) == "200 ms" and moved_text("-6 dB", "scale", 0.5, 1.0) is None


async def test_the_assistant_collects_its_edits_into_one_proposal(tmp_path: Path) -> None:
    replies = iter(
        [
            anthropic_reply("", ("song_overview", {})),
            anthropic_reply("", ("add_part", {"name": "Strings", "instrument": "3x Osc", "preset": "String Pad"})),
            anthropic_reply("", ("write_part", {"part": "Strings", "bars": "Chorus", "notes": "0 57 64; 0 60 64"})),
            anthropic_reply("", ("propose", {"summary": "Strings in the chorus"})),
            anthropic_reply("If you apply it, strings hold the chorus's chords."),
        ]
    )
    service = make_service(tmp_path, lambda request: httpx.Response(200, content=next(replies)))
    await service.handle("ai.v1.connections.save", {"name": "A", "provider": "anthropic", "key": "k"}, None)  # type: ignore[arg-type]
    _, updates = await collect(
        service,
        "ai.v1.assistant.ask",
        {
            "conversation": [{"role": "user", "text": "add strings to the chorus"}],
            "context": {"project": song(), "devices": DEVICES},
        },
    )
    final = updates[-1]
    assert final["kind"] == "done", final
    proposals = final["result"]["proposals"]
    assert len(proposals) == 1 and proposals[0]["summary"] == "Strings in the chorus"
    assert [s["command"] for s in proposals[0]["steps"]][:2] == ["channel.add", "device.loadPreset"]
    valid(proposals[0]["steps"])
    assert any(u.get("text") == "Writing a part" for u in updates)


async def test_the_live_interface_gets_the_tools_and_each_calls_steps(tmp_path: Path) -> None:
    service = make_service(tmp_path, lambda request: httpx.Response(500))
    listed, _ = await collect(service, "ai.v1.project.tools", {})
    names = [t["name"] for t in listed["tools"]]
    assert "write_part" in names and all("inputSchema" in t for t in listed["tools"])
    # Each says what it does to the project: only reads, adds, or may replace what was there.
    hints = {t["name"]: t["annotations"] for t in listed["tools"]}
    assert hints["song_overview"]["readOnlyHint"] and hints["check"]["readOnlyHint"]
    assert not hints["add_part"]["readOnlyHint"] and not hints["add_part"]["destructiveHint"]
    assert hints["write_part"]["destructiveHint"] and not hints["write_part"]["readOnlyHint"]
    for overwrites in ("shape_sound", "send", "duck", "bus"):  # they change settings or routing already there
        assert hints[overwrites]["destructiveHint"]
    # Every property of every tool says what it is.
    for t in listed["tools"]:
        for name, prop in t["inputSchema"].get("properties", {}).items():
            assert prop.get("description"), f"{t['name']}.{name}"
    classified = project_harness.READS + project_harness.ADDS + project_harness.REPLACES
    assert sorted(classified) == sorted(names)
    # The manual's search: how-to answers for agents, changing nothing.
    found, _ = await collect(
        service,
        "ai.v1.project.tool",
        {"tool": "search_manual", "arguments": {"query": "sidechain ducking"}, "context": {"project": song()}},
    )
    assert not found["isError"] and found["proposal"] is None and found["text"].startswith("[")

    # The user's kept references (track-creator.json from Spinus 0.2): none, then their names (never their paths) and
    # what they share.
    def style() -> str:
        return str(service.reference_style())

    assert "no reference songs" in style()
    (tmp_path / "config").mkdir(exist_ok=True)
    (tmp_path / "config" / "track-creator.json").write_text(
        json.dumps({
            "references": [{"path": "/home/someone/Music/Night Drive.flac"}],
            "summary": {"plain": ["Tempo: about 100 BPM", "Key: A minor"]},
            "description": "a slow synthwave song",
            "noVocals": True,
        })
    )  # fmt: skip
    said = style()
    assert said.startswith("Reference songs: Night Drive.") and "/home" not in said
    assert "Key: A minor" in said and "a slow synthwave song" in said and "no vocals" in said
    result, _ = await collect(
        service,
        "ai.v1.project.tool",
        {
            "tool": "insert_bars",
            "arguments": {"after_bar": 4, "bars": 2, "name": "Break"},
            "context": {"project": song()},
        },
    )
    assert not result["isError"] and result["proposal"]["summary"].startswith("insert_bars")
    valid(result["proposal"]["steps"])
    looked, _ = await collect(
        service, "ai.v1.project.tool", {"tool": "check", "arguments": {}, "context": {"project": song()}}
    )
    assert looked["proposal"] is None and "no limiter" in looked["text"]


def example_edits() -> dict[str, Any]:
    """Edits on the unchanged example project (3/4, Kick and Surge): the proposal tests/ai/AiTests.cpp applies in
    Spinus, so the steps the harness makes are checked against the real commands too."""
    h = ProjectHarness({"project": copy.deepcopy(EXAMPLE), "devices": DEVICES})
    for name, arguments in [
        ("add_part", {"name": "Pads", "instrument": "3x Osc", "preset": "Warm Pad", "family": "Synths"}),
        ("write_part", {"part": "Pads", "bars": "2-3", "notes": "0 57 12 90; 0 60 12 90", "loop_bars": 1}),
        ("write_part", {"part": "Surge", "bars": "1", "notes": "0 C5 4; 4 D5 4; 8 E5 4"}),
        ("insert_bars", {"after_bar": 2, "bars": 2, "name": "Bridge", "copy_from": "1-2"}),
        (
            "automate",
            {"part": "Pads", "what": "volume", "points": [{"bar": 3, "value": "-18 dB"}, {"bar": 5, "value": "0 dB"}]},
        ),
        ("send", {"part": "Kick", "to": "Reverb", "level": "-14 dB"}),
        ("duck", {"part": "Surge", "source": "Kick", "amount": "40%"}),
    ]:
        text, failed = h.call(name, arguments)
        assert not failed, (name, text)
    proposal = h.take_proposal("Harness edits")
    assert proposal is not None
    return proposal


def test_the_example_proposal_spinus_applies_is_up_to_date() -> None:
    made = example_edits()
    valid(made["steps"])
    stored = json.loads((ROOT / "tests/ai/files/harness-proposal.json").read_text())
    assert stored == made, "run: python -c 'from test_project_harness import write_example; write_example()'"


def write_example() -> None:
    target = ROOT / "tests/ai/files/harness-proposal.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(example_edits(), indent=1) + "\n")


def test_a_part_changes_instrument_keeping_its_notes() -> None:
    project = song()
    project["playlist"]["clips"].append(
        {
            "id": 44,
            "lane": 41,
            "start": 0,
            "length": BAR,
            "type": "automation",
            "target": {"kind": "deviceParameter", "device": 10, "parameterId": "cutoff"},
            "points": [{"time": 0, "value": 0.5}],
        }
    )
    h = harness(project)
    text, failed = h.call("set_sound", {"part": "Surge", "instrument": "3x Osc", "preset": "Reese Bass"})
    assert not failed, text
    assert h.steps[0] == {
        "command": "channel.replaceInstrument",
        "parameters": {"channel": 9, "instrument": {"kind": "stock", "stockType": "spinus.3x-osc"}, "name": "Surge"},
    }
    # The preset is the new instrument's.
    assert h.steps[1] == {"command": "device.loadPreset", "parameters": {"device": "$1.device", "preset": "Reese Bass"}}
    assert "now 3x Osc" in text
    assert not any(c["id"] == 44 for c in h.clips())  # the old instrument's automation went
    valid(h.steps)
    # Only a new instrument, no preset or settings: one step.
    h = harness()
    text, failed = h.call("set_sound", {"part": "Bass", "instrument": "3x Osc"})
    assert not failed and [s["command"] for s in h.steps] == ["channel.replaceInstrument"], text


GUITAR_KEYS = {
    "modes": [
        {
            "name": "Normal",
            "voices": "one",
            "plays": [[40, 91]],
            "playsInWords": "E3 to G7",
            "switches": [{"key": 12, "note": "C1", "what": "palm mute"}],
        },
        {"name": "Strummer", "enter": "the Strummer button", "goodFor": "strummed rhythm", "plays": [[60, 72]]},
    ]
}


def test_notes_go_on_keys_a_learned_instrument_plays() -> None:
    h = harness(instrumentKeys={"31": GUITAR_KEYS})
    overview = json.loads(h.call("song_overview", {})[0])
    parts = {p["name"]: p for p in overview["parts"]}
    assert parts["Bass"]["keys"] == [
        "Normal (one note at a time): plays E3 to G7; switches: palm-mute (C1)",
        "Strummer (strummed rhythm; entered with the Strummer button): plays C5 to C6",
    ]
    assert "keys" not in parts["Pad"]

    # The bass's A1s are below what it plays: check says so.
    issues, _ = h.call("check", {})
    assert "Bass, Verse: 16 notes on keys its instrument doesn't play as notes, e.g. A2" in issues

    # A note below moves up by octaves; a named switch stays where it is, on purpose.
    text, failed = h.call("write_part", {"part": "Bass", "bars": "1", "notes": "0 28 4 100; 4 palm-mute 1 100; 8 50 4"})
    assert not failed, text
    assert "1 notes were on keys 3x Osc doesn't play as notes and moved by octaves onto ones it does" in text
    written = [s for s in h.steps if s["command"] == "pattern.setNotes"][-1]["parameters"]["notes"]
    assert sorted(n["pitch"] for n in written) == [12, 40, 50]
    read, _ = h.call("read_part", {"part": "Bass", "bars": "1"})
    assert "palm-mute" in read


def test_a_part_added_with_a_learned_instrument_keeps_to_its_keys() -> None:
    guitar = {
        "name": "Strings Guitar",
        "type": "instrument",
        "available": True,
        "device": {"kind": "plugin", "plugin": {"name": "Strings Guitar", "format": "VST3", "file": "/x.vst3"}},
        "keys": GUITAR_KEYS,
    }
    h = ProjectHarness({"project": song(), "devices": [*DEVICES, guitar]})
    assert not h.call("add_part", {"name": "Rhythm", "instrument": "Strings Guitar"})[1]
    text, failed = h.call("write_part", {"part": "Rhythm", "bars": "1", "notes": "0 100 4"})
    assert not failed and "moved by octaves" in text
    written = [s for s in h.steps if s["command"] == "pattern.setNotes"][-1]["parameters"]["notes"]
    assert [n["pitch"] for n in written] == [88]


def test_a_chord_mode_is_described_by_its_chord_and_pattern_keys() -> None:
    from spinus_ai.instrument_keys import in_words
    from spinus_ai.project_harness import note_name

    keys = {
        "modes": [
            {"name": "Normal", "plays": [[40, 84]]},
            {
                "name": "Strummer",
                "enter": "the C#6 key",
                "chordKeys": [36, 59],
                "patterns": [{"key": 60, "what": "pattern: SEQ 1"}, {"key": 61, "what": "pattern: SEQ 2"}],
                "special": [{"key": 85, "what": "strum time"}],
            },
            {"name": "Odd", "switches": [{"key": 24, "what": "mute"}]},
            {"name": "Empty"},
        ]
    }
    lines = in_words(keys, note_name)
    assert lines[1].startswith(
        "Strummer (entered with the C#6 key): plays chords held on C3 to B4, played by pressing a pattern key with "
        "each chord: pattern: SEQ 1 (C5), pattern: SEQ 2 (C#5)"
    )
    assert lines[2] == "Odd: no key plays a note by itself; switches: mute (C2)"
    assert lines[3] == "Empty: keys not known"


def test_the_overview_names_the_instruments_the_user_taught_spinus() -> None:
    learned = [{"instrument": "Electric Guitar"}, {"instrument": "Sample Player", "banks": ["Growlybass"]}]
    overview = json.loads(harness(learnedInstruments=learned).call("song_overview", {})[0])
    assert overview["learnedInstruments"] == learned
    # Nothing learned: nothing said.
    assert "learnedInstruments" not in json.loads(harness().call("song_overview", {})[0])


def test_a_kits_named_keys_are_told_with_its_keys() -> None:
    kit = {"modes": [{"name": "Normal", "plays": [[36, 38]], "named": [{"key": 36, "what": "kick"}]}]}
    overview = json.loads(harness(instrumentKeys={"31": kit}).call("song_overview", {})[0])
    keys = {p["name"]: p for p in overview["parts"]}["Bass"]["keys"]
    assert keys == ["Normal: plays C3 to D3; named keys: kick (C3)"]


STRUM_KEYS = {
    "modes": [
        {
            "name": "Normal",
            "plays": [[40, 91]],
            "switches": [
                {"key": 26, "note": "D2", "what": "palm mute", "how": "before the notes; a low velocity mutes more"},
                {"key": 24, "note": "C2", "what": "changes how it plays"},
            ],
        },
        {
            "name": "Strummer",
            "enter": "the Strum Mode toggle",
            "enterKey": 97,
            "chordKeys": [36, 59],
            "patterns": [
                {"key": 60, "note": "C5", "what": "pattern 1"},
                {"key": 61, "note": "C#5", "what": "pattern 2"},
            ],
            "switches": [{"key": 86, "note": "D7", "what": "chord detect on/off"}],
        },
    ]
}


def test_a_part_enters_a_mode_by_its_name_and_plays_that_modes_keys() -> None:
    h = harness(instrumentKeys={"31": STRUM_KEYS})
    # Without entering the Strummer, its chord keys below the playing range move up as any stray note does; a key
    # marked with "!" is written on purpose.
    text, failed = h.call("write_part", {"part": "Bass", "bars": "1", "notes": "0 36 4; 4 C2! 1; 8 palm-mute 1"})
    assert not failed and "1 notes were on keys" in text, text
    written = [s for s in h.steps if s["command"] == "pattern.setNotes"][-1]["parameters"]["notes"]
    assert sorted(n["pitch"] for n in written) == [24, 26, 48]

    # The mode's name is its entering key; with it, the mode's chord and pattern keys stay where they are.
    text, failed = h.call(
        "write_part",
        {
            "part": "Bass",
            "bars": "2",
            "notes": "0 strummer 1; 1 36 14; 1 43 14; 1 pattern-2 14; 15 chord-detect-on/off 1",
        },
    )
    assert not failed and "moved" not in text, text
    written = [s for s in h.steps if s["command"] == "pattern.setNotes"][-1]["parameters"]["notes"]
    assert sorted(n["pitch"] for n in written) == [36, 43, 61, 86, 97]

    # It is in the Strummer from then on (the entering key is in the song): later bars need not enter it again,
    # and check does not call its chord keys stray notes.
    text, failed = h.call("write_part", {"part": "Bass", "bars": "3", "notes": "0 38 16; 0 60 16"})
    assert not failed and "moved" not in text, text
    stray = [line for line in h.call("check", {})[0].splitlines() if "doesn't play as notes" in line]
    assert stray and not any(f"at bar {bar} " in line for line in stray for bar in (1, 2, 3)), stray
