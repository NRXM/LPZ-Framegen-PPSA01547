#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The automatic update (auto/pm_update.h) against a small stand-in for PS5 Payload Manager's Payload API.
usage: python3 source/tools/test/check_pm_update.py [compiler]"""
import http.server, json, os, subprocess, sys, tempfile, threading, urllib.parse
HERE = os.path.dirname(os.path.abspath(__file__)); CC = sys.argv[1] if len(sys.argv) > 1 else 'gcc'
SLOT = 'repo/lpz-framegen-1003@1a2b3c4d'; seen = []; answers = {}
class H(http.server.BaseHTTPRequestHandler):
    def do(self):
        u = urllib.parse.urlparse(self.path); q = dict(urllib.parse.parse_qsl(u.query)); a = u.path.rsplit('/', 1)[1]
        seen.append((self.command, a, q)); st, body = answers[a]
        if self.command == 'POST': assert self.headers['X-PLDMGR-Request'] == '1' and self.headers['Content-Length'] == '0'
        b = body if isinstance(body, bytes) else json.dumps(body, separators=(',', ':')).encode()
        self.send_response(st); self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b)
    do_GET = do_POST = do
    def log_message(self, *a): pass
srv = http.server.HTTPServer(('127.0.0.1', 0), H); threading.Thread(target=srv.serve_forever, daemon=True).start()
T = tempfile.TemporaryDirectory(); CFG = T.name + '/config.txt'
def build(out, port):
    subprocess.run([CC, '-Wall', '-Werror', '-Wno-unused-function', '-fsanitize=address,undefined', '-g', '-DLPZ_GAME=1003', '-DLPZ_VERSION="2.0.0-1003.6"', '-DPM_PORT=%d' % port,
                    '-DPM_CONFIG="%s"' % CFG, '-o', out, HERE + '/pm_update_host.c', '-pthread'], check=True)
build(T.name + '/t', srv.server_port); build(T.name + '/closed', 1)
def slot(new='2.0.0-1003.7', old='2.0.0-1003.6', upd=True, **k):
    return dict({'slot': SLOT, 'kind': 'repo', 'installed_version': old, 'source_name': 'a "quoted" {name}]', 'latest_version': new,
                 'update_available': upd, 'updatable': True, 'stale': False}, **k)
def status(*s): return 200, {'ok': True, 'id': 'lpz-framegen-1003', 'installed': bool(s), 'slots': list(s)}
def err(st, e): return st, {'ok': False, 'error': e, 'message': 'x'}
def updated(v='2.0.0-1003.7'): return 200, {'ok': True, 'updated': True, 'slot': SLOT, 'previous_version': '2.0.0-1003.6', 'version': v}
OK = 200, {'ok': True, 'slot': SLOT, 'version': '2.0.0-1003.7'}
LOCAL = {'slot': 'local/lpz-framegen', 'kind': 'local', 'installed_version': '', 'update_available': False, 'updatable': False, 'reason': 'local_slot'}
bad = 0
def case(name, want, calls, text, st, up=None, la=OK, cfg='', game=False, exe='t'):
    global bad
    seen.clear(); answers.update(status=st, update=up, launch=la); open(CFG, 'w').write(cfg)
    env = dict(os.environ, **({'GAME': '1'} if game else {}))
    r = subprocess.run([T.name + '/' + exe], capture_output=True, text=True, env=env, timeout=30)
    ok = r.returncode == 0 and want in r.stdout and text in r.stdout and [c[1] for c in seen] == calls and all(c[2].get('slot', SLOT) == SLOT for c in seen)
    bad += not ok; print('ok  ' if ok else 'FAIL', name)
    if not ok: print('   ', want, calls, repr(text), '\n   ', r.stdout, r.stderr[-1500:], seen)
S, U, L = 'status', 'update', 'launch'
case('new version: update and restart', 'check=2 launch=1', [S, U, L], '2.0.0-1003.7 stored', status(slot()), updated())
case('beside a local copy', 'check=2 launch=1', [S, U, L], 'stored', status(LOCAL, slot()), updated())
case('10 is newer than 9', 'check=2 launch=1', [S, U, L], 'stored', status(slot('2.0.0-1003.10')), updated('2.0.0-1003.10'))
case('up to date', 'check=0', [S], 'up to date', status(slot('2.0.0-1003.6', upd=False)))
case('same version again: no restart loop', 'check=0', [S, U], 'no restart', status(slot('2.0.0-1003.6')), updated('2.0.0-1003.6'))
case('older version in the catalog: no restart', 'check=0', [S, U], 'no restart', status(slot('2.0.0-1003.5', '2.0.0-1003.4')), updated('2.0.0-1003.5'))
case('uploaded by hand', 'check=0', [S], 'not installed from its Payload Manager source', status(LOCAL))
case('not installed', 'check=0', [S], 'not installed from its Payload Manager source', status())
case('not in the catalog any more', 'check=0', [S], 'up to date', status(slot(upd=False, updatable=False, reason='not_in_catalog')))
case('catalog not reachable: again later', 'check=1', [S], 'could not be downloaded', status(slot(upd=False, stale=True)))
case('auto_update=0: only a notice', 'check=0', [S], 'notify: LPZ 2.0.0-1003.7 is available', status(slot()), cfg='frame_gen=1\nauto_update=0\n')
case('network=0: nothing at all', 'check=0', [], 'network=0', status(slot()), cfg='network=0\n')
case('game open: no download', 'check=1', [S], 'is available', status(slot()), game=True)
case('API turned off', 'check=0', [S], 'Payload API is turned off', err(403, 'api_disabled'))
case('old Payload Manager', 'check=0', [S], '0.6.5 or newer', (404, b'Not Found'))
case('no Payload Manager', 'check=1', [], 'no answer', status(), exe='closed')
case('busy: again later', 'check=1', [S, U], 'HTTP 409 busy', status(slot()), err(409, 'busy'))
case('download failed: again later', 'check=1', [S, U], 'download_failed', status(slot()), err(502, 'download_failed'))
case('restart failed', 'check=2 launch=0', [S, U, L], 'launch_failed', status(slot()), updated(), err(500, 'launch_failed'))
case('broken answer', 'check=0', [S], 'log: ', (200, b'{"ok":true,"slots":[{"slot":"x\\'))
case('answer too long', 'check=', [S], '', (200, b'{"ok":true,"slots":[' + b'{"kind":"x"},' * 5000 + b']}'))
print('ALL OK' if not bad else '%d FAILED' % bad); sys.exit(bad != 0)
