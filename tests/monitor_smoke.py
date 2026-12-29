"""Regression: aigirl-monitor detects IDE and CLI targets and respects config bindings."""
from pathlib import Path
import fcntl
import json
import os
import re
import socket
import subprocess
import shutil
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BINARY = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'bin/aigirl-monitor'

with tempfile.TemporaryDirectory(prefix='aigirl-monitor-') as tmp:
    folder = Path(tmp)
    proc = folder / 'proc'
    proc.mkdir()
    launches = folder / 'launches'
    pet = folder / 'fake-pet'
    pet.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "' + str(launches) + '"\n')
    pet.chmod(0o755)
    cfg = folder / 'config.json'
    cfg.write_text(json.dumps({'target': 'antigravity-app'}))

    def add(pid, exe, comm, args):
        process = proc / str(pid)
        process.mkdir()
        (process / 'exe').symlink_to(exe)
        (process / 'comm').write_text(comm + '\n')
        (process / 'cmdline').write_bytes(b'\0'.join(a.encode() for a in args) + b'\0')
        (process / 'status').write_text('State:\tS (sleeping)\nPPid:\t1\n')

    def count():
        return len(launches.read_text().splitlines()) if launches.exists() else 0

    add(1, '/new/release/bin/codex', 'codex', ['codex', 'app-server', 'daemon'])
    add(2, '/new/release/bin/codex', 'codex', ['codex'])  # Should be ignored while bound to antigravity-app
    sock_path = folder / 'aigirl.sock'
    env = dict(os.environ, AIGIRL_CONFIG_FILE=str(cfg), AIGIRL_SOCKET_PATH=str(sock_path))
    env.pop('AIGIRL_NO_CONFIG', None)
    # Simulate systemd --user environment where XDG_SESSION_ID is unset.
    env.pop('XDG_SESSION_ID', None)

    monitor = subprocess.Popen([str(BINARY), '--pet', str(pet), '--proc-root', str(proc)],
                               env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        time.sleep(.7)
        assert count() == 0, 'Unbound Codex CLI triggered monitor bound to antigravity-app'

        add(3, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
        deadline = time.monotonic() + 3
        while count() == 0 and time.monotonic() < deadline:
            time.sleep(.1)
        assert count() == 1, 'Bound Antigravity App launch was missed'
        assert launches.read_text().strip() == '--watch'

        shutil.rmtree(proc / '3')
        cfg.write_text(json.dumps({'target': 'codex-app'}))
        time.sleep(.7)
        add(4, '/usr/lib/chatgpt/ChatGPT', 'ChatGPT', ['/usr/lib/chatgpt/ChatGPT'])
        deadline = time.monotonic() + 3
        while count() < 2 and time.monotonic() < deadline:
            time.sleep(.1)
        assert count() == 2, 'Bound Codex App launch was missed'

        # Regression: when companion is already alive on socket, monitor must NOT spawn ai-girl --watch
        shutil.rmtree(proc / '4')
        time.sleep(.7)
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as srv:
            srv.bind(str(sock_path))
            srv.listen(4)
            add(5, '/usr/lib/chatgpt/ChatGPT', 'ChatGPT', ['/usr/lib/chatgpt/ChatGPT'])
            time.sleep(.9)
            assert count() == 2, 'Monitor must not relaunch companion when already alive on socket'

        # Regression: watch_environment=false disables auto-close while autostart still launches --no-welcome
        shutil.rmtree(proc / '5')
        cfg.write_text(json.dumps({'target': 'antigravity-app', 'watch_environment': False}))
        time.sleep(.7)
        add(6, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
        deadline = time.monotonic() + 3
        while count() < 3 and time.monotonic() < deadline:
            time.sleep(.1)
        assert count() == 3, 'Autostart with watch_environment=false did not launch companion'
        assert launches.read_text().splitlines()[-1] == '--no-welcome', \
            f'Expected --no-welcome when watch_environment=false, got {launches.read_text().splitlines()[-1]!r}'

        # Regression: a second aigirl-monitor for the same socket scope must exit immediately (single-instance lock)
        dup_monitor = subprocess.Popen([str(BINARY), '--pet', str(pet), '--proc-root', str(proc)],
                                       env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            rc = dup_monitor.wait(timeout=3)
            assert rc == 0, f'Duplicate monitor expected clean exit 0, got {rc}'
        finally:
            if dup_monitor.poll() is None:
                dup_monitor.terminate()
                dup_monitor.communicate(timeout=3)

        # Regression: when ai-girl holds its startup single-instance lock BEFORE binding socket,
        # monitor must treat companion as alive and NOT launch a duplicate ai-girl.
        shutil.rmtree(proc / '6')
        time.sleep(.7)
        lock_file = Path(str(sock_path) + '.lock')
        with lock_file.open('w') as lf:
            fcntl.flock(lf.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            try:
                add(7, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
                time.sleep(.9)
                assert count() == 3, 'Monitor launched duplicate companion while app startup lock was held'
            finally:
                fcntl.flock(lf.fileno(), fcntl.LOCK_UN)

        # Regression: manual close (dismiss marker) suppresses relaunch on the VERY FIRST close
        # even when monitor runs under systemd --user (no XDG_SESSION_ID), clears once all AI apps
        # close, and re-arms on the next launch.
        shutil.rmtree(proc / '7')
        time.sleep(.7)
        dismiss_file = Path(str(sock_path) + '.dismissed')
        if sys.platform == 'darwin':
            raw_boot = subprocess.check_output(['sysctl', '-n', 'kern.boottime'], text=True).strip()
            sec_match = re.search(r'sec\s*=\s*(\d+)', raw_boot)
            boot_token = f'macos:{sec_match.group(1)}' if sec_match else 'macos:unknown'
            stale_token = 'macos:1'
        else:
            boot_id = Path('/proc/sys/kernel/random/boot_id').read_text().strip()
            boot_token = f'linux:{boot_id}'
            stale_token = 'linux:00000000-0000-0000-0000-000000000000'
        dismiss_file.write_text(boot_token + '\n')
        add(8, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
        time.sleep(1.0)
        assert count() == 3, 'Monitor relaunched companion despite manual dismiss marker while AI app is open'
        assert dismiss_file.exists(), 'Dismiss marker was cleared prematurely while AI app was still open'

        shutil.rmtree(proc / '8')
        deadline = time.monotonic() + 3
        while dismiss_file.exists() and time.monotonic() < deadline:
            time.sleep(.1)
        assert not dismiss_file.exists(), 'Monitor did not clear dismiss marker after all AI apps closed'

        add(9, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
        deadline = time.monotonic() + 3
        while count() < 4 and time.monotonic() < deadline:
            time.sleep(.1)
        assert count() == 4, 'Monitor did not re-arm and launch companion when AI app reopened'

        # Regression: stale dismiss marker from an earlier boot/session must be ignored and cleaned up.
        shutil.rmtree(proc / '9')
        time.sleep(.7)
        dismiss_file.write_text(stale_token + '\n')
        add(10, '/opt/Google Antigravity/antigravity', 'antigravity', ['/opt/Google Antigravity/antigravity'])
        deadline = time.monotonic() + 3
        while count() < 5 and time.monotonic() < deadline:
            time.sleep(.1)
        assert count() == 5, 'Monitor blocked launch on stale boot dismiss marker'
        assert not dismiss_file.exists(), 'Monitor did not remove stale boot dismiss marker'

        print('Monitor IDE/CLI binding checks passed')
    finally:
        monitor.terminate()
        monitor.communicate(timeout=3)
