"""Checks the interface translations.

Collects every string passed to Tr("...") / TrF("...") in src/ and include/, then reports for each
config/Languages/<code>.json which strings are missing and which translations have
different placeholders ({}, %s ...) than the English text. Exit code 1 when anything is wrong.

    python tools/i18n_check.py            # report
    python tools/i18n_check.py --template # also rewrite config/Languages/_template.json
"""
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CALL = re.compile(r'\bTr[FN]?\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)')
LIT = re.compile(r'"((?:[^"\\]|\\.)*)"')
PH = re.compile(r"%[-+ #0]*\d*(?:\.\d+)?(?:zu|llu|lld|ll[dux]|l[dux]|[dfsxXuci])|%%|\{[^{}]*\}")


def unescape(s):
    return s.replace('\\"', '"').replace('\\n', '\n').replace('\\\\', '\\')


def collect():
    found = []
    seen = set()
    files = []
    for top in ('src', 'include'):
        for ext in ('*.cpp', '*.h'):
            files += glob.glob(os.path.join(ROOT, top, '**', ext), recursive=True)
    for f in sorted(files):
        for m in CALL.finditer(open(f, encoding='utf-8').read()):
            key = unescape(''.join(LIT.findall(m.group(1)))).split('##')[0]
            if key and key not in seen:
                seen.add(key)
                found.append(key)
    return found


def main():
    keys = collect()
    ok = True
    lang_dir = os.path.join(ROOT, 'config', 'Languages')
    for path in sorted(glob.glob(os.path.join(lang_dir, '*.json'))):
        name = os.path.basename(path)
        if name.startswith('_'):
            continue
        strings = json.load(open(path, encoding='utf-8')).get('strings', {})
        missing = [k for k in keys if k not in strings]
        bad = [k for k, v in strings.items() if v and PH.findall(k) != PH.findall(v)]
        print(f'{name}: {len(keys)} strings in code, {len(missing)} missing, {len(bad)} placeholder mismatches')
        for k in missing:
            print('  missing:', json.dumps(k, ensure_ascii=False))
        for k in bad:
            print('  placeholders differ:', json.dumps(k, ensure_ascii=False))
        ok = ok and not missing and not bad
    if '--template' in sys.argv:
        tmpl = {'code': 'xx', 'name': 'Language name', 'strings': {k: '' for k in keys}}
        json.dump(tmpl, open(os.path.join(lang_dir, '_template.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
        print('template written:', len(keys), 'strings')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
