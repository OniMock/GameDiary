import re
import sys

info_file = sys.argv[1] if len(sys.argv) > 1 else "ppsspp/tests/coverage_ppsspp.info"
with open(info_file, "r") as f:
    content = f.read()

records = content.split("end_of_record")
for r in records:
    sf = re.search(r"SF:(.*)", r)
    if not sf:
        continue
    filename = sf.group(1).split("/")[-1]
    da = re.findall(r"^DA:(\d+),(\d+)", r, re.M)
    uncovered = [line for line, count in da if count == "0"]
    pct = ((len(da) - len(uncovered)) / len(da) * 100 if len(da) else 0)
    print(f"{filename:<26}: {len(da) - len(uncovered):>3}/{len(da):<3} lines ({pct:5.1f}%)")
    if uncovered:
        print(f"  uncovered lines: {','.join(uncovered)}")
