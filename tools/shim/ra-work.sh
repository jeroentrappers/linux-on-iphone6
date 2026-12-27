#!/bin/bash
# ra-work.sh LIST: per Vulkan case on the laptop shim, the register allocation work of every compile attempt (rounds, spilled,
# seconds: G4P_RADBG) and which retry ended it. For setting retry budgets. PAR=n cases at once, T=seconds a case.
top=$(cd "$(dirname "$0")/../../.." && pwd); here=$top/linux-on-iphone6/tools/shim; w=${OUT:-$(mktemp -d)}; mkdir -p "$w"
export G4P_REFUSEPIPE=1 G4P_NOPIPECACHE=1 G4P_RADBG=1 T=${T:-1500} Q=/dev/null
xargs -P "${PAR:-4}" -I{} sh -c "s=\$(date +%s); '$here/vk1.sh' {} > '$w/{}.log' 2>&1; echo \"rc \$? \$((\$(date +%s)-s)) s {}\" | tee '$w/{}.rc'" < "$1"
echo "$w"
