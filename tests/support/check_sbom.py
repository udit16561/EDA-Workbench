# v1.4c: the SBOM (scripts/make_sbom.py) lists every program file of a package, stops on a file or Python
# package nothing is known about, and holds no licence that docs/DEPENDENCIES.md does not record.
# The package folders are stand-ins (small files under the real names); Qt's and vcpkg's SBOMs are the real ones.
#   python check_sbom.py <repository> <Qt kit> <vcpkg_installed/triplet> <scratch folder>
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO, QT, VCPKG, SCRATCH = (Path(a).resolve() for a in sys.argv[1:5])

# pre-approved for anything shipped (CLAUDE.md "Licensing"); blessing and the SHA-1 reference are public domain
APPROVED = {'MIT', 'BSD-2-Clause', 'BSD-3-Clause', '0BSD', 'ISC', 'Apache-2.0', 'Zlib', 'BSL-1.0', 'PSF-2.0', 'CC0-1.0',
            'MPL-2.0', 'LGPL-3.0-only', 'blessing', 'LicenseRef-SHA1-Public-Domain',
            'GPL-3.0-or-later WITH GCC-exception-3.1', 'Apache-2.0 WITH LLVM-exception',
            'name:Qwt License 1.0 (LGPL-2.1 with exceptions)', 'name:Microsoft Visual C++ redistributable files'}
# not in that list, recorded in docs/DEPENDENCIES.md "SBOM": the fonts, and third-party code inside Qt
RECORDED = {'OFL-1.1', 'OFL-1.1-RFN', 'FTL', 'IJG', 'Libpng', 'libpng-2.0', 'Unicode-3.0', 'Imlib2', 'X11', 'HPND',
            'HPND-sell-variant', 'MIT-open-group', 'bzip2-1.0.6', 'LicenseRef-ICC-License',
            'LicenseRef-Lcs-Telegraphics', 'LicenseRef-BSD-3-Clause-with-PCRE2-Binary-Like-Packages-Exception'}

APP_FILES = ['EDAWorkbench.exe', 'duckdb.dll', 'qwt.dll', 'msvcp140.dll', 'vcruntime140.dll', 'Qt6Core.dll', 'Qt6Gui.dll',
             'Qt6Widgets.dll', 'Qt6Svg.dll', 'Qt6Network.dll', 'platforms/qwindows.dll', 'imageformats/qjpeg.dll']
CPYTHON = 'CPython (python-build-standalone) with its bundled libraries'


def check(ok, what):
    if not ok:
        raise SystemExit(f'FAILED: {what}')
    print(f'ok: {what}')


def write(folder, files):
    for name, text in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')


def make(kind, folder, *extra):
    out = SCRATCH / f'{kind}.cdx.json'
    out.unlink(missing_ok=True)
    run = subprocess.run([sys.executable, '-I', '-X', 'utf8', str(REPO / 'scripts/make_sbom.py'), kind, '--folder',
                          str(folder), '--version', '9.9', '--out', str(out), *extra],
                         capture_output=True, text=True, encoding='utf-8', timeout=240)
    return run, json.loads(out.read_text(encoding='utf-8')) if out.exists() else None


def licence_ok(entry):
    licence = entry.get('license', {})
    text = entry.get('expression') or licence.get('id') or f'name:{licence.get("name")}'
    if text.startswith('name:'):
        return text in APPROVED
    return any(all(part in APPROVED | RECORDED for part in choice.split(' AND ')) for choice in text.split(' OR '))


def verify(bom, folder, what):
    parts = bom['components']
    refs, files = [], []
    for c in [bom['metadata']['component'], *parts]:
        refs.append(c['bom-ref'])
        for f in c.get('components', []):
            refs.append(f['bom-ref'])
            files.append(f['name'])
    check(len(refs) == len(set(refs)), f'{what}: every bom-ref is used once')
    shipped = {p.relative_to(folder).as_posix() for p in folder.rglob('*') if p.suffix.lower() in ('.exe', '.dll', '.pyd')}
    check(shipped <= set(files), f'{what}: every program file is listed ({len(shipped)})')
    missing = [c['name'] for c in parts if not c.get('licenses')]
    check(not missing, f'{what}: every component has a licence {missing}')
    bad = [(c['name'], c['licenses']) for c in parts if not all(licence_ok(e) for e in c.get('licenses', []))]
    check(not bad, f'{what}: no licence outside the approved and recorded ones {bad}')
    known = {c['bom-ref'] for c in parts} | {bom['metadata']['component']['bom-ref']}
    check(all(d['ref'] in known and set(d['dependsOn']) <= known for d in bom['dependencies']),
          f'{what}: the dependency graph names listed components only')


shutil.rmtree(SCRATCH, ignore_errors=True)
record_file = REPO / 'docs/DEPENDENCIES.md'
if not record_file.exists():  # the clean code repository keeps the shipped copy
    record_file = REPO / 'licenses/DEPENDENCIES.md'
record = record_file.read_text(encoding='utf-8')
unrecorded = sorted(name for name in RECORDED if name.removeprefix('LicenseRef-') not in record)
check(not unrecorded, f'docs/DEPENDENCIES.md names every extra licence {unrecorded}')

# the app
app = SCRATCH / 'app'
write(app, {name: name for name in APP_FILES})
options = ['--qt', str(QT), '--vcpkg', str(VCPKG), '--manifest', str(REPO / 'vcpkg.json'), '--vc-runtime', '14.0']
run, bom = make('app', app, *options)
check(run.returncode == 0, f'app: the SBOM is written {run.stderr}')
check(bom['bomFormat'] == 'CycloneDX' and bom['specVersion'] == '1.6', 'app: CycloneDX 1.6')
verify(bom, app, 'app')
names = {c['name'] for c in bom['components']}
wanted = {'DuckDB', 'Qwt', 'Qt Core', 'Qt Widgets', 'arrow', 'eigen3', 'sqlite3', 'boost-math', 'miniz',
          'BundledLibjpeg', 'Microsoft Visual C++ runtime', 'NSIS'}
check(wanted <= names, f'app: the libraries are listed {sorted(wanted - names)}')
check('gtest' not in names, 'app: the test framework is not listed')
again = make('app', app, *options)[1]
check(again['serialNumber'] == bom['serialNumber'], 'app: the same folder gives the same serial number')
write(app, {'dxil.dll': 'x'})
run, bom = make('app', app, *options)
check(run.returncode != 0 and 'dxil.dll' in run.stderr and bom is None, 'app: an unknown DLL stops it')

# the AI pack
pack = SCRATCH / 'aipack'
site = 'python/Lib/site-packages'
write(pack, {
    'python/python.exe': 'x', 'python/python312.dll': 'x',
    f'{site}/numpy-2.0.0.dist-info/METADATA': 'Name: numpy\nVersion: 2.0.0\n\nText',
    f'{site}/numpy-2.0.0.dist-info/RECORD': 'numpy/_core.pyd,sha256=a,1\n', f'{site}/numpy/_core.pyd': 'x',
    'python_fm_worker/models.lock.json': json.dumps({'models': [
        {'key': 'one', 'repo_id': 'a/model', 'revision': 'r1'}, {'key': 'two', 'repo_id': 'a/model', 'revision': 'r1'},
        {'key': 'absent', 'repo_id': 'a/other', 'revision': 'r2'}]}),
    'models/a__model/r1/model.onnx': 'x'})
run, bom = make('aipack', pack)
check(run.returncode == 0, f'aipack: the SBOM is written {run.stderr}')
verify(bom, pack, 'aipack')
check([c['name'] for c in bom['components']] == ['a/model', CPYTHON, 'numpy'], 'aipack: Python, the package and the model once')
write(pack, {'stray.dll': 'x'})
run, _ = make('aipack', pack)
check(run.returncode != 0 and 'stray.dll' in run.stderr, 'aipack: an unknown DLL stops it')
(pack / 'stray.dll').unlink()
write(pack, {f'{site}/surprise-1.0.dist-info/METADATA': 'Name: surprise\nVersion: 1.0\n',
             f'{site}/surprise-1.0.dist-info/RECORD': ''})
run, _ = make('aipack', pack)
check(run.returncode != 0 and 'surprise' in run.stderr, 'aipack: a package without a recorded licence stops it')

# every package the pack installs has an approved licence in the script
sys.path.insert(0, str(REPO / 'scripts'))
sys.dont_write_bytecode = True
from make_sbom import PYTHON_LICENCE  # noqa: E402

lock = (REPO / 'python_label_worker/requirements-pack.lock').read_text(encoding='utf-8')
locked = {m.lower() for m in re.findall(r'^([A-Za-z0-9_.-]+)==', lock, re.MULTILINE)}
check(locked == set(PYTHON_LICENCE), f'the recorded packages are the locked ones {sorted(locked ^ set(PYTHON_LICENCE))}')
bad = [n for n, text in PYTHON_LICENCE.items() if not licence_ok({'expression': text})]
check(not bad, f'the Python licences are approved {bad}')
