#!/bin/zsh
# usage: nv.sh <tag> <WxH> <seconds> [ENV=val ...]   one hidden, muted run in the scratch data root.
# Shots: LARECOMP_HOST_INPUT="<frame>:shot:na/<name>,..." land in data/build/na/<name>.png. Log: data/<tag>.log
R="/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929"
D="$R/research/native-aspect/data"
tag=$1; win=$2; secs=$3; shift 3
mkdir -p "$D/build/na"
pgrep -f "agent-a8f0e3d121055f929/recomp/build/smm2/smm2recomp" >/dev/null && { echo "our smm2recomp is running: not starting"; exit 2; }
cd "$R/recomp"
env LARECOMP_DATA_ROOT="$D" LARECOMP_NO_AUDIO=1 LARECOMP_HIDDEN=1 LARECOMP_WINDOW=$win \
    RECOMP_MOD_INI="$D/smm2mods.ini" RECOMP_ONLINE_SETUP=0 "$@" \
    perl -e 'alarm shift; exec @ARGV' $secs build/smm2/smm2recomp > "$D/$tag.log" 2>&1
echo "exit $?"
grep -E "^\[view\]|\[scale\]|\[boot\] (in|scene)" "$D/$tag.log" | head -30
