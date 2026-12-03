import os
import sys
import time
import signal
import json

mode = os.environ.get('QUERY_STRING', '')
out = sys.stdout.buffer
if mode == 'mode=error':
    sys.exit(7)
if mode == 'mode=timeout':
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    while True:
        signal.pause()
if mode == 'mode=slow':
    time.sleep(3)
if mode == 'mode=invalid':
    out.write(b'Not a CGI header\r\n\r\n')
elif mode == 'mode=limit':
    out.write(b'x' * (10 * 1024 * 1024 + 1))
elif mode == 'mode=redirect':
    out.write(b'Location: https://example.com/\r\n\r\n')
elif mode == 'mode=local':
    out.write(b'Location: /static.txt\r\n\r\n')
elif mode == 'mode=status':
    out.write(b'Status: 201 Created\r\nContent-Type: text/plain\r\nX-CGI-Test: yes\r\n\r\ncreated')
elif mode == 'mode=echo':
    out.write(b'Content-Type: application/octet-stream\r\n\r\n' + sys.stdin.buffer.read())
else:
    keys = ['REQUEST_METHOD', 'QUERY_STRING', 'SCRIPT_NAME', 'PATH_INFO', 'CONTENT_LENGTH', 'CONTENT_TYPE', 'REMOTE_ADDR', 'HTTP_X_TEST']
    fds = {}
    for fd in os.listdir('/proc/self/fd'):
        try:
            fds[fd] = os.readlink('/proc/self/fd/' + fd)
        except FileNotFoundError:
            pass
    data = {'env': {k: os.environ.get(k, '') for k in keys}, 'argv': sys.argv[1:], 'fds': fds}
    out.write(b'Content-Type: application/json\r\n\r\n' + json.dumps(data).encode())
