#!/bin/bash
# pause0.sh TAG [GATES]: the installed driver with the kernel's 200 us pauses off (job_settle_us, unmap_settle_us): the KHR
# list that failed without them three times, then the six gate lists GATES (2) times. Puts the pauses back.
cd "$(dirname "$0")/../.." || exit 1
P=/sys/module/apple_g4p/parameters
bash tools/cts/wait-ab.sh gles3-khr-main 3 "job_settle_us=0 unmap_settle_us=0"
for i in $(seq "${2:-2}"); do
	bin/ph "echo 0 > $P/job_settle_us; echo 0 > $P/unmap_settle_us; echo pauses \$(cat $P/job_settle_us $P/unmap_settle_us)" 15
	bash tools/cts/gates.sh "$1-p0-$i"
	bin/ph "echo pauses after: \$(cat $P/job_settle_us $P/unmap_settle_us)" 15
done
bin/ph "echo 200 > $P/job_settle_us; echo 200 > $P/unmap_settle_us; echo pauses back: \$(cat $P/job_settle_us $P/unmap_settle_us)" 15
echo PAUSE0-DONE
