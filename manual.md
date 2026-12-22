# barbie can

A six-voice synth engine after a 1982 polysynth: one oscillator a voice, a sub, a resonant low-pass filter and a wide chorus. Then four ways to bend it and four ways to wear it out. The screen shows three concrete towers, one for each page, that the knobs take apart.

![The brut page](pictures/page-brut.png)

## Put it on a sound

hold `shift` + `T1`

On a synth sound, pick `barbie can` from the engine list. `T1` then shows its page.

> Three sounds come with it: frobisher pad, lake bass and cracks. Their folder shows up after the next restart.

## Three pages

press `blue`

Each press steps to the next page: brut, force, barbi. The page you are on is underlined at the bottom left.

## Brut: the synth

- `blue`: osc, from a pulse at 0 to a saw at 100, both in between
- `ochre`: sub, a square one octave down
- `grey`: filter, the low-pass
- `red`: hpf, the high-pass

## Brut with shift

hold `shift`

- `blue`: pwm, the width of the pulse
- `ochre`: noise
- `grey`: res, the resonance. At the top the filter rings by itself
- `red`: env, how far the filter envelope sweeps the filter. Below 0 it closes it

## Force: bend it

![The force page](pictures/page-force.png)

- `blue`: phase, bends the wave. Past 50 it rings like hard sync
- `ochre`: fold, folds the wave back on itself after the filter. The filter envelope sweeps it
- `grey`: cmos, a stereo drive after the chorus. Mixed in up to 50, driven harder above
- `red`: pan, each note gets its own place from left to right

## Barbi: wear it out

![The barbi page](pictures/page-barbi.png)

- `blue`: vintage, makes each voice a little its own in pitch, filter and pulse
- `ochre`: drops, the sound falls away for a moment
- `grey`: snags, the pitch catches and falls, as on a worn tape
- `red`: dice, each note gets its own attack, decay and release

## Envelope shape

press `grey`

Steps the filter envelope through pluck, med, long and hold. The choice is shown at the bottom right, over a grey line. The volume envelope is the unit's own, on `T2`.

## Chorus

press `red`

Steps through off, I, II and I+II. The choice is shown at the bottom right, over a red line.

## Help

press `help`

A page with the way the sound goes, what every knob does and the clicks. Press `help` again to go back.

## Good to know

- The LFO can move the values, as on any engine
- The force and barbi values, the envelope shape and the chorus are saved with the sound
- It is a heavy engine with six voices sounding. If the unit runs out of time together with other heavy packs, take an effect off or play fewer notes at once
- It needs `base.pack`, which the install page puts on for you
