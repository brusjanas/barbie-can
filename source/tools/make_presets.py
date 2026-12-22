#!/usr/bin/env python3
"""Writes the engine's three bundled sounds (few: each takes one of the unit's 500 sound slots) (JSON beside the recipe). Knobs are raw 0..32767 over each value's range.
The base writes only the unit's own members, so a bundled sound cannot carry the more values (the clicks' choices and
the force page): they start at the recipe's starts (med, chorus I, kybd 60, fold 0, phase 0, cmos 0, vintage 20, 8').
"cracks" is the owner's sound as saved on the unit; barbiecan.cpp (open_cracks) sets its more values when it is opened, and
knows it by its eight knobs: change them in both places."""
import json, os
PACK = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RANGES = [(0, 100), (0, 100), (0, 100), (0, 100), (0, 100), (0, 100), (0, 100), (-100, 100)]
#                    osc sub filter hpf  pwm noise res env     adsr a,d,s,r, mode, porta, bend, volume    octave
SOUNDS = {
    "frobisher pad":  ([50, 30, 45, 0, 40, 0, 25, 20], [9000, 12000, 26000, 9000, 4000, 4800, 6000, 22000], 0),
    "lake bass":      ([0, 70, 25, 0, 20, 0, 45, 55], [64, 8000, 18000, 14000, 6000, 6000, 6000, 26000], 0),
}
for name, (vals, adsr, octave) in SOUNDS.items():
    knobs = [round((v - lo) * 32767 / (hi - lo)) for v, (lo, hi) in zip(vals, RANGES)]
    sound = {"adsr": adsr, "fx_active": False, "fx_params": [10000, 12000, 8000, 16000, 0, 0, 0, 0], "fx_type": "delay",
             "knobs": knobs, "lfo_active": False, "lfo_params": [9280, 32606, 1296, 9200, 0, 0, 0, 0], "lfo_type": "value",
             "name": name, "octave": octave, "op1f_engine": "barbie can",
             "synth_version": 3, "type": "dsynth"}
    with open(os.path.join(PACK, name.replace(" ", "_") + ".json"), "w") as f:
        json.dump(sound, f, separators=(", ", ": "))
        f.write("\n")
CRACKS = {"adsr": [7340, 12224, 8192, 192, 3058, 6336, 13187, 8305], "fx_active": False,
          "fx_params": [6144, 15072, 1638, 9830, 0, 0, 0, 0], "fx_type": "delay",
          "knobs": [15367, 7423, 14905, 21287, 13080, 4228, 654, 16654], "lfo_active": True,
          "lfo_params": [17276, 22085, 1024, 56, 30173, 17683, 30088, 21700], "lfo_type": "random", "name": "cracks", "octave": 0,
          "op1f_engine": "barbie can", "synth_version": 3, "type": "dsynth"}
with open(os.path.join(PACK, "cracks.json"), "w") as f:
    json.dump(CRACKS, f, separators=(", ", ": "))
    f.write("\n")
print("wrote", len(SOUNDS) + 1)
