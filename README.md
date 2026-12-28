# AutoPhase

Phase only. Goes on the **bass**; the **kick** goes into its sidechain as the reference. On every
kick the bass is phase-rotated so it pushes the speaker the same way as the kick, so the low end
adds up instead of cancelling. Nothing is ducked, cut or carved: the bass keeps its level and tone.
Ducking lives in AutoChain.

## How the angle moves without being heard
- Each kick is found in a look-ahead, and the best angle for that hit is worked out over the
  kick's body. The bass is held at that angle for the whole hit.
- **Only when it's worth it.** If the new angle would gain less than 0.25 dB over the angle
  already held, the angle stays put. Looping patterns settle and stop moving.
- **In a quiet spot.** Between the last hit and this one, the plugin finds the quietest 10 ms of
  the bass. If that stretch is 15 dB or more below the bass, the angle moves there in 10 ms.
- **Otherwise slowly.** For a held sub or a long 808, the angle glides over the whole gap (up to
  150 ms) and arrives as the kick starts. 180 degrees over 150 ms is a pitch offset under 5.3 Hz,
  for a moment only (measured worst 8 Hz, on the half-length glide right after locking in).
- **DC and drift below 3 Hz** are kept out of the rotation and added back unchanged.
- **Locking in and letting go.** When it starts, it crossfades to the rotation at the angle that
  sounds like the bass as it was, then glides. When it stops, it glides back to that angle first,
  then crossfades out.

## LEARN
LEARN switches AUTO off, so the bass is untouched while it listens. It then reads the next 8 kicks
and shows where the bass already is:
- **IN PHASE %**: the share of the possible low-end gain already there.
- **Low end lost on the kicks**, in dB vs the best angle.
- **How far the bass is turned**, and how much that varies from hit to hit.
- **A verdict:** ALREADY LINED UP (under 0.5 dB lost), SOME LOSS (0.5-1.5 dB) or BIG LOSS (more than 1.5 dB).

FIX turns AUTO on, and the display then shows BEFORE / NOW. The learned result is saved with the session.

## NO KICK
With no kick on the sidechain (or the kick silent for 2 s), AUTO off, or AMOUNT at 0, the bass
passes through bit-for-bit untouched, delayed only by the latency.

## Routing
- **Logic:** AutoPhase on the bass channel -> plugin header "Side Chain" -> pick the kick track.
- **Ableton:** AutoPhase on the bass track -> expand the device's sidechain -> Audio From: the kick track.
- **FL Studio:** route the kick mixer track to the bass mixer track as "Sidechain to this track",
  then in AutoPhase's wrapper set its sidechain input to that route.

The latency is 350 ms, and every DAW compensates for it automatically. Don't use AutoPhase while recording.

## Controls
- **Status** (top right): KICK IN: SIDE CHAIN, or NO KICK.
- **Display:** the latest hit in the low end. The kick is amber, the bass before is grey and the
  bass after is cyan, with the match before -> after.
- **LEARN / FIX:** see above.
- **AUTO:** on/off.
- **AMOUNT:** 0-100 %, from the bass as it was to fully lined up.
- **Readout** (display header): how far the bass was turned on the latest hit, and how much the low end gained.

## Build / test
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --target AutoPhase_AU AutoPhase_VST3
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag            # self-test, exit 0 = pass
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag --only clicks
        # groups: lock amount level clicks pass latency flat alloc state blocks waves detect learn cpu
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag --kick kick.wav --bass bass.wav --out dir
        # your own stems: per-hit report + level-matched A/B files
    build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag --packbench list.txt
        # lines "bass <path>" / "kick <path>": every bass x kick x 3 patterns + synthetic subs/808s
    tools/ui_snapshot.sh                                            # UI PNGs -> build/ui_snapshots

`analysis/` holds the Python design work: the reference model (`sim.py`, `sim2.py`) and the
90-degree allpass designs (`design_hilbert_digital.py` generates `Source/DSP/QuadratureTables.h`).
The 0.3 duck + space version is in git history (commit 04df44d).

## Free and upgrade (1.0)
- **Free:** LEARN and its verdict (IN PHASE %, dB lost on the kicks, how far the bass is turned), the
  wave display and the KICK IN / NO KICK status.
- **Upgrade (7-day trial or a licence key):** FIX, AUTO and AMOUNT. Without it the bass passes through
  bit-for-bit untouched, whatever AUTO and AMOUNT are set to. FIX, AUTO and AMOUNT show a padlock and
  open the upgrade panel; the header button starts the trial or takes a key.
- Licence id `autophase` (shared 99Hertz licence code in `Source/Licence`, keys in
  `~/Library/Application Support/99Hertz/Licences/autophase.key`).

## Build
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --target AutoPhaseDiag && build/AutoPhaseDiag_artefacts/Release/AutoPhaseDiag
    cmake --build build --target AutoPhaseUISnapshot && build/AutoPhaseUISnapshot_artefacts/Release/AutoPhaseUISnapshot

Windows: `.github/workflows/windows.yml` (manual run) builds the VST3 and an NSIS installer.

## Licence
AGPLv3 (see LICENSE). Fonts: Barlow Condensed and Share Tech Mono, SIL Open Font License (Resources/Fonts).
