"""Notes from melodic stems: the Basic Pitch port and placing notes on the song's beats.

SPINUS_TEST_BASIC_PITCH=<path of nmp.onnx> also runs the model on a test melody.
"""

from __future__ import annotations

import os
from pathlib import Path

import numpy as np
import pytest

from spinus_ai.transcribe import (
    MIN_NOTE_FRAMES,
    Model,
    bass_line,
    frames_to_time,
    local_maxima,
    notes_from_output,
    place_on_beats,
    resample,
    shortest_note,
    transcribe,
)


def test_local_maxima_are_strict_peaks_in_time() -> None:
    values = np.array([[0.0, 1.0], [0.5, 1.0], [0.2, 0.0], [0.9, 0.3], [0.1, 0.2]])
    rows, cols = local_maxima(values)
    assert sorted(zip(rows.tolist(), cols.tolist(), strict=True)) == [(1, 0), (3, 0), (3, 1)]


def test_a_held_note_with_an_onset_becomes_one_note() -> None:
    frames = np.zeros((120, 88))
    onsets = np.zeros((120, 88))
    frames[10:60, 39] = 0.8  # MIDI 60
    onsets[10, 39] = 0.9
    notes = notes_from_output(frames, onsets)
    assert len(notes) == 1
    start, end, pitch, amplitude = notes[0]
    assert (start, pitch) == (10, 60) and 58 <= end <= 60 and abs(amplitude - 0.8) < 0.01

    # Too short: nothing.
    frames[:] = 0
    frames[10 : 10 + MIN_NOTE_FRAMES - 2, 39] = 0.8
    assert notes_from_output(frames, onsets) == []


def test_frame_times_and_resampling() -> None:
    times = frames_to_time(200)
    assert times[0] == 0.0 and abs(times[86] - 86 * 256 / 22050 + 0.0) < 0.05
    assert len(resample(np.zeros(44100), 44100)) == 22050
    assert len(resample(np.zeros(22050), 22050)) == 22050


def test_notes_follow_the_songs_beats() -> None:
    notes = [
        {"start": 0.0, "end": 0.4, "pitch": 40, "velocity": 0.5},  # before the first downbeat: dropped
        {"start": 0.52, "end": 0.98, "pitch": 43, "velocity": 0.7},
        {"start": 1.51, "end": 1.74, "pitch": 45, "velocity": 0.6},
    ]
    beats = [0.5 + i * 0.5 for i in range(8)]  # 120 BPM from 0.5 s
    placed = place_on_beats(notes, beats, 0.5)
    assert placed == [
        {"start": 0, "length": 960, "pitch": 43, "velocity": 0.7},
        {"start": 1920, "length": 480, "pitch": 45, "velocity": 0.6},
    ]

    # A song that slows down: the note on the fourth beat still lands on beat four.
    slowing = [0.0, 0.5, 1.05, 1.65, 2.3]
    placed = place_on_beats([{"start": 1.66, "end": 2.31, "pitch": 50, "velocity": 0.5}], slowing, 0.0)
    assert placed[0]["start"] == 3 * 960 and placed[0]["length"] == 960


@pytest.mark.skipif(not os.environ.get("SPINUS_TEST_BASIC_PITCH"), reason="needs Basic Pitch's nmp.onnx")
def test_basic_pitch_hears_a_melody() -> None:
    rate = 44100
    melody = [(0.0, 0.5, 60), (0.5, 1.0, 64), (1.0, 1.5, 67), (1.5, 2.5, 72), (2.5, 3.0, 71), (3.0, 4.0, 67)]
    t = np.arange(int(rate * 4.5)) / rate
    audio = np.zeros_like(t)
    for start, end, pitch in melody:
        f = 440 * 2 ** ((pitch - 69) / 12)
        inside = (t >= start) & (t < end)
        tt = t[inside] - start
        audio[inside] += 0.3 * sum(np.sin(2 * np.pi * f * h * tt) / h for h in (1, 2, 3)) * np.exp(-tt * 2)
    notes = transcribe(Model(Path(os.environ["SPINUS_TEST_BASIC_PITCH"])), audio[None, :], rate)
    assert [n["pitch"] for n in notes] == [p for _, _, p in melody]
    assert all(abs(n["start"] - s) < 0.03 for n, (s, _, _) in zip(notes, melody, strict=True))


def test_short_notes_follow_the_tempo() -> None:
    assert shortest_note([]) == MIN_NOTE_FRAMES
    assert shortest_note([i * 0.5 for i in range(9)]) == 7  # 120 BPM: 16ths of 125 ms
    assert shortest_note([i * 0.375 for i in range(9)]) == 5  # 160 BPM: 16ths of 94 ms
    assert shortest_note([i * 1.0 for i in range(9)]) == MIN_NOTE_FRAMES  # 60 BPM: Basic Pitch's own

    # A note with an onset, shorter than Basic Pitch's minimum, is kept when the song is fast.
    frames = np.zeros((120, 88))
    onsets = np.zeros((120, 88))
    frames[10:18, 39] = 0.8
    onsets[10, 39] = 0.9
    assert notes_from_output(frames, onsets) == []
    assert [n[2] for n in notes_from_output(frames, onsets, shortest=5)] == [60]


def _bass(notes: list[tuple[float, float, float]], rate: int, fundamental: float) -> np.ndarray:
    """Plucked notes (start, end, frequency) with overtones; the fundamental at `fundamental` strength."""
    t = np.arange(int(rate * 3)) / rate
    audio = np.zeros_like(t)
    for start, end, f in notes:
        inside = (t >= start) & (t < end)
        tt = t[inside] - start
        tone = fundamental * np.sin(2 * np.pi * f * tt) + sum(np.sin(2 * np.pi * f * h * tt) / h for h in (2, 3, 4, 5))
        audio[inside] += 0.2 * tone * np.exp(-tt * 3)
    return audio


def test_a_bass_line_is_cleaned_up() -> None:
    rate = 22050

    def hz(p: int) -> float:
        return float(440 * 2 ** ((p - 69) / 12))

    # Low E (28) with a weak fundamental, then A (33) with a full one.
    audio = _bass([(0.0, 1.0, hz(28)), (1.0, 2.0, hz(33))], rate, fundamental=0.15)
    heard = [
        {"start": 0.0, "end": 0.95, "pitch": 40, "velocity": 0.6},  # the octave above
        {"start": 1.0, "end": 1.95, "pitch": 33, "velocity": 0.6},
        {"start": 1.01, "end": 1.6, "pitch": 45, "velocity": 0.3},  # its overtone, an octave up
        {"start": 1.02, "end": 1.5, "pitch": 52, "velocity": 0.3},  # an octave and a fifth up
    ]
    cleaned = bass_line(heard, audio[None, :], rate)
    assert [(n["start"], n["pitch"]) for n in cleaned] == [(0.0, 28), (1.0, 33)]
    assert bass_line(cleaned, audio, rate) == cleaned  # again: the same

    # A note at its pitch, nothing below it: kept.
    audio = _bass([(0.0, 1.0, hz(40))], rate, fundamental=1.0)
    assert bass_line([{"start": 0.0, "end": 0.95, "pitch": 40, "velocity": 0.6}], audio, rate)[0]["pitch"] == 40
