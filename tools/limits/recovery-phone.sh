#!/bin/sh
# the hang-recovery module's first phone test (re/GPU-RECOVERY.md section 6): module swap, no-hang checks, then
# deliberate render hangs (a vertex loop past a 100 ms timeout), each followed by a normal render that must be right.
# Needs no GPU process running. Prints PASS / FAIL lines; stops at the first failure.
S=http://172.16.43.2:8642
pidof deqp-runner deqp-gles3 deqp-gles31 deqp-vk g4pvk >/dev/null && { echo "FAIL: a GPU process is running"; exit 1; }
cd /tmp && wget -q -O rec.ko $S/rec.ko || { echo "FAIL: fetch"; exit 1; }
lsmod | grep -q apple_g4p && { rmmod apple_g4p || { echo "FAIL: rmmod"; exit 1; }; }
insmod /tmp/rec.ko experimental=1 || { echo "FAIL: insmod; reloading the old module"; insmod /tmp/apple-g4p.ko experimental=1; exit 1; }
echo 1 > /sys/module/apple_g4p/parameters/raw_jobs  # as tools/gl/phone-setup.sh
sleep 1; dmesg | tail -3
echo "params: $(for p in /sys/module/apple_g4p/parameters/*; do printf '%s=%s ' $(basename $p) $(cat $p); done)"
cat /sys/kernel/debug/apple-g4p/status | grep -i "recover\|wedge\|lost"
cd /tmp/flat
export LD_LIBRARY_PATH=/tmp/vk VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 HOME=/tmp
ok() { r=$(G4PVK_TRI=1 timeout 30 ./g4pvk 2>&1 | grep -o "triangle: [0-9]* green[^;]*" | head -1); case "$r" in *" 0 green"*|"") echo "FAIL: render after $1: '$r'"; exit 1;; *) echo "PASS: render after $1: $r";; esac; }
ok "module load"
for t in Q F; do echo "no-hang TRI=$t: $(G4PVK_TRI=$t G4PVK_RTFMT=rgba32ui timeout 30 ./g4pvk 2>&1 | grep -o 'uint: [^,]*\|fs ubo: [^(]*' | head -1)"; done
for i in 1 2 3 4 5; do
	s=$(date +%s)
	G4P_RENDER_TIMEOUT=100 G4PVK_TRI=S G4PVK_VL=13 timeout 60 ./g4pvk > /tmp/hang.out 2>&1
	echo "hang $i: exit $?, $(( $(date +%s) - s )) s; $(dmesg | grep -c 'recovery') recovery lines in dmesg"
	dmesg | grep -i "recover\|wedge\|stuck\|lost" | tail -2
	ok "hang $i"
done
cat /sys/kernel/debug/apple-g4p/status | grep -i "recover\|wedge\|lost"
echo "DONE"
