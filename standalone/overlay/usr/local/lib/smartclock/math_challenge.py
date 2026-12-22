"""Reference generator for the alarm math challenge (drop into clockd.py). Run directly to self-test."""
import random

COUNT = {"off": 0, "easy": 1, "medium": 2, "hard": 3}
MINUS, TIMES = "\u2212", "\u00d7"


def make_problem(level, rnd=random):
    """Return (text, answer). Answers are always whole, 2..200, so the keypad needs no minus key."""
    if level == "easy":                                     # 8 + 7, 15 - 6
        if rnd.random() < 0.6:
            a, b = rnd.randint(3, 12), rnd.randint(3, 9)
            return f"{a} + {b}", a + b
        b = rnd.randint(3, 9)
        a = b + rnd.randint(2, 10)
        return f"{a} {MINUS} {b}", a - b
    if level == "medium":                                   # 27 + 16, 52 - 27, 8 x 7
        kind = rnd.choice("+-x")
        if kind == "x":
            a, b = rnd.randint(3, 9), rnd.randint(4, 9)
            return f"{a} {TIMES} {b}", a * b
        while True:                                         # always a carry / borrow, never trivial
            a, b = rnd.randint(14, 69), rnd.randint(12, 49)
            if kind == "+" and a % 10 + b % 10 >= 10:
                return f"{a} + {b}", a + b
            if kind == "-" and a - b >= 5 and a % 10 < b % 10:
                return f"{a} {MINUS} {b}", a - b
    a, b, c = rnd.randint(4, 9), rnd.randint(6, 9), rnd.randint(11, 29)   # hard: 9 x 7 + 14
    if rnd.random() < 0.5 and a * b - c >= 5:
        return f"{a} {TIMES} {b} {MINUS} {c}", a * b - c
    return f"{a} {TIMES} {b} + {c}", a * b + c


def make_challenge(level, rnd=random):
    """Distinct problems with distinct answers, so mashing the same number never works twice."""
    out = []
    while len(out) < COUNT.get(level, 0):
        p = make_problem(level, rnd)
        if all(p[0] != q[0] and p[1] != q[1] for q in out):
            out.append(p)
    return out


if __name__ == "__main__":
    for lv in ("off", "easy", "medium", "hard"):
        seen, lo, hi, wide = set(), 999, 0, 0
        for _ in range(40000):
            ch = make_challenge(lv)
            assert len(ch) == COUNT[lv] and len({a for _, a in ch}) == len(ch)
            for t, a in ch:
                assert eval(t.replace(TIMES, "*").replace(MINUS, "-")) == a and 2 <= a <= 200, (t, a)
                seen.add(t); lo, hi, wide = min(lo, a), max(hi, a), max(wide, len(t))
        print(f"{lv:7} {len(seen):5} distinct problems" + (f", answers {lo}..{hi}, longest text {wide} chars, e.g. {make_problem(lv)[0]}" if seen else ""))
