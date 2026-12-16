#!/bin/zsh
# usage: run.sh <tag> <WxH> <seconds> [ENV=val ...]   one hidden, muted run in the scratch data root; shots per NA_SHOTS
R="/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929"
D="$R/research/native-aspect/data"
tag=$1; win=$2; secs=$3; shift 3
mkdir -p "$D/shots"
pgrep -x smm2recomp >/dev/null && { echo "another smm2recomp is running: not starting"; pgrep -lf smm2recomp; exit 2; }
cd "$R/recomp"
env LARECOMP_DATA_ROOT="$D" LARECOMP_NO_AUDIO=1 LARECOMP_HIDDEN=1 LARECOMP_WINDOW=$win NA_TAG=$tag NA_SHOT_DIR="$D/shots" \
    RECOMP_MOD_INI="$D/smm2mods.ini" RECOMP_ONLINE_SETUP=0 "$@" \
    perl -e 'alarm shift; exec @ARGV' $secs build/smm2/smm2recomp > "$D/$tag.log" 2>&1
echo "exit $?"
grep -E "^\[na\]|\[scale\]|boot" "$D/$tag.log" | head -20
ls "$D/shots" | grep "^${tag}_"
