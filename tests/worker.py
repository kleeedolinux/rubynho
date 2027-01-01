"""Exercise the public process boundary without a shell or open-ended waits."""
import os
import subprocess
import sys
import time

worker = sys.argv[1]


def run(source, status, *args):
    p = subprocess.run([worker, *args], input=source, capture_output=True, timeout=6)
    assert p.returncode == status, (args, p.returncode, p.stderr[:200])
    return p


assert run(b'puts 6 * 7', 0).stdout == b'42\n'
assert run(b'print "a\\x00b"', 0).stdout == b'a\x00b'
assert run(b' ' * 1048576, 0).stdout == b''
assert run(b' ' * 1048577, 3).stderr == b'source limit exceeded\n'
assert run(b'if', 1).stderr == b'syntax error\n'
assert run(b'raise "do not forward"', 1).stderr == b'script error\n'
assert run(b'File.read("unused")', 1).stdout == b''
for source in (b'begin; while true; end; rescue; puts "escaped"; end',
               b'puts "a" * 16777217', b'def f; f; end; f'):
    p = run(source, 3)
    assert not p.stdout and p.stderr == b'resource limit exceeded\n'
assert len(run(b'print "a" * 262144', 0).stdout) == 262144
assert len(run(b'puts "a" * 262144', 3).stdout) <= 262144
for opt in ('--bytecode', '--native-jit', '-e', '--compile', 'foo.rb'):
    run(b'', 2, opt)
for value in ('', '0', '-1', '10ms', '+1', '10001', '9' * 100):
    run(b'', 2, '--timeout-ms', value)
assert run(b'puts 7', 0, '--timeout-ms', '10000').stdout == b'7\n'

# Leave the input pipe open. No VM budget check can interrupt this read.
start = time.monotonic()
with subprocess.Popen([worker, '--timeout-ms', '100'], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
    try:
        assert p.wait(timeout=4) == 124
        assert 0.08 <= time.monotonic() - start < 4
        assert p.stdout.read() == p.stderr.read() == b''
    finally:
        if p.poll() is None:
            p.kill()
# Fill an output pipe before publishing its blocking write end to the worker.
# The parent must be able to reap even when the guest cannot flush a byte.
reader, writer = os.pipe()
try:
    os.set_blocking(writer, False)
    for chunk in (b'x' * 4096, b'x'):
        try:
            while os.write(writer, chunk):
                pass
        except BlockingIOError:
            pass
    os.set_blocking(writer, True)
    blocked = subprocess.run([worker, '--timeout-ms', '200'], input=b'puts 42',
                             stdout=writer, stderr=subprocess.PIPE, timeout=4)
    assert blocked.returncode == 124, blocked
finally:
    os.close(reader)
    os.close(writer)
assert run(b'puts 42', 0).stdout == b'42\n'
print('worker limits, source-only interface and blocked I/O deadlines passed')
