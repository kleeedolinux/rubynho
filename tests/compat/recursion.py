"""Compare bounded integer recursion, repeated inputs and redefinition with Ruby 4."""
import os
import random
import re
import subprocess
import sys

ruby = os.environ.get("RUBY4", "ruby")
vm = sys.argv[1] if len(sys.argv) > 1 else "build/rubynho"
rng = random.Random(1042)


def sample():
    sign = rng.choice((-1, 1))
    end = rng.randint(-8, 8)
    start = end - sign * rng.randint(4, 10)
    cond = f"n {'>=' if sign == 1 else '<='} {end}"
    base = rng.choice(("n", "0", "1", "42"))
    x, y = (rng.randint(1, 3) * sign for _ in range(2))
    a, b = (f"walk(n {'+' if d > 0 else '-'} {abs(d)})" for d in (x, y))
    term = rng.choice((a, f"n * {a}", f"{a} / 3", f"{a} % 7"))
    expr = f"{term} {rng.choice(('+', '-'))} {b}"
    body = rng.choice((f"if {cond}; {base}; else; {expr}; end",
                       f"return {base} if {cond}; {expr}",
                       f"{cond} ? {base} : {expr}"))
    return f"def walk(n); {body}; end; puts ask({start})"


def run(code, *args):
    p = subprocess.run(args, input=code, capture_output=True, text=True, timeout=20)
    if p.returncode:
        raise SystemExit(f"{args} failed\n{p.stderr}")
    return p.stdout.splitlines(), p.stderr


if __name__ == "__main__":
    version = run("puts RUBY_VERSION", ruby, "--disable-gems")[0][0]
    if not version.startswith("4."):
        raise SystemExit("Set RUBY4 to a Ruby 4 interpreter")
    total = extra = 0
    for batch in range(32):
        cases = [sample() for _ in range(32)]
        code = "def ask(n); walk(n); end\n" + "\n".join(cases)
        expected, _ = run(code, ruby, "--disable-gems")
        charges, counts = [], []
        for mode in ("--no-jit", "--jit", "--native-jit"):
            actual, stats = run(code, vm, mode, "--stats")
            if len(actual) != len(cases) or len(expected) != len(cases):
                raise SystemExit(f"Unexpected line count in batch {batch}")
            for case, ref, result in zip(cases, expected, actual):
                if result != ref:
                    raise SystemExit(f"{mode} {case} expected {ref}, got {result}")
            charges.append(int(re.search(r"\binstructions=(\d+)", stats)[1]))
            counts.append(int(re.search(r"\binlined_calls=(\d+)", stats)[1]))
        if len(set(charges)) != 1:
            raise SystemExit(f"Different charges in batch {batch}: {charges}")
        extra += min(counts[1:]) - counts[0]
        total += len(cases)
    if extra <= 0:
        raise SystemExit("No additional recursive calls were inlined")
    print(f"{total} recursive expressions matched Ruby {version} with equal charges in all modes")
