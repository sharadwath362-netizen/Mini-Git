// Mini Git REST API client (talks to server.py -> minigit.exe --json)
export async function apiGet(url) {
  const res = await fetch(url, { cache: 'no-store' });
  return await res.json();
}

export async function apiPost(url, body = {}) {
  const res = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  return await res.json();
}
