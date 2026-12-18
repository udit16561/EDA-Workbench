"""Writes the CycloneDX 1.6 SBOM of a package folder (docs/UPGRADE_PLAN.md 5.6, item 1.4c).

The list is built from what is really in the folder, plus the libraries compiled into those files:
  app     Qt from Qt's own SBOMs (per shipped file, with the third-party code inside it), the static
          libraries from the vcpkg manifest and vcpkg's SPDX files, the rest from the table below;
  aipack  every Python package from its dist-info (its RECORD names its files), CPython and the model.
It fails when a program file (.exe, .dll, .pyd) belongs to no component, or a Python package has no
licence recorded here: nothing ships unlisted. Only the standard library is used.

  python -I make_sbom.py app --folder <dir> --version 1.0 --qt <Qt kit> --vcpkg <vcpkg_installed/triplet>
         --manifest vcpkg.json --vc-runtime 14.44.35112 --out <file>
  python -I make_sbom.py aipack --folder <dir>/aipack --version 1.0 --out <file>
"""
import argparse
import datetime
import hashlib
import json
import re
import sys
import uuid
from pathlib import Path

BINARIES = {'.exe', '.dll', '.pyd'}

# Components of the app that neither Qt nor vcpkg describes (versions and licences: docs/DEPENDENCIES.md).
# key, name, version, licence (SPDX id or expression, or a plain name), purl, files in the folder
FIXED = [
    ('duckdb', 'DuckDB', '1.5.6', 'MIT', 'pkg:github/duckdb/duckdb@v1.5.6', r'duckdb\.dll'),
    ('qwt', 'Qwt', '6.3.0', 'name:Qwt License 1.0 (LGPL-2.1 with exceptions)', 'pkg:generic/qwt@6.3.0', r'qwt\.dll'),
    ('miniz', 'miniz', '3.1.2', 'MIT', 'pkg:github/richgel999/miniz@3.1.2', None),
    ('lucide', 'Lucide icons', '1.71.0', 'ISC AND MIT', 'pkg:npm/lucide-static@1.71.0', None),
    ('inter', 'Inter font', '4.1', 'OFL-1.1', 'pkg:github/rsms/inter@v4.1', None),
    ('jetbrains-mono', 'JetBrains Mono font', '2.304', 'OFL-1.1', 'pkg:github/JetBrains/JetBrainsMono@v2.304', None),
    ('space-grotesk', 'Space Grotesk font', '2.0.0', 'OFL-1.1', 'pkg:github/floriankarsten/space-grotesk@2.0.0', None),
    ('source-sans', 'Source Sans 3 font', '3.052R', 'OFL-1.1-RFN', 'pkg:github/adobe-fonts/source-sans@3.052R', None),
    ('roboto', 'Roboto font', '2.138', 'Apache-2.0', 'pkg:github/googlefonts/roboto-2@v2.138', None),
    # not a file of the folder: its small program is part of the setup made from it
    ('nsis', 'NSIS', '3.13', 'Zlib', 'pkg:generic/nsis@3.13', None),
]
VC_RUNTIME = r'(msvcp140\w*|vcruntime140\w*|concrt140|vccorlib140)\.dll'
VC_LICENCE = 'name:Microsoft Visual C++ redistributable files'

# vcpkg ports whose SPDX file has no usable single licence: the licence under which they are used here
VCPKG_LICENCE = {'snappy': 'BSD-3-Clause', 'zstd': 'BSD-3-Clause', 'sqlite3': 'blessing'}

# Python packages of the AI pack; a new package must be added here (and to docs/DEPENDENCIES.md)
PYTHON_LICENCE = {
    'cachetools': 'MIT', 'cleanlab': 'Apache-2.0', 'cloudpickle': 'BSD-3-Clause', 'colorama': 'BSD-3-Clause', 'flatbuffers': 'Apache-2.0',
    'joblib': 'BSD-3-Clause', 'llvmlite': 'BSD-2-Clause AND Apache-2.0 WITH LLVM-exception', 'narwhals': 'MIT',
    'numba': 'BSD-2-Clause',
    'numpy': 'BSD-3-Clause AND 0BSD AND MIT AND Zlib AND CC0-1.0 AND GPL-3.0-or-later WITH GCC-exception-3.1',
    'onnxruntime': 'MIT', 'packaging': 'Apache-2.0 OR BSD-2-Clause', 'pandas': 'BSD-3-Clause', 'protobuf': 'BSD-3-Clause',
    'pyarrow': 'Apache-2.0', 'pynndescent': 'BSD-2-Clause', 'pypdf': 'BSD-3-Clause', 'python-dateutil': 'BSD-3-Clause',
    'scikit-learn': 'BSD-3-Clause', 'scipy': 'BSD-3-Clause AND GPL-3.0-or-later WITH GCC-exception-3.1',
    'termcolor': 'MIT', 'threadpoolctl': 'BSD-3-Clause', 'tokenizers': 'Apache-2.0', 'tqdm': 'MPL-2.0 AND MIT',
    'tzdata': 'Apache-2.0', 'umap-learn': 'BSD-3-Clause',
}


def fail(message):
    sys.exit(f'make_sbom: {message}')


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def licences(text):
    if not text or text in ('NOASSERTION', 'NONE'):
        return []
    if text.startswith('name:'):
        return [{'license': {'name': text[5:]}}]
    if ' ' in text or text.startswith('LicenseRef-'):
        return [{'expression': text}]
    return [{'license': {'id': text}}]


def component(ref, name, version, licence, purl=None, kind='library', **more):
    result = {'type': kind, 'bom-ref': ref, 'name': name}
    if version:
        result['version'] = version
    if licences(licence):
        result['licenses'] = licences(licence)
    if purl:
        result['purl'] = purl
    result.update(more)
    return result


def add_file(owner, folder, path):
    name = path.relative_to(folder).as_posix()
    owner.setdefault('components', []).append(
        {'type': 'file', 'bom-ref': f'file:{name}', 'name': name, 'hashes': [{'alg': 'SHA-256', 'content': sha256(path)}]})


def binaries(folder):
    return sorted(p for p in folder.rglob('*') if p.is_file() and p.suffix.lower() in BINARIES)


class Qt:
    """Qt's SPDX files: which package a DLL belongs to, what that package is made of."""

    def __init__(self, kit):
        self.packages, self.depends, self.by_file, dll_owners = {}, {}, {}, set()
        for module in ('qtbase', 'qtsvg'):
            found = list((Path(kit) / 'sbom').glob(f'{module}-*.spdx.json'))
            if len(found) != 1:
                fail(f'expected one {module} SPDX file in {kit}/sbom')
            doc = json.loads(found[0].read_text(encoding='utf-8'))
            files = {f['SPDXID']: f['fileName'] for f in doc.get('files', [])}
            for p in doc['packages']:
                self.packages[p['SPDXID']] = p
            for r in doc['relationships']:
                a, kind, b = r['spdxElementId'], r['relationshipType'], r['relatedSpdxElement']
                if kind == 'CONTAINS' and files.get(b, '').lower().endswith('.dll'):
                    self.by_file[files[b].rsplit('/', 1)[-1].lower()] = a
                    dll_owners.add(a)
                elif kind == 'DEPENDS_ON':
                    self.depends.setdefault(a.split(':')[-1], set()).add(b.split(':')[-1])
                elif kind == 'DEPENDENCY_OF':
                    self.depends.setdefault(b.split(':')[-1], set()).add(a.split(':')[-1])
        self.dll_owners = dll_owners

    def inside(self, shipped):
        """The packages compiled into the shipped ones: everything they depend on, except other DLLs and
        build tools (Qt's bundled third-party code and its static helper libraries)."""
        seen, todo = set(), list(shipped)
        while todo:
            ref = todo.pop()
            for next_ref in self.depends.get(ref, ()):
                if next_ref in seen or next_ref not in self.packages or next_ref in self.dll_owners:
                    continue
                if re.search(r'-(qt-tool|system-3rdparty|system-library|system-build-tool)-', next_ref, re.IGNORECASE):
                    continue
                seen.add(next_ref)
                todo.append(next_ref)
        return seen

    def describe(self, ref):
        p = self.packages[ref]
        purl = next((e['referenceLocator'] for e in p.get('externalRefs', []) if e['referenceType'] == 'purl'), None)
        version = p.get('versionInfo')
        qt_own = 'LGPL-3.0-only' in p.get('licenseConcluded', '') and 'qt-3rdparty' not in ref and 'bundled-3rdparty' not in ref
        licence = 'LGPL-3.0-only' if qt_own else p.get('licenseConcluded')
        name = f"Qt {p['name']}" if qt_own else p['name']
        return component(ref, name, None if version == 'unknown' else version, licence, purl)


def vcpkg_closure(installed, manifest):
    """The ports of the manifest (without the test framework) and everything they depend on."""
    status = (installed.parent / 'vcpkg' / 'status').read_text(encoding='utf-8')
    depends = {}
    for block in status.split('\n\n'):
        fields = dict(line.split(': ', 1) for line in block.splitlines() if ': ' in line)
        if fields.get('Status') != 'install ok installed' or fields.get('Architecture') != installed.name:
            continue
        names = (d.strip().split(':')[0].split('[')[0].split(' ')[0] for d in fields.get('Depends', '').split(','))
        depends.setdefault(fields['Package'], set()).update(n for n in names if n)
    wanted = json.loads(manifest.read_text(encoding='utf-8'))['dependencies']
    todo = [d if isinstance(d, str) else d['name'] for d in wanted]
    todo = [name for name in todo if name != 'gtest']
    seen = set()
    while todo:
        name = todo.pop()
        if name in seen or name.startswith('vcpkg-') or name == 'boost-uninstall':
            continue  # build helpers: nothing of them is in a program
        if name not in depends:
            fail(f'vcpkg port {name} is not installed')
        seen.add(name)
        todo.extend(depends[name])
    return {name: depends[name] & seen for name in sorted(seen)}


def vcpkg_component(installed, name):
    doc = json.loads((installed / 'share' / name / 'vcpkg.spdx.json').read_text(encoding='utf-8'))
    port = next(p for p in doc['packages'] if p['SPDXID'] == 'SPDXRef-port')
    version = port['versionInfo']
    licence = VCPKG_LICENCE.get(name, port.get('licenseConcluded'))
    if not licences(licence) or 'vcpkg-null' in licence:
        fail(f'no licence for the vcpkg port {name}: add it to VCPKG_LICENCE')
    return component(f'vcpkg:{name}', name, version, licence, f'pkg:vcpkg/{name}@{version.replace("#", "%23")}')


def app_sbom(args):
    folder = Path(args.folder)
    found, dependencies = {}, {}
    qt = Qt(args.qt)
    for key, name, version, licence, purl, _ in FIXED:
        found[key] = component(key, name, version, licence, purl)
    found['msvc-runtime'] = component('msvc-runtime', 'Microsoft Visual C++ runtime', args.vc_runtime, VC_LICENCE)

    shipped_qt, unknown, root_files = set(), [], {}
    for path in binaries(folder):
        name = path.name.lower()
        owner = next((key for key, *_, pattern in FIXED if pattern and re.fullmatch(pattern, name)), None)
        if name == 'edaworkbench.exe':
            owner = None
            add_file(root_files, folder, path)
        elif name in qt.by_file:
            ref = qt.by_file[name]
            shipped_qt.add(ref)
            found.setdefault(ref, qt.describe(ref))
            add_file(found[ref], folder, path)
        elif re.fullmatch(VC_RUNTIME, name):
            add_file(found['msvc-runtime'], folder, path)
        elif owner:
            add_file(found[owner], folder, path)
        else:
            unknown.append(path.relative_to(folder).as_posix())
    if unknown:
        fail(f'no component for: {", ".join(unknown)}')
    if not root_files:
        fail('EDAWorkbench.exe is not in the folder')
    for key in ('duckdb', 'qwt'):
        if 'components' not in found[key]:
            fail(f'{key}: its DLL is not in the folder')
    if 'components' not in found['msvc-runtime']:
        del found['msvc-runtime']

    inside = qt.inside(shipped_qt)
    for ref in inside:
        found.setdefault(ref, qt.describe(ref))
    for ref in shipped_qt | inside:
        dependencies[ref] = sorted(qt.depends.get(ref, set()) & (shipped_qt | inside))

    installed = Path(args.vcpkg)
    ports = vcpkg_closure(installed, Path(args.manifest))
    for name, needs in ports.items():
        found[f'vcpkg:{name}'] = vcpkg_component(installed, name)
        dependencies[f'vcpkg:{name}'] = [f'vcpkg:{n}' for n in sorted(needs)]

    root = component('eda-workbench', 'EDA & ML Intelligence Workbench', args.version, 'MIT', kind='application')
    root.update(root_files)
    manifest = json.loads(Path(args.manifest).read_text(encoding='utf-8'))['dependencies']
    direct = {f'vcpkg:{d if isinstance(d, str) else d["name"]}' for d in manifest} - {'vcpkg:gtest'}
    direct |= shipped_qt | {key for key, *_ in FIXED} | ({'msvc-runtime'} & set(found))
    dependencies['eda-workbench'] = sorted(direct)
    return root, list(found.values()), dependencies


def aipack_sbom(args):
    folder = Path(args.folder)
    site = folder / 'python' / 'Lib' / 'site-packages'
    found, owners = {}, {}
    for info in sorted(site.glob('*.dist-info')):
        head = (info / 'METADATA').read_text(encoding='utf-8', errors='replace').split('\n\n', 1)[0]
        name = re.sub(r'[-_.]+', '-', re.search(r'^Name: (\S+)', head, re.MULTILINE)[1]).lower()
        version = re.search(r'^Version: (\S+)', head, re.MULTILINE)[1]
        if name not in PYTHON_LICENCE:
            fail(f'no licence recorded for the Python package {name} {version}: add it to PYTHON_LICENCE')
        found[name] = component(f'pypi:{name}', name, version, PYTHON_LICENCE[name], f'pkg:pypi/{name}@{version}')
        for line in (info / 'RECORD').read_text(encoding='utf-8').splitlines():
            owners[line.rsplit(',', 2)[0].strip('"').lower()] = name

    cpython_version = None
    for dll in (folder / 'python').glob('python3??.dll'):
        cpython_version = f'3.{dll.stem[7:]}'
    if not cpython_version:
        fail('python3xx.dll is not in the pack')
    patch = re.search(r'#define PY_VERSION\s+"([^"]+)"', args.cpython_header.read_text(encoding='utf-8')) \
        if args.cpython_header else None
    version = patch[1] if patch else cpython_version
    cpython = component('cpython', 'CPython (python-build-standalone) with its bundled libraries', version, 'PSF-2.0',
                        f'pkg:generic/cpython@{version}', kind='platform')

    unknown = []
    for path in binaries(folder):
        relative = path.relative_to(folder).as_posix()
        if path.is_relative_to(site):
            owner = owners.get(path.relative_to(site).as_posix().lower())
            if owner:
                add_file(found[owner], folder, path)
            else:
                unknown.append(relative)
        elif relative.startswith('python/'):
            add_file(cpython, folder, path)
        else:
            unknown.append(relative)
    if unknown:
        fail(f'no component for: {", ".join(unknown[:10])}')

    parts, packed = [cpython, *found.values()], set()
    vendored = folder / 'python_label_worker' / 'eda_label_worker' / '_vendor' / 'drain3'
    if vendored.is_dir():  # v1.2 U5: Drain3's core, copied unmodified (only an sdist exists; QUESTIONS #100)
        drain = component('pypi:drain3', 'drain3 (vendored core: drain.py, simple_profiler.py)', '0.9.11', 'MIT', 'pkg:pypi/drain3@0.9.11')
        for path in sorted(vendored.iterdir()):
            add_file(drain, folder, path)
        parts.append(drain)
    for entry in json.loads((folder / 'python_fm_worker' / 'models.lock.json').read_text(encoding='utf-8'))['models']:
        where = folder / 'models' / entry['repo_id'].replace('/', '__') / entry['revision']
        if not where.is_dir() or where in packed:
            continue  # the registry also lists models that are not in the pack, and two keys may share a folder
        packed.add(where)
        model = component(f'model:{entry["key"]}', entry['repo_id'], entry['revision'], 'Apache-2.0',
                          f'pkg:huggingface/{entry["repo_id"]}@{entry["revision"]}', kind='machine-learning-model')
        for path in sorted(p for p in where.rglob('*') if p.is_file()):
            add_file(model, folder, path)
        parts.append(model)
    if not any(p['type'] == 'machine-learning-model' for p in parts):
        fail('no model in the pack')

    root = component('eda-aipack', 'EDA & ML Intelligence Workbench AI pack', args.version, 'MIT', kind='application')
    return root, parts, {'eda-aipack': sorted(p['bom-ref'] for p in parts)}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    kinds = parser.add_subparsers(dest='kind', required=True)
    app = kinds.add_parser('app')
    for option in ('--qt', '--vcpkg', '--manifest', '--vc-runtime'):
        app.add_argument(option, required=True)
    pack = kinds.add_parser('aipack')
    pack.add_argument('--cpython-header', type=Path, help='patchlevel.h of the interpreter, for its exact version')
    for sub in (app, pack):
        for option in ('--folder', '--version', '--out'):
            sub.add_argument(option, required=True)
    args = parser.parse_args()
    root, parts, dependencies = (app_sbom if args.kind == 'app' else aipack_sbom)(args)
    parts.sort(key=lambda c: (c['name'].lower(), c['bom-ref']))
    refs = {c['bom-ref'] for c in parts} | {root['bom-ref']}
    graph = [{'ref': ref, 'dependsOn': [d for d in needs if d in refs]} for ref, needs in sorted(dependencies.items())]
    # the serial number follows from the content: the same folder gives the same identity
    content = json.dumps([root, parts, graph], sort_keys=True)
    bom = {
        '$schema': 'http://cyclonedx.org/schema/bom-1.6.schema.json', 'bomFormat': 'CycloneDX', 'specVersion': '1.6',
        'serialNumber': f'urn:uuid:{uuid.uuid5(uuid.NAMESPACE_URL, content)}', 'version': 1,
        'metadata': {'timestamp': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
                     'tools': {'components': [{'type': 'application', 'name': 'make_sbom.py'}]}, 'component': root},
        'components': parts, 'dependencies': graph,
    }
    Path(args.out).write_text(json.dumps(bom, indent=1) + '\n', encoding='utf-8')
    print(f'make_sbom: {len(parts)} components, {len(binaries(Path(args.folder)))} program files -> {Path(args.out).name}')


if __name__ == '__main__':
    main()
