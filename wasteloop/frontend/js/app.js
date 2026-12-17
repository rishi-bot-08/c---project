// ---------------------------------------------------------------------------
// WasteLoop frontend. All business logic (waste classification, EcoPoints,
// daily limit, collector confirmation, rewards) lives in the C++ backend;
// this file only renders what the API returns.
// ---------------------------------------------------------------------------
let currentPoints = 0;
let lastPickupBatch = [];          // [{ trackingId, collector }] from the latest form submission

const rateIcons = { 'Organic': '🌾', 'E-waste': '🔌', 'Metal': '🔩', 'Plastic': '🧴', 'Cardboard': '📦', 'Paper': '📄', 'Mixed / General': '♻️' };

function escapeHtml(str) {
  const div = document.createElement('div');
  div.textContent = String(str);
  return div.innerHTML;
}
const sleep = (ms) => new Promise(r => setTimeout(r, ms));

// ---------------------------------------------------------------------------
// Tabs
// ---------------------------------------------------------------------------
function goTab(name) {
  document.querySelectorAll('section').forEach(s => s.classList.remove('active'));
  document.getElementById(name).classList.add('active');
  document.querySelectorAll('.tabs button').forEach(b => b.classList.toggle('active', b.dataset.tab === name));
  window.scrollTo({ top: 0, behavior: 'instant' });
  if (name === 'dash') renderDash();
  if (name === 'rewards') renderRewards();
}
document.getElementById('tabs').addEventListener('click', e => {
  const btn = e.target.closest('button[data-tab]');
  if (btn) goTab(btn.dataset.tab);
});

// ---------------------------------------------------------------------------
// Toast + points display
// ---------------------------------------------------------------------------
function toast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.classList.add('show');
  clearTimeout(el._timer);
  el._timer = setTimeout(() => el.classList.remove('show'), 2800);
}

function syncPoints(total) {
  if (typeof total === 'number') currentPoints = total;
  document.getElementById('navPoints').textContent = currentPoints;
  const rp = document.getElementById('rewardsPoints');
  if (rp) rp.textContent = currentPoints;
  renderTiers(currentPoints);
}

// ---------------------------------------------------------------------------
// Celebration popup — confetti + cheering badge whenever EcoPoints are earned
// ---------------------------------------------------------------------------
const confettiColors = ['#E7A233', '#3D6B4A', '#8B5A2B', '#2A6B85', '#C1443A', '#5C8A68'];
function celebrate(points) {
  const overlay = document.getElementById('celebrateOverlay');
  if (!overlay) return;
  overlay.innerHTML = '';
  const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  if (!reduceMotion) {
    for (let i = 0; i < 44; i++) {
      const piece = document.createElement('div');
      piece.className = 'confetti-piece';
      piece.style.left = Math.random() * 100 + 'vw';
      piece.style.background = confettiColors[Math.floor(Math.random() * confettiColors.length)];
      piece.style.width = (6 + Math.random() * 6) + 'px';
      piece.style.height = (10 + Math.random() * 8) + 'px';
      piece.style.animationDuration = (1.5 + Math.random() * 1.3) + 's';
      piece.style.animationDelay = (Math.random() * 0.3) + 's';
      overlay.appendChild(piece);
    }
  }
  const cheerKeys = ['celebrate_cheer1', 'celebrate_cheer2', 'celebrate_cheer3'];
  const cheer = t(cheerKeys[Math.floor(Math.random() * cheerKeys.length)]);
  const badge = document.createElement('div');
  badge.className = 'celebrate-badge';
  badge.innerHTML = `<div class="pts">+${points} ${t('nav_pts')}</div><div class="cheer">${cheer}</div>`;
  overlay.appendChild(badge);
  clearTimeout(overlay._clearTimer);
  overlay._clearTimer = setTimeout(() => { overlay.innerHTML = ''; }, 2500);
}

// ---------------------------------------------------------------------------
// Hero loop diagram + business flywheel
// ---------------------------------------------------------------------------
const loopStageKeys = ['loop_request', 'loop_classify', 'loop_route', 'loop_value', 'loop_reward', 'loop_redeem'];
function drawLoop() {
  const g = document.getElementById('loopNodes');
  g.innerHTML = '';
  const r = 118, cx = 160, cy = 160;
  loopStageKeys.forEach((key, i) => {
    const angle = (i / loopStageKeys.length) * Math.PI * 2 - Math.PI / 2;
    const x = cx + r * Math.cos(angle), y = cy + r * Math.sin(angle);
    const node = document.createElementNS('http://www.w3.org/2000/svg', 'g');
    node.innerHTML = `<circle cx="${x}" cy="${y}" r="4.5" fill="#E7A233"/><text x="${x}" y="${y + (Math.sin(angle) > 0 ? 20 : -12)}" text-anchor="middle">${t(key)}</text>`;
    g.appendChild(node);
  });
}
function drawFlywheel() {
  const el = document.getElementById('flywheel');
  const keys = ['business_fw1', 'business_fw2', 'business_fw3', 'business_fw4', 'business_fw5', 'business_fw6', 'business_fw7', 'business_fw8'];
  el.innerHTML = keys.map((k, i) => `<span class="fw-step">${t(k)}</span>` + (i < keys.length - 1 ? '<span class="fw-arrow">→</span>' : '')).join('');
}

// ---------------------------------------------------------------------------
// EcoPoints rate table (rates come from the backend — single source of truth)
// ---------------------------------------------------------------------------
async function renderRates() {
  const el = document.getElementById('rateGrid');
  if (!el) return;
  try {
    const { rates } = await apiGet('/rates');
    el.innerHTML = rates.map(r => `
      <div class="market-card">
        <span class="ic">${rateIcons[r.label] || '♻️'}</span>
        <h3>${escapeHtml(r.label)}</h3>
        <p class="mono" style="font-weight:600; color:var(--marigold-deep);">${r.rate} ${t('pickup_rate_unit')}</p>
      </div>`).join('');
  } catch (err) {
    el.innerHTML = `<p class="hint">${escapeHtml(tFormat('pickup_backend_error', { err: err.message }))}</p>`;
  }
}

// ---------------------------------------------------------------------------
// Request Pickup
// ---------------------------------------------------------------------------
function simulateVoice() {
  const btn = document.getElementById('micBtn');
  const box = document.getElementById('wasteDesc');
  const existing = box.value.trim();
  startVoiceCapture(btn, t('pickup_mic'), voiceSamples, {
    onUpdate: (text) => { box.value = existing ? existing + ' ' + text : text; },
    onFinal: (text) => { if (text) { box.value = existing ? existing + ' ' + text : text; toast(t('common_voice_captured')); } },
  });
}

async function submitPickup() {
  const desc = document.getElementById('wasteDesc').value.trim();
  if (!desc) { toast(t('pickup_describe_first')); return; }
  const address = document.getElementById('address').value.trim();
  if (!address) { toast(t('pickup_address_required')); return; }
  const qtySel = document.getElementById('qty');
  const locSel = document.getElementById('loc');
  const quantityValue = qtySel.value;
  const quantityText = qtySel.options[qtySel.selectedIndex].textContent.trim();
  const locationText = locSel.options[locSel.selectedIndex].textContent.trim();

  const panel = document.getElementById('resultPanel');
  panel.classList.remove('idle');
  panel.innerHTML = `<div class="thinking"><div class="spinner"></div><p>${t('pickup_think1')}</p></div>`;
  const msgKeys = ['pickup_think1', 'pickup_think2', 'pickup_think3'];
  let i = 0;
  const iv = setInterval(() => { i++; const p = panel.querySelector('p'); if (p && i < msgKeys.length) p.textContent = t(msgKeys[i]); }, 550);

  let result;
  try {
    [result] = await Promise.all([
      apiPost('/pickup', { description: desc, quantity: quantityValue, location: locationText, address }),
      sleep(1750),
    ]);
  } catch (err) {
    clearInterval(iv);
    if (err.code === 'daily_limit') {
      panel.innerHTML = `<div class="result-card"><p style="font-weight:500;">⏰ ${escapeHtml(t('pickup_daily_limit_message'))}</p></div>`;
      toast(t('pickup_daily_limit_toast'));
    } else {
      panel.innerHTML = `<div class="result-card"><p>${escapeHtml(tFormat('pickup_backend_error', { err: err.message }))}</p></div>`;
    }
    return;
  }
  clearInterval(iv);

  const items = result.items;
  lastPickupBatch = items.map(it => ({ trackingId: it.trackingId, collector: it.collector }));

  const cardsHtml = items.map(it => `
    <div class="result-card" style="${items.length > 1 ? 'padding-bottom:20px; margin-bottom:18px; border-bottom:1px dashed var(--line);' : ''}">
      <div class="result-top">
        <div><span class="tag ${escapeHtml(it.tag)}" style="margin-bottom:8px;">${escapeHtml(it.label)}</span><div class="result-cat">${escapeHtml(it.label)} ${t('pickup_confirmed')}</div></div>
        <div class="points-badge" id="pickupPointsBadge-${it.trackingId}" style="background:var(--paper-dim); color:var(--ink); border:1px solid var(--line);">${t('pickup_points_pending')}</div>
      </div>
      <div class="result-row"><span>${t('pickup_row_qty')}</span><span>${escapeHtml(quantityText)}</span></div>
      <div class="result-row"><span>${t('pickup_row_loc')}</span><span>${escapeHtml(locationText)}</span></div>
      <div class="result-row"><span>${t('pickup_row_address')}</span><span style="text-align:right; max-width:60%;">${escapeHtml(address)}</span></div>
      <div class="result-row"><span>${t('pickup_row_routed')}</span><span>${escapeHtml(it.dest)}</span></div>
      <div class="result-row"><span>${t('pickup_row_collector')}</span><span>${escapeHtml(it.collector)}</span></div>
      <div class="result-row"><span>${t('pickup_row_status')}</span><span id="pickupStatusVal-${it.trackingId}">${t(it.statusKey)}</span></div>
      <div class="track-id">${t('pickup_tracking')}: ${it.trackingId}</div>
      <button class="btn btn-dark btn-sm" id="pickupConfirmBtn-${it.trackingId}" style="margin-top:14px;" onclick="confirmCollectorPickup('${it.trackingId}')">${escapeHtml(tFormat('pickup_collector_confirm_btn', { collector: it.collector }))}</button>
      <p class="hint" style="margin-top:8px;">${t('pickup_collector_confirm_note')}</p>
    </div>`).join('');

  const headerHtml = items.length > 1
    ? `<div class="hint mono" style="margin-bottom:16px; text-transform:uppercase; letter-spacing:0.04em;">${tFormat('pickup_multi_summary', { count: items.length })}</div>` : '';
  const confirmAllHtml = items.length > 1
    ? `<button class="btn btn-primary btn-sm" style="width:100%; justify-content:center; margin-top:4px;" onclick="confirmAllPickups()">${t('pickup_confirm_all_btn')}</button>` : '';

  panel.innerHTML = headerHtml + cardsHtml + confirmAllHtml;
  toast(t('pickup_requested_toast'));
}

// The "third person" (collector) confirmation — simulated with a button for the demo.
// Used by BOTH the Request Pickup cards and the Voice Assistant chat bubble.
async function confirmCollectorPickup(trackingId, silent) {
  const btn = document.getElementById(`pickupConfirmBtn-${trackingId}`);
  if (btn) { btn.disabled = true; btn.style.opacity = '0.4'; btn.style.cursor = 'not-allowed'; }
  try {
    const r = await apiPost('/confirm', { trackingId });
    const statusEl = document.getElementById(`pickupStatusVal-${trackingId}`);
    if (statusEl) statusEl.textContent = t(r.statusKey);
    const badgeEl = document.getElementById(`pickupPointsBadge-${trackingId}`);
    if (badgeEl) {
      badgeEl.textContent = `+${r.points} pts`;
      badgeEl.style.background = 'var(--marigold)';
      badgeEl.style.color = 'var(--ink)';
      badgeEl.style.border = 'none';
    }
    syncPoints(r.totalPoints);
    if (!silent) {
      celebrate(r.points);
      toast(tFormat('pickup_confirmed_toast', { points: r.points, collector: r.collector }));
    }
    if (document.querySelector('.tabs button.active')?.dataset.tab === 'dash') renderDash();
    return r;
  } catch (err) {
    if (err.code !== 'already_confirmed') {
      if (btn) { btn.disabled = false; btn.style.opacity = ''; btn.style.cursor = ''; }
      toast(err.message);
    }
    return null;
  }
}

async function confirmAllPickups() {
  let total = 0;
  for (const p of lastPickupBatch) {
    const r = await confirmCollectorPickup(p.trackingId, true);
    if (r) total += r.points;
  }
  if (total > 0) {
    celebrate(total);
    const names = lastPickupBatch.map(p => p.collector.split(' — ')[0]).join(', ');
    toast(tFormat('pickup_confirmed_toast', { points: total, collector: names }));
  }
}

// ---------------------------------------------------------------------------
// Voice assistant chat — the backend returns an "intent"; we phrase it in the
// user's language here.
// ---------------------------------------------------------------------------
function pushMsg(content, who, isHtml) {
  const log = document.getElementById('chatLog');
  const div = document.createElement('div');
  div.className = 'msg ' + who;
  if (isHtml) div.innerHTML = content; else div.textContent = content;
  log.appendChild(div);
  log.scrollTop = log.scrollHeight;
}
function sendChatFromInput() {
  const inp = document.getElementById('chatInput');
  const v = inp.value.trim();
  if (!v) return;
  inp.value = '';
  sendChat(v);
}
async function sendChat(text) {
  pushMsg(text, 'user', false);
  try {
    const r = await apiPost('/assistant', { message: text });
    pushMsg(assistantHtml(r), 'bot', true);
  } catch (err) {
    pushMsg(escapeHtml(tFormat('voice_backend_error', { err: err.message })), 'bot', true);
  }
}
function assistantHtml(r) {
  switch (r.intent) {
    case 'pickup': {
      const text = escapeHtml(tFormat('assistant_pickup_reply', { category: r.category.toLowerCase(), dest: r.dest, collector: r.collector, points: r.points, trackingId: r.trackingId }));
      return `${text}<br>
        <button class="btn btn-dark btn-sm" id="pickupConfirmBtn-${r.trackingId}" style="margin-top:10px;" onclick="confirmFromChat('${r.trackingId}')">${escapeHtml(tFormat('pickup_collector_confirm_btn', { collector: r.collector }))}</button>
        <div class="hint" style="margin-top:6px;">${t('pickup_collector_confirm_note')}</div>`;
    }
    case 'pickup_limit': return escapeHtml(t('assistant_pickup_limit_reply'));
    case 'points':       return escapeHtml(tFormat('assistant_points_reply', { points: r.points }));
    case 'rewards':      return escapeHtml(tFormat('assistant_rewards_reply', { points: r.points }));
    case 'track':        return escapeHtml(tFormat('assistant_track_found', { label: r.label, status: t(r.statusKey), id: r.id }));
    case 'track_none':   return escapeHtml(t('assistant_track_none'));
    case 'report':       return escapeHtml(t('assistant_report_reply'));
    case 'reminder':     return escapeHtml(t('assistant_reminder_reply'));
    case 'question':     return escapeHtml(t('assistant_question_reply'));
    default:             return escapeHtml(t('assistant_fallback_reply'));
  }
}
async function confirmFromChat(trackingId) {
  const r = await confirmCollectorPickup(trackingId);
  if (r) pushMsg(escapeHtml(tFormat('assistant_confirmed_reply', { collector: r.collector, points: r.points })), 'bot', true);
}
function voiceMicToChat() {
  const btn = document.getElementById('voiceMicBtn');
  const input = document.getElementById('chatInput');
  startVoiceCapture(btn, '🎙️', voiceSamples, {
    onUpdate: (text) => { input.value = text; },
    onFinal: (text) => { if (text) { input.value = text; sendChatFromInput(); } },
  });
}

// ---------------------------------------------------------------------------
// Rewards
// ---------------------------------------------------------------------------
async function renderRewards() {
  const grid = document.getElementById('rewardGrid');
  try {
    const { rewards, balance } = await apiGet('/rewards');
    grid.innerHTML = rewards.map(r => `
      <div class="reward-card">
        <div class="reward-icon">${r.icon}</div>
        <h3>${escapeHtml(r.name)}</h3>
        <span class="brand-tag">${t('rewards_sponsored_by')} ${escapeHtml(r.brand)}</span>
        <div class="reward-cost mono">${r.cost} ${t('rewards_pts')}</div>
        <button class="redeem-btn" ${balance < r.cost ? 'disabled' : ''} onclick="redeem('${r.id}')">${t('rewards_redeem')}</button>
      </div>`).join('');
    syncPoints(balance);
  } catch (err) {
    grid.innerHTML = `<p>${escapeHtml(tFormat('rewards_load_error', { err: err.message }))}</p>`;
  }
}
async function redeem(rewardId) {
  try {
    const r = await apiPost('/redeem', { rewardId });
    syncPoints(r.totalPoints);
    await renderRewards();
    toast(tFormat('rewards_redeemed_toast', { name: r.redeemed }));
  } catch (err) { toast(err.message); }
}

const tierDefs = [
  { key: 'rewards_tier1', descKey: 'rewards_tier1_d', icon: '🥉' },
  { key: 'rewards_tier2', descKey: 'rewards_tier2_d', icon: '🥈' },
  { key: 'rewards_tier3', descKey: 'rewards_tier3_d', icon: '🏆' },
];
function levelKeyFor(points) {
  if (points >= 1500) return 'rewards_tier3';
  if (points >= 600) return 'rewards_tier2';
  return 'rewards_tier1';
}
function renderTiers(points) {
  const el = document.getElementById('tierGrid');
  if (!el) return;
  const current = levelKeyFor(points || 0);
  el.innerHTML = tierDefs.map(tier => `<div class="tier-card ${tier.key === current ? 'active' : ''}"><span class="ic">${tier.icon}</span><h3>${t(tier.key)}</h3><p>${t(tier.descKey)}</p></div>`).join('');
  const dashLevelEl = document.getElementById('dashLevel');
  if (dashLevelEl) dashLevelEl.textContent = t(current);
}

// ---------------------------------------------------------------------------
// WasteWatch
// ---------------------------------------------------------------------------
async function submitReport() {
  const desc = document.getElementById('watchDesc').value.trim();
  if (!desc) { toast(t('watch_describe_first')); return; }
  const panel = document.getElementById('watchPanel');
  panel.classList.remove('idle');
  try {
    const r = await apiPost('/wastewatch', { description: desc });
    panel.innerHTML = `<div class="result-card">
        <div class="result-top">
          <div class="report-id-box" style="margin-bottom:0; flex:1;"><div class="lbl">${t('watch_id_label')}</div><div class="id">${r.reportId}</div></div>
          <div class="points-badge">+${r.points} pts</div>
        </div>
        <ul class="status-track" style="margin-top:20px;">
          <li class="done"><div class="t">${t('watch_s1_t')}</div><div class="d">${t('watch_s1_d')}</div></li>
          <li class="current"><div class="t">${t('watch_s2_t')}</div><div class="d">${t('watch_s2_d')}</div></li>
          <li><div class="t">${t('watch_s3_t')}</div><div class="d">${t('watch_s3_d')}</div></li>
          <li><div class="t">${t('watch_s4_t')}</div><div class="d">${t('watch_s4_d')}</div></li>
        </ul>
        <div class="anon-note">${t('watch_anon_note')}</div></div>`;
    syncPoints(r.totalPoints);
    celebrate(r.points);
    toast(tFormat('watch_submitted_toast', { points: r.points }));
  } catch (err) {
    panel.innerHTML = `<p>${escapeHtml(tFormat('watch_backend_error', { err: err.message }))}</p>`;
  }
}

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------
async function renderDash() {
  try {
    const d = await apiGet('/dashboard');
    document.getElementById('dashPoints').textContent = d.points;
    document.getElementById('dashPickups').textContent = d.pickups;
    document.getElementById('dashReports').textContent = d.reports;
    document.getElementById('lbYou').textContent = d.points + ' ' + t('dash_pts');
    const list = document.getElementById('histList');
    list.innerHTML = d.history.length === 0
      ? `<div class="hist-empty">${t('dash_empty_hist')}</div>`
      : d.history.map(h => `<div class="hist-row"><span>${escapeHtml(h.type)} · ${escapeHtml(h.label)}</span><span class="mono">${escapeHtml(h.points || '')}</span></div>`).join('');
    syncPoints(d.points);
  } catch (err) {
    document.getElementById('histList').innerHTML = `<p>${escapeHtml(tFormat('dash_backend_error', { err: err.message }))}</p>`;
  }
}

// ---------------------------------------------------------------------------
// Language switching — re-renders every tab's content
// ---------------------------------------------------------------------------
function applyLanguage(lang) {
  currentLang = lang;
  applyStaticTranslations();
  drawLoop();
  drawFlywheel();
  renderTiers(currentPoints);
  renderRewards();
  renderRates();
  renderDash();
}
document.getElementById('langSelect').addEventListener('change', e => applyLanguage(e.target.value));

// ---------------------------------------------------------------------------
// Initial load
// ---------------------------------------------------------------------------
drawLoop();
drawFlywheel();
renderTiers(0);
renderRates();
pushMsg(t('voice_greeting'), 'bot', false);
apiGet('/dashboard').then(d => syncPoints(d.points)).catch(err => toast(tFormat('dash_backend_error', { err: err.message })));
