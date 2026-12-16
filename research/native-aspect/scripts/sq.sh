#!/bin/zsh
# sq.sh <course> <WxH> <aspect> <first> <step> <n> [secs] [walk] : shots sq_<course>_<aspect>_<frame>
cd "/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929/research/native-aspect"
c=$1; win=$2; a=$3; f=$4; st=$5; n=$6; secs=${7:-50}; walk=${8:-700:RIGHT:1400}
hi=""; for ((i=0;i<n;i++)); do hi="$hi,$((f+i*st)):shot:na/sq_${c}_${a}_$((f+i*st))"; done
./scripts/nv.sh sq_${c}_$a $win $secs RECOMP_BOOT_COURSE=$PWD/data/c_$c.dat RECOMP_BOOT_KEEP=1 RECOMP_NATIVE_VIEW=${NV:-1} LARECOMP_INPUT="$walk" LARECOMP_HOST_INPUT="${hi#,}" ${=EXTRA} | grep "area" | grep -v "title\|no camera"
