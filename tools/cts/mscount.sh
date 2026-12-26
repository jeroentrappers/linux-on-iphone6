# mscount.sh N: failing masks (of 16) over N runs for each format, with the caller's G4P_* environment
C=dEQP-VK.renderpasses.renderpass1.suballocation.multisample_resolve
for f in ${F:-r8g8b8a8_unorm r32g32_uint r16g16b16a16_sint}; do t=0; i=0; while [ $i -lt $1 ]; do i=$((i+1)); sh /tmp/one-vk.sh $C.$f.samples_4 /tmp/x.qpa > /tmp/x.out; grep -qE '  (Pass|Fail) \(' /tmp/x.out || echo "$f run $i: no result: $(head -1 /tmp/x.out)"; k=$(grep -o 'WithMask[0-9]*' /tmp/x.qpa | sort -u | wc -l); t=$((t+k)); done; printf '%s %s/%s  ' $f $t $((16*$1)); done; echo
