"""Live Wayland GUI + IPC smoke test for unified AIGirl (Antigravity + Codex + binding)."""
from pathlib import Path
import datetime
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]

with tempfile.TemporaryDirectory(prefix='aigirl-gui-smoke-') as tmp:
    temp = Path(tmp)
    sock = temp / 'aigirl.sock'
    cfg = temp / 'config.json'
    agy_app = temp / 'agy_app'
    agy_cli = temp / 'agy_cli'
    agy_logs = temp / 'agy_logs'
    codex_home = temp / 'codex'

    (agy_app / 'brain/c1/.system_generated/logs').mkdir(parents=True)
    (agy_cli / 'brain/c2/.system_generated/logs').mkdir(parents=True)
    agy_logs.mkdir(parents=True)
    (codex_home / 'sessions/2026/12/01').mkdir(parents=True)

    now_iso = datetime.datetime.now(datetime.timezone.utc).isoformat()
    tx = agy_app / 'brain/c1/.system_generated/logs/transcript.jsonl'
    tx.write_text(json.dumps({
        'step_index': 0, 'source': 'MODEL', 'type': 'PLANNER_RESPONSE',
        'status': 'DONE', 'created_at': now_iso, 'model': 'gemini-4-hydrogen-xhigh'
    }) + '\n')

    rollout = codex_home / 'sessions/2026/12/01/rollout-app.jsonl'
    rollout.write_text(
        json.dumps({'timestamp': now_iso, 'type': 'session_meta',
                    'payload': {'id': 't1', 'source': 'vscode', 'originator': 'Codex Desktop', 'cwd': '/ws/a'}}) + '\n' +
        json.dumps({'timestamp': now_iso, 'type': 'turn_context', 'payload': {'model': 'gpt-6.2-sol'}}) + '\n' +
        json.dumps({'timestamp': now_iso, 'type': 'event_msg',
                    'payload': {'type': 'token_count', 'rate_limits': {
                        'primary': {'used_percent': 41}, 'secondary': {'used_percent': 24}
                    }}}) + '\n' +
        json.dumps({'timestamp': now_iso, 'type': 'event_msg', 'payload': {'type': 'task_complete'}}) + '\n'
    )

    mock_agy = temp / 'mock-agy.sh'
    mock_agy.write_text(
        '#!/usr/bin/env bash\n'
        'cat <<EOF\n'
        '{"conversation_id":"","status":"SUCCESS","command":{"name":"usage","data":{"groups":[{"name":"Gemini Models","description":"Gemini 4 Hydrogen","buckets":[{"id":"gemini-weekly","window":"weekly","remaining_fraction":0.88,"reset_time":"2099-12-08T09:43:52Z"},{"id":"gemini-5h","window":"5h","remaining_fraction":0.63,"reset_time":"2099-12-02T00:52:41Z"}]}]}}}\n'
        'EOF\n'
    )
    mock_agy.chmod(0o755)

    cfg.write_text(json.dumps({'target': 'antigravity-app', 'wander_enabled': False, 'appearance': {'hotkey': ''}}))
    env = dict(os.environ,
               AIGIRL_SOCKET_PATH=str(sock),
               AIGIRL_CONFIG_FILE=str(cfg),
               AIGIRL_AGY_APP_HOME=str(agy_app),
               AIGIRL_AGY_CLI_HOME=str(agy_cli),
               AIGIRL_AGY_IDE_LOGS=str(agy_logs),
               AIGIRL_AGY_BIN=str(mock_agy),
               CODEX_HOME=str(codex_home))
    env.pop('AIGIRL_NO_CONFIG', None)
    env.pop('CODEXGIRL_SESSION_FILE', None)
    env.pop('AIGIRL_CODEX_SESSION_FILE', None)
    env.pop('AIGIRL_CODEX_APP_SERVER_SOCKET', None)

    def ipc(command, **args):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(3)
            client.connect(str(sock))
            client.sendall(json.dumps(dict(command=command, **args)).encode())
            with client.makefile('rb') as reply:
                return json.loads(reply.readline())

    def wait_for_pose(pose):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            status = ipc('status')
            if status['state'] == pose:
                return status
            time.sleep(.05)
        raise AssertionError(f'Expected mascot pose {pose}: {status}')

    with (temp / 'gui.log').open('w+') as log:
        gui = subprocess.Popen([str(ROOT / 'bin/ai-girl'), '--no-welcome'], env=env, stdout=log, stderr=log)
        try:
            for _ in range(80):
                if gui.poll() is not None:
                    log.seek(0)
                    raise AssertionError(log.read())
                if sock.exists():
                    break
                time.sleep(.05)
            else:
                raise AssertionError('GUI socket did not appear')

            st = ipc('status')
            assert st['status'] == 'ok', st
            assert st['active_env'] == 'antigravity-app', st
            assert st['character'] == '4-hydrogen', st
            assert st['limits_visible'] is True, f'Antigravity girl must show limit circles: {st}'
            assert not st['speech_visible'], 'Silent mode must hide startup bubble'
            assert not st['welcome_visible'], '--no-welcome must keep welcome hidden'
            assert ipc('say', text='nope')['status'] == 'error', 'say must remain disabled'
            assert st['state'] == 'idle', st
            assert ipc('state', state='sleep')['status'] == 'error'

            # Verify live Antigravity quota percentages populate both 5h (green) and weekly (purple)
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                st = ipc('status')
                rl = st.get('rate_limits', {})
                if rl.get('source') == 'antigravity' and 'primary' in rl and 'secondary' in rl:
                    break
                time.sleep(.05)
            else:
                raise AssertionError(f'Antigravity limits did not load: {st}')
            assert abs(rl['primary']['remaining_percent'] - 63.0) < 0.01, rl
            assert abs(rl['secondary']['remaining_percent'] - 88.0) < 0.01, rl

            # Open Welcome Window via IPC and verify it becomes visible cleanly
            wres = ipc('welcome')
            assert wres['status'] == 'ok', wres
            time.sleep(.2)
            st = ipc('status')
            assert st['welcome_visible'], f'Welcome window must become visible: {st}'

            assert not st['mascot_visible'], st
            assert st['panel']['floating_window'], st['panel']
            before = st['position']
            for page in ('characters', 'connections', 'appearance', 'settings', 'home'):
                assert ipc('panel', action='section', section=page)['status'] == 'ok'
                assert ipc('status')['panel']['page'] == page
            assert ipc('panel', action='section', section='appearance')['status'] == 'ok'
            assert ipc('switch', character='6.2-sol')['status'] == 'ok'
            time.sleep(.48)
            themed = ipc('status')
            assert themed['panel']['page'] == 'appearance' and themed['panel']['accent'] == '#F0A36F', themed
            assert ipc('state', state='thinking')['status'] == 'ok'
            assert ipc('status')['panel']['accent'] == '#F0A36F'
            assert ipc('state', state='auto')['status'] == 'ok'
            assert ipc('switch', character='auto')['status'] == 'ok'
            assert ipc('panel', action='hide')['status'] == 'ok'
            time.sleep(.35)
            st = ipc('status')
            assert not st['welcome_visible'] and st['mascot_visible'], st
            assert st['position'] == before, st
            assert ipc('panel', action='show')['status'] == 'ok'
            assert ipc('status')['panel']['page'] == 'appearance'

            assert ipc('panel', action='section', section='home')['status'] == 'ok'
            with tx.open('a') as f:
                f.write(json.dumps({'step_index': 1, 'source': 'USER_EXPLICIT', 'type': 'USER_INPUT',
                                    'status': 'DONE', 'content': '<USER_REQUEST>Check files</USER_REQUEST>'}) + '\n')
            wait_for_pose('thinking')
            with tx.open('a') as f:
                f.write(json.dumps({'step_index': 2, 'source': 'MODEL', 'type': 'PLANNER_RESPONSE',
                                    'status': 'DONE', 'model': 'gemini-4-neon'}) + '\n')
            completed = wait_for_pose('task_complete')
            assert completed['character'] == '4-neon' and completed['panel']['page'] == 'home', completed
            wait_for_pose('idle')

            # Toggle provider tracking flags via IPC (unbind Codex, then restore via unbind)
            tres = ipc('bind', track_codex_app=False, track_codex_cli=False)
            assert tres['status'] == 'ok', tres
            time.sleep(.15)
            st = ipc('status')
            assert st['binding']['track_codex_app'] is False, st
            assert st['binding']['track_codex_cli'] is False, st

            # Bind to Codex App via IPC and verify instant character + env switch + config save
            res = ipc('bind', target='codex-app')
            assert res['status'] == 'ok', res
            time.sleep(.2)
            st = ipc('status')
            assert st['active_env'] == 'codex-app', st
            assert st['character'] == '6.2-sol', st
            assert json.loads(cfg.read_text())['target'] == 'codex-app'

            assert ipc('switch', character='4-hydrogen')['status'] == 'ok'
            hydrogen = ipc('status')
            assert hydrogen['character'] == '4-hydrogen' and hydrogen['active_env'] == 'codex-app', hydrogen
            assert hydrogen['rate_limits']['primary']['remaining_percent'] == 59, hydrogen
            assert hydrogen['rate_limits']['secondary']['remaining_percent'] == 76, hydrogen
            assert ipc('switch', character='auto')['status'] == 'ok'

            assert ipc('session', id='t1')['status'] == 'ok'
            assert json.loads(cfg.read_text())['codex_session_id'] == 't1'
            active = ipc('diagnostics')['active']
            assert active['source'] == 'codex-desktop' and active['state'] == 'COMPLETED', active
            assert ipc('session', id='missing')['status'] == 'error'

            def codex_record(type_, payload):
                return json.dumps({'timestamp': datetime.datetime.now(datetime.timezone.utc).isoformat(),
                                   'type': type_, 'payload': payload}) + '\n'

            with rollout.open('a') as f:
                f.write(codex_record('event_msg', {'type': 'task_started', 'turn_id': 'turn-gui'}) +
                        codex_record('response_item', {'type': 'function_call', 'name': 'exec_command',
                                                      'call_id': 'private-test-tool', 'arguments': 'PRIVATE_TEXT'}) +
                        codex_record('turn_context', {'turn_id': 'turn-gui', 'model': 'gpt-6.2-astra', 'effort': 'xhigh'}))
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                st = ipc('status')
                if st['character'] == '6.2-astra' and st['state'] == 'working':
                    break
                time.sleep(.05)
            else:
                raise AssertionError(f'Codex model should change without resetting the working sprite: {st}')
            diagnostics = ipc('diagnostics')
            assert diagnostics['active']['state'] == 'TOOL_CALL', diagnostics
            assert diagnostics['active']['effort'] == 'xhigh', diagnostics
            assert 'PRIVATE_TEXT' not in json.dumps(diagnostics), diagnostics
            assert ipc('panel', action='hide')['status'] == 'ok'
            assert ipc('switch', character='4-hydrogen')['status'] == 'ok'
            with rollout.open('a') as f:
                f.write(codex_record('event_msg', {'type': 'task_complete', 'turn_id': 'turn-gui'}))
            completed = wait_for_pose('task_complete')
            assert completed['character'] == '4-hydrogen' and completed['active_env'] == 'codex-app', completed
            wait_for_pose('idle')
            assert ipc('status')['mascot_visible']
            assert ipc('switch', character='auto')['status'] == 'ok'
            assert ipc('session', id='auto')['status'] == 'ok'
            assert json.loads(cfg.read_text())['codex_session_id'] == ''

            # Bind to a custom IDE window + workspace
            res = ipc('bind', window='Unity', env='antigravity-app', workspace='/ws/unity')
            assert res['status'] == 'ok', res
            time.sleep(.2)
            st = ipc('status')
            assert st['active_env'] == 'antigravity-app', st
            assert st['binding']['target'] == 'window', st
            assert st['binding']['window']['wm_class'] == 'Unity', st
            assert st['binding']['window']['workspace_path'] == '/ws/unity', st

            # Gratitude in Antigravity chat shows bubble briefly
            with tx.open('a') as f:
                now2 = datetime.datetime.now(datetime.timezone.utc).isoformat()
                f.write(json.dumps({'step_index': 3, 'source': 'USER_EXPLICIT', 'type': 'USER_INPUT',
                                    'status': 'DONE', 'created_at': now2,
                                    'content': '<USER_REQUEST>\nСпасибо!\n</USER_REQUEST>'}) + '\n')
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                st = ipc('status')
                if st['speech_visible'] and st['activity'] == 'petted':
                    break
                time.sleep(.1)
            else:
                raise AssertionError(f'Gratitude did not trigger speech bubble: {st}')

            assert ipc('unbind')['status'] == 'ok'
            st = ipc('status')
            assert st['binding']['track_codex_app'] is True, st
            assert st['binding']['track_codex_cli'] is True, st
            assert ipc('quit')['status'] == 'ok'
            gui.wait(timeout=4)
            assert gui.returncode == 0
            print('Live GUI + IPC + welcome + binding + gratitude smoke test passed')
        finally:
            if gui.poll() is None:
                gui.terminate()
                gui.wait(timeout=3)
