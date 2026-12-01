#!/usr/bin/env python3
"""Summarize an authored 1080p Metal tour from correlated presentation traces."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
from statistics import median


def fields(line):
    return dict(part.split('=', 1) for part in line.split() if '=' in part)


def statistics(values):
    ordered = sorted(values)
    if not ordered:
        raise ValueError('The trace has no samples for a required metric')
    return dict(samples=len(ordered), median=median(ordered),
                p95=ordered[math.ceil(.95 * len(ordered)) - 1],
                p99=ordered[math.ceil(.99 * len(ordered)) - 1],
                maximum=ordered[-1])


def summarize(log, refresh, duration):
    pose = {}
    windows = {}
    submissions = {}
    gpu = {}
    presented = {}
    passes = defaultdict(list)
    role_peaks = defaultdict(int)
    queue = None
    memory = None
    frame_attachments = peak_attachments = 0
    for line in log.open():
        if line.startswith('PAV_CPU '):
            row = fields(line)
            pose[int(row['tick'])] = (float(row['pose']), float(row['start']))
        elif line.startswith('M4_BENCH_CPU '):
            row = fields(line)
            if row['pixels'] != '1920x1080':
                raise ValueError('A CPU record has a different physical extent')
            windows[int(row['frame'])] = (float(row['scene_ms']), int(row['draws']))
        elif line.startswith('M4_BENCH_JOIN '):
            row = fields(line)
            submissions[int(row['submission'])] = int(row['cpu_frame'])
        elif line.startswith('M1_FEEDBACK '):
            row = fields(line)
            start, end = float(row['gpu_start']), float(row['gpu_end'])
            if start > 0 and end > start:
                gpu[int(row['frame'])] = 1000 * (end - start)
        elif line.startswith('M1_PRESENT '):
            row = fields(line)
            time = float(row['timestamp'])
            if time > 0:
                presented[int(row['frame'])] = time
        elif line.startswith(('PAV_OPTICS ', 'PAV_LIGHT ')):
            row = fields(line)
            for name, value in row.items():
                if name.endswith('_ms'):
                    passes[name].append(float(value))
        elif line.startswith('PAV_QUEUE '):
            queue = fields(line)
        elif line.startswith('PAV_MEMORY '):
            memory = {key: int(value) for key, value in fields(line).items()}
        elif line.startswith('METAL_MEMORY '):
            peak_attachments = max(peak_attachments, frame_attachments)
            frame_attachments = 0
        elif line.startswith('METAL_MEMORY_ROLE '):
            name = line.split()[1]
            row = fields(line)
            size = int(row['active']) + int(row['other'])
            role_peaks[name] = max(role_peaks[name], size)
            if name != 'other_frame_resources':
                frame_attachments += size

    if not queue or queue['errors'] != '0' or queue['pixels'] != '1920x1080':
        raise ValueError('No valid completed 1080p tour')
    intervals = sorted(presented.values())
    cadence = [(b - a) * 1000 for a, b in zip(intervals, intervals[1:])]
    cadence_count = Counter(round(delta * refresh / 1000) for delta in cadence)
    joined = []
    for serial, timestamp in presented.items():
        tick = submissions.get(serial)
        if serial not in gpu or tick not in pose or tick not in windows:
            continue
        scene_time, start = pose[tick]
        cpu, draws = windows[tick]
        latency = 1000 * (timestamp - start)
        if latency > 0:
            joined.append((timestamp, scene_time, gpu[serial], latency, cpu, draws))
    joined.sort()
    if len(joined) < 100 or joined[-1][1] < duration - 1:
        raise ValueError('Trace did not cover the tour with enough joined frames')

    def table(rows):
        return {name: statistics([row[index] for row in rows]) for index, name in
                enumerate(('gpu_ms', 'cpu_to_present_ms', 'scene_cpu_ms', 'draws'), 2)}

    def segment(begin, end):
        rows = [row for row in joined if begin <= row[1] < end]
        result = table(rows)
        # Include the real displayed cadence during the window, even if a
        # callback could not be joined to CPU/GPU instrumentation.
        low, high = rows[0][0], rows[-1][0]
        display = [time for time in intervals if low <= time <= high]
        result['presented_interval_ms'] = statistics(
            [(b - a) * 1000 for a, b in zip(display, display[1:])])
        return result

    return dict(
        extent=queue['pixels'], refresh_hz=refresh, duration_seconds=duration,
        positive_presentations=len(intervals), submitted=int(queue['submitted']),
        peak_in_flight=int(queue['peak_inflight']), zero_presentation_timestamps=int(queue['zero_present_time']),
        rate_hz=(len(intervals) - 1) / (intervals[-1] - intervals[0]),
        presented_interval_ms=statistics(cadence),
        intervals_in_display_refreshes=dict(sorted(cadence_count.items())),
        joined=table(joined),
        selected_poses={
            'helmet': segment(24, 28),
            'automotive_reveal': segment(92, 103),
            'windshield_and_cabin': segment(110, 126),
            'thin_film_and_glass': segment(138, 149),
            'cornell_glass': segment(173, 185),
        },
        pass_ms={name: statistics(values) for name, values in sorted(passes.items())},
        memory=memory | dict(peak_named_attachment_bytes=max(peak_attachments, frame_attachments),
                             peak_bytes_by_role=dict(role_peaks)),
    )


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--refresh', type=float, default=180)
    parser.add_argument('--duration', type=float, default=206)
    args = parser.parse_args()
    print(json.dumps(summarize(args.trace, args.refresh, args.duration), indent=2))
