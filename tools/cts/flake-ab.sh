cd /tmp; for f in flake.sh flake-near.txt; do wget -q -O $f http://172.16.43.2:8642/$f; done
sh flake.sh /tmp/flake-vk76.txt 40 $1; sh flake.sh /tmp/flake-near.txt 8 $1
