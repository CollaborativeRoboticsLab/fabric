#!/usr/bin/env python3

import ctypes
import json
import os
import resource
import signal
import sqlite3
import struct
import subprocess
import sys
from contextlib import closing
from pathlib import Path

from export_retrieval_prompt_audit import build_audit
from summarize_planner_prompt_audit import build_report


MAX_DATABASE_BYTES = 16 * 1024 * 1024
MAX_ARTIFACT_BYTES = 1024 * 1024
MAX_TOTAL_ARTIFACT_BYTES = 16 * 1024 * 1024
MAX_REPORT_BYTES = 4 * 1024 * 1024
MAX_ROWS = 10000
PR_SET_PDEATHSIG = 1


def require_parent(expected_parent):
    libc = ctypes.CDLL(None, use_errno=True)
    prctl = libc.prctl
    prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    prctl.restype = ctypes.c_int
    if expected_parent <= 0 or prctl(PR_SET_PDEATHSIG, signal.SIGKILL, 0, 0, 0) != 0 or os.getppid() != expected_parent:
        raise RuntimeError('Analysis parent unavailable')


def parse_bundle(payload):
    position = 0

    def take(length):
        nonlocal position
        if length < 0 or position + length > len(payload):
            raise ValueError('Analysis input is truncated')
        result = payload[position:position + length]
        position += length
        return result

    def integer():
        return struct.unpack('<I', take(4))[0]

    if take(4) != b'FEX1':
        raise ValueError('Analysis input has an invalid format')
    database_size = integer()
    if database_size < 100 or database_size > MAX_DATABASE_BYTES:
        raise ValueError('Analysis database exceeds its size limit')
    database = bytes(take(database_size))
    count = integer()
    if count > 512:
        raise ValueError('Analysis input exceeds the artifact count limit')
    audits = []
    total_bytes = 0
    seen = set()
    for _ in range(count):
        kind = take(1)[0]
        name_size = integer()
        content_size = integer()
        if kind not in (1, 2) or not 1 <= name_size <= 255 or content_size > MAX_ARTIFACT_BYTES:
            raise ValueError('Analysis input has invalid artifact metadata')
        name = bytes(take(name_size)).decode('utf-8')
        if (kind, name) in seen:
            raise ValueError('Analysis input has duplicate artifact IDs')
        seen.add((kind, name))
        total_bytes += content_size
        if total_bytes > MAX_TOTAL_ARTIFACT_BYTES:
            raise ValueError('Analysis input exceeds the artifact size limit')
        content = bytes(take(content_size))
        if kind == 1:
            document = json.loads(content.decode('utf-8'), parse_constant=reject_constant)
            if not isinstance(document, dict):
                raise ValueError('Analysis audit is not a JSON object')
            audits.append((name, document))
    if position != len(payload):
        raise ValueError('Analysis input has trailing data')
    return database, [document for _, document in sorted(audits, key=lambda item: item[0])]


def reject_constant(value):
    raise ValueError(f'Analysis input contains invalid JSON constant {value}')


def retrieval_rows(database_bytes):
    with closing(sqlite3.connect(':memory:')) as database:
        database.deserialize(database_bytes)
        database.execute('PRAGMA trusted_schema=OFF')
        database.row_factory = sqlite3.Row
        cursor = database.execute(
            'SELECT planning_request_id, candidate_plan_id, graph_hash, candidate_node_id, skill_name, '
            'fallback_level, semantic_familiarity, semantic_relevant_capabilities, semantic_related_entities, '
            'semantic_dependencies, semantic_plan_patterns, semantic_fault_concepts, '
            'semantic_community_summaries, reason, recorded_at_sec FROM plan_node_score_explanation '
            'ORDER BY recorded_at_sec DESC, candidate_node_id ASC, rowid DESC')
        rows = []
        for row in cursor:
            if len(rows) >= MAX_ROWS:
                raise ValueError('Analysis exceeds the row limit')
            rows.append(dict(row))
        return rows


def analyze_bundle(payload, report, high_prompt_chars=1200, low_signal_items=2):
    database, audits = parse_bundle(payload)
    if report == 1:
        result = build_audit(retrieval_rows(database))
    elif report == 2:
        iterations = sum(len(document.get('iterations', {})) for document in audits
                         if isinstance(document.get('iterations'), dict))
        if iterations > MAX_ROWS:
            raise ValueError('Analysis exceeds the iteration limit')
        result = build_report(audits, high_prompt_chars, low_signal_items)
    else:
        raise ValueError('Unknown analysis report')
    encoded = bytearray()
    for part in json.JSONEncoder(ensure_ascii=False, allow_nan=False, separators=(',', ':')).iterencode(result):
        encoded.extend(part.encode('utf-8'))
        if len(encoded) > MAX_REPORT_BYTES:
            raise ValueError('Analysis report exceeds its size limit')
    return bytes(encoded)


def main(argv=None):
    arguments = sys.argv[1:] if argv is None else argv
    try:
        if len(arguments) != 7:
            raise ValueError('Invalid analysis worker arguments')
        database, audits, _, report_value, high_value, low_value, parent_value = arguments
        require_parent(int(parent_value))
        report = int(report_value)
        high = int(high_value)
        low = int(low_value)
        if report not in (1, 2) or not database or (report == 2 and not audits):
            raise ValueError('Invalid analysis request')
        if high < 0 or high > 10000000 or low < 0 or low > 10000:
            raise ValueError('Invalid analysis thresholds')
        resource.setrlimit(resource.RLIMIT_AS, (512 * 1024 * 1024, 512 * 1024 * 1024))
        resource.setrlimit(resource.RLIMIT_CPU, (30, 31))
        capture = subprocess.run(
            [str(Path(__file__).with_name('experience_export_worker')),
             database, audits if report == 2 else '', '', str(os.getpid())],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=25, check=False)
        if capture.returncode != 0 or not capture.stdout.startswith(b'1'):
            raise RuntimeError('Could not capture Experience analysis inputs')
        result = analyze_bundle(capture.stdout[1:], report, high, low)
        sys.stdout.buffer.write(b'1' + result)
    except Exception:
        sys.stdout.buffer.write(b'0Experience analysis failed')
    return 0


if __name__ == '__main__':
    sys.exit(main())