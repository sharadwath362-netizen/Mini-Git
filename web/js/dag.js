// Commit DAG, Merkle Tree Inspector, Storage Meter & LCA Arena
const $ = (s) => document.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

export function computeDagLayout(commits, W = 420, H = 360) {
  if (!commits || !commits.length) return [];
  const byHash = new Map(commits.map((c) => [c.hash, c]));
  const chrono = [...commits].sort((a, b) => a.timestamp - b.timestamp || a.hash.localeCompare(b.hash));
  const laneOf = new Map();
  const depthOf = new Map();
  let nextLane = 0;

  chrono.forEach((c) => {
    const p0 = c.parents[0] ? byHash.get(c.parents[0]) : null;
    const d = p0 ? (depthOf.get(p0.hash) || 0) + 1 : 0;
    depthOf.set(c.hash, d);
    if (!p0) {
      laneOf.set(c.hash, nextLane++);
    } else {
      const used = [...laneOf.entries()].some(
        ([h, l]) => l === laneOf.get(p0.hash) && byHash.get(h)?.parents[0] === p0.hash
      );
      laneOf.set(c.hash, used ? nextLane++ : laneOf.get(p0.hash));
    }
  });

  const maxD = Math.max(1, ...depthOf.values());
  const maxL = Math.max(1, nextLane);
  const padX = 52, padTop = 92, padBot = 52;
  return chrono.map((c) => {
    const d = depthOf.get(c.hash) || 0;
    const l = laneOf.get(c.hash) || 0;
    const x = padX + (d / maxD) * Math.max(80, W - padX * 2);
    const y = maxL === 1 ? (H + padTop - padBot) / 2 : padTop + (l / (maxL - 1)) * Math.max(80, H - padTop - padBot);
    return { ...c, x, y };
  });
}

export function drawDag(repoState, selectedCommitHash, onSelectCommit, onCheckoutBranch) {
  const svg = $('#dagSvg'), dagEl = $('#dag');
  if (!svg || !dagEl) return;
  $$('.branch,.head', dagEl).forEach((el) => el.remove());

  const W = dagEl.clientWidth || 420;
  const H = dagEl.clientHeight || 360;
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`);

  const commits = (repoState && repoState.commits) || [];
  $('#dagCount').textContent = commits.length + ' commit' + (commits.length === 1 ? '' : 's');
  const laid = computeDagLayout(commits, W, H);
  const pos = new Map(laid.map((c) => [c.hash, c]));
  svg.innerHTML = '';

  laid.forEach((c) => {
    c.parents.forEach((ph, pi) => {
      const p = pos.get(ph);
      if (!p) return;
      const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
      const mx = (p.x + c.x) / 2;
      path.setAttribute('d', `M${p.x} ${p.y} C${mx} ${p.y} ${mx} ${c.y} ${c.x} ${c.y}`);
      path.setAttribute('class', 'dag-edge' + (pi === 0 ? ' live' : ''));
      svg.appendChild(path);
    });
  });

  const headCommit = repoState?.head?.commit;
  laid.forEach((c) => {
    const isMerge = c.parents.length >= 2;
    const isSel = c.hash === selectedCommitHash;
    const isHead = c.hash === headCommit;
    const g = document.createElementNS('http://www.w3.org/2000/svg', 'g');
    const stroke = isSel ? '#d8ff3e' : isMerge ? '#a78bfa' : isHead ? '#49f3a6' : 'rgba(255,255,255,.28)';
    const fill = isMerge ? '#d9d0ff' : '#cffff0';
    g.innerHTML =
      `<circle cx="${c.x}" cy="${c.y}" r="${isSel ? 14 : 11}" fill="#07090c" stroke="${stroke}" stroke-width="${isSel ? 2 : 1.4}"/>` +
      `<circle cx="${c.x}" cy="${c.y}" r="3.5" fill="${fill}"/>` +
      `<text x="${c.x - 18}" y="${c.y + 25}" fill="#8b94a3" font-size="8" font-family="JetBrains Mono">${c.short_hash.slice(0, 7)}</text>`;
    g.style.cursor = 'pointer';
    g.onclick = () => onSelectCommit(c);
    svg.appendChild(g);
  });

  const branches = repoState?.branches || [];
  const branchGroups = new Map();
  branches.forEach((b) => {
    if (!branchGroups.has(b.commit)) branchGroups.set(b.commit, []);
    branchGroups.get(b.commit).push(b);
  });
  branchGroups.forEach((blist, chash) => {
    const p = pos.get(chash);
    if (!p) return;
    blist.forEach((b, idx) => {
      const pill = document.createElement('div');
      pill.className = 'branch';
      pill.textContent = (b.is_current ? '* ' : '') + b.name;
      pill.style.left = p.x + 'px';
      pill.style.top = (p.y - 18 - idx * 22) + 'px';
      pill.title = 'Click to checkout ' + b.name;
      pill.onclick = () => onCheckoutBranch(b.name);
      dagEl.appendChild(pill);
    });
  });

  if (headCommit && pos.has(headCommit)) {
    const p = pos.get(headCommit);
    const hp = document.createElement('div');
    hp.className = 'head';
    hp.textContent = repoState.head.detached ? 'HEAD (detached)' : 'HEAD';
    hp.style.left = p.x + 'px';
    hp.style.top = (p.y + 24) + 'px';
    dagEl.appendChild(hp);
  }
}

export function renderTree(repoState, treeHash, shortCommit = '') {
  const t = $('#tree');
  if (!t) return;
  if (!repoState || !treeHash) {
    t.innerHTML = '<div style="color:#555d69;font:600 8px JetBrains Mono;padding:12px">No Merkle tree snapshot yet.</div>';
    return;
  }
  const treeMap = new Map((repoState.trees || []).map((tr) => [tr.hash, tr]));
  const blobMap = new Map((repoState.blobs || []).map((b) => [b.hash, b]));

  const blobRefCount = new Map();
  (repoState.trees || []).forEach((tr) => {
    (tr.entries || []).forEach((e) => {
      if (e.type === 'blob') blobRefCount.set(e.hash, (blobRefCount.get(e.hash) || 0) + 1);
    });
  });

  const rootTree = treeMap.get(treeHash);
  if (!rootTree) { t.innerHTML = ''; return; }

  const subTrees = (rootTree.entries || []).filter((e) => e.type === 'tree');
  const flatBlobs = [];
  function collect(tr, prefix = '') {
    (tr.entries || []).forEach((e) => {
      const p = prefix ? prefix + '/' + e.name : e.name;
      if (e.type === 'blob') {
        const binfo = blobMap.get(e.hash);
        const refs = blobRefCount.get(e.hash) || 1;
        flatBlobs.push({ path: p, short: e.short_hash, size: binfo ? binfo.size : 0, reused: refs > 1 });
      } else if (e.type === 'tree' && treeMap.has(e.hash)) {
        collect(treeMap.get(e.hash), p);
      }
    });
  }
  collect(rootTree);

  t.innerHTML =
    `<div class="tree-level"><div class="tree-node root"><b>root/${rootTree.short_hash.slice(0, 6)}</b><small>${shortCommit.slice(0, 7)}</small><em>MERKLE ROOT</em></div></div>` +
    (subTrees.length ? `<div class="connector"></div><div class="tree-level">${subTrees.map((s) => `<div class="tree-node"><b>${s.name}/</b><small>tree:${s.short_hash.slice(0, 6)}</small></div>`).join('')}</div>` : '') +
    `<div class="connector"></div>` +
    `<div class="blob-grid">${flatBlobs.map((b) => `<div class="blob-card ${b.reused ? 'reused' : ''}"><b>${b.path}</b><span>${b.size} B · ${b.short.slice(0, 8)}</span><em>${b.reused ? '↻ DEDUPED' : 'BLOB'}</em></div>`).join('')}</div>`;
}

export function updateStorageMeter(repoState) {
  if (!repoState) return;
  const unique = (repoState.blobs || []).length;
  let totalRefs = 0;
  (repoState.trees || []).forEach((tr) => {
    (tr.entries || []).forEach((e) => { if (e.type === 'blob') totalRefs++; });
  });
  const reused = Math.max(0, totalRefs - unique);
  const pct = totalRefs > 0 ? Math.round((reused / totalRefs) * 100) : 0;
  $('#uniqueBlobs').textContent = unique;
  $('#reusedBlobs').textContent = reused;
  $('#savedPct').textContent = pct + '%';
  $('#meterFill').style.width = Math.max(8, pct) + '%';
}

export function buildArenaFromState(repoState) {
  const body = $('#arenaBody'), svg = $('#arenaSvg');
  if (!body || !svg) return;
  $$('.arena-node', body).forEach((x) => x.remove());
  const W = body.clientWidth || 1000, H = body.clientHeight || 560;
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
  svg.innerHTML = '';

  const commits = repoState?.commits || [];
  if (commits.length >= 2) {
    const laid = computeDagLayout(commits, W, H);
    const byHash = new Map(laid.map((c) => [c.hash, c]));
    laid.forEach((c) => {
      c._ax = 100 + (c.x / W) * (W - 200);
      c._ay = 70 + (c.y / H) * (H - 170);
    });
    laid.forEach((c) => {
      c.parents.forEach((ph) => {
        const p = byHash.get(ph);
        if (!p) return;
        const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
        const x1 = p._ax, y1 = p._ay, x2 = c._ax, y2 = c._ay, mx = (x1 + x2) / 2;
        path.setAttribute('d', `M${x1} ${y1} C${mx} ${y1} ${mx} ${y2} ${x2} ${y2}`);
        path.setAttribute('class', 'arena-svg-edge');
        path.setAttribute('fill', 'none');
        path.setAttribute('stroke', 'rgba(255,255,255,.16)');
        path.setAttribute('stroke-width', '1.8');
        svg.appendChild(path);
      });
    });
    laid.forEach((c) => {
      const el = document.createElement('div');
      el.className = 'arena-node';
      el.dataset.hash = c.hash;
      el.style.left = c._ax + 'px';
      el.style.top = c._ay + 'px';
      el.innerHTML = `<div class="arena-circle"></div><b>${c.short_hash.slice(0, 7)}</b><small>${c.message.slice(0, 18)}</small>`;
      body.appendChild(el);
    });
    return;
  }

  const arenaNodes = [['A', 12, 78], ['B', 29, 58], ['C', 46, 40], ['D', 64, 25], ['E', 78, 47], ['F', 61, 67], ['G', 88, 73]];
  const pairs = [[0, 1], [1, 2], [2, 3], [3, 4], [2, 5], [5, 6], [4, 6]];
  pairs.forEach(([a, b]) => {
    const line = document.createElementNS('http://www.w3.org/2000/svg', 'line');
    line.setAttribute('x1', arenaNodes[a][1] * W / 100);
    line.setAttribute('y1', arenaNodes[a][2] * H / 100);
    line.setAttribute('x2', arenaNodes[b][1] * W / 100);
    line.setAttribute('y2', arenaNodes[b][2] * H / 100);
    line.setAttribute('class', 'arena-svg-edge');
    line.setAttribute('stroke', 'rgba(255,255,255,.16)');
    line.setAttribute('stroke-width', '1.8');
    svg.appendChild(line);
  });
  arenaNodes.forEach((n, i) => {
    const el = document.createElement('div');
    el.className = 'arena-node ' + (i === 2 ? 'lca' : '');
    el.style.left = (n[1] * W / 100) + 'px';
    el.style.top = (n[2] * H / 100) + 'px';
    el.innerHTML = `<div class="arena-circle"></div><b>${n[0]}</b><small>${i === 2 ? 'common ancestor' : 'commit ' + (i + 1)}</small>`;
    body.appendChild(el);
  });
}

export async function traceLca(repoState, speed, toast) {
  const body = $('#arenaBody'), edges = $$('.arena-svg-edge', body), nodes = $$('.arena-node', body);
  $('#arenaStatus').textContent = 'tracing · BFS walking parent pointers';
  edges.forEach((e) => { e.setAttribute('stroke', 'rgba(255,255,255,.16)'); e.setAttribute('stroke-width', '1.8'); });
  nodes.forEach((n) => n.classList.remove('lca'));

  for (let i = 0; i < edges.length; i++) {
    edges[i].setAttribute('stroke', '#49f3a6');
    edges[i].setAttribute('stroke-width', '2.6');
    await sleep(340 / speed);
  }

  let target = null;
  const commits = repoState?.commits || [], branches = repoState?.branches || [];
  if (commits.length >= 2 && branches.length >= 2) {
    const byHash = new Map(commits.map((c) => [c.hash, c]));
    const ancestors = (start) => {
      const d = new Map([[start, 0]]), q = [start];
      while (q.length) {
        const cur = q.shift(), c = byHash.get(cur);
        if (!c) continue;
        c.parents.forEach((p) => { if (!d.has(p)) { d.set(p, d.get(cur) + 1); q.push(p); } });
      }
      return d;
    };
    const d1 = ancestors(branches[0].commit), d2 = ancestors(branches[1].commit);
    let best = null, bestScore = 1e9;
    d1.forEach((v1, h) => {
      if (d2.has(h)) {
        const sc = v1 + d2.get(h);
        if (sc < bestScore) { bestScore = sc; best = h; }
      }
    });
    if (best) target = nodes.find((n) => n.dataset.hash === best);
  }
  if (!target) target = nodes.find((n) => n.querySelector('b')?.textContent === 'C') || nodes[0];

  if (target) {
    target.classList.add('lca');
    const r = target.getBoundingClientRect(), br = body.getBoundingClientRect(), shock = $('#shock');
    shock.style.left = (r.left - br.left + r.width / 2) + 'px';
    shock.style.top = (r.top - br.top + r.height / 2) + 'px';
    shock.animate(
      [{ transform: 'translate(-50%,-50%) scale(0)', opacity: 0 }, { transform: 'translate(-50%,-50%) scale(1)', opacity: 0.95 }, { transform: 'translate(-50%,-50%) scale(9)', opacity: 0 }],
      { duration: 700, easing: 'cubic-bezier(.22,1,.36,1)' }
    );
    const label = target.querySelector('b')?.textContent || 'LCA';
    $('#arenaStatus').textContent = `resolved · ${label} is the lowest common ancestor`;
    toast(`LCA resolved · ${label}`);
  }
}
