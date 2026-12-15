# Fact-check: CAI3101_NNUE_Chess_Engine_Presentation.pptx vs repo

## WRONG / misleading (fix first)

- **S15 + S17, "+10 =0 −0 vs SF 1320 (10s+0.1s)" / "10–0 vs Stockfish 1320"**: WRONG as an NNUE result. The 10–0–0 is real (matches/basic_final_vs_sf1320.log, last "Score of" line; TimeControl 10+0.1), but it was played by `BasicSearch_final` with the **piece-square eval**. It was committed in 461c787 (2026-11-21 10:41), *before* NNUE existed (04553cf, 11:48). Better NNUE evidence (untracked): matches/sf_gauntlet/nnue_vs_sf2400.log `NNUE_nn512_v1 vs SF2400: 159-26-15`; matches/sf_ladder_2026-12-15/hka_vs_sf2400.log `HKA vs SF2400: 54-2-4` (5+0.05); hka_vs_sf2700 was still running (23-5-3 at 31 games).
- **S14 table, "0.77 MB" (v1 net)**: WRONG. nn512_v1.nnue is 789,540 B, which is 0.79 MB or 0.75 MiB. docs/04_evaluation.md:345 has the same error.
- **S16, "live eval bar"**: WRONG. The GUI has no eval bar. The eval is shown as text (`depth 9 nodes … eval +0.35`, docs/06_gui_app.md:554-576). An eval bar appears only as a plan (docs/NNUE_ENGINE_PLAN.md:391). engine_ui/chess_app.cpp has only player top/bottom bars (lines 97, 1120).
- **S15, "~2.6× AVX2 — Hand-tuned AVX2 SIMD kernels vs plain SSE2"**: WRONG attribution. The 2.6× was measured for `-mavx2` **auto-vectorisation** vs SSE2 (CMakeLists.txt:17-19). Hand intrinsics do exist (nnue/src/nnue.cpp:18,139), but the 2.6× figure was not measured for them. Say "AVX2 build ~2.6× faster NNUE search than SSE2".
- **S10, "[0,255] in int16 … squared values ≤ 65,025, preventing overflow"**: misleading. 65,025 is larger than int16 max (32,767). Overflow is avoided because clamp(x)·w ≤ 255×127 fits int16 and the second ×x is accumulated in int32 via madd (docs/04_evaluation.md:542-544, 700).
- **S12 code listing, file named tools/nnue/train_hka.py**: simplified, not verbatim. Differences:
  - Real out bias is `fake_quant(self.out.bias, QA*QB)`; the slide has raw `self.out.bias` (train_hka.py:97-98).
  - `padding_idx=PAD` is missing from embedding_bag (:94-95).
  - `.squeeze(1)` is missing (:99).
  - `n` is undefined in the listing.
  - Merge+clip lives in `merged_ft()` using INPUTS/hidden, not a hardcoded reshape(6144,512) (:85-88).
  - Label it "simplified from train_hka.py".
- **S12, line-number refs (Lines 7–8, 14, 15, 17, 20, 23–25)**: these are listing numbers, not file lines. Real lines: fake_quant 71-73, class 76, ft_b/ft_f 80-81, merge+clamp 87-88, fake_quant(...,QA) 92, embedding_bag 94-95, SCReLU 96, loss_fn 163-165.
- **S5, "clamps extreme outliers to ±3,000 cp" (listed as preprocessing)**: imprecise. The converter clamps to ±10,000 (docs/11_tools_and_nnue_training.md:204). The ±3000 clamp is applied in the loss (train_hka.py:52, 164).
- **S13, "Per-Step Weight Clipping (±1.98)"**: partly wrong. Per step, ft_b is clipped to ±3.96 (2×CLIP); ft_f, bias and out are clipped to ±1.98. The merged weight is clamped to ±1.98 in the forward pass (train_hka.py:87-88, 102-106). The 505 bound still holds: the net file has min −505 / max 505.

## UNCLEAR

- **S14/S17, "−9.9% MSE" (0.007050 → 0.006355)**: the math is OK (9.86%). But the two validation sets differ (500K from the 33% sample vs 708K from the 60% sample), so the comparison is not like for like. models/nn512_v1/train_meta.json, models/hka512_v1/train_meta.json.
- **S16, "Razoring tested & disabled after ablation"**: razoring is disabled, but because it missed mates (WAC.001 mate-in-2 at depth 7), not after an Elo ablation (docs/03_search.md:531-541).
- **S8, "Finny cache … cached board for that bucket"**: the cache is keyed by (perspective, kingKey = bucket×2+mirror), 2×16 entries (docs/04_evaluation.md:365, 671). Close enough.
- **S2 table, "141.7M training samples"**: 141.7M is all records. Training used 140.97M (the rest is validation).
- **S4, "CC0 open license"**: NOT FOUND in the repo for the eval DB (CC0 is cited only for chess-openings, docs/11:644). It is true externally.

## OK

- **S3/S4, 22.5 GB .jsonl.zst**: OK (22,499,667,845 B, docs/11_tools_and_nnue_training.md:87).
- **S4, 417,862,375 positions / 417.9M**: OK (docs/11:109, 211). "Unique positions" matches docs/11:90.
- **S4, p=0.60, seed=7**: OK (`convert_lichess all.bin 0.6 7`, docs/11:172).
- **S4, 250.7M sampled**: OK (250,716,884, docs/11:172; 417.86M×0.6 = 250.72M).
- **S4, "without decompressing 100+ GB"**: OK (docs/11:118-130).
- **S3/S5/S9, 141.7M clean**: OK (141,673,732, docs/11:172).
- **S5, depth≥20, mates dropped, in-check/capture/promotion dropped, STM POV**: OK (docs/11:186-204).
- **S5, split 140.97M / 708,368 (99.5/0.5%)**: OK (train_meta.json hka; 708,368/141,673,732 = 0.500%).
- **S2/S6/S8, 768 = 2×6×64; 8×768 = 6,144; ≤32 active; >95% zeros**: OK (train_hka.py INPUTS; 32/768 = 4.2%).
- **S8, 6,144×512 = 3,145,728 ≈ 3.15M**: OK. The exported net has 3,147,265 params, so "3.15M-parameter" on S17 is also OK.
- **S8, bucket layout B0 a1/h1, B1 b1/g1, B3 d1/e1, B7 ranks 5–8 (and the image grid)**: OK (docs/11:419-427; train_hka.py:59).
- **S8, mirroring sq^7 when king on files e–h**: OK (docs/11:410-414).
- **S9/S12, ft_b zeros [8,768,512], ft_f randn×0.05 [768,512], merged**: OK (train_hka.py:80-81, 87).
- **S3/S13, QA=255, QB=64, int16 (out bias int32)**: OK (train_hka.py:54-55; docs/04:534-539).
- **S13, 1.98×255 = 504.9 ≈ 505; 32×505 = 16,160 < 32,767**: OK. Net file min/max = −505/+505 (S15 histogram OK).
- **S11, σ(cp/400)**: OK (train_hka.py:53, 164).
- **S11, +6.2% / +0.5%; 100² = 10,000**: OK (computed 0.0622 and 0.0050).
- **S12, Adam, batch 16,384, cosine 1e-3→1e-5**: OK (train_hka.py:195-197, 243, 250-251).
- **S3/S12, 20 epochs, 89 min**: OK (hka train_meta.json: epochs 20, minutes 89.0). Note: the default is 40, cut to fit the time budget.
- **S12, 708K val each epoch, best.pt saved**: OK (train_hka.py:307).
- **S14, v1: 50.0M pos, val 0.007050, MAE ~79 cp**: OK (best_val_loss 0.0070497, epoch-44 MAE 78.83). The v1 run was 45 epochs / 54 min.
- **S14, HKA: val 0.006355, MAE ~76 cp (−3 cp)**: OK (0.0063554; MAE 76.25 at best epoch, 78.83−76.25 = 2.6).
- **S14, 6.0 MiB**: OK (6,294,564 B = 6.003 MiB).
- **S14, 45× data/param**: OK (141.67M / 3.146M = 45.0).
- **S15/S17, 0.50 cp mean, max 1.02 cp, 1,012 positions, r = 0.999999**: OK. Recomputed from tools/nnue/test_positions_hka.txt: mean 0.496, max 1.016, r = 0.9999987. Also docs/10:593.
- **S15, bit-exact incremental = full refresh**: OK (docs/10_testing_and_build.md:505-512). Done for random nets plus 100 games on the trained net.
- **S15/S17, 11/11 CTest**: OK (11 add_test in CMakeLists.txt:162-307; docs/10:577).
- **S7 image, ±20,000 cp clamp**: OK (docs/04_evaluation.md:19, 79).
- **S16, TT 16-byte entries, 6-bit generation**: OK (docs/03_search.md:383, 411).
- **S16, ordering TT → MVV-LVA captures → 2 killers → history**: OK (docs/03_search.md:48, 488).
- **S16, PVS/ID/negamax, null move, RFP, futility, LMP, LMR, check ext., delta pruning in QS, make/unmake + Zobrist**: OK (docs/03_search.md:47-49, 128, 689; docs/02:16-19).
- **S16, 3,865 book lines**: OK (docs/08_opening_book.md:59).
- **S16, classifier labels**: OK (docs/07_move_classifier.md:4).
- **S16, EvalFile loads any .nnue; MoveVarietyCp with null-window checks**: OK (docs/05:166; docs/09:31, 46).
- **S17, GUI defaults to nn512_v1; HKA only via EvalFile; single thread; no aspiration/SEE**: OK (docs/12_known_limits.md:19, 30; docs/03_search.md:207, 483).
