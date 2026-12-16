# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Regenerate and package only the M3 housing/cover release, without print aids."""
from pathlib import Path
import hashlib
import json
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
housing = root / 'source/housing'
subprocess.run([sys.executable, str(housing / 'source/build.py')], check=True)
subprocess.run([sys.executable, str(housing / 'source/verify.py')], check=True)
names = ['case_v7_M3', 'cover_v7_solid_10mm']
updates = {}
for extension in ['3mf', 'stl', 'step']:
    for name in names:
        relative = f'{extension}/{name}.{extension}'
        shutil.copyfile(housing / relative, root / relative)
        updates[relative] = f'source/housing/{relative}'
plate = 'plates/01_case_and_solid_cover.3mf'
shutil.copyfile(housing / '3mf/plate_case_and_cover_v7_solid_10mm.3mf', root / plate)
updates[plate] = 'source/housing/3mf/plate_case_and_cover_v7_solid_10mm.3mf'
shutil.copyfile(housing / 'validation.json', root / 'checks/housing-original-validation.json')
shutil.copyfile(housing / 'package-checks.json', root / 'checks/housing-package-checks.json')
manifest = json.loads((root / 'manifest.json').read_text())
manifest = [entry for entry in manifest if (root / entry['file']).exists() and entry['file'] not in updates]
for relative, origin in updates.items():
    manifest.append({'file': relative, 'source': origin, 'sha256': hashlib.sha256((root / relative).read_bytes()).hexdigest()})
(root / 'manifest.json').write_text(json.dumps(sorted(manifest, key=lambda e: e['file']), indent=2) + '\n')
print('Updated housing exports, plate, validation and checksums; arms and foot unchanged.')
