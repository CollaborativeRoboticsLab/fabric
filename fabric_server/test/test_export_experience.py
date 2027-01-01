import importlib.util
import sqlite3
from pathlib import Path

import pytest


SCRIPT = Path(__file__).resolve().parents[1] / 'scripts' / 'export_experience.py'
SPEC = importlib.util.spec_from_file_location('export_experience', SCRIPT)
export_experience = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(export_experience)


def test_default_database_path(monkeypatch, tmp_path):
    monkeypatch.setenv('HOME', str(tmp_path / 'home'))
    monkeypatch.setenv('ROS_HOME', str(tmp_path / 'ros'))
    assert export_experience.default_database_path() == tmp_path / 'ros' / 'fabric_experience.sqlite'
    monkeypatch.delenv('ROS_HOME')
    assert export_experience.default_database_path() == tmp_path / 'home' / '.ros' / 'fabric_experience.sqlite'
    monkeypatch.delenv('HOME')
    with pytest.raises(ValueError):
        export_experience.default_database_path()


def test_exports_sqlite_snapshot_without_overwriting(tmp_path):
    source = tmp_path / 'source.sqlite'
    destination = tmp_path / 'export.sqlite'
    with sqlite3.connect(source) as connection:
        connection.execute('CREATE TABLE nodes (id TEXT)')
        connection.execute('INSERT INTO nodes VALUES (?)', ('node-1',))
    original = source.read_bytes()

    export_experience.export_database(source, destination)

    with sqlite3.connect(f'{destination.as_uri()}?mode=ro', uri=True) as connection:
        assert connection.execute('SELECT id FROM nodes').fetchall() == [('node-1',)]
    assert source.read_bytes() == original
    assert destination.stat().st_mode & 0o777 == 0o600
    with pytest.raises(FileExistsError):
        export_experience.export_database(source, destination)
    with pytest.raises(FileExistsError):
        export_experience.export_database(source, source)
    assert source.read_bytes() == original
    assert not list(tmp_path.glob('.fabric-experience-export-*'))


def test_missing_or_invalid_source_leaves_no_export(tmp_path):
    destination = tmp_path / 'export.sqlite'
    with pytest.raises(FileNotFoundError):
        export_experience.export_database(tmp_path / 'missing.sqlite', destination)
    source = tmp_path / 'invalid.sqlite'
    source.write_text('not a database', encoding='utf-8')
    with pytest.raises(sqlite3.Error):
        export_experience.export_database(source, destination)
    assert not destination.exists()
    assert not list(tmp_path.glob('.fabric-experience-export-*'))
