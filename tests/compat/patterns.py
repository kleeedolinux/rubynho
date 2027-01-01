"""Compare generated pattern expressions with an installed CRuby 4 interpreter."""
import os
import random
import subprocess
import sys

ruby = os.environ.get("RUBY4", "ruby")
vm = sys.argv[1] if len(sys.argv) == 2 else "build/rubynho"
rng = random.Random(364)


def cases():
    for _ in range(1600):
        values = [rng.randrange(5) for _ in range(rng.randrange(8))]
        x, y = rng.randrange(5), rng.randrange(5)
        pattern = rng.choice([
            f"[*,{x},*]", f"[*,{x},{y},*]", f"[{x},*,{y}]", f"[{x},*]",
            f"[*,{y}]", f"Array[{x},*]", f"Array({x},*,{y})", f"[{x}|{y},*]",
            f"[*,{x}..{y},*]", f"{x},*,{y}", f"*,{x},{y},*",
        ])
        yield f"puts (({values} in {pattern}))"
    for _ in range(400):
        field = rng.choice(["a", "b", "c", "d"])
        extra = rng.choice(["", "b: 2,", "c: nil,"])
        rest = rng.choice(["**nil", "**r", "**"])
        yield f"puts (({{a:1, {extra}}} in {{{field}:, {rest}}}))"


def run(source, *command):
    child = subprocess.run(command, input=source, capture_output=True, timeout=10)
    if child.returncode:
        sys.stderr.buffer.write(child.stderr)
        raise SystemExit(f"{command} exited with {child.returncode}")
    return child.stdout.splitlines()


if __name__ == "__main__":
    version = run(b"puts RUBY_VERSION", ruby, "--disable-gems")[0]
    if not version.startswith(b"4."):
        raise SystemExit("Set RUBY4 to a Ruby 4 interpreter")
    programs = list(cases())
    for start in range(0, len(programs), 100):
        batch = programs[start:start + 100]
        script = ("\n".join(batch) + "\n").encode()
        expected = run(script, ruby, "--disable-gems")
        for mode in ("--no-jit", "--native-jit"):
            actual = run(script, vm, mode, "--gc-step", "1")
            if len(actual) != len(batch) or len(expected) != len(batch):
                raise SystemExit(f"Unexpected line count in batch starting at {start}")
            for source, a, b in zip(batch, expected, actual):
                if a != b:
                    raise SystemExit(f"{mode} {source!r} expected {a!r}, got {b!r}")
    print(f"{len(programs)} patterns matched Ruby {version.decode()} in both modes")
