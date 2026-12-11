#!/usr/bin/env bash
# A Writer document imports as entries; re-imports and spreadsheet round trips change nothing.
source "$(dirname "$0")/with_tissdb.sh"
tissdb_start
kb setup --no-default-seed >/dev/null
python3 - "$SCENARIO_DIR/guide.odt" <<'PY'
import sys
from quanta_synapse.knowledge_base.odf import write_text_document
write_text_document(sys.argv[1], [
    {"type": "heading", "level": 1, "text": "Rules"},
    {"type": "heading", "level": 2, "text": "Round-trip rule"},
    {"type": "paragraph", "text": "Body with  two spaces."},
    {"type": "paragraph", "text": "Tags: odf, sdd"},
    {"type": "paragraph", "text": "Key: round-trip-rule"},
    {"type": "heading", "level": 1, "text": "Guidelines"},
    {"type": "heading", "level": 2, "text": "Round-trip guideline"},
    {"type": "paragraph", "text": "Second body."}])
PY
check "dry run reports two additions" bash -c "kb import-odf '$SCENARIO_DIR/guide.odt' --dry-run | grep -q 'added (2)'"
# Negated checks must prove the command ran, or a failing command passes vacuously.
check "dry run writes nothing" bash -c "out=\$(kb find --text 'two spaces') && [ \"\$out\" = '(no entries)' ]"
check "import adds two entries" bash -c "kb import-odf '$SCENARIO_DIR/guide.odt' | grep -q '^added (2)'"
check "encoded spaces are preserved" bash -c "kb find --text 'two spaces' --json | grep -q 'Body with  two spaces.'"
check "re-import changes nothing" bash -c "kb import-odf '$SCENARIO_DIR/guide.odt' | grep -q '^unchanged (2)'"
check "export to a spreadsheet" kb export-ods "$SCENARIO_DIR/entries.ods"
check "spreadsheet round trip changes nothing" bash -c "out=\$(kb import-odf '$SCENARIO_DIR/entries.ods'); echo \"\$out\" | grep -q '^unchanged (2)' && ! echo \"\$out\" | grep -qE '^(added|updated|deprecated)'"
check "briefing exports as a Writer document" bash -c "kb export-odt global '$SCENARIO_DIR/b.odt' && kb odf-text '$SCENARIO_DIR/b.odt' | grep -q 'Round-trip rule'"
scenario_result
