"""Licence audit of a package folder (owner policy 2026-12-03, prompts/ai_week.md part 0.2).

Reads the package's CycloneDX SBOM (licenses/SBOM.cdx.json), the Qt module of every shipped Qt DLL
and the qt_attribution.json files of the Qt kit, classifies every component and fails on anything
the policy does not allow. Dual licences take the permissive option; the choice is printed.
Only the standard library is used.

  python -I licence_audit.py --folder <dist folder> [--qt <Qt kit root>] [--report <file>]
"""
import argparse
import json
import pathlib
import re
import sys

# Notice-type permissive licences (credited in NOTICE.txt and the SBOM).
ALLOWED = {
    'MIT', 'MIT-CMU', 'MIT-open-group', 'X11', 'BSD-2-Clause', 'BSD-3-Clause', 'ISC', 'Zlib', 'Libpng', 'libpng-2.0',
    'IJG', 'FTL', 'HPND', 'HPND-sell-variant', 'Unicode-3.0', 'Unicode-DFS-2016', 'BSL-1.0', 'Apache-2.0', 'W3C',
    'OFL-1.1', 'OFL-1.1-RFN', 'CC0-1.0', 'blessing', 'bzip2-1.0.6', 'Imlib2', 'Khronos', 'ICU',
    'MPL-2.0',  # pre-approved in CLAUDE.md for unmodified use
}
# LicenseRef ids in Qt's SBOM, each a notice-type permissive text (read in the Qt sources).
LICENSE_REFS = {
    'LicenseRef-BSD-3-Clause-with-PCRE2-Binary-Like-Packages-Exception': 'BSD-3-Clause with an exception that only adds rights',
    'LicenseRef-SHA1-Public-Domain': 'public domain',
    'LicenseRef-ICC-License': 'ICC profile licence: permissive notice',
    'LicenseRef-Lcs-Telegraphics': 'permissive notice (LCS/Telegraphics)',
}
# Allowed only for the named components, with the reason.
SPECIAL = {
    'LGPL-3.0-only': ('Qt', 'Qt itself: LGPL-3.0, unmodified, dynamically linked; LGPL text and source offer in licenses/'),
    'Qwt License 1.0 (LGPL-2.1 with exceptions)': ('Qwt', 'LGPL-2.1 with exceptions, dynamically linked (pre-approved)'),
    'Microsoft Visual C++ redistributable files': ('Visual C++', 'Microsoft redistributable files (QUESTIONS #50)'),
}
NOT_ALLOWED = re.compile(r'^(AGPL|SSPL|BUSL|LicenseRef-Qt-Commercial|CC-BY-NC|.*-NC-|.*NonCommercial)', re.I)
GPL = re.compile(r'^GPL-', re.I)


def ids_of(lic):
    l = lic.get('license', {})
    return l.get('id') or l.get('name') or lic.get('expression')


def classify(text, component_name):
    """(verdict, chosen, note): verdict 'allowed' | 'not allowed' | 'unknown'."""
    if text in SPECIAL:
        owner, why = SPECIAL[text]
        if component_name.lower().startswith(owner.lower()) or owner == 'Visual C++':
            return 'allowed', text, why
        return 'not allowed', text, f'{text} is allowed only for {owner}'
    options = [o.strip().strip('()') for o in re.split(r'\s+OR\s+', text)]
    results = []
    for opt in options:
        parts = [p.strip() for p in re.split(r'\s+AND\s+', opt)]
        verdicts = []
        for p in parts:
            base = p.split(' WITH ')[0].strip()
            if base in ALLOWED or base in LICENSE_REFS:
                verdicts.append('allowed')
            elif NOT_ALLOWED.match(base) or GPL.match(base):
                verdicts.append('not allowed')
            else:
                verdicts.append('unknown')
        v = 'allowed' if all(x == 'allowed' for x in verdicts) else 'not allowed' if 'not allowed' in verdicts else 'unknown'
        results.append((v, opt))
    for v, opt in results:
        if v == 'allowed':
            note = f'dual licence: chose {opt}' if len(options) > 1 else ''
            return 'allowed', opt, note
    worst = 'not allowed' if any(v == 'not allowed' for v, _ in results) else 'unknown'
    return worst, text, ''


def qt_modules(folder):
    """Qt6<Module>.dll files (and plugins) shipped in the folder."""
    return sorted({m.group(1) for p in folder.rglob('*.dll') if (m := re.match(r'Qt6(\w+)\.dll$', p.name))})


def attributions(qt_root, modules):
    """Licences named by qt_attribution.json files of the shipped modules (by the module folder name)."""
    out = []
    if not qt_root:
        return out
    for f in pathlib.Path(qt_root).rglob('qt_attribution.json'):
        low = str(f).replace('\\', '/').lower()
        if not any(f'/{m.lower()}/' in low or f'qt{m.lower()}' in low for m in modules):
            continue
        try:
            data = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        for e in data if isinstance(data, list) else [data]:
            if isinstance(e, dict) and e.get('LicenseId'):
                out.append((e.get('Name', f.parent.name), e['LicenseId'], str(f)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--folder', required=True)
    ap.add_argument('--qt')
    ap.add_argument('--report')
    a = ap.parse_args()
    folder = pathlib.Path(a.folder)
    sbom_path = folder / 'licenses' / 'SBOM.cdx.json'
    if not sbom_path.exists():
        print(f'[licence] no SBOM at {sbom_path}')
        return 2
    sbom = json.loads(sbom_path.read_text(encoding='utf-8'))
    rows, bad = [], []
    for comp in sbom.get('components', []):
        name = comp.get('name', '?')
        lics = [ids_of(l) for l in comp.get('licenses', [])]
        if not lics:
            bad.append(f'{name}: no licence in the SBOM')
            continue
        for text in lics:
            verdict, chosen, note = classify(text, name)
            rows.append((name, text, verdict, chosen, note))
            if verdict != 'allowed':
                bad.append(f'{name}: {text} ({verdict})')
    modules = qt_modules(folder)
    for m in modules:
        if not any(c.get('name', '').lower() in (f'qt{m}'.lower(), f'qt6{m}'.lower(), f'qt {m}'.lower()) or m.lower() in c.get('name', '').lower()
                   for c in sbom.get('components', [])):
            bad.append(f'Qt module {m}: shipped but not in the SBOM')
    for name, lic, path in attributions(a.qt, modules):
        verdict, chosen, note = classify(lic, name)
        rows.append((f'{name} (qt_attribution)', lic, verdict, chosen, note))
        if verdict == 'not allowed':
            bad.append(f'{name}: {lic} in {path}')
    for need in ('LGPL-3.0-only.txt', 'QT-SOURCE-OFFER.txt'):
        if not (folder / 'licenses' / need).exists():
            bad.append(f'licenses/{need} is missing (LGPL notice and Qt source offer)')
    lines = [f'{n} | {t} | {v} | {c}{" | " + note if note else ""}' for n, t, v, c, note in rows]
    lines.append(f'Qt modules shipped: {", ".join(modules)}')
    if a.report:
        pathlib.Path(a.report).write_text('\n'.join(lines) + '\n', encoding='utf-8')
    duals = [r for r in rows if r[4].startswith('dual')]
    for n, t, v, c, note in duals:
        print(f'[licence] {n}: {t} -> {c}')
    if bad:
        for b in bad:
            print(f'[licence] NOT ALLOWED: {b}')
        print(f'[licence] FAILED: {len(bad)} of {len(rows)} entries')
        return 1
    print(f'[licence] OK: {len(rows)} licence entries of {len(sbom.get("components", []))} components allowed; Qt modules: {len(modules)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
