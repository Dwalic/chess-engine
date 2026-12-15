#!/bin/bash
# SF ladder 2026-12-15: main engine (cmake-build-hka basic_search, copied here as basic_search_ladder.exe) with three evals
# (HKA net nn_hka512_v1 = main, older net nn512_v1, PSQ = no EvalFile) vs Stockfish 19 UCI_LimitStrength at several UCI_Elo.
# Same setup as matches/sf_gauntlet/run_gauntlet.sh: tc=10+0.1, SF Threads=1 Hash=16, engine Hash 16 (default),
# openings_lichess_balanced.epd order=random, paired openings (-games 2 -repeat), concurrency 10, -recover.
# 100 games (50 opening pairs) per level. Highest-information levels first so a cut run still has the key data.
R=C:/Users/ismai/CLionProjects/chess-engine
D=$R/matches/sf_ladder_2026-12-15
CC=$R/tools/cutechess/cutechess-1.5.1/cutechess-cli.exe
EXE=$D/basic_search_ladder.exe
SF=$R/tools/stockfish/stockfish.exe
cd "$D" || exit 1
HKA=(-engine name=HKA cmd=$EXE dir=$D proto=uci option.Hash=16 option.EvalFile=$R/nets/nn_hka512_v1.nnue)
V1=(-engine name=V1 cmd=$EXE dir=$D proto=uci option.Hash=16 option.EvalFile=$R/nets/nn512_v1.nnue)
PSQ=(-engine name=PSQ cmd=$EXE dir=$D proto=uci option.Hash=16)
sf() { echo -engine name=SF$1 cmd=$SF dir=$D proto=uci option.Threads=1 option.Hash=16 option.UCI_LimitStrength=true option.UCI_Elo=$1; }
COMMON=(-each tc=5+0.05 -openings file=$R/matches/openings_lichess_balanced.epd format=epd order=random -games 2 -rounds 30 -repeat -concurrency 11 -recover)
run() { # engine-array-name elo
  local -n A=$1; local elo=$2 name=${1,,}_vs_sf$2
  echo "$(date '+%F %T') START $name" >> status.txt
  "$CC" "${A[@]}" $(sf $elo) "${COMMON[@]}" -pgnout "$D/$name.pgn" > "$D/$name.log" 2>&1
  echo "$(date '+%F %T') END $name exit=$? $(grep -a '^Score of' $name.log | tail -1)" >> status.txt
}
for e in 2400 2700 2900 3100 3190; do run HKA $e; done
for e in 2400 2700; do run V1 $e; done
for e in 2000 2400; do run PSQ $e; done
echo "$(date '+%F %T') ALL DONE" >> status.txt
