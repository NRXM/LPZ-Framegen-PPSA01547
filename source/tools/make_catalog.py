#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes payloads.json, the source for PS5 Payload Manager (format: CUSTOM_REPOSITORIES.md in itsPLK/ps5-payload-manager), from the
committed ELFs: version and SHA-256 come from the files themselves, so the catalog cannot name another build.
usage: python3 source/tools/make_catalog.py [--check]     (--check: only compare, exit code 1 if payloads.json is out of date)"""
import datetime, hashlib, json, os, re, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
REPO = 'NRXM/LPZ-Framegen-PPSA01547'
RAW = 'https://raw.githubusercontent.com/%s/main/' % REPO
OUT = os.path.join(ROOT, 'payloads.json')
# id: never change it. LPZ asks for its own updates with it (PM_ID in source/auto/pm_update.h)
ITEMS = [('1003', 'lpz_framegen.elf', '01.003.001', 'LPZ Framegen'),
         ('1002', 'lpz_framegen_1002.elf', '01.002.001', 'LPZ Framegen (game 01.002.001)')]
old = {}
if os.path.exists(OUT):
    old = {p['id']: p for p in json.load(open(OUT, encoding='utf-8'))['payloads']}
entries = []
for g, fn, game, name in ITEMS:
    b = open(os.path.join(ROOT, 'install', 'payload', fn), 'rb').read()
    v = set(re.findall(rb'\d+\.\d+\.\d+-%s\.\d+' % g.encode(), b))
    assert len(v) == 1, (fn, 'version not found or not unique', v)
    i, ck, v = 'lpz-framegen-' + g, hashlib.sha256(b).hexdigest(), v.pop().decode()
    same = old.get(i, {}).get('checksum') == ck and old[i].get('last_update')
    entries.append({
        'id': i, 'name': name, 'filename': fn, 'version': v,
        'last_update': same or datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%d'),
        'category': 'Games', 'author': 'Lilpez, NRXM (port)',
        'description': 'Frame generation for GTA VI %s (PPSA01547, PPSA38500, PPSA29660) on a base PS5: 30 to 60 FPS. '
                       'Load only one LPZ Framegen, the one for your game version.' % game,
        'url': RAW + 'install/payload/' + fn, 'checksum': ck,
        'source': 'https://github.com/' + REPO, 'details_url': RAW + 'README.md'})
new = json.dumps({'name': 'LPZ Framegen (PPSA01547)', 'payloads': entries}, indent=2, ensure_ascii=False) + '\n'
if '--check' in sys.argv:
    if open(OUT, encoding='utf-8').read() != new:
        sys.exit('payloads.json does not match the ELFs in install/payload: run python3 source/tools/make_catalog.py')
    print('payloads.json matches:', ', '.join(e['version'] for e in entries))
else:
    open(OUT, 'w', encoding='utf-8', newline='\n').write(new); print(new, end='')
