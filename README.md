# Heirs Game Agent

A competitive adversarial game-playing agent written in C++ for  **Heirs** , a custom two-player strategy board game played on a 12x12 board with 8 distinct piece types. Built for USC's CSCI-561 (Foundations of Artificial Intelligence), Spring 2026.

## Results

* **Class tournament: 19th out of 201 (top 10%)** — 77 points in the final 46-player round-robin, advanced through all 13 elimination rounds.
* **Grading: 100/100** — defeated both the random and minimax TA reference agents across all 20 evaluated games.

---

## About the Game

Heirs is a two-player strategy game where each player controls a royal household of 24 pieces across a 12x12 board. The objective is to capture the opponent's Prince. Pieces include: Baby, Prince, Princess, Pony, Guard, Tutor, Scout, and Sibling — each with distinct movement rules.

The agent operates under a strict **total time budget** (e.g., 300 seconds for the entire game), meaning time management across moves is as important as move quality.

### Piece Movement Rules

All movement is from the perspective of White (starts at the bottom). "Forward" means toward the opponent's side. Black's forward direction is reversed.

| Piece              | Count | Movement                                                                                                                           |
| ------------------ | ----- | ---------------------------------------------------------------------------------------------------------------------------------- |
| **Baby**     | 12    | Moves 1 or 2 squares straight forward. Cannot move backward. Cannot jump over pieces. Captures straight forward.                   |
| **Prince**   | 1     | Moves 1 square in any direction. Game ends immediately if captured.                                                                |
| **Princess** | 1     | Moves 1-3 squares in any direction. Cannot jump over pieces.                                                                       |
| **Pony**     | 2     | Moves exactly 1 step diagonally. Can jump over pieces.                                                                             |
| **Guard**    | 2     | Moves up to 2 squares horizontally or vertically. Cannot jump over pieces.                                                         |
| **Tutor**    | 2     | Moves up to 2 squares diagonally. Cannot jump over pieces.                                                                         |
| **Scout**    | 2     | Moves 1-3 squares forward, with an optional 1-square sideways shift. Can jump over pieces. Can capture only on the landing square. |
| **Sibling**  | 2     | Moves 1 step in any direction, but must land adjacent (including diagonally) to at least one friendly piece.                       |

**Draw conditions** (detected by the game engine, not the agent):

* No legal moves remaining for the current player
* The same board state occurs 3 times with the same player to move
* 50 consecutive moves pass without a capture or Baby move

---

## Agent Architecture

### Search

* **Principal Variation Search (PVS)** with alpha-beta pruning
* **Iterative deepening** with adaptive depth based on remaining time
* **Aspiration windows** to narrow the search window around the previous iteration's score
* **Late Move Reductions (LMR)** to reduce search depth for moves unlikely to be best

### Move Ordering

* **Killer move heuristic** : stores and prioritizes moves that caused beta cutoffs at the same depth
* **History heuristic** : scores quiet moves by their historical effectiveness
* Captures ordered first, sorted by MVV-LVA (Most Valuable Victim, Least Valuable Attacker)

### Transposition Table

* **Zobrist hashing** for fast, collision-resistant board state fingerprinting
* Stores exact scores, lower bounds, upper bounds, and best moves per position
* Avoids re-searching previously analyzed positions

### Move Generation

* Piece-specific move generators for all 8 piece types
* Handles the custom column notation (skipping `i` and `l`)
* Sibling adjacency constraint enforced at generation time

### Evaluation Function

* Material score with piece-specific weights
* Positional bonuses based on board location
* Prince safety and proximity heuristics
* Piece advancement scoring for Babies

### Time Management

* Reads remaining time from `input.txt` on every move
* Dynamically caps search depth based on time remaining
* Falls back to depth-1 search when time is critically low to avoid timeout

---

## Input Format

The agent reads `input.txt` from the current directory:

```
WHITE               ← Color to play (WHITE or BLACK)
295.3 298.1         ← Remaining time: my time, opponent time (seconds)
gytsnxpnstyg        ← Board rows 12 down to 1 (12 rows)
bbbbbbbbbbbb
............
............
............
............
............
............
............
............
BBBBBBBBBBBB
GYTSNXPNSTYG
```

**Piece notation:**

| Piece    | White | Black |
| -------- | ----- | ----- |
| Baby     | B     | b     |
| Prince   | P     | p     |
| Princess | X     | x     |
| Pony     | Y     | y     |
| Guard    | G     | g     |
| Tutor    | T     | t     |
| Scout    | S     | s     |
| Sibling  | N     | n     |

**Column notation:** `a b c d e f g h j k m n` (note: `i` and `l` are skipped)

---

## Output Format

The agent writes `output.txt` to the current directory:

```
e2 e4
```

Format: `<source_col><source_row> <dest_col><dest_row>`

---

## Building and Running

### Requirements

* g++ with C++17 support (`g++-9` or later)

### Compile

```bash
g++ -std=c++17 -O2 -o heirs heirs.cpp
```

### Run

```bash
# Create input.txt with a valid game state, then:
./heirs
# Output move will be written to output.txt
```

### Sample input.txt (opening position, White to move)

```
WHITE
300 300
gytsnxpnstyg
bbbbbbbbbbbb
............
............
............
............
............
............
............
............
BBBBBBBBBBBB
GYTSNXPNSTYG
```

---

## Notes

* The agent is designed to be called repeatedly by a game engine throughout a match. Each call reads the current board state and remaining time, writes one move, and exits.
* No external libraries are used beyond the C++ standard library.
* Multi-threading is intentionally avoided as CPU time is measured cumulatively across threads.
