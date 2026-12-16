#!/bin/zsh
# usage: matrix.sh <prefix> <on 0|1> <course tags...> -- <aspects...> [-- ENV=val ...]
#   course tags: m1 m3 mw wu 3w m1_24 (data/c_<tag>.dat); aspects: 169 duo 43 1610 219 329
#   One run per course x aspect, one at a time: shots at the course start (+60 frames) and after a walk right.
#   EXE=<path> runs another executable (e.g. the v0.8.0 build). Shots: data/build/na/<prefix>_<course>_<aspect>_{a,b}.png
R="/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929"
D="$R/research/native-aspect/data"
prefix=$1; on=$2; shift 2
courses=(); aspects=(); extra=()
while [[ $# -gt 0 && $1 != -- ]]; do courses+=$1; shift; done; shift
while [[ $# -gt 0 && $1 != -- ]]; do aspects+=$1; shift; done; [[ $1 == -- ]] && shift
extra=("$@")
typeset -A WIN=(169 1280x720 duo 1335x939 43 1200x900 1610 1440x900 219 1680x720 329 2560x720)
exe=${EXE:-build/smm2/smm2recomp}
mkdir -p "$D/build/na"
for c in $courses; do for a in $aspects; do
  pgrep -f "agent-a8f0e3d121055f929/recomp/build/smm2/smm2recomp" >/dev/null && { echo "our smm2recomp is running"; exit 2; }
  tag=${prefix}_${c}_${a}
  (cd "$R/recomp" && env LARECOMP_DATA_ROOT="$D" LARECOMP_NO_AUDIO=1 LARECOMP_HIDDEN=1 LARECOMP_WINDOW=${WIN[$a]} \
    RECOMP_MOD_INI="$D/smm2mods.ini" RECOMP_ONLINE_SETUP=0 RECOMP_BOOT_COURSE="$D/c_$c.dat" RECOMP_BOOT_KEEP=1 \
    RECOMP_NATIVE_VIEW=$on LARECOMP_INPUT="${WALK:-760:RIGHT:160}" \
    LARECOMP_HOST_INPUT="${SHOT_A:-700}:shot:na/${tag}_a,${SHOT_B:-950}:shot:na/${tag}_b" $extra \
    perl -e 'alarm shift; exec @ARGV' ${SECS:-34} $exe > "$D/$tag.log" 2>&1)
  echo "$tag: $(grep -c '^\[view\] frame' "$D/$tag.log") view lines; $(grep '^\[view\] frame' "$D/$tag.log" | tail -1)"
done; done
