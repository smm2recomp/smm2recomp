#!/bin/zsh
# The scratch data root for test runs: links to the shared extracted game (read-only use), copies of save / sysdata /
# cache, and test courses. Never the owner's App Support data.
R="/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929"
S=/Volumes/SSD/smm-work/recomp-play/private/smm2
D="$R/research/native-aspect/data"
mkdir -p "$D/extracted" "$D/shots"
for f in exefs romfs smm2game.dylib; do [ -e "$D/extracted/$f" ] || ln -s "$S/extracted/$f" "$D/extracted/$f"; done
[ -e "$D/extracted/smm2game.dylib.id" ] || cp "$S/extracted/smm2game.dylib.id" "$D/extracted/"
[ -d "$D/save" ] || cp -R "$S/save" "$S/sysdata" "$S/cache" "$D/"
[ -e "$D/fonts" ] || ln -s "$S/fonts" "$D/fonts"
printf 'fullscreen = 0\nskip_intro = 1\nshow_fps = 0\nresolution = match\nmute_in_background = 0\n' > "$D/smm2.ini"
printf 'log=0\nonline_setup=later\nsplit_notice=shown\n' > "$D/smm2mods.ini"
cd "$R/research/native-aspect"
for st in M1 M3 MW WU 3W; do python3 -I scripts/mkcourse.py $st "data/c_${(L)st}.dat" >/dev/null; done
python3 -I scripts/mkcourse_n.py M1 data/c_m1_24.dat 24 >/dev/null
printf '# stand, then walk right\n200 -\n150 RIGHT\n400 -\n' > "$D/walk.pad"
echo data ready
