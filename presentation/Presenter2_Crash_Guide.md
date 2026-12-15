# Presenter 2 Crash Guide — Marwan Kamhawi (Slides 10 – 16)

**Deck:** `CAI3101_NNUE_Chess_Engine_Presentation_v6_Final.pptx` (16 slides total)  
**Your Role:** Presenter 2 — Slides **10 to 16** (~4.5 minutes speaking time; ~35–40 seconds per slide)  
**Teammate (Presenter 1 — Ismail Fateen):** Slides 2 to 9 (Problem, Data, Binary Features, Layer-1 Accumulator, 8 King Buckets, Backprop & Factoriser)

---

## Your 90-Minute Prep Plan
1. **Minutes 0–35:** Follow the pen-and-paper math on Slides 10, 11, and 12 once slowly so SCReLU, the Evaluation Function $\hat{y}$, and the Loss Function $L$ click completely.
2. **Minutes 35–55:** Look at Slides 10–16 in PowerPoint and practice explaining each slide out loud in **35–40 seconds** without reading sentences verbatim.
3. **Minutes 55–75:** Quiz yourself on the **TA Questions** at the bottom of each slide.
4. **Minutes 75–90:** Do one timed 4.5-minute run-through + open `.\build\chess_engine.exe` once to verify the demo launches cleanly.

---

## Slide 10 — Activation Function: Squared Clipped ReLU (SCReLU)

### First Principle
Without a **non-linear activation function**, stacking neural network layers mathematically collapses into plain linear regression (just adding up individual piece values). Chess requires **piece synergy** (e.g., two bishops together are worth more than $3 + 3$).

$$\text{SCReLU}(z) = \big(\text{clamp}(z, 0, 1)\big)^2$$

### Two Halves of the Formula (Why Each Exists)
1. **Clipped to $[0, 1]$ (Non-Linearity + Overflow Safety):**
   - Standard ReLU ($\max(0, z)$) can grow without bound.
   - Clamping at $1.0$ caps every hidden neuron so that when we convert floats to 16-bit integers (`int16`, where $1.0 \leftrightarrow 255$), the numbers stay strictly bounded and never overflow on the CPU.
2. **Squared (Pairwise Piece Synergy in One Layer):**
   - Suppose a neuron sums two weighted inputs: $z = w_1 x_1 + w_2 x_2$.
   - Squaring expands to:
     $$z^2 = w_1^2 x_1^2 + \mathbf{2 w_1 w_2 (x_1 x_2)} + w_2^2 x_2^2$$
   - Because our inputs are binary ($x_1, x_2 \in \{0, 1\}$), the cross-term $x_1 \cdot x_2 = 1$ **only when BOTH pieces are on the board at the same time** (and $0$ otherwise).
   - That acts like a **learned pairwise AND-gate** (bishop pair, pawn shield + king, rook on open file) inside a **single fast hidden layer** instead of needing slow deep layers.

### Likely TA Questions
- **Q: Why not use Sigmoid or Tanh as the hidden activation?**  
  **A:** Sigmoid/Tanh require slow exponentials (`exp`) on the CPU and suffer from vanishing gradients; SCReLU is just a clamp + multiply, runs in nanoseconds in integer math, and directly creates quadratic piece-interaction terms.
- **Q: Why not plain ReLU?**  
  **A:** Plain ReLU is piecewise linear (no cross-terms inside one layer) and unbounded (risks integer overflow when quantized to `int16`).

---

## Slide 11 — Putting It All Together: The Neural Evaluation Function ($\hat{y}$)

### First Principle (Your 20-Second Bridge Slide!)
Now that every piece of the network has been introduced (Ismail's Inputs + Layer 1 + King Buckets, and your Slide 10 SCReLU), this slide snaps the whole forward pass together into **one scalar board score $\hat{y}$**:

$$\text{Input } x \in \{0,1\}^{6144} \;\xrightarrow{W}\; z = b + \sum_{i \in S} W_{i,:} \;\xrightarrow{\text{SCReLU}}\; a = \text{clamp}([z_{\text{stm}}, z_{\text{opp}}], 0, 1)^2 \;\xrightarrow{v}\; \hat{y} = \sum_{j=1}^{1024} v_j a_j + b_{\text{out}}$$

### Two Clean Points to Say Out Loud
1. **Job 1 — Live Chess Evaluation (Inference):** The final linear layer takes a weighted sum of all $1{,}024$ activated neurons ($512$ Side-to-Move + $512$ Opponent) to output a single number $\hat{y}$, multiplied by $400$ for centipawns. **No sigmoid or loss function runs during live chess games!**
2. **Job 2 — Training (Bridge to Slide 12):** During offline training, we compare $\hat{y}$ against Stockfish's label in our Loss Function so backpropagation updates all $3.15\text{M}$ weights.

---

## Slide 12 — Loss Function: Win-Probability Sigmoid MSE & Training Schedule

### First Principle
Training minimizes a **loss function** measuring how wrong our network's prediction $\hat{y}$ is compared to Stockfish's label $t$.  
**MSE (Mean Squared Error)** is simply the average squared error over $N$ positions:
$$\text{MSE} = \frac{1}{N} \sum_{i=1}^{N} \big(\hat{y}^{(i)} - t^{(i)}\big)^2$$

### Why Win-Probability Sigmoid $\sigma(\text{cp}/400)$ Before MSE?
- **The flaw of raw centipawn MSE:** Raw MSE treats being off by 100 cp in an **equal game** ($0 \to +100$ cp) identically to being off by 100 cp in a **total blowout** ($+1500 \to +1600$ cp). Both have error $100^2 = 10{,}000$.
- **The chess reality:** Going from $0 \to +100$ cp swings win probability by **+6.2%** (decides the game!). Going from $+1500 \to +1600$ cp swings win probability by only **+0.5%** (already winning a queen up!).
- **The calculus payoff (Chain Rule):** Because we apply sigmoid $\sigma(x) = \frac{1}{1+e^{-x}}$, the gradient $\frac{\partial L}{\partial w}$ is proportional to the **slope $\sigma'$**. Sigmoid is **steep near 0 cp** (large weight updates) and **flat near $\pm 1500$ cp** (tiny updates). So the network devotes its learning capacity to close, decisive positions.

### Training Setup & Export (Just 3 Clean Facts)
- **Optimizer:** Minibatch **Adam** (adaptive gradient descent), batch size **16,384** positions per update step.
- **Learning Rate Schedule:** **Cosine annealing** from $10^{-3} \to 10^{-5}$ over **20 epochs** (~89 min on GPU) — big steps early to learn fast, tiny steps late to settle cleanly into the minimum.
- **Model Selection & Fast Export:** Evaluated every epoch on **708K unseen validation boards**; kept the lowest-validation-loss checkpoint (`best.pt`), then exported weights to 16-bit integers (`int16`) for fast CPU search with only **0.50 cp** rounding error vs `float32`.

### Likely TA Questions
- **Q: You used Sigmoid — does that make this classification?**  
  **A:** No — it is still **Supervised Regression**. Our target is a continuous expected win probability in $(0, 1)$, not a discrete class label, which is why we minimize MSE rather than cross-entropy.
- **Q: Why batch size 16,384 instead of 1 position at a time (pure SGD)?**  
  **A:** Averaging gradients across 16,384 boards smooths out noisy single-board updates and fully saturates the GPU.
- **Q: What is an epoch?**  
  **A:** One full pass over all 140.97M training boards.

---

## Slide 13 — Model Progression: Baseline → Plain NNUE → King-Bucket NNUE

### First Principle
Good ML evaluation compares progressively stronger models on the **same unseen validation set** (708K positions never seen during training):

| Stage | Model | Val Win-Prob MSE | Close-Pos MAE (`\|cp\| < 500`) | What Changed |
| :--- | :--- | :--- | :--- | :--- |
| **Baseline** | Handcrafted PSQ | N/A (heuristic) | Coarse / biased | Zero ML; fixed material + static piece-square table |
| **Iteration 1** | Plain NNUE (`768` inputs, 50M boards, 0.79 MB) | `0.007050` | `~79 cp` | First learned network; proves incremental NNUE works |
| **Main Model** | King-Bucket NNUE (`6,144` inputs, 141.7M boards, 6.0 MiB) | **`0.006355` (−9.9%)** | **`~76 cp` (−3 cp)** | Adds 8 king buckets + factoriser + 2.8× more data |

### Key Check: Overfitting
- We have **140.97M training positions** for **3.15M parameters** — roughly **45 training boards per weight**. Combined with low unseen validation MSE, this proves the network generalizes rather than memorizing boards.

### Likely TA Questions
- **Q: Why do you report MAE only on close positions (`|cp| < 500`)?**  
  **A:** Because a 200 cp error when up a queen (`+1500`) doesn't matter; `|cp| < 500` measures accuracy where games are actually decided.
- **Q: Why is there no MSE for the Handcrafted PSQ baseline?**  
  **A:** Because PSQ outputs raw heuristic scores on a different scale (not trained with sigmoid win probabilities). We compare it directly against NNUE on the very next slide via **actual chess matches** (+720 Elo)!

---

## Slide 14 — Playing Strength: Ladder Gauntlet vs Stockfish

### First Principle
Low validation loss proves the network predicts static scores well, **not** automatically that it plays strong chess. To prove real-world AI performance, we played **300 automated games** against **Stockfish** across 5 Elo strength levels (`2000` to `3200`) using `cutechess-cli` (`5s + 0.05s` per game, paired openings with colors swapped to eliminate opening/white-advantage bias).

### How to Read the Graph (Walk the TA Through It in 20 Seconds!)
1. **X-axis:** Stockfish's capped strength (`UCI_LimitStrength` Elo). **Y-axis:** Our win/draw score %.
2. **Dashed horizontal line at 50%:** Equal strength! Where our fitted logistic Elo curve crosses 50% is our engine's rating.
3. **Orange curve (Handcrafted PSQ baseline):** Crosses 50% at **≈ 2150 Elo**.
4. **Teal curve (King-Bucket NNUE):** Crosses 50% at **≈ 2870 Elo** (95% bootstrap confidence interval: `2830–2910`).
5. **The Killer Controlled Experiment:** **Exact same C++ binary and search engine** — the **only** thing we swapped was the evaluation function. Replacing handcrafted rules with our supervised neural network gained **+720 Elo**!
6. **Human-relatable sanity check:** Also **beats Lichess.org Stockfish Level 7** (the 2nd-highest of 8 levels).

### Explaining the Two Blue Dots & The Honest Caveat (If Asked!)
- **What are the 2 blue dots (Plain NNUE v1)?** At SF 2400 and 2700, Plain NNUE scored `98% / 83%` vs King-Bucket's `93% / 75%`. In a direct 160-game head-to-head match at `10s + 0.1s`, King-Bucket led `+53 −44 =63` (`≈ +20 ± 42 Elo`, not yet statistically significant).
- **Why didn't 9.9% better validation accuracy immediately crush Plain NNUE in 5-second games?**  
  Because **real-time chess strength = Evaluation Accuracy × Search Speed (nodes/sec)**. King-Bucket's table is 8× larger (`6.0 MiB` vs `0.79 MiB`) and refreshes when the king changes buckets, so it searches slightly fewer nodes per second. At ultra-fast `5s` bullet, speed partially offsets accuracy!
- **What is the 95% CI (error bars)?** Bootstrap confidence intervals showing statistical uncertainty over finite games (300 games).
- **Why the UCI_Elo caveat?** Stockfish's `UCI_Elo` is calibrated against CCRL 40/4 computer ratings, not official FIDE or Lichess human ratings — stating that upfront shows honest, rigorous evaluation.

---

## Slide 15 — Classical Adversarial Search & Desktop Application

### First Principle
The neural network only evaluates **one static board** $h(s)$ (it cannot see a 3-move checkmate on its own). To choose a move, our engine plugs the NNUE into a **classical adversarial game-tree search** (from Intro to AI):

1. **Negamax + Alpha-Beta + Iterative Deepening:**
   - **Negamax** is Minimax simplified for zero-sum games: maximizing my score is identical to minimizing my opponent's ($\text{score} = -\text{negamax}(\text{child})$).
   - **Alpha-Beta Pruning** cuts off any branch that is already guaranteed to be worse than a move found earlier — same exact answer as Minimax, dramatically fewer nodes!
   - **Iterative Deepening** searches depth 1, then 2, then 3... so it always has a valid best move when time runs out, and uses shallower searches to order moves better.
2. **Move Ordering:** Alpha-Beta prunes the most when it checks the **best moves first** (cached best moves from earlier depths, then high-value captures).
3. **Transposition Table:** A hash table storing previously searched positions so reaching the same board via different move orders never wastes work.
4. **Quiescence Search (Crucial Link to ML!):** Never stop evaluating mid-capture (the **horizon effect** — e.g., thinking you're up a queen one move before the opponent recaptures it!). Quiescence extends search through captures until the board is **quiet** — matching our quiet-only training dataset from Slide 5!
5. **Incremental Updates:** `make()/unmake()` modifies the board and NNUE accumulators in-place (just add/subtract changed pieces).

### User-Facing Software (Right Side)
- **`chess_engine.exe`:** Native Windows desktop app with drag-and-drop board, live evaluation, depth/nodes readout, move history, **3,865-line ECO opening book**, and a **Move Classifier** (Brilliant / Best / ... / Blunder from win-chance drop).
- **`basic_search.exe`:** Standard **UCI** engine so tournament tools (`cutechess-cli`, Arena, Lichess) can test any `.nnue` file cleanly.

### Likely TA Questions
- **Q: How does the ML part connect to the search part?**  
  **A:** Search explores future move trees; at every leaf node (after quiescence finishes all captures), it calls our NNUE instead of a handcrafted heuristic to return a centipawn score.
- **Q: What is the horizon effect?**  
  **A:** When fixed-depth search stops right before a forced recapture, making a bad move look artificially good. Quiescence search fixes this by playing out captures until the position is quiet.

---

## Slide 16 — Key Takeaways, Limitations & Roadmap

### How to Close Strong (30 Seconds)
1. **Recap the 3 proof points:**
   - **ML Accuracy:** −9.9% validation MSE over Plain NNUE, with only `0.50 cp` quantization error (`r = 0.999999`).
   - **Real Playing Strength:** **≈ 2870 Elo** on Stockfish's scale — **+720 Elo** over our handcrafted baseline using the exact same search — and beats **Lichess Stockfish Level 7**.
   - **Verified Engineering:** Incremental NNUE updates match full recomputation bit-for-bit.
2. **Own the Limitations Honestly (TAs love this!):**
   - Shallow single hidden layer (`512×2 → 1`).
   - Trained only on Stockfish evaluations, not real Win/Draw/Loss game outcomes (which help endgames).
   - Speed-vs-accuracy trade-off means Plain NNUE is still close to King-Bucket in ultra-fast games.
   - Single-threaded search; desktop GUI defaults to Plain NNUE (King-Bucket loads via UCI).
3. **Future Work (1 sentence):** Deeper output head (`512×2 → 16 → 32 → 1`), blending WDL game outcomes, multi-threaded search, longer matches, and a GUI network picker.
4. **End line:** *"Thank you — we're happy to take any questions or run a quick live demo in `chess_engine.exe`."*

---

## Emergency 10-Second Cheat Card (Memorize These 6 Numbers Only!)
1. **SCReLU:** $\text{clamp}(z, 0, 1)^2$ → bounded `[0, 255]` + pairwise synergy ($2w_1 w_2 x_1 x_2$).
2. **Loss & Optimizer:** Sigmoid MSE $\sigma(\text{cp}/400)$ + **Minibatch Adam** (batch 16,384, 20 epochs, cosine LR).
3. **Integer Export:** **`0.50 cp`** mean float32-vs-int16 rounding error (fast CPU inference).
4. **Accuracy Gain:** Val MSE **`0.007050 → 0.006355` (−9.9%)**, close-pos MAE **`~79 → ~76 cp`**.
5. **Strength Gain:** **`≈ 2870 Elo`** (`95% CI 2830–2910`), **`+720 Elo`** over handcrafted PSQ (`2150`), beats **Lichess SF Level 7**.
6. **Live Demo Command:** `.\build\chess_engine.exe`
