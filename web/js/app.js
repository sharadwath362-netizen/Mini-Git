import { apiGet, apiPost } from './api.js';
import { buildArenaFromState, drawDag, renderTree, traceLca, updateStorageMeter } from './dag.js';
import { initEffects } from './effects.js';

const $ = (s) => document.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];

let repoState = null;
let backendOnline = false;
let files = {};
let activeFile = null;
let selectedCommitHash = null;
let dirtyLocal = false;
let arenaSpeed = 1;

function toast(msg) {
  const t = $('#toast'), tx = $('#toastText');
  tx.textContent = msg;
  t.classList.remove('hide');
  t.classList.add('show');
  clearTimeout(t._tm);
  t._tm = setTimeout(() => {
    t.classList.remove('show');
    t.classList.add('hide');
  }, 2400);
}

function scrollToId(id) {
  const el = document.getElementById(id);
  if (!el) return;
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  el.scrollIntoView({ behavior: reduced ? 'auto' : 'smooth', block: 'start' });
}

function fileStatusTag(path) {
  if (!repoState || !repoState.status) return '';
  const st = repoState.status;
  if ((st.deleted || []).includes(path) || (st.staged_deleted || []).includes(path)) return 'del';
  if ((st.modified || []).includes(path)) return 'mod';
  if ((st.untracked || []).includes(path)) return 'unt';
  if ((st.staged_added || []).includes(path) || (st.staged_modified || []).includes(path)) return 'stg';
  return '';
}

function renderFiles() {
  const list = $('#fileList');
  const names = Object.keys(files);
  $('#fileCount').textContent = names.length + ' file' + (names.length === 1 ? '' : 's');
  list.innerHTML = names.map((f) => {
    const tag = fileStatusTag(f);
    const label = tag === 'mod' ? 'M' : tag === 'unt' ? 'U' : tag === 'stg' ? 'S' : tag === 'del' ? 'D' : '';
    return `<div class="file ${f === activeFile ? 'active' : ''}" data-file="${f}"><span>${f}</span>${label ? `<span class="fbadge ${tag}">${label}</span>` : ''}</div>`;
  }).join('');
  $$('.file', list).forEach((x) => { x.onclick = () => selectFile(x.dataset.file); });
}

function renderTabs() {
  const t = $('#fileTabs');
  const names = Object.keys(files);
  t.innerHTML = names.map((f) => `<button class="tab ${f === activeFile ? 'active' : ''}" data-file="${f}">${f}</button>`).join('');
  $$('.tab', t).forEach((x) => { x.onclick = () => selectFile(x.dataset.file); });
}

function syntax(s) {
  return s
    .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    .replace(/(".*?"|'.*?')/g, '<span class="str">$1</span>')
    .replace(/\b(class|def|return|from|import|export|const|constructor|new|while|if|int|char|void)\b/g, '<span class="kw">$1</span>')
    .replace(/\b(\d+)\b/g, '<span class="num">$1</span>');
}

function renderEditor() {
  if (!activeFile || !(activeFile in files)) {
    $('#activeFilePath').textContent = '—';
    $('#editor').innerHTML = '';
    $('#editorArea').value = '';
    return;
  }
  $('#activeFilePath').textContent = activeFile;
  const lines = files[activeFile].split('\n');
  $('#editor').innerHTML = lines.map((l, i) => `<div class="code"><span class="ln">${i + 1}</span><span class="src">${syntax(l)}</span></div>`).join('');
  $('#editorArea').value = files[activeFile];
}

function updateBadges() {
  const badge = $('#stateBadge');
  if (!repoState) { badge.textContent = 'OFFLINE'; return; }
  const st = repoState.status || {};
  const tag = activeFile ? fileStatusTag(activeFile) : '';
  badge.classList.remove('staged', 'clean');
  if (dirtyLocal || tag === 'mod') badge.textContent = 'MODIFIED';
  else if (tag === 'unt') badge.textContent = 'UNTRACKED';
  else if (tag === 'stg') { badge.textContent = 'STAGED'; badge.classList.add('staged'); }
  else { badge.textContent = 'CLEAN'; badge.classList.add('clean'); }

  const head = repoState.head || {};
  const headLabel = head.detached ? `detached@${(head.commit || '').slice(0, 7)}` : (head.ref || 'refs/heads/main').replace('refs/heads/', '');
  const m = (st.modified || []).length;
  const u = (st.untracked || []).length;
  const d = (st.deleted || []).length;
  const s = (st.staged_added || []).length + (st.staged_modified || []).length + (st.staged_deleted || []).length;
  const parts = [];
  if (s) parts.push(s + ' staged');
  if (m) parts.push(m + ' modified');
  if (d) parts.push(d + ' deleted');
  if (u) parts.push(u + ' untracked');
  $('#repoStatus').textContent = (parts.length ? parts.join(' · ') : 'clean') + ' · HEAD → ' + headLabel;
}

async function selectFile(f) {
  if (activeFile && dirtyLocal && backendOnline) await saveActiveFile(false);
  activeFile = f;
  dirtyLocal = false;
  renderFiles(); renderTabs(); renderEditor(); updateBadges();
}

async function saveActiveFile(showToast = true) {
  if (!activeFile) return;
  files[activeFile] = $('#editorArea').value;
  if (!backendOnline) { dirtyLocal = false; updateBadges(); return; }
  const data = await apiPost('/api/file/save', { path: activeFile, content: files[activeFile] });
  dirtyLocal = false;
  applyRepoState(data, false);
  if (showToast) toast('saved ' + activeFile + ' to working tree');
}

async function deleteActiveFile() {
  if (!activeFile) { toast('no file selected'); return; }
  if (!backendOnline) { toast('offline demo mode'); return; }
  if (!confirm(`Delete "${activeFile}" from working tree? (Stage with "Add ." to commit deletion)`)) return;
  const target = activeFile;
  const data = await apiPost('/api/file/delete', { path: target });
  if (data.error) { toast(data.error); return; }
  activeFile = null;
  dirtyLocal = false;
  applyRepoState(data, true);
}

async function stageActiveFile() {
  if (!activeFile) { toast('no file selected'); return; }
  if (!backendOnline) { toast('offline demo mode'); return; }
  if (dirtyLocal) await saveActiveFile(false);
  const data = await apiPost('/api/add', { paths: [activeFile] });
  applyRepoState(data, true);
}

async function unstageActiveFile() {
  if (!activeFile) { toast('no file selected'); return; }
  if (!backendOnline) { toast('offline demo mode'); return; }
  const data = await apiPost('/api/rm', { paths: [activeFile] });
  applyRepoState(data, true);
}

async function stageAll() {
  if (!backendOnline) { toast('offline demo mode'); return; }
  if (dirtyLocal) await saveActiveFile(false);
  const data = await apiPost('/api/add', { paths: ['.'] });
  applyRepoState(data, true);
}

async function createCommit() {
  if (!backendOnline) { toast('offline demo mode'); return; }
  const msg = $('#commitInput').value.trim();
  if (!msg) { toast('enter a commit message'); return; }
  if (dirtyLocal) await saveActiveFile(false);
  const data = await apiPost('/api/commit', { message: msg, author: 'MiniGit User' });
  applyRepoState(data, true);
  if (data.command_result?.ok) {
    $('#commitInput').value = 'feat: update snapshot';
    pulseGraph();
  }
}

async function createBranch() {
  if (!backendOnline) return;
  const name = prompt('New branch name:', 'feat-' + Math.floor(10 + Math.random() * 89));
  if (!name || !name.trim()) return;
  const data = await apiPost('/api/branch', { name: name.trim() });
  applyRepoState(data, true);
}

async function deleteBranch() {
  if (!backendOnline) return;
  const name = $('#branchSelect').value;
  if (!name) { toast('no branch selected'); return; }
  if (!confirm(`Delete branch "${name}"?`)) return;
  const data = await apiPost('/api/branch/delete', { name });
  applyRepoState(data, true);
}

async function doCheckout(targetOverride = null, force = false) {
  if (!backendOnline) return;
  const target = targetOverride || $('#branchSelect').value;
  if (!target) { toast('no branch selected'); return; }
  const data = await apiPost('/api/checkout', { target, force });
  if (data.command_result?.status_code === -9 && !force) {
    if (confirm('Uncommitted changes would be overwritten. Force checkout?')) {
      return doCheckout(target, true);
    }
  }
  applyRepoState(data, true);
}

async function doMerge() {
  if (!backendOnline) return;
  const target = $('#branchSelect').value;
  if (!target) { toast('select a branch to merge'); return; }
  const data = await apiPost('/api/merge', { target, author: 'MiniGit User' });
  applyRepoState(data, true);
  if (data.command_result?.status_code === -8) {
    toast('CONFLICT in: ' + (data.command_result.conflicts || []).join(', '));
  }
}

async function newFile() {
  if (!backendOnline) return;
  const name = prompt('New file path (e.g. src/utils.c):', 'notes.txt');
  if (!name || !name.trim()) return;
  const data = await apiPost('/api/file/create', { path: name.trim(), content: '// new file\n' });
  activeFile = name.trim();
  applyRepoState(data, false);
  toast('created ' + activeFile);
}

function pulseGraph() {
  $$('.dag-edge').forEach((p, i) => {
    p.classList.remove('live');
    setTimeout(() => p.classList.add('live'), i * 150);
  });
  toast('graph traversal · packets released');
}

function onSelectCommit(c) {
  if (!c) return;
  selectedCommitHash = c.hash;
  $('#selectedCommit').textContent = `${c.short_hash.slice(0, 7)} · ${c.message}`;
  $('#selectedHash').textContent = `hash: ${c.hash}`;
  drawDag(repoState, selectedCommitHash, onSelectCommit, (b) => doCheckout(b));
  renderTree(repoState, c.tree, c.short_hash);
}

function updateHeroTerminal() {
  if (!repoState) return;
  const commits = repoState.commits || [], head = repoState.head || {};
  const branchByCommit = new Map();
  (repoState.branches || []).forEach((b) => {
    if (!branchByCommit.has(b.commit)) branchByCommit.set(b.commit, []);
    branchByCommit.get(b.commit).push(b.name);
  });
  if (commits.length) {
    const lines = commits.slice(0, 3).map((c) => {
      const refs = [];
      if (c.hash === head.commit) refs.push('HEAD' + (head.ref ? ' → ' + head.ref.replace('refs/heads/', '') : ''));
      (branchByCommit.get(c.hash) || []).forEach((bn) => { if (!refs.some((r) => r.includes(bn))) refs.push(bn); });
      const deco = refs.length ? ` (${refs.join(', ')})` : '';
      return `* ${c.short_hash.slice(0, 7)}${deco} · ${c.message}`;
    });
    $('#terminalOutput').innerHTML = lines.join('<br>');
    if (head.commit) {
      $('#heroHash').innerHTML = head.commit.slice(0, 44) + '<span class="flash">' + head.commit.slice(44, 64) + '</span>';
    }
  }
}

function updateBranchSelect() {
  const sel = $('#branchSelect');
  const branches = repoState?.branches || [];
  sel.innerHTML = branches.map((b) => `<option value="${b.name}" ${b.is_current ? 'selected' : ''}>${b.name}${b.is_current ? ' *' : ''}</option>`).join('');
}

function applyRepoState(data, showCmdToast = false) {
  if (!data) return;
  repoState = data;
  backendOnline = true;
  $('#backendMode').textContent = 'C11 BACKEND · LIVE';

  if (showCmdToast && data.command_result?.message) toast(data.command_result.message);

  files = {};
  (data.working_files || []).forEach((wf) => { files[wf.path] = wf.content; });
  const names = Object.keys(files);
  if (!activeFile || !(activeFile in files)) activeFile = names[0] || null;
  dirtyLocal = false;

  renderFiles(); renderTabs(); renderEditor(); updateBadges(); updateBranchSelect();

  const commits = data.commits || [];
  if (!selectedCommitHash || !commits.some((c) => c.hash === selectedCommitHash)) {
    selectedCommitHash = data.head?.commit || commits[0]?.hash || null;
  }
  const selObj = commits.find((c) => c.hash === selectedCommitHash);
  if (selObj) {
    $('#selectedCommit').textContent = `${selObj.short_hash.slice(0, 7)} · ${selObj.message}`;
    $('#selectedHash').textContent = `hash: ${selObj.hash}`;
    renderTree(repoState, selObj.tree, selObj.short_hash);
  } else {
    renderTree(repoState, null);
  }

  drawDag(repoState, selectedCommitHash, onSelectCommit, (b) => doCheckout(b));
  updateStorageMeter(repoState);
  updateHeroTerminal();
  buildArenaFromState(repoState);
}

window.addEventListener('DOMContentLoaded', () => {
  document.documentElement.classList.add('js-ready');
  initEffects();

  $$('[data-scroll]').forEach((b) => b.addEventListener('click', () => scrollToId(b.dataset.scroll)));
  $$('.navbtn').forEach((b) => b.addEventListener('click', () => scrollToId(b.dataset.target)));

  $('#editorArea').addEventListener('input', () => {
    if (!activeFile) return;
    files[activeFile] = $('#editorArea').value;
    dirtyLocal = true;
    const lines = files[activeFile].split('\n');
    $('#editor').innerHTML = lines.map((l, i) => `<div class="code"><span class="ln">${i + 1}</span><span class="src">${syntax(l)}</span></div>`).join('');
    updateBadges();
  });

  $('#saveFileBtn').onclick = () => saveActiveFile(true);
  $('#deleteFileBtn').onclick = deleteActiveFile;
  $('#stageBtn').onclick = stageActiveFile;
  $('#unstageBtn').onclick = unstageActiveFile;
  $('#stageAllBtn').onclick = stageAll;
  $('#commitBtn').onclick = createCommit;
  $('#addBranch').onclick = createBranch;
  $('#deleteBranchBtn').onclick = deleteBranch;
  $('#checkoutBtn').onclick = () => doCheckout();
  $('#mergeBtn').onclick = doMerge;
  $('#pulseGraph').onclick = pulseGraph;
  $('#newFileBtn').onclick = newFile;
  $('#refreshBtn').onclick = async () => {
    const d = await apiGet('/api/state');
    applyRepoState(d, false);
    toast('synced with minigit.exe');
  };

  if (window.ResizeObserver) {
    new ResizeObserver(() => {
      if (repoState) drawDag(repoState, selectedCommitHash, onSelectCommit, (b) => doCheckout(b));
    }).observe($('#dag'));
    new ResizeObserver(() => buildArenaFromState(repoState)).observe($('#arenaBody'));
  }

  $$('.speed button').forEach((b) => {
    b.onclick = () => {
      $$('.speed button').forEach((x) => x.classList.remove('active'));
      b.classList.add('active');
      arenaSpeed = +b.dataset.speed;
    };
  });
  $('#traceLca').onclick = () => traceLca(repoState, arenaSpeed, toast);

  // Command palette & CLI deck
  const commands = [
    { cmd: 'minigit init', desc: 'initialize a repository', action: 'init' },
    { cmd: 'minigit add .', desc: 'stage working tree (4 KB streamed SHA-256)', action: 'add' },
    { cmd: 'minigit rm <file>', desc: 'unstage file from index', action: 'rm' },
    { cmd: 'minigit commit -m "..."', desc: 'build Merkle tree & write commit node', action: 'commit' },
    { cmd: 'minigit branch <name>', desc: 'create a lightweight branch pointer', action: 'branch' },
    { cmd: 'minigit branch -d <name>', desc: 'delete a branch pointer', action: 'delbranch' },
    { cmd: 'minigit checkout <target>', desc: 'reconstruct working tree from Merkle snapshot', action: 'checkout' },
    { cmd: 'minigit merge <branch>', desc: 'trace BFS LCA and create 2-parent merge commit', action: 'merge' },
  ];
  const palette = $('#palette'), pinput = $('#paletteInput'), plist = $('#paletteList');
  let psel = 0;

  function renderPalette(q = '') {
    const list = commands.filter((c) => (c.cmd + c.desc).toLowerCase().includes(q.toLowerCase()));
    psel = Math.min(psel, Math.max(0, list.length - 1));
    plist.innerHTML = list.map((c, i) => `<div class="pitem ${i === psel ? 'selected' : ''}" data-action="${c.action}"><div class="picon">${c.action.slice(0, 2).toUpperCase()}</div><div><div class="pname">${c.cmd}</div><div class="pdesc">${c.desc}</div></div><div class="pkey">${i === psel ? '↵' : ''}</div></div>`).join('');
    $$('.pitem', plist).forEach((x) => { x.onclick = () => execAction(x.dataset.action); });
  }
  function openPalette() { palette.classList.add('open'); renderPalette(''); pinput.value = ''; setTimeout(() => pinput.focus(), 30); }
  function closePalette() { palette.classList.remove('open'); }
  async function execAction(a) {
    closePalette();
    if (a === 'init') { const d = await apiPost('/api/init', {}); applyRepoState(d, true); }
    if (a === 'add') { scrollToId('studio'); await stageAll(); }
    if (a === 'rm') { scrollToId('studio'); await unstageActiveFile(); }
    if (a === 'commit') { scrollToId('studio'); await createCommit(); }
    if (a === 'branch') { scrollToId('studio'); await createBranch(); }
    if (a === 'delbranch') { scrollToId('studio'); await deleteBranch(); }
    if (a === 'checkout') { scrollToId('studio'); await doCheckout(); }
    if (a === 'merge') { scrollToId('studio'); await doMerge(); }
  }

  $('#openPalette').onclick = openPalette;
  palette.addEventListener('click', (e) => { if (e.target === palette) closePalette(); });
  pinput.addEventListener('input', (e) => { psel = 0; renderPalette(e.target.value); });
  pinput.addEventListener('keydown', (e) => {
    const items = $$('.pitem', plist);
    if (e.key === 'ArrowDown') { e.preventDefault(); psel = Math.min(psel + 1, items.length - 1); renderPalette(pinput.value); }
    if (e.key === 'ArrowUp') { e.preventDefault(); psel = Math.max(psel - 1, 0); renderPalette(pinput.value); }
    if (e.key === 'Enter' && items[psel]) execAction(items[psel].dataset.action);
    if (e.key === 'Escape') closePalette();
  });
  addEventListener('keydown', (e) => {
    if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') { e.preventDefault(); openPalette(); }
    if (e.key === 'Escape') closePalette();
  });
  $$('.pill').forEach((b) => { b.onclick = () => execAction(b.dataset.command); });

  function renderCli(q = '') {
    const list = $('#cliList');
    list.innerHTML = commands
      .filter((x) => (x.cmd + x.desc).toLowerCase().includes(q.toLowerCase()))
      .map((x) => `<div class="cli-item"><div class="cli-cmd">${x.cmd}</div><div class="cli-desc">${x.desc}</div><button class="copy" data-copy="${x.cmd}">COPY</button></div>`)
      .join('');
    $$('.copy', list).forEach((b) => {
      b.onclick = async () => {
        try { await navigator.clipboard.writeText(b.dataset.copy); toast(b.dataset.copy + ' · copied'); }
        catch (_) { toast(b.dataset.copy + ' · clipboard unavailable'); }
      };
    });
  }
  renderCli();
  $('#cliSearch').addEventListener('input', (e) => renderCli(e.target.value));

  // SHA-256 Avalanche Lab
  async function sha256(text) {
    const data = new TextEncoder().encode(text);
    const buf = await crypto.subtle.digest('SHA-256', data);
    return [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, '0')).join('');
  }
  const matrix = $('#hashMatrix');
  for (let i = 0; i < 256; i++) { const d = document.createElement('div'); d.className = 'bit'; matrix.appendChild(d); }
  let prevBits = '';
  async function updateHash() {
    const h = await sha256($('#shaInput').value);
    const bits = h.match(/.{2}/g).map((x) => parseInt(x, 16).toString(2).padStart(8, '0')).join('');
    const old = prevBits || bits;
    let flips = 0;
    $$('.bit', matrix).forEach((d, i) => {
      d.className = 'bit ' + (bits[i] === '1' ? 'on' : '');
      if (bits[i] !== old[i]) { d.classList.add('changed'); flips++; }
    });
    $('#bitFlipCount').textContent = flips + ' / 256';
    prevBits = bits;
  }
  $('#shaInput').addEventListener('input', updateHash);
  updateHash();

  $('#cycleToggle').onclick = () => {
    const on = $('#cycleToggle').classList.toggle('on');
    if (on) {
      $('#cycleTitle').textContent = 'Cycle rejected';
      $('#cycleDetail').textContent = 'edge C → A would violate DAG';
      $('#guardState').textContent = 'BLOCKED · topological order preserved';
      toast('cycle rejected · DAG invariant safe');
    } else {
      $('#cycleTitle').textContent = 'Cycle blocked';
      $('#cycleDetail').textContent = 'DAG invariant preserved';
      $('#guardState').textContent = 'A → B → C · no path back to A';
    }
  };

  const steps = $$('.step'), edges = $$('.arch-edge'), nodes = $$('.arch-node');
  function setStep(i) {
    steps.forEach((s, j) => s.classList.toggle('active', j === i));
    edges.forEach((e, j) => e.classList.toggle('active', j <= i));
    nodes.forEach((n, j) => n.classList.toggle('active', j === i || (j === 4 && i === 3)));
  }
  steps.forEach((s) => { s.onclick = () => setStep(+s.dataset.step); });
  addEventListener('scroll', () => {
    const r = $('#arch').getBoundingClientRect();
    const p = Math.max(0, Math.min(1, (innerHeight * 0.6 - r.top) / (r.height - innerHeight * 0.25)));
    setStep(Math.min(3, Math.floor(p * 4)));
  }, { passive: true });

  // Boot: connect to server.py -> minigit.exe
  (async () => {
    try {
      const data = await apiGet('/api/state');
      applyRepoState(data, false);
    } catch (_) {
      $('#backendMode').textContent = 'OFFLINE DEMO';
      $('#repoStatus').textContent = 'offline · run python server.py';
      $('#terminalOutput').innerHTML = 'offline · run <span style="color:#d8ff3e">python server.py</span> to connect C11 backend';
      buildArenaFromState(null);
    }
  })();
});
