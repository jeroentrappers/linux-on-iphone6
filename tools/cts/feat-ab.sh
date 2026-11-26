#!/bin/sh
# feat-ab.sh NAME:LIST:OFFVAR[:MODULE] ... : per feature (MODULE gles3 by default), the case list with the installed driver as is ("on") and with the
# feature's opt-out variable set ("off"); results in /data/cts/out-feat-NAME-{on,off}; /data/cts/feat.done at the end.
# e.g. feat-ab.sh shadow:f-shadow.txt:G4P_NOSHADOWALU 3d:f-3d.txt:G4P_NO3DLINEAR
rm -f /data/cts/feat.done
for spec in "$@"; do
	name=${spec%%:*}; rest=${spec#*:}; list=${rest%%:*}; rest=${rest#*:}; off=${rest%%:*}; mod=gles3
	[ "$rest" != "$off" ] && mod=${rest#*:}
	sh /data/cts/run-gles.sh $mod /data/cts/$list /data/cts/out-feat-$name-on
	env $off=1 sh /data/cts/run-gles.sh $mod /data/cts/$list /data/cts/out-feat-$name-off
done
echo done > /data/cts/feat.done
