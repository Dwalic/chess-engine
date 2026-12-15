#!/bin/bash
# 2026-12-15 head-to-head: HKA net vs V1 net, same binary as the SF ladder (eval is the only difference). tc=10+0.1, 160 games (80 paired openings).
R=C:/Users/ismai/CLionProjects/chess-engine
D=$R/matches/hka_vs_v1_2026-12-15
EXE=$R/matches/sf_ladder_2026-12-15/basic_search_ladder.exe
CC=$R/tools/cutechess/cutechess-1.5.1/cutechess-cli.exe
cd "$D" || exit 1
echo "$(date '+%F %T') START" > status.txt
"$CC" -engine name=HKA cmd=$EXE dir=$D proto=uci option.Hash=16 option.EvalFile=$R/nets/nn_hka512_v1.nnue \
      -engine name=V1 cmd=$EXE dir=$D proto=uci option.Hash=16 option.EvalFile=$R/nets/nn512_v1.nnue \
      -each tc=10+0.1 -openings file=$R/matches/openings_lichess_balanced.epd format=epd order=random \
      -games 2 -rounds 80 -repeat -concurrency 11 -recover -pgnout "$D/hka_vs_v1.pgn" > "$D/hka_vs_v1.log" 2>&1
echo "$(date '+%F %T') END exit=$? $(grep -a '^Score of' hka_vs_v1.log | tail -1)" >> status.txt
