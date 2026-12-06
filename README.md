# Mini Git: Visual Version Control System

**Mini Git** is a lightweight, content-addressable version control system built from scratch in **C11** (`minigit.exe`) with an interactive **Web GUI** (`web/`) that visualizes how Git internals—Commit DAGs, Merkle Trees, SHA-256 deduplication, FNV-1a hash tables, and 3-way LCA merges—work in real time.

---

## 1. System Architecture

Mini Git uses a decoupled two-tier architecture:

1. **C11 Backend Engine (`minigit.exe`):**
   - Zero external dependencies; compiles with `-std=c11 -Wall -Wextra -Werror -O2`.
   - Manages `.minigit/` (`objects/`, `refs/heads/`, `HEAD`, `index`, `tmp/`), 4 KB streamed SHA-256 hashing, blob deduplication, Merkle tree snapshots, Commit DAG traversal, BFS Lowest Common Ancestor (LCA), and 3-way merging.
   - Exports complete repository state via `--json`.
2. **Interactive Web GUI (`web/`) + Bridge (`server.py` / `api/index.py`):**
   - Locally, `server.py` serves `web/` and forwards `/api/*` requests directly to `minigit.exe --repo <dir> --json`.
   - On Vercel, `api/index.py` + `vercel.json` provide a serverless Python API implementing the same JSON contract using `/tmp` storage.

---

## 2. Data Structures & CS Concepts

| Concept / Data Structure | Role in Mini Git | Implementation |
| :--- | :--- | :--- |
| **Directed Acyclic Graph (DAG)** | Models commit history with 0, 1, or 2 parent pointers per commit. | `include/dag.h`, `src/dag.c` |
| **Merkle Tree (Hash Tree)** | Represents directory snapshots (`tree` internal nodes + `blob` leaves) with automatic deduplication. | `include/tree.h`, `src/tree.c` |
| **FNV-1a Chained Hash Table** | Powers the staging area (`.minigit/index`), tree flattening, and $O(1)$ commit/object lookups with dynamic rehashing at 0.75 load. | `include/hashtable.h`, `src/hashtable.c` |
| **Pointers & References** | Implements `HEAD` (symbolic or detached) and lightweight branch refs under `.minigit/refs/heads/`. | `include/refs.h`, `src/refs.c` |
| **BFS & Lowest Common Ancestor (LCA)** | Traverses commit ancestors for `log` and computes the merge base during `merge`. | `mg_dag_find_lca()` in `src/dag.c` |
| **Streamed SHA-256 (4 KB chunks)** | Hashes `"<type> <size>\0"` + payload in $O(1)$ RAM. | `include/sha256.h`, `src/sha256.c` |

---

## 3. Project File Structure

```text
DS-EL/
├── Makefile                    # Builds minigit.exe and test_core.exe
├── server.py                   # Local HTTP bridge (serves web/ + calls minigit.exe --json)
├── vercel.json                 # Vercel routing config (web/ static + api/index.py)
├── GUI_HANDOFF.md              # Backend-to-GUI integration & JSON contract reference
├── api/
│   └── index.py                # Vercel Python serverless API handler (/api/*)
├── include/
│   ├── common.h                # Error codes (MgStatus), dynamic buffers/lists, path/file utils
│   ├── sha256.h                # Streamed SHA-256 (4 KB chunks) & hex validation
│   ├── hashtable.h             # FNV-1a 64-bit chained hash table
│   ├── store.h                 # Content-addressable .minigit/objects/ store
│   ├── index.h                 # Staging index (.minigit/index)
│   ├── tree.h                  # Merkle Tree builder, reader, flattener & checkout
│   ├── dag.h                   # Commit DAG, log & BFS LCA
│   ├── refs.h                  # HEAD, branch refs & short-hash resolution
│   ├── commands.h              # VCS commands & MgCmdResult / MgRepoStatus
│   └── json_export.h           # Full repository JSON serializer
├── src/                        # C11 implementations for all modules + main.c
├── web/
│   ├── index.html              # Semantic HTML UI
│   ├── css/styles.css          # Theme, Studio/DAG/Merkle layout & GPU-tuned effects
│   └── js/
│       ├── api.js              # REST client for /api/*
│       ├── dag.js              # Commit DAG SVG renderer, Merkle inspector & LCA Arena
│       ├── effects.js          # Particles, cursor aura/trail, progress bar & telemetry
│       └── app.js              # Studio editor, command palette (Ctrl+K) & SHA-256 lab
└── tests/
    ├── test_core.c             # C unit tests (SHA-256 vectors, HashTable, Merkle, DAG/LCA)
    └── test_cli.ps1            # End-to-end CLI & --json integration tests
```

---

## 4. What You Can Do & How to Operate Each Feature

### A. Live Engine Studio (`#studio`)

| Feature | How to Operate in the GUI | What Happens Under the Hood |
| :--- | :--- | :--- |
| **Create a File** | Click **`+ new file`** → enter a path (e.g., `notes.txt` or `src/utils.c`). | Writes the file to disk; Explorer marks it **`U`** (Untracked). |
| **Edit & Save** | Click a file in **Explorer** (or its tab) → edit in the editor → click **`Save`** (or switch files). | Saves changes to disk; Explorer marks it **`M`** (Modified). |
| **Stage / Unstage** | Click **`Stage file`** (active file), **`Add .`** (all changes/deletions), or **`Unstage`** (`rm` from index). | Computes 4 KB streamed SHA-256, deduplicates blobs in `.minigit/objects/`, and updates `.minigit/index` (`S` badge). |
| **Delete a File** | Select a file → click **`Delete file`** → confirm → click **`Add .`** and commit. | Deletes the file from disk; `Add .` stages the deletion so the next commit removes it from the Merkle Tree. |
| **Create a Commit** | Enter a commit message → click **`COMMIT SNAPSHOT →`**. | Builds a Merkle Tree, creates a Commit node in the DAG, and advances `HEAD` / the active branch. |
| **Inspect Merkle Tree** | Click any **commit circle** in the DAG panel. | Shows the commit's full SHA-256 hash, **Merkle Root**, subtrees, and **Blobs** (badging **`↻ DEDUPED`** for reused blobs). |
| **Create a Branch** | Click **`+ branch`** → enter a branch name. | Creates a lightweight pointer in `.minigit/refs/heads/<name>` at `HEAD`. |
| **Switch Branches** | Select a branch in the dropdown and click **`checkout`** (or click a **branch pill** on the DAG). | Reconstructs the working tree and index from that branch's Merkle Tree (prompts for `--force` if dirty). |
| **Delete a Branch** | Select a non-current branch in the dropdown → click **`- branch`** → confirm. | Deletes `.minigit/refs/heads/<name>`. |
| **3-Way Merge** | Checkout the receiving branch, select the source branch in the dropdown, and click **`merge`**. | Runs BFS **LCA** to find the common ancestor. Performs fast-forward or creates a **2-parent violet merge commit** (or writes `<<<<<<< HEAD ... >>>>>>>` conflict markers if both branches edited the same file differently). |
| **Sync / Pulse** | Click **`↻ sync`** to refresh from backend, or **`pulse`** to animate parent edges. | Reloads JSON state (`commits`, `trees`, `blobs`, `branches`, `head`, `index`, `status`). |

### B. Visualizations, Labs & Shortcuts

- **LCA Arena (`#arena`):** Click **`Trace Lowest Common Ancestor →`** (with `0.6×`, `1×`, `1.8×` speed controls) to watch BFS walk parent pointers across the Commit DAG and highlight the **LCA** node.
- **SHA-256 Avalanche Lab:** Type any string to watch the 256-bit matrix flip in real time as single-character edits scramble ~50% of the bits.
- **DAG Cycle Guard:** Toggle the switch to see how the DAG invariant blocks cycles (`C → A`).
- **Zero-Duplicate Storage Meter:** Live count of **Unique Blobs**, **Reused References**, and **Storage Saved %** from `.minigit/objects/`.
- **Command Palette (`Ctrl+K` / `⌘K`):** Press `Ctrl+K` anywhere (or click **`Search`**) to run `init`, `add .`, `rm`, `commit`, `branch`, `branch -d`, `checkout`, or `merge`.

---

## 5. Build, Test & Run Locally

### Build & Run Tests (Windows MinGW)
```powershell
# Compile minigit.exe & run C unit tests
mingw32-make test

# Run end-to-end CLI & JSON integration tests
powershell -ExecutionPolicy Bypass -File tests\test_cli.ps1
```

### Start the Local Web Dashboard (C11 Backend)
```powershell
python server.py
```
Open **http://127.0.0.1:8765** in your browser. (`server.py` auto-seeds `demo_repo/` on first launch.)

### Use the C11 CLI Directly
```powershell
.\minigit.exe --repo .\my_repo init --json
.\minigit.exe --repo .\my_repo add . --json
.\minigit.exe --repo .\my_repo commit -m "initial commit" --author "Soham" --json
.\minigit.exe --repo .\my_repo branch feat --json
.\minigit.exe --repo .\my_repo checkout feat --json
.\minigit.exe --repo .\my_repo merge main --json
.\minigit.exe --repo .\my_repo state --json
```

---

## 6. Deploy to Vercel

1. Import **`sharadwath362-netizen/Mini-Git`** on [vercel.com/new](https://vercel.com/new).
2. Leave **Framework Preset** as **Other** (no build command or output directory override needed—`vercel.json` handles static routing to `web/` and serverless API routing to `api/index.py`).
3. Click **Deploy**.
