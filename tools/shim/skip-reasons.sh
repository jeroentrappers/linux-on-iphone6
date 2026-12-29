#!/bin/bash
# skip-reasons.sh LIST OUT: run the Vulkan cases of LIST on the laptop shim, 50 a process, PAR at once (default 4), and
# write OUT.tsv (case, status, reason) and OUT.sum (reasons by count, numbers folded). NotSupported reasons are real on
# the shim (they come from features and limits); any other status is not.
#   tools/shim/skip-reasons.sh var/cts-lists/vk-skips-cjv.txt var/skips/vk-cjv
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
list=$(realpath "$1"); out=$(realpath -m "$2"); par=${PAR:-4}
mkdir -p "$out.d"; rm -f "$out.d"/chunk-* "$out.d"/*.qpa
split -l 50 -d -a 4 "$list" "$out.d/chunk-"
cd "$top/cts/build-vk-x86/external/vulkancts/modules/vulkan" || exit 1
ls "$out.d"/chunk-* | xargs -P "$par" -I{} sh -c 'timeout 900 "$0/shim-run.sh" ./deqp-vk --deqp-caselist-file={} \
	--deqp-archive-dir=$HOME/Developer/iphone6-linux/cts/vk-cts/external/vulkancts/data --deqp-log-filename={}.qpa \
	>/dev/null 2>&1' "$here"
python3 -I - "$out" <<'EOF'
import sys, re, glob, collections
out = sys.argv[1]; rows = []
for q in sorted(glob.glob(out + '.d/chunk-*.qpa')):
    t = open(q, errors='replace').read()
    for m in re.finditer(r'#beginTestCaseResult (\S+)(.*?)(#endTestCaseResult|#terminateTestCaseResult[^\n]*)', t, re.S):
        s = re.search(r'<Result StatusCode="(\w+)">([^<]*)', m.group(2))
        st, why = (s.group(1), s.group(2)) if s else ('Crash', m.group(3))
        rows.append((m.group(1), st, ' '.join(why.split())))
with open(out + '.tsv', 'w') as f:
    for r in rows: f.write('\t'.join(r) + '\n')
c = collections.Counter()
for _, st, why in rows:
    if st == 'NotSupported':
        c[re.sub(r'\b\d+\b', 'N', re.sub(r'\s+at \S+:\d+$', '', why))] += 1
    else:
        c['(' + st + ')'] += 1
with open(out + '.sum', 'w') as f:
    for k, n in c.most_common(): f.write(f'{n:6d}  {k}\n')
print(len(rows), 'cases;', sum(v for k, v in c.items() if not k.startswith('(')), 'not supported')
EOF
