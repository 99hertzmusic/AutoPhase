#!/bin/bash
set -euo pipefail

cd /Users/sam/projects/AutoPhase

cmake --build build --target AutoPhaseUISnapshot --config Release
build/AutoPhaseUISnapshot_artefacts/Release/AutoPhaseUISnapshot "$@"
