# fixtest.sh: the small checks for the review's bugs (tools/vk/g4pvkblit.c, then mrtwide.sh)
cd /tmp
for f in g4pvkblit mrtwide.sh g4pglmrt; do wget -q -O $f http://172.16.43.2:8642/$f; done; chmod +x g4pvkblit g4pglmrt
dmesg -c > /dev/null
HOME=/tmp VK_DRIVER_FILES=/tmp/vk/powervr_icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 LD_LIBRARY_PATH=/tmp/vk timeout 60 ./g4pvkblit
sh mrtwide.sh
