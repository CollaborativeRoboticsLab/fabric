#!/usr/bin/env python3

import argparse
import os
import sqlite3
import tempfile
from contextlib import closing
from pathlib import Path


def default_database_path() -> Path:
    ros_home = os.environ.get('ROS_HOME')
    if ros_home:
        return Path(ros_home) / 'fabric_experience.sqlite'
    home = os.environ.get('HOME')
    if home:
        return Path(home) / '.ros' / 'fabric_experience.sqlite'
    raise ValueError('Set ROS_HOME or HOME, or provide --database')


def export_database(source: Path, destination: Path) -> None:
    source = source.resolve()
    if not source.is_file():
        raise FileNotFoundError(f'Experience database not found: {source}')
    descriptor, temporary_name = tempfile.mkstemp(prefix='.fabric-experience-export-', dir=destination.parent)
    os.close(descriptor)
    try:
        with closing(sqlite3.connect(f'{source.as_uri()}?mode=ro', uri=True)) as input_db:
            with closing(sqlite3.connect(temporary_name)) as output_db:
                input_db.backup(output_db)
                if output_db.execute('PRAGMA quick_check').fetchone() != ('ok',):
                    raise ValueError('Exported Experience database failed its integrity check')
        os.link(temporary_name, destination)
    finally:
        os.unlink(temporary_name)


def main() -> int:
    parser = argparse.ArgumentParser(description='Export an Experience SQLite database after stopping Fabric.')
    parser.add_argument('--database', type=Path, help='Database path; defaults to ROS_HOME or HOME/.ros')
    parser.add_argument('--output', type=Path, required=True, help='New output file; existing files are not replaced')
    args = parser.parse_args()
    try:
        export_database(args.database or default_database_path(), args.output)
    except (OSError, sqlite3.Error, ValueError) as error:
        parser.exit(1, f'Experience export failed: {error}\n')
    print(f'Experience database exported to {args.output}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
