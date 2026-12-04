#!/bin/bash
# Compara src/drm.js con edge_tts (Python) para varias horas. Necesita node y el venv de tools/mi-gadget.
set -euo pipefail
cd "$(dirname "$0")/.."
PY=../.venv/bin/python
TS="1764800000.5 1795000123.25 1700000000 1830000299.999 1764806400"
js=$(node --input-type=module -e "
import { secMsGec } from './src/drm.js';
for (const t of '$TS'.split(' ')) console.log(secMsGec(Number(t)));")
py=$("$PY" -c "
from edge_tts.drm import generate_sec_ms_gec_v2 as g
for t in '$TS'.split(): print(g(float(t)))")
if [ "$js" = "$py" ]; then echo "drm.js == edge_tts: OK"; else echo "DIFERENTE"; diff <(echo "$py") <(echo "$js"); exit 1; fi
