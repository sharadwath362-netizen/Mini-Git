# Mini Git: Backend Summary & GUI Developer Handoff Guide

> **Purpose:** This document gives the GUI developer (and their AI coding agent) everything needed to integrate with the **Mini Git C11 backend (`minigit.exe`)** immediately—covering architecture, features, data structures, exact CLI commands, and the full JSON state contract.

---

## 1. Project Overview & Architecture

**Mini Git** is a lightweight, content-addressable version control system built from scratch in **C11** (`minigit.exe`) paired with an **interactive GUI** that visualizes how Git internals work in real time.

It uses a **decoupled two-tier architecture**:
1. **Tier 1 — C11 Backend Engine (`minigit.exe`):**
   - Zero external dependencies; compiles with `mingw32-make` (`gcc -std=c11 -Wall -Wextra -Werror -O2`).
   - Owns all repository storage (`.minigit/`), streamed SHA-256 hashing, deduplication, FNV-1a hash table indexing, Merkle tree construction, Commit DAG traversal, and 3-way merging.
   - Exposes every command with `--repo <dir>` and `--json` flags so the GUI can drive any repository directory as a subprocess and receive the complete internal state as a single valid JSON payload.
2. **Tier 2 — Interactive GUI Frontend (Your Responsibility):**
   - Spawns `minigit.exe` with `--repo <selected_repo_dir>` and `--json`.
   - Parses the JSON output on `stdout` to render live visualizations of the **Commit DAG**, **Merkle directory trees**, **content-addressable deduplication**, **`HEAD` & branch pointers**, and **staging/working-tree status**.

---

## 2. Repository File Structure (Backend)

```text
DS-EL/
├── Makefile                    # Builds minigit.exe and test_core.exe
├── minigit.exe                 # Compiled C11 backend executable
├── test_core.exe               # Compiled C unit tests
├── include/
│   ├── common.h                # MgStatus error codes, dynamic buffers/lists, path/file utilities
│   ├── sha256.h                # Streamed SHA-256 (4 KB chunks) & hex validation
│   ├── hashtable.h             # FNV-1a 64-bit chained hash table (auto-rehash at 0.75 load)
│   ├── store.h                 # Content-addressable .minigit/objects/ store (Blob, Tree, Commit)
│   ├── index.h                 # Staging area (.minigit/index, MINIGIT_INDEX_V1)
│   ├── tree.h                  # Merkle Tree builder, reader, flattener & checkout
│   ├── dag.h                   # Commit DAG, BFS/DFS log & Lowest Common Ancestor (LCA)
│   ├── refs.h                  # HEAD (symbolic & detached), branch refs, short-hash resolver
│   ├── commands.h              # High-level commands & MgCmdResult / MgRepoStatus structs
│   └── json_export.h           # Full repository JSON serializer
├── src/                        # C11 implementations for all modules above + main.c
└── tests/
    ├── test_core.c             # C unit tests (SHA-256 NIST vectors, HashTable, Merkle, DAG/LCA)
    └── test_cli.ps1            # End-to-end CLI & JSON integration tests
```

### Build & Verify Commands
```powershell
# Build minigit.exe and run C unit tests
mingw32-make test

# Run end-to-end CLI & JSON validation tests
powershell -ExecutionPolicy Bypass -File tests\test_cli.ps1
```

---

## 3. Core Features & Data Structures Implemented

| Feature / Concept | Implementation in C Backend | What the GUI Should Highlight |
| :--- | :--- | :--- |
| **Content-Addressable Object Store** | `.minigit/objects/<2-hex>/<62-hex>` storing `blob`, `tree`, and `commit` objects with `"<type> <size>\0"` headers and SHA-256 verification on read. | Show 64-char hashes (`short_hash` = 12 chars) and object types (`blob`, `tree`, `commit`). |
| **Streamed SHA-256 (4 KB chunks)** | `mg_sha256_hash_file_object()` hashes files in 4096-byte chunks for $O(1)$ RAM usage. | Mention/badge $O(1)$ streamed hashing in object inspector. |
| **Automatic Deduplication** | `mg_store_write_blob_file()` checks if the hash already exists on disk before writing; identical files share one blob. | When two commits or two file paths point to the same `blob.hash`, highlight the shared blob node! |
| **Merkle Tree (Directory Snapshots)** | `mg_tree_build_from_index()` builds sorted `tree` (`040000`) and `blob` (`100644`) hierarchies bottom-up. | Render an expandable/interactive tree for the selected commit's `tree` hash (`commit.tree` → `trees[]` → `blobs[]`). |
| **FNV-1a Chained Hash Table** | `MgHashTable` powers `.minigit/index` (`path → hash, size, mtime`), tree flattening, and Commit DAG lookups. | Display the **Staging Index** table (`index[]`) and **Working Tree Status** (`status`). |
| **Commit DAG & BFS LCA** | `MgCommitDAG` loads commits (0, 1, or 2 parents). `mg_dag_find_lca()` runs BFS from both branch heads to find the Lowest Common Ancestor merge base. | Render the **Commit DAG** with directed parent edges, highlight `lca_hash` on merge, and show 2-parent merge commits. |
| **Lightweight `HEAD` & Branch Pointers** | `.minigit/HEAD` (`ref: refs/heads/<name>` or detached `<hash>`) and `.minigit/refs/heads/<name>`. | Render `HEAD` and `branches[]` as movable badges/pills attached to commit nodes in the DAG. |
| **3-Way Merge & Conflicts** | Supports already-up-to-date, fast-forward, and 3-way merge. On conflict, writes `<<<<<<< HEAD ... ======= ... >>>>>>> <target>` markers and lists conflicted paths. | Show conflict alerts using `command_result.conflicts[]` and prompt the user to resolve & commit. |

---

## 4. Exact CLI Reference

Always invoke `minigit.exe` with `--repo <repo_path>` and `--json`:

```powershell
minigit.exe --repo "C:\path\to\repo" --json <command> [args...]
```

| Command | Arguments | Behavior |
| :--- | :--- | :--- |
| `init` | `[dir]` | Initializes `.minigit/` (`HEAD` → `refs/heads/main`, empty `index`). |
| `add` | `<path...>` | Stages files/directories (`.` stages all & removes deleted tracked files from index). |
| `rm` | `<path...>` | Removes tracked file(s) from the staging index. |
| `status` | *(none)* | Computes `staged_*`, `modified`, `deleted`, and `untracked` lists. |
| `commit` | `-m <msg> [--author <name>] [--allow-empty]` | Builds Merkle tree from index, creates Commit node, advances active branch/`HEAD`. |
| `log` | `[branch\|hash]` | Lists reachable commits newest-first. |
| `branch` | *(none)* / `<name>` / `-d <name>` | Lists branches, creates branch at `HEAD`, or deletes a non-current branch. |
| `checkout` | `<branch\|hash> [--force\|-f]` | Restores working tree & index from target commit's Merkle tree. Accepts branch name, full 64-hex hash, or unique $\ge 4$-char hash prefix. Refuses if dirty unless `--force`. |
| `merge` | `<branch\|hash> [--author <name>]` | Merges target into `HEAD` using DAG LCA. Creates 2-parent merge commit if non-fast-forward and conflict-free. |
| `state` / `export-json` | *(none)* | Exports full repository state JSON without modifying anything (use on GUI startup/refresh). |

### Exit Codes & `MgStatus` Codes
- **Process Exit Code:** `0` if `command_result.ok == true`, `1` if `command_result.ok == false`.
- **Important for GUI subprocess wrapper:** Even when exit code is `1` (e.g., merge conflict, dirty checkout, empty commit), `--json` **still prints a valid JSON object to `stdout`**. Always parse `stdout` first before checking the exit code!
- **`command_result.status_code` values:**
  - `0`: `MG_OK`
  - `-1`: `MG_ERR_INVALID_ARG` (e.g., empty commit message, invalid path/branch name, nothing to commit)
  - `-2`: `MG_ERR_NOT_REPO` (no `.minigit/` found)
  - `-3`: `MG_ERR_EXISTS` (repo or branch already exists)
  - `-4`: `MG_ERR_NOT_FOUND` (target branch/commit/file not found)
  - `-5`: `MG_ERR_IO` (filesystem error)
  - `-6`: `MG_ERR_CORRUPT` (corrupt object/hash mismatch)
  - `-7`: `MG_ERR_NOMEM` (out of memory)
  - `-8`: `MG_ERR_CONFLICT` (3-way merge conflict; see `command_result.conflicts`)
  - `-9`: `MG_ERR_DIRTY` (uncommitted changes would be overwritten by `checkout` or `merge`)

---

## 5. Exact JSON Output Contract (`--json`)

Every `--json` invocation returns the following structure:

```json
{
  "command_result": {
    "ok": true,
    "status_code": 0,
    "command": "merge",
    "message": "Merged 'feat' (LCA a1b2c3d4e5f6...) -> 9f8e7d6c5b4a...",
    "commit_hash": "9f8e7d6c5b4a...",
    "lca_hash": "a1b2c3d4e5f6...",
    "conflicts": []
  },
  "repo_root": "C:/path/to/repo",
  "repo_initialized": true,
  "head": {
    "detached": false,
    "ref": "refs/heads/main",
    "commit": "9f8e7d6c5b4a..."
  },
  "branches": [
    { "name": "feat", "commit": "112233445566...", "is_current": false },
    { "name": "main", "commit": "9f8e7d6c5b4a...", "is_current": true }
  ],
  "commits": [
    {
      "hash": "9f8e7d6c5b4a...",
      "short_hash": "9f8e7d6c5b4a",
      "tree": "445566778899...",
      "parents": ["778899aabbcc...", "112233445566..."],
      "timestamp": 1796306700,
      "author": "Dev1",
      "message": "Merge 'feat' into HEAD"
    }
  ],
  "trees": [
    {
      "hash": "445566778899...",
      "short_hash": "445566778899",
      "entries": [
        {
          "mode": "100644",
          "type": "blob",
          "hash": "a3f901234567...",
          "short_hash": "a3f901234567",
          "name": "readme.txt"
        },
        {
          "mode": "040000",
          "type": "tree",
          "hash": "bbccddeeff00...",
          "short_hash": "bbccddeeff00",
          "name": "src"
        }
      ]
    }
  ],
  "blobs": [
    { "hash": "a3f901234567...", "short_hash": "a3f901234567", "size": 128 }
  ],
  "index": [
    {
      "path": "readme.txt",
      "hash": "a3f901234567...",
      "short_hash": "a3f901234567",
      "size": 128,
      "mtime": 1796306650
    }
  ],
  "status": {
    "staged_added": [],
    "staged_modified": [],
    "staged_deleted": [],
    "modified": [],
    "deleted": [],
    "untracked": []
  }
}
```

### Key Field Notes
- If `repo_initialized` is `false`, only `command_result`, `repo_root`, and `repo_initialized` are returned—show an **"Initialize Repository"** button that runs `minigit --repo <dir> init --json`.
- `command_result.commit_hash` and `command_result.lca_hash` are `null` when not applicable to the command.
- `head.ref` is `null` when `head.detached` is `true`. `head.commit` is `null` before the first commit (unborn `main` branch).
- `commits[]` is sorted **newest-first** (`timestamp` descending, Unix epoch seconds). Each commit has `0`, `1`, or `2` hashes in `parents[]`.
- `trees[]` and `blobs[]` can be indexed in the GUI by `hash` (`Map<string, Tree>` / `Map<string, Blob>`) for instant $O(1)$ lookup when clicking any commit in the DAG.

---

## 6. Recommended GUI Layout & Interactive Workflows

1. **Top Action Bar:**
   - Repo folder picker + **Init** / **Refresh** (`state --json`).
   - Quick command controls: `Add .`, `Commit` (message + author modal), `Branch` (create/delete), `Checkout` (with `--force` prompt if `status_code == -9`), `Merge` (branch selector).
   - Live toast/console showing `command_result.message` (and `command_result.conflicts` if `status_code == -8`).
2. **Center Canvas — Live Commit DAG:**
   - Plot `commits[]` as nodes (`short_hash`, `message`, `author`, `timestamp`) with directed edges to `parents[]`.
   - Attach `branches[]` pills and a distinct `HEAD` indicator (`head.detached ? head.commit : current branch`).
   - When a merge succeeds, briefly highlight `command_result.lca_hash` as the **LCA Merge Base**.
   - Clicking any commit node opens its **Merkle Tree** in the inspector; double-clicking (or a "Checkout" button) runs `checkout <hash> --json`.
3. **Right Panel — Merkle Tree & Deduplication Inspector:**
   - Starting from `selectedCommit.tree`, recursively expand `trees[]` → `blobs[]` (`mode`, `name`, `short_hash`, `size`).
   - Visually badge/highlight **deduplicated blobs** (any blob hash referenced by multiple paths or multiple commits).
4. **Bottom / Left Panel — Staging Area (`index`) & Working Tree (`status`):**
   - Show `staged_added`, `staged_modified`, `staged_deleted` (green), `modified` / `deleted` (amber), and `untracked` (gray) with one-click `add <path>` and `rm <path>` buttons.
