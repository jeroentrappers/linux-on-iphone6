#!/bin/sh
# the GPU / CPU throughput probe on the phone (fetches its files from the file server into /tmp/flops):
# CPU: flops-cpu on 1 and 2 cores; GPU: g4pvkcomp with each kernel at several grids, 5 dispatches each (best time).
# Rate = useful ops / (best time - the empty kernel's best time at the same grid). One GPU process at a time.
S=http://172.16.43.2:8642
mkdir -p /tmp/flops && cd /tmp/flops
for f in flops-cpu g4pvkcomp flops-fma.spv flops-empty.spv iops-int.spv; do wget -q -O $f $S/$f; done
chmod +x flops-cpu g4pvkcomp
echo "cpu: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq) kHz"
./flops-cpu 1 200; ./flops-cpu 2 400
export LD_LIBRARY_PATH=/tmp/vk VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 HOME=/tmp
for g in 256 1024 4096; do
	for k in flops-empty flops-fma iops-int; do
		echo "gpu $k groups $g (x64 invocations): $(REPS=5 SPV=$k.spv DISPATCH=$g timeout 60 ./g4pvkcomp $g 2>&1 | grep -o 'time: .*')"
		dmesg | tail -2 | grep -v "BIF fault 0x0/0x0 0x0/0x0" | grep -i "fault\|did not\|timeout" && exit 1
	done
done
