# AutoPhase edit log

## 2026-10-25 - v0.1: first working build

**What it is.** Replaces the old ~/AutoPhase2 (one fixed delay + polarity for the whole track, which
can't work: every bass note needs a different correction). Goes on the bass, kick in the sidechain.

**How it works.**
- Bass -> 7+7-section allpass pair, 90 deg apart from 15 Hz to 18-20 kHz (< 0.18 deg error, per-rate
  tables). Output = cos(t)*I + sin(t)*Q: any rotation, level flat.
- Kick onsets detected in a 240 ms lookahead (on the Focus-filtered kick, so drum-bus snares/hats
  mostly don't trigger). Best angle = atan2 of the kick's correlation with I and Q over Kick Length.
  Raised-cosine glide (40 ms) lands just before the hit; held until the next one.
- Whole bass is rotated. Low-band-only rotation was tried first and rejected: the crossover region
  sums out of phase (full notch at 150 Hz when rotated 180 deg).
- Per-hit hold was chosen over continuous tracking: tracking scored "better than perfect" because it
  was pitch-bending the bass toward the kick (up to 20 Hz).

**Verification.**
- `AutoPhaseDiag`: ALL PASS. Synthetic kick/bass at 44.1/48/96 kHz: locked within 0.04 dB avg /
  0.14 dB worst of the best possible angle per hit (dry: -1.2 avg / -2.8 worst). Angle drift inside a
  hit: 0.000 deg. Level ripple at any angle <= 0.024 dB (20 Hz-18 kHz). LOCK off = bit-exact dry +
  240 ms. Block size 37/512/2048 identical. CPU 0.15% of one core.
- Real audio: "On My Mind" bass stem + 4 Speed Garage kicks on the offbeats: locked within 0.15 dB of
  best on every hit (dry down to -2.2 dB). The song's own drums give ~nothing to gain: its bass is
  sidechain-ducked 10-13 dB under every kick, so they barely overlap.
- auval: AU VALIDATION SUCCEEDED. UI snapshots: 5 states, no layout errors.

**Bugs found + fixed.** Double triggers on a two-bump kick (176 hits on 64 beats) -> one lock per
Kick Length. Analysis window too short (60 ms) aligned the pitch sweep, not the body -> 150 ms default.

**Next.** Sam to try it in Logic on the track with the phase issues (needs the kick routed to the
sidechain). Not yet tested in a real DAW session, Ableton/FL, or on Windows (CI is set up but the repo
isn't on GitHub). Ideas: show the dry-vs-locked waveform overlay; low-latency mode for tracking.

## 2026-10-28 - v0.2: RONE-Sidechain-style rebuild (duck + phase + space, Kickstart-style display)

**Why.** Sam wanted it to look and act like RONE Sidechain (roneaudio.com). Copied the workflow and
layout, not their graphics: still the 99 Hertz Auto palette/knobs.

**Changes.**
- PhaseLock -> Engine (DSP/Engine.*). New DSP/DuckCurve.* (shape, 13 presets, double-buffered LUT).
- DUCK: drawn curve restarts on every kick; onset refined back to the kick's first sample (last
  1 ms quiet stretch); CLICK fade ends exactly on it. Targets Full / Sub (LR4 split) / Band (two LR4
  splits + allpass so the outside parts stay in phase). Rate synced to host tempo (120 fallback).
- PHASE: correlation now weighted by the duck gain (aligns only what you hear). AUTO moves the angle
  inside the closed duck (up to 10 ms) when it is closed >= 2 ms, else the old 40 ms pre-hit glide.
  No information (bass fully ducked over the window) = keep the previous angle. MANUAL = fixed angle.
  Still full-band rotation (RONE rotates the sub only; we measured that notches the crossover).
- SPACE: per hit, FFT of kick vs ducked bass (30 Hz-1 kHz), up to 3 Q4 cuts where both are within
  24 dB of their own peak; gain rides the delayed kick envelope (40 ms release).
- UI 860x610: top bar (Shape menu + Save, Rate, Quantize, Trigger), curve editor with kick/bass
  waveform lanes + playhead, DUCK / PHASE (X-Y scope) / SPACE (cut strip) panels.

**Verification.** `AutoPhaseDiag` ALL PASS (new `--only <group>` flag):
- Phase only: within 0.03 dB avg / 0.12 dB worst of best angle at 44.1/48/96k.
- Under a 100% Pump duck: within 0.21 dB avg / 0.70 dB worst.
- AUTO moves: Step and Pump, 7680 samples of movement, 0 while the bass was audible.
- Duck: silent from the kick's first sample (worst 0.01 ms), no dip before the click, follows the
  curve to 0.0000; Sub: 40 Hz -27.7 dB (LR4 limit an octave under 90 Hz), 1 kHz within 0.009 dB.
- Space: cut at 58.6 Hz for a 55 Hz overlap, -6.5 dB during the kick, -0.12 dB between kicks,
  400 Hz -0.01 dB.
- Flat at any angle, defaults with no kick flat, block sizes identical, 0.33% CPU.
- auval passes; UI snapshots 5 states, no layout errors.

**Bugs found + fixed.** Glide fired before its hit was computed (glideStart defaulted to 0) - phase
lock was doing nothing. Tests: Space meter (narrow float IIR over 1M samples) gave garbage; Sub
check started its max at 0 dB; windows ran past the end of the audio.

**Next.** Sam to try in Logic. Not done: kick-sample drop / follow-the-beat (not chosen), named
shapes can't be deleted in-app (delete the .xml), no undo for curve edits.

## 2026-10-30 - v0.2.1: WAVES view (see the kick and bass line up)

**Asked:** Sam wanted to see the kick and bass as wave lines (not the peak/envelope display) to check the phase lining up.

**Changes**
- Engine: `publishWaves()` runs when each hit reaches the output. It snapshots the hit's Kick Length window in the focus band: kick, bass before the rotation, bass after it at the angle the hit is held at, and the duck gain (512 points). It also computes MATCH before/after: kick vs duck-weighted bass, normalised by the rotation-invariant I/Q energy, which is the same sum `computeHit` maximises.
- UI: new `Source/UI/WaveView.h`, toggled by the CURVE / WAVES pills in the top bar (the choice stays on the processor while the plugin is loaded). Kick is amber; bass before is grey and bass after cyan, both drawn *as heard* (times the duck gain, ducked stretch shaded). Each is scaled to its own peak. MATCH readout top right. Repaints only when a new hit arrives.
- An earlier version drew the un-ducked bass dimmed by the duck. Under the default Pump duck the window was mostly muted and it read as a misleading full-size bass, so I switched to as-heard.

**Verification**
- `AutoPhaseDiag` ALL PASS, including the new `--only waves` group (48 kHz synth, 16 hits): phase only, match -9% -> +24%; Pump duck, -5% -> +25%; phase off, before = after exactly. Every hit is shown.
- auval passes. UI snapshots add `waves_auto` and `waves_phase_off`, with 0 layout issues; the CURVE view is unchanged.

**Known:** On a hit where nothing lines up (both under ~10%), "after" can read a few points under "before". The dry bass isn't exactly one of the rotations, and the test allows -4 points. MATCH is low on the synth because its bass notes differ from the kick's 55 Hz; same-note material scores much higher.

**Next:** Sam to look at WAVES in Logic on his track.

## 2026-11-07 - v0.3: Simple page (one FIX knob, the duck follows the kick)

**Asked:** Sam found the plugin too complicated: "all I want it to do is fix any kick bass relationship". They chose "One knob + Advanced".

**Why this design:** Sam's own stems (Desktop kick.wav / bass.wav, 130 BPM) showed the real problems were duck *timing*, not phase. The first bass came back ~60 ms after the kick ended, leaving a low-end hole of 8-16 dB. The second bass ducked ~25-30 ms late, playing at full level over the kick's attack. On both, every rotation angle was within 0.06 / 0.43 dB of every other. A duck that follows the kick fixes both automatically.

**Changes**
- Engine `autoDuck`: per hit, `computeEnvelope()` takes the focused kick in 1 ms blocks and stores the loudest block from each point onward, normalised to 1 at the peak. That stays at 1 until the kick's body has peaked, then follows its decay without ripple. Gain = 1 - depth * envelope: the bass is silent from the first sample (after a 2 ms fade), stays down until the body peaks, then only ever rises as the kick fades, so there's no gap and no re-ducking. After the 200 ms envelope it finishes over 20 ms. Phase glides inside the duck's quiet stretch, which at part depth is defined as gain < 1 - 0.9*depth.
- New parameters `mode` (Simple/Advanced, default Simple), `fix` (0-100%, default 100) and `subOnly` (default on; Simple splits at 120 Hz). FIX scales duck depth and Space (6 dB * fix); phase is AUTO and on whenever FIX > 0; the window is 200 ms.
- **Bug fix (also Advanced SUB, which was the v0.2 default):** the phase analysis assumed the whole bass was ducked, but SUB passes the part above the split. The analysis now runs the same LR split (`anSplit`) on I/Q/dry and stores ducked and passed parts; heard = pass + gain * ducked. The lock under a SUB duck improved from -0.55 dB average / -1.5 worst to about -0.14 / -0.4 below the best angle.
- UI: Simple page = the WAVES display (larger), a big FIX knob, SUB ONLY with a hint, and a readout ("Bass turned X°, Low end +Y dB"). The ADVANCED/SIMPLE button is in the header, and Advanced is the old layout unchanged. Controls live on two page components.

**Verification**
- `AutoPhaseDiag` ALL PASS. The new `--only simple` group runs at 44.1 and 96 kHz: at FIX 100%/60% the bass sits at 0%/40% from the first sample, is untouched until the 2 ms fade, only rises after the kick (worst dip 0), and is fully back by ~218 ms. Phase lock under the auto duck: FULL -0.18, SUB -0.13 to -0.16 dB average. `lockduck` now covers SUB too (-0.07 to -0.09 average). CPU 0.58% of one core with the defaults.
- auval passes. UI snapshots: the Simple page (no kick, running, FIX 60% full) plus all the Advanced states, with 0 layout issues.

**Known:** The kick detector still allows one hit per 200 ms in Simple, so 1/16 kick rolls above about 75 BPM will skip hits. Old v0.2 sessions open on the Simple page, because `mode` defaults to Simple.

**Next:** Sam to bounce the bass with *no* sidechain and try the Simple page in Logic.

## 2026-11-09 - v0.3.1: pack benchmark, kick detector rewrite, duck follows long kicks

**Asked:** Sam wanted the plugin tested on many kick + bass combos, using their own pack MIDI and audio previews with different syncopation, getting each one as phase-aligned as possible.

**Benchmark** (`AutoPhaseDiag --bench`, scripts in the session scratchpad `bench/`)
- Basses: 195 lines. 106 are audio previews from Speed Garage Vol 1 (bass + reese), Trance Speed Garage Vol 1-3 and UKG/Speed Garage Vol 2 (bass + reese). The other 89 are the same packs' MIDI rendered as a pure sine sub (the most phase-sensitive case).
- Kicks: 8 (9T9, 808 long, 808 short, Tonality 1 and 5, BVKER Linn Big, SG Clubby, Sam's Desktop kick stem).
- Kick patterns: four on the floor, 2-step, pushed, garage skip, and ghost kicks at -10 dB. Every 5th bass also gets a 1/16 fill in its last bar.
- Modes: the Simple page (FIX 100, Sub Only) and phase lock alone.
- For every kick hit, the output with AUTO is compared against the same plugin at 24 fixed rotation angles, so it is scored against the best rotation that hit could have had.

**Results**
- **Phase lock is at the ceiling.** Phase only: on 2,754 caught hits where rotation changes the low end by more than 1 dB, AUTO is within 0.5 dB of the best angle on 99.9%, 0.00 dB below it on average and 0.60 dB at worst. Cancelling hits (kick and bass correlation below -0.1): 19-20% dry, 0.1% with AutoPhase.
- **Kick detection was the weak spot.** Old detector:
  - The Linn kick was caught only 50% of the time on the Simple page. Its room rumble at about -25 dB fired false hits that then locked out the real ones.
  - The long 808 was caught 9% of the time.
  - The short 808 was missed on the pushed pattern.
- **New detector.** A hit is either a 3x rise in 10 ms that reaches within about 15 dB of the kick's peak (`7.5 * thresh`), or a rise of 1.5x over the loudest 1 ms block from 10-40 ms ago that is within 6 dB of the peak; it also has a -70 dBFS floor. Simulated on 5,760 hits it dropped false hits from 849 to 0, and every remaining miss was the long 808. In the plugin benchmark the Linn kick went from 50% to 99.4% caught, with no regressions on matching jobs.
- **The auto duck stopped at 200 ms**, so the bass came back over any longer kick: the long 808 by about 460 ms, the short 808 by 47 ms, Sam's stem by 63 ms. Now, from 25 ms before the hit's envelope ends, the duck follows the kick's live low end (the loudest 1 ms block over the next 25 ms, read from the look-ahead history). It stops looking ahead 3 ms before the next detected kick, falls with an 8 ms release, and only pushes back down on a real new rise of 25% or more, such as a ghost or retrigger under the tail. Measured as the median time per hit where the bass is back while the kick is still loud: long 808 460 -> 1.6 ms, short 808 47 -> 0 ms, Sam's stem 0 ms when measured against its true peak.

**Verification**
- `AutoPhaseDiag` all groups pass, including the new `--only detect` group at 44.1k and 96k: an 808 retriggered while ringing (12/12), a kick with a rumbly tail (16/16, 0 extra) and -10 dB ghost kicks (16/16).
- The full run failed only the CPU check, under Low Power Mode with about 1% CPU available (that check is wall-clock). `--only cpu` alone passes (1.96% in Low Power Mode; 0.41% on an earlier normal run).
- auval passes. AU and VST3 are rebuilt and installed.
- Listening pairs: ~/Desktop/Kick Bass test/Pack benchmark/ (6 combos where the dry pair cancels most, A = before, B = AutoPhase Simple, same loudness).

**Known limits**
- A long 808 (3 s+) retriggered over its own tail is still detected only about 17% of the time: in the low end the new hit starts at the tail's level. The duck now covers it anyway, by following the live tail.
- Buried ghosts (-10 dB, landing on a kick still ringing at -12 dB) aren't separate hits. The live tail keeps the bass partly down under them.
- 1/16 fills: one hit per 200 ms is still the limit, and about 35% of fill hits are caught.
- Kicks whose low end swells slowly (Sam's stem takes about 70 ms to peak) keep the bass fully down until the body peaks. That's the chosen "nothing over the attack" design, which reads as a short dip in kick + bass.

**Next:** Sam to listen to the A/B pairs and try v0.3.1 in Logic.

## 2026-12-20 - v0.4.0: phase only (no duck), LEARN / FIX
Sam: "AutoPhase shouldn't be a sidechain plugin? that's what AutoChain is for" -> phase only. Later: "can auto phase do a learn thing first so it tells you where it already is?" -> LEARN.
- Removed DUCK, SPACE, the curve editor, the Advanced page, DuckCurve, CurveEditor and Meters. The 0.3 code is in commit 04df44d.
- New way to move the angle without being heard: hysteresis of 0.25 dB; moves in a quiet spot (10 ms, at least 15 dB down); otherwise a raised-cosine glide over the gap (up to 150 ms) ending at the onset; back-to-back hits move only for 1.5 dB or more, over 40 ms. Lock-in crossfades at the bass's own angle, then glides. Let-go glides back, then fades. Latency 350 ms.
- NO KICK, AUTO off and AMOUNT 0 are bit-exact passthrough. NO KICK = no kick sound above -80 dBFS for 2 s.
- Sub-3 Hz split: DC was being rotated (each allpass section inverts DC), which gave -0.56 dB on a wobble loop.
- Detector: sharpRise now also needs 1.5x over 10-40 ms ago, which stops a 40 Hz kick's own 5 ms energy ripple re-triggering.
- LEARN: 8 kicks; score is the swing-weighted share of the best-angle gain (swing floored at 3 dB); loss dB; offset and circular spread, both weighted by swing. AFTER ring from the last 8 locked hits. Saved in state (Learn child).
- Tests: 93/93 pass (lock, amount, level, clicks, passthrough, latency, flat, allocations, state incl. 0.3 sessions, blocks, waves, detect, learn, CPU 1.1%). Pack benchmark: 852 combos / 16,524 hits. Bugs found: readout showed radians as degrees; the readout angle was not relative to the dry bass.

## 2026-12-28 - v1.0.0: LEARN free, FIX is the upgrade (7-day trial / key)
Sam (28 Dec, after testing 0.4.0 in Logic: "its great"): LEARN free, FIX paid. Template: AutoDepth 1.0.0 (9829c90).
- Licence: shared hz::Licence (Source/Licence, byte-identical with the other plugins), product id `autophase`, LicenceWatcher.
  `upgraded` gates the engine: `autoOn = auto && upgraded`, so locked = bit-exact passthrough (AUTO off path); LEARN runs
  either way. `fix()` does nothing while locked. Diag/UI builds start upgraded; the lock tests switch it off.
- UI: header pill "UNLOCK FIX: 7-DAY FREE TRIAL" (then the shared TRIAL / LICENSED wording); FIX, AUTO and AMOUNT get an
  orange padlock and open the family ProPanel (Look.h + Widgets.h copied from AutoDepth, panel drawn with
  HardwareLookAndFeel + Barlow/Share Tech fonts). AUTO no longer uses a ButtonAttachment, so a locked click can't
  change the parameter. AMOUNT is an hzui::Dial (locked = click opens the panel, no drag/wheel). Version text from ProjectInfo.
- Build: deployment target moved ABOVE project() (the first release build was 26.5-only; check-mac-binaries caught it),
  static MSVC runtime, options AUTOPHASE_BUILD_TEST / AUTOPHASE_COPY_PLUGIN_AFTER_BUILD, CI JUCE fallback 8.0.13.
  windows.yml + scripts/installer.nsi from AutoDepth (old build-windows.yml, which ran on every push, removed). LICENSE (AGPLv3).
- Tests: AutoPhaseDiag 109/109 (new `--only licence` at 44.1/48k: locked bit-exact at AMOUNT 100/50 and 256 blocks,
  unlocked moves, LEARN same verdict locked, FIX locked does nothing, unlock -> FIX runs, trial ends -> bit-exact within
  0.5 s, licence id). `--only mykey` reports the saved key (never prints it). UI snapshot: 7 new checks (pill visible,
  LEARN free, FIX/AUTO/AMOUNT open the panel without changing anything, unlock -> FIX works), 0 layout issues.
  AUTOPHASE_SNAP_SCALE=2 renders 2x pictures.
- Release: release-mac.sh -> dist/1.0.0/AutoPhase-macos.pkg (7.8 MB), Developer ID, notarised + stapled,
  check-mac-binaries OK (macOS 11, arm64 + x86_64). auval aufx APhs AHrt passes. Installed to ~/Library
  (0.4.0 backed up to _installed-backups/AutoPhase-0.4.0-20261228-1929). Sam's all key copied to autophase.key: unlocks.
- Staged: Desktop/TO CHECK/238 - AutoPhase 1.0 free LEARN paid FIX.
- Next: Sam tests free -> trial -> key in Logic.
