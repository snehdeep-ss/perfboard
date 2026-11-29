#!/usr/bin/env python3
"""M8b2-T1, step S3 (throwaway): the strings whose KiCad boxes spike-text-boxes measures. One a line.

  * every printable ASCII character (0x20 to 0x7E) alone, and repeated 2, 5, 10, 20 and 40 times;
  * 300 seeded random strings of printable ASCII, 1 to 48 characters long, to check the bound on mixed text.
    Strings with KiCad's markup openers ("~{", "^{", "_{", "${") are skipped: KiCad would draw them as
    overbar, superscript, subscript or a text variable, not as the characters. A string that starts or ends
    with a space is skipped too (the line would not show it).
Usage: s3_texts.py <out file>
"""
import random
import sys

CHARS = [chr(c) for c in range(0x20, 0x7F)]
lines = []
for c in CHARS:
    for n in (1, 2, 5, 10, 20, 40):
        lines.append(c * n)
rng = random.Random(20261120)
made = 0
while made < 300:
    s = "".join(rng.choice(CHARS) for _ in range(rng.randint(1, 48)))
    if any(m in s for m in ("~{", "^{", "_{", "${")) or s != s.strip():
        continue
    lines.append(s)
    made += 1
with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as out:
    out.write("\n".join(lines) + "\n")
