#!/bin/bash
set -e
cd /Users/sam/projects/AutoPhase

cmake --build build --target AutoPhase_Standalone --clean-first 2>&1 | grep -E "error:|warning:.*error|Built target|Linking"

open build/AutoPhase_artefacts/Release/Standalone/AutoPhase.app
