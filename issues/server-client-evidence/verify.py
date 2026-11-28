#!/usr/bin/env python3
"""Verify the mechanical plan relocation snapshot; writes no repository files."""
import hashlib
import json
from pathlib import Path

root = Path(__file__).resolve().parents[2]
records = [json.loads(line) for line in Path(__file__).with_name('relocations.jsonl').read_text().splitlines()]
metadata, *segments = records
reconstructed = []
for segment in segments:
    data = (root / segment['path']).read_text()
    assert hashlib.sha256(data.encode()).hexdigest() == segment['file_sha256'], segment['path']
    assert data.startswith(segment['prefix']), segment['path']
    body = data[len(segment['prefix']):]
    for position, replacement, original in reversed(segment['replacements']):
        assert body[position:position + len(replacement)] == replacement, segment['path']
        body = body[:position] + original + body[position + len(replacement):]
    assert hashlib.sha256(body.encode()).hexdigest() == segment['original_sha256'], segment['path']
    reconstructed.append(body)
original = ''.join(reconstructed)
assert hashlib.sha256(original.encode()).hexdigest() == metadata['original_sha256']
marker = '## Retained requirements, coverage and historical evidence\n'
assert hashlib.sha256(original[original.index(marker):].encode()).hexdigest() == metadata['retained_sha256']
anchors = json.loads(Path(__file__).with_name('anchors.json').read_text())
for old, destination in anchors.items():
    text = (root / destination['path']).read_text()
    assert f'id="{destination["anchor"]}"' in text or f'name="{destination["anchor"]}"' in text, old
print(f'Preserved {metadata["original_lines"]} original lines in {len(segments)} documents; verified {len(anchors)} relocated anchors.')
