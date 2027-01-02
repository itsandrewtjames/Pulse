"use strict";
const $ = (id) => document.getElementById(id);
const post = (action, data = {}) =>
  window.webkit.messageHandlers.pulse.postMessage(
    JSON.stringify({ action, ...data }),
  );
function node(parent, tag, text, cls) {
  const n = document.createElement(tag);
  if (text != null) n.textContent = String(text);
  if (cls) n.className = cls;
  parent.append(n);
  return n;
}
let selected = false, beforeConfirm = null;
let view = {},
  route = "home",
  stack = [],
  active = 0,
  entries = [],
  busy = false,
  pending = null,
  timer,
  serial = 0;
function say(text) {
  $("feedback").textContent = text || "";
  $("feedback").hidden = !text;
}
function inputs() {
  const data = {};
  for (const n of document.querySelectorAll("[data-field]"))
    data[n.dataset.field] = n.type === "checkbox" ? n.checked : n.value;
  return data;
}
function go(a, confirmed = false, replace = false) {
  if (!a || busy || pending) return;
  if (a.confirm && !confirmed) {
    beforeConfirm = document.activeElement;
    pending = a;
    $("question").textContent = a.confirm;
    $("apply").textContent = a.label || "Confirm";
    $("confirm").hidden = false;
    $("tools").inert =
      $("bar").inert =
      document.querySelector("header").inert =
        true;
    $("cancel").focus();
    clearTimeout(timer);
    return;
  }
  const submit = a.op && (!a.route || a.route === route);
  const data = { ...(submit ? inputs() : {}), ...(a.data || {}) };
  if (submit && view.query && !("q" in data)) data.q = $("find").value;
  clearTimeout(timer);
  say("");
  busy = true;
  $("status").textContent = "Working…";
  post("run", {
    route: a.route || route,
    op: a.op || "open",
    data,
    id: ++serial,
    replace,
  });
}
function choose(i, scroll = true) {
  const rows = entries.filter((r) => !r.hidden);
  entries.forEach((r) => r.classList.remove("current"));
  active = Math.max(0, Math.min(i, rows.length - 1));
  const r = rows[active];
  if (r) {
    r.classList.add("current");
    if (scroll) r.scrollIntoView({ block: "nearest", inline: "nearest" });
  }
  $("status").textContent = busy
    ? "Working…"
    : rows.length
      ? rows.length + " " + (rows.length === 1 ? "item" : "items")
      : entries.length
        ? "No results"
        : "";
}
function picture(parent, uri) {
  if (
    typeof uri === "string" &&
    /^data:image\/(png|webp|jpeg|gif|svg\+xml)[;,]/.test(uri)
  ) {
    const img = node(parent, "img");
    img.alt = "";
    img.src = uri;
  }
}
function buttons(parent, actions, primary = false) {
  if (!actions?.length) return;
  const row = node(parent, "div", "", "buttons");
  actions.forEach((a, i) => {
    const b = node(row, "button", a.label, primary && !i ? "primary" : "");
    b.type = "button";
    b.onclick = () => go(a);
  });
}
// Request only two decodes at a time. Old responses must never change a new grid.
let generation = 0, previews = new Map(), queue = [];
function nextPreview() {
  if (queue.length) post("preview", {key: queue.shift(), generation});
}
function render(q = "", index = 0) {
  generation++;
  previews.clear();
  queue = [];
  const root = $("tools");
  root.replaceChildren();
  root.scrollTop = 0;
  entries = [];
  selected = false;
  $("pageName").textContent = view.title || "Pulse Tools";
  $("find").placeholder =
    view.query || "Filter " + (view.title || "tools").toLowerCase() + "…";
  $("find").value = q;
  $("bar").hidden = !view.query && !view.rows?.length;
  if (view.subtitle) node(root, "p", view.subtitle);
  picture(root, view.image);
  if (view.fields?.length) {
    const form = node(root, "form");
    form.autocomplete = "off";
    form.onsubmit = (e) => {
      e.preventDefault();
      go(view.actions?.[0]);
    };
    for (const f of view.fields) {
      const label = node(form, "label", f.label, "field");
      const n = node(
        label,
        ["select", "textarea"].includes(f.type) ? f.type : "input",
      );
      if (n.tagName === "INPUT") n.type = f.type || "text";
      n.dataset.field = f.key;
      n.placeholder = f.placeholder || "";
      for (const opt of f.options || [])
        node(n, "option", opt.label ?? opt).value = opt.value ?? opt;
      if (f.type === "checkbox") n.checked = !!f.value;
      else if (f.value != null) n.value = f.value;
    }
  }
  buttons(root, view.actions, true);
  if (view.note) node(root, "p", view.note);
  if (view.text) {
    const controls = node(root, "div", "", "buttons");
    controls.style.margin = "8px 10px";
    node(controls, "button", "Copy").onclick = () =>
      post("copy", { text: view.text });
    node(controls, "button", "Ask Pulse").onclick = () =>
      post("chat", { text: view.text });
    node(root, "pre", view.text);
  }
  const list = node(root, "div", "", view.grid ? "items grid" : "items");
  const backgrounds = route === "appearance.background";
  if (backgrounds) list.classList.add("backgrounds");
  for (const r of view.rows || []) {
    const row = node(list, "div", "", "entry");
    const b = node(
      row,
      r.action ? "button" : "div",
      "",
      r.action ? "" : "info",
    );
    if (r.action) b.onclick = () => go(r.action);
    if (backgrounds && r.preview) {
      const frame = node(b, "span", "", "preview");
      b.title = r.filename;
      frame.setAttribute("aria-busy", "true");
      previews.set(r.preview, frame);
      queue.push(r.preview);
    } else picture(b, r.image);
    const copy = node(b, "span", "", "copy");
    node(copy, "strong", r.title);
    for (const t of [r.subtitle, r.detail]) if (t) node(copy, "small", t);
    if (r.badge) node(b, "span", r.badge, "badge");
    buttons(row, r.actions);
    row.primary = r.action || r.actions?.[0];
    entries.push(row);
  }
  nextPreview();
  nextPreview();
  if (!view.query) filter();
  choose(index, index > 0);
  if (!$("bar").hidden) $("find").focus();
  else (root.querySelector("[data-field]") || root).focus();
  if (view.refresh)
    timer = setTimeout(
      () => {
        if (!pending && !busy && !root.querySelector(":focus"))
          go({ route }, false, true);
      },
      Math.max(1, view.refresh) * 1000,
    );
}
function filter() {
  selected = false;
  if (view.query) return;
  const words = $("find").value.toLowerCase().trim().split(/\s+/);
  for (const r of entries)
    r.hidden = !words.every((w) => (r.textContent + " " + (r.firstChild.title || "")).toLowerCase().includes(w));
  $("tools").scrollTop = 0;
  choose(0, false);
}
function cancel() {
  pending = null;
  $("confirm").hidden = true;
  $("tools").inert =
    $("bar").inert =
    document.querySelector("header").inert =
      false;
  const target = beforeConfirm?.isConnected ? beforeConfirm : $("find");
  beforeConfirm = null;
  target.focus({ preventScroll: true });
  choose(active);

}
function back() {
  if (pending) return cancel();
  if (busy) return;
  if (!stack.length) return post("hide");
  clearTimeout(timer);
  say("");
  const prev = stack.pop();
  route = prev.route;
  view = prev.view;
  render(prev.q, prev.index);
}
$("back").onclick = back;
$("close").onclick = () => post("hide");
$("cancel").onclick = cancel;
$("apply").onclick = () => {
  const a = pending;
  cancel();
  go(a, true);
};
$("home").onclick = () => go({ route: "home" });
$("reload").onclick = () => go({ route }, false, true);
$("find").oninput = filter;
$("tools").addEventListener("focusin", (e) => {
  const row = e.target.closest(".entry");
  if (!row) return;
  selected = true;
  choose(entries.filter(r => !r.hidden).indexOf(row));
});
function move(e) {
  const rows = entries.filter(r => !r.hidden);
  const grid = view.grid && rows.length;
  if (!rows.length || (!e.target.closest(".entry") && e.target !== $("find") && e.target !== $("tools"))) return;
  const horizontal = e.key === "ArrowLeft" || e.key === "ArrowRight";
  if (horizontal && (!grid || (e.target === $("find") && e.target.value))) return;
  e.preventDefault();
  const columns = grid ? getComputedStyle(rows[0].parentElement).gridTemplateColumns.split(" ").length : 1;
  const step = horizontal ? 1 : columns;
  const next = active + (["ArrowDown", "ArrowRight"].includes(e.key) ? step : -step);
  if (next < 0 || next >= rows.length) {
    if (e.key === "ArrowUp" && !$("bar").hidden) $("find").focus();
    return;
  }
  selected = true;
  choose(next);
  if (e.target !== $("find") || grid) {
    const button = rows[next].querySelector("button:enabled");
    (button || $("find")).focus({ preventScroll: true });
  }
}
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") {
    e.preventDefault();
    back();
    return;
  }
  if (pending) {
    if (["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"].includes(e.key)) {
      e.preventDefault();
      $(e.target === $("apply") ? "cancel" : "apply").focus();
    }
    return;
  }
  if (busy || e.isComposing) return;
  if (e.ctrlKey && ["k", "r"].includes(e.key)) {
    e.preventDefault();
    $(e.key === "k" ? "home" : "reload").click();
    return;
  }
  if (e.target.matches("[data-field]")) {
    if (e.key === "Enter" && (e.ctrlKey || e.target.tagName === "INPUT")) {
      e.preventDefault();
      go(view.actions?.[0]);
    }
    return;
  }
  if (["ArrowDown", "ArrowUp", "ArrowLeft", "ArrowRight"].includes(e.key)) {
    move(e);
  } else if (e.key === "Enter" && !e.target.closest("button")) {
    e.preventDefault();
    if (view.query && !selected && e.target === $("find"))
      go({ route, data: { q: $("find").value } }, false, true);
    else
      go(
        entries.filter((r) => !r.hidden)[active]?.primary || view.actions?.[0],
      );
  }
}, true);
window.receive = (d) => {
  if (d.preview) {
    if (d.generation !== generation || !previews.has(d.preview)) return;
    const frame = previews.get(d.preview);
    previews.delete(d.preview);
    frame.removeAttribute("aria-busy");
    picture(frame, d.image);
    const unavailable = () => { frame.textContent = "Preview unavailable"; };
    if (frame.firstChild) frame.firstChild.onerror = unavailable;
    else unavailable();
    nextPreview();
    return;
  }
  if (d.theme)
    for (const [k, v] of Object.entries(d.theme))
      document.documentElement.style.setProperty("--" + k, v);
  if (d.start) go({ route: d.start }, false, true);
  if (d.id && d.id !== serial) return;
  if (d.id) {
    busy = false;
    choose(active, false);
  }
  if (d.error || d.notice) say(d.error || d.notice);
  if (d.view) {
    if (!d.replace && !d.view.replace && view.title) {
      stack.push({ route, view, q: $("find").value, index: active });
      if (stack.length > 12) stack.shift();
    }
    const q =
      d.replace && route === d.route && d.view.title === view.title
        ? $("find").value
        : "";
    route = d.route;
    view = d.view;
    render(q, d.replace ? active : 0);
  }
};
post("ready");
