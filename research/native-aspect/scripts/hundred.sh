#!/bin/zsh
# hundred.sh <tag> <WxH> [secs] [ENV=val ...]: a 100 Mario run (Easy, autoplay) against the scratch test server on
# 127.0.0.1:8661 (mmk server --dir data/server; account in data/account.txt). Shots: data/build/na/<tag>_*.png (the
# run's moments) and data/build/<tag>_hs/ (the SMM1 screens).
cd "/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929/research/native-aspect"
tag=$1; win=$2; secs=${3:-170}; shift 3 2>/dev/null || shift $#
TOK=$(sed -n 's/^token //p' data/account.txt)
mkdir -p data/build/${tag}_hs
./scripts/nv.sh $tag $win $secs SMM2_SEED=4 RECOMP_NATIVE_VIEW=${NV:-1} RECOMP_MOD_100MARIO=1 \
  RECOMP_MOD_SERVER=http://127.0.0.1:8661 RECOMP_MOD_TOKEN=$TOK RECOMP_MOD_RULESET=hundred RECOMP_MOD_LOG=1 \
  RECOMP_MOD_UNLOCK_ALL=1 RECOMP_MOD_AUTOPLAY=jump RECOMP_MOD_AUTOPLAY_SKIP=25 RECOMP_HUNDRED_AUTO=0 \
  RECOMP_HUNDRED_SHOTS=build/${tag}_hs RECOMP_MOD_SHOTS=na/$tag \
  LARECOMP_INPUT="2500:L:20,2500:R:20,2800:RIGHT:8,2900:A:8,3300:DOWN:8,3400:A:8,4600:DOWN:8,4700:RIGHT:8,4800:A:8" "$@" \
  | grep -v "^\[scale"
