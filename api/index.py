"""
Vercel Serverless API Handler for Mini Git (/api/*)
Implements the exact same JSON contract as server.py + minigit.exe using /tmp storage
so the interactive Mini Git dashboard works live on Vercel without Windows .exe binaries.
"""

from __future__ import annotations

import hashlib
import json
import os
import tempfile
import time
from collections import deque
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler
from pathlib import Path
from urllib.parse import urlparse

TMP_ROOT = Path(tempfile.gettempdir()) / "minigit_vercel_repo"


def sha256_obj(obj_type: str, data: bytes) -> tuple[str, bytes]:
    header = f"{obj_type} {len(data)}\0".encode("utf-8")
    raw = header + data
    return hashlib.sha256(raw).hexdigest(), raw


def obj_path(repo: Path, h: str) -> Path:
    return repo / ".minigit" / "objects" / h[:2] / h[2:]


def write_object(repo: Path, obj_type: str, data: bytes) -> str:
    h, raw = sha256_obj(obj_type, data)
    p = obj_path(repo, h)
    if not p.exists():
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(raw)
    return h


def read_object(repo: Path, h: str) -> tuple[str, bytes]:
    raw = obj_path(repo, h).read_bytes()
    nul = raw.index(0)
    hdr = raw[:nul].decode("utf-8")
    obj_type, _ = hdr.split(" ", 1)
    return obj_type, raw[nul + 1 :]


def read_head(repo: Path) -> tuple[bool, str | None, str | None]:
    head_file = repo / ".minigit" / "HEAD"
    if not head_file.exists():
        return False, None, None
    txt = head_file.read_text(encoding="utf-8").strip()
    if txt.startswith("ref: "):
        ref = txt[5:]
        ref_file = repo / ".minigit" / ref
        commit = ref_file.read_text(encoding="utf-8").strip() if ref_file.exists() else None
        return False, ref, commit
    return True, None, txt


def write_head_sym(repo: Path, branch: str) -> None:
    (repo / ".minigit" / "HEAD").write_text(f"ref: refs/heads/{branch}\n", encoding="utf-8")


def write_head_detached(repo: Path, commit_hash: str) -> None:
    (repo / ".minigit" / "HEAD").write_text(f"{commit_hash}\n", encoding="utf-8")


def advance_head(repo: Path, new_commit: str) -> None:
    detached, ref, _ = read_head(repo)
    if detached or not ref:
        write_head_detached(repo, new_commit)
    else:
        rf = repo / ".minigit" / ref
        rf.parent.mkdir(parents=True, exist_ok=True)
        rf.write_text(f"{new_commit}\n", encoding="utf-8")


def load_index(repo: Path) -> dict[str, dict]:
    idx_file = repo / ".minigit" / "index"
    entries: dict[str, dict] = {}
    if not idx_file.exists():
        return entries
    lines = idx_file.read_text(encoding="utf-8").splitlines()
    for line in lines[1:]:
        if not line.strip():
            continue
        parts = line.split(" ", 3)
        if len(parts) == 4:
            h, sz, mt, path = parts
            entries[path] = {"path": path, "hash": h, "size": int(sz), "mtime": int(mt)}
    return entries


def save_index(repo: Path, entries: dict[str, dict]) -> None:
    lines = [f"MINIGIT_INDEX_V1 {len(entries)}"]
    for p in sorted(entries):
        e = entries[p]
        lines.append(f"{e['hash']} {e['size']} {e['mtime']} {p}")
    (repo / ".minigit" / "index").write_text("\n".join(lines) + "\n", encoding="utf-8")


def parse_tree(repo: Path, tree_hash: str) -> list[dict]:
    _, data = read_object(repo, tree_hash)
    out = []
    for line in data.decode("utf-8").splitlines():
        if not line.strip():
            continue
        mode, typ, h, name = line.split(" ", 3)
        out.append({"mode": mode, "type": typ, "hash": h, "short_hash": h[:12], "name": name})
    return out


def flatten_tree(repo: Path, tree_hash: str, prefix: str = "") -> dict[str, str]:
    flat: dict[str, str] = {}
    for e in parse_tree(repo, tree_hash):
        rel = f"{prefix}/{e['name']}" if prefix else e["name"]
        if e["type"] == "blob":
            flat[rel] = e["hash"]
        else:
            flat.update(flatten_tree(repo, e["hash"], rel))
    return flat


def build_merkle_from_index(repo: Path, entries: dict[str, dict]) -> str:
    root: dict = {"_files": {}, "_dirs": {}}
    for path, e in sorted(entries.items()):
        parts = path.split("/")
        cur = root
        for d in parts[:-1]:
            cur = cur["_dirs"].setdefault(d, {"_files": {}, "_dirs": {}})
        cur["_files"][parts[-1]] = e["hash"]

    def write_dir(node: dict) -> str:
        items: list[tuple[str, str, str, str]] = []
        for name, h in node["_files"].items():
            items.append((name, "100644", "blob", h))
        for dname, sub in node["_dirs"].items():
            dh = write_dir(sub)
            items.append((dname, "040000", "tree", dh))
        items.sort(key=lambda x: x[0])
        payload = "".join(f"{mode} {typ} {h} {name}\n" for name, mode, typ, h in items).encode("utf-8")
        return write_object(repo, "tree", payload)

    return write_dir(root)


def parse_commit(repo: Path, h: str) -> dict:
    _, data = read_object(repo, h)
    txt = data.decode("utf-8", errors="replace")
    hdr, _, msg = txt.partition("\n\n")
    tree_h = ""
    parents: list[str] = []
    ts = 0
    author = "MiniGit User"
    for line in hdr.splitlines():
        if line.startswith("tree "):
            tree_h = line[5:]
        elif line.startswith("parent "):
            parents.append(line[7:])
        elif line.startswith("timestamp "):
            ts = int(line[10:])
        elif line.startswith("author "):
            author = line[7:]
    return {
        "hash": h,
        "short_hash": h[:12],
        "tree": tree_h,
        "parents": parents,
        "timestamp": ts,
        "author": author,
        "message": msg,
    }


def write_commit(repo: Path, tree_h: str, parents: list[str], author: str, message: str, ts: int | None = None) -> str:
    if ts is None:
        ts = int(time.time())
    lines = [f"tree {tree_h}"]
    for p in parents:
        lines.append(f"parent {p}")
    lines.append(f"timestamp {ts}")
    lines.append(f"author {author or 'MiniGit User'}")
    payload = ("\n".join(lines) + f"\n\n{message}").encode("utf-8")
    return write_object(repo, "commit", payload)


def list_working_files(repo: Path) -> list[dict]:
    files = []
    if not repo.exists():
        return files
    for root, dirs, filenames in os.walk(repo):
        dirs[:] = sorted(d for d in dirs if d != ".minigit")
        for fname in sorted(filenames):
            fp = Path(root) / fname
            rel = fp.relative_to(repo).as_posix()
            try:
                content = fp.read_bytes().decode("utf-8", errors="replace")
            except OSError:
                continue
            files.append({"path": rel, "content": content})
    files.sort(key=lambda x: x["path"])
    return files


def safe_repo_file(repo: Path, rel_path: str) -> Path:
    clean = rel_path.replace("\\", "/").lstrip("/")
    if not clean or clean == ".minigit" or clean.startswith(".minigit/"):
        raise ValueError("Invalid or protected path")
    target = (repo / clean).resolve()
    if repo.resolve() not in target.parents:
        raise ValueError("Path escapes repository root")
    return target


def list_all_objects(repo: Path) -> list[str]:
    objs = []
    obj_dir = repo / ".minigit" / "objects"
    if not obj_dir.exists():
        return objs
    for sub in sorted(obj_dir.iterdir()):
        if sub.is_dir() and len(sub.name) == 2:
            for item in sorted(sub.iterdir()):
                if len(item.name) == 62:
                    objs.append(sub.name + item.name)
    return objs


def compute_status(repo: Path, index: dict[str, dict], head_commit: str | None) -> dict:
    head_map: dict[str, str] = {}
    if head_commit:
        c = parse_commit(repo, head_commit)
        head_map = flatten_tree(repo, c["tree"])

    staged_added = sorted(p for p in index if p not in head_map)
    staged_modified = sorted(p for p in index if p in head_map and index[p]["hash"] != head_map[p])
    staged_deleted = sorted(p for p in head_map if p not in index)

    wt_files = {wf["path"] for wf in list_working_files(repo)}
    modified = []
    untracked = []
    for p in sorted(wt_files):
        if p not in index:
            untracked.append(p)
        else:
            h, _ = sha256_obj("blob", (repo / p).read_bytes())
            if h != index[p]["hash"]:
                modified.append(p)
    deleted = sorted(p for p in index if p not in wt_files)
    return {
        "staged_added": staged_added,
        "staged_modified": staged_modified,
        "staged_deleted": staged_deleted,
        "modified": modified,
        "deleted": deleted,
        "untracked": untracked,
    }


def export_state(repo: Path, cmd_res: dict) -> dict:
    initialized = (repo / ".minigit").is_dir()
    if not initialized:
        return {
            "command_result": cmd_res,
            "repo_root": str(repo),
            "repo_initialized": False,
            "working_files": list_working_files(repo),
        }

    detached, ref, head_commit = read_head(repo)
    current_branch = ref[len("refs/heads/") :] if (not detached and ref and ref.startswith("refs/heads/")) else None

    branches = []
    heads_dir = repo / ".minigit" / "refs" / "heads"
    if heads_dir.exists():
        for bf in sorted(heads_dir.iterdir()):
            if bf.is_file():
                branches.append({
                    "name": bf.name,
                    "commit": bf.read_text(encoding="utf-8").strip(),
                    "is_current": bf.name == current_branch,
                })

    commits = []
    trees = []
    blobs = []
    for h in list_all_objects(repo):
        t, data = read_object(repo, h)
        if t == "commit":
            commits.append(parse_commit(repo, h))
        elif t == "tree":
            trees.append({"hash": h, "short_hash": h[:12], "entries": parse_tree(repo, h)})
        elif t == "blob":
            blobs.append({"hash": h, "short_hash": h[:12], "size": len(data)})
    commits.sort(key=lambda c: (-c["timestamp"], c["hash"]))

    index = load_index(repo)
    index_list = [
        {**index[p], "short_hash": index[p]["hash"][:12]}
        for p in sorted(index)
    ]

    return {
        "command_result": cmd_res,
        "repo_root": str(repo),
        "repo_initialized": True,
        "head": {"detached": detached, "ref": ref, "commit": head_commit},
        "branches": branches,
        "commits": commits,
        "trees": trees,
        "blobs": blobs,
        "index": index_list,
        "status": compute_status(repo, index, head_commit),
        "working_files": list_working_files(repo),
    }


def cmd_init(repo: Path) -> dict:
    if (repo / ".minigit").is_dir():
        return {"ok": False, "status_code": -3, "command": "init", "message": "Repository already initialized", "commit_hash": None, "lca_hash": None, "conflicts": []}
    for sub in (".minigit/objects", ".minigit/refs/heads", ".minigit/tmp"):
        (repo / sub).mkdir(parents=True, exist_ok=True)
    write_head_sym(repo, "main")
    save_index(repo, {})
    return {"ok": True, "status_code": 0, "command": "init", "message": f"Initialized empty MiniGit repository in {repo / '.minigit'}", "commit_hash": None, "lca_hash": None, "conflicts": []}


def cmd_add(repo: Path, paths: list[str]) -> dict:
    index = load_index(repo)
    wt = {wf["path"] for wf in list_working_files(repo)}
    staged = 0
    for p in paths or ["."]:
        if p == ".":
            for rel in sorted(wt):
                fp = repo / rel
                data = fp.read_bytes()
                h = write_object(repo, "blob", data)
                st = fp.stat()
                index[rel] = {"path": rel, "hash": h, "size": len(data), "mtime": int(st.st_mtime)}
                staged += 1
            for rel in list(index.keys()):
                if rel not in wt:
                    del index[rel]
                    staged += 1
        else:
            fp = safe_repo_file(repo, p)
            if not fp.exists():
                if p in index:
                    del index[p]
                    staged += 1
                else:
                    return {"ok": False, "status_code": -4, "command": "add", "message": f"Path not found: {p}", "commit_hash": None, "lca_hash": None, "conflicts": []}
            else:
                data = fp.read_bytes()
                h = write_object(repo, "blob", data)
                st = fp.stat()
                index[p] = {"path": p, "hash": h, "size": len(data), "mtime": int(st.st_mtime)}
                staged += 1
    save_index(repo, index)
    return {"ok": True, "status_code": 0, "command": "add", "message": f"Staged {staged} path(s)", "commit_hash": None, "lca_hash": None, "conflicts": []}


def cmd_rm(repo: Path, paths: list[str]) -> dict:
    index = load_index(repo)
    removed = 0
    for p in paths:
        if p in index:
            del index[p]
            removed += 1
        else:
            return {"ok": False, "status_code": -4, "command": "rm", "message": f"Path not in index: {p}", "commit_hash": None, "lca_hash": None, "conflicts": []}
    save_index(repo, index)
    return {"ok": True, "status_code": 0, "command": "rm", "message": f"Removed {removed} path(s) from index", "commit_hash": None, "lca_hash": None, "conflicts": []}


def cmd_commit(repo: Path, message: str, author: str = "MiniGit User", ts: int | None = None) -> dict:
    if not message.strip():
        return {"ok": False, "status_code": -1, "command": "commit", "message": "Commit message cannot be empty", "commit_hash": None, "lca_hash": None, "conflicts": []}
    index = load_index(repo)
    _, _, head_commit = read_head(repo)
    if not head_commit and not index:
        return {"ok": False, "status_code": -1, "command": "commit", "message": "Nothing staged for initial commit", "commit_hash": None, "lca_hash": None, "conflicts": []}
    tree_h = build_merkle_from_index(repo, index)
    if head_commit and parse_commit(repo, head_commit)["tree"] == tree_h:
        return {"ok": False, "status_code": -1, "command": "commit", "message": "Nothing to commit, working tree clean", "commit_hash": None, "lca_hash": None, "conflicts": []}
    parents = [head_commit] if head_commit else []
    ch = write_commit(repo, tree_h, parents, author, message, ts)
    advance_head(repo, ch)
    return {"ok": True, "status_code": 0, "command": "commit", "message": f"Committed {ch[:12]}: {message}", "commit_hash": ch, "lca_hash": None, "conflicts": []}


def cmd_branch_create(repo: Path, name: str) -> dict:
    if not name or name in ("HEAD", ".", ".."):
        return {"ok": False, "status_code": -1, "command": "branch", "message": f"Invalid branch name: {name}", "commit_hash": None, "lca_hash": None, "conflicts": []}
    bf = repo / ".minigit" / "refs" / "heads" / name
    if bf.exists():
        return {"ok": False, "status_code": -3, "command": "branch", "message": f"Branch '{name}' already exists", "commit_hash": None, "lca_hash": None, "conflicts": []}
    _, _, head_commit = read_head(repo)
    if not head_commit:
        return {"ok": False, "status_code": -4, "command": "branch", "message": "Cannot create branch before initial commit", "commit_hash": None, "lca_hash": None, "conflicts": []}
    bf.write_text(f"{head_commit}\n", encoding="utf-8")
    return {"ok": True, "status_code": 0, "command": "branch", "message": f"Created branch '{name}' at {head_commit[:12]}", "commit_hash": head_commit, "lca_hash": None, "conflicts": []}


def cmd_branch_delete(repo: Path, name: str) -> dict:
    detached, ref, _ = read_head(repo)
    if not detached and ref == f"refs/heads/{name}":
        return {"ok": False, "status_code": -1, "command": "branch", "message": f"Cannot delete currently checked out branch '{name}'", "commit_hash": None, "lca_hash": None, "conflicts": []}
    bf = repo / ".minigit" / "refs" / "heads" / name
    if not bf.exists():
        return {"ok": False, "status_code": -4, "command": "branch", "message": f"Branch '{name}' not found", "commit_hash": None, "lca_hash": None, "conflicts": []}
    bf.unlink()
    return {"ok": True, "status_code": 0, "command": "branch", "message": f"Deleted branch '{name}'", "commit_hash": None, "lca_hash": None, "conflicts": []}


def resolve_target(repo: Path, target: str) -> tuple[str | None, bool]:
    bf = repo / ".minigit" / "refs" / "heads" / target
    if bf.exists():
        return bf.read_text(encoding="utf-8").strip(), True
    for h in list_all_objects(repo):
        if h.startswith(target):
            t, _ = read_object(repo, h)
            if t == "commit":
                return h, False
    return None, False


def restore_tree(repo: Path, tree_h: str) -> None:
    target_map = flatten_tree(repo, tree_h)
    for wf in list_working_files(repo):
        if wf["path"] not in target_map:
            (repo / wf["path"]).unlink()
    new_idx: dict[str, dict] = {}
    for rel, bh in target_map.items():
        _, data = read_object(repo, bh)
        fp = repo / rel
        fp.parent.mkdir(parents=True, exist_ok=True)
        fp.write_bytes(data)
        st = fp.stat()
        new_idx[rel] = {"path": rel, "hash": bh, "size": len(data), "mtime": int(st.st_mtime)}
    save_index(repo, new_idx)


def cmd_checkout(repo: Path, target: str, force: bool = False) -> dict:
    th, is_branch = resolve_target(repo, target)
    if not th:
        return {"ok": False, "status_code": -4, "command": "checkout", "message": f"Target '{target}' not found", "commit_hash": None, "lca_hash": None, "conflicts": []}
    index = load_index(repo)
    _, _, head_commit = read_head(repo)
    st = compute_status(repo, index, head_commit)
    if not force and (st["modified"] or st["deleted"]):
        return {"ok": False, "status_code": -9, "command": "checkout", "message": "Uncommitted changes would be overwritten (use --force to override)", "commit_hash": None, "lca_hash": None, "conflicts": []}
    c = parse_commit(repo, th)
    restore_tree(repo, c["tree"])
    if is_branch:
        write_head_sym(repo, target)
        msg = f"Switched to branch '{target}' ({th[:12]})"
    else:
        write_head_detached(repo, th)
        msg = f"HEAD detached at {th[:12]}"
    return {"ok": True, "status_code": 0, "command": "checkout", "message": msg, "commit_hash": th, "lca_hash": None, "conflicts": []}


def find_lca(repo: Path, a: str, b: str) -> str | None:
    commits = {h: parse_commit(repo, h) for h in list_all_objects(repo) if read_object(repo, h)[0] == "commit"}

    def bfs(start: str) -> dict[str, int]:
        dist = {start: 0}
        q = deque([start])
        while q:
            cur = q.popleft()
            for p in commits.get(cur, {}).get("parents", []):
                if p not in dist:
                    dist[p] = dist[cur] + 1
                    q.append(p)
        return dist

    da, db = bfs(a), bfs(b)
    common = [h for h in da if h in db]
    if not common:
        return None
    common.sort(key=lambda h: (da[h] + db[h], h))
    return common[0]


def cmd_merge(repo: Path, target: str, author: str = "MiniGit User") -> dict:
    _, _, ours = read_head(repo)
    if not ours:
        return {"ok": False, "status_code": -4, "command": "merge", "message": "Cannot merge into unborn HEAD", "commit_hash": None, "lca_hash": None, "conflicts": []}
    theirs, _ = resolve_target(repo, target)
    if not theirs:
        return {"ok": False, "status_code": -4, "command": "merge", "message": f"Merge target '{target}' not found", "commit_hash": None, "lca_hash": None, "conflicts": []}
    lca = find_lca(repo, ours, theirs)
    if not lca:
        return {"ok": False, "status_code": -4, "command": "merge", "message": "No common ancestor (LCA) found", "commit_hash": None, "lca_hash": None, "conflicts": []}
    if lca == theirs:
        return {"ok": True, "status_code": 0, "command": "merge", "message": "Already up to date", "commit_hash": ours, "lca_hash": lca, "conflicts": []}
    if lca == ours:
        restore_tree(repo, parse_commit(repo, theirs)["tree"])
        advance_head(repo, theirs)
        return {"ok": True, "status_code": 0, "command": "merge", "message": f"Fast-forward merge to {theirs[:12]}", "commit_hash": theirs, "lca_hash": lca, "conflicts": []}

    base_map = flatten_tree(repo, parse_commit(repo, lca)["tree"])
    ours_map = flatten_tree(repo, parse_commit(repo, ours)["tree"])
    theirs_map = flatten_tree(repo, parse_commit(repo, theirs)["tree"])
    conflicts = []
    new_idx: dict[str, dict] = {}
    for p in sorted(set(base_map) | set(ours_map) | set(theirs_map)):
        bh, oh, th = base_map.get(p), ours_map.get(p), theirs_map.get(p)
        if oh == th:
            chosen = oh
        elif oh == bh:
            chosen = th
        elif th == bh:
            chosen = oh
        else:
            conflicts.append(p)
            od = read_object(repo, oh)[1].decode("utf-8", errors="replace") if oh else ""
            td = read_object(repo, th)[1].decode("utf-8", errors="replace") if th else ""
            fp = repo / p
            fp.parent.mkdir(parents=True, exist_ok=True)
            fp.write_text(f"<<<<<<< HEAD\n{od}\n=======\n{td}\n>>>>>>> {target}\n", encoding="utf-8")
            continue
        fp = repo / p
        if chosen is None:
            if fp.exists():
                fp.unlink()
        else:
            _, data = read_object(repo, chosen)
            fp.parent.mkdir(parents=True, exist_ok=True)
            fp.write_bytes(data)
            st = fp.stat()
            new_idx[p] = {"path": p, "hash": chosen, "size": len(data), "mtime": int(st.st_mtime)}

    save_index(repo, new_idx)
    if conflicts:
        return {"ok": False, "status_code": -8, "command": "merge", "message": f"Merge conflict in {len(conflicts)} file(s); resolve conflicts and commit", "commit_hash": None, "lca_hash": lca, "conflicts": conflicts}

    merged_tree = build_merkle_from_index(repo, new_idx)
    mc = write_commit(repo, merged_tree, [ours, theirs], author, f"Merge '{target}' into HEAD")
    advance_head(repo, mc)
    return {"ok": True, "status_code": 0, "command": "merge", "message": f"Merged '{target}' (LCA {lca[:12]}) -> {mc[:12]}", "commit_hash": mc, "lca_hash": lca, "conflicts": []}


def ensure_demo_repo() -> Path:
    repo = TMP_ROOT
    if (repo / ".minigit").is_dir():
        return repo
    repo.mkdir(parents=True, exist_ok=True)
    cmd_init(repo)
    base_ts = int(time.time()) - 300
    (repo / "main.py").write_text('from merkle import MerkleTree\nfrom dag import CommitGraph\n\nprint("Mini Git engine online")\n', encoding="utf-8")
    (repo / "dag.js").write_text("export class CommitGraph {\n  constructor() { this.commits = new Map(); }\n}\n", encoding="utf-8")
    (repo / "README.md").write_text("# Mini Git\n\n- Commit history is a DAG.\n- Files are SHA-256 blobs.\n", encoding="utf-8")
    cmd_add(repo, ["."])
    cmd_commit(repo, "init: core merkle hasher", "Soham", ts=base_ts)

    cmd_branch_create(repo, "feat")
    cmd_checkout(repo, "feat")
    (repo / "lca.c").write_text("// BFS Lowest Common Ancestor\nint find_lca(const char *a, const char *b) { return 0; }\n", encoding="utf-8")
    cmd_add(repo, ["."])
    cmd_commit(repo, "feat: add bfs lca tracer", "Teammate", ts=base_ts + 60)

    cmd_checkout(repo, "main")
    (repo / "main.py").write_text('from merkle import MerkleTree\nfrom dag import CommitGraph\n\nprint("Mini Git engine online v2")\n', encoding="utf-8")
    cmd_add(repo, ["."])
    cmd_commit(repo, "chore: update main entrypoint", "Soham", ts=base_ts + 120)
    return repo


class handler(BaseHTTPRequestHandler):
    def _send_json(self, code: int, payload: dict) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _read_json(self) -> dict:
        length = int(self.headers.get("Content-Length", "0"))
        if length <= 0:
            return {}
        return json.loads(self.rfile.read(length).decode("utf-8"))

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        repo = ensure_demo_repo()
        if parsed.path == "/api/state":
            res = {"ok": True, "status_code": 0, "command": "state", "message": "Repository state exported", "commit_hash": None, "lca_hash": None, "conflicts": []}
            self._send_json(HTTPStatus.OK, export_state(repo, res))
            return
        self._send_json(HTTPStatus.NOT_FOUND, {"error": "Unknown endpoint"})

    def do_POST(self) -> None:
        parsed = urlparse(self.path)
        repo = ensure_demo_repo()
        try:
            body = self._read_json()
        except Exception as exc:
            self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"Invalid JSON: {exc}"})
            return

        if parsed.path == "/api/init":
            res = cmd_init(repo)
        elif parsed.path in ("/api/file/save", "/api/file/create"):
            try:
                fp = safe_repo_file(repo, body.get("path", ""))
                fp.parent.mkdir(parents=True, exist_ok=True)
                fp.write_text(body.get("content", ""), encoding="utf-8")
                res = {"ok": True, "status_code": 0, "command": "save", "message": f"Saved {body.get('path')}", "commit_hash": None, "lca_hash": None, "conflicts": []}
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})
                return
        elif parsed.path == "/api/file/delete":
            try:
                fp = safe_repo_file(repo, body.get("path", ""))
                if not fp.is_file():
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"File not found: {body.get('path')}"})
                    return
                fp.unlink()
                res = {"ok": True, "status_code": 0, "command": "rm-file", "message": f"Deleted {body.get('path')} from working tree", "commit_hash": None, "lca_hash": None, "conflicts": []}
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})
                return
        elif parsed.path == "/api/add":
            res = cmd_add(repo, body.get("paths") or ["."])
        elif parsed.path == "/api/rm":
            res = cmd_rm(repo, body.get("paths") or [])
        elif parsed.path == "/api/commit":
            res = cmd_commit(repo, body.get("message", ""), body.get("author", "MiniGit User"))
        elif parsed.path == "/api/branch":
            res = cmd_branch_create(repo, (body.get("name") or "").strip())
        elif parsed.path == "/api/branch/delete":
            res = cmd_branch_delete(repo, (body.get("name") or "").strip())
        elif parsed.path == "/api/checkout":
            res = cmd_checkout(repo, (body.get("target") or "").strip(), bool(body.get("force")))
        elif parsed.path == "/api/merge":
            res = cmd_merge(repo, (body.get("target") or "").strip(), body.get("author", "MiniGit User"))
        else:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "Unknown endpoint"})
            return

        payload = export_state(repo, res)
        self._send_json(HTTPStatus.OK if res["ok"] else HTTPStatus.BAD_REQUEST, payload)
