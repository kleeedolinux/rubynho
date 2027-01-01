"""Compare method calls, object rotations and visible fields with CRuby 4."""
import os
import random
import re
import subprocess
import sys

ruby = os.environ.get("RUBY4", "ruby")
vm = sys.argv[1] if len(sys.argv) > 1 else "build/rubynho"
rng = random.Random(601)


def method():
    statements = []
    for _ in range(rng.randint(1, 3)):
        op = rng.choice(["+=", "-=", "/=", "%="])
        arg = rng.choice(["i", "@x", "1", "3"]) if op[0] in "+-" else "7"
        statements.append(f"@x {op} {arg}")
    return "; ".join(statements)


def case(n):
    swaps = "tmp=a; a=b; b=tmp"
    steps = rng.choice(["", swaps, swaps + "; " + swaps])
    side = rng.choice(["", "a.x += 1", "b.x -= 2", "a.x = b.x + i"])
    left, right = rng.randrange(-300, 300), rng.randrange(-300, 300)
    second = rng.choice(["a", f"A{n}.new({right})", f"B{n}.new({right})"])
    stop = rng.randrange(36, 138)
    return f"""
class A{n}
  attr_accessor :x
  def initialize(x) = @x = x
  def tick(i)
    {method()}
  end
end
class B{n} < A{n}
  def tick(i)
    {method()}
  end
end
a = A{n}.new({left})
b = {second}
tmp = b
i = 0
sum = 0
while i < {stop}
  sum += a.tick(i)
  {steps}
  {side}
  i += 1
end
p [sum, a.x, b.x, tmp.x]
"""


def run(code, *args):
    p = subprocess.run(args, input=code, capture_output=True, text=True, timeout=15)
    if p.returncode:
        raise SystemExit(f"{args} failed\n{p.stderr}")
    return p.stdout.splitlines(), p.stderr


if __name__ == "__main__":
    version = run("puts RUBY_VERSION", ruby, "--disable-gems")[0][0]
    if not version.startswith("4."):
        raise SystemExit("Set RUBY4 to a Ruby 4 interpreter")
    total = entries = 0
    for batch in range(32):
        cases = [case(i) for i in range(16)]
        source = "\n".join(cases)
        expected, _ = run(source, ruby, "--disable-gems")
        costs = []
        for mode in ("--no-jit", "--jit", "--native-jit"):
            actual, stats = run(source, vm, mode, "--stats")
            if len(actual) != len(cases) or len(expected) != len(cases):
                raise SystemExit(f"Unexpected line count in batch {batch}")
            for code, a, b in zip(cases, expected, actual):
                if a != b:
                    raise SystemExit(f"{mode} {code} expected {a!r}, got {b!r}")
            costs.append(int(re.search(r"\binstructions=(\d+)", stats)[1]))
            entries += int(re.search(r"\bjit_entries=(\d+)", stats)[1])
        if len(set(costs)) != 1:
            raise SystemExit(f"Different charges in batch {batch}: {costs}")
        total += len(cases)
    if not entries:
        raise SystemExit("No generated loop entered the JIT")
    print(f"{total} object loops matched Ruby {version} with equal charges in all modes")
    print(f"{entries} JIT entries across both JIT settings")
