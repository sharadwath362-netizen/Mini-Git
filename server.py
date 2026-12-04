#!/usr/bin/env python3
"""
Mini Git Local Bridge Server
Serves web/index.html and forwards API requests to minigit.exe --json.
Zero external dependencies (Python 3 standard library only).
"""

import json
import os
import subprocess
import sys
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

BASE_DIR = Path(__file__).resolve().parent
WEB_DIR = BASE_DIR / "web"
MINIGIT_EXE = BASE_DIR / "minigit.exe"
DEFAULT_REPO = BASE_DIR / "demo_repo"
DEFAULT_PORT = int(os.environ.get("MINIGIT_PORT", "8765"))


def run_minigit(repo_dir: Path, args: list[str]) -> tuple[int, dict]:
    """Run minigit.exe --repo <repo_dir> --json <args...> and return (exit_code, parsed_json)."""
    if not MINIGIT_EXE.exists():
        return 1, {
            "command_result": {
                "ok": False,
                "status_code": -5,
                "command": args[0] if args else "unknown",
                "message": f"minigit.exe not found at {MINIGIT_EXE}. Run mingw32-make first.",
                "commit_hash": None,
                "lca_hash": None,
                "conflicts": [],
            },
            "repo_root": str(repo_dir),
            "repo_initialized": False,
        }

    cmd = [str(MINIGIT_EXE), "--repo", str(repo_dir), "--json", *args]
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    raw = proc.stdout.strip()
    try:
        data = json.loads(raw) if raw else {}
    except json.JSONDecodeError:
        data = {
            "command_result": {
                "ok": False,
                "status_code": -5,
                "command": args[0] if args else "unknown",
                "message": proc.stderr.strip() or raw or "Invalid JSON from minigit.exe",
                "commit_hash": None,
                "lca_hash": None,
                "conflicts": [],
            },
            "repo_root": str(repo_dir),
            "repo_initialized": False,
        }
    return proc.returncode, data


def list_working_files(repo_dir: Path) -> list[dict]:
    """Read all non-.minigit text files in repo_dir for the Studio Editor."""
    files = []
    if not repo_dir.exists() or not repo_dir.is_dir():
        return files
    for root, dirs, filenames in os.walk(repo_dir):
        dirs[:] = sorted(d for d in dirs if d != ".minigit")
        for fname in sorted(filenames):
            fpath = Path(root) / fname
            rel = fpath.relative_to(repo_dir).as_posix()
            try:
                content = fpath.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            files.append({"path": rel, "content": content})
    files.sort(key=lambda x: x["path"])
    return files


def safe_repo_file(repo_dir: Path, rel_path: str) -> Path:
    """Resolve rel_path safely inside repo_dir, rejecting traversal or .minigit access."""
    clean = rel_path.replace("\\", "/").lstrip("/")
    if not clean or clean.startswith(".minigit/") or clean == ".minigit":
        raise ValueError("Invalid or protected path")
    target = (repo_dir / clean).resolve()
    repo_resolved = repo_dir.resolve()
    if repo_resolved not in target.parents:
        raise ValueError("Path escapes repository root")
    return target


def ensure_demo_repo() -> None:
    """Seed demo_repo on first run so the GUI opens with a live multi-branch DAG."""
    if (DEFAULT_REPO / ".minigit").is_dir():
        return
    DEFAULT_REPO.mkdir(parents=True, exist_ok=True)
    run_minigit(DEFAULT_REPO, ["init", str(DEFAULT_REPO)])

    (DEFAULT_REPO / "main.py").write_text(
        'from merkle import MerkleTree\n'
        'from dag import CommitGraph\n\n'
        'repo = CommitGraph()\n'
        'tree = MerkleTree()\n\n'
        'def commit(message, parent=None):\n'
        '    root = tree.root_hash()\n'
        '    return repo.create_commit(message=message, root_hash=root, parent=parent)\n\n'
        'print("Mini Git engine online")\n',
        encoding="utf-8",
    )
    (DEFAULT_REPO / "dag.js").write_text(
        'export class CommitGraph {\n'
        '  constructor() {\n'
        '    this.commits = new Map();\n'
        '    this.head = null;\n'
        '  }\n\n'
        '  parents(sha) {\n'
        '    return this.commits.get(sha)?.parents ?? [];\n'
        '  }\n'
        '}\n',
        encoding="utf-8",
    )
    (DEFAULT_REPO / "README.md").write_text(
        "# Mini Git\n\n"
        "- Commit history is a Directed Acyclic Graph.\n"
        "- File content is addressed by SHA-256 hashes.\n"
        "- Merkle roots identify complete snapshots.\n"
        "- Three-way merges use the Lowest Common Ancestor.\n",
        encoding="utf-8",
    )
    run_minigit(DEFAULT_REPO, ["add", "."])
    run_minigit(DEFAULT_REPO, ["commit", "-m", "init: core merkle hasher", "--author", "Soham"])

    run_minigit(DEFAULT_REPO, ["branch", "feat"])
    run_minigit(DEFAULT_REPO, ["checkout", "feat"])
    (DEFAULT_REPO / "lca.c").write_text(
        "// BFS Lowest Common Ancestor\n"
        "int find_lca(const char *a, const char *b) { return 0; }\n",
        encoding="utf-8",
    )
    run_minigit(DEFAULT_REPO, ["add", "."])
    run_minigit(DEFAULT_REPO, ["commit", "-m", "feat: add bfs lca tracer", "--author", "Teammate"])

    run_minigit(DEFAULT_REPO, ["checkout", "main"])
    (DEFAULT_REPO / "main.py").write_text(
        'from merkle import MerkleTree\n'
        'from dag import CommitGraph\n\n'
        'repo = CommitGraph()\n'
        'tree = MerkleTree()\n\n'
        'def commit(message, parent=None):\n'
        '    root = tree.root_hash()\n'
        '    return repo.create_commit(message=message, root_hash=root, parent=parent)\n\n'
        'print("Mini Git engine online v2")\n',
        encoding="utf-8",
    )
    run_minigit(DEFAULT_REPO, ["add", "."])
    run_minigit(DEFAULT_REPO, ["commit", "-m", "chore: update main entrypoint", "--author", "Soham"])


def resolve_repo_param(raw_repo: str | None) -> Path:
    if not raw_repo or not raw_repo.strip():
        return DEFAULT_REPO
    p = Path(raw_repo.strip())
    return p if p.is_absolute() else (BASE_DIR / p).resolve()


class MiniGitHandler(BaseHTTPRequestHandler):
    def log_message(self, format: str, *args) -> None:
        sys.stderr.write(f"[minigit-server] {self.address_string()} - {format % args}\n")

    def _send_json(self, code: int, payload: dict) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _read_json_body(self) -> dict:
        length = int(self.headers.get("Content-Length", "0"))
        if length <= 0:
            return {}
        raw = self.rfile.read(length)
        return json.loads(raw.decode("utf-8"))

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        if parsed.path in ("/", "/index.html"):
            index_file = WEB_DIR / "index.html"
            if not index_file.exists():
                self.send_error(HTTPStatus.NOT_FOUND, "web/index.html not found")
                return
            data = index_file.read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if parsed.path.startswith("/css/") or parsed.path.startswith("/js/"):
            rel = parsed.path.lstrip("/")
            target = (WEB_DIR / rel).resolve()
            if WEB_DIR.resolve() not in target.parents or not target.is_file():
                self.send_error(HTTPStatus.NOT_FOUND, "Static asset not found")
                return
            ctype = "text/css; charset=utf-8" if rel.endswith(".css") else "application/javascript; charset=utf-8"
            data = target.read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)
            return

        if parsed.path == "/api/state":
            qs = parse_qs(parsed.query)
            repo_dir = resolve_repo_param(qs.get("repo", [None])[0])
            code, payload = run_minigit(repo_dir, ["state"])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        self.send_error(HTTPStatus.NOT_FOUND, "Unknown endpoint")

    def do_POST(self) -> None:
        parsed = urlparse(self.path)
        try:
            body = self._read_json_body()
        except Exception as exc:
            self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"Invalid JSON body: {exc}"})
            return

        repo_dir = resolve_repo_param(body.get("repo"))

        if parsed.path == "/api/init":
            repo_dir.mkdir(parents=True, exist_ok=True)
            code, payload = run_minigit(repo_dir, ["init", str(repo_dir)])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path in ("/api/file/save", "/api/file/create"):
            rel_path = body.get("path", "")
            content = body.get("content", "")
            try:
                target = safe_repo_file(repo_dir, rel_path)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(content, encoding="utf-8")
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})
                return
            _, payload = run_minigit(repo_dir, ["state"])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK, payload)
            return

        if parsed.path == "/api/file/delete":
            rel_path = body.get("path", "")
            try:
                target = safe_repo_file(repo_dir, rel_path)
                if not target.exists() or not target.is_file():
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"File not found: {rel_path}"})
                    return
                target.unlink()
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": str(exc)})
                return
            _, payload = run_minigit(repo_dir, ["state"])
            payload["working_files"] = list_working_files(repo_dir)
            payload["command_result"] = {
                "ok": True,
                "status_code": 0,
                "command": "rm-file",
                "message": f"Deleted {rel_path} from working tree",
                "commit_hash": None,
                "lca_hash": None,
                "conflicts": [],
            }
            self._send_json(HTTPStatus.OK, payload)
            return

        if parsed.path == "/api/add":
            paths = body.get("paths") or ["."]
            code, payload = run_minigit(repo_dir, ["add", *paths])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/rm":
            paths = body.get("paths") or []
            code, payload = run_minigit(repo_dir, ["rm", *paths])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/commit":
            msg = body.get("message", "")
            author = body.get("author", "MiniGit User")
            args = ["commit", "-m", msg, "--author", author]
            if body.get("allow_empty"):
                args.append("--allow-empty")
            code, payload = run_minigit(repo_dir, args)
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/branch":
            name = body.get("name", "").strip()
            code, payload = run_minigit(repo_dir, ["branch", name])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/branch/delete":
            name = body.get("name", "").strip()
            code, payload = run_minigit(repo_dir, ["branch", "-d", name])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/checkout":
            target = body.get("target", "").strip()
            args = ["checkout", target]
            if body.get("force"):
                args.append("--force")
            code, payload = run_minigit(repo_dir, args)
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        if parsed.path == "/api/merge":
            target = body.get("target", "").strip()
            author = body.get("author", "MiniGit User")
            code, payload = run_minigit(repo_dir, ["merge", target, "--author", author])
            payload["working_files"] = list_working_files(repo_dir)
            self._send_json(HTTPStatus.OK if code == 0 else HTTPStatus.BAD_REQUEST, payload)
            return

        self.send_error(HTTPStatus.NOT_FOUND, "Unknown endpoint")


def main() -> None:
    ensure_demo_repo()
    server = ThreadingHTTPServer(("127.0.0.1", DEFAULT_PORT), MiniGitHandler)
    print(f"Mini Git UI + C11 Backend running at http://127.0.0.1:{DEFAULT_PORT}")
    print(f"Default repository: {DEFAULT_REPO}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down...")
        server.server_close()


if __name__ == "__main__":
    main()
