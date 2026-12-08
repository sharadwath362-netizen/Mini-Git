import { apiGet, apiPost } from './api.js';

/* ================= STATE & OFFLINE FALLBACK ================= */
const hx = (s) => {
  let o = '';
  for (let i = 0; i < 4; i++) {
    let a = 0xdeadbeef ^ (i * 977 + 13), b = 0x41c6ce57 ^ (i * 977 + 13);
    for (let j = 0; j < s.length; j++) {
      const c = s.charCodeAt(j);
      a = Math.imul(a ^ c, 2654435761);
      b = Math.imul(b ^ c, 1597334677);
    }
    a = Math.imul(a ^ (a >>> 16), 2246822507) ^ Math.imul(b ^ (b >>> 13), 3266489909);
    b = Math.imul(b ^ (b >>> 16), 2246822507) ^ Math.imul(a ^ (a >>> 13), 3266489909);
    o += (a >>> 0).toString(16).padStart(8, '0') + (b >>> 0).toString(16).padStart(8, '0');
  }
  return o;
};

const E = {
  online: false,
  B: new Map(),
  T: new Map(),
  C: new Map(),
  ord: [],
  wt: new Map(),
  ix: new Map(),
  br: new Map(),
  head: { ref: 'main', c: null },
  status: null,
  commitsList: [],
  clk: 1796200000,
};

const hc = () => (E.head.ref ? E.br.get(E.head.ref) || E.head.c || null : E.head.c);
const flat = (th) => {
  const m = new Map();
  const w = (t, p) => {
    const entries = E.T.get(t) || [];
    entries.forEach((e) => (e.type === 'tree' ? w(e.hash, p + e.name + '/') : m.set(p + e.name, e.hash)));
  };
  if (th) w(th, '');
  return m;
};
const hf = () => (hc() && E.C.get(hc()) ? flat(E.C.get(hc()).tree) : new Map());

function status() {
  if (E.online && E.status) return E.status;
  const f = hf();
  const s = { staged_added: [], staged_modified: [], staged_deleted: [], modified: [], deleted: [], untracked: [] };
  for (const [p, h] of E.ix) {
    if (!f.has(p)) s.staged_added.push(p);
    else if (f.get(p) !== h) s.staged_modified.push(p);
  }
  for (const p of f.keys()) if (!E.ix.has(p)) s.staged_deleted.push(p);
  for (const [p, h] of E.ix) {
    if (!E.wt.has(p)) s.deleted.push(p);
    else if (hx('blob ' + E.wt.get(p)) !== h) s.modified.push(p);
  }
  for (const p of E.wt.keys()) if (!E.ix.has(p)) s.untracked.push(p);
  Object.values(s).forEach((a) => a.sort());
  return s;
}

function commits() {
  if (E.online) return E.commitsList;
  const seen = new Set();
  const st = [...E.br.values(), hc()].filter(Boolean);
  while (st.length) {
    const h = st.pop();
    if (seen.has(h) || !E.C.get(h)) continue;
    seen.add(h);
    E.C.get(h).parents.forEach((p) => st.push(p));
  }
  return [...seen]
    .map((h) => ({ hash: h, short_hash: h.slice(0, 12), ...E.C.get(h) }))
    .sort((a, b) => b.timestamp - a.timestamp || E.ord.indexOf(b.hash) - E.ord.indexOf(a.hash));
}

function parseConflictMarkers(text) {
  const m = text.match(/<<<<<<<[^\n]*\n([\s\S]*?)\n=======\n([\s\S]*?)\n>>>>>>>[^\n]*/);
  if (m) return { ours: m[1], theirs: m[2] };
  return { ours: text, theirs: '' };
}

function hydrateFromBackend(data) {
  E.online = true;
  E.B = new Map((data.blobs || []).map((b) => [b.hash, { size: b.size, c: '' }]));
  E.T = new Map((data.trees || []).map((t) => [t.hash, t.entries || []]));
  E.C = new Map((data.commits || []).map((c) => [c.hash, c]));
  E.commitsList = data.commits || [];
  E.br = new Map((data.branches || []).map((b) => [b.name, b.commit]));
  E.wt = new Map((data.working_files || []).map((wf) => [wf.path, wf.content]));
  E.ix = new Map((data.index || []).map((ie) => [ie.path, ie.hash]));
  const hd = data.head || {};
  E.head = {
    ref: hd.detached ? null : (hd.ref || 'refs/heads/main').replace('refs/heads/', ''),
    c: hd.commit || null,
  };
  E.status = data.status || null;

  const cr = data.command_result || {};
  const conf = (cr.conflicts || []).map((p) => {
    const raw = E.wt.get(p) || '';
    const parsed = parseConflictMarkers(raw);
    return { p, ours: parsed.ours, theirs: parsed.theirs };
  });

  return {
    ok: !!cr.ok,
    code: cr.status_code ?? 0,
    msg: cr.message || 'Done',
    commit: cr.commit_hash || null,
    lca: cr.lca_hash || null,
    conf: conf.length ? conf : null,
  };
}

/* Offline demo fallback (only used if server.py / /api/state is unreachable) */
const bl = (c) => { const h = hx('blob ' + c); E.B.set(h, { c, size: c.length }); return h; };
const mkTree = (f) => {
  const r = {};
  for (const [p, h] of f) {
    const q = p.split('/');
    let n = r;
    q.slice(0, -1).forEach((d) => (n = n[d] = n[d] || {}));
    n[q[q.length - 1]] = h;
  }
  const w = (n) => {
    const es = Object.keys(n).sort().map((k) =>
      typeof n[k] === 'string'
        ? { mode: '100644', type: 'blob', hash: n[k], name: k }
        : { mode: '040000', type: 'tree', hash: w(n[k]), name: k }
    );
    const th = hx('tree ' + es.map((e) => e.mode + e.hash + e.name).join('|'));
    E.T.set(th, es);
    return th;
  };
  return w(r);
};
const dirtyLocal = () => {
  const s = status();
  return [s.staged_added, s.staged_modified, s.staged_deleted, s.modified, s.deleted].some((a) => a.length);
};
const resolveLocal = (r) => {
  if (E.br.has(r)) return E.br.get(r);
  if (E.C.has(r)) return r;
  if (/^[0-9a-f]{4,63}$/.test(r)) {
    const m = [...E.C.keys()].filter((k) => k.startsWith(r));
    if (m.length === 1) return m[0];
  }
  return null;
};
const restoreLocal = (h) => {
  E.wt = new Map();
  E.ix = new Map();
  for (const [p, b] of flat(E.C.get(h).tree)) {
    E.wt.set(p, E.B.get(b).c);
    E.ix.set(p, b);
  }
};
const mkCommitLocal = (m, a, ps) => {
  const t = mkTree(E.ix);
  E.clk += 60;
  const h = hx('commit ' + t + ps + E.clk + a + m);
  E.C.set(h, { tree: t, parents: ps, timestamp: E.clk, author: a, message: m });
  E.ord.push(h);
  E.head.ref ? E.br.set(E.head.ref, h) : (E.head.c = h);
  return h;
};
const lcaLocal = (a, b) => {
  const an = new Set(), q = [a];
  while (q.length) {
    const h = q.shift();
    if (an.has(h)) continue;
    an.add(h);
    q.push(...E.C.get(h).parents);
  }
  const s = new Set(), r = [b];
  while (r.length) {
    const h = r.shift();
    if (s.has(h)) continue;
    s.add(h);
    if (an.has(h)) return h;
    r.push(...E.C.get(h).parents);
  }
  return null;
};
const ok = (msg, x = {}) => ({ ok: true, code: 0, msg, ...x });
const no = (code, msg, x = {}) => ({ ok: false, code, msg, ...x });

const DemoG = {
  stage(p) { if (E.wt.has(p)) E.ix.set(p, bl(E.wt.get(p))); else E.ix.delete(p); return ok('Staged ' + p); },
  stageAll() { for (const p of E.wt.keys()) E.ix.set(p, bl(E.wt.get(p))); for (const p of [...E.ix.keys()]) if (!E.wt.has(p)) E.ix.delete(p); return ok('Staged everything (add .)'); },
  unstage(p) { const f = hf(); f.has(p) ? E.ix.set(p, f.get(p)) : E.ix.delete(p); return ok('Unstaged ' + p); },
  commit(m, a, empty) {
    if (!m.trim()) return no(-1, 'A commit needs a message');
    const t = mkTree(E.ix), same = hc() ? E.C.get(hc()).tree === t : !E.ix.size;
    if (same && !empty) return no(-1, 'Nothing to commit — stage something first');
    const h = mkCommitLocal(m.trim(), a || 'You', hc() ? [hc()] : []);
    return ok('Committed ' + h.slice(0, 12), { commit: h });
  },
  branch(n) {
    if (!/^[A-Za-z0-9_][A-Za-z0-9_.\/-]*$/.test(n)) return no(-1, 'Invalid branch name');
    if (E.br.has(n)) return no(-3, 'Branch “' + n + '” already exists');
    E.br.set(n, hc());
    return ok('Created branch “' + n + '”');
  },
  del(n) { if (n === E.head.ref) return no(-1, 'Cannot delete the current branch'); E.br.delete(n); return ok('Deleted “' + n + '”'); },
  checkout(t, force) {
    const h = resolveLocal(t);
    if (!h) return no(-4, 'Unknown branch or commit');
    if (dirtyLocal() && !force) return no(-9, 'Uncommitted changes would be overwritten');
    E.head = E.br.has(t) ? { ref: t, c: null } : { ref: null, c: h };
    restoreLocal(h);
    return ok(E.br.has(t) ? 'Switched to “' + t + '”' : 'HEAD detached at ' + h.slice(0, 7));
  },
  merge(t) {
    const th = resolveLocal(t), oh = hc();
    if (!th || !oh) return no(-4, 'Nothing to merge');
    if (dirtyLocal()) return no(-9, 'Commit or discard changes before merging');
    const l = lcaLocal(oh, th);
    if (l === th) return ok('Already up to date', { lca: l });
    if (l === oh) { E.head.ref ? E.br.set(E.head.ref, th) : (E.head.c = th); restoreLocal(th); return ok('Fast-forwarded to ' + th.slice(0, 7), { lca: l, commit: th }); }
    const bf = l ? flat(E.C.get(l).tree) : new Map(), of = hf(), tf = flat(E.C.get(th).tree), out = new Map(), cf = [];
    for (const p of new Set([...bf.keys(), ...of.keys(), ...tf.keys()])) {
      const b = bf.get(p), o = of.get(p), x = tf.get(p);
      let r;
      if (o === x) r = o;
      else if (o === b) r = x;
      else if (x === b) r = o;
      else {
        r = null;
        const oc = o ? E.B.get(o).c : '', xc = x ? E.B.get(x).c : '';
        cf.push({ p, ours: oc, theirs: xc });
        E.wt.set(p, '<<<<<<< HEAD\n' + oc + '\n=======\n' + xc + '\n>>>>>>> ' + t + '\n');
      }
      if (r) out.set(p, r);
    }
    if (cf.length) return no(-8, cf.length + ' conflict' + (cf.length > 1 ? 's' : '') + ' — resolve below, then commit', { lca: l, conf: cf });
    E.wt = new Map(); E.ix = new Map();
    for (const [p, b] of out) { E.wt.set(p, E.B.get(b).c); E.ix.set(p, b); }
    const m = mkCommitLocal('Merge “' + t + '” into HEAD', 'You', [oh, th]);
    return ok('Merged “' + t + '”', { lca: l, commit: m });
  },
  resolve(p, c) { E.wt.set(p, c); E.ix.set(p, bl(c)); return ok('Resolved ' + p); },
  edit(p) { E.wt.set(p, (E.wt.get(p) || '') + '// edited ' + new Date().toLocaleTimeString() + '\n'); return ok('Edited ' + p); },
  save(p, c) { E.wt.set(p, c); return ok('Saved ' + p); },
  create(p, c) { if (!p || E.wt.has(p)) return no(-3, 'Pick a new file name'); E.wt.set(p, c ?? ('/* ' + p + ' */\n')); return ok('Created ' + p); },
  remove(p) { E.wt.delete(p); return ok('Deleted ' + p + ' from disk'); },
};

function seedOffline() {
  const w = (p, c) => E.wt.set(p, c), cm = (m, a) => { DemoG.stageAll(); DemoG.commit(m, a); E.clk += 3000; };
  const LIC = 'MIT License\n\nPermission is hereby granted, free of charge, to any person obtaining a copy.\n';
  w('README.md', '# Mini Git\nA tiny content-addressable VCS.\n'); w('LICENSE', LIC); w('src/main.c', 'int main(void){return 0;}\n'); cm('Initial commit', 'Ada');
  w('docs/LICENSE.txt', LIC); cm('Add shared license', 'Ada');
  DemoG.branch('feat/merkle'); DemoG.checkout('feat/merkle');
  w('src/tree.c', '/* merkle tree builder */\n'); cm('Build Merkle trees from the index', 'Linus');
  DemoG.checkout('main');
}

/* ================= LIVE BACKEND ADAPTER ================= */
const G = {
  async stage(p) { return E.online ? hydrateFromBackend(await apiPost('/api/add', { paths: [p] })) : DemoG.stage(p); },
  async stageAll() { return E.online ? hydrateFromBackend(await apiPost('/api/add', { paths: ['.'] })) : DemoG.stageAll(); },
  async unstage(p) { return E.online ? hydrateFromBackend(await apiPost('/api/rm', { paths: [p] })) : DemoG.unstage(p); },
  async commit(m, a) { return E.online ? hydrateFromBackend(await apiPost('/api/commit', { message: m, author: a || 'MiniGit User' })) : DemoG.commit(m, a); },
  async branch(n) { return E.online ? hydrateFromBackend(await apiPost('/api/branch', { name: n })) : DemoG.branch(n); },
  async del(n) { return E.online ? hydrateFromBackend(await apiPost('/api/branch/delete', { name: n })) : DemoG.del(n); },
  async checkout(t, force = false) { return E.online ? hydrateFromBackend(await apiPost('/api/checkout', { target: t, force })) : DemoG.checkout(t, force); },
  async merge(t) { return E.online ? hydrateFromBackend(await apiPost('/api/merge', { target: t, author: 'MiniGit User' })) : DemoG.merge(t); },
  async resolve(p, c) {
    if (!E.online) return DemoG.resolve(p, c);
    await apiPost('/api/file/save', { path: p, content: c });
    return hydrateFromBackend(await apiPost('/api/add', { paths: [p] }));
  },
  async edit(p) {
    if (!E.online) return DemoG.edit(p);
    const next = (E.wt.get(p) || '') + '// edited ' + new Date().toLocaleTimeString() + '\n';
    const r = hydrateFromBackend(await apiPost('/api/file/save', { path: p, content: next }));
    r.msg = 'Edited ' + p;
    return r;
  },
  async save(p, content) {
    if (!E.online) return DemoG.save(p, content);
    const r = hydrateFromBackend(await apiPost('/api/file/save', { path: p, content }));
    r.msg = 'Saved ' + p;
    return r;
  },
  async create(p, content) {
    if (!E.online) return DemoG.create(p, content);
    const r = hydrateFromBackend(await apiPost('/api/file/create', { path: p, content: content ?? ('/* ' + p + ' */\n') }));
    r.msg = 'Created ' + p;
    return r;
  },
  async remove(p) { return E.online ? hydrateFromBackend(await apiPost('/api/file/delete', { path: p })) : DemoG.remove(p); },
};

/* ================= UI ================= */
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const RM = matchMedia('(prefers-reduced-motion:reduce)').matches;
const PAL = ['#ff5a36', '#b9a8ff', '#d4ff4a', '#4fd1ff', '#ffb347', '#ff7ab6'];
const hue = (h) => `hsl(${parseInt(h.slice(0, 6), 16) % 360} 78% 62%)`;
const fd = (t) => new Date(t * 1000).toLocaleDateString([], { month: 'short', day: 'numeric', year: 'numeric' });
const S = { sel: null, mn: null, lca: null, conf: [], ed: null, V: { x: 0, y: 0, k: 1 }, prev: new Set(), G: null, p: 0 };
const CH = [['top', 'Opening'], ['now', 'Now'], ['history', 'History'], ['merkle', 'Merkle'], ['dedup', 'Dedup'], ['work', 'Stage'], ['branches', 'Branches']];

let TT;
const say = (m, good = true) => {
  const t = $('#toast');
  t.textContent = m;
  t.className = 'on' + (good ? '' : ' bad');
  clearTimeout(TT);
  TT = setTimeout(() => { t.className = ''; }, 3600);
};

const curC = () => {
  const cs = commits();
  return cs.find((c) => c.hash === S.sel) || cs.find((c) => c.hash === hc()) || cs[0];
};

function confirmD(q, y) {
  return new Promise((r) => {
    const d = $('#dlg');
    $('#dq').textContent = q;
    $('#dy').textContent = y;
    $('#dy').onclick = () => { d.close(); r(true); };
    $('#dn').onclick = () => { d.close(); r(false); };
    d.oncancel = () => r(false);
    d.showModal();
  });
}

function after(r, { seal } = {}) {
  say(r.msg, r.ok);
  if (r.conf) S.conf = r.conf;
  else if (r.ok && r.commit) S.conf = [];
  S.lca = r.ok && r.lca ? r.lca : r.conf ? r.lca : null;
  if (S.lca) setTimeout(() => { S.lca = null; if (S.G) graph(true); }, 9000);
  if (r.ok && r.commit && !seal) S.sel = r.commit;
  renderAll();
  if (seal && r.ok && r.commit) {
    $('#sealh').textContent = r.commit.slice(0, 12);
    const s = $('#seal');
    s.classList.remove('go');
    void s.offsetWidth;
    s.classList.add('go');
  }
}

/* hero */
function hero() {
  const svg = $('#hsvg');
  const P = [
    ['M-60 640C300 640 520 600 800 600S1300 610 1680 560', [0.08, 0.27, 0.5, 0.74, 0.93], 0],
    ['M430 618C560 618 520 360 720 360S930 380 1040 596', [0.3, 0.62], 1],
    ['M700 600C800 600 760 780 920 780S1190 760 1270 606', [0.42, 0.72], 2],
  ];
  let h = '';
  P.forEach(([d, , i]) => { h += `<path class="hl" pathLength="1" d="${d}" stroke="${PAL[i]}" style="animation-delay:${i * 0.5}s"/>`; });
  svg.innerHTML = h;
  $$('.hl', svg).forEach((p, i) => {
    p.setAttribute('d', P[i][0]);
    const L = p.getTotalLength();
    P[i][1].forEach((f) => {
      const pt = p.getPointAtLength(L * f);
      const c = document.createElementNS('http://www.w3.org/2000/svg', 'circle');
      c.setAttribute('cx', pt.x); c.setAttribute('cy', pt.y); c.setAttribute('r', i ? 9 : 12);
      c.setAttribute('fill', '#0d0c11'); c.setAttribute('stroke', PAL[i]); c.setAttribute('stroke-width', 3);
      c.setAttribute('class', 'hn'); c.style.animationDelay = (0.6 + i * 0.5 + f * 2) + 's';
      svg.appendChild(c);
    });
  });
  const hd = document.createElementNS('http://www.w3.org/2000/svg', 'circle');
  const p0 = $$('.hl', svg)[0], pt = p0.getPointAtLength(p0.getTotalLength() * 0.93);
  [['cx', pt.x], ['cy', pt.y], ['r', 26], ['fill', 'none'], ['stroke', '#ece6d8'], ['stroke-width', 2], ['stroke-dasharray', '6 6'], ['class', 'hn hd']].forEach(([k, v]) => hd.setAttribute(k, v));
  hd.style.animationDelay = '3.2s,0s';
  svg.appendChild(hd);
}

function meta() {
  const cs = commits();
  const mode = E.online ? 'LIVE' : 'OFFLINE';
  $('#hmeta').textContent = `${mode} · HEAD → ${E.head.ref || 'detached'} @ ${(hc() || '').slice(0, 12)} · ${cs.length} commits · ${E.br.size} branches`;
}

/* now */
function usage(cs) {
  const u = new Map();
  const w = (t, p, ch) => {
    (E.T.get(t) || []).forEach((e) => {
      if (e.type === 'tree') w(e.hash, p + e.name + '/', ch);
      else {
        const r = u.get(e.hash) || { p: new Set(), c: new Set(), n: 0 };
        r.p.add(p + e.name);
        r.c.add(ch);
        r.n++;
        u.set(e.hash, r);
      }
    });
  };
  cs.forEach((c) => w(c.tree, '', c.hash));
  return u;
}

function stats() {
  const cs = commits(), u = usage(cs);
  let st = 0, lg = 0;
  for (const [h, r] of u) {
    const s = (E.B.get(h) || { size: 0 }).size;
    st += s;
    lg += s * r.n;
  }
  return { cs, u, st, lg, ratio: st ? lg / st : 1 };
}

function now() {
  const { cs, ratio } = stats(), s = status(), pend = Object.values(s).flat().length, au = {};
  cs.forEach((c) => { au[c.author] = (au[c.author] || 0) + 1; });
  const mx = Math.max(1, ...Object.values(au));
  $('#nowb').innerHTML =
    `<div class="huge">${esc(E.head.ref || 'detached')}<i>.</i></div><div style="opacity:.7;word-break:break-all">HEAD ${esc(hc() || '(unborn)')}</div>` +
    `<div class="nums"><div><b>${cs.length}</b><span>commits</span></div><div><b>${E.br.size}</b><span>branches</span></div><div><b>${E.B.size + E.T.size + cs.length}</b><span>objects</span></div><div><b>${pend ? pend : '✓'}</b><span>${pend ? 'pending changes' : 'working tree clean'}</span></div><div><b>×${ratio.toFixed(1)}</b><span>dedup ratio</span></div></div>` +
    `<div class="act">${Object.entries(au).sort((a, b) => b[1] - a[1]).map(([a, n]) => `<div><span>${esc(a)}</span><i style="width:${(n / mx) * 100}%"></i><span>${n}</span></div>`).join('')}</div>`;
}

/* graph */
function layout(cs) {
  const by = new Map(cs.map((c) => [c.hash, c])), gen = {}, lane = {}, used = new Set(), done = new Set();
  let nl = 0;
  const v = (c) => {
    if (done.has(c.hash)) return;
    done.add(c.hash);
    c.parents.forEach((p) => by.get(p) && v(by.get(p)));
    gen[c.hash] = Math.max(-1, ...c.parents.map((p) => gen[p] ?? -1)) + 1;
    const p0 = c.parents[0];
    if (p0 && lane[p0] !== undefined && !used.has(p0)) { lane[c.hash] = lane[p0]; used.add(p0); }
    else lane[c.hash] = nl++;
  };
  [...cs].reverse().forEach(v);
  return { gen, lane, nl: Math.max(1, nl), by, mx: Math.max(0, ...Object.values(gen)) };
}

const SP = 132, LH = 92, X = (L, h) => 110 + L.gen[h] * SP, Y = (L, h) => L.lane[h] * LH;

function graph(keep) {
  const cs = commits();
  if (!cs.length) { $('#gsvg').innerHTML = ''; $('#gp').innerHTML = ''; return; }
  const L = layout(cs), svg = $('#gsvg'), H = hc(), pills = {};
  E.br.forEach((c, n) => (pills[c] = pills[c] || []).push(n));
  let o = '<defs><filter id="gl" x="-100%" y="-100%" width="300%" height="300%"><feGaussianBlur stdDeviation="6"/></filter></defs><g id="vp">';

  cs.forEach((c) => c.parents.forEach((p, i) => {
    if (!L.by.has(p)) return;
    const x1 = X(L, c.hash), y1 = Y(L, c.hash), x2 = X(L, p), y2 = Y(L, p);
    const k = i ? '#ffc83d' : PAL[L.lane[c.hash] % 6];
    const d = `M${x1} ${y1}C${x1 - 70} ${y1},${x2 + 70} ${y2},${x2} ${y2}`;
    o += `<path class="e${i ? '2' : ''}" data-g="${L.gen[c.hash]}" pathLength="1" d="${d}" stroke="${k}" stroke-width="${i ? 2 : 3}"/>`;
  }));

  const selected = curC();
  cs.forEach((c) => {
    const x = X(L, c.hash), y = Y(L, c.hash), k = PAL[L.lane[c.hash] % 6];
    const mg = c.parents.length > 1, sel = selected && selected.hash === c.hash, born = !S.prev.has(c.hash) && S.prev.size;
    o += `<g transform="translate(${x} ${y})"><g class="n${born ? ' born' : ''}" data-h="${c.hash}" data-g="${L.gen[c.hash]}" tabindex="0" role="button" aria-label="Commit ${c.short_hash.slice(0, 7)}: ${esc(c.message)}">` +
      `<circle r="22" fill="${k}" opacity="${sel ? 0.4 : 0.14}" filter="url(#gl)"/>`;
    if (S.lca === c.hash) o += `<circle class="lca" r="30" fill="none" stroke="#ffc83d" stroke-width="3"/><text y="58" text-anchor="middle" fill="#ffc83d" font-size="10" letter-spacing="3" font-family="JetBrains Mono,monospace">MERGE BASE</text>`;
    if (H === c.hash) o += `<circle class="hd" r="25" fill="none" stroke="#ece6d8" stroke-width="2" stroke-dasharray="7 6"/>`;
    o += (mg ? `<rect class="ring" x="-12" y="-12" width="24" height="24" transform="rotate(45)" fill="#0d0c11" stroke="${k}" stroke-width="3"/>` : `<circle class="ring" r="13" fill="#0d0c11" stroke="${k}" stroke-width="3"/>`) +
      `<circle r="${mg ? 7 : 6}" fill="${hue(c.hash)}"/>`;
    if (sel) o += `<circle r="19" fill="none" stroke="#fff" stroke-width="1.5"/>`;
    o += `<text y="${H === c.hash ? 44 : 36}" text-anchor="middle" fill="#ece6d8" font-size="10" opacity=".75" font-family="JetBrains Mono,monospace">${c.short_hash.slice(0, 7)}</text>`;
    (pills[c.hash] || []).forEach((n, i) => {
      const cur = n === E.head.ref, t = n.length > 15 ? n.slice(0, 14) + '…' : n, w = t.length * 7 + (cur ? 34 : 22), py = -40 - i * 26;
      o += `<g transform="translate(0 ${py})"><rect x="${-w / 2}" y="-14" width="${w}" height="21" rx="10.5" fill="${cur ? k : '#0d0c11'}" stroke="${k}"/><text y="0" text-anchor="middle" font-size="11" font-family="JetBrains Mono,monospace" fill="${cur ? '#0d0c11' : k}" font-weight="${cur ? 600 : 400}">${cur ? '● ' : ''}${esc(t)}</text></g>`;
    });
    if ((pills[c.hash] || []).length) {
      const bf = [...flat(c.tree).keys()].sort();
      const shown = bf.slice(0, 4);
      const extra = bf.length > 4 ? ` +${bf.length - 4}` : '';
      const label = bf.length ? shown.join(' · ') + extra : '(empty tree)';
      const bw = Math.min(260, Math.max(96, label.length * 6.2 + 18));
      const by = -40 - (pills[c.hash].length - 1) * 26 - 30;
      o += `<g transform="translate(0 ${by})"><rect x="${-bw / 2}" y="-12" width="${bw}" height="20" rx="4" fill="#0d0c11" fill-opacity=".9" stroke="${k}" stroke-opacity=".45"/><text y="1" text-anchor="middle" font-size="9.5" font-family="JetBrains Mono,monospace" fill="#ece6d8" opacity=".82">${esc(label.length > 38 ? label.slice(0, 36) + '…' : label)}</text></g>`;
    }
    if (!E.head.ref && H === c.hash) o += `<text y="-40" text-anchor="middle" fill="#ff5a36" font-size="11" font-weight="600" font-family="JetBrains Mono,monospace">HEAD · detached</text>`;
    o += '</g></g>';
  });

  svg.innerHTML = o + '</g>';
  S.G = { L, cs };
  S.prev = new Set(cs.map((c) => c.hash));
  vp();
  revealG(true);
  $$('.n', svg).forEach((n) => {
    n.onclick = () => pick(n.dataset.h);
    n.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); pick(n.dataset.h); } };
    n.onpointermove = (e) => tip(e, n.dataset.h);
    n.onpointerleave = () => $('#tip').classList.remove('on');
  });
  if (!keep) fit();
  panel();
}

function tip(e, h) {
  const c = E.C.get(h), t = $('#tip');
  if (!c) return;
  const files = [...flat(c.tree).keys()].sort();
  const fstr = files.length ? `<br>${files.length} file${files.length > 1 ? 's' : ''}: ${esc(files.slice(0, 4).join(', '))}${files.length > 4 ? ` +${files.length - 4}` : ''}` : '';
  t.innerHTML = `<b>${esc(c.message)}</b>${esc(c.author)} · ${fd(c.timestamp)}<br>${h.slice(0, 12)} · ${c.parents.length ? c.parents.length + ' parent' + (c.parents.length > 1 ? 's' : '') : 'root'}${fstr}`;
  t.classList.add('on');
  t.style.left = Math.min(innerWidth - 280, e.clientX + 16) + 'px';
  t.style.top = Math.min(innerHeight - 130, e.clientY + 16) + 'px';
}

function vp() { const g = $('#vp'); if (g) g.setAttribute('transform', `translate(${S.V.x} ${S.V.y}) scale(${S.V.k})`); }
function fit() {
  if (!S.G) return;
  const { L } = S.G, W = innerWidth, H = innerHeight, cw = 110 + L.mx * SP + 90, ch = (L.nl - 1) * LH + 160;
  const k = Math.max(0.3, Math.min(1.15, (W - 60) / cw, (H * 0.5) / ch));
  S.V.k = k; S.V.x = Math.max(20, (W - cw * k) / 2) + 10; S.V.y = H * (innerWidth < 700 ? 0.46 : 0.5) - ((L.nl - 1) * LH / 2) * k;
  vp();
}
function revealG(force) {
  if (!S.G) return;
  const { L } = S.G, sec = $('#history'), r = sec.getBoundingClientRect(), span = sec.offsetHeight - innerHeight;
  const p = RM || (force && S.p > 0.98) ? 1 : Math.max(0, Math.min(1, (-r.top / span) * 1.12));
  S.p = force && !RM ? Math.max(p, 0) : p;
  const thr = p * (L.mx + 1.4) - 0.2;
  $$('#gsvg [data-g]').forEach((e) => e.classList.toggle('on', +e.dataset.g <= thr || p >= 1));
}
function zoom(f, cx, cy) {
  const V = S.V, k = Math.max(0.25, Math.min(3, V.k * f)), r = k / V.k;
  cx = cx ?? innerWidth / 2; cy = cy ?? innerHeight / 2;
  V.x = cx - (cx - V.x) * r; V.y = cy - (cy - V.y) * r; V.k = k;
  vp();
}
function pick(h) { S.sel = h; graph(true); S.mn = null; merkle(); }

function panel() {
  const c = curC();
  if (!c) return;
  const files = [...flat(c.tree).keys()].sort();
  const nonCurBranches = [...E.br].filter(([n, h]) => h === c.hash && n !== E.head.ref).map(([n]) => n).sort();
  $('#gp').innerHTML =
    `<div class="kick" style="margin-bottom:4px">${c.parents.length > 1 ? 'Merge commit' : 'Commit'} ${c.short_hash.slice(0, 7)}${c.hash === hc() ? ' · HEAD' : ''}</div>` +
    `<div class="t">${esc(c.message)}</div>` +
    `<div class="m">${esc(c.author)} · ${fd(c.timestamp)}<br>parents: ${c.parents.map((p) => p.slice(0, 7)).join(' · ') || 'none (root)'}</div>` +
    (files.length ? `<div class="gfiles">${files.slice(0, 6).map((f) => `<span>${esc(f)}</span>`).join('')}${files.length > 6 ? `<span>+${files.length - 6} more</span>` : ''}</div>` : '') +
    `<div class="b"><button data-a="co" data-p="${c.hash}">Checkout</button><button data-a="go" data-p="merkle">Open its tree →</button>${nonCurBranches.map((n) => `<button class="del" data-a="bdel" data-p="${esc(n)}">Delete ${esc(n)}</button>`).join('')}</div>`;
}

/* merkle */
function merkle() {
  const c = curC();
  if (!c) return;
  let row = 0;
  const mk = (th, name, d, mode) => {
    const n = { h: th, name, d, t: 'tree', mode: mode || '040000', k: [] };
    (E.T.get(th) || []).forEach((e) => n.k.push(e.type === 'tree' ? mk(e.hash, e.name, d + 1, e.mode) : { h: e.hash, name: e.name, d: d + 1, t: 'blob', mode: e.mode, k: [] }));
    return n;
  };
  const root = mk(c.tree, 'root', 0);
  const pos = (n) => {
    if (!n.k.length) n.y = row++;
    else { n.k.forEach(pos); n.y = (n.k[0].y + n.k[n.k.length - 1].y) / 2; }
  };
  pos(root);
  let md = 0;
  const all = [];
  const w = (n) => { md = Math.max(md, n.d); all.push(n); n.k.forEach(w); };
  w(root);
  const px = (n) => 50 + n.d * 190, py = (n) => 40 + n.y * 50, u = usage(commits());
  let o = `<svg width="${(md + 1) * 190 + 240}" height="${Math.max(1, row) * 50 + 60}" role="group" aria-label="Merkle tree of ${c.short_hash.slice(0, 7)}">`;
  all.forEach((n) => n.k.forEach((k) => { o += `<path d="M${px(n)} ${py(n)}C${px(n) + 90} ${py(n)},${px(k) - 90} ${py(k)},${px(k)} ${py(k)}" fill="none" stroke="#0d0c11" stroke-opacity=".45" stroke-width="1.6"/>`; }));
  all.forEach((n) => {
    const sh = n.t === 'blob' && u.get(n.h) && (u.get(n.h).c.size > 1 || u.get(n.h).p.size > 1);
    o += `<g class="mn${S.mn === n.h ? ' sel' : ''}" data-h="${n.h}" data-t="${n.t}" data-m="${n.mode}" data-n="${esc(n.name)}" tabindex="0" role="button" aria-label="${n.t} ${esc(n.name)}">` +
      (n.t === 'tree' ? `<circle cx="${px(n)}" cy="${py(n)}" r="${n.d ? 11 : 15}" fill="#0d0c11" stroke="#0d0c11" stroke-width="2"/><circle cx="${px(n)}" cy="${py(n)}" r="4" fill="#ece6d8"/>` : `<rect x="${px(n) - 10}" y="${py(n) - 10}" width="20" height="20" rx="4" fill="${hue(n.h)}" stroke="#0d0c11" stroke-width="2"/>`) +
      `<text x="${px(n) + 20}" y="${py(n) + 4}">${esc(n.name)}${n.t === 'tree' && n.d ? '/' : ''}${sh ? ' ◆' : ''}</text></g>`;
  });
  $('#mkw').innerHTML = o + '</svg>';

  const insp = (g) => {
    if (!g) return;
    const h = g.dataset.h, t = g.dataset.t, r = u.get(h), b = E.B.get(h), tr = E.T.get(h) || [];
    S.mn = h;
    $$('#mkw .mn').forEach((q) => q.classList.toggle('sel', q === g));
    $('#mki').innerHTML =
      `<div class="kick">${t === 'tree' ? 'Tree object' : 'Blob object'}</div><div class="big">${esc(g.dataset.n)}</div><div class="hh">${h}</div>` +
      `<dl><dt>mode</dt><dd>${g.dataset.m}</dd><dt>${t === 'tree' ? 'entries' : 'size'}</dt><dd>${t === 'tree' ? tr.length + ' children' : (b ? b.size : 0) + ' bytes'}</dd>` +
      `${r ? `<dt>reuse</dt><dd>${r.c.size} commit${r.c.size > 1 ? 's' : ''} · ${r.p.size} path${r.p.size > 1 ? 's' : ''}${r.c.size > 1 || r.p.size > 1 ? ' — stored once ◆' : ''}</dd>` : ''}` +
      `<dt>header</dt><dd>${t} ${t === 'tree' ? '—' : b ? b.size : 0}\\0 → SHA-256</dd></dl>`;
  };
  $$('#mkw .mn').forEach((g) => {
    g.onclick = () => insp(g);
    g.onkeydown = (e) => { if (e.key === 'Enter') insp(g); };
  });
  const first = $(`#mkw .mn[data-h="${S.mn}"]`) || $$('#mkw .mn')[0];
  insp(first);
}

/* dedup */
function dedup() {
  const { cs, u, st, lg, ratio } = stats(), ord = cs.slice().reverse();
  const rows = [...u].filter(([, r]) => r.c.size > 1 || r.p.size > 1).sort((a, b) => b[1].c.size - a[1].c.size || b[1].p.size - a[1].p.size);
  const cw = 28;
  $('#ddb').innerHTML =
    `<div class="ratio">×${ratio.toFixed(1)}<small> references per stored byte</small></div>` +
    `<p class="lead">${lg.toLocaleString()} bytes of content are referenced across history, but only ${st.toLocaleString()} bytes sit on disk — ${(lg - st).toLocaleString()} bytes never written, because identical content hashes to the same blob. ${rows.length} blobs are reused.</p>` +
    `<div class="strands"><div class="cols"><span>blob</span><span style="width:${ord.length * cw}px;display:flex">${ord.map((c) => `<span style="width:${cw}px">${c.short_hash.slice(0, 3)}</span>`).join('')}</span></div>` +
    rows.map(([h, r]) => {
      const ids = ord.map((c, i) => (r.c.has(c.hash) ? i : -1)).filter((i) => i >= 0);
      const a = ids[0], z = ids[ids.length - 1];
      return `<div class="sr" data-a="blob" data-p="${h}" tabindex="0"><span><b style="display:inline-block;width:10px;height:10px;background:${hue(h)};border:2px solid #0d0c11;border-radius:3px;margin-right:8px"></b>${h.slice(0, 10)}<br><small>${esc([...r.p][0])}${r.p.size > 1 ? ' + ' + (r.p.size - 1) + ' more path' + (r.p.size > 2 ? 's' : '') : ''}</small></span>` +
        `<svg width="${ord.length * cw}" height="22"><line x1="${a * cw + cw / 2}" x2="${z * cw + cw / 2}" y1="11" y2="11" stroke="#0d0c11" stroke-width="2"/>${ids.map((i) => `<circle cx="${i * cw + cw / 2}" cy="11" r="5.5" fill="${hue(h)}" stroke="#0d0c11" stroke-width="2"/>`).join('')}</svg><small>${r.c.size} commits</small></div>`;
    }).join('') + '</div>';
}

/* worktree */
function work() {
  const s = status();
  const L = [...s.modified.map((p) => [p, 'modified']), ...s.deleted.map((p) => [p, 'deleted']), ...s.untracked.map((p) => [p, 'untracked'])];
  const R = [...s.staged_added.map((p) => [p, 'new']), ...s.staged_modified.map((p) => [p, 'modified']), ...s.staged_deleted.map((p) => [p, 'deleted'])];
  const changedSet = new Set(L.map(([p]) => p));
  const cleanFiles = [...E.wt.keys()].filter((p) => !changedSet.has(p)).sort();
  const row = (p, t, side) =>
    `<div class="fr"><span class="f" data-a="${side ? 'unstage' : 'stage'}" data-p="${esc(p)}" title="${side ? 'Unstage' : 'Stage'}">${esc(p)}</span><span class="tg">${t}</span>` +
    (side ? `<button data-a="unstage" data-p="${esc(p)}">Unstage</button>` : `<button data-a="stage" data-p="${esc(p)}">Stage</button>${t !== 'deleted' ? `<button data-a="edit" data-p="${esc(p)}">Edit</button>` : ''}<button data-a="rmdisk" data-p="${esc(p)}" aria-label="Delete ${esc(p)} from disk">✕</button>`) +
    '</div>';
  const cleanRow = (p) =>
    `<div class="fr"><span class="f" data-a="edit" data-p="${esc(p)}" title="Edit ${esc(p)}">${esc(p)}</span><span class="tg">clean</span><button data-a="edit" data-p="${esc(p)}">Edit</button><button data-a="rmdisk" data-p="${esc(p)}" aria-label="Delete ${esc(p)} from disk">✕</button></div>`;
  const edHtml = S.ed && E.wt.has(S.ed)
    ? `<div class="fed"><div class="fed-h"><b>Editing: ${esc(S.ed)}</b><button data-a="fclose">Close</button></div><textarea id="fed" aria-label="File content">${esc(E.wt.get(S.ed) || '')}</textarea><div class="fed-b"><button class="p" data-a="fsave">Save</button><button data-a="fsavestage">Save &amp; Stage</button></div></div>`
    : '';
  $('#wkb').innerHTML =
    `<div class="wk"><div class="col"><h3>Working tree <small>${L.length} changed</small></h3>${L.map(([p, t]) => row(p, t, 0)).join('') || '<p class="lead" style="margin:14px 0">Clean — nothing to stage.</p>'}` +
    `<div class="nf"><input id="nfpath" placeholder="path/to/file.ext" aria-label="New file path"><button data-a="newfile">+ New file</button><button data-a="stageall">Add .</button></div>` +
    (cleanFiles.length ? `<div class="trk"><div class="trk-h">All tracked files (${cleanFiles.length}) — edit or delete any file</div>${cleanFiles.map(cleanRow).join('')}</div>` : '') +
    `</div>` +
    `<div class="col"><h3>Staged <small>${R.length} ready</small></h3>${R.map(([p, t]) => row(p, t, 1)).join('') || '<p class="lead" style="margin:14px 0">Empty. Click a file to stage it.</p>'}</div></div>` +
    edHtml +
    `<div class="cm"><input id="cmsg" placeholder="Describe this change…" aria-label="Commit message" maxlength="120"><input id="cau" placeholder="Author (optional)" aria-label="Author"><button class="p" data-a="commit">Commit →</button></div>`;
}

/* branches */
function branchFilesGraph(sortedBranches, headFiles) {
  if (!sortedBranches.length) return '';
  const allFilesSet = new Set();
  const branchMaps = new Map();
  sortedBranches.forEach(([n, h]) => {
    const c = E.C.get(h);
    const fm = c ? flat(c.tree) : new Map();
    branchMaps.set(n, fm);
    for (const p of fm.keys()) allFilesSet.add(p);
  });
  const allFiles = [...allFilesSet].sort();
  if (!allFiles.length) return '';

  const rowH = 34;
  const leftX = 24, brW = 190, rightX = 430, fileW = 240;
  const bh = sortedBranches.length * 56, fh = allFiles.length * rowH;
  const H = Math.max(bh, fh, 120) + 32;
  const W = rightX + fileW + 24;

  const brY = (i) => ((H - (sortedBranches.length - 1) * 56) / 2) + i * 56;
  const flY = (j) => ((H - (allFiles.length - 1) * rowH) / 2) + j * rowH;

  let edges = '', nodes = '';
  sortedBranches.forEach(([n], i) => {
    const k = PAL[i % 6], y1 = brY(i), fm = branchMaps.get(n);
    const cur = n === E.head.ref;
    allFiles.forEach((f, j) => {
      if (!fm.has(f)) return;
      const y2 = flY(j), bhsh = fm.get(f), hhsh = headFiles.get(f);
      const isDiff = hhsh && hhsh !== bhsh, isOnly = !hhsh;
      const stroke = isDiff ? '#ffc83d' : isOnly ? '#b89eff' : k;
      const op = cur || isDiff || isOnly ? 0.85 : 0.45;
      edges += `<path d="M${leftX + brW} ${y1}C${leftX + brW + 90} ${y1},${rightX - 90} ${y2},${rightX} ${y2}" fill="none" stroke="${stroke}" stroke-opacity="${op}" stroke-width="${isDiff || isOnly ? 2.2 : 1.5}"/>`;
    });
    const label = (n.length > 16 ? n.slice(0, 15) + '…' : n) + (cur ? ' ●' : '');
    nodes += `<g transform="translate(${leftX} ${y1 - 16})"><rect width="${brW}" height="32" rx="16" fill="${cur ? k : '#0d0c11'}" stroke="${k}" stroke-width="1.5"/><text x="14" y="20" font-size="11" font-family="JetBrains Mono,monospace" fill="${cur ? '#0d0c11' : k}" font-weight="${cur ? 600 : 400}">${esc(label)}</text><text x="${brW - 12}" y="20" text-anchor="end" font-size="10" font-family="JetBrains Mono,monospace" fill="${cur ? '#0d0c11' : '#ece6d8'}" opacity="${cur ? .8 : .55}">${fm.size}f</text></g>`;
  });

  allFiles.forEach((f, j) => {
    const y2 = flY(j);
    const fl = f.length > 26 ? '…' + f.slice(-25) : f;
    nodes += `<g transform="translate(${rightX} ${y2 - 12})"><rect width="${fileW}" height="24" rx="4" fill="#0d0c11" stroke="#ece6d844"/><text x="10" y="16" font-size="11" font-family="JetBrains Mono,monospace" fill="#ece6d8">${esc(fl)}</text></g>`;
  });

  return `<div class="bfg"><div class="bfg-h">Branch → File Snapshot Graph (gold = modified vs HEAD · lilac = only on branch)</div><svg viewBox="0 0 ${W} ${H}" width="100%" style="max-height:420px" role="img" aria-label="Branch to file snapshot graph">${edges}${nodes}</svg></div>`;
}

function branches() {
  const det = !E.head.ref;
  const sorted = [...E.br].sort((a, b) => (a[0] < b[0] ? -1 : 1));
  const headFiles = hf();
  $('#brb').innerHTML =
    (det ? `<p class="lead" style="color:var(--sig)">HEAD is detached at ${(hc() || '').slice(0, 7)}. Create a branch to keep new work.</p>` : '') +
    branchFilesGraph(sorted, headFiles) +
    sorted.map(([n, h]) => {
      const cur = n === E.head.ref, c = E.C.get(h);
      const fm = c ? flat(c.tree) : new Map();
      const fileEntries = [...fm.entries()].sort((a, b) => (a[0] < b[0] ? -1 : 1));
      const chips = fileEntries.map(([fp, fh]) => {
        const hh = headFiles.get(fp);
        const cls = !hh ? ' only' : hh !== fh ? ' diff' : '';
        return `<span class="fchip${cls}">${esc(fp)} <b>${fh.slice(0, 6)}</b></span>`;
      }).join('');
      return `<div class="bw"><div class="nm">${esc(n)}${cur ? ' <i>←HEAD (checked out)</i>' : ''}</div><div class="hs">${h.slice(0, 7)} · ${fm.size} file${fm.size === 1 ? '' : 's'} · ${c ? esc(c.message.slice(0, 34)) : ''}</div><div class="bt">${cur ? '' : `<button data-a="co" data-p="${esc(n)}">Checkout</button><button data-a="merge" data-p="${esc(n)}">Merge into HEAD</button><button class="del" data-a="bdel" data-p="${esc(n)}">Delete</button>`}</div><div class="bfiles">${chips || '<span class="fchip">no files</span>'}</div></div>`;
    }).join('') +
    `<div class="bn2"><input id="bname" placeholder="new-branch-name" aria-label="New branch name"><button class="p" data-a="bnew">Create at HEAD</button></div>` +
    (S.conf.length ? `<div class="cf"><b>Merge conflicts</b> — choose a side for each file, then commit in chapter 05.${S.conf.map((c, i) => `<pre><b>${esc(c.p)}</b>\n<<<<<<< ours\n${esc(c.ours)}\n=======\n${esc(c.theirs)}\n>>>>>>> theirs</pre><button data-a="rs" data-p="${i}:o">Keep ours</button> <button data-a="rs" data-p="${i}:t">Keep theirs</button>`).join('')}</div>` : '');
}

function renderAll() { meta(); now(); graph(true); merkle(); dedup(); work(); branches(); }

document.addEventListener('click', async (e) => {
  const t = e.target.closest('[data-a]');
  if (!t) return;
  const a = t.dataset.a, p = t.dataset.p;
  if (a === 'go') return jump(p);
  if (a === 'blob') { $$('.sr').forEach((r) => r.classList.toggle('on', r === t)); return; }
  if (a === 'stage') return after(await G.stage(p));
  if (a === 'unstage') return after(await G.unstage(p));
  if (a === 'stageall') return after(await G.stageAll());
  if (a === 'edit') { S.ed = p; work(); $('#fed')?.focus(); return; }
  if (a === 'fclose') { S.ed = null; work(); return; }
  if (a === 'fsave' && S.ed) return after(await G.save(S.ed, $('#fed').value));
  if (a === 'fsavestage' && S.ed) {
    const fp = S.ed;
    await G.save(fp, $('#fed').value);
    return after(await G.stage(fp));
  }
  if (a === 'rmdisk') {
    if (await confirmD('Delete “' + p + '” from working tree?', 'Delete file')) {
      if (S.ed === p) S.ed = null;
      after(await G.remove(p));
    }
    return;
  }
  if (a === 'newfile') {
    const custom = ($('#nfpath')?.value || '').trim();
    const n = custom || ['src/new.c', 'docs/notes.md', 'src/util.c', 'todo.txt', 'src/extra.h'].find((x) => !E.wt.has(x)) || 'file' + Date.now() + '.txt';
    const r = await G.create(n);
    if (r.ok) S.ed = n;
    return after(r);
  }
  if (a === 'commit') return after(await G.commit($('#cmsg').value, $('#cau').value), { seal: true });
  if (a === 'bnew') return after(await G.branch($('#bname').value.trim()));
  if (a === 'bdel') { if (await confirmD('Delete branch “' + p + '”?', 'Delete')) after(await G.del(p)); return; }
  if (a === 'co') {
    let r = await G.checkout(p);
    if (r.code === -9) {
      if (await confirmD('Uncommitted changes would be overwritten. Force checkout?', 'Force checkout')) r = await G.checkout(p, true);
      else return;
    }
    S.sel = null;
    return after(r);
  }
  if (a === 'merge') {
    const r = await G.merge(p);
    after(r);
    if (r.ok && r.commit) setTimeout(() => jump('history'), 500);
    return;
  }
  if (a === 'rs') {
    const [i, s] = p.split(':'), c = S.conf[+i];
    const r = await G.resolve(c.p, s === 'o' ? c.ours : c.theirs);
    S.conf.splice(+i, 1);
    return after(r);
  }
});

function jump(id) {
  const el = $('#' + id);
  if (!el) return;
  setMenu(false);
  const y = id === 'history' ? el.offsetTop + el.offsetHeight - innerHeight : el.offsetTop;
  scrollTo({ top: y, behavior: RM ? 'auto' : 'smooth' });
}

/* chrome: nav, menu, scroll, cursor, drag */
$('#rail').innerHTML = CH.map((c, i) => `<a href="#${c[0]}" data-id="${c[0]}"><span>0${i}</span><b>${c[1]}</b></a>`).join('');
$('#menu .mi').innerHTML = CH.map((c, i) => `<a href="#${c[0]}" data-id="${c[0]}"><small>0${i}</small>${c[1]}</a>`).join('');
document.addEventListener('click', (e) => {
  const a = e.target.closest('#rail a,#menu a');
  if (a) { e.preventDefault(); jump(a.dataset.id); }
});
const MN = $('#menu'), MS = $('#ms'), canScroll = () => MS.scrollHeight > MS.clientHeight + 1;
function setMenu(o) {
  if (MN.classList.contains('open') === o) return;
  if (o) MS.scrollTop = 0;
  MN.classList.toggle('open', o);
  $('#idx').setAttribute('aria-expanded', String(o));
  if (o) setTimeout(() => MN.classList.contains('open') && MS.focus({ preventScroll: true }), 40);
  else if (MN.contains(document.activeElement)) $('#idx').focus({ preventScroll: true });
}
$('#idx').onclick = () => setMenu(true);
$('#mx').onclick = () => setMenu(false);
addEventListener('keydown', (e) => { if (e.key === 'Escape') setMenu(false); });
MN.addEventListener('wheel', (e) => { if (MS.contains(e.target) && canScroll()) return; e.preventDefault(); if (canScroll()) MS.scrollTop += e.deltaY; }, { passive: false });
MN.addEventListener('touchmove', (e) => { if (!canScroll()) e.preventDefault(); }, { passive: false });

const io = new IntersectionObserver((es) => es.forEach((e) => e.isIntersecting && e.target.classList.add('in')), { threshold: 0.15 });
$$('.rv').forEach((e) => io.observe(e));

let tick = 0;
function onScroll() {
  if (tick) return;
  tick = requestAnimationFrame(() => {
    tick = 0;
    if (S.G) revealG();
    let cur = 'top';
    CH.forEach((c) => { if ($('#' + c[0]).getBoundingClientRect().top < innerHeight * 0.5) cur = c[0]; });
    $$('#rail a').forEach((a) => a.classList.toggle('on', a.dataset.id === cur));
  });
}
addEventListener('scroll', onScroll, { passive: true });
addEventListener('resize', () => { if (S.G) fit(); onScroll(); });

const gs = $('#gsvg');
let dr = null;
gs.addEventListener('pointerdown', (e) => {
  if (e.target.closest('.n')) return;
  dr = { x: e.clientX, y: e.clientY };
  gs.setPointerCapture(e.pointerId);
});
gs.addEventListener('pointermove', (e) => {
  if (!dr) return;
  S.V.x += e.clientX - dr.x;
  if (e.pointerType !== 'touch') S.V.y += e.clientY - dr.y;
  dr = { x: e.clientX, y: e.clientY };
  vp();
});
['pointerup', 'pointercancel'].forEach((t) => gs.addEventListener(t, () => { dr = null; }));
gs.addEventListener('wheel', (e) => { if (e.ctrlKey || e.metaKey) { e.preventDefault(); zoom(e.deltaY < 0 ? 1.12 : 0.89, e.clientX, e.clientY); } }, { passive: false });
$('#zi').onclick = () => zoom(1.25);
$('#zo').onclick = () => zoom(0.8);
$('#zf').onclick = fit;

if (!RM && matchMedia('(hover:hover)').matches) {
  const c = $('#cur');
  addEventListener('pointermove', (e) => {
    c.style.transform = `translate(${e.clientX}px,${e.clientY}px)`;
    c.classList.toggle('h', !!e.target.closest('button,a,.n,.mn,.f,.sr,input'));
    const h = $('#top').style;
    h.setProperty('--mx', (e.clientX / innerWidth - 0.5).toFixed(3));
    h.setProperty('--my', (e.clientY / innerHeight - 0.5).toFixed(3));
  }, { passive: true });
}

/* boot */
hero();
(async () => {
  try {
    const data = await apiGet('/api/state');
    if (data && data.repo_initialized) {
      hydrateFromBackend(data);
    } else {
      throw new Error('Not initialized');
    }
  } catch (_) {
    E.online = false;
    seedOffline();
  }
  renderAll();
  fit();
  onScroll();
})();
