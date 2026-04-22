#include <bits/stdc++.h>
using namespace std;

// ============================================================
// SECTION 1: Constants, Data Structures, Zobrist Hashing
// ============================================================

static const int N = 12;                    // board size
static const int INF = 1000000000;
static const string COLS = "abcdefghjkmn";  // note: 'i' and 'l' skipped

// ---------- Utility: bounds check, piece queries ----------

static inline bool in_bounds(int r, int c) {
    return (unsigned)r < N && (unsigned)c < N;  // unsigned trick: negative becomes huge
}

static inline bool is_white(char p) { return p >= 'A' && p <= 'Z'; }
static inline bool is_black(char p) { return p >= 'a' && p <= 'z'; }
static inline bool empty_sq(char p) { return p == '.'; }

static inline bool my_piece(char p, bool white) {
    return white ? is_white(p) : is_black(p);
}
static inline bool opp_piece(char p, bool white) {
    return white ? is_black(p) : is_white(p);
}

// "forward" direction: white moves up (row decreasing), black moves down
static inline int forward_dir(bool white) { return white ? -1 : 1; }

// ---------- Piece-to-index mapping for Zobrist ----------
// We need a unique index 0..15 for each piece character so we can
// look up its Zobrist key. Empty squares don't need one.

static int piece_index[128];  // ASCII -> 0..15

static void init_piece_index() {
    memset(piece_index, 0, sizeof(piece_index));
    // White pieces get indices 0-7, black pieces 8-15
    const char whites[] = "BPXYGTSN";
    const char blacks[] = "bpxygtsn";
    for (int i = 0; i < 8; i++) {
        piece_index[(int)whites[i]] = i;
        piece_index[(int)blacks[i]] = i + 8;
    }
}

// ---------- Zobrist hashing ----------
// Random 64-bit numbers for each (piece, square) combination,
// plus one for "side to move". XOR them together to get a board hash.

static uint64_t zobrist_piece[16][N][N];  // [piece_index][row][col]
static uint64_t zobrist_side;             // XOR'd when it's black's turn

static mt19937_64 rng_zobrist(0xDEADBEEF42ULL);  // fixed seed for reproducibility

static void init_zobrist() {
    for (int p = 0; p < 16; p++)
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++)
                zobrist_piece[p][r][c] = rng_zobrist();
    zobrist_side = rng_zobrist();
}

// ---------- Move representation ----------

struct Move {
    int8_t sr, sc, dr, dc;   // source row/col, dest row/col
    char moved;               // piece that moved
    char captured;            // piece on destination (or '.')
    int base_hint;            // stable base priority set once in add_move()
    int order_score;          // mutable sort key, recomputed each time we reorder

    Move() : sr(0), sc(0), dr(0), dc(0), moved('.'), captured('.'), base_hint(0), order_score(0) {}
    Move(int sr_, int sc_, int dr_, int dc_, char m, char c, int h)
        : sr(sr_), sc(sc_), dr(dr_), dc(dc_), moved(m), captured(c), base_hint(h), order_score(h) {}
};

// ---------- Undo structure ----------
// Everything we need to perfectly reverse a make_move call.

struct Undo {
    int8_t sr, sc, dr, dc;
    char moved, captured;
    int oldWpr, oldWpc;       // white prince position before move
    int oldBpr, oldBpc;       // black prince position before move
    uint64_t oldHash;         // board hash before move
};

// ---------- Game state ----------
// Single mutable state that we modify in-place during search.

struct GameState {
    char board[N][N];
    bool whiteToMove = true;
    double myTime = 0.0;
    double oppTime = 0.0;

    // Track prince positions for fast lookup (avoid scanning board)
    int wpr = -1, wpc = -1;  // white prince row, col (-1 = captured)
    int bpr = -1, bpc = -1;  // black prince row, col

    uint64_t hash = 0;       // current Zobrist hash of the position

    // Repetition history: count how many times each hash has occurred
    // during the current game (persisted via playdata.txt)
    unordered_map<uint64_t, int> rep_history;
};

// Compute full Zobrist hash from scratch (used once at startup)
static uint64_t compute_hash(const GameState& st) {
    uint64_t h = 0;
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            char p = st.board[r][c];
            if (!empty_sq(p))
                h ^= zobrist_piece[piece_index[(int)p]][r][c];
        }
    if (!st.whiteToMove) h ^= zobrist_side;
    return h;
}

// ---------- Transposition table ----------
// Fixed-size hash table. Each entry stores the best result from a
// previous search of the same position, letting us skip or narrow
// the alpha-beta window.

enum TTFlag : uint8_t { TT_EXACT, TT_ALPHA, TT_BETA };

struct TTEntry {
    uint64_t key = 0;    // full Zobrist hash (for collision detection)
    int score = 0;
    int depth = -1;      // depth of search that produced this entry
    TTFlag flag = TT_EXACT;
    Move best_move;      // best move found (for move ordering)
};

static const int TT_SIZE = 1 << 20;  // ~1M entries, ~64MB
static TTEntry tt_table[TT_SIZE];

static inline TTEntry* tt_probe(uint64_t key) {
    return &tt_table[key & (TT_SIZE - 1)];
}

static inline void tt_store(uint64_t key, int score, int depth, TTFlag flag, const Move& mv) {
    TTEntry* e = tt_probe(key);
    // Always-replace scheme (simple, works well in practice)
    if (depth >= e->depth || e->key != key) {
        e->key = key;
        e->score = score;
        e->depth = depth;
        e->flag = flag;
        e->best_move = mv;
    }
}

// ---------- Column/row output helpers ----------

static inline char idx_to_col(int c) { return COLS[c]; }

static inline string move_to_output(const Move& m) {
    string s;
    s += idx_to_col(m.sc);
    s += to_string(12 - m.sr);  // row 0 in array = rank 12 on board
    s += ' ';
    s += idx_to_col(m.dc);
    s += to_string(12 - m.dr);
    return s;
}

// ---------- Initialization ----------

static void init_all() {
    init_piece_index();
    init_zobrist();
    memset(tt_table, 0, sizeof(tt_table));
}

// ============================================================
// SECTION 2: Move Generation
// ============================================================

// --- Shared direction arrays ---
static const int KING_DIRS[8][2] = {
    {-1,-1},{-1,0},{-1,1},{0,-1},{0,1},{1,-1},{1,0},{1,1}
};
static const int DIAG_DIRS[4][2] = {
    {-1,-1},{-1,1},{1,-1},{1,1}
};
static const int ORTHO_DIRS[4][2] = {
    {-1,0},{1,0},{0,-1},{0,1}
};

// --- Piece values for move ordering ---
// Higher value = we want to search captures of this piece first.
// These are rough estimates; the eval function uses its own values.
static inline int piece_value_mvv(char p) {
    switch (tolower(p)) {
        case 'p': return 20000;  // prince capture = instant win
        case 'x': return 1800;
        case 's': return 900;
        case 'g': return 700;
        case 't': return 700;
        case 'n': return 560;
        case 'y': return 420;
        case 'b': return 160;
        default:  return 0;
    }
}

// --- Build a move and assign an ordering score ---
// MVV-LVA: Most Valuable Victim - Least Valuable Attacker
// Captures of expensive pieces by cheap pieces get searched first.
static inline void add_move(vector<Move>& moves, const GameState& st,
                            int sr, int sc, int dr, int dc) {
    char moved = st.board[sr][sc];
    char captured = st.board[dr][dc];
    int hint = 0;

    if (!empty_sq(captured)) {
        // MVV-LVA: prioritize capturing high-value pieces with low-value attackers
        hint = 10 * piece_value_mvv(captured) - piece_value_mvv(moved) + 100000;
        // Prince capture is an instant win, search it first always
        if (tolower(captured) == 'p') hint += 50000000;
    }

    // Development bonus: moving a major piece off the back rank
    // gets a hint boost so the search tries it early
    bool white = is_white(moved);
    int home_rank = white ? 11 : 0;
    //if (sr == home_rank && dr != home_rank && tolower(moved) != 'b') {
    //    hint += 1200;  // developing a major piece
    //}
    char piece = (char)tolower(moved);
    if (sr == home_rank && dr != home_rank &&
        (piece == 'x' || piece == 'g' || piece == 't' ||
         piece == 'y' || piece == 'n' || piece == 's')) {
        hint += 1200;
    }

    // Forward advancement bonus for non-captures
    if (empty_sq(captured)) {
        int advance = white ? (sr - dr) : (dr - sr);
        if (advance > 0) hint += 50 * advance;
    }

    moves.emplace_back(sr, sc, dr, dc, moved, captured, hint);
}

// --- Slider helper ---
// Used by Princess (all 8 dirs, max 3), Guard (ortho, max 2), Tutor (diag, max 2).
// Slides along a direction, stops at board edge, own piece, or after capturing.
static void gen_slider(vector<Move>& moves, const GameState& st,
                       int r, int c, bool white,
                       const int dirs[][2], int dirCount, int maxSteps) {
    for (int i = 0; i < dirCount; i++) {
        for (int step = 1; step <= maxSteps; step++) {
            int nr = r + dirs[i][0] * step;
            int nc = c + dirs[i][1] * step;
            if (!in_bounds(nr, nc)) break;
            char dest = st.board[nr][nc];
            if (my_piece(dest, white)) break;       // blocked by own piece
            add_move(moves, st, r, c, nr, nc);
            if (!empty_sq(dest)) break;              // captured enemy, can't go further
        }
    }
}

// --- Check if a sibling destination has at least one friendly neighbor ---
// We exclude the source square (sr,sc) because the sibling is leaving it.
static bool has_friendly_neighbor(const GameState& st, int nr, int nc,
                                  bool white, int sr, int sc) {
    for (auto& d : KING_DIRS) {
        int rr = nr + d[0], cc = nc + d[1];
        if (!in_bounds(rr, cc)) continue;
        if (rr == sr && cc == sc) continue;   // sibling is leaving this square
        if (my_piece(st.board[rr][cc], white)) return true;
    }
    return false;
}

// --- Per-piece move generators ---
// Each function handles one piece type's movement rules.

static void gen_baby(vector<Move>& moves, const GameState& st,
                     int r, int c, bool white) {
    // RULE: Baby moves 1 or 2 squares straight forward.
    //       Cannot jump over pieces. Captures straight forward (not diagonal).
    int fd = forward_dir(white);

    // 1 square forward
    int nr = r + fd;
    if (in_bounds(nr, c)) {
        char dest = st.board[nr][c];
        if (!my_piece(dest, white))  // can move to empty or capture enemy
            add_move(moves, st, r, c, nr, c);

        // 2 squares forward (only if 1-square path was clear)
        if (empty_sq(dest)) {  // can't jump: first square must be empty
            int nr2 = r + fd * 2;
            if (in_bounds(nr2, c)) {
                char dest2 = st.board[nr2][c];
                if (!my_piece(dest2, white))
                    add_move(moves, st, r, c, nr2, c);
            }
        }
    }
}

static void gen_prince(vector<Move>& moves, const GameState& st,
                       int r, int c, bool white) {
    // RULE: Prince moves 1 square in any direction (like a chess king).
    for (auto& d : KING_DIRS) {
        int nr = r + d[0], nc = c + d[1];
        if (in_bounds(nr, nc) && !my_piece(st.board[nr][nc], white))
            add_move(moves, st, r, c, nr, nc);
    }
}

static void gen_princess(vector<Move>& moves, const GameState& st,
                         int r, int c, bool white) {
    // RULE: Princess moves 1-3 squares in any direction. Cannot jump.
    gen_slider(moves, st, r, c, white, KING_DIRS, 8, 3);
}

static void gen_pony(vector<Move>& moves, const GameState& st,
                     int r, int c, bool white) {
    // RULE: Pony moves exactly 1 square diagonally.
    for (auto& d : DIAG_DIRS) {
        int nr = r + d[0], nc = c + d[1];
        if (in_bounds(nr, nc) && !my_piece(st.board[nr][nc], white))
            add_move(moves, st, r, c, nr, nc);
    }
}

static void gen_guard(vector<Move>& moves, const GameState& st,
                      int r, int c, bool white) {
    // RULE: Guard moves 1-2 squares horizontally or vertically. Cannot jump.
    gen_slider(moves, st, r, c, white, ORTHO_DIRS, 4, 2);
}

static void gen_tutor(vector<Move>& moves, const GameState& st,
                      int r, int c, bool white) {
    // RULE: Tutor moves 1-2 squares diagonally. Cannot jump.
    gen_slider(moves, st, r, c, white, DIAG_DIRS, 4, 2);
}

static void gen_scout(vector<Move>& moves, const GameState& st,
                      int r, int c, bool white) {
    // RULE: Scout moves 1-3 squares forward, may shift 1 sideways.
    //       CAN jump over pieces. Captures only on landing square.
    int fd = forward_dir(white);

    for (int dist = 1; dist <= 3; dist++) {
        int nr = r + fd * dist;
        if (!in_bounds(nr, c)) continue;

        // Straight forward (no sideways shift)
        if (!my_piece(st.board[nr][c], white))
            add_move(moves, st, r, c, nr, c);

        // With sideways shift of 1 (left and right)
        for (int side : {-1, 1}) {
            int nc = c + side;
            if (!in_bounds(nr, nc)) continue;
            if (!my_piece(st.board[nr][nc], white))
                add_move(moves, st, r, c, nr, nc);
        }
    }
}

static void gen_sibling(vector<Move>& moves, const GameState& st,
                        int r, int c, bool white) {
    // RULE: Sibling moves 1 square any direction, but destination must
    //       be adjacent to at least one other friendly piece.
    for (auto& d : KING_DIRS) {
        int nr = r + d[0], nc = c + d[1];
        if (!in_bounds(nr, nc)) continue;
        if (my_piece(st.board[nr][nc], white)) continue;  // can't land on own piece

        // Check adjacency constraint: after the sibling moves,
        // does (nr,nc) have at least one friendly neighbor?
        // Exclude (r,c) because the sibling is leaving that square.
        if (!has_friendly_neighbor(st, nr, nc, white, r, c)) continue;

        add_move(moves, st, r, c, nr, nc);
    }
}

// --- Dispatch: generate moves for one piece based on its type ---
static void generate_piece_moves(const GameState& st, int r, int c,
                                 vector<Move>& moves) {
    char p = st.board[r][c];
    if (empty_sq(p)) return;
    bool white = is_white(p);

    switch (tolower(p)) {
        case 'b': gen_baby(moves, st, r, c, white);     break;
        case 'p': gen_prince(moves, st, r, c, white);   break;
        case 'x': gen_princess(moves, st, r, c, white); break;
        case 'y': gen_pony(moves, st, r, c, white);     break;
        case 'g': gen_guard(moves, st, r, c, white);    break;
        case 't': gen_tutor(moves, st, r, c, white);    break;
        case 's': gen_scout(moves, st, r, c, white);    break;
        case 'n': gen_sibling(moves, st, r, c, white);  break;
    }
}

// --- Generate all legal moves for the side to move ---
// No sort here — order_moves() handles ordering at search nodes,
// quiescence sorts captures separately. Avoids double-sort overhead.
static vector<Move> generate_moves(const GameState& st) {
    vector<Move> moves;
    moves.reserve(200);
    bool white = st.whiteToMove;

    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
            if (my_piece(st.board[r][c], white))
                generate_piece_moves(st, r, c, moves);

    return moves;
}

// ============================================================
// SECTION 3: Make / Unmake Move (with Zobrist updates)
// ============================================================
//
// make_move modifies the board in-place and returns an Undo struct
// that lets unmake_move perfectly reverse everything. The Zobrist
// hash is updated incrementally:
//   1. XOR out the moved piece from its source square
//   2. XOR out any captured piece from the destination
//   3. XOR in the moved piece at the destination
//   4. Flip the side-to-move bit
// This keeps st.hash always in sync without recomputing from scratch.

static Undo make_move(GameState& st, const Move& m) {
    // Save everything we need to undo
    Undo u;
    u.sr = m.sr;  u.sc = m.sc;
    u.dr = m.dr;  u.dc = m.dc;
    u.moved = st.board[m.sr][m.sc];
    u.captured = st.board[m.dr][m.dc];
    u.oldWpr = st.wpr;  u.oldWpc = st.wpc;
    u.oldBpr = st.bpr;  u.oldBpc = st.bpc;
    u.oldHash = st.hash;

    char moved = u.moved;
    char captured = u.captured;

    // --- Update Zobrist hash ---

    // Remove moved piece from source
    st.hash ^= zobrist_piece[piece_index[(int)moved]][m.sr][m.sc];

    // Remove captured piece from destination (if any)
    if (!empty_sq(captured))
        st.hash ^= zobrist_piece[piece_index[(int)captured]][m.dr][m.dc];

    // Place moved piece at destination
    st.hash ^= zobrist_piece[piece_index[(int)moved]][m.dr][m.dc];

    // Flip side to move
    st.hash ^= zobrist_side;

    // --- Update board ---
    st.board[m.dr][m.dc] = moved;
    st.board[m.sr][m.sc] = '.';

    // --- Update prince positions ---
    if (captured == 'P')      { st.wpr = -1; st.wpc = -1; }
    else if (captured == 'p') { st.bpr = -1; st.bpc = -1; }

    if (moved == 'P')      { st.wpr = m.dr; st.wpc = m.dc; }
    else if (moved == 'p') { st.bpr = m.dr; st.bpc = m.dc; }

    // --- Flip turn ---
    st.whiteToMove = !st.whiteToMove;

    return u;
}

static void unmake_move(GameState& st, const Undo& u) {
    // Restore board squares
    st.board[u.sr][u.sc] = u.moved;
    st.board[u.dr][u.dc] = u.captured;

    // Restore prince positions
    st.wpr = u.oldWpr;  st.wpc = u.oldWpc;
    st.bpr = u.oldBpr;  st.bpc = u.oldBpc;

    // Restore hash (just use the saved copy — faster than re-XORing)
    st.hash = u.oldHash;

    // Restore turn
    st.whiteToMove = !st.whiteToMove;
}

// ============================================================
// SECTION 4: Evaluation Function
// ============================================================
//
// Core idea: a piece's value depends on how ACTIVE it is, not just
// what row it's on. We measure activity through MOBILITY — how many
// squares can this piece reach? A Princess stuck behind babies with
// 2 reachable squares is nearly worthless. One in the center with
// 15 reachable squares is dominant.
//
// Components:
//   1. Material (base piece values)
//   2. Mobility (reachable squares per piece)
//   3. Prince safety (bodyguards, threats)
//   4. Baby structure (moderate advancement, don't block own pieces)

// --- Base material values ---
static inline int piece_value(char p) {
    switch (tolower(p)) {
        case 'x': return 1800;   // princess
        case 's': return 900;    // scout
        case 'g': return 700;    // guard
        case 't': return 700;    // tutor
        case 'n': return 560;    // sibling
        case 'y': return 420;    // pony
        case 'b': return 160;    // baby
        case 'p': return 200000; // prince
        default:  return 0;
    }
}

static inline int center_bonus(int r, int c) {
    int dr = min(abs(r - 5), abs(r - 6));
    int dc = min(abs(c - 5), abs(c - 6));
    return max(0, 18 - 3 * (dr + dc));
}

// --- Fast mobility counters ---
// Count reachable squares without creating Move objects.
// These are much cheaper than full move generation.

static int mobility_slider(const GameState& st, int r, int c, bool white,
                           const int dirs[][2], int dirCount, int maxSteps) {
    int count = 0;
    for (int i = 0; i < dirCount; i++) {
        for (int step = 1; step <= maxSteps; step++) {
            int nr = r + dirs[i][0] * step;
            int nc = c + dirs[i][1] * step;
            if (!in_bounds(nr, nc)) break;
            char dest = st.board[nr][nc];
            if (my_piece(dest, white)) break;
            count++;
            if (!empty_sq(dest)) break;  // can capture but not go further
        }
    }
    return count;
}

static int mobility_piece(const GameState& st, int r, int c, bool white, char q) {
    switch (q) {
        case 'x': return mobility_slider(st, r, c, white, KING_DIRS, 8, 3);
        case 'g': return mobility_slider(st, r, c, white, ORTHO_DIRS, 4, 2);
        case 't': return mobility_slider(st, r, c, white, DIAG_DIRS, 4, 2);
        case 'y': {
            int cnt = 0;
            for (auto& d : DIAG_DIRS) {
                int nr = r + d[0], nc = c + d[1];
                if (in_bounds(nr, nc) && !my_piece(st.board[nr][nc], white)) cnt++;
            }
            return cnt;
        }
        case 's': {
            // Scout: forward 1-3 with optional ±1 sideways, can jump
            int cnt = 0;
            int fd = forward_dir(white);
            for (int dist = 1; dist <= 3; dist++) {
                int nr = r + fd * dist;
                if (!in_bounds(nr, c)) continue;
                if (!my_piece(st.board[nr][c], white)) cnt++;
                for (int side : {-1, 1}) {
                    int nc = c + side;
                    if (in_bounds(nr, nc) && !my_piece(st.board[nr][nc], white)) cnt++;
                }
            }
            return cnt;
        }
        case 'p': {
            int cnt = 0;
            for (auto& d : KING_DIRS) {
                int nr = r + d[0], nc = c + d[1];
                if (in_bounds(nr, nc) && !my_piece(st.board[nr][nc], white)) cnt++;
            }
            return cnt;
        }
        case 'n': {
            int cnt = 0;
            for (auto& d : KING_DIRS) {
                int nr = r + d[0], nc = c + d[1];
                if (!in_bounds(nr, nc)) continue;
                if (my_piece(st.board[nr][nc], white)) continue;
                if (has_friendly_neighbor(st, nr, nc, white, r, c)) cnt++;
            }
            return cnt;
        }
        case 'b': {
            int cnt = 0;
            int fd = forward_dir(white);
            int nr = r + fd;
            if (in_bounds(nr, c) && !my_piece(st.board[nr][c], white)) {
                cnt++;
                int nr2 = r + fd * 2;
                if (empty_sq(st.board[nr][c]) && in_bounds(nr2, c) &&
                    !my_piece(st.board[nr2][c], white))
                    cnt++;
            }
            return cnt;
        }
        default: return 0;
    }
}

// --- Count friendly pieces adjacent to (r,c) ---
static int count_adjacent_friendly(const GameState& st, int r, int c, bool white) {
    int cnt = 0;
    for (auto& d : KING_DIRS) {
        int nr = r + d[0], nc = c + d[1];
        if (in_bounds(nr, nc) && my_piece(st.board[nr][nc], white))
            cnt++;
    }
    return cnt;
}

// --- Count enemy pieces within radius ---
static int count_nearby_enemies(const GameState& st, int r, int c, bool white, int radius) {
    int cnt = 0;
    for (int dr = -radius; dr <= radius; dr++)
        for (int dc = -radius; dc <= radius; dc++) {
            if (dr == 0 && dc == 0) continue;
            int nr = r + dr, nc = c + dc;
            if (in_bounds(nr, nc) && opp_piece(st.board[nr][nc], white))
                cnt++;
        }
    return cnt;
}

// --- Main evaluation ---
static int evaluate(const GameState& st) {
    bool wAlive = (st.wpr != -1);
    bool bAlive = (st.bpr != -1);

    if (!wAlive && !bAlive) return 0;
    if (!wAlive) return st.whiteToMove ? -(INF / 2) : (INF / 2);
    if (!bAlive) return st.whiteToMove ? (INF / 2) : -(INF / 2);

    int score = 0;  // positive = good for white

    for (int r = 0; r < N; r++) {
        for (int c = 0; c < N; c++) {
            char p = st.board[r][c];
            if (empty_sq(p)) continue;

            bool white_piece = is_white(p);
            int sign = white_piece ? 1 : -1;
            char q = (char)tolower(p);

            // Base material
            int contrib = piece_value(p);

            // --- Mobility: the heart of the new eval ---
            // More reachable squares = more active = more valuable.
            // Mobility weights vary by piece type.
            int mob = mobility_piece(st, r, c, white_piece, q);

            switch (q) {
                case 'b': {
                    // Baby: moderate advancement bonus, penalize stuck babies
                    int advance = white_piece ? (11 - r) : r;
                    contrib += 6 * advance;  // reduced from 12 — don't over-rush

                    // Bonus for useful advancement (in attacking half)
                    if ((white_piece && r <= 5) || (!white_piece && r >= 6))
                        contrib += 12;

                    // Penalty for stuck babies (reached far end, 0 mobility)
                    if (mob == 0 && advance >= 2) contrib -= 40;

                    // Small mobility bonus — babies that can move are better
                    contrib += 8 * mob;
                    break;
                }
                case 'x': {
                    // Princess: mobility is CRITICAL. A blocked princess is wasted.
                    // Max mobility ~24 (8 dirs × 3 steps). Typical good: 10-15.
                    contrib += 18 * mob;  // strong mobility weight
                    contrib += center_bonus(r, c);
                    break;
                }
                case 's': {
                    // Scout: jumps so usually high mobility. Reward forward position.
                    contrib += 12 * mob;
                    int advance = white_piece ? (11 - r) : r;
                    contrib += 5 * advance;
                    break;
                }
                case 'g': {
                    // Guard: ortho slider, max mobility ~8
                    contrib += 18 * mob;
                    contrib += center_bonus(r, c) / 2;
                    break;
                }
                case 't': {
                    // Tutor: diagonal slider, max mobility ~8
                    contrib += 18 * mob;
                    contrib += center_bonus(r, c) / 2;
                    break;
                }
                case 'n': {
                    // Sibling: mobility depends on having friends nearby
                    int friends = count_adjacent_friendly(st, r, c, white_piece);
                    contrib += 15 * friends;
                    contrib += 14 * mob;
                    break;
                }
                case 'y': {
                    // Pony: max 4 moves, reward each one
                    contrib += 20 * mob;
                    contrib += center_bonus(r, c) / 3;
                    break;
                }
                case 'p': {
                    // Prince: mobility matters for escape routes
                    contrib += 10 * mob;
                    break;
                }
            }

            // Proximity to enemy prince: major pieces close to enemy prince
            if (q != 'p' && q != 'b') {
                int epr = white_piece ? st.bpr : st.wpr;
                int epc = white_piece ? st.bpc : st.wpc;
                if (epr != -1) {
                    int dist = abs(r - epr) + abs(c - epc);
                    if (dist <= 5)
                        contrib += 35 - 5 * dist;
                }
            }

            score += sign * contrib;
        }
    }

    // --- Prince safety ---
    // White prince
    {
        int friends = count_adjacent_friendly(st, st.wpr, st.wpc, true);
        int threats = count_nearby_enemies(st, st.wpr, st.wpc, true, 2);
        score += 45 * friends;
        score -= 30 * threats;
        if (st.wpr == 0 || st.wpr == 11) score -= 15;
        if (st.wpc == 0 || st.wpc == 11) score -= 15;
    }
    // Black prince
    {
        int friends = count_adjacent_friendly(st, st.bpr, st.bpc, false);
        int threats = count_nearby_enemies(st, st.bpr, st.bpc, false, 2);
        score -= 45 * friends;
        score += 30 * threats;
        if (st.bpr == 0 || st.bpr == 11) score += 15;
        if (st.bpc == 0 || st.bpc == 11) score += 15;
    }

    return st.whiteToMove ? score : -score;
}

// ============================================================
// SECTION 5: Search Engine (PVS + History + Cycle Detection)
// ============================================================
//
// Key improvements from CPW (chessprogramming.org):
//   - PVS: search first move full window, rest with null window
//   - In-search cycle detection via hash stack (not just game history)
//   - History heuristic: global move ordering that learns across the tree
//   - Aspiration windows: narrow window around previous score
//   - LMR: late move reductions for unpromising quiet moves

// ---------- Timer ----------
struct Timer {
    chrono::steady_clock::time_point start;
    double budget;
    explicit Timer(double b) : start(chrono::steady_clock::now()), budget(b) {}
    bool out() const {
        return chrono::duration<double>(chrono::steady_clock::now() - start).count() >= budget;
    }
};

// ---------- Search stack: in-tree cycle detection ----------
// Tracks every hash along the current search path. If we see the
// same hash again, it's a cycle within the search tree (repetition).
static const int MAX_PLY = 64;
static uint64_t search_stack[MAX_PLY];

static bool is_cycle(uint64_t hash, int ply) {
    // Walk backward through the search path checking same-side positions
    // (step by 2 because positions alternate between sides)
    for (int i = ply - 2; i >= 0; i -= 2) {
        if (search_stack[i] == hash) return true;
    }
    return false;
}

// ---------- Killer moves ----------
static Move killers[MAX_PLY][2];

static void store_killer(const Move& m, int ply) {
    if (ply >= MAX_PLY || !empty_sq(m.captured)) return;
    if (killers[ply][0].sr != m.sr || killers[ply][0].sc != m.sc ||
        killers[ply][0].dr != m.dr || killers[ply][0].dc != m.dc) {
        killers[ply][1] = killers[ply][0];
        killers[ply][0] = m;
    }
}

static bool is_killer(const Move& m, int ply) {
    if (ply >= MAX_PLY) return false;
    for (int i = 0; i < 2; i++)
        if (killers[ply][i].sr == m.sr && killers[ply][i].sc == m.sc &&
            killers[ply][i].dr == m.dr && killers[ply][i].dc == m.dc)
            return true;
    return false;
}

// ---------- History heuristic ----------
// Global table: history[side][from_sq][to_sq] counts how often a move
// caused a beta cutoff. Used to order quiet moves across the entire tree.
static int history[2][N * N][N * N];

static inline int sq_idx(int r, int c) { return r * N + c; }

static void update_history(const Move& m, bool white, int depth) {
    history[white ? 0 : 1][sq_idx(m.sr, m.sc)][sq_idx(m.dr, m.dc)] += depth * depth;
    // Cap to prevent overflow
    if (history[white ? 0 : 1][sq_idx(m.sr, m.sc)][sq_idx(m.dr, m.dc)] > 1000000)
        history[white ? 0 : 1][sq_idx(m.sr, m.sc)][sq_idx(m.dr, m.dc)] = 1000000;
}

// ---------- Move ordering ----------
static void order_moves(vector<Move>& moves, const Move* tt_move, int ply, bool white) {
    for (auto& m : moves) {
        // Start fresh from the stable base score every time
        int score = m.base_hint;

        // TT move: highest priority
        if (tt_move && m.sr == tt_move->sr && m.sc == tt_move->sc &&
            m.dr == tt_move->dr && m.dc == tt_move->dc) {
            score += 100000000;
        }

        // Killers: below captures, above quiet
        if (empty_sq(m.captured) && is_killer(m, ply))
            score += 90000;

        // History heuristic: for quiet moves, add history score
        if (empty_sq(m.captured))
            score += history[white ? 0 : 1][sq_idx(m.sr, m.sc)][sq_idx(m.dr, m.dc)] / 100;

        m.order_score = score;
    }
    sort(moves.begin(), moves.end(), [](const Move& a, const Move& b) {
        return a.order_score > b.order_score;
    });
}

// ---------- Quiescence search ----------
static int quiescence(GameState& st, int alpha, int beta,
                      const Timer& timer, int qdepth) {
    int stand = evaluate(st);
    if (stand >= beta) return beta;
    if (stand > alpha) alpha = stand;
    if (qdepth <= 0 || timer.out()) return alpha;

    auto moves = generate_moves(st);

    // Sort captures to the front by MVV-LVA (base_hint already has this).
    // Cheaper than full order_moves — no TT/killer/history needed here.
    sort(moves.begin(), moves.end(), [](const Move& a, const Move& b) {
        return a.base_hint > b.base_hint;
    });

    for (const auto& mv : moves) {
        if (empty_sq(mv.captured)) continue;
        Undo u = make_move(st, mv);
        int score = -quiescence(st, -beta, -alpha, timer, qdepth - 1);
        unmake_move(st, u);
        if (score >= beta) return beta;
        if (score > alpha) alpha = score;
        if (timer.out()) break;
    }
    return alpha;
}

// ---------- PVS Negamax ----------
// Principal Variation Search: search first move with full window,
// then use null window for the rest. Re-search if null window fails high.

static int negamax(GameState& st, int depth, int alpha, int beta,
                   const Timer& timer, int ply) {
    if (timer.out()) return evaluate(st);

    // --- Terminal checks ---
    bool myAlive = st.whiteToMove ? (st.wpr != -1) : (st.bpr != -1);
    bool oppAlive = st.whiteToMove ? (st.bpr != -1) : (st.wpr != -1);
    if (!myAlive) return -(INF / 2) + ply;
    if (!oppAlive) return (INF / 2) - ply;

    // --- In-search cycle detection ---
    // If this position appeared earlier in the current search path,
    // it's a repetition cycle. Return draw-ish score.
    if (ply > 0 && is_cycle(st.hash, ply)) {
        return -5000;
    }

    // --- Game history repetition check ---
    if (ply > 0) {
        auto it = st.rep_history.find(st.hash);
        if (it != st.rep_history.end() && it->second >= 2)
            return -10000;  // would be 3-fold
        else if (it != st.rep_history.end() && it->second >= 1)
            return -3000;   // heading toward 3-fold
    }

    // --- Leaf: quiescence ---
    if (depth <= 0) return quiescence(st, alpha, beta, timer, 5);

    // --- TT probe ---
    TTEntry* tte = tt_probe(st.hash);
    Move* tt_move = nullptr;

    if (tte->key == st.hash && tte->depth >= depth) {
        if (tte->flag == TT_EXACT) return tte->score;
        if (tte->flag == TT_ALPHA && tte->score <= alpha) return alpha;
        if (tte->flag == TT_BETA  && tte->score >= beta)  return beta;
    }
    if (tte->key == st.hash) tt_move = &tte->best_move;

    // --- Generate and order moves ---
    auto moves = generate_moves(st);
    if (moves.empty()) return 0;

    order_moves(moves, tt_move, ply, st.whiteToMove);

    // --- PVS search ---
    int best_score = -INF;
    Move best_move = moves[0];
    TTFlag flag = TT_ALPHA;

    // Record hash on search stack for cycle detection
    if (ply < MAX_PLY) search_stack[ply] = st.hash;

    for (int i = 0; i < (int)moves.size(); i++) {
        const Move& mv = moves[i];
        Undo u = make_move(st, mv);
        int score;

        if (i == 0) {
            // First move (expected best): search with full window
            score = -negamax(st, depth - 1, -beta, -alpha, timer, ply + 1);
        } else {
            // LMR: reduce depth for late quiet moves that aren't tactically important.
            // Don't reduce captures, killers, or moves landing adjacent to enemy prince.
            int epr = st.whiteToMove ? st.bpr : st.wpr;  // enemy prince
            int epc = st.whiteToMove ? st.bpc : st.wpc;
            bool threatens_prince = (epr != -1 &&
                abs(mv.dr - epr) <= 1 && abs(mv.dc - epc) <= 1);

            bool do_lmr = (i >= 4 && depth >= 3 &&
                          empty_sq(mv.captured) && !is_killer(mv, ply) &&
                          !threatens_prince);
            int reduction = do_lmr ? 1 : 0;

            // Null window search (PVS scout)
            score = -negamax(st, depth - 1 - reduction, -(alpha + 1), -alpha, timer, ply + 1);

            // If it beat alpha, re-search with full window
            if (score > alpha && score < beta)
                score = -negamax(st, depth - 1, -beta, -alpha, timer, ply + 1);
        }

        unmake_move(st, u);
        if (timer.out()) break;

        if (score > best_score) {
            best_score = score;
            best_move = mv;
        }
        if (score > alpha) {
            alpha = score;
            flag = TT_EXACT;
        }
        if (alpha >= beta) {
            store_killer(mv, ply);
            if (empty_sq(mv.captured))
                update_history(mv, st.whiteToMove, depth);
            flag = TT_BETA;
            break;
        }
    }

    if (!timer.out())
        tt_store(st.hash, best_score, depth, flag, best_move);

    return best_score;
}

// ---------- Iterative deepening with aspiration windows ----------
static Move iterative_deepening(GameState& st, double budget) {
    auto rootMoves = generate_moves(st);
    if (rootMoves.empty()) return Move();
    if (rootMoves.size() == 1) return rootMoves[0];

    Timer timer(budget);
    memset(killers, 0, sizeof(killers));
    memset(history, 0, sizeof(history));

    Move best_move = rootMoves[0];
    int best_score = -INF;

    // Depth-0 fallback with anti-repetition
    for (auto& mv : rootMoves) {
        Undo u = make_move(st, mv);
        int score = -evaluate(st);
        auto it = st.rep_history.find(st.hash);
        if (it != st.rep_history.end() && it->second >= 1) score -= 5000;
        unmake_move(st, u);

        if (tolower(mv.captured) == 'p') score += 50000000;

        if (score > best_score) {
            best_score = score;
            best_move = mv;
        }
    }

    int prev_score = best_score;

    for (int depth = 1; depth <= 30; depth++) {
        if (timer.out()) break;

        int asp_delta = 75;
        int alpha = (depth >= 3) ? prev_score - asp_delta : -INF;
        int beta  = (depth >= 3) ? prev_score + asp_delta : INF;

        while (true) {
            TTEntry* tte = tt_probe(st.hash);
            Move* tt_move = (tte->key == st.hash) ? &tte->best_move : nullptr;
            order_moves(rootMoves, tt_move, 0, st.whiteToMove);

            search_stack[0] = st.hash;

            // Save the ORIGINAL aspiration window for fail-low / fail-high checks.
            int window_alpha = alpha;
            int window_beta = beta;

            // This alpha is the running alpha used during root move search.
            int search_alpha = alpha;

            int local_best_score = -INF;
            Move local_best = rootMoves[0];
            bool completed = true;

            for (int i = 0; i < (int)rootMoves.size(); i++) {
                auto& mv = rootMoves[i];
                if (timer.out()) {
                    completed = false;
                    break;
                }

                Undo u = make_move(st, mv);
                int score;

                if (i == 0) {
                    score = -negamax(st, depth - 1, -beta, -search_alpha, timer, 1);
                } else {
                    score = -negamax(st, depth - 1, -(search_alpha + 1), -search_alpha, timer, 1);
                    if (score > search_alpha && score < beta) {
                        score = -negamax(st, depth - 1, -beta, -search_alpha, timer, 1);
                    }
                }
                unmake_move(st, u);

                if (timer.out()) {
                    completed = false;
                    break;
                }

                if (tolower(mv.captured) == 'p') score += 50000000;

                // Root anti-repetition
                {
                    Undo u2 = make_move(st, mv);
                    auto it = st.rep_history.find(st.hash);
                    if (it != st.rep_history.end() && it->second >= 2)
                        score -= 50000;
                    else if (it != st.rep_history.end() && it->second >= 1)
                        score -= 5000;
                    unmake_move(st, u2);
                }

                if (score > local_best_score) {
                    local_best_score = score;
                    local_best = mv;
                }

                if (score > search_alpha) {
                    search_alpha = score;
                }
            }

            if (!completed) break;

            // Fail-low / fail-high checks must compare against the ORIGINAL window,
            // not the updated search alpha.
            if (depth >= 3 && local_best_score <= window_alpha) {
                asp_delta *= 2;
                alpha = prev_score - asp_delta;
                if (asp_delta > 600) alpha = -INF;
                continue;
            }

            if (depth >= 3 && local_best_score >= window_beta) {
                asp_delta *= 2;
                beta = prev_score + asp_delta;
                if (asp_delta > 600) beta = INF;
                continue;
            }

            // Search succeeded inside the window
            best_move = local_best;
            best_score = local_best_score;
            prev_score = local_best_score;

            if (best_score >= 50000000) goto done;
            break;
        }
    }

done:
    return best_move;
}



// ---------- Fast fallback move ----------
static Move choose_fast_move(GameState& st) {
    auto moves = generate_moves(st);
    if (moves.empty()) return Move();
    Move best = moves[0];
    int best_score = -INF;
    for (const auto& mv : moves) {
        Undo u = make_move(st, mv);
        int score = -evaluate(st);
        auto it = st.rep_history.find(st.hash);
        if (it != st.rep_history.end() && it->second >= 1) score -= 5000;
        unmake_move(st, u);
        if (tolower(mv.captured) == 'p') score += 50000000;
        if (score > best_score) { best_score = score; best = mv; }
    }
    return best;
}

// ============================================================
// SECTION 6: Time Management, I/O, and Main
// ============================================================

// ---------- Time budget calculation ----------
// Decides how much of our remaining clock to spend on this move.
// Key ideas:
//   - Never use more than 40% of remaining time on one move
//   - Spend more when we have plenty of time
//   - Emergency mode when time is very low
//   - Fewer legal moves = can afford more time per move
//   - More legal moves = need to be faster (wider tree)

static double choose_time_budget(double timeLeft, int legalMoveCount) {
    // Emergency: almost out of time
    if (timeLeft <= 0.05)  return max(0.002, timeLeft * 0.40);
    if (timeLeft <= 0.3)   return max(0.005, timeLeft * 0.40);
    if (timeLeft <= 1.0)   return min(0.15, timeLeft * 0.25);
    if (timeLeft <= 5.0)   return min(0.50, timeLeft * 0.15);
    if (timeLeft <= 20.0)  return min(1.00, timeLeft * 0.08);
    if (timeLeft <= 60.0)  return min(1.50, timeLeft * 0.04);
    if (timeLeft <= 100.0) return min(2.00, timeLeft * 0.032);
    if (timeLeft <= 150.0) return min(2.50, timeLeft * 0.025);

    // Plenty of time: use ~2% but adjust for move count
    double base = min(2.75, timeLeft * 0.02);

    // Fewer moves = more time per move (simpler position, go deeper)
    if (legalMoveCount <= 10) base *= 1.4;
    // Many moves = less time per move (complex position, stay shallow)
    if (legalMoveCount >= 40) base *= 0.75;

    return max(0.01, min(base, timeLeft * 0.35));
}

// ---------- Read input.txt ----------
static GameState read_input(const string& filename) {
    GameState st;
    ifstream fin(filename);

    string player;
    fin >> player;
    st.whiteToMove = (player == "WHITE");

    fin >> st.myTime >> st.oppTime;

    for (int r = 0; r < N; r++) {
        string row;
        fin >> row;
        for (int c = 0; c < N; c++) {
            st.board[r][c] = row[c];
            if (row[c] == 'P') { st.wpr = r; st.wpc = c; }
            else if (row[c] == 'p') { st.bpr = r; st.bpc = c; }
        }
    }

    return st;
}

// ---------- Write output.txt ----------
static void write_output(const string& filename, const Move& mv) {
    ofstream fout(filename);
    fout << move_to_output(mv) << '\n';
}

// ---------- Repetition history via playdata.txt ----------
// The game engine calls our program once per move, so we lose all
// memory between moves. We persist the repetition history (which
// board hashes have occurred) to playdata.txt. The game engine
// deletes this file before a new game starts.

static void load_rep_history(GameState& st) {
    ifstream fin("playdata.txt");
    if (!fin.is_open()) return;  // first move of game, no file yet

    uint64_t h;
    int count;
    while (fin >> h >> count) {
        st.rep_history[h] = count;
    }
}

static void save_rep_history(const GameState& st) {
    ofstream fout("playdata.txt");
    for (auto& [h, count] : st.rep_history) {
        fout << h << ' ' << count << '\n';
    }
}

// ---------- Main ----------
int main() {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);

    // One-time initialization (Zobrist keys, piece indices, TT)
    init_all();

    // Read current game state
    GameState st = read_input("input.txt");

    // Compute Zobrist hash for the current position
    st.hash = compute_hash(st);

    // Load repetition history from previous moves in this game
    load_rep_history(st);

    // Record current position in repetition history
    st.rep_history[st.hash]++;

    // Generate legal moves
    auto legal = generate_moves(st);

    Move best;
    if (legal.empty()) {
        // Shouldn't happen (engine guarantees legal moves exist),
        // but handle gracefully just in case
        best = Move();
    } else if (st.myTime < 0.05) {
        // Almost out of time: grab any reasonable move instantly
        best = choose_fast_move(st);
    } else {
        // Normal play: iterative deepening search
        double budget = choose_time_budget(st.myTime, (int)legal.size());
        best = iterative_deepening(st, budget);
    }

    // Write chosen move
    write_output("output.txt", best);

    // After making our move, compute the hash of the resulting position
    // so that we can track repetitions for the opponent's reply too.
    // (The next call to our program will see the state AFTER the opponent moves,
    // but we still want to track our own post-move state for 3-fold detection.)
    {
        Undo u = make_move(st, best);
        st.rep_history[st.hash]++;
        unmake_move(st, u);
    }

    // Persist repetition history for next move
    save_rep_history(st);

    return 0;
}