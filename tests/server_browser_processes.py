#!/usr/bin/env python3
"""Independent clients: actual GNS startup, catalog, assets, selected bytes, cleanup.

The server alone receives the source path. Clients receive only endpoint, installed
resources, and private cache roots. Output is evidence, never source modification.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    for name in ('server', 'probe', 'install', 'user', 'stdlib', 'project', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--resource', action='append', default=[])
    parser.add_argument('--area', action='append', default=[])
    args = parser.parse_args()
    demands = [*args.resource, *(value for area in args.area for value in ('--area', area))]
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    def source_hashes():
        if args.project.is_dir():
            manifest_path = args.project / 'rollnw.json'
            manifest = json.loads(manifest_path.read_text())
            resource_root = (args.project / manifest['module']).parent
            paths = [manifest_path, *(p for p in resource_root.rglob('*') if p.is_file())]
        else:
            paths = [args.project]
        return {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
    before = source_hashes()

    def area_fingerprints(report):
        assert report['ok']
        assert [row['path'] for row in report['areas']] == args.area
        fingerprints = []
        for row in report['areas']:
            assert row['published_bytes_match'] and row['local_object_count_unchanged']
            assert row['authored_area_bytes'] == 0
            assert row['snapshot_encoded_bytes'] > 0 and row['advance_steps'] > 0
            fingerprints.append({key: row[key] for key in ('path', 'tiles', 'placed_objects',
                'model_rows', 'models', 'unavailable_model_rows', 'unavailable_helpers',
                'assets', 'downloaded_bytes')})
        return fingerprints

    with tempfile.TemporaryDirectory(prefix='rollnw-browser-') as temp:
        root = Path(temp)
        ready = root / 'ready.json'
        with (output / 'server.log').open('w') as log:
            server = subprocess.Popen([str(args.server.resolve()), '--module', str(args.project.resolve()),
                '--install', str(args.install.resolve()), '--user', str(args.user.resolve()),
                '--stdlib', str(args.stdlib.resolve()), '--bypass-authentication', '--port', 'auto',
                '--ready-file', str(ready)], stdout=log, stderr=subprocess.STDOUT)
            clients = []
            try:
                deadline = time.monotonic() + 60
                while not ready.exists():
                    if server.poll() is not None:
                        raise RuntimeError('Server failed; see server.log')
                    if time.monotonic() >= deadline:
                        raise RuntimeError('Server startup timeout')
                    time.sleep(.02)
                port = json.loads(ready.read_text())['port']
                # Independent private caches against one host, sequentially to
                # bound simultaneous full installed-resource registries.
                for index in range(2):
                    with (output / f'client-{index}.log').open('w') as client_log:
                        clients.append(subprocess.Popen([str(args.probe.resolve()), str(port), str(root / f'client-{index}'),
                            str(args.install.resolve()), str(args.user.resolve()), str(args.stdlib.resolve()),
                            str(output / f'client-{index}.json'), *demands], stdout=client_log, stderr=subprocess.STDOUT))
                    if clients[-1].wait(timeout=60):
                        raise RuntimeError('Client failed; see client reports')
                reports = [json.loads((output / f'client-{i}.json').read_text()) for i in range(2)]
                expected_areas = area_fingerprints(reports[0])
                assert expected_areas == area_fingerprints(reports[1]), 'Independent Area assets differ'
                assert reports[0]['directory'] != reports[1]['directory']
                assert reports[0]['world'] == reports[1]['world']
                assert reports[0]['catalog_count'] == reports[1]['catalog_count']
                assert all(not Path(r['directory']).exists() for r in reports)
                assert server.poll() is None, 'Attached client stopped server'
                if args.project.is_dir():
                    manifest = json.loads((args.project / 'rollnw.json').read_text())
                    resource_root = (args.project / manifest['module']).parent
                    for report in reports:
                        for row in report['resources']:
                            expected = (resource_root / row['path']).read_bytes()
                            assert len(expected) == row['bytes']
                            assert hashlib.sha256(expected).hexdigest() == row['sha256']
                # A client missing installed dependencies must fail before catalog/data.
                missing_dependencies_rejected = None
                if reports[0]['haks'] or reports[0]['tlk']:
                    missing_user = root / 'missing-user'
                    missing_user.mkdir()
                    with (output / 'missing-client.log').open('w') as missing_log:
                        missing = subprocess.run([str(args.probe.resolve()), str(port), str(root / 'missing-cache'),
                            str(args.install.resolve()), str(missing_user), str(args.stdlib.resolve()),
                            str(output / 'missing-client.json')], stdout=missing_log, stderr=subprocess.STDOUT, timeout=60)
                    denied = json.loads((output / 'missing-client.json').read_text())
                    assert missing.returncode != 0 and not denied['ok'] and 'catalog_count' not in denied
                    assert 'required module HAKs' in denied['error'] or 'custom TLK' in denied['error']
                    missing_dependencies_rejected = True
                # Restart creates another incarnation; a fresh client acquires a fresh catalog.
                server.terminate()
                server.wait(timeout=10)
                ready.unlink()
                server = subprocess.Popen([str(args.server.resolve()), '--module', str(args.project.resolve()),
                    '--install', str(args.install.resolve()), '--user', str(args.user.resolve()),
                    '--stdlib', str(args.stdlib.resolve()), '--bypass-authentication', '--port', 'auto',
                    '--ready-file', str(ready)], stdout=log, stderr=subprocess.STDOUT)
                deadline = time.monotonic() + 60
                while not ready.exists():
                    if server.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError('Restart did not become ready')
                    time.sleep(.02)
                port = json.loads(ready.read_text())['port']
                with (output / 'restarted-client.log').open('w') as restarted_log:
                    restarted = subprocess.run([str(args.probe.resolve()), str(port), str(root / 'restarted-cache'),
                        str(args.install.resolve()), str(args.user.resolve()), str(args.stdlib.resolve()),
                        str(output / 'restarted-client.json'), *demands], stdout=restarted_log, stderr=subprocess.STDOUT, timeout=60)
                fresh = json.loads((output / 'restarted-client.json').read_text())
                assert restarted.returncode == 0 and fresh['ok']
                assert fresh['world'] != reports[0]['world']
                assert fresh['catalog_count'] == reports[0]['catalog_count']
                assert expected_areas == area_fingerprints(fresh), 'Restarted Area assets differ'
                assert not Path(fresh['directory']).exists()
                assert server.poll() is None, 'Restarted attached client stopped server'
                assert before == source_hashes(), 'Browsing modified the source resources'
                (output / 'result.json').write_text(json.dumps({'ok': True, 'clients': reports,
                    'attached_server_survived': True, 'session_caches_removed': True, 'source_unchanged': True,
                    'client_execution': 'sequential', 'area_assets_match': True,
                    'missing_dependencies_rejected': missing_dependencies_rejected,
                    'server_restart': fresh}, indent=2))
                print(json.dumps({'ok': True, 'catalog_count': reports[0]['catalog_count'],
                    'haks': reports[0]['haks'], 'startup_bytes': reports[0]['startup_bytes'],
                    'resources': reports[0]['resources'],
                    'areas': [{key: value for key, value in row.items() if key != 'assets'}
                        for row in reports[0]['areas']]}))
            finally:
                for client in clients:
                    if client.poll() is None:
                        client.terminate()
                        client.wait(timeout=10)
                if server.poll() is None:
                    server.terminate()
                    server.wait(timeout=10)


if __name__ == '__main__':
    main()
