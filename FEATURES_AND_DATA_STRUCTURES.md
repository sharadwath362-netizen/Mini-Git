# Mini Git — Features, Data Structures & Implementation Guide

> A presentation-ready breakdown of **what Mini Git does**, **which data structures power it**, and **how they are implemented** in the codebase.

---

## 1. Project Overview

**Mini Git** is a lightweight, **content-addressable Version Control System (VCS)** built from scratch in **C11** (`minigit.exe`) with zero external dependencies, paired with an **Interactive Web GUI** (`web/` + `server.py` / `api/index.py`).

It demonstrates how real-world Git works under the hood:
- Storing files by content hash rather than filename (**Content-Addressable Storage**)
- Tracking snapshots with **Merkle Trees**
- Modeling commit history as a **Directed Acyclic Graph (DAG)**
- Powering fast lookups with a custom **FNV-1a Chained Hash Table**
- Merging branches using **Breadth-First Search (BFS)** and **Lowest Common Ancestor (LCA)**

---

## 2. Core Features

### A. Version Control Engine (C11 Backend — `minigit.exe`)
1. **Repository Initialization (`init`)**
   - Creates the `.minigit/` metadata directory (`objects/`, `refs/heads/`, `HEAD`, `index`, `tmp/`).
2. **Staging Area (`add`, `rm`, `status`)**
   - Tracks added, modified, deleted, and untracked files.
   - Hashes file contents in **4 KB chunks** ($O(1)$ memory) and stores unique file blobs in `.minigit/objects/`.
3. **Immutable Snapshots (`commit`)**
   - Converts the staging area into a **Merkle Tree** snapshot and creates a **Commit node** pointing to the tree and 0, 1, or 2 parent commits.
4. **History Traversal (`log`)**
   - Walks commit history backward from `HEAD` or a branch and displays commits sorted newest-first.
5. **Lightweight Branching & Switching (`branch`, `checkout`)**
   - Creates/deletes branch pointers in `.minigit/refs/heads/`.
   - `checkout` restores the working directory and staging index to match any branch or commit (with dirty-tree protection unless `--force` is used).
6. **3-Way Merge & Conflict Detection (`merge`)**
   - Finds the **Lowest Common Ancestor (LCA)** between the current branch and target branch.
   - Performs **Fast-Forward** merges when possible, or creates a **2-parent merge commit**.
   - Detects conflicting edits and writes standard `<<<<<<< HEAD ... >>>>>>>` conflict markers.
7. **JSON State Export (`--json`)**
   - Exports the complete repository state (`commits`, `trees`, `blobs`, `branches`, `head`, `index`, `status`) so the Web GUI can visualize it in real time.

### B. Interactive Web GUI & Labs (`web/`)
1. **Live Engine Studio**: Create, edit, save, stage (`add`), unstage (`rm`), delete, and commit files directly from the browser.
2. **Commit DAG Visualizer**: Interactive graph showing commits, parent edges, branch pills, `HEAD`, and 2-parent merge commits.
3. **Merkle Tree Inspector**: Click any commit to inspect its **Merkle Root**, subtrees, and **Blobs** (highlighting reused blobs with `DEDUPED`).
4. **LCA Arena**: Step-by-step animation (`0.6×`, `1×`, `1.8×`) of **BFS** walking parent pointers to locate the **Lowest Common Ancestor**.
5. **SHA-256 Avalanche Lab**: Live 256-bit matrix showing how a 1-character change flips ~50% of the hash bits.
6. **Zero-Duplicate Storage Meter**: Live metrics for **Unique Blobs**, **Reused References**, and **Storage Saved %**.
7. **Command Palette (`Ctrl+K`)**: Quick keyboard launcher for all VCS commands.

---

## 3. Data Structures & How We Implemented Them

### Summary Table

| Data Structure / Concept | Role in Mini Git | Key Benefit | Files |
| :--- | :--- | :--- | :--- |
| **FNV-1a Chained Hash Table** | Staging index, DAG node map, tree flattening, BFS visited/distance maps | $O(1)$ average lookup, insert & delete | `include/hashtable.h`, `src/hashtable.c` |
| **Directed Acyclic Graph (DAG)** | Models commit history & branch/merge topology | Supports non-linear branching & 2-parent merges | `include/dag.h`, `src/dag.c` |
| **Merkle Tree (Hash Tree)** | Represents directory & file snapshots | Automatic structural deduplication & tamper detection | `include/tree.h`, `src/tree.c` |
| **Staging Index (Hash Map + Sorted Array)** | Bridges working directory and next commit | Fast path lookups + deterministic tree building | `include/index.h`, `src/index.c` |
| **Content-Addressable Store** | Stores `blob`, `tree`, and `commit` objects by SHA-256 | Zero-duplicate storage & atomic writes | `include/store.h`, `src/store.c` |
| **Pointers & Symbolic Refs** | `HEAD` and branch pointers (`refs/heads/*`) | $O(1)$ branch creation & switching | `include/refs.h`, `src/refs.c` |
| **Dynamic Arrays (`MgBuf`, `MgStrList`)** | Byte buffers, BFS queues, file/path lists | Safe, automatic geometric resizing | `include/common.h`, `src/common.c` |

---

### 3.1 FNV-1a Chained Hash Table (`MgHashTable`)

- **What it is:** A key-value hash table mapping string keys to generic `void*` values.
- **How we implemented it (`src/hashtable.c`):**
  - **Hash Function:** **64-bit FNV-1a** (`mg_fnv1a_64_str`), using offset basis `14695981039346656037` and prime `1099511628211`.
  - **Collision Resolution:** **Separate Chaining** — each bucket holds a singly linked list of `MgHTEntry` nodes (`key`, `hash`, `value`, `next`).
  - **Indexing:** Bucket capacity is always a **power of 2** (minimum `16`), so bucket index is computed with fast bitwise masking: `hash & (capacity - 1)`.
  - **Dynamic Rehashing:** When the **load factor** exceeds `0.75` (`(count + 1) * 4 > capacity * 3`), the table doubles its capacity and re-indexes all entries.
- **Where it is used:**
  - `MgIndex`: maps `file_path -> MgIndexEntry*`
  - `MgCommitDAG`: maps `commit_hash -> MgCommit*`
  - `mg_tree_flatten()`: maps `file_path -> blob_hash` for fast checkout & 3-way merge
  - `bfs_ancestors()`: maps `commit_hash -> distance` for BFS traversal

---

### 3.2 Directed Acyclic Graph — Commit DAG (`MgCommitDAG`)

- **What it is:** A graph where **nodes** are commits and **directed edges** point from a commit to its parent(s), with **no cycles** allowed.
- **How we implemented it (`src/dag.c`):**
  - Each `MgCommit` node stores:
    - `hash` (64-char SHA-256 ID)
    - `tree_hash` (root of the Merkle Tree snapshot)
    - `parents[2]` and `parent_count` (`0` = root commit, `1` = normal commit, `2` = merge commit)
    - `timestamp`, `author`, `message`
  - All commits are loaded into `MgCommitDAG.nodes` (an `MgHashTable` mapping `hash -> MgCommit*`) for $O(1)$ node access.
- **Graph Algorithms Implemented:**
  1. **BFS Ancestor Traversal (`bfs_ancestors`):**
     - Uses a queue (`MgStrList`) and a distance hash table (`dist_map`) to visit all reachable ancestors level-by-level and record shortest distances.
  2. **Lowest Common Ancestor (`mg_dag_find_lca`):**
     - Runs BFS from both branches (`distA` and `distB`).
     - Collects all common ancestors (`distA ∩ distB`).
     - Filters out any common ancestor that is an ancestor of another common ancestor, then picks the node minimizing `distA + distB` as the **merge base**.
  3. **Commit Log (`mg_dag_log`):**
     - Collects all reachable ancestors via BFS and sorts them newest-first using `qsort` by `timestamp`.

---

### 3.3 Merkle Tree / Hash Tree (`DirNode` & `MgTreeEntry`)

- **What it is:** A tree representing a directory snapshot where **leaf nodes** are file contents (`blob`) and **internal nodes** are directories (`tree`), and every node is identified by the **SHA-256 hash of its contents**.
- **How we implemented it (`src/tree.c`):**
  1. **Building (`mg_tree_build_from_index`):**
     - Reads all staged entries sorted lexicographically by path (`mg_index_sorted_entries`).
     - Constructs an in-memory `DirNode` hierarchy (splitting paths on `/`).
     - Performs a **post-order (bottom-up) traversal** (`dirnode_write_merkle`):
       - Sorts children at each directory level by name (`qsort`).
       - Serializes each child as `<mode> <type> <hash> <name>\n` (`100644 blob` or `040000 tree`).
       - Hashes and stores the directory object to produce the parent's SHA-256 hash, bubbling up to a single **Merkle Root Hash**.
  2. **Flattening (`mg_tree_flatten`):**
     - Recursively traverses a Merkle Tree and flattens it into an `MgHashTable` (`rel_path -> blob_hash`) so `checkout` and `merge` can compare snapshots in $O(1)$ per file.
- **Why it matters:**
  - **Automatic Deduplication:** If a file or entire folder did not change between commits, its SHA-256 hash stays identical and the object is reused without writing duplicate data.

---

### 3.4 Staging Index (`MgIndex`)

- **What it is:** The intermediate staging area (`.minigit/index`) holding the files prepared for the next commit.
- **How we implemented it (`src/index.c`):**
  - In memory, `MgIndex` wraps an `MgHashTable` mapping `rel_path -> MgIndexEntry*` (`path`, `hash`, `size`, `mtime`).
  - On disk, it persists as a structured text file (`MINIGIT_INDEX_V1`) sorted lexicographically by path using `qsort` (`mg_index_sorted_entries`).
  - Sorting ensures deterministic Merkle Tree construction.

---

### 3.5 Content-Addressable Object Store & Streamed SHA-256

- **What it is:** An immutable key-value store on disk (`.minigit/objects/`) where the **key is the SHA-256 hash** of the object.
- **How we implemented it (`src/store.c`, `src/sha256.c`):**
  - **Sharded Directory Layout:** Objects are stored at `.minigit/objects/<first-2-hex>/<remaining-62-hex>` to avoid too many files in a single folder.
  - **Canonical Object Header:** Every object is prefixed with `"<type> <size>\0"` (e.g., `"blob 128\0"`) before hashing.
  - **4 KB Streamed Hashing (`MG_IO_CHUNK_SIZE = 4096`):** Files are read, hashed, and written in 4 KB chunks, keeping RAM usage **$O(1)$** regardless of file size.
  - **Deduplication Check (`mg_store_exists`):** Before writing, Mini Git checks if the hash already exists on disk — if it does, the write is skipped.
  - **Atomic Writes:** Objects are written to `.minigit/tmp/` first and moved into place atomically (`MoveFileExA` on Windows / `rename` on POSIX) to prevent corruption.

---

### 3.6 Pointers & References (`HEAD` and Branches)

- **What it is:** Lightweight mutable pointers to immutable commits.
- **How we implemented it (`src/refs.c`):**
  - **Branches:** Each branch is a small file in `.minigit/refs/heads/<name>` containing a 64-char commit SHA-256 hash. Creating a branch is an $O(1)$ pointer write.
  - **`HEAD`:** Stored in `.minigit/HEAD` as either:
    - A **symbolic reference** (`ref: refs/heads/main`) when on a branch, or
    - A **detached pointer** (raw 64-char commit hash) when checking out a specific commit.

---

### 3.7 Dynamic Arrays (`MgBuf` & `MgStrList`)

- **What they are:** Resizable contiguous arrays in C (`include/common.h`, `src/common.c`).
- **How we implemented them:**
  - `MgBuf`: Dynamic byte buffer (`data`, `len`, `cap`) used for serializing `tree` and `commit` payloads.
  - `MgStrList`: Dynamic array of strings (`items`, `count`, `cap`) used for **BFS queues**, directory traversal results, and conflict lists.
  - Both double their capacity geometrically (`cap * 2`) when full for amortized $O(1)$ appends.

---

## 4. How the Data Structures Work Together (End-to-End Flow)

1. **`minigit add .`** → Walks working tree (`MgStrList`) → Streams each file in 4 KB chunks (`SHA-256`) → Stores unique `blob`s in `.minigit/objects/` → Updates `MgIndex` (`MgHashTable`).
2. **`minigit commit -m "..."`** → Sorts `MgIndex` entries → Builds **Merkle Tree** bottom-up (`DirNode` → `tree` objects) → Writes `MgCommit` node pointing to Merkle Root + parent(s) → Advances `HEAD` / branch pointer.
3. **`minigit merge <branch>`** → Loads `MgCommitDAG` (`MgHashTable`) → Runs **BFS** from both branch tips to find **LCA** → Flattens Base, Ours, and Theirs **Merkle Trees** into 3 `MgHashTable`s → Performs **3-way merge** per file path → Creates a **2-parent merge commit** (or writes conflict markers).
