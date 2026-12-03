# ipsw-remote

Read single files out of an iOS restore image (IPSW) on Apple's server without downloading it: HTTP range requests
into the IPSW zip, the UDIF disk image inside it, and the APFS volume inside that (LZFSE-compressed blocks are
decoded in pure Python). Used for the iPhone 6s's camera firmware and the dyld shared cache, which the local IPSW
extract lacks.

- `udif.py`: the IPSW URL (iOS 15.8.8 19H422 for the iPhone 6s) and a chunk cache under `var/isp-a9/cache`.
- `apfs.py`: APFS reader (`Vol.path`, `Vol.listdir`, `Vol.read_file`).
- `get_fw.py`: the A9 ISP firmware `adc-poseidon.bin.gz` (H6ISPServices.framework) into `var/isp-a9/`.
- `get_dyld.py`: the six dyld shared cache files into `var/isp-a9/dyld/`.

Run from this directory (`python3 get_fw.py`). Everything they write is Apple's and stays under `var/` (never
committed). For an installable system, Orchard's firmware recipes (`orchard fw build`) are the supported route.
