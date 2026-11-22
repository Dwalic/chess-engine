#!/usr/bin/env bash
# Fixed-depth node / nps comparison of evals (single thread, default options).
#   tools/nnue/bench_nps.sh <engine.exe> <depth> psq|<abs net path> ...
# Each net is set with "setoption name EvalFile value <absolute path>".
set -u
ENGINE="$1"; DEPTH="$2"; shift 2
POSITIONS=(
  "startpos"
  "fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3"
  "fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
  "fen r1bq1rk1/pppp1ppp/2n2n2/2b1p3/2B1P3/2N2N2/PPPP1PPP/R1BQ1RK1 w - - 0 1"
  "fen 8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"
  "fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1"
)
for NET in "$@"; do
  TOTN=0; TOTMS=0
  for POS in "${POSITIONS[@]}"; do
    SET=""
    [ "$NET" != psq ] && SET="setoption name EvalFile value $NET"
    OUT=$(printf 'uci\n%s\nisready\nposition %s\ngo depth %s\n' "$SET" "$POS" "$DEPTH" |
          timeout 600 "$ENGINE" 2>&1)
    echo "$OUT" | grep -iE "error" >&2
    LAST=$(echo "$OUT" | grep "^info depth" | tail -1)
    N=$(echo "$LAST" | sed -E 's/.* nodes ([0-9]+).*/\1/')
    MS=$(echo "$LAST" | sed -E 's/.* time ([0-9]+).*/\1/')
    BM=$(echo "$OUT" | grep bestmove | awk '{print $2}')
    printf '  %-10s nodes %10s  time %6s ms  best %s  score %s  %s\n' "$(basename "$NET" .nnue)" \
      "$N" "$MS" "$BM" "$(echo "$LAST" | sed -E 's/.*score (cp|mate) (-?[0-9]+).*/\1 \2/')" "${POS:0:40}"
    TOTN=$((TOTN + N)); TOTMS=$((TOTMS + MS))
  done
  echo "TOTAL $(basename "$NET") depth $DEPTH: nodes $TOTN time ${TOTMS} ms nps $((TOTN * 1000 / (TOTMS > 0 ? TOTMS : 1)))"
done
