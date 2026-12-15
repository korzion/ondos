#!/usr/bin/env bash
# Language bar of the repository, computed by github-linguist, the library GitHub uses for its own bar
# (docs/porting/PORTING.md, section 11). Reads the committed files of HEAD in the given folder (default: here)
# and prints a Markdown table. The C/C++ share is the bytes of C and C++ over the bytes of every language.
# Needs: gem install github-linguist. Usage: language_bar.sh [repository folder]
set -euo pipefail

github-linguist --json "${1:-.}" | python3 -c '
import json, sys
sizes = {}
for language, value in json.load(sys.stdin).items():
    sizes[language] = value["size"] if isinstance(value, dict) else int(value)
total = sum(sizes.values())
c_cpp = sizes.get("C", 0) + sizes.get("C++", 0)
print("| Language | Bytes | Share |")
print("| --- | ---: | ---: |")
for language, size in sorted(sizes.items(), key=lambda item: -item[1]):
    print(f"| {language} | {size:,} | {100 * size / total:.1f}% |")
print()
print(f"**C/C++: {100 * c_cpp / total:.1f}%**")
'
