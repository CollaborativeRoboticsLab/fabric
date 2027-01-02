import json
import os
import shutil
import sqlite3
import struct
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(SCRIPTS))

import experience_analysis_worker as worker
from export_retrieval_prompt_audit import build_audit
from summarize_planner_prompt_audit import build_report


def bundle(database, audits):
    result = bytearray(b'FEX1')
    result.extend(struct.pack('<I', len(database)))
    result.extend(database)
    result.extend(struct.pack('<I', len(audits)))
    for name, document in audits:
        encoded_name = name.encode()
        content = json.dumps(document).encode()
        result.extend(struct.pack('<BII', 1, len(encoded_name), len(content)))
        result.extend(encoded_name)
        result.extend(content)
    return bytes(result)


def database():
    with sqlite3.connect(':memory:') as connection:
        connection.execute(
            'CREATE TABLE plan_node_score_explanation ('
            'planning_request_id TEXT, candidate_plan_id TEXT, graph_hash TEXT, candidate_node_id TEXT, '
            'skill_name TEXT, fallback_level TEXT, semantic_familiarity REAL, semantic_relevant_capabilities TEXT, '
            'semantic_related_entities TEXT, semantic_dependencies TEXT, semantic_plan_patterns TEXT, '
            'semantic_fault_concepts TEXT, semantic_community_summaries TEXT, reason TEXT, recorded_at_sec INTEGER)')
        connection.execute(
            'INSERT INTO plan_node_score_explanation VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)',
            ('request', 'plan', 'graph', 'node', 'demo', 'direct', 0.5, 'detect', None,
             '["camera"]', '', '', 'community', 'matched', 10))
        return connection.serialize()


def test_reports_match_existing_algorithms():
    document = {'planning_request_id': 'request', 'iterations': {'iteration_1': {
        'phase': 'generation', 'prompt_comparison': {'detailed_chars': 1500}}}}
    payload = bundle(database(), [('audit.json', document)])
    rows = worker.retrieval_rows(database())
    assert json.loads(worker.analyze_bundle(payload, 1)) == build_audit(rows)
    assert json.loads(worker.analyze_bundle(payload, 2, 1000, 3)) == build_report([document], 1000, 3)


@pytest.mark.parametrize('bad', ['truncated', 'trailing', 'duplicate', 'kind'])
def test_rejects_invalid_input(bad):
    content = bundle(database(), [('audit.json', {})])
    if bad == 'truncated':
        content = content[:-1]
    elif bad == 'trailing':
        content += b'extra'
    elif bad == 'duplicate':
        content = bundle(database(), [('audit.json', {}), ('audit.json', {})])
    elif bad == 'kind':
        content = b'BAD!' + content[4:]
    with pytest.raises(ValueError):
        worker.analyze_bundle(content, 1)


def test_enforces_report_and_iteration_limits(monkeypatch):
    payload = bundle(database(), [('audit.json', {'iterations': {'one': {}, 'two': {}}})])
    monkeypatch.setattr(worker, 'MAX_ROWS', 1)
    with pytest.raises(ValueError, match='iteration limit'):
        worker.analyze_bundle(payload, 2)
    monkeypatch.setattr(worker, 'MAX_REPORT_BYTES', 10)
    with pytest.raises(ValueError, match='report exceeds'):
        worker.analyze_bundle(bundle(database(), []), 1)


@pytest.mark.parametrize('prctl_result,actual_parent,valid', [(0, 123, True), (-1, 123, False), (0, 456, False)])
def test_parent_guard_fails_closed(monkeypatch, prctl_result, actual_parent, valid):
    class Prctl:
        def __call__(self, *arguments):
            assert arguments == (worker.PR_SET_PDEATHSIG, worker.signal.SIGKILL, 0, 0, 0)
            return prctl_result

    monkeypatch.setattr(worker.ctypes, 'CDLL', lambda *_args, **_kwargs: SimpleNamespace(prctl=Prctl()))
    monkeypatch.setattr(worker.os, 'getppid', lambda: actual_parent)
    if valid:
        worker.require_parent(123)
    else:
        with pytest.raises(RuntimeError, match='parent unavailable'):
            worker.require_parent(123)


def test_worker_entrypoint_captures_only_needed_inputs(monkeypatch, capsysbinary):
    calls = []
    document = {'iterations': {'iteration_1': {'phase': 'generation'}}}
    payload = bundle(database(), [('audit.json', document)])
    monkeypatch.setattr(worker.resource, 'setrlimit', lambda *_args: None)
    monkeypatch.setattr(worker, 'require_parent', lambda _parent: None)

    def run(command, **kwargs):
        calls.append(command)
        return SimpleNamespace(returncode=0, stdout=b'1' + payload)

    monkeypatch.setattr(worker.subprocess, 'run', run)
    assert worker.main(['/internal/database', '/internal/audits', '', '2', '1200', '2', '123']) == 0
    output = capsysbinary.readouterr().out
    assert output[:1] == b'1'
    assert json.loads(output[1:]) == build_report([document], 1200, 2)
    assert calls[0][1:] == ['/internal/database', '/internal/audits', '', str(os.getpid())]
    assert worker.main(['/internal/database', '/internal/audits', '', '1', '1200', '2', '123']) == 0
    assert capsysbinary.readouterr().out[:1] == b'1'
    assert calls[1][1:] == ['/internal/database', '', '', str(os.getpid())]


def test_worker_entrypoint_returns_generic_failure(monkeypatch, capsysbinary):
    monkeypatch.setattr(worker.resource, 'setrlimit', lambda *_args: None)
    monkeypatch.setattr(worker, 'require_parent', lambda _parent: None)
    monkeypatch.setattr(worker.subprocess, 'run', lambda *_args, **_kwargs: SimpleNamespace(
        returncode=1, stdout=b'0/private/path'))
    assert worker.main(['/internal/database', '', '', '1', '1200', '2', '123']) == 0
    assert capsysbinary.readouterr().out == b'0Experience analysis failed'


def test_worker_runs_with_real_capture_process(tmp_path):
    executable = os.environ.get('FABRIC_TEST_EXPORT_WORKER')
    if not executable:
        pytest.skip('Requires the built Experience export worker')
    scripts = tmp_path / 'scripts'
    scripts.mkdir()
    for name in ('experience_analysis_worker.py', 'export_retrieval_prompt_audit.py',
                 'summarize_planner_prompt_audit.py'):
        shutil.copy(SCRIPTS / name, scripts / name)
    (scripts / 'experience_export_worker').symlink_to(Path(executable).resolve())
    database_path = tmp_path / 'database.sqlite'
    database_path.write_bytes(database())
    audits = tmp_path / 'audits'
    audits.mkdir()
    document = {'planning_request_id': 'request', 'iterations': {'iteration_1': {'phase': 'generation'}}}
    (audits / 'request.json').write_text(json.dumps(document), encoding='utf-8')
    before = database_path.read_bytes()
    for report in (1, 2):
        result = subprocess.run(
            [sys.executable, str(scripts / 'experience_analysis_worker.py'), str(database_path),
             str(audits), '', str(report), '1200', '2', str(os.getpid())],
            capture_output=True, check=True, timeout=30)
        assert result.stdout[:1] == b'1', result.stdout
        data = json.loads(result.stdout[1:])
        if report == 1:
            assert data == build_audit(worker.retrieval_rows(before))
        else:
            assert data == build_report([document], 1200, 2)
    assert database_path.read_bytes() == before

    bad_parent = subprocess.run(
        [sys.executable, str(scripts / 'experience_analysis_worker.py'), str(database_path),
         str(audits), '', '1', '1200', '2', '2147483647'],
        capture_output=True, check=True, timeout=30)
    assert bad_parent.stdout == b'0Experience analysis failed'
    bad_capture = subprocess.run(
        [str(scripts / 'experience_export_worker'), str(database_path), '', '', '2147483647'],
        capture_output=True, timeout=30)
    assert bad_capture.returncode == 2 and not bad_capture.stdout