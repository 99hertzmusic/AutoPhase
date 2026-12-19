# AutoPhase

Kick-and-bass sidechain tool. Goes on the **bass**; the **kick** goes into its sidechain. Every kick:

- **DUCK** - the drawn curve restarts on the kick (bass silent on its first sample, after a short
  CLICK fade), over the whole bass, just its sub, or a band.
- **PHASE** - the bass is phase-rotated (level and tone untouched) so it adds up with the kick
  wherever the duck lets it through. AUTO only moves while the duck has the bass silent, so you
  never hear it move; MANUAL is a fixed angle.
- **SPACE** - up to three narrow cuts where kick and bass overlap, only while the kick plays.

## Routing
- **Logic:** AutoPhase on the bass channel -> plugin header "Side Chain" -> pick the kick track.
- **Ableton:** AutoPhase on the bass track -> expand the device's sidechain -> Audio From: the kick track.
- **FL Studio:** route the kick mixer track to the bass mixer track as "Sidechain to this track",
  then in AutoPhase's wrapper set its sidechain input to that route.

Latency is 240 ms; every DAW compensates it automatically (don't use it while recording).

## The display
One Rate cycle after the kick: kick on top, bass underneath (grey = before the duck, cyan = as
heard), the duck curve over it with a playhead. Drag a point; drag a line to move a whole level or
step; drag the small circle in a line to bend it; double-click to add/remove a point. QUANTIZE
snaps to 1/16. SHAPE has 13 built-in shapes; SAVE stores yours (~/Library/Application Support/
99Hertz/AutoPhase/Shapes).

## Controls
- **Rate** 1/16 - 1 bar (host tempo). **Trigger** - how quiet a kick can be (vs. the loudest recent one).
- **Duck:** Full / Sub / Band, Depth, Click, Split (Sub) or Low + High (Band).
- **Phase:** On, Auto / Manual, Focus (which frequencies get lined up) or Angle, Kick Length (how much
  of each kick is lined up, and the shortest gap between kicks).
- **Space:** On, Amount (max cut).

## Build / test
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --target AutoPhase_AU AutoPhase_VST3
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag            # self-test, exit 0 = pass
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag --kick kick.wav --bass bass.wav --out dir
                                                                    # your own stems + per-hit phase report
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag --only duck # one test group (lock, lockduck, held,
                                                                    # hidden, duck, space, flat, blocks, cpu)
    tools/ui_snapshot.sh                                            # UI PNGs -> build/ui_snapshots

`analysis/` holds the Python design work: the reference model (`sim.py`, `sim2.py`) and the
90-degree allpass designs (`design_hilbert_digital.py` generates `Source/DSP/QuadratureTables.h`).
