// Thin wrapper around the WasteLoop C++ backend.
// When the C++ server serves this page (http://localhost:8080) the API is on the
// same origin, so a relative path works. If you open the page with VS Code's
// Live Server (port 5500) or straight from disk, we point at the backend directly.
const API_BASE = (location.protocol === 'file:' || location.port === '5500')
  ? 'http://localhost:8080/api'
  : '/api';

async function apiRequest(method, path, body) {
  const res = await fetch(API_BASE + path, {
    method,
    headers: body ? { 'Content-Type': 'application/json' } : undefined,
    body: body ? JSON.stringify(body) : undefined,
  });
  let data = {};
  try { data = await res.json(); } catch (e) { /* empty body */ }
  if (!res.ok) {
    const err = new Error(data.error || ('HTTP ' + res.status));
    err.code = data.error;
    err.status = res.status;
    throw err;
  }
  return data;
}
const apiGet = (path) => apiRequest('GET', path);
const apiPost = (path, body) => apiRequest('POST', path, body || {});
