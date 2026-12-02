import concurrent.futures
import http.client
import json
import sys
import time
import os
import signal
import socket
import struct
import subprocess
from pathlib import Path

port = int(sys.argv[1]) if len(sys.argv) > 1 else 18080
failures = []

def request(path, method='GET', body=None, headers=None, timeout=45, encode_chunked=False):
    conn = http.client.HTTPConnection('127.0.0.1', port, timeout=timeout)
    try:
        conn.request(method, path, body=body, headers=headers or {}, encode_chunked=encode_chunked)
        r = conn.getresponse()
        return r.status, dict((k.lower(), v) for k, v in r.getheaders()), r.read()
    finally:
        conn.close()

def check(name, fn):
    try:
        fn()
        print('PASS ' + name, flush=True)
    except Exception as e:
        failures.append(name)
        print('FAIL ' + name + ': ' + repr(e), flush=True)

def expect(path, status, expected_body=None, **kwargs):
    r = request(path, **kwargs)
    assert r[0] == status, (path, r[0], status)
    if expected_body is not None:
        assert r[2] == expected_body, (path, len(r[2]), len(expected_body))
    return r

base = '/cgi-bin/probe.py'
def metadata():
    r = expect(base + '/extra?a%3Db+c%2Bd', 200, headers={'X-Test': 'hello'})
    d = json.loads(r[2])
    for k, v in {'REQUEST_METHOD':'GET','QUERY_STRING':'a%3Db+c%2Bd','SCRIPT_NAME':base,'PATH_INFO':'/extra','REMOTE_ADDR':'127.0.0.1','HTTP_X_TEST':'hello'}.items():
        assert d['env'][k] == v, (k, d['env'][k], v)
    assert d['argv'] == ['a=b', 'c+d'], d['argv']


def post():
    body = b'a\x00b' * 100000
    expect(base+'?mode=echo', 200, body, method='POST', body=body, headers={'Content-Type':'application/octet-stream'})

def post_metadata():
    r = expect(base, 200, method='POST', body=b'a\x00b', headers={'Content-Type':'application/octet-stream'})
    env = json.loads(r[2])['env']
    assert env['REQUEST_METHOD'] == 'POST' and env['CONTENT_LENGTH'] == '3' and env['CONTENT_TYPE'] == 'application/octet-stream', env

def status():
    r = expect(base+'?mode=status', 201, b'created')
    assert r[1].get('x-cgi-test') == 'yes', r[1]

def redirect():
    r = expect(base+'?mode=redirect', 302)
    assert r[1].get('location') == 'https://example.com/', r[1]

def test_concurrency():
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        future = pool.submit(expect, base+'?mode=slow', 200)
        time.sleep(.3)
        expect('/static.txt', 200, b'static OK\n', timeout=2)
        future.result()

def inherited():
    d = json.loads(expect(base, 200)[2])
    assert set(d['fds']) <= {'0','1','2'}, d['fds']

def chunked():
    body = [b'a\x00b', b'xyz' * 1000]
    r = expect(base+'?mode=echo', 200, b''.join(body), method='POST',
               body=iter(body), headers={'Content-Type':'application/octet-stream'}, encode_chunked=True)

def children():
    return Path('/proc/%d/task/%d/children' % (server.pid, server.pid)).read_text().split()

def wait_child():
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        pids = children()
        if pids:
            return pids
        time.sleep(.05)
    raise AssertionError('No CGI child observed')

def wait_clean():
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if not children():
            return
        time.sleep(.1)
    raise AssertionError(('children remain', children()))

def active_socket():
    s = socket.create_connection(('127.0.0.1', port), timeout=5)
    s.sendall(('GET '+base+'?mode=timeout HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n').encode())
    return s

def disconnect():
    with active_socket() as s:
        wait_child()
        s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    wait_clean()
    expect('/static.txt', 200, b'static OK\n')

def shutdown():
    with active_socket() as s:
        pids = wait_child()
        server.send_signal(signal.SIGINT)
        assert server.wait(timeout=10) == 0, server.returncode
        assert not any(Path('/proc/'+pid).exists() for pid in pids), pids

def repeated():
    wait_clean()
    before = len(list(Path('/proc/%d/fd' % server.pid).iterdir()))
    for _ in range(20):
        expect(base+'?mode=status', 201, b'created')
    wait_clean()
    time.sleep(.5)
    after = len(list(Path('/proc/%d/fd' % server.pid).iterdir()))
    assert after <= before, (before, after)

def run():
    check('static', lambda: expect('/static.txt', 200, b'static OK\n'))
    check('GET metadata and indexed argv', metadata)
    check('inherited descriptors', inherited)
    check('binary POST', post)
    check('POST metadata', post_metadata)
    check('chunked POST', chunked)
    check('shell cwd', lambda: expect('/cgi-bin/cwd.sh', 200, b'relative file OK\n'))
    check('status and custom header', status)
    check('client redirect', redirect)
    check('local redirect', lambda: expect(base+'?mode=local', 200, b'static OK\n'))
    check('missing script', lambda: expect('/cgi-bin/missing.py', 404))
    check('child error', lambda: expect(base+'?mode=error', 500))
    check('invalid CGI response', lambda: expect(base+'?mode=invalid', 502))
    check('output limit', lambda: expect(base+'?mode=limit', 502))
    check('concurrent static and CGI', test_concurrency)
    check('timeout', lambda: expect(base+'?mode=timeout', 504))
    check('static after errors', lambda: expect('/static.txt', 200, b'static OK\n'))
    check('repeated requests and resource cleanup', repeated)
    check('client disconnect', disconnect)
    check('SIGINT with active CGI', shutdown)
    print('Failures:', len(failures))
    sys.exit(bool(failures))

if __name__ == '__main__':
    root = Path(__file__).resolve().parents[2]
    os.chdir(root)
    if port != 18080:
        raise SystemExit('This configuration uses port 18080')
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', port))
    log_path = root / 'tests/CGI/integration-server.log'
    with log_path.open('w') as log:
        server = subprocess.Popen([str(root/'webserv'), 'tests/CGI/cgi_http.conf'], stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 8
            while True:
                if server.poll() is not None:
                    raise RuntimeError('Server exited: see '+str(log_path))
                try:
                    expect('/static.txt', 200, b'static OK\n', timeout=1)
                    break
                except (OSError, http.client.HTTPException):
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(.1)
            run()
        finally:
            if server.poll() is None:
                server.send_signal(signal.SIGINT)
                try:
                    server.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()
            print('Server log:', log_path)
