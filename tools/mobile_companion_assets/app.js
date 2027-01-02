// SPDX-License-Identifier: AGPL-3.0-or-later
// HyperRoute Mobile & Tablet Companion PWA Client (Plan Item 1113)
// Zero external dependencies; offline-capable shell; Item 1109 exploded 3D compatible.
(() => {
  "use strict";

  const state = {
    sessionToken: null,
    sessionInfo: null,
    activeView: "home",
    workspace: null,
    parts: [],
    selectedPart: null,
    activeConversationId: "",
    // Active document in 2D canvas
    docPath: "",
    docResponse: null,
    netFilter: "",
    tool: "select", // select | wire | part | label
    measureMode: false,
    measureStart: null,
    measureEnd: null,
    wireStart: null,
    selectedItem: null,
    cam2d: { cx: 0, cy: 0, scale: 12 },
    // 3D viewer + Item 1109 exploded layer stackup state
    scene3d: null,
    cam3d: { yaw: -35, pitch: 32, zoom: 1.0, preset: "Perspective" },
    explodeT: 0.0,
    turntablePlaying: false,
    explodeCycle: false,
    showLayerLabels: true,
    animTimeSec: 0,
    lastFrameMs: 0,
  };

  const $ = (id) => document.getElementById(id);

  // Register offline PWA service worker safely.
  if ("serviceWorker" in navigator) {
    window.addEventListener("load", () => {
      navigator.serviceWorker.register("/sw.js").catch(() => {});
    });
  }

  let toastTimer = null;
  function showToast(msg, isError = false) {
    const el = $("toast-banner");
    el.textContent = msg;
    el.classList.toggle("error", Boolean(isError));
    el.classList.remove("hidden");
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.add("hidden"), 3200);
  }

  async function apiFetch(url, options = {}) {
    const headers = Object.assign({}, options.headers || {});
    if (state.sessionToken && !headers.Authorization) {
      headers.Authorization = `Bearer ${state.sessionToken}`;
    }
    if (options.body && !headers["Content-Type"]) {
      headers["Content-Type"] = "application/json";
    }
    const resp = await fetch(url, {
      method: options.method || "GET",
      headers,
      body: options.body,
      credentials: "same-origin",
    });
    const data = await resp.json().catch(() => ({}));
    if (!resp.ok) {
      const err = new Error(data.error || `HTTP ${resp.status}`);
      err.status = resp.status;
      err.code = data.code || "error";
      throw err;
    }
    return data;
  }

  // Clean disconnect/lock release on page unload.
  function sendDisconnectBeacon() {
    if (!state.sessionToken || !navigator.sendBeacon) return;
    try {
      const blob = new Blob([JSON.stringify({ session_token: state.sessionToken })], {
        type: "application/json",
      });
      navigator.sendBeacon("/api/session/disconnect", blob);
    } catch (_) {}
  }
  window.addEventListener("pagehide", sendDisconnectBeacon);

  // -------------------------------------------------------------------------
  // Auth & View-Only Mode Management
  // -------------------------------------------------------------------------

  function updateSessionUI() {
    const btn = $("btn-mode-toggle");
    const unlocked = Boolean(state.sessionInfo && state.sessionInfo.edit_unlocked);
    btn.textContent = unlocked ? "Edit Unlocked" : "View Only";
    btn.classList.toggle("view-only", !unlocked);
    btn.classList.toggle("edit-unlocked", unlocked);
    updateDocControls();
  }

  async function pairWithToken(pairingToken) {
    const errEl = $("auth-error");
    errEl.classList.add("hidden");
    try {
      const data = await apiFetch("/api/session", {
        method: "POST",
        headers: { Authorization: `Bearer ${pairingToken}` },
        body: JSON.stringify({}),
      });
      state.sessionToken = data.session_token;
      state.sessionInfo = data;
      $("auth-overlay").classList.add("hidden");
      updateSessionUI();
      await Promise.all([refreshWorkspace(), refreshParts("")]);
      showToast("Connected in View Only mode");
    } catch (err) {
      errEl.textContent = err.message || "Pairing failed";
      errEl.classList.remove("hidden");
    }
  }

  async function revokeSession() {
    if (state.sessionToken) {
      try {
        await apiFetch("/api/session/revoke", { method: "POST", body: JSON.stringify({}) });
      } catch (_) {}
    }
    state.sessionToken = null;
    state.sessionInfo = null;
    state.docResponse = null;
    state.scene3d = null;
    $("auth-overlay").classList.remove("hidden");
    $("pairing-token-input").value = "";
    updateSessionUI();
    showToast("Session revoked & locks released");
  }

  async function toggleEditMode() {
    if (!state.sessionToken) return;
    const next = !(state.sessionInfo && state.sessionInfo.edit_unlocked);
    try {
      state.sessionInfo = await apiFetch("/api/session/mode", {
        method: "POST",
        body: JSON.stringify({ edit_unlocked: next }),
      });
      updateSessionUI();
      showToast(next ? "Editing unlocked for this session" : "Locked back to View Only (edit locks released)");
    } catch (err) {
      showToast(err.message, true);
    }
  }

  // -------------------------------------------------------------------------
  // Navigation & Home Workspace
  // -------------------------------------------------------------------------

  function switchView(viewName) {
    state.activeView = viewName;
    document.querySelectorAll(".tab-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.view === viewName);
    });
    document.querySelectorAll(".view").forEach((v) => {
      v.classList.toggle("active", v.id === `view-${viewName}`);
    });
    if (viewName === "canvas") {
      requestAnimationFrame(() => {
        resizeCanvas2D();
        renderCanvas2D();
      });
    } else if (viewName === "3d") {
      if (state.docPath && state.docPath.endsWith(".kicad_pcb")) {
        load3DScene(state.docPath).then(() => {
          resizeCanvas3D();
          render3D();
        });
      } else {
        requestAnimationFrame(() => {
          resizeCanvas3D();
          render3D();
        });
      }
    }
  }

  async function refreshWorkspace() {
    const ws = await apiFetch("/api/workspace");
    state.workspace = ws;
    state.sessionInfo = ws.session;
    updateSessionUI();
    $("kicad-status-pill").textContent = ws.kicad_cli_available
      ? `KiCad ${ws.kicad_version || "CLI"}`
      : "KiCad CLI offline";
    renderDesignList($("workspace-designs"), ws.designs || [], "No KiCad designs yet. Create or clone a project.");
    renderDesignList($("recent-designs"), ws.recent_designs || [], "Open a design to see it here.");
    renderConversations(ws.conversations || []);
  }

  function renderDesignList(ul, items, emptyText) {
    ul.innerHTML = "";
    if (!items.length) {
      const li = document.createElement("li");
      li.className = "item-row empty-row";
      li.innerHTML = `<span class="item-sub">${emptyText}</span>`;
      ul.appendChild(li);
      return;
    }
    for (const item of items) {
      const li = document.createElement("li");
      li.className = "item-row";
      const drcText = item.last_check
        ? ` · ${item.last_check.kind.toUpperCase()}: ${item.last_check.errors ?? "?"}`
        : "";
      const meta = document.createElement("div");
      meta.className = "item-meta";
      meta.innerHTML = `<span class="item-title"></span><span class="item-sub"></span>`;
      meta.querySelector(".item-title").textContent = item.name;
      meta.querySelector(".item-sub").textContent = `${item.kind.toUpperCase()} · ${item.path}${drcText}`;

      const actions = document.createElement("div");
      actions.className = "item-actions";
      const openBtn = document.createElement("button");
      openBtn.type = "button";
      openBtn.className = "chip-btn";
      openBtn.textContent = "Open";
      openBtn.addEventListener("click", () => openDocument(item.path, "canvas"));
      actions.appendChild(openBtn);

      if (item.kind === "pcb") {
        const btn3d = document.createElement("button");
        btn3d.type = "button";
        btn3d.className = "chip-btn";
        btn3d.textContent = "3D";
        btn3d.addEventListener("click", () => openDocument(item.path, "3d"));
        actions.appendChild(btn3d);
      }
      li.appendChild(meta);
      li.appendChild(actions);
      ul.appendChild(li);
    }
  }

  function renderConversations(convs) {
    const ul = $("saved-conversations");
    ul.innerHTML = "";
    if (!convs.length) {
      const li = document.createElement("li");
      li.className = "item-row empty-row";
      li.innerHTML = `<span class="item-sub">No saved conversations yet.</span>`;
      ul.appendChild(li);
      return;
    }
    for (const conv of convs) {
      const li = document.createElement("li");
      li.className = "item-row";
      const meta = document.createElement("div");
      meta.className = "item-meta";
      const t = document.createElement("span");
      t.className = "item-title";
      t.textContent = conv.title;
      const s = document.createElement("span");
      s.className = "item-sub";
      s.textContent = `${conv.messages.length} msgs${conv.doc_path ? " · " + conv.doc_path : ""}`;
      meta.appendChild(t);
      meta.appendChild(s);

      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "chip-btn";
      btn.textContent = "Resume";
      btn.addEventListener("click", () => {
        state.activeConversationId = conv.id;
        renderAIMessages(conv.messages);
      });
      li.appendChild(meta);
      li.appendChild(btn);
      ul.appendChild(li);
    }
  }

  function renderAIMessages(messages) {
    const box = $("ai-messages");
    box.innerHTML = "";
    for (const m of messages) {
      const div = document.createElement("div");
      div.className = `ai-msg ${m.role}`;
      div.textContent = m.text;
      box.appendChild(div);
    }
    box.scrollTop = box.scrollHeight;
  }

  async function refreshParts(query) {
    const data = await apiFetch(`/api/parts?q=${encodeURIComponent(query || "")}`);
    state.parts = data.parts || [];
    if (!state.selectedPart && state.parts.length) {
      state.selectedPart = state.parts[0];
    }
    renderParts();
  }

  function renderParts() {
    const grid = $("parts-list");
    grid.innerHTML = "";
    if (state.selectedPart) {
      $("selected-part-pill").textContent = `Selected: ${state.selectedPart.name}`;
    }
    for (const p of state.parts) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "part-tile" + (state.selectedPart && state.selectedPart.id === p.id ? " selected" : "");
      btn.innerHTML = `<span class="item-title"></span><span class="item-sub"></span>`;
      btn.querySelector(".item-title").textContent = p.name;
      btn.querySelector(".item-sub").textContent = `${p.category} · ${p.package}`;
      btn.addEventListener("click", () => {
        state.selectedPart = p;
        renderParts();
        showToast(`Selected part: ${p.name}`);
      });
      grid.appendChild(btn);
    }
  }

  // -------------------------------------------------------------------------
  // Document Open, Nets Filter, DRC Badge, Undo/Redo/Save
  // -------------------------------------------------------------------------

  async function openDocument(relPath, targetView = "canvas") {
    try {
      const data = await apiFetch(`/api/doc?path=${encodeURIComponent(relPath)}`);
      state.docPath = relPath;
      state.docResponse = data;
      state.netFilter = "";
      state.wireStart = null;
      state.measureStart = null;
      state.measureEnd = null;
      state.selectedItem = null;
      $("active-doc-label").textContent = relPath;
      $("canvas-empty-state").classList.add("hidden");
      populateNetsAndLayers(data.document);
      fitCamera2D();
      updateDocControls();
      updateDRCBadge(data.last_check);
      switchView(targetView);
      await refreshWorkspace();
      if (targetView === "canvas") {
        // Trigger a live read-only DRC/ERC check in the background.
        runDRCCheck(false);
      }
    } catch (err) {
      showToast(err.message, true);
    }
  }

  function populateNetsAndLayers(doc) {
    const sel = $("nets-filter");
    const prev = state.netFilter;
    sel.innerHTML = `<option value="">All Nets (${(doc.nets || []).length})</option>`;
    for (const n of doc.nets || []) {
      const opt = document.createElement("option");
      opt.value = n.name;
      opt.textContent = n.name;
      sel.appendChild(opt);
    }
    sel.value = prev;

    const lsel = $("layer-select");
    lsel.innerHTML = "";
    const layers = doc.kind === "pcb"
      ? (doc.copper_layers || []).map((l) => l.canonical_name)
      : ["Schematic"];
    for (const name of layers) {
      const opt = document.createElement("option");
      opt.value = name;
      opt.textContent = name;
      lsel.appendChild(opt);
    }
  }

  function updateDocControls() {
    const unlocked = Boolean(state.sessionInfo && state.sessionInfo.edit_unlocked);
    const resp = state.docResponse;
    $("btn-undo").disabled = !(unlocked && resp && resp.undo_depth > 0);
    $("btn-redo").disabled = !(unlocked && resp && resp.redo_depth > 0);
    $("btn-save").disabled = !(unlocked && resp && resp.dirty);
    $("btn-undo").textContent = resp && resp.undo_depth ? `Undo (${resp.undo_depth})` : "Undo";
    $("btn-redo").textContent = resp && resp.redo_depth ? `Redo (${resp.redo_depth})` : "Redo";
    $("btn-save").textContent = resp && resp.dirty ? "Save*" : "Save";
  }

  function updateDRCBadge(check) {
    const badge = $("drc-badge");
    const prefix = state.docResponse && state.docResponse.kind === "schematic" ? "ERC" : "DRC";
    badge.classList.remove("pass", "fail", "incomplete", "neutral");
    if (!check) {
      badge.classList.add("neutral");
      badge.textContent = `${prefix}: --`;
      return;
    }
    if (!check.complete) {
      badge.classList.add("incomplete");
      badge.textContent = `${prefix}: ? (${check.incomplete_reason || "incomplete"})`;
    } else if (check.errors === 0) {
      badge.classList.add("pass");
      badge.textContent = `${prefix}: 0`;
    } else {
      badge.classList.add("fail");
      badge.textContent = `${prefix}: ${check.errors}`;
    }
  }

  function renderDRCDrawer(check) {
    if (!check) return;
    $("drc-drawer-title").textContent = `${check.kind.toUpperCase()} Report (${check.kicad_version || "offline"})`;
    $("drc-summary").textContent = check.complete
      ? `Errors: ${check.errors} · Warnings: ${check.warnings} · Unconnected: ${check.unconnected ?? 0}`
      : `Incomplete check: ${check.incomplete_reason}`;
    const ul = $("drc-findings-list");
    ul.innerHTML = "";
    if (!check.findings || !check.findings.length) {
      const li = document.createElement("li");
      li.className = "item-row";
      li.innerHTML = `<span class="item-sub">Zero findings reported.</span>`;
      ul.appendChild(li);
      return;
    }
    for (const f of check.findings.slice(0, 60)) {
      const li = document.createElement("li");
      li.className = "item-row";
      const posTxt = f.pos ? ` @ (${Number(f.pos.x).toFixed(2)}, ${Number(f.pos.y).toFixed(2)})` : "";
      li.innerHTML = `<div class="item-meta"><span class="item-title"></span><span class="item-sub"></span></div>`;
      li.querySelector(".item-title").textContent = `[${f.severity}] ${f.type}`;
      li.querySelector(".item-sub").textContent = `${f.description}${posTxt}`;
      ul.appendChild(li);
    }
  }

  async function runDRCCheck(openDrawer = true) {
    if (!state.docPath) return;
    try {
      const check = await apiFetch("/api/drc", {
        method: "POST",
        body: JSON.stringify({ path: state.docPath }),
      });
      if (state.docResponse) state.docResponse.last_check = check;
      updateDRCBadge(check);
      renderDRCDrawer(check);
      if (openDrawer) $("drc-drawer").classList.remove("hidden");
      renderCanvas2D();
    } catch (err) {
      showToast(err.message, true);
    }
  }

  function updateMeasureReadout(p1, p2) {
    if (!p1 || !p2) {
      $("measure-readout").textContent = "ΔX 0.00 · ΔY 0.00 · dist 0.00 mm";
      return;
    }
    const dx = p2.x - p1.x;
    const dy = p2.y - p1.y;
    const dist = Math.hypot(dx, dy);
    $("measure-readout").textContent = `ΔX ${dx.toFixed(2)} · ΔY ${dy.toFixed(2)} · dist ${dist.toFixed(2)} mm`;
  }

  async function sendEdit(op) {
    if (!state.docPath) {
      showToast("Open a design first", true);
      return;
    }
    if (!state.sessionInfo || !state.sessionInfo.edit_unlocked) {
      showToast("View Only mode active; explicitly unlock editing before mutating", true);
      return;
    }
    try {
      const updated = await apiFetch("/api/doc/edit", {
        method: "POST",
        body: JSON.stringify({ path: state.docPath, op }),
      });
      state.docResponse = updated;
      populateNetsAndLayers(updated.document);
      updateDocControls();
      renderCanvas2D();
      showToast(updated.edit_summary || "Edit applied");
    } catch (err) {
      showToast(err.message, true);
    }
  }

  // -------------------------------------------------------------------------
  // 2D Interactive Touch Schematic / PCB Canvas
  // -------------------------------------------------------------------------

  function resizeCanvas2D() {
    const stage = $("canvas-stage");
    const canvas = $("cad-canvas");
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = Math.max(300, stage.clientWidth);
    const h = Math.max(220, stage.clientHeight);
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
    canvas._dpr = dpr;
    canvas._w = w;
    canvas._h = h;
  }

  function fitCamera2D() {
    if (!state.docResponse) return;
    resizeCanvas2D();
    const b = state.docResponse.document.bounds_mm;
    const canvas = $("cad-canvas");
    const w = canvas._w || 360;
    const h = canvas._h || 400;
    state.cam2d.cx = (b.min_x + b.max_x) * 0.5;
    state.cam2d.cy = (b.min_y + b.max_y) * 0.5;
    const sx = (w * 0.8) / Math.max(5, b.width);
    const sy = (h * 0.8) / Math.max(5, b.height);
    state.cam2d.scale = Math.max(0.5, Math.min(80, Math.min(sx, sy)));
  }

  function worldToScreen2D(wx, wy) {
    const canvas = $("cad-canvas");
    const w = canvas._w || 360;
    const h = canvas._h || 400;
    return {
      x: (wx - state.cam2d.cx) * state.cam2d.scale + w * 0.5,
      y: (wy - state.cam2d.cy) * state.cam2d.scale + h * 0.5,
    };
  }

  function screenToWorld2D(sx, sy) {
    const canvas = $("cad-canvas");
    const w = canvas._w || 360;
    const h = canvas._h || 400;
    return {
      x: (sx - w * 0.5) / state.cam2d.scale + state.cam2d.cx,
      y: (sy - h * 0.5) / state.cam2d.scale + state.cam2d.cy,
    };
  }

  function renderCanvas2D() {
    const canvas = $("cad-canvas");
    const ctx = canvas.getContext("2d");
    const dpr = canvas._dpr || 1;
    const w = canvas._w || canvas.width;
    const h = canvas._h || canvas.height;
    ctx.save();
    ctx.scale(dpr, dpr);
    ctx.fillStyle = "#0a0e14";
    ctx.fillRect(0, 0, w, h);

    // Subtle grid
    const gridStep = state.cam2d.scale > 15 ? 1 : 5;
    const tl = screenToWorld2D(0, 0);
    const br = screenToWorld2D(w, h);
    ctx.strokeStyle = "rgba(139, 148, 158, 0.12)";
    ctx.lineWidth = 1;
    for (let gx = Math.floor(tl.x / gridStep) * gridStep; gx <= br.x; gx += gridStep) {
      const sx = worldToScreen2D(gx, 0).x;
      ctx.beginPath(); ctx.moveTo(sx, 0); ctx.lineTo(sx, h); ctx.stroke();
    }
    for (let gy = Math.floor(tl.y / gridStep) * gridStep; gy <= br.y; gy += gridStep) {
      const sy = worldToScreen2D(0, gy).y;
      ctx.beginPath(); ctx.moveTo(0, sy); ctx.lineTo(w, sy); ctx.stroke();
    }

    if (!state.docResponse) {
      ctx.restore();
      return;
    }

    const doc = state.docResponse.document;
    const nf = state.netFilter;

    if (doc.kind === "pcb") {
      // Outline
      ctx.strokeStyle = "#f0b838";
      ctx.lineWidth = 2;
      for (const o of doc.outline || []) {
        if (o.type === "rect") {
          const a = worldToScreen2D(o.x1, o.y1);
          const b = worldToScreen2D(o.x2, o.y2);
          ctx.strokeRect(Math.min(a.x, b.x), Math.min(a.y, b.y), Math.abs(b.x - a.x), Math.abs(b.y - a.y));
        } else if (o.type === "line") {
          const a = worldToScreen2D(o.x1, o.y1);
          const b = worldToScreen2D(o.x2, o.y2);
          ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
        }
      }

      const colorByLayer = {};
      for (const lyr of doc.copper_layers || []) colorByLayer[lyr.canonical_name] = lyr.hex;

      // Segments
      ctx.lineCap = "round";
      for (const seg of doc.segments || []) {
        const match = !nf || seg.net_name === nf;
        const a = worldToScreen2D(seg.x1, seg.y1);
        const b = worldToScreen2D(seg.x2, seg.y2);
        ctx.strokeStyle = match ? (nf ? "#38ced6" : (colorByLayer[seg.layer] || "#e8524a")) : "rgba(139,148,158,0.22)";
        ctx.lineWidth = Math.max(2, seg.width * state.cam2d.scale);
        ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
      }

      // Vias
      for (const via of doc.vias || []) {
        const match = !nf || via.net_name === nf;
        const p = worldToScreen2D(via.x, via.y);
        const r = Math.max(3, via.size * 0.5 * state.cam2d.scale);
        ctx.fillStyle = match ? "#d8dee9" : "rgba(139,148,158,0.22)";
        ctx.beginPath(); ctx.arc(p.x, p.y, r, 0, Math.PI * 2); ctx.fill();
        ctx.fillStyle = "#0a0e14";
        ctx.beginPath(); ctx.arc(p.x, p.y, Math.max(1.2, r * 0.48), 0, Math.PI * 2); ctx.fill();
      }

      // Footprints & Pads
      for (const fp of doc.footprints || []) {
        const fpt = worldToScreen2D(fp.x, fp.y);
        const selected = state.selectedItem && state.selectedItem.id === fp.id;
        for (const pad of fp.pads || []) {
          const match = !nf || pad.net_name === nf;
          const pp = worldToScreen2D(pad.x, pad.y);
          const pw = Math.max(4, pad.w * state.cam2d.scale);
          const ph = Math.max(4, pad.h * state.cam2d.scale);
          ctx.fillStyle = match ? (nf ? "#38ced6" : (pad.type === "thru_hole" ? "#f0b838" : (colorByLayer[fp.layer] || "#e8524a"))) : "rgba(139,148,158,0.2)";
          if (pad.shape === "circle") {
            ctx.beginPath(); ctx.arc(pp.x, pp.y, Math.max(pw, ph) * 0.5, 0, Math.PI * 2); ctx.fill();
          } else {
            ctx.fillRect(pp.x - pw * 0.5, pp.y - ph * 0.5, pw, ph);
          }
        }
        ctx.strokeStyle = selected ? "#38ced6" : "rgba(230,237,243,0.5)";
        ctx.lineWidth = selected ? 2 : 1;
        ctx.strokeRect(fpt.x - 10, fpt.y - 8, 20, 16);
        ctx.fillStyle = "#e6edf3";
        ctx.font = "11px -apple-system, sans-serif";
        ctx.fillText(fp.ref, fpt.x - 8, fpt.y - 11);
      }

      // Graphic Labels
      ctx.fillStyle = "#c9d1d9";
      ctx.font = "12px ui-monospace, monospace";
      for (const lbl of doc.labels || []) {
        const lp = worldToScreen2D(lbl.x, lbl.y);
        ctx.fillText(lbl.text, lp.x, lp.y);
      }
    } else {
      // Schematic Wires
      ctx.strokeStyle = "#40ce86";
      ctx.lineWidth = 2.2;
      for (const wire of doc.wires || []) {
        const a = worldToScreen2D(wire.x1, wire.y1);
        const b = worldToScreen2D(wire.x2, wire.y2);
        ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
      }
      // Schematic Symbols
      for (const sym of doc.symbols || []) {
        const p = worldToScreen2D(sym.x, sym.y);
        const selected = state.selectedItem && state.selectedItem.id === sym.id;
        ctx.fillStyle = "rgba(66, 152, 245, 0.16)";
        ctx.strokeStyle = selected ? "#38ced6" : "#4298f5";
        ctx.lineWidth = selected ? 2.5 : 1.5;
        ctx.fillRect(p.x - 18, p.y - 14, 36, 28);
        ctx.strokeRect(p.x - 18, p.y - 14, 36, 28);
        ctx.fillStyle = "#e6edf3";
        ctx.font = "bold 11px -apple-system, sans-serif";
        ctx.fillText(sym.ref, p.x - 14, p.y - 18);
        ctx.fillStyle = "#8b949e";
        ctx.font = "10px -apple-system, sans-serif";
        ctx.fillText(sym.value || sym.lib_id, p.x - 14, p.y + 24);
      }
      // Schematic Labels
      for (const lbl of doc.labels || []) {
        const match = !nf || lbl.text === nf;
        const p = worldToScreen2D(lbl.x, lbl.y);
        ctx.fillStyle = match ? (nf ? "#38ced6" : "#f0b838") : "rgba(139,148,158,0.25)";
        ctx.font = "bold 12px ui-monospace, monospace";
        ctx.fillText(lbl.text, p.x + 4, p.y - 4);
        ctx.beginPath(); ctx.arc(p.x, p.y, 3.5, 0, Math.PI * 2); ctx.fill();
      }
    }

    // DRC / ERC Markers
    const check = state.docResponse.last_check;
    if (check && check.findings) {
      for (const f of check.findings.slice(0, 40)) {
        if (!f.pos) continue;
        const mp = worldToScreen2D(f.pos.x, f.pos.y);
        ctx.strokeStyle = f.severity === "error" ? "#f85149" : "#f0b838";
        ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(mp.x, mp.y, 8, 0, Math.PI * 2); ctx.stroke();
      }
    }

    // Active measurement or wire preview line
    const pA = state.measureStart || state.wireStart;
    const pB = state.measureEnd;
    if (pA && pB) {
      const a = worldToScreen2D(pA.x, pA.y);
      const b = worldToScreen2D(pB.x, pB.y);
      ctx.strokeStyle = "#38ced6";
      ctx.setLineDash([5, 4]);
      ctx.lineWidth = 1.8;
      ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
      ctx.setLineDash([]);
    }

    ctx.restore();
  }

  function setTool(tool) {
    if (tool === "more") {
      $("more-sheet").classList.toggle("hidden");
      return;
    }
    $("more-sheet").classList.add("hidden");
    state.tool = tool;
    state.wireStart = null;
    document.querySelectorAll(".tool-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.tool === tool);
    });
    const ctxBar = $("tool-context-bar");
    const labelIn = $("label-input");
    const layerSel = $("layer-select");
    const hint = $("tool-hint");
    if (tool === "select") {
      ctxBar.classList.add("hidden");
    } else {
      ctxBar.classList.remove("hidden");
      labelIn.classList.toggle("hidden", tool !== "label");
      layerSel.classList.toggle("hidden", tool === "label");
      if (tool === "wire") hint.textContent = "Tap start point, then tap end point";
      if (tool === "part") hint.textContent = `Tap to place ${state.selectedPart ? state.selectedPart.name : "part"}`;
      if (tool === "label") hint.textContent = "Tap canvas to place label";
    }
  }

  // Pointer & Pinch-Zoom gestures on 2D Canvas
  function bindCanvas2DGestures() {
    const canvas = $("cad-canvas");
    const pointers = new Map();
    let dragStart = null;
    let camStart = null;
    let pinchStartDist = 0;
    let pinchStartScale = 1;
    let moved = false;

    canvas.addEventListener("pointerdown", (e) => {
      canvas.setPointerCapture(e.pointerId);
      const rect = canvas.getBoundingClientRect();
      const sx = e.clientX - rect.left;
      const sy = e.clientY - rect.top;
      pointers.set(e.pointerId, { x: sx, y: sy });
      moved = false;
      if (pointers.size === 1) {
        dragStart = { x: sx, y: sy, world: screenToWorld2D(sx, sy) };
        camStart = { cx: state.cam2d.cx, cy: state.cam2d.cy };
      } else if (pointers.size === 2) {
        const pts = Array.from(pointers.values());
        pinchStartDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y) || 1;
        pinchStartScale = state.cam2d.scale;
      }
    });

    canvas.addEventListener("pointermove", (e) => {
      if (!pointers.has(e.pointerId)) return;
      const rect = canvas.getBoundingClientRect();
      const sx = e.clientX - rect.left;
      const sy = e.clientY - rect.top;
      pointers.set(e.pointerId, { x: sx, y: sy });

      if (pointers.size === 2) {
        const pts = Array.from(pointers.values());
        const dist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
        state.cam2d.scale = Math.max(0.5, Math.min(120, pinchStartScale * (dist / pinchStartDist)));
        moved = true;
        renderCanvas2D();
        return;
      }

      if (dragStart && Math.hypot(sx - dragStart.x, sy - dragStart.y) > 5) {
        moved = true;
        const curWorld = screenToWorld2D(sx, sy);
        if (state.measureMode) {
          state.measureStart = dragStart.world;
          state.measureEnd = curWorld;
          updateMeasureReadout(state.measureStart, state.measureEnd);
        } else {
          state.cam2d.cx = camStart.cx - (sx - dragStart.x) / state.cam2d.scale;
          state.cam2d.cy = camStart.cy - (sy - dragStart.y) / state.cam2d.scale;
          updateMeasureReadout(dragStart.world, curWorld);
        }
        renderCanvas2D();
      }
    });

    canvas.addEventListener("pointerup", (e) => {
      const rect = canvas.getBoundingClientRect();
      const sx = e.clientX - rect.left;
      const sy = e.clientY - rect.top;
      pointers.delete(e.pointerId);
      if (!moved && dragStart && state.docResponse) {
        handleCanvasTap(screenToWorld2D(sx, sy));
      }
      if (pointers.size === 0) dragStart = null;
    });

    canvas.addEventListener("wheel", (e) => {
      e.preventDefault();
      const factor = e.deltaY < 0 ? 1.12 : 0.89;
      state.cam2d.scale = Math.max(0.5, Math.min(120, state.cam2d.scale * factor));
      renderCanvas2D();
    }, { passive: false });
  }

  function handleCanvasTap(worldPt) {
    const doc = state.docResponse.document;
    const wx = Number(worldPt.x.toFixed(3));
    const wy = Number(worldPt.y.toFixed(3));

    if (state.measureMode) {
      if (!state.measureStart) {
        state.measureStart = { x: wx, y: wy };
        state.measureEnd = { x: wx, y: wy };
      } else {
        state.measureEnd = { x: wx, y: wy };
        updateMeasureReadout(state.measureStart, state.measureEnd);
      }
      renderCanvas2D();
      return;
    }

    if (state.tool === "select") {
      // Pick closest footprint or symbol within hit radius.
      const items = doc.kind === "pcb" ? (doc.footprints || []) : (doc.symbols || []);
      let best = null;
      let bestD = Infinity;
      for (const it of items) {
        const d = Math.hypot(it.x - wx, it.y - wy);
        if (d < bestD) { bestD = d; best = it; }
      }
      if (best && bestD * state.cam2d.scale < 36) {
        state.selectedItem = best;
        showToast(`Selected ${best.ref} (${best.value || best.lib_id})`);
      } else {
        state.selectedItem = null;
      }
      renderCanvas2D();
      return;
    }

    if (state.tool === "wire") {
      if (!state.wireStart) {
        state.wireStart = { x: wx, y: wy };
        state.measureStart = state.wireStart;
        state.measureEnd = state.wireStart;
        showToast("Wire start set — tap end point");
        renderCanvas2D();
      } else {
        const start = state.wireStart;
        state.wireStart = null;
        state.measureEnd = { x: wx, y: wy };
        updateMeasureReadout(start, state.measureEnd);
        if (doc.kind === "pcb") {
          sendEdit({
            action: "add_segment",
            x1: start.x, y1: start.y, x2: wx, y2: wy,
            width: 0.2,
            layer: $("layer-select").value || "F.Cu",
            net: state.netFilter || 0,
          });
        } else {
          sendEdit({ action: "add_wire", x1: start.x, y1: start.y, x2: wx, y2: wy });
        }
      }
      return;
    }

    if (state.tool === "part") {
      const part = state.selectedPart || {};
      if (doc.kind === "pcb") {
        sendEdit({
          action: "add_part",
          x: wx, y: wy,
          value: part.value || "10k",
          footprint: part.footprint || "TestPoint:TestPoint_Pad_D1.0mm",
          layer: $("layer-select").value === "B.Cu" ? "B.Cu" : "F.Cu",
        });
      } else {
        sendEdit({
          action: "add_part",
          x: wx, y: wy,
          value: part.value || "10k",
          lib_id: part.lib_id || "Device:R",
          footprint: part.footprint || "",
        });
      }
      return;
    }

    if (state.tool === "label") {
      const text = ($("label-input").value || "").trim() || "NET_1";
      sendEdit({ action: "add_label", x: wx, y: wy, text });
    }
  }

  // -------------------------------------------------------------------------
  // Interactive 3D Viewer & Item 1109 Exploded Layer Stackup Renderer
  // -------------------------------------------------------------------------

  async function load3DScene(relPath) {
    try {
      const scene = await apiFetch(
        `/api/doc/3d?path=${encodeURIComponent(relPath)}&explode_t=${encodeURIComponent(state.explodeT.toFixed(3))}&net=${encodeURIComponent(state.netFilter)}`
      );
      state.scene3d = scene;
      $("viewer3d-empty-state").classList.add("hidden");
      renderLayerLegend();
      render3D();
    } catch (err) {
      showToast(err.message, true);
    }
  }

  function resizeCanvas3D() {
    const stage = $("viewer3d-stage");
    const canvas = $("viewer-3d-canvas");
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = Math.max(300, stage.clientWidth);
    const h = Math.max(220, stage.clientHeight);
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
    canvas._dpr = dpr;
    canvas._w = w;
    canvas._h = h;
  }

  function computeLayerZ(layer, t) {
    return layer.assembled_z_mm + (layer.exploded_z_mm - layer.assembled_z_mm) * t;
  }

  function renderLayerLegend() {
    const box = $("layer-legend");
    box.innerHTML = "";
    if (!state.scene3d) return;
    for (const lyr of state.scene3d.layers || []) {
      const z = computeLayerZ(lyr, state.explodeT);
      const chip = document.createElement("span");
      chip.className = "layer-chip";
      chip.innerHTML = `<span class="layer-swatch"></span><span class="layer-text"></span>`;
      chip.querySelector(".layer-swatch").style.background = lyr.hex;
      chip.querySelector(".layer-text").textContent = `${lyr.canonical_name} · ${lyr.display_label} (z=${z.toFixed(2)}mm)`;
      box.appendChild(chip);
    }
  }

  function project3D(x, y, z, cx, cy, scale, w, h) {
    const yaw = (state.cam3d.yaw * Math.PI) / 180;
    const pitch = (state.cam3d.pitch * Math.PI) / 180;
    const rx = x - cx;
    const ry = -(y - cy);
    // Rotate around Z (turntable yaw)
    const x1 = rx * Math.cos(yaw) - ry * Math.sin(yaw);
    const y1 = rx * Math.sin(yaw) + ry * Math.cos(yaw);
    // Rotate around X (pitch)
    const y2 = y1 * Math.sin(pitch) + z * Math.cos(pitch);
    const depth = y1 * Math.cos(pitch) - z * Math.sin(pitch);
    const persp = 1.0 / (1.0 + depth * 0.0022);
    return {
      sx: w * 0.5 + x1 * scale * persp,
      sy: h * 0.5 - y2 * scale * persp,
      depth,
    };
  }

  function render3D() {
    const canvas = $("viewer-3d-canvas");
    const ctx = canvas.getContext("2d");
    const dpr = canvas._dpr || 1;
    const w = canvas._w || canvas.width;
    const h = canvas._h || canvas.height;
    ctx.save();
    ctx.scale(dpr, dpr);
    ctx.fillStyle = "#0a0e14";
    ctx.fillRect(0, 0, w, h);

    if (!state.scene3d) {
      ctx.restore();
      return;
    }

    const scene = state.scene3d;
    const b = scene.bounds_mm;
    const cx = (b.min_x + b.max_x) * 0.5;
    const cy = (b.min_y + b.max_y) * 0.5;
    const span = Math.max(12, b.width, b.height);
    const scale = (Math.min(w, h) * 0.58 * state.cam3d.zoom) / span;
    const t = state.explodeT;
    const layers = scene.layers || [];
    const layerZs = layers.map((l) => computeLayerZ(l, t));

    // Order layers back-to-front by projected center depth.
    const ordered = layers.map((lyr, i) => ({
      lyr,
      i,
      z: layerZs[i],
      depth: project3D(cx, cy, layerZs[i], cx, cy, scale, w, h).depth,
    })).sort((a, b2) => b2.depth - a.depth);

    // Draw each copper layer plane + tracks + pads.
    const corners = [
      [b.min_x, b.min_y],
      [b.max_x, b.min_y],
      [b.max_x, b.max_y],
      [b.min_x, b.max_y],
    ];

    for (const entry of ordered) {
      const { lyr, i, z } = entry;
      const [r, g, bl] = lyr.color;
      const alpha = (42 + 36 * t) / 255;
      const pts = corners.map(([px, py]) => project3D(px, py, z, cx, cy, scale, w, h));
      ctx.fillStyle = `rgba(${r}, ${g}, ${bl}, ${alpha.toFixed(3)})`;
      ctx.strokeStyle = `rgba(${r}, ${g}, ${bl}, 0.85)`;
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      pts.forEach((p, idx) => (idx === 0 ? ctx.moveTo(p.sx, p.sy) : ctx.lineTo(p.sx, p.sy)));
      ctx.closePath();
      ctx.fill();
      ctx.stroke();

      // Segments on this layer
      ctx.strokeStyle = lyr.hex;
      ctx.lineCap = "round";
      for (const seg of scene.segments || []) {
        if (seg.layer_idx !== i) continue;
        const p1 = project3D(seg.x1_mm, seg.y1_mm, z, cx, cy, scale, w, h);
        const p2 = project3D(seg.x2_mm, seg.y2_mm, z, cx, cy, scale, w, h);
        ctx.lineWidth = Math.max(1.5, seg.width_mm * scale);
        ctx.beginPath(); ctx.moveTo(p1.sx, p1.sy); ctx.lineTo(p2.sx, p2.sy); ctx.stroke();
      }

      // Pads on this layer
      ctx.fillStyle = lyr.hex;
      for (const pad of scene.pads || []) {
        if (pad.layer_idx !== i && !pad.is_tht) continue;
        const pp = project3D(pad.x_mm, pad.y_mm, z, cx, cy, scale, w, h);
        const rad = Math.max(2, Math.max(pad.w_mm, pad.h_mm) * 0.45 * scale);
        ctx.beginPath(); ctx.arc(pp.sx, pp.sy, rad, 0, Math.PI * 2); ctx.fill();
      }
    }

    // Continuous spanning via & THT pad barrels anchored strictly between top & bottom layer Z.
    for (const vb of scene.via_barrels || []) {
      const zTop = layerZs[vb.start_layer_idx] ?? vb.z_top_mm;
      const zBot = layerZs[vb.end_layer_idx] ?? vb.z_bot_mm;
      const pTop = project3D(vb.x_mm, vb.y_mm, zTop, cx, cy, scale, w, h);
      const pBot = project3D(vb.x_mm, vb.y_mm, zBot, cx, cy, scale, w, h);
      ctx.strokeStyle = vb.is_thru_hole_pad ? "#f0b838" : "#d8dee9";
      ctx.lineWidth = Math.max(2.2, vb.size_mm * scale * 0.6);
      ctx.beginPath(); ctx.moveTo(pTop.sx, pTop.sy); ctx.lineTo(pBot.sx, pBot.sy); ctx.stroke();
    }

    // 3D Component bodies on top / bottom layers
    for (const comp of scene.components || []) {
      const zBase = layerZs[comp.layer_idx] ?? 0;
      const dir = comp.layer_idx === 0 ? 1 : -1;
      const zTop = zBase + dir * comp.height_mm;
      const hw = comp.w_mm * 0.5;
      const hh = comp.h_mm * 0.5;
      const basePts = [
        project3D(comp.x_mm - hw, comp.y_mm - hh, zBase, cx, cy, scale, w, h),
        project3D(comp.x_mm + hw, comp.y_mm - hh, zBase, cx, cy, scale, w, h),
        project3D(comp.x_mm + hw, comp.y_mm + hh, zBase, cx, cy, scale, w, h),
        project3D(comp.x_mm - hw, comp.y_mm + hh, zBase, cx, cy, scale, w, h),
      ];
      const topPts = [
        project3D(comp.x_mm - hw, comp.y_mm - hh, zTop, cx, cy, scale, w, h),
        project3D(comp.x_mm + hw, comp.y_mm - hh, zTop, cx, cy, scale, w, h),
        project3D(comp.x_mm + hw, comp.y_mm + hh, zTop, cx, cy, scale, w, h),
        project3D(comp.x_mm - hw, comp.y_mm + hh, zTop, cx, cy, scale, w, h),
      ];
      ctx.fillStyle = comp.is_tht ? "rgba(240, 184, 56, 0.35)" : "rgba(48, 54, 61, 0.85)";
      ctx.strokeStyle = comp.is_tht ? "#f0b838" : "#8b949e";
      ctx.lineWidth = 1.2;
      ctx.beginPath();
      topPts.forEach((p, idx) => (idx === 0 ? ctx.moveTo(p.sx, p.sy) : ctx.lineTo(p.sx, p.sy)));
      ctx.closePath();
      ctx.fill();
      ctx.stroke();
      for (let k = 0; k < 4; k++) {
        ctx.beginPath();
        ctx.moveTo(basePts[k].sx, basePts[k].sy);
        ctx.lineTo(topPts[k].sx, topPts[k].sy);
        ctx.stroke();
      }
    }

    // Crisp de-overlapped per-layer callout labels (Item 1109 style)
    if (state.showLayerLabels && layers.length) {
      const labelItems = layers.map((lyr, i) => {
        const anchor = project3D(b.max_x, cy, layerZs[i], cx, cy, scale, w, h);
        return { lyr, anchor, sy: anchor.sy };
      }).sort((a, b2) => a.sy - b2.sy);
      for (let k = 1; k < labelItems.length; k++) {
        if (labelItems[k].sy - labelItems[k - 1].sy < 20) {
          labelItems[k].sy = labelItems[k - 1].sy + 20;
        }
      }
      ctx.font = "bold 11px -apple-system, sans-serif";
      for (const item of labelItems) {
        const lx = Math.min(w - 140, Math.max(12, item.anchor.sx + 16));
        const ly = Math.min(h - 14, Math.max(18, item.sy));
        ctx.strokeStyle = item.lyr.hex;
        ctx.lineWidth = 1;
        ctx.beginPath(); ctx.moveTo(item.anchor.sx, item.anchor.sy); ctx.lineTo(lx - 4, ly - 4); ctx.stroke();
        const text = `${item.lyr.canonical_name} · ${item.lyr.display_label}`;
        const tw = ctx.measureText(text).width + 12;
        ctx.fillStyle = "rgba(13, 17, 23, 0.88)";
        ctx.fillRect(lx - 4, ly - 14, tw, 18);
        ctx.strokeRect(lx - 4, ly - 14, tw, 18);
        ctx.fillStyle = item.lyr.hex;
        ctx.fillText(text, lx + 2, ly - 1);
      }
    }

    ctx.restore();
  }

  function apply3DPreset(presetName) {
    const presets = (state.scene3d && state.scene3d.camera_presets) || {
      Top: { yaw_deg: 0, pitch_deg: 89.5, zoom: 1.0, explode_t: 0.0 },
      Bottom: { yaw_deg: 0, pitch_deg: -89.5, zoom: 1.0, explode_t: 0.0 },
      THT: { yaw_deg: -28, pitch_deg: 14, zoom: 1.15, explode_t: 0.45 },
      Perspective: { yaw_deg: -35, pitch_deg: 32, zoom: 1.0, explode_t: 0.0 },
    };
    const p = presets[presetName];
    if (!p) return;
    state.cam3d.preset = presetName;
    state.cam3d.yaw = p.yaw_deg;
    state.cam3d.pitch = p.pitch_deg;
    state.cam3d.zoom = p.zoom;
    if (presetName === "THT" && state.explodeT < 0.2) {
      setExplodeT(p.explode_t);
    }
    document.querySelectorAll(".preset-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.preset === presetName);
    });
    render3D();
  }

  function setExplodeT(val) {
    state.explodeT = Math.max(0, Math.min(1, Number(val) || 0));
    $("explode-slider").value = state.explodeT.toFixed(2);
    $("explode-value").textContent = `t = ${state.explodeT.toFixed(2)}`;
    renderLayerLegend();
    render3D();
  }

  function step3DAnimation(ts) {
    if (!state.turntablePlaying && !state.explodeCycle) {
      state.lastFrameMs = 0;
      return;
    }
    if (!state.lastFrameMs) state.lastFrameMs = ts;
    const dt = Math.min(0.1, (ts - state.lastFrameMs) / 1000);
    state.lastFrameMs = ts;
    state.animTimeSec += dt;

    if (state.turntablePlaying) {
      // Item 1109 default 6 RPM = 36 deg/s
      state.cam3d.yaw = (state.cam3d.yaw + 36 * dt) % 360;
    }
    if (state.explodeCycle) {
      const phase = (state.animTimeSec % 8.0) / 8.0;
      const tri = phase < 0.5 ? phase * 2 : (1 - phase) * 2;
      const smooth = tri * tri * (3 - 2 * tri);
      setExplodeT(smooth);
    } else {
      render3D();
    }
    requestAnimationFrame(step3DAnimation);
  }

  function bindCanvas3DGestures() {
    const canvas = $("viewer-3d-canvas");
    const pointers = new Map();
    let lastPos = null;
    let pinchStartDist = 0;
    let pinchStartZoom = 1;

    canvas.addEventListener("pointerdown", (e) => {
      canvas.setPointerCapture(e.pointerId);
      pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (pointers.size === 1) {
        lastPos = { x: e.clientX, y: e.clientY };
      } else if (pointers.size === 2) {
        const pts = Array.from(pointers.values());
        pinchStartDist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y) || 1;
        pinchStartZoom = state.cam3d.zoom;
      }
    });

    canvas.addEventListener("pointermove", (e) => {
      if (!pointers.has(e.pointerId)) return;
      pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (pointers.size === 2) {
        const pts = Array.from(pointers.values());
        const dist = Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y);
        state.cam3d.zoom = Math.max(0.35, Math.min(4.0, pinchStartZoom * (dist / pinchStartDist)));
        render3D();
      } else if (lastPos) {
        const dx = e.clientX - lastPos.x;
        const dy = e.clientY - lastPos.y;
        lastPos = { x: e.clientX, y: e.clientY };
        state.cam3d.yaw = (state.cam3d.yaw + dx * 0.6) % 360;
        state.cam3d.pitch = Math.max(-89.5, Math.min(89.5, state.cam3d.pitch + dy * 0.5));
        render3D();
      }
    });

    canvas.addEventListener("pointerup", (e) => {
      pointers.delete(e.pointerId);
      if (pointers.size === 0) lastPos = null;
    });

    canvas.addEventListener("wheel", (e) => {
      e.preventDefault();
      state.cam3d.zoom = Math.max(0.35, Math.min(4.0, state.cam3d.zoom * (e.deltaY < 0 ? 1.1 : 0.9)));
      render3D();
    }, { passive: false });
  }

  // -------------------------------------------------------------------------
  // Event Binding & Boot
  // -------------------------------------------------------------------------

  function bindUI() {
    $("auth-form").addEventListener("submit", (e) => {
      e.preventDefault();
      pairWithToken($("pairing-token-input").value.trim());
    });
    $("btn-mode-toggle").addEventListener("click", toggleEditMode);
    $("btn-disconnect").addEventListener("click", revokeSession);

    document.querySelectorAll(".tab-btn").forEach((btn) => {
      btn.addEventListener("click", () => switchView(btn.dataset.view));
    });

    $("btn-refresh-ws").addEventListener("click", () => refreshWorkspace().catch((e) => showToast(e.message, true)));

    $("ai-form").addEventListener("submit", async (e) => {
      e.preventDefault();
      const input = $("ai-prompt");
      const prompt = input.value.trim();
      if (!prompt) return;
      input.value = "";
      try {
        const res = await apiFetch("/api/ai/query", {
          method: "POST",
          body: JSON.stringify({
            prompt,
            path: state.docPath,
            conversation_id: state.activeConversationId,
          }),
        });
        state.activeConversationId = res.conversation.id;
        renderAIMessages(res.conversation.messages);
        await refreshWorkspace();
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("btn-new-conv").addEventListener("click", () => {
      state.activeConversationId = "";
      renderAIMessages([{ role: "assistant", text: "Started a new local AI inspection thread." }]);
    });

    $("new-project-form").addEventListener("submit", async (e) => {
      e.preventDefault();
      const name = $("new-project-name").value.trim();
      if (!name) return;
      if (!state.sessionInfo || !state.sessionInfo.edit_unlocked) {
        showToast("View Only mode active; explicitly unlock editing before mutating", true);
        return;
      }
      try {
        const res = await apiFetch("/api/projects/new", {
          method: "POST",
          body: JSON.stringify({ name }),
        });
        $("new-project-name").value = "";
        showToast(`Created KiCad project ${res.project}`);
        await refreshWorkspace();
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("clone-repo-form").addEventListener("submit", async (e) => {
      e.preventDefault();
      const url = $("clone-url").value.trim();
      if (!url) return;
      if (!state.sessionInfo || !state.sessionInfo.edit_unlocked) {
        showToast("View Only mode active; explicitly unlock editing before mutating", true);
        return;
      }
      try {
        const res = await apiFetch("/api/projects/clone", {
          method: "POST",
          body: JSON.stringify({ url }),
        });
        $("clone-url").value = "";
        showToast(`Cloned into ${res.cloned_to} (${res.designs.length} designs)`);
        await refreshWorkspace();
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("parts-search").addEventListener("input", (e) => {
      refreshParts(e.target.value).catch(() => {});
    });

    $("nets-filter").addEventListener("change", (e) => {
      state.netFilter = e.target.value;
      renderCanvas2D();
      if (state.activeView === "3d" && state.docPath) load3DScene(state.docPath);
    });

    $("drc-badge").addEventListener("click", () => runDRCCheck(true));
    $("btn-run-drc").addEventListener("click", () => runDRCCheck(true));
    $("btn-close-drc").addEventListener("click", () => $("drc-drawer").classList.add("hidden"));
    $("btn-close-more").addEventListener("click", () => $("more-sheet").classList.add("hidden"));

    document.querySelectorAll(".tool-btn").forEach((btn) => {
      btn.addEventListener("click", () => setTool(btn.dataset.tool));
    });

    $("btn-undo").addEventListener("click", async () => {
      try {
        state.docResponse = await apiFetch("/api/doc/undo", {
          method: "POST",
          body: JSON.stringify({ path: state.docPath }),
        });
        updateDocControls();
        renderCanvas2D();
        showToast(`Undid: ${state.docResponse.undone}`);
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("btn-redo").addEventListener("click", async () => {
      try {
        state.docResponse = await apiFetch("/api/doc/redo", {
          method: "POST",
          body: JSON.stringify({ path: state.docPath }),
        });
        updateDocControls();
        renderCanvas2D();
        showToast(`Redid: ${state.docResponse.redone}`);
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("btn-save").addEventListener("click", async () => {
      try {
        state.docResponse = await apiFetch("/api/doc/save", {
          method: "POST",
          body: JSON.stringify({ path: state.docPath }),
        });
        updateDocControls();
        showToast("Saved atomically to disk");
      } catch (err) {
        showToast(err.message, true);
      }
    });

    $("btn-zoom-fit").addEventListener("click", () => {
      fitCamera2D();
      renderCanvas2D();
      $("more-sheet").classList.add("hidden");
    });

    $("btn-toggle-measure").addEventListener("click", () => {
      state.measureMode = !state.measureMode;
      state.measureStart = null;
      state.measureEnd = null;
      $("btn-toggle-measure").classList.toggle("active", state.measureMode);
      $("more-sheet").classList.add("hidden");
      showToast(state.measureMode ? "Measure ΔX/ΔY active — tap or drag two points" : "Measure mode off");
    });

    $("btn-delete-selected").addEventListener("click", () => {
      $("more-sheet").classList.add("hidden");
      if (!state.selectedItem) {
        showToast("Select an item first", true);
        return;
      }
      sendEdit({ action: "delete_item", id: state.selectedItem.id });
      state.selectedItem = null;
    });

    $("btn-open-3d-from-canvas").addEventListener("click", () => {
      $("more-sheet").classList.add("hidden");
      switchView("3d");
    });

    // 3D Controls
    document.querySelectorAll(".preset-btn").forEach((btn) => {
      btn.addEventListener("click", () => apply3DPreset(btn.dataset.preset));
    });
    $("explode-slider").addEventListener("input", (e) => {
      state.explodeCycle = false;
      $("btn-explode-cycle").classList.remove("active");
      setExplodeT(e.target.value);
    });
    $("btn-turntable-play").addEventListener("click", () => {
      state.turntablePlaying = !state.turntablePlaying;
      $("btn-turntable-play").textContent = state.turntablePlaying ? "Pause Turntable" : "Play Turntable";
      if (state.turntablePlaying) requestAnimationFrame(step3DAnimation);
    });
    $("btn-explode-cycle").addEventListener("click", () => {
      state.explodeCycle = !state.explodeCycle;
      $("btn-explode-cycle").classList.toggle("active", state.explodeCycle);
      if (state.explodeCycle) requestAnimationFrame(step3DAnimation);
    });
    $("btn-layer-labels").addEventListener("click", () => {
      state.showLayerLabels = !state.showLayerLabels;
      $("btn-layer-labels").classList.toggle("active", state.showLayerLabels);
      render3D();
    });

    window.addEventListener("resize", () => {
      if (state.activeView === "canvas") { resizeCanvas2D(); renderCanvas2D(); }
      if (state.activeView === "3d") { resizeCanvas3D(); render3D(); }
    });

    bindCanvas2DGestures();
    bindCanvas3DGestures();
  }

  bindUI();

  // Auto-pair if URL fragment carries #token=... (strip from address bar immediately).
  const hashMatch = window.location.hash.match(/token=([^&]+)/);
  if (hashMatch) {
    const tok = decodeURIComponent(hashMatch[1]);
    try { history.replaceState(null, "", window.location.pathname); } catch (_) {}
    pairWithToken(tok);
  }
})();
