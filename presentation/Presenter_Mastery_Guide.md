# First-Principles Presenter Guide (12-Slide Lean Deck)

**Deck:** `CAI3101_NNUE_Chess_Engine_Presentation_Lean.pptx` (~9 min total: **4:30 Marwan** / **4:30 Ismail**)  
**How to read this:** Every slide starts with **1 Root Principle** (if you understand it, you never have to memorize a script), then branches into the **exact facts on the slide**, then branches into **TA follow-up questions**.

---

## The Entire Project in 4 First Principles

1. **Problem:** Chess has ~$10^{120}$ game paths → search can't reach checkmate → leaf boards need a learned evaluator $h(s)$ (**Supervised Continuous Regression**).
2. **Data:** Static evaluation only makes sense on **quiet** boards → uniformly sample 60% of Lichess (417.9M → 250.7M) and filter to **141.7M deep (≥20), quiet** boards (`140.97M` train + `708K` unseen val).
3. **Model:** Sparse binary board (`6,144` features = `8 king buckets × 768 piece-squares`) → `512×2` incremental accumulator (`−W_old + W_new`) → **SCReLU** (`clamp²` for pairwise piece synergy) → `1` score, trained with **Win-Prob Sigmoid MSE**, **Shared Factoriser**, and **QAT (`fake_quant` STE)**.
4. **Result:** **−9.9% lower validation MSE** vs. plain NNUE (`0.00705 → 0.006355`), `~76 cp` MAE, **`0.50 cp`** int16 fidelity ($r = 0.999999$), **10–0** vs. Stockfish 1320.

---

# PRESENTER 1 — Marwan Kamhawi (Slides 1–6 · 4:30)

---

### Slide 1 — Title Slide *(0:20)*
- **Root Principle:** Hybrid AI = **Classical Search** (tactical lookahead in C++20) + **Supervised ML** (learned board intuition trained in PyTorch).
- **Branches:**
  - *Offline Training:* GPU, PyTorch, `float32`, happens once.
  - *Online Play (Inference):* CPU, C++20, `int16`, weights are frozen.
- **TA Follow-Up:**
  - *Q: Does it learn while playing you?* → No, offline supervised learning; weights are frozen after export.

---

### Slide 2 — Supervised Regression & Algorithm Selection *(0:55)*
- **Root Principle:** We have labeled pairs `(board x, continuous win probability t)` where **piece interactions matter** and **CPU latency must be nanoseconds**.
- **Branches (Why every other algorithm fails):**
  - **K-Means:** Unsupervised (ignores labels); two nearly identical boards can differ by a forced mate.
  - **Naive Bayes:** Assumes feature independence $P(x_1, x_2 \mid y) = P(x_1 \mid y)P(x_2 \mid y)$ — false in chess (a pawn on `g2` only protects a king *if* the king is on `g1`).
  - **Linear / Logistic Regression:** Purely additive weights per piece-square = static Piece-Square Table; zero piece synergy.
  - **Decision Trees:** Explode in depth/memory on `6,144` sparse features and `141.7M` rows.
  - **CNN:** Assumes translation invariance (false in chess—rank 7 ≠ rank 2) and is ~1000× too slow per node on CPU.
  - **NNUE (Sparse MLP):** Learns non-linear interactions AND updates incrementally in $O(512)$ ops/move.
- **TA Follow-Ups:**
  - *Q: Supervised or unsupervised? Classification or regression?* → **Supervised Continuous Regression** (search needs continuous numbers to rank `+0.35` vs `+0.12`).
  - *Q: Why not Reinforcement Learning (like AlphaZero)?* → RL self-play needs massive compute; public Stockfish labels let us distill grandmaster evaluation via supervised learning.

---

### Slide 3 — Lichess Dataset, Sampling & Quiet Filtering *(0:50)*
- **Root Principle:** Garbage labels or train/test distribution mismatch ruin supervised learning — every filter aligns our training data with what the engine actually evaluates at runtime.
- **Branches:**
  - **417.9M → 250.7M (60% Bernoulli Sampling):** Independent 60% coin flip per line (`Z ~ Bernoulli(0.6)`) gives an unbiased uniform sample across the whole file (taking the first 250M lines would bias by opening/date).
  - **Drop depth < 20:** Removes noisy tactical labels that corrupt gradients.
  - **Drop forced mates:** Mate scores are discontinuous ($\pm\infty$) and blow up MSE regression.
  - **Drop checks, captures, promotions (Quiet Only):** At runtime, Quiescence Search finishes captures *before* calling NNUE → training on quiet boards eliminates **distribution shift**.
  - **STM Normalization & Split:** Flip score sign when Black moves (positive = good for side to move), clamp outliers to `±3,000 cp`, split **140.97M train (99.5%) / 708,368 unseen val (0.5%)**.
- **TA Follow-Ups:**
  - *Q: Why 99.5% / 0.5% instead of 80/20 or k-fold CV?* → Validation reliability depends on **absolute sample count** ($SE \propto 1/\sqrt{N_{\text{val}}}$), not percentage. `708,368` unseen boards already has near-zero variance, and 10-fold CV would waste ~15 GPU hours for no statistical gain.

---

### Slide 4 — Sparse Binary Features & NNUE Incremental Accumulator *(0:55)*
- **Root Principle:** A chess board is a **sparse 0/1 vector** ($\le 32$ ones), so Layer 1 matrix multiplication collapses to **summing ~30 weight rows** — and moving 1 piece only changes **2 rows**.
- **Branches:**
  - **One-Hot Binary Encoding:** $2\text{ colors (own/enemy)} \times 6\text{ piece types} \times 64\text{ squares} = \mathbf{768}$ binary features (0 or 1). Over 95% are `0`.
  - **Standard Dense Layer 1:** $\mathbf{a} = W^\top \mathbf{x} + \mathbf{b} = \sum_{i=1}^{6144} x_i W_{i,:} + \mathbf{b}$ ($W$ has `6,144` rows × `512` hidden neurons).
  - **Base Case (Root Refresh):** Drop all `0` slots → $\mathbf{a} = \mathbf{b} + \sum_{i \in S} W_{i,:}$ (sum bias + the $\le 32$ active piece rows).
  - **NNUE Incremental Update (Move $u \to v$):** $\mathbf{a}_{\text{new}} = \mathbf{a}_{\text{old}} - W_{u,:} + W_{v,:}$ (~15× fewer ops; unmake = stack pop).
  - **Dual Perspective (`512 × 2 = 1,024`):** One accumulator for Side-to-Move, one for Opponent (Black flips ranks via `sq ^ 56`) so the output layer can capture **tempo**.
- **TA Follow-Ups:**
  - *Q: Why 768 binary features instead of 64 integers (0–12 per square)?* → Piece types are **categorical, not ordinal**; integer encoding implies nonsense math like `Pawn + Knight = Bishop`. One-hot lets every `(color, piece, square)` learn an independent weight row.
  - *Q: What is a hidden neuron?* → Exact same math as any neuron ($\sigma(\sum w_i x_i + b)$), just sitting *between* input and output so each of the 512 neurons acts as a learned positional pattern detector.
  - *Q: Does the incremental update lose accuracy?* → Zero—integer add/subtract is exact (0 cp diff vs. full refresh).

---

### Slide 5 — 8 Static Mirrored King Buckets (`6,144 × 512`) *(0:45)*
- **Root Principle:** A piece's value depends on where your king stands → cross `(own king zone) × (piece, square)` so Layer 1 learns king-relative weights directly.
- **Branches:**
  - **Exact Numbers:** $8\text{ king buckets} \times 768\text{ features/bucket} = \mathbf{6{,}144}\text{ input features}$; $\times\; 512\text{ hidden neurons} = \mathbf{3{,}145{,}728}\text{ weights}$.
  - **Static Spatial Partition:** Fixed 64-square map (`B0`=corners `a1/h1`, `B1`=castled `b1/g1`, `B3`=center `d1/e1`, `B7`=active endgame king ranks 5–8). Your own king square selects which of the 8 tables scores all pieces.
  - **Horizontal Mirroring (`sq ^ 7`):** If own king is on files `e–h`, mirror all pieces onto `d–a` — exploits left–right symmetry to **double effective training data**.
  - **Bias–Variance Sweet Spot:** `1` bucket underfits king safety (high bias); `64` unmirrored buckets starve rare squares & bloat memory (high variance); `8` mirrored buckets balance both.
- **TA Follow-Ups:**
  - *Q: Are the 8 buckets learned like K-Means clusters?* → No, the 8 spatial zones are static domain knowledge; the 3.15M weights *inside* them are learned from data.

---

### Slide 6 — Backprop Learning + Optimization Trick #1: Shared Factoriser *(0:45 — Handoff)*
- **Root Principle:** Zero chess rules are hardcoded — **Backpropagation (Chain Rule) + Gradient Descent** discover king safety from data correlations, and a **Shared Factoriser** prevents rare buckets from starving.
- **Branches:**
  - **How Backprop Learns King Safety:**
    1. Start near 0 (random init).
    2. In 141.7M boards, `King@g1 (B1) + Pawn@g2` correlates with higher Stockfish win prob than missing `g2`.
    3. Gradient Descent ($w_{k+1} = w_k - \eta \frac{\partial L}{\partial w_k}$) updates **only active rows** (since $\frac{\partial z}{\partial W_i} = x_i = 0$ for absent pieces).
    4. Row `(B1, WP@g2)` converges to a strong weight; Row `(B3, WP@g2)` learns less.
  - **Optimization Trick #1 — Shared Factoriser:**
    $$W_{\text{bucket}} = W_{\text{shared}}\;(\text{`ft\_f`}, 768\times 512) \;+\; \Delta W_{\text{bucket}}\;(\text{`ft\_b[k]`}, 768\times 512)$$
    - `W_shared` trains on **all 141.7M boards** (universal chess: Queen ≈ 9, center control).
    - `ΔW_bucket` trains only in bucket $k$ (king-specific adjustments).
    - **Merged before export** → rare buckets (`B7`) inherit strong weights with **zero runtime cost**.
- **TA Follow-Ups:**
  - *Q: What is backpropagation in one sentence?* → Applying the calculus Chain Rule backwards from Loss $L$ to Layer 1 to compute $\frac{\partial L}{\partial w}$ for every weight so Gradient Descent knows which way is downhill.
  - *Q: Does the factoriser slow down inference?* → No—`ft_f + ft_b[k]` is summed once during export into one table.

---

# PRESENTER 2 — Ismail Fateen (Slides 7–12 · 4:30)

---

### Slide 7 — Activation Function: Squared Clipped ReLU (SCReLU) *(0:50)*
- **Root Principle:** Without non-linearity, stacked layers collapse into Linear Regression ($W_2 W_1 x$). **SCReLU** ($\text{clamp}(z, 0, 1)^2$) simultaneously guarantees **safe integer bounds** AND creates **pairwise piece interactions** in one layer.
- **Branches:**
  - **Why Clipped `[0, 1]`:** Maps cleanly to `[0, 255]` in `int16` ($255^2 = 65{,}025$) → prevents integer overflow (plain ReLU is unbounded).
  - **Why Squared (Algebraic Proof):**
    - Linear CReLU: $z = w_1 x_1 + w_2 x_2$ (purely additive—no synergy bonus).
    - SCReLU: $z^2 = (w_1 x_1 + w_2 x_2)^2 = w_1^2 x_1^2 + \mathbf{2 w_1 w_2\, x_1 x_2} + w_2^2 x_2^2$.
    - Since $x_1, x_2 \in \{0, 1\}$, **$x_1 \cdot x_2 = 1$ ONLY when BOTH pieces co-occur** → a learned **pairwise AND-gate** (bishop pair, pawn shield + king) in 1 fast hidden layer instead of 5 slow layers.
- **TA Follow-Ups:**
  - *Q: Why not Sigmoid or Tanh in the hidden layer?* → `exp()` is ~20–50× slower on CPU than integer clamp + multiply, and Sigmoid/Tanh suffer vanishing gradients at both tails.
  - *Q: What is the derivative of SCReLU?* → $2z$ on $(0, 1)$, and $0$ outside (continuous at $z=0$, unlike ReLU's kink).

---

### Slide 8 — Win-Probability Sigmoid MSE & Minibatch Adam *(0:55)*
- **Root Principle:** Centipawns are non-linear in game outcome — mapping scores through **Sigmoid** concentrates gradient updates on close, decisive games instead of already-won blowouts.
- **Branches:**
  - **MSE (Mean Squared Error):** $\frac{1}{N}\sum_{i=1}^N (\hat{y}^{(i)} - t^{(i)})^2$ — differentiable average squared error minimized during training.
  - **Our Objective:** $L = \frac{1}{N}\sum (\sigma(\hat{y}^{(i)}) - \sigma(\text{cp}^{(i)}/400))^2$, where $\sigma(z) = \frac{1}{1+e^{-z}}$.
  - **Case A vs. Case B Proof (Same 100 cp Error):**
    - **Case A (`0 → +100 cp`):** Win prob jumps **+6.2%** (steep slope $\sigma'(0) = 0.25$ → **large gradient** $\frac{\partial L}{\partial w}$).
    - **Case B (`+1500 → +1600 cp`):** Win prob moves **+0.5%** (flat slope $\sigma' \approx 0$ → **tiny gradient**).
  - **Training Setup:** Minibatch **Adam** (batch `16,384` × `20` epochs ≈ 89 min on GPU), **Cosine LR decay** (`1e-3 → 1e-5`), exported `best.pt` (lowest validation loss).
- **TA Follow-Ups:**
  - *Q: Difference between Loss Function and Evaluation Metric?* → Loss (Sigmoid MSE) must be smooth/differentiable for backprop; Evaluation Metric (Centipawn MAE on `|cp| < 500`) is for human interpretability.
  - *Q: Why Adam instead of plain SGD?* → Our features are sparse (common pawns vs. rare bucket features); Adam adds momentum + adaptive per-weight learning rates so sparse features converge cleanly.
  - *Q: Why decay the learning rate?* → High LR explores fast early; low LR (`1e-5`) settles cleanly into the minimum without overshooting.

---

### Slide 9 — Optimization Trick #2: Quantization-Aware Training (QAT / STE) *(0:45)*
- **Root Principle:** Fast CPU inference needs `int16` weights, but `round()` has **zero derivative** (killing backprop) — the **Straight-Through Estimator (`fake_quant`)** gives rounded weights *forward* and slope `1` *backward*.
- **Branches:**
  - **The 1-Line Formula:** `return w + (torch.round(w * q) / q - w).detach()`
    - **Forward:** `w` cancels `-w` → network evaluates using the **exact `int16`-rounded weight** $\tilde{w} = \text{round}(w\cdot q)/q$ and learns to compensate for rounding.
    - **Backward:** `.detach()` zeroes the rounding term's gradient → $\frac{\partial \tilde{w}}{\partial w} = 1$, so gradients flow straight through!
  - **Weight Clipping (`±1.98`):** Max integer weight is `1.98 × 255 = ±505` (far below `int16` limit `±32,767`) → mathematically impossible to overflow.
  - **Proof:** Across 1,012 real positions, float32 vs. `int16` C++ error is only **`0.50 cp`** mean ($r = 0.999999$).
- **TA Follow-Ups:**
  - *Q: Why not just round weights AFTER training (Post-Training Quantization)?* → Rounding after training introduces uncompensated errors across 3.15M weights; QAT lets the network adapt *during* training, cutting quantization error to half a centipawn.

---

### Slide 10 — Model Progression & Quantitative Evaluation *(0:55)*
- **Root Principle:** Validate systematically across **3 stages** (Handcrafted Baseline → Plain NNUE → King-Bucket NNUE) using **unseen hold-out metrics** AND **real gameplay**.
- **Branches:**
  - **Baseline (Handcrafted PSQ):** Material × 1 static square table → blind to king safety, pawn structure, and endgames.
  - **Iteration 1 (Plain NNUE):** `768` features, `50M` positions (`0.77 MB`) → Val MSE **`0.007050`**, Close-Pos MAE **`~79 cp`**.
  - **Main Model (King-Bucket NNUE):** `6,144` features, `141.7M` positions (`6.0 MiB`) → Val MSE **`0.006355` (−9.9%)**, Close-Pos MAE **`~76 cp`**.
  - **Overfitting Proof:** `140.97M` unique boards / `3.15M` parameters = **45× data-to-parameter ratio** + smooth loss tracking on `708K` unseen validation boards + `best.pt` selection.
  - **End-to-End Proof:** `0.50 cp` QAT fidelity + **`+10 =0 −0`** clean sweep vs. Stockfish 1320 Elo.
- **TA Follow-Ups:**
  - *Q: Isn't `76 cp` MAE (3/4 of a pawn) high?* → That's **0-ply static error** (zero lookahead!) on complex middlegames. Once wrapped inside depth-10+ Alpha-Beta + Quiescence search, tactics are resolved by search and playing strength jumps dramatically.
  - *Q: Did the −9.9% MSE come from King Buckets or more data (141M vs 50M)?* → Both worked together: buckets added king-safety capacity, and 141.7M boards prevented those 8× more parameters from overfitting. Isolating them on an identical 50M split is listed in our Future Work.

---

### Slide 11 — Classical Adversarial Search & Desktop App *(0:35)*
- **Root Principle:** Search and ML amplify each other — Alpha-Beta resolves deep tactics, while NNUE evaluates quiet leaves fast and accurately.
- **Branches:**
  - **Negamax + Alpha-Beta Pruning:** Zero-sum Minimax ($\max(-\text{negamax})$) pruning branches that cannot beat $[\alpha, \beta]$.
  - **Iterative Deepening + Move Ordering:** Search depth 1, 2, 3… using earlier best moves & captures first so Alpha-Beta triggers cutoffs immediately.
  - **Transposition Table (Zobrist Hash):** Caches evaluated positions so different move orders reaching the same board aren't re-searched.
  - **Quiescence Search:** Finishes captures/promotions at depth 0 to fix the **Horizon Effect** (matching our quiet training data!).
  - **Desktop GUI & UCI:** Native Windows app with eval bar, Move Classifier (win-probability delta), and 3,865-line Opening Book.
- **TA Follow-Ups:**
  - *Q: What is the Horizon Effect?* → Stopping search mid-capture (e.g., right after `Q×P`) tricks static eval into thinking you're up a pawn while missing that your Queen gets recaptured on the very next move. Quiescence Search fixes it.

---

### Slide 12 — Conclusions, Limitations & Future Work *(0:30)*
- **Root Principle:** Strong ML engineering means owning your limitations honestly and proposing concrete, measurable next experiments.
- **Branches:**
  - **Limitations:** Single hidden layer (`512×2 → 1`), Stockfish centipawn labels only (no real Win/Draw/Loss game outcomes), single-threaded search, GUI button defaults to lightweight `v1` net (Main King-Bucket net loads via UCI `EvalFile`).
  - **Future Work:** Deeper head (`512×2 → 16 → 32 → 1`), **WDL blending** ($\lambda\cdot\text{eval} + (1-\lambda)\cdot\text{WDL}$) for stronger endgames, controlled 50M bucket ablation, Lazy SMP multi-threading & GUI net picker.
- **TA Follow-Up:**
  - *Q: Single highest-impact ML upgrade if you had 2 more weeks?* → Blending real **WDL game outcomes** into the loss + adding a compact second hidden layer (`512×2 → 16 → 32 → 1`).
