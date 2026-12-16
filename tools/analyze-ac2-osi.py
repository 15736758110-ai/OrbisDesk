#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize saved AC2 OSI diagnostics and thread snapshots without console access.

Update is the Orbit API pump, not an application request or proof of a waiting
thread. A cumulative Ubisoft log can contain multiple game sessions. Saved x86
contexts are the last WoW64 transition, not atomic native thread observations.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re


def osi_sessions(text):
    sessions = []
    current = None
    for line in text.splitlines():
        match = re.search(r'PWUBI t=(\d+) tid=([0-9a-fA-F]+) orbit_r2 (.*)', line)
        if not match:
            continue
        tick, tid, detail = match.groups()
        tick = int(tick)
        if 'OSI open serial=' in detail:
            current = {'open_tick': tick, 'open_tid': tid, 'frames': [], 'updates': []}
            sessions.append(current)
        if current is None:
            continue
        frame = re.search(r'OSI frame=(\d+) id=(\d+) flags=(\d+) bytes=(\d+) payload=([0-9a-fA-F]*)', detail)
        if frame:
            ordinal, kind, flags, size = map(int, frame.groups()[:4])
            payload = bytes.fromhex(frame[5]) if len(frame[5]) % 2 == 0 else None
            item = {'tick': tick, 'ordinal': ordinal, 'id': kind, 'flags': flags,
                    'bytes': size, 'payload_complete': payload is not None and len(payload) == size,
                    'no_reply_logged': '(no reply)' in detail}
            if kind == 1 and size == 16 and item['payload_complete']:
                item['pair'] = [f'{int.from_bytes(payload[i:i+8], "big"):016x}' for i in (0, 8)]
            current['frames'].append(item)
        update = re.search(r'Update calls=(\d+) in (\d+) ms osi_open=(\d+) frames=(\d+)', detail)
        if update:
            calls, duration, opened, count = map(int, update.groups())
            current['updates'].append({'tick': tick, 'calls': calls, 'duration_ms': duration,
                                       'open': bool(opened), 'frame_count': count,
                                       'calls_per_second': calls * 1000 / duration if duration else None})
    for session in sessions:
        if not session['frames']:
            continue
        last = session['frames'][-1]
        later = [u for u in session['updates'] if u['tick'] >= last['tick']]
        duration = sum(u['duration_ms'] for u in later)
        session['after_last_frame'] = {
            'observed_ms': max((u['tick'] - last['tick'] for u in later), default=0),
            'reported_update_intervals_ms': duration,
            'update_calls': sum(u['calls'] for u in later),
            'update_calls_per_second': sum(u['calls'] for u in later) * 1000 / duration if duration else None,
            'counter_stays_at_last_frame': bool(later) and all(u['frame_count'] == last['ordinal'] for u in later),
            'limits': 'Update intervals can overlap the last frame. These are API pump calls, not repeated OSI requests.'}
    return sessions


def thread_dumps(text, image_base=None, image_size=None):
    dumps = []
    current = None
    for line in text.splitlines():
        if 'PWDUMP begin ' in line:
            current = {'complete': False, 'threads': {}}
            dumps.append(current)
        if current is None:
            continue
        match = re.search(r'PWDUMP thread=([0-9a-fA-F]+) (.*)', line)
        if match:
            tid, detail = match.groups()
            thread = current['threads'].setdefault(tid, {'frames': []})
            context = re.match(r'x86 eip=([0-9a-fA-F]+) esp=([0-9a-fA-F]+) ebp=([0-9a-fA-F]+)', detail)
            if context:
                thread['x86'] = dict(zip(('eip', 'esp', 'ebp'), (int(v, 16) for v in context.groups())))
            frame = re.match(r'x86 frame (\d+) ret=([0-9a-fA-F]+)', detail)
            if frame:
                thread['frames'].append(int(frame[2], 16))
            if 'context_error=' in detail or 'open_error=' in detail:
                thread['error'] = detail
        end = re.search(r'PWDUMP end threads=(\d+)', line)
        if end:
            current['complete'] = True
            current['reported_threads'] = int(end[1])
            current = None
    comparison = []
    complete = [d for d in dumps if d['complete']]
    if len(complete) >= 2:
        first, second = complete[-2:]
        for tid in sorted(first['threads'].keys() | second['threads'].keys()):
            before, after = first['threads'].get(tid), second['threads'].get(tid)
            item = {'tid': tid, 'comparable_x86': bool(before and after and 'x86' in before and 'x86' in after)}
            if item['comparable_x86']:
                item['same_saved_x86'] = before['x86'] == after['x86']
                item['same_return_frames'] = before['frames'] == after['frames']
                if image_base is not None and image_size is not None:
                    for label, thread in (('before', before), ('after', after)):
                        item[label + '_game_rvas'] = [f'{address-image_base:x}' for address in
                            [thread['x86']['eip'], *thread['frames']]
                            if image_base <= address < image_base + image_size]
            comparison.append(item)
    return {'samples': dumps, 'last_complete_comparison': comparison,
            'limits': 'Last saved WoW64 x86 transitions; non-atomic snapshots. Unchanged stacks do not prove normal waits or absence of deadlock.'}


def analyze(run, ubi):
    markers = re.findall(r'entered_launcher log=([^\r\n]+)', run)
    versions = re.findall(r'app_version=([^\s]+)', run)
    image = re.search(r'guest32 image L"AssassinsCreedIIGame.exe" at ([0-9a-fA-F]+) preferred 0x[0-9a-fA-F]+ size 0x([0-9a-fA-F]+)', run)
    base, size = (int(v, 16) for v in image.groups()) if image else (None, None)
    return {'run_markers': markers, 'versions': versions, 'game_base': base, 'game_size': size,
            'osi_sessions': osi_sessions(ubi), 'thread_dumps': thread_dumps(run, base, size),
            'correlation': 'Separate logs are not cryptographically session-linked. Check capture receipts and DLL identity before attributing OSI messages to this run.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run-log', required=True, type=Path)
    parser.add_argument('--ubi-log', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error('output already exists; preserve previous evidence')
    raw = {name: path.read_bytes() for name, path in (('run', args.run_log), ('ubisoft', args.ubi_log))}
    result = analyze(raw['run'].decode(errors='replace'), raw['ubisoft'].decode(errors='replace'))
    result['analyzer_sha256'] = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    result['inputs'] = {name: {'path': str(path.resolve()), 'sha256': hashlib.sha256(raw[name]).hexdigest(), 'bytes': len(raw[name])}
                        for name, path in (('run', args.run_log), ('ubisoft', args.ubi_log))}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('x', encoding='utf-8') as stream:
        json.dump(result, stream, indent=2)
        stream.write('\n')
    print(f'{len(result["osi_sessions"])} OSI sessions; {len(result["thread_dumps"]["samples"])} snapshots; {args.output}')


if __name__ == '__main__':
    main()
