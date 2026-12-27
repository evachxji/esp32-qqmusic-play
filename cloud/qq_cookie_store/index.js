const http = require('http');
const tcb = require('@cloudbase/node-sdk');

const COLLECTION = 'qq_cookie_kv';
const DOC_ID = 'latest';
const app = tcb.init({ env: tcb.SYMBOL_CURRENT_ENV });
const db = app.database();
let colReady = false;

async function ensureCollection() {
  if (colReady) return;
  try { await db.createCollection(COLLECTION); } catch (e) { /* exists */ }
  colReady = true;
}

function send(res, code, body) {
  res.writeHead(code, { 'Content-Type': 'text/plain; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(body);
}

const server = http.createServer(async (req, res) => {
  try {
    const url = new URL(req.url, 'http://localhost');
    const tokenHeader = (req.headers['x-upload-token'] || '').trim();

    if (req.method === 'POST' || req.method === 'PUT') {
      if (!process.env.COOKIE_UPLOAD_TOKEN || tokenHeader !== process.env.COOKIE_UPLOAD_TOKEN) {
        return send(res, 403, 'FORBIDDEN');
      }
      let raw = '';
      for await (const chunk of req) {
        raw += chunk.toString('utf8');
        if (raw.length > 20000) return send(res, 400, 'TOO_LARGE');
      }
      raw = raw.trim();
      if (!raw.includes('uin=') || (!raw.includes('qm_keyst=') && !raw.includes('qqmusic_key=')) || raw.length < 200 || raw.length > 16000) {
        return send(res, 400, 'INVALID_COOKIE');
      }
      await ensureCollection();
      const now = Date.now();
      await db.collection(COLLECTION).doc(DOC_ID).set({ cookie: raw, updatedAt: now });
      return send(res, 200, 'OK updatedAt=' + now);
    }

    // GET: read latest cookie with read token (?k=...)
    const rkey = url.searchParams.get('k') || req.headers['x-read-token'] || '';
    if (!process.env.COOKIE_READ_TOKEN || rkey !== process.env.COOKIE_READ_TOKEN) {
      return send(res, 403, 'FORBIDDEN');
    }
    await ensureCollection();
    const r = await db.collection(COLLECTION).doc(DOC_ID).get();
    const data = Array.isArray(r.data) ? r.data[0] : r.data;
    if (!data || !data.cookie) return send(res, 404, 'NO_COOKIE');
    return send(res, 200, data.cookie);
  } catch (e) {
    return send(res, 500, 'ERR ' + String(e && e.message || e));
  }
});

server.listen(Number(process.env.PORT || 9000), '0.0.0.0');
