"use strict";
const $ = (id) => document.getElementById(id);
const main = $("main"), input = $("input"), composer = $("composer");
const paths = {
  history: "M3 4v6h6M3 10a9 9 0 1 1 2 8M12 7v5l3 2",
  plus: "M5 12h14M12 5v14", close: "M6 6l12 12M18 6L6 18",
  user: "M16 8a4 4 0 1 1-8 0 4 4 0 0 1 8 0M4 21v-2a8 5 0 0 1 16 0v2",
  command: "M8 8V5a2 2 0 1 0-2 3h12a2 2 0 1 0-2-3v14a2 2 0 1 0 2-3H6a2 2 0 1 0 2 3V8",
  panel: "M3 4h18v16H3zM9 4v16", search: "M16 10a6 6 0 1 1-12 0 6 6 0 0 1 12 0M14.5 14.5 21 21",
  attach: "M20 11l-8 9a6 6 0 0 1-9-8l9-10a4 4 0 0 1 6 6L8 19a2 2 0 0 1-3-3L15 5",
  context: "M16 8v6a3 3 0 0 0 6 0v-2a9 9 0 1 0-4 7M16 11a4 4 0 1 0-1 5",
  model: "M4 6h16v12H4zM8 10h8M8 14h5",
  think: "M9 18h6M10 21h4M9 15c0-3-4-3-4-7a7 6 0 0 1 14 0c0 4-4 4-4 7",
  web: "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0M3 12h18M12 3c-6 5-6 13 0 18M12 3c6 5 6 13 0 18",
  private: "M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3M12 14v3",
  send: "M12 20V4M5 11l7-7 7 7", stop: "M5 5h14v14H5z",
  check: "M4 12l5 5L20 6",
  copy: "M8 8h12v13H8zM4 16V4h12", retry: "M4 4v6h6M4 10a8 8 0 1 1 1 7",
  edit: "M4 16 17 3l4 4L8 20l-5 1zM14 6l4 4", trash: "M3 6h18M6 6l1 15h10l1-15M9 6V3h6v3",
  pin: "M8 3h8l-1 7 4 4H5l4-4zM12 14v7", paste: "M8 5H5v16h14V5h-3M8 3h8v4H8z",
  code: "M8 6l-6 6 6 6M16 6l6 6-6 6M14 3l-4 18",
  wrap: "M3 5h18M3 10h14a4 4 0 0 1 0 8h-5M15 15l-3 3 3 3M3 15h5",
  settings: "M4 6h16M4 12h16M4 18h16M8 4v4M16 10v4M10 16v4",
  image: "M3 4h18v16H3zM7 15l4-5 4 5 2-3 4 5M8 8h1",
  pulse: "M3 12h5l3-7 5 14 3-7h2",
  folder: "M3 6h7l2 2h9v12H3z", archive: "M3 4h18v4H3zM5 8v12h14V8M9 12h6",
  tag: "M3 4h9l9 9-8 8-10-10zM8 8h.1", branch: "M6 3v12a3 3 0 1 0 3 3M6 7a3 3 0 1 0 0-6M18 5a3 3 0 1 0 0 6M18 8c0 7-12 5-12 10",
  down: "M6 9l6 6 6-6", up: "M6 15l6-6 6 6", note: "M4 3h16v13l-5 5H4zM15 21v-5h5",
  download: "M12 3v12M7 10l5 5 5-5M4 17v4h16v-4",
  compare: "M3 6h8v12H3zM13 6h8v12h-8z", more: "M4 12h1M11.5 12h1M19 12h1",
  collapse: "M4 8h16M4 16h16M9 11l3 3 3-3"
};
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 24 24");
  svg.setAttribute("aria-hidden", "true");
  const path = document.createElementNS(svg.namespaceURI, "path");
  path.setAttribute("d", paths[name] || paths.command);
  svg.append(path);
  return svg;
}
document.querySelectorAll("[data-icon]").forEach((node) => node.prepend(icon(node.dataset.icon)));
function el(parent, tag, text = "", cls = "") {
  const node = document.createElement(tag);
  if (text) node.textContent = text;
  if (cls) node.className = cls;
  if (parent) parent.append(node);
  return node;
}
function btn(parent, label, fn, symbol = "", only = false, cls = "") {
  const node = el(parent, "button", only ? "" : label, cls);
  node.type = "button";
  node.title = label;
  node.setAttribute("aria-label", label);
  if (symbol) node.prepend(icon(symbol));
  node.onclick = fn;
  return node;
}
const post = (action, data = {}) => window.webkit?.messageHandlers?.pulse?.postMessage(JSON.stringify({ action, ...data }));
$("model").prepend(icon("pulse"));
const MAX_IMAGES = 4;
let chats = [], sessionChats = [], current = null, signed = false, auth = "", deviceCode = "";
let historyFilter = "all", searchMatches = [], searchIndex = 0;
let branchPicker = null;
const providers = [["codex", "ChatGPT"], ["ollama", "Ollama"], ["lmstudio", "LM Studio"], ["anthropic", "Anthropic"], ["gemini", "Gemini"]];
function id() {
  return Array.from(crypto.getRandomValues(new Uint8Array(16)), (b) => b.toString(16).padStart(2, "0")).join("");
}
function normalizeChat(chat) {
  chat.id ||= id();
  chat.updatedAt ||= 0;
  return chat;
}
function allChats() { return [...chats, ...sessionChats]; }
let preferences = { model: "", provider: "codex", effort: "", deep: false, web: false, historyOpen: false, commands: [], memory: [], memoryEnabled: false };
let models = [], modelProvider = "codex", providerError = "", useWeb = false;
let job = null, queue = [], reading = false, mode = "", popup = "", popupItems = [], selected = 0, popupSearch = null;
let newTemporary = false, previewId = "", settingsOpen = false, streamFrame = 0;
let parkedDrafts = [];
const drafts = new WeakMap();
let draftSerial = 0;
const emptyDraft = () => ({ ticket: ++draftSerial, text: "", images: [], contexts: [], paste: false });
let newDraft = emptyDraft(), draft = newDraft;
function savePrefs() { post("preferences", { preferences }); }
function saveChats() { post("save", { chats: chats.filter((chat) => !chat.temporary) }); }
function error(message = "") {
  $("alert").hidden = !message;
  $("alert").textContent = message;
  if (mode) layout();
}
function setMode(next) {
  if (mode === next) return;
  mode = next;
  document.body.classList.remove("compact", "draft", "wide");
  if (next === "draft") document.body.classList.add("compact");
  if (next !== "chat") document.body.classList.add(next);
  $("workspace").hidden = next === "compact" || next === "draft";
  const compact = document.body.classList.contains("compact");
  const nav = $("navigation");
  if (compact) $("tools").insertBefore(nav, $("send"));
  else document.querySelector(".topbar").append(nav);
  post("resize", { mode: next });
}
function effectiveProvider() { return draft.provider || current?.provider || preferences.provider; }
function effectiveModel() { return draft.model ?? current?.model ?? preferences.model; }
function effectiveDeep() { return draft.deep ?? current?.deep ?? preferences.deep; }
function effectiveEffort() { return draft.effort ?? current?.effort ?? preferences.effort; }
function setSelection(provider, model = "", effort = "") {
  const target = current || draft;
  Object.assign(target, { provider, model, effort, deep: effort === "high" || effort === "xhigh" });
  if (current && !current.temporary) saveChats();
}
function layout() {
  const history = !!preferences.historyOpen;
  $("sidebar").hidden = !history;
  $("history").setAttribute("aria-pressed", String(history));
  const expanded = current || popup || queue.length || draft.editIndex !== undefined;
  const attached = draft.images.length || draft.contexts.length || !$("alert").hidden;
  setMode(settingsOpen || history ? "wide" : expanded ? "chat" : attached ? "draft" : "compact");
  $("search-chat").disabled = !current;
  $("chat-title").textContent = current ? (current.temporary ? "Temporary chat" : current.title) : newTemporary ? "Temporary chat" : "Quick Chat";
  $("private").setAttribute("aria-pressed", String(current ? !!current.temporary : newTemporary));
  $("private").disabled = !!current;
  $("private").title = current?.temporary || newTemporary ? "Temporary chat enabled" : "Temporary chat";
  $("deep").setAttribute("aria-pressed", String(effectiveDeep()));
  $("web").setAttribute("aria-pressed", String(useWeb && effectiveProvider() === "codex"));
  $("web").disabled = effectiveProvider() !== "codex";
  const model = models.find((item) => item.id === effectiveModel());
  const provider = providers.find(([key]) => key === effectiveProvider())?.[1] || "ChatGPT";
  const name = model?.label || effectiveModel() || provider;
  $("model-name").textContent = name;
  $("model").title = "Choose model (" + name + ")";
  $("model").setAttribute("aria-label", $("model").title);
  input.placeholder = current ? "Ask a follow-up…" : newTemporary ? "Ask in a temporary chat…" : "Ask anything…";
  $("stop").hidden = !job;
  $("send-label").textContent = job ? "Queue" : "Send";
  $("send").title = job ? "Queue message (Enter)" : "Send (Enter)";
}
function switchChat(chat) {
  if (current?.temporary) parkDraft(draft, true, current);
  if (current) drafts.set(current, draft);
  else newDraft = draft;
  current = chat;
  closeChatSearch();
  if (preferences.historyOpen && matchMedia("(max-width: 430px)").matches) { preferences.historyOpen = false; savePrefs(); }
  draft = chat ? (drafts.get(chat) || emptyDraft()) : newDraft;
  if (chat) drafts.set(chat, draft);
  closePopup();
  error();
  syncDraft();
  renderConversation();
  renderHistory();
  layout();
  input.focus();
}
function parkDraft(value, temporary = false, chat = null) {
  if ((value.text || value.images.length || value.contexts.length) && !parkedDrafts.some((entry) => entry.draft === value))
    parkedDrafts.push({ draft: value, temporary, chat });
}
function fresh() {
  if (current) {
    drafts.set(current, draft);
    if (current.temporary) parkDraft(draft, true, current);
    parkDraft(newDraft, newTemporary);
  } else parkDraft(draft, newTemporary);
  current = null;
  closeChatSearch();
  newDraft = emptyDraft();
  draft = newDraft;
  newTemporary = false;
  closePopup();
  error();
  syncDraft();
  renderConversation();
  renderHistory();
  layout();
  input.focus();
}
function ensureChat(text) {
  if (current) return current;
  current = { id: id(), updatedAt: Date.now(), title: (text || draft.images[0]?.name || "New chat").split("\n")[0].slice(0, 80), messages: [], ...(newTemporary ? { temporary: true } : {}), ...(draft.provider ? { provider: draft.provider, model: draft.model || "", effort: draft.effort || "", deep: !!draft.deep } : {}),
    ...(draft.preset ? { preset: draft.preset } : {}) };
  drafts.set(current, draft);
  if (current.temporary) sessionChats.unshift(current);
  newDraft = emptyDraft();
  return current;
}
function syncDraft() {
  input.value = draft.text;
  resizeInput();
  renderAttachments();
  renderQueue();
}
function resizeInput() {
  input.style.height = "auto";
  input.style.height = Math.min(input.scrollHeight, document.body.classList.contains("compact") ? 56 : 120) + "px";
}
function toggleHistory(open = !preferences.historyOpen) {
  preferences.historyOpen = open;
  savePrefs();
  closePopup();
  layout();
  renderHistory();
  if (open) $("filter").focus(); else input.focus();
}
function historyFilters() {
  const folders = [...new Set([...(preferences.folders || []), ...allChats().map((c) => c.folder).filter(Boolean)])].sort();
  showChoices("History filter", [
    ...[["all", "All chats"], ["archive", "Archived"], ["temporary", "Temporary chats"]].map(([value, label]) => ({
      label, icon: value === "archive" ? "archive" : "history", run: () => setHistoryFilter(value)
    })),
    ...folders.map((folder) => ({ label: folder, icon: "folder", run: () => setHistoryFilter("folder:" + folder) })),
    ...[...new Set(allChats().flatMap((c) => c.tags || []))].sort().map((tag) => ({
      label: "#" + tag, icon: "tag", run: () => setHistoryFilter("tag:" + tag)
    }))
  ], {search:true});
}
function setHistoryFilter(value) {
  historyFilter = value;
  const label = value === "all" ? "All chats" : value === "archive" ? "Archived" : value === "temporary" ? "Temporary" : value.split(":").slice(1).join(":");
  $("history-filter").replaceChildren(icon("settings"), document.createTextNode(label));
  closePopup(); renderHistory();
}
function createFolder() {
  const panel = popupShell("Create folder", "folder");
  const field = el(panel, "input", "", "popover-search");
  field.placeholder = "Folder name"; field.setAttribute("aria-label", "Folder name"); field.maxLength = 60;
  const submit = () => {
    const name = field.value.trim();
    if (!name) { field.focus(); return; }
    preferences.folders = [...new Set([...(preferences.folders || []), name])];
    savePrefs(); setHistoryFilter("folder:" + name);
  };
  field.onkeydown = (e) => { if (e.key === "Enter") { e.preventDefault(); submit(); } };
  btn(panel, "Create folder", submit, "folder", false, "primary"); field.focus();
}
function renderHistory() {
  const list = $("history-list");
  list.replaceChildren();
  if (!preferences.historyOpen) return;
  const term = $("filter").value.trim().toLowerCase();
  const items = allChats().filter((c) => {
    if (historyFilter === "archive" ? !c.archived : c.archived) return false;
    if (historyFilter === "temporary" && !c.temporary) return false;
    if (historyFilter.startsWith("folder:") && c.folder !== historyFilter.slice(7)) return false;
    if (historyFilter.startsWith("tag:") && !c.tags?.includes(historyFilter.slice(4))) return false;
    return !term || [c.title, c.folder || "", ...(c.tags || []), ...c.messages.map((m) => m.content || "")].some((s) => s.toLowerCase().includes(term));
  });
  items.sort((a, b) => Number(!!b.pin) - Number(!!a.pin) || (b.updatedAt || 0) - (a.updatedAt || 0));
  const today = new Date(); today.setHours(0,0,0,0);
  const week = today.getTime() - 6 * 86400000;
  let section = "";
  for (const chat of items) {
    const next = chat.pin ? "Pinned" : !chat.updatedAt ? "Earlier" : chat.updatedAt >= today.getTime() ? "Today" : chat.updatedAt >= week ? "Previous 7 days" : "Earlier";
    if (next !== section) { el(list, "div", next, "history-section"); section = next; }
    const row = el(list, "div", "", "row" + (current === chat ? " active" : ""));
    const open = btn(row, chat.title, () => switchChat(chat), "", false, "open-chat");
    open.replaceChildren();
    el(open, "span", chat.title);
    if (chat.temporary || chat.branchLabel || chat.folder || chat.tags?.length) {
      const meta = el(open, "small", [chat.temporary ? "Temporary" : "", chat.branchLabel, chat.folder, ...(chat.tags || []).map((t) => "#" + t)].filter(Boolean).join(" "), "chat-meta");
      meta.title = meta.textContent;
    }
    btn(row, "Chat options", () => historyOptions(chat), "more", true, "icon-button");
  }
  if (!items.length) el(list, "p", term ? "No matching chats." : "No chats here yet.", "history-empty");
}
function historyOptions(chat) {
  const persist = () => { if (!chat.temporary) saveChats(); renderHistory(); layout(); };
  showChoices("Chat options", [
    { label: "Rename", icon: "edit", run: () => editChatDetails(chat, persist) },
    { label: chat.pin ? "Unpin chat" : "Pin chat", icon: "pin", run: () => { chat.pin = !chat.pin; closePopup(); persist(); } },
    { label: "Move to folder or tag", icon: "folder", run: () => editChatDetails(chat, persist, true) },
    { label: chat.archived ? "Unarchive chat" : "Archive chat", icon: "archive", run: () => { chat.archived = !chat.archived; closePopup(); persist(); } },
    { label: "Export chat", icon: "download", run: () => exportChat(chat) },
    { label: "Delete chat", icon: "trash", run: () => {
      if (job?.chat === chat) { closePopup(); error("Stop this response before deleting the chat."); return; }
      showChoices("Delete chat?", [{ label: "Delete chat", icon: "trash", run: () => {
        queue = queue.filter((q) => q.chat !== chat);
        chats = chats.filter((c) => c !== chat); sessionChats = sessionChats.filter((c) => c !== chat);
        parkedDrafts = parkedDrafts.filter((entry) => entry.chat !== chat);
        if (current === chat) fresh();
        closePopup(); saveChats(); renderHistory(); renderQueue();
      } }, { label: "Cancel", icon: "close", run: closePopup }]);
    } }
  ]);
}
function editChatDetails(chat, persist, organize = false) {
  const panel = popupShell(organize ? "Organize chat" : "Rename chat", "details");
  function field(label, value, max) {
    const wrap = el(panel, "label", label, "detail-field");
    const input = el(wrap, "input"); input.value = value; input.maxLength = max; return input;
  }
  const title = organize ? null : field("Chat title", chat.title, 100);
  const folder = organize ? field("Folder", chat.folder || "", 60) : null;
  const tags = organize ? field("Tags, separated by commas", (chat.tags || []).join(", "), 240) : null;
  if (folder) {
    const list = el(panel, "datalist"); list.id = "folder-options"; folder.setAttribute("list", list.id);
    for (const name of preferences.folders || []) { const option = el(list, "option"); option.value = name; }
  }
  btn(panel, "Save", () => {
    if (title) chat.title = title.value.trim() || chat.title;
    if (folder) {
      chat.folder = folder.value.trim(); chat.tags = [...new Set(tags.value.split(",").map((s) => s.trim()).filter(Boolean))].slice(0, 12);
      if (chat.folder && !chat.temporary) preferences.folders = [...new Set([...(preferences.folders || []), chat.folder])];
      if (!chat.temporary) savePrefs();
    }
    closePopup(); persist();
  }, "", false, "primary");
  (title || folder).focus();
}
function exportChat(chat) {
  const text = ["# " + chat.title, ...chat.messages.map((m) => "## " + (m.role === "user" ? "You" : "Pulse") + "\n\n" + saveMessageText(m))].join("\n\n");
  closePopup(); post("exportChat", { name: chat.title, text });
}
function clearSearchMarks() {
  for (const mark of main.querySelectorAll("mark.chat-match")) {
    const parent = mark.parentNode;
    mark.replaceWith(document.createTextNode(mark.textContent)); parent.normalize();
  }
  searchMatches = [];
}
function searchConversation(scroll = true) {
  clearSearchMarks();
  const term = $("chat-query").value.trim();
  if (term) {
    const escaped = term.replace(/[.*+?^$${}()|[\]\\]/g, "\\$&");
    const pattern = new RegExp(escaped, "gi");
    for (const content of main.querySelectorAll(".markdown, .user-text")) {
      const walker = document.createTreeWalker(content, NodeFilter.SHOW_TEXT);
      const nodes = []; while (walker.nextNode()) nodes.push(walker.currentNode);
      for (const node of nodes) {
        const value = node.nodeValue; pattern.lastIndex = 0;
        let match, last = 0; const fragment = document.createDocumentFragment();
        while ((match = pattern.exec(value))) {
          fragment.append(document.createTextNode(value.slice(last, match.index)));
          const mark = el(fragment, "mark", match[0], "chat-match"); searchMatches.push(mark);
          last = pattern.lastIndex;
        }
        if (last) { fragment.append(document.createTextNode(value.slice(last))); node.replaceWith(fragment); }
      }
    }
  }
  searchIndex = Math.min(searchIndex, Math.max(0, searchMatches.length - 1));
  showSearchMatch(scroll);
}
function showSearchMatch(scroll) {
  searchMatches.forEach((mark, i) => mark.classList.toggle("current-match", i === searchIndex));
  $("match-count").textContent = searchMatches.length ? (searchIndex + 1) + " of " + searchMatches.length : $("chat-query").value.trim() ? "No matches" : "";
  $("match-prev").disabled = $("match-next").disabled = !searchMatches.length;
  if (scroll && searchMatches[searchIndex]) {
    const mark = searchMatches[searchIndex];
    const block = mark.closest(".code-block");
    if (block?.classList.contains("folded")) block.classList.remove("folded");
    mark.scrollIntoView({block: "nearest", inline: "nearest"});
  }
}
function moveSearch(step) {
  if (!searchMatches.length) return;
  searchIndex = (searchIndex + step + searchMatches.length) % searchMatches.length; showSearchMatch(true);
}
function openChatSearch() {
  if (!current) return;
  closePopup(); $("chat-search").hidden = false;
  searchConversation(false); $("chat-query").focus(); $("chat-query").select();
}
function closeChatSearch() {
  $("chat-search").hidden = true; $("chat-query").value = ""; searchIndex = 0; clearSearchMarks();
}
$("search-chat").onclick = openChatSearch;
$("chat-query").oninput = () => { searchIndex = 0; searchConversation(); };
$("chat-query").onkeydown = (e) => {
  if (e.key === "Enter") { e.preventDefault(); moveSearch(e.shiftKey ? -1 : 1); }
  if (e.key === "Escape") { e.preventDefault(); e.stopPropagation(); closeChatSearch(); input.focus(); }
};
$("match-prev").onclick = () => moveSearch(-1);
$("match-next").onclick = () => moveSearch(1);
$("close-search").onclick = () => { closeChatSearch(); input.focus(); };
$("history-filter").onclick = historyFilters;
$("new-folder").onclick = createFolder;
function showImage(image) {
  previewId = image.id;
  $("large-image").alt = image.name || "Image preview";
  $("large-image").removeAttribute("src");
  $("lightbox").hidden = false;
  $("close-image").focus();
  if (image.data) $("large-image").src = image.data;
  else if (image.thumb) {
    $("large-image").src = image.thumb;
    post("preview", { id: image.id });
  }
}
function closeImage() {
  $("lightbox").hidden = true;
  $("large-image").removeAttribute("src");
  previewId = "";
  input.focus();
}
function renderAttachments() {
  const box = $("attachments");
  box.replaceChildren();
  for (const image of draft.images) {
    const tile = el(box, "div", "", "attachment");
    const open = btn(tile, "Preview " + image.name, () => showImage(image), "", true);
    const photo = el(open, "img");
    photo.src = image.thumb; photo.alt = image.name;
    el(tile, "span", image.name);
    btn(tile, "Remove " + image.name, () => { draft.images = draft.images.filter((i) => i !== image); renderAttachments(); layout(); }, "close", true);
  }
  for (const context of draft.contexts) {
    const tile = el(box, "div", "", "attachment context-chip");
    tile.append(icon("context"));
    btn(tile, context.name, () => inspectContext(context), "", false);
    btn(tile, "Remove " + context.name, () => { draft.contexts = draft.contexts.filter((c) => c !== context); renderAttachments(); layout(); }, "close", true);
  }
  box.hidden = !box.children.length;
  $("attach").disabled = reading || draft.images.length >= MAX_IMAGES;
}
async function prepareImage(file) {
  if (!["image/png", "image/jpeg", "image/webp"].includes(file.type)) throw Error("Choose a PNG, JPEG or WebP image.");
  if (file.size > 20 * 1024 * 1024) throw Error("Choose an image under 20 MB.");
  const photo = new Image(), url = file.data || URL.createObjectURL(file);
  try {
    photo.src = url;
    await photo.decode();
    if (photo.naturalWidth * photo.naturalHeight > 48000000) throw Error("Choose an image under 48 megapixels.");
    const canvas = document.createElement("canvas");
    function scaled(limit) {
      const scale = Math.min(1, limit / Math.max(photo.naturalWidth, photo.naturalHeight));
      canvas.width = Math.max(1, Math.round(photo.naturalWidth * scale));
      canvas.height = Math.max(1, Math.round(photo.naturalHeight * scale));
      canvas.getContext("2d").drawImage(photo, 0, 0, canvas.width, canvas.height);
      return canvas.toDataURL("image/png");
    }
    const data = scaled(2400), thumb = scaled(180);
    if (data.length > 24 * 1024 * 1024) throw Error("Image is too large. Try a smaller one.");
    const id = Array.from(crypto.getRandomValues(new Uint8Array(16)), (b) => b.toString(16).padStart(2, "0")).join("");
    return { id, name: file.name || "Clipboard image", thumb, data };
  } finally { if (!file.data) URL.revokeObjectURL(url); }
}
async function attach(files) {
  if (!files.length || reading) return;
  if (files.length + draft.images.length > MAX_IMAGES) return error("Attach up to four images per message.");
  const target = draft;
  reading = true; renderAttachments(); error();
  try { for (const file of files) target.images.push(await prepareImage(file)); }
  catch (e) { error(e instanceof DOMException ? "Couldn’t read that image. Try another file." : e.message); }
  finally { reading = false; renderAttachments(); if (target === draft) { layout(); input.focus(); } }
}
$("picker").onchange = (e) => { const files = Array.from(e.target.files); e.target.value = ""; attach(files); };
$("attach").onclick = () => $("picker").click();
document.addEventListener("paste", (e) => {
  if (e.clipboardData?.files.length) { e.preventDefault(); attach(Array.from(e.clipboardData.files)); }
});
document.addEventListener("dragover", (e) => {
  if (Array.from(e.dataTransfer.types).includes("Files")) { e.preventDefault(); composer.classList.add("dropping"); }
});
document.addEventListener("dragleave", (e) => { if (!e.relatedTarget) composer.classList.remove("dropping"); });
document.addEventListener("drop", (e) => {
  e.preventDefault(); composer.classList.remove("dropping"); attach(Array.from(e.dataTransfer.files));
});
const wraps = new WeakMap(), collapsed = new WeakMap();
function highlight(code) {
  const source = code.textContent;
  const pattern = /("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\x60(?:\\.|[^\x60\\])*\x60|\/\/[^\n]*|#[^\n]*|\/\*[\s\S]*?\*\/|\b(?:const|let|var|function|return|if|else|for|while|class|import|from|export|async|await|new|throw|try|catch|def|in|is|not|and|or|as|with|pass|fn|pub|use|impl|struct|match|true|false|null|None|True|False|SELECT|FROM|WHERE|JOIN|INSERT|UPDATE|DELETE)\b|\b\d+(?:\.\d+)?\b)/g;
  let last = 0, match;
  const fragment = document.createDocumentFragment();
  while ((match = pattern.exec(source))) {
    fragment.append(document.createTextNode(source.slice(last, match.index)));
    const token = match[0];
    const cls = /^["'\x60]/.test(token) ? "token-string" : /^(\/\/|#|\/\*)/.test(token) ? "token-comment" : /^\d/.test(token) ? "token-number" : "token-keyword";
    el(fragment, "span", token, cls);
    last = pattern.lastIndex;
  }
  fragment.append(document.createTextNode(source.slice(last)));
  code.replaceChildren(fragment);
}
function markdown(text, message) {
  const root = el(null, "div", "", "markdown");
  root.innerHTML = DOMPurify.sanitize(marked.parse(text || ""), {
    ALLOWED_TAGS: "p strong em del h1 h2 h3 h4 ul ol li pre code br hr blockquote table thead tbody tr th td a".split(" "),
    ALLOWED_ATTR: ["class", "href", "title"]
  });
  for (const link of root.querySelectorAll("a")) {
    const href = link.getAttribute("href") || "";
    if (!/^https:\/\//i.test(href)) link.replaceWith(document.createTextNode(link.textContent));
    else { link.removeAttribute("title"); link.setAttribute("rel", "noreferrer"); }
  }
  const wrapped = wraps.get(message) || new Set(), folded = collapsed.get(message) || new Set();
  root.querySelectorAll("pre").forEach((pre, index) => {
    const code = pre.querySelector("code");
    const language = code?.className.match(/(?:^|\s)language-([\w+-]+)/)?.[1] || "Code";
    if (code) highlight(code);
    const box = el(null, "div", "", "code-block" + (wrapped.has(index) ? " wrap" : "") + (folded.has(index) ? " folded" : ""));
    box.dataset.index = String(index);
    pre.replaceWith(box);
    const head = el(box, "div", "", "code-head");
    el(head, "span", language);
    const controls = el(head, "div");
    for (const [label, action, symbol] of [[folded.has(index) ? "Expand code" : "Collapse code", "collapse", "collapse"], ["Wrap", "wrap", "wrap"], ["Save snippet", "code-save", "note"], ["Copy code", "code-copy", "copy"]]) {
      const b = btn(controls, label, null, symbol, true);
      b.dataset.action = action;
      if (action === "wrap") b.setAttribute("aria-pressed", String(wrapped.has(index)));
      if (action === "collapse") b.setAttribute("aria-expanded", String(!folded.has(index)));
    }
    box.append(pre);
  });
  return root;
}
function syncNode(old, next) {
  if (old.nodeType !== next.nodeType || old.nodeName !== next.nodeName) {
    old.replaceWith(next.cloneNode(true)); return;
  }
  if (old.nodeType === Node.TEXT_NODE) {
    if (old.nodeValue !== next.nodeValue) old.nodeValue = next.nodeValue;
    return;
  }
  if (old.nodeType !== Node.ELEMENT_NODE) return;
  for (const a of Array.from(old.attributes)) if (!next.hasAttribute(a.name)) old.removeAttribute(a.name);
  for (const a of Array.from(next.attributes)) if (old.getAttribute(a.name) !== a.value) old.setAttribute(a.name, a.value);
  const children = Array.from(next.childNodes);
  for (let i = 0; i < children.length; i++) {
    if (old.childNodes[i]) syncNode(old.childNodes[i], children[i]);
    else old.append(children[i].cloneNode(true));
  }
  while (old.childNodes.length > children.length) old.lastChild.remove();
}
function updateMarkdown(body, message) {
  syncNode(body, markdown(message.content, message));
}
function isAtBottom() { return main.scrollHeight - main.scrollTop - main.clientHeight < 48; }
function scrollBottom() { main.scrollTop = main.scrollHeight; }
function addMessage(message, index, streaming = false) {
  const article = el(main, "article");
  article.dataset.index = String(index);
  article.dataset.role = message.role;
  const head = el(article, "div", "", "message-head");
  head.append(icon(message.role === "assistant" ? "pulse" : "user"));
  el(head, "span", message.role === "assistant" ? "Pulse" : "You");
  if (streaming && !message.content) {
    el(head, "span", "Thinking…", "thinking").setAttribute("role", "status");
  }
  if (message.role === "assistant" && message.model) el(head, "small", message.model, "message-model");
  let turn = article;
  if (message.role === "assistant") {
    article.append(markdown(message.content, message));
  } else {
    if (message.images?.length) {
      const images = el(article, "div");
      for (const image of message.images) {
        const b = btn(images, "Preview " + image.name, () => showImage(image), "", true, "message-image");
        const photo = el(b, "img"); photo.src = image.thumb; photo.alt = image.name;
      }
    }
    if (message.contexts?.length) {
      const contexts = el(article, "div", "", "message-actions");
      for (const context of message.contexts) btn(contexts, context.name, () => inspectContext(context), "context");
    }
    turn = el(article, "div", "", "user-turn");
    if (message.content) el(turn, "div", message.content, "user-text");
  }
  if (!streaming) {
    const actions = el(turn, "div", "", "message-actions");
    const add = (label, action, symbol) => {
      const b = btn(actions, label, null, symbol, action !== "compare"); b.dataset.action = action; return b;
    };
    if (message.content) add("Copy", "copy", "copy");
    if (message.role === "assistant") {
      add("Regenerate", "retry", "retry");
      if (hasComparisons(index)) add("Compare", "compare", "compare");
      add("More answer actions", "more", "more").setAttribute("aria-haspopup", "listbox");
    } else add("Edit", "edit", "edit");
    if (message.role === "user" && index === current?.messages.length - 1) add("Retry", "retry", "retry");
  }
  return article;
}
function hasComparisons(index) {
  if (!current || index < 1) return false;
  const root = current.branchAt === index && current.parentId ? current.parentId : current.id;
  const prompt = current.messages[index - 1]?.content;
  return allChats().filter((c) => (c.id === root || (c.parentId === root && c.branchAt === index)) &&
    c.messages[index - 1]?.content === prompt && c.messages[index]?.role === "assistant").length > 1;
}
function renderConversation() {
  main.replaceChildren();
  if (!current) return;
  current.messages.forEach((message, i) => addMessage(message, i));
  if (job?.chat === current) {
    job.article = addMessage(job.message, current.messages.length, true);
  }
  scrollBottom();
  if (!$("chat-search").hidden) searchConversation(false);
}
function updateStream() {
  if (!job || current !== job.chat || !job.article) return;
  const follow = isAtBottom();
  job.article.querySelector('[role="status"]')?.remove();
  clearSearchMarks();
  updateMarkdown(job.article.querySelector(".markdown"), job.message);
  if (!$("chat-search").hidden) searchConversation(false);
  if (follow) scrollBottom();
}
function stream(delta) {
  if (!job || typeof delta !== "string") return;
  job.message.content += delta;
  if (!streamFrame) streamFrame = requestAnimationFrame(() => { streamFrame = 0; updateStream(); });
}
function saveMessageText(message) {
  const context = (message.contexts || []).map((c) => "Context: " + c.name + "\n" + c.text).join("\n\n");
  return [message.content, context].filter(Boolean).join("\n\n");
}
function sendRequest(chat, options) {
  // A cancelled or interrupted request can leave an unanswered question. Keep it
  // visible for retry, but send only complete pairs plus the current user turn.
  const recent = chat.messages.filter((m, i, all) =>
    m.role !== "user" || all[i + 1]?.role !== "user"
  ).slice(-41);
  const messages = recent.map((m) => ({ role: m.role, content: saveMessageText(m) }));
  let room = MAX_IMAGES;
  for (let i = recent.length - 1; i >= 0 && room; i--) {
    const list = recent[i].images;
    if (!list?.length) continue;
    if (list.length > room) break;
    messages[i].images = list.map(({ id, data }) => ({ id, ...(data ? { data } : {}) }));
    room -= list.length;
  }
  if (!messages.at(-1).content) messages.at(-1).content = "Describe the attached images.";
  post("ask", { messages, ...options, temporary: !!chat.temporary, memory: !!preferences.memoryEnabled && !chat.temporary });
}
function requestOptions() {
  const preset = draft.preset || current?.preset;
  return { provider: effectiveProvider(), model: effectiveModel(), effort: effectiveEffort(), deep: effectiveDeep(),
    web: useWeb && effectiveProvider() === "codex", ...(preset?.instructions ? { instructions: preset.instructions } : {}) };
}
function startRequest(item) {
  const { chat, message, index, options } = item;
  if (index !== undefined) chat.messages = chat.messages.slice(0, index);
  if (message) chat.messages.push(message);
  if (!chat.temporary) {
    chat.updatedAt = Date.now();
    chats = [chat, ...chats.filter((c) => c !== chat)];
    saveChats();
  }
  job = { chat, message: { role: "assistant", content: "", model: options.model || "", provider: options.provider }, options };
  error();
  if (current === chat) renderConversation();
  renderHistory(); layout(); renderQueue();
  sendRequest(chat, options);
}
function enqueue(item) {
  if (job || auth) {
    queue.push(item); renderQueue(); layout(); return;
  }
  startRequest(item);
}
function finishRequest(data) {
  if (!job) return;
  if (streamFrame) { cancelAnimationFrame(streamFrame); streamFrame = 0; }
  if (typeof data.reply === "string") job.message.content = data.reply;
  const done = job;
  const follow = isAtBottom();
  const offerPaste = done.chat.messages.at(-1)?.paste && data.reply;
  if (done.message.content) done.chat.messages.push(done.message);
  if (!done.chat.temporary) saveChats();
  if (data.reply && preferences.notifyCompleted) post("completed", { temporary: !!done.chat.temporary });
  job = null;
  if (current === done.chat && done.article?.isConnected) {
    if (done.message.content) {
      const finalArticle = addMessage(done.message, done.chat.messages.length - 1);
      done.article.replaceWith(finalArticle);
    } else done.article.remove();
    if (follow) scrollBottom();
  }
  layout(); renderHistory(); renderQueue();
  if (data.error) error(data.error);
  if (popup === "account") openAccount();
  if (offerPaste && current === done.chat && !queue.length && !popup && !settingsOpen) confirmPaste(data.reply);
  if (queue.length && !auth && !data.error && !data.stopped) {
    const next = queue.shift();
    startRequest(next);
  }
}
function submit(confirmed = false) {
  if (reading) return;
  if (auth) { openAccount(); return; }
  const text = draft.text.trim();
  if (!text && !draft.images.length && !draft.contexts.length) return;
  if (effectiveProvider() === "codex" && !signed) { openAccount(); return; }
  const source = current;
  const index = draft.editIndex;
  if (index !== undefined && job?.chat === source) { error("Wait for this response before editing the chat."); return; }
  const options = requestOptions();
  const chat = index === undefined ? ensureChat(text) : createBranch(source, index, "Edited message");
  const message = { role: "user", content: text, ...(draft.images.length ? { images: [...draft.images] } : {}), ...(draft.contexts.length ? { contexts: [...draft.contexts] } : {}), ...(draft.paste ? { paste: true } : {}) };
  const item = { chat, message, options };
  useWeb = false;
  draft = emptyDraft();
  drafts.set(chat, draft);
  syncDraft(); closePopup(); layout();
  enqueue(item);
  input.focus();
}
function renderQueue() {
  const box = $("queue");
  box.replaceChildren();
  for (const item of queue) {
    const row = el(box, "div", "", "queue-row");
    el(row, "span", "Queued: " + (item.message?.content || "Retry"));
    if (!job && !auth) btn(row, "Run", () => {
      queue = queue.filter((q) => q !== item);
      startRequest(item);
    });
    btn(row, "Remove queued message", () => { queue = queue.filter((q) => q !== item); renderQueue(); layout(); }, "close", true);
  }
  box.hidden = !box.children.length;
}
function editMessage(index) {
  if (job?.chat === current) return error("Wait for this response before editing the chat.");
  const message = current.messages[index];
  parkDraft(draft, !!current.temporary, current);
  draft = { ticket: ++draftSerial, text: message.content, images: [...(message.images || [])], contexts: [...(message.contexts || [])], paste: !!message.paste, editIndex: index };
  drafts.set(current, draft);
  syncDraft(); input.focus();
}
function createBranch(source, index, label) {
  normalizeChat(source);
  const parentId = label !== "Edited message" && source.branchAt === index && source.parentId ? source.parentId : source.id;
  const chat = { id: id(), parentId, branchAt: index, branchLabel: label,
    title: source.title, updatedAt: Date.now(), messages: source.messages.slice(0, index),
    ...(source.temporary ? { temporary: true } : {}),
    ...(source.folder ? { folder: source.folder } : {}),
    ...(source.tags ? { tags: [...source.tags] } : {}),
    ...(source.preset ? { preset: source.preset } : {}),
    ...(source.provider ? { provider: source.provider, model: source.model || "", effort: source.effort || "", deep: !!source.deep } : {}) };
  drafts.set(source, draft.editIndex !== undefined ? emptyDraft() : { ...draft, ticket: ++draftSerial });
  current = chat;
  if (chat.temporary) sessionChats.unshift(chat);
  drafts.set(chat, draft);
  closeChatSearch();
  return chat;
}
function retryMessage(index, selection = null) {
  if (!current || job?.chat === current) return;
  const source = current;
  const userIndex = source.messages[index].role === "user" ? index : index - 1;
  if (userIndex < 0) return;
  const options = { ...requestOptions(), ...(selection || {}) };
  if (options.provider === "codex" && !signed) { openAccount(); return; }
  const chat = createBranch(source, userIndex + 1, selection ? "Different model" : "Regenerated");
  draft = emptyDraft(); drafts.set(chat, draft); syncDraft();
  Object.assign(chat, { provider: options.provider, model: options.model || "", effort: options.effort || "", deep: !!options.deep });
  closePopup(); useWeb = false;
  enqueue({ chat, options });
  layout();
}
function regenerateMenu(index) {
  branchPicker = { index, provider: effectiveProvider(), models: [], loading: true };
  renderRegenerateMenu();
  post("models", { provider: branchPicker.provider });
}
function renderRegenerateMenu() {
  if (!branchPicker) return;
  const picker = branchPicker;
  const panel = popupShell("Regenerate with model", "regenerate");
  const list = el(panel, "div", "", "popover-list");
  el(list, "div", "Provider", "popover-label");
  for (const [provider, label] of providers) {
    const b = btn(list, label, () => {
      picker.provider = provider; picker.models = []; picker.loading = true; picker.error = "";
      renderRegenerateMenu(); post("models", { provider });
    });
    b.setAttribute("aria-pressed", String(provider === picker.provider));
  }
  el(list, "div", "Model", "popover-label");
  if (picker.loading) el(list, "p", "Loading models…", "empty-note");
  if (picker.error) el(list, "p", picker.error, "empty-note");
  const run = (model, effort = "") => {
    const selection = { provider: picker.provider, model, effort, deep: effort === "high" || effort === "xhigh",
      web: useWeb && picker.provider === "codex" };
    branchPicker = null; retryMessage(picker.index, selection);
  };
  btn(list, "Default model", () => run(""));
  for (const model of picker.models) btn(list, model.label || model.id, () => run(model.id, model.defaultEffort || ""), "model");
}
function compareResponses(index) {
  const source = current;
  const userIndex = index - 1;
  const root = source.branchAt === index && source.parentId ? source.parentId : source.id;
  const prompt = source.messages[userIndex]?.content;
  const candidates = allChats().filter((c) => c.id === root || (c.parentId === root && c.branchAt === index))
    .filter((c) => c.messages[userIndex]?.content === prompt && c.messages[index]?.role === "assistant");
  if (!candidates.includes(source)) candidates.unshift(source);
  const panel = popupShell("Compare responses", "compare");
  const columns = el(panel, "div", "", "compare-columns");
  for (const chat of candidates) {
    const column = el(columns, "section", "", "compare-column");
    const answer = chat.messages[index];
    el(column, "strong", answer.model || answer.provider || chat.branchLabel || "Original");
    column.append(markdown(answer.content, answer));
    if (chat !== source) btn(column, "Open branch", () => switchChat(chat), "branch");
  }
}
function saveSnippet(text, name = "Snippet") {
  if (current?.temporary) return error("Temporary chats cannot be saved as snippets.");
  const panel = popupShell("Save snippet", "snippet");
  const field = el(panel, "input", "", "popover-search");
  field.value = name; field.maxLength = 60; field.setAttribute("aria-label", "Snippet name");
  const preview = el(panel, "textarea", "", "context-preview"); preview.value = text; preview.readOnly = true;
  preview.setAttribute("aria-label", "Snippet text");
  btn(panel, "Save snippet", () => {
    if (!field.value.trim()) { field.focus(); return; }
    const snippets = [...(preferences.snippets || []), { name: field.value.trim(), text }];
    if (JSON.stringify({ ...preferences, snippets }).length > 480000) {
      const warning = panel.querySelector("[role=alert]") || el(panel, "p", "", "empty-note");
      warning.setAttribute("role", "alert"); warning.textContent = "Storage is full. Remove a saved snippet in settings."; return;
    }
    preferences.snippets = snippets;
    post("saveNote", {name:field.value.trim(),text,kind:"snippet"});
    savePrefs(); closePopup(); input.focus();
  }, "note", false, "primary");
  field.focus(); field.select();
}
function useSnippet() {
  showChoices("Insert snippet", (preferences.snippets || []).map((snippet) => ({
    label: snippet.name, icon: "note", run: () => {
      input.setRangeText(snippet.text, input.selectionStart, input.selectionEnd, "end");
      draft.text = input.value; closePopup(); resizeInput(); input.focus();
    }
  })), { search: true });
}
function presetMenu() {
  showChoices("Chat presets", [
    { label: "No preset", icon: "close", run: () => { setPreset(null); closePopup(); input.focus(); } },
    ...(preferences.presets || []).map((preset) => ({ label: preset.name, icon: "note", hint: preset.model || "", run: () => {
      setPreset(preset); closePopup(); input.focus();
    }})),
    { label: "Manage presets", icon: "settings", run: openSettings }
  ], {search:true});
}
function setPreset(preset) {
  const target = current || draft;
  if (preset) target.preset = { ...preset }; else delete target.preset;
  if (preset?.provider || preset?.model) setSelection(preset.provider || effectiveProvider(), preset.model || "");
  if (current && !current.temporary) saveChats();
  layout();
}
function copyFeedback(button, text) {
  post("copy", { text });
  const label = button.getAttribute("aria-label");
  button.replaceChildren(icon("check"));
  button.title = "Copied";
  clearTimeout(button.feedbackTimer);
  button.feedbackTimer = setTimeout(() => {
    button.replaceChildren(icon("copy"));
    button.title = label;
  }, 1400);
}
function answerActions(index, message) {
  const chat = current;
  const choices = [
    { label: "Regenerate with model", icon: "model", run: () => regenerateMenu(index) },
    { label: "Paste answer", icon: "paste", run: () => confirmPaste(message.content) }
  ];
  if (!chat.temporary) choices.push(
    { label: "Save note", icon: "note", run: () => post("saveNote", { name: chat.title, text: message.content, kind: "note" }) },
    { label: "Save snippet", icon: "code", run: () => saveSnippet(message.content, chat.title) }
  );
  showChoices("Answer actions", choices.map(choice => ({ ...choice, run: () => {
    closePopup();
    if (current === chat && chat.messages[index] === message) choice.run();
  }})));
}
main.addEventListener("click", (e) => {
  const link = e.target.closest("a");
  if (link) { e.preventDefault(); post("openLink", { url: link.getAttribute("href") }); return; }
  const b = e.target.closest("button[data-action]");
  if (!b || !current) return;
  const article = b.closest("article");
  const index = Number(article.dataset.index);
  const message = current.messages[index];
  if (!message) return;
  switch (b.dataset.action) {
    case "copy":
      copyFeedback(b, message.content); break;
    case "more":
      answerActions(index, message); break;
    case "edit":
      editMessage(index); break;
    case "retry":
      retryMessage(index); break;

    case "compare":
      compareResponses(index); break;
    case "code-save": {
      const block = b.closest(".code-block");
      saveSnippet(block.querySelector("pre").textContent, "Code snippet"); break;
    }
    case "collapse": {
      const block = b.closest(".code-block"), id = Number(block.dataset.index);
      const set = collapsed.get(message) || new Set();
      if (set.has(id)) set.delete(id); else set.add(id);
      collapsed.set(message, set); block.classList.toggle("folded", set.has(id));
      b.setAttribute("aria-expanded", String(!set.has(id)));
      const label = set.has(id) ? "Expand code" : "Collapse code";
      b.title = label; b.setAttribute("aria-label", label); break;
    }
    case "code-copy": {
      const block = b.closest(".code-block");
      copyFeedback(b, block.querySelector("pre").textContent); break;
    }
    case "wrap": {
      const block = b.closest(".code-block"), id = Number(block.dataset.index);
      const set = wraps.get(message) || new Set();
      if (set.has(id)) set.delete(id); else set.add(id);
      wraps.set(message, set);
      block.classList.toggle("wrap", set.has(id));
      b.setAttribute("aria-pressed", String(set.has(id))); break;
    }
  }
});
function closePopup() {
  if (!popup) return;
  branchPicker = null;
  popup = ""; popupItems = []; popupSearch = null;
  $("popover").hidden = true;
  $("popover").replaceChildren();
  layout();
}
function popupShell(title, kind) {
  popup = kind; popupItems = []; selected = 0; popupSearch = null;
  const panel = $("popover");
  panel.replaceChildren();
  panel.hidden = false;
  panel.scrollTop = 0;
  panel.classList.remove("choices");
  const head = el(panel, "div", "", "popover-head");
  el(head, "strong", title);
  btn(head, "Close " + title, closePopup, "close", true, "icon-button");
  layout();
  return panel;
}
function showChoices(title, items, options = {}) {
  const panel = popupShell(title, options.kind || "choices");
  panel.classList.add("choices");
  if (options.search) {
    popupSearch = el(panel, "input", "", "popover-search");
    popupSearch.placeholder = "Search actions";
    popupSearch.setAttribute("aria-label", "Search " + title);
    popupSearch.oninput = () => fillChoices(items, list, popupSearch.value);
  }
  const list = el(panel, "div", "", "popover-list");
  list.setAttribute("role", "listbox");
  fillChoices(items, list, options.filter || "");
  if (popupSearch) popupSearch.focus({ preventScroll: true });
  else if (options.kind === "inline") input.focus();
  else popupItems[0]?.focus();
}
function fillChoices(items, list, term) {
  list.replaceChildren();
  list.scrollTop = 0;
  popupItems = []; selected = 0;
  const query = (term || "").trim().toLowerCase();
  for (const item of items) {
    if (query && !(item.label + " " + (item.hint || "")).toLowerCase().includes(query)) continue;
    const b = btn(list, item.label, () => item.run(), item.icon || "");
    b.setAttribute("role", "option");
    if (item.hint) el(b, "small", item.hint);
    b.onfocus = () => {
      selected = popupItems.indexOf(b);
      markChoice();
    };
    popupItems.push(b);
  }
  if (!popupItems.length) el(list, "p", "No matching actions.", "empty-note");
  markChoice();
}
function markChoice() {
  popupItems.forEach((b, i) => b.setAttribute("aria-selected", String(i === selected)));
}
function inspectContext(context) {
  const panel = popupShell(context.name, "inspect");
  const field = el(panel, "textarea", "", "context-preview");
  field.value = context.text; field.readOnly = true; field.setAttribute("aria-label", "Context preview");
  btn(panel, "Close", closePopup);
}
function confirmPaste(text) {
  const panel = popupShell("Paste answer", "paste");
  const field = el(panel, "textarea", "", "context-preview");
  field.value = text; field.readOnly = true; field.setAttribute("aria-label", "Answer to paste");
  el(panel, "p", "This replaces the clipboard and pastes into the previous app.", "empty-note");
  btn(panel, "Confirm paste", () => { closePopup(); post("paste", { text }); }, "paste", false, "primary").focus();
  btn(panel, "Cancel", closePopup);
}
let voiceTimer;
function endVoice(keep) {
  clearTimeout(voiceTimer);
  $("voice").close();
  post("endVoice", {keep});
}
$("use-voice").onclick = () => endVoice(true);
$("discard-voice").onclick = () => endVoice(false);
$("voice").oncancel = (event) => { event.preventDefault(); endVoice(false); };
function requestContext(kind) {
  closePopup();
  error();
  post("context", { kind, ticket: draft.ticket });
}
const contextKinds = [
  ["selection", "Selected text"], ["clipboard", "Clipboard"], ["screenshot", "Screenshot"],
  ["window", "Active window"], ["file", "File"], ["folder", "Folder"], ["git", "Git changes"],
  ["hyprland", "Hyprland"], ["omarchy", "Omarchy"], ["logs", "System logs"],
  ["terminal", "Terminal"], ["dictation", "Dictation"]
];
let capabilities = null;
function contextItems() {
  return contextKinds.filter(([kind]) => !capabilities || capabilities.includes(kind)).map(([kind, label]) => ({
    label, hint: "@" + kind, icon: kind === "screenshot" ? "image" : "context", run: () => requestContext(kind)
  }));
}
function contextMenu() { showChoices("Add context", contextItems(), { search: true }); }
function runCommand(name) {
  closePopup();
  post("command", { name, ticket: draft.ticket });
}
function quickCommands() {
  return [
    { label: "New chat", icon: "plus", hint: "/new", run: fresh },
    { label: "Search history", icon: "history", hint: "/history", run: () => toggleHistory(true) },
    { label: "Add context", icon: "context", hint: "/context", run: contextMenu },
    { label: "Choose model", icon: "model", hint: "/model", run: modelMenu },
    { label: "Settings", icon: "settings", hint: "/settings", run: openSettings },
    { label: "Chat presets", icon: "note", hint: "/preset", run: presetMenu },
    { label: "Insert snippet", icon: "note", hint: "/snippet", run: useSnippet },
    { label: "Temporary chat", icon: "private", hint: "/temporary", run: () => {
      if (current) fresh();
      newTemporary = true; closePopup(); layout(); input.focus();
    }},
    { label: "Toggle web search", icon: "web", hint: "/web", run: () => {
      closePopup(); $("web").click();
    }}
  ];
}
function commandItems() {
  const commands = [...(preferences.builtins || []), ...(preferences.commands || [])];
  return commands.filter((c) => c.name).map((c) => ({
    label: c.name, icon: "command", hint: "/" + c.name.toLowerCase().replace(/\s+/g, "-"),
    run: () => runCommand(c.name)
  }));
}
function lastAnswer() {
  return current?.messages.findLast((m) => m.role === "assistant")?.content;
}
function inspectUsage() {
  const panel = popupShell("Estimated text usage", "usage");
  const messages = [...(current?.messages || []), {content: input.value, contexts: draft.contexts}];
  const length = messages.reduce((n, m) => n + (m.content || "").length +
    (m.contexts || []).reduce((count, c) => count + (c.text || "").length, 0), 0);
  const estimate = Math.ceil(length / 4).toLocaleString();
  el(panel, "p", "About " + estimate + " tokens in this conversation, including your draft and attached text.", "empty-note");
  el(panel, "p", "Based on four characters per token. Images, memory, instructions and provider overhead are excluded. Actual usage varies by model and language.", "empty-note");
  panel.querySelector("button").focus();
}
function reviewMemory() {
  const note = (input.value.trim() || current?.messages.findLast(m => m.role === "user")?.content || "").trim();
  if (!note) return error("Write a preference in the composer first.");
  const text = [...(preferences.memory || []), note].join("\n");
  if (text.length > 24000) return error("Shorten your note or free up space in Memory.");
  openSettings();
  $("memory-tab").click();
  $("memory-notes").value = text;
  $("memory-notes").focus();
}
function showSources() {
  const links = new Set([...main.querySelectorAll(".markdown a[href]")].map(a => a.href));
  showChoices("Links in this conversation", Array.from(links, url => ({
    label: url, icon: "web", run: () => post("openLink", {url})
  })), { search: true });
}
function actionItems() {
  return [
    ...(lastAnswer() ? [{label:"Paste last answer",icon:"paste",hint:"Ctrl+Shift+Enter",run:()=>confirmPaste(lastAnswer())}] : []),
    { label: "New chat", icon: "plus", hint: "Ctrl+N", run: fresh },
    { label: "Search history", icon: "history", hint: "Ctrl+H", run: () => toggleHistory(true) },
    { label: "Estimated text usage", icon: "model", run: inspectUsage },
    ...(main.querySelector(".markdown a[href]") ? [{label:"Conversation links", icon:"web", run:showSources}] : []),
    ...(!current?.temporary && !newTemporary && (input.value.trim() || current?.messages.length) ?
      [{label:"Review last prompt for memory", icon:"note", run:reviewMemory}] : []),
    ...(current ? [
      { label: "Find in conversation", icon: "search", hint: "Ctrl+F", run: openChatSearch },
      { label: "Export chat", icon: "download", run: () => exportChat(current) }
    ] : []),
    { label: "Chat presets", icon: "note", run: presetMenu },
    { label: "Insert snippet", icon: "note", run: useSnippet },
    { label: "Pulse Tools", icon: "command", run: () => { closePopup(); post("suite", { route: "home" }); } },
    { label: "AI tools", icon: "command", run: () => { closePopup(); post("suite", { route: "ai" }); } },
    { label: document.body.classList.contains("popped") ? "Dock chat" : "Pop out chat", icon: "panel", run: () => { closePopup(); post("popout"); } },
    { label: "Documents", icon: "note", run: () => { closePopup(); post("documents", {ticket:draft.ticket}); } },
    ...(lastAnswer() ? [{ label: "Speak answer", icon: "think", run: () => { closePopup(); post("speak", { text: lastAnswer() }); } }] : []),
    { label: "Add context", icon: "context", run: contextMenu },
    { label: "Attach images", icon: "attach", hint: "Ctrl+O", run: () => { closePopup(); $("picker").click(); } },
    { label: "Choose model", icon: "model", run: modelMenu },
    { label: "Temporary chat", icon: "private", run: () => {
      if (current) { fresh(); }
      newTemporary = true; closePopup(); layout(); input.focus();
    }},
    { label: "Settings", icon: "settings", run: openSettings },
    { label: "Account", icon: "user", run: openAccount },
    ...(parkedDrafts.length ? [{ label: "Restore previous draft", icon: "edit", run: () => {
      const previous = parkedDrafts.pop();
      fresh();
      if (previous.chat) { drafts.set(previous.chat, previous.draft); switchChat(previous.chat); }
      else { draft = previous.draft; newDraft = draft; newTemporary = previous.temporary; }
      syncDraft(); layout(); input.focus();
    }}] : []),
    ...commandItems()
  ];
}
function actionsMenu() { showChoices("Actions", actionItems(), { search: true }); }
function inlineSuggestions() {
  const before = input.value.slice(0, input.selectionStart);
  const match = before.match(/(?:^|\s)([@/])([^\s@/]*)$/);
  if (!match) { if (popup === "inline") closePopup(); return; }
  const term = match[2].toLowerCase();
  const items = match[1] === "@" ? contextItems() : [...quickCommands(), ...commandItems()];
  const filtered = items.filter((item) => item.label.toLowerCase().includes(term) || (item.hint || "").includes(term));
  if (!filtered.length) { if (popup === "inline") closePopup(); return; }
  const end = input.selectionStart, start = end - match[1].length - match[2].length;
  const wrapped = filtered.map((item) => ({ ...item, run: () => {
    input.setRangeText("", start, end, "end");
    draft.text = input.value;
    closePopup(); item.run();
  }}));
  showChoices(match[1] === "@" ? "Add context" : "Commands", wrapped, { kind: "inline" });
}
const modelCache = new Map();
function modelMenu() {
  const panel = popupShell("Model", "model");
  const list = el(panel, "div", "", "popover-list");
  const active = effectiveProvider();
  el(list, "div", "Provider", "popover-label");
  for (const [id, label] of providers) {
    const b = btn(list, label, () => {
      if (active === id) return;
      setSelection(id); useWeb = false;
      models = modelCache.get(id) || []; modelProvider = id; providerError = "";
      post("models", { provider: id }); modelMenu(); layout();
    });
    b.setAttribute("aria-pressed", String(active === id));
  }
  el(list, "div", "Available models", "popover-label");
  const available = modelCache.get(active) || (modelProvider === active ? models : []);
  if (providerError && modelProvider === active) el(list, "p", providerError, "empty-note");
  else if (!available.length) el(list, "p", "No models available.", "empty-note");
  const select = (model, effort = "") => {
    setSelection(active, model, effort); closePopup(); layout(); input.focus();
  };
  btn(list, "Default model", () => select("")).setAttribute("aria-pressed", String(!effectiveModel()));
  for (const model of available) {
    btn(list, model.label || model.id, () => select(model.id, model.defaultEffort || ""))
      .setAttribute("aria-pressed", String(effectiveModel() === model.id));
  }
  const chosen = available.find((m) => m.id === effectiveModel());
  if (chosen?.efforts?.length) {
    el(list, "div", "Reasoning effort", "popover-label");
    for (const effort of chosen.efforts) {
      btn(list, effort, () => select(effectiveModel(), effort))
        .setAttribute("aria-pressed", String(effectiveEffort() === effort));
    }
  }
  btn(list, "Refresh models", () => post("models", { provider: active }), "retry");
}
function openSettings() {
  closePopup();
  if (!window.PulseSettings?.open) return error("Settings could not be loaded.");
  settingsOpen = true; layout();
  window.PulseSettings.open(preferences, (next) => {
    preferences = { ...preferences, ...next };
    savePrefs(); layout();
  }, () => { settingsOpen = false; layout(); input.focus(); });
}
function openAccount() {
  const panel = popupShell("Account", "account");
  const list = el(panel, "div", "", "popover-list");
  if (auth) {
    el(list, "p", deviceCode ? "Enter this code at auth.openai.com/codex/device" : "Waiting for sign-in…", "empty-note");
    if (deviceCode) {
      el(list, "strong", deviceCode);
      btn(list, "Open device sign-in", () => post("openDevice"));
    }
    btn(list, "Cancel", () => post("cancel"));
  } else if (signed) {
    el(list, "p", "Signed in to ChatGPT.", "empty-note");
    btn(list, "Sign out", () => login("logout")).disabled = !!job;
  } else {
    el(list, "p", "Sign in to use ChatGPT.", "empty-note");
    btn(list, "Sign in with ChatGPT", () => login("login"));
    btn(list, "Use device code", () => login("device"));
  }
  btn(list, "Model settings", modelMenu, "model");
}
function login(action) { if (job) return error("Wait for the current response or stop it first."); auth = action; deviceCode = ""; openAccount(); post(action); }
$("history").onclick = () => toggleHistory();
$("hide-history").onclick = () => toggleHistory(false);
$("filter").oninput = renderHistory;
$("new").onclick = fresh;
$("actions").onclick = actionsMenu;
$("account").onclick = openAccount;
$("close").onclick = () => post("hide");
$("context").onclick = contextMenu;
$("model").onclick = () => {
  modelMenu();
  if (!modelCache.has(effectiveProvider())) post("models", { provider: effectiveProvider() });
};
$("deep").onclick = () => {
  const deep = !effectiveDeep();
  const chosen = (modelCache.get(effectiveProvider()) || models).find((m) => m.id === effectiveModel());
  const effort = deep && chosen?.efforts?.includes("high") ? "high" : "";
  setSelection(effectiveProvider(), effectiveModel(), effort);
  const target = current || draft; target.deep = deep;
  if (current && !current.temporary) saveChats();
  layout(); input.focus();
};
$("web").onclick = () => {
  if (effectiveProvider() !== "codex") return;
  useWeb = !useWeb; layout(); input.focus();
};
$("private").onclick = () => {
  if (current) return;
  newTemporary = !newTemporary; layout(); input.focus();
};
$("send").onclick = () => submit();
$("stop").onclick = () => post("cancel");
$("close-image").onclick = closeImage;
input.oninput = () => {
  draft.text = input.value;
  resizeInput();
  inlineSuggestions();
};
document.addEventListener("pointerdown", (e) => {
  if (popup && !$("popover").contains(e.target) && e.target !== input) closePopup();
}, true);
document.addEventListener("keydown", (e) => {
  if (settingsOpen || $("voice").open || document.querySelector("#pulse-settings")) return;
  if (!$("lightbox").hidden) {
    if (e.key === "Escape") { e.preventDefault(); e.stopPropagation(); closeImage(); }
    return;
  }
  if (!popup && e.ctrlKey && e.shiftKey && e.key === "Enter" && lastAnswer()) {
    e.preventDefault(); confirmPaste(lastAnswer()); return;
  }
  if (popup && e.key === "Escape") {
    e.preventDefault(); e.stopPropagation(); closePopup(); input.focus(); return;
  }
  if (popup && !popupItems.length && ["ArrowUp", "ArrowDown"].includes(e.key) &&
      !e.target.matches("input, textarea, select")) {
    const buttons = [...$("popover").querySelectorAll(".popover-list button:enabled")];
    if (buttons.length) {
      e.preventDefault();
      const i = buttons.indexOf(e.target);
      const next = e.key === "ArrowDown" ? i + 1 : (i < 0 ? -1 : i - 1);
      buttons[(next + buttons.length) % buttons.length].focus();
      return;
    }
  }
  if (popup && popupItems.length && (e.target === input || e.target === popupSearch || $("popover").contains(e.target))) {
    if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      e.preventDefault(); e.stopPropagation();
      selected = (selected + (e.key === "ArrowDown" ? 1 : -1) + popupItems.length) % popupItems.length;
      markChoice(); popupItems[selected].scrollIntoView({ block: "nearest" });
      if (e.target !== input && e.target !== popupSearch) popupItems[selected].focus();
      return;
    }
    if (e.key === "Enter" && (e.target === input || e.target === popupSearch)) {
      e.preventDefault(); e.stopPropagation(); popupItems[selected]?.click(); return;
    }
  }
  if (e.ctrlKey && e.altKey && !e.shiftKey && !e.metaKey) {
    const shortcut = "Ctrl+Alt+" + e.key.toUpperCase();
    const command = (preferences.commands || []).find((item) => item.shortcut?.toLowerCase() === shortcut.toLowerCase());
    if (command) { e.preventDefault(); runCommand(command.name); return; }
  }
  if (e.ctrlKey && !e.altKey && !e.shiftKey && e.key.toLowerCase() === "h") {
    e.preventDefault(); toggleHistory(); return;
  }
  if (e.ctrlKey && !e.altKey && e.key.toLowerCase() === "k") {
    e.preventDefault(); actionsMenu(); return;
  }
  if (e.ctrlKey && !e.altKey && e.key.toLowerCase() === "n") {
    e.preventDefault(); fresh(); return;
  }
  if (e.ctrlKey && !e.altKey && e.key.toLowerCase() === "o") {
    e.preventDefault(); $("picker").click(); return;
  }
  if (e.ctrlKey && e.shiftKey && e.key.toLowerCase() === "v") {
    e.preventDefault(); requestContext("selection"); return;
  }
  if (e.ctrlKey && !e.altKey && e.key.toLowerCase() === "f") {
    e.preventDefault(); if (current) openChatSearch(); else toggleHistory(true); return;
  }
  if (e.key === "Escape" && !$("chat-search").hidden) { e.preventDefault(); closeChatSearch(); input.focus(); return; }
  if (e.key === "Escape") { e.preventDefault(); post("hide"); return; }
  if (e.target === input && e.key === "Enter" && !e.shiftKey && !e.isComposing) {
    e.preventDefault(); submit();
  }
}, true);
function receive(data) {
  if (data.notice) { error(data.notice); setTimeout(() => { if ($("alert").textContent === data.notice) error(); }, 2500); }
  if ("popped" in data) document.body.classList.toggle("popped", !!data.popped);
  if (data.theme) {
    for (const [key, value] of Object.entries(data.theme)) document.documentElement.style.setProperty("--" + key, value);
  }
  if (data.preferences) {
    preferences = { ...preferences, ...data.preferences };
    useWeb = false;
    if (!providers.some(([id]) => id === preferences.provider)) preferences.provider = "codex";
  }
  if (data.chats) { chats = data.chats.filter((c) => !c.temporary).map(normalizeChat); input.focus(); }
  if (data.capabilities) capabilities = data.capabilities;
  if (data.resumeId !== undefined) {
    const key = String(data.resumeId);
    const chat = key.startsWith("old-index:") ? chats[Number(key.slice(10))] : chats.find((c) => c.id === key);
    if (chat) switchChat(chat); else error("That chat is no longer available.");
  }
  if (data.models) {
    const provider = data.provider || "codex";
    modelCache.set(provider, data.models);
    if (branchPicker && popup === "regenerate" && provider === branchPicker.provider) {
      branchPicker.models = data.models; branchPicker.error = data.providerError || ""; branchPicker.loading = false;
      renderRegenerateMenu();
    }
    if (provider === effectiveProvider()) {
      models = data.models; modelProvider = provider; providerError = data.providerError || "";
      if (popup === "model") modelMenu();
    }
  }
  if (data.saved) {
    const clear = (image) => { if (data.saved.includes(image.id)) delete image.data; };
    for (const chat of chats) for (const message of chat.messages) for (const image of message.images || []) clear(image);
    return;
  }
  if (data.preview) {
    if (previewId === data.preview.id && !$("lightbox").hidden) $("large-image").src = data.preview.data;
    return;
  }
  if (data.compose) {
    const composed = data.compose;
    if (composed.inline) {
      if (composed.ticket !== draft.ticket) return;
      draft.text = [composed.text, draft.text].filter(Boolean).join("\n");
    } else {
      if (current) parkDraft(draft, !!current.temporary, current);
      fresh();
      if (composed.ticket) draft.ticket = composed.ticket;
      draft.text = composed.text || "";
    }
    draft.paste = !!composed.paste;
    if (typeof composed.model === "string" && composed.model) {
      draft.model = composed.model;
      draft.deep = false; draft.effort = "";
    }
    if (composed.context) draft.contexts.push(composed.context);
    syncDraft(); layout(); input.focus();
    if (composed.contextKind) requestContext(composed.contextKind);
    if (composed.image) receive({contextImage:composed.image});
    return;
  }
  if (data.ticket !== undefined && data.ticket !== draft.ticket) {
    error("The draft changed. Add context again to use it here.");
    return;
  }
  if (data.voicePrompt) {
    const panel = popupShell("Dictation", "voice-prompt");
    el(panel, "p", "Start microphone capture using " + data.voicePrompt + "? Your speech provider’s processing and retention settings apply.", "empty-note");
    const ticket = draft.ticket;
    btn(panel, "Start recording", () => {
      closePopup();
      if (ticket === draft.ticket) post("recordVoice", {ticket});
    }, "context", false, "primary");
    btn(panel, "Cancel", closePopup);
    return;
  }
  if ("recording" in data) {
    clearTimeout(voiceTimer);
    if (data.recording) {
      $("voice").showModal();
      voiceTimer = setTimeout(() => endVoice(false), 120000);
    } else { $("voice").close(); input.focus(); }
    return;
  }
  if (data.contextError) { error(data.contextError); return; }
  if (data.context) {
    draft.contexts.push(data.context);
    renderAttachments(); layout(); input.focus(); return;
  }
  if (data.contextImage) {
    attach([{name:"Screenshot", type:"image/png", size:data.contextImage.length * 0.75, data:data.contextImage}]);
    return;
  }
  if (data.dictation) {
    input.setRangeText(data.dictation, input.selectionStart, input.selectionEnd, "end");
    draft.text = input.value; resizeInput(); input.focus(); return;
  }
  if (data.code) { deviceCode = data.code; openAccount(); return; }
  if ("signed" in data) {
    signed = data.signed; auth = ""; deviceCode = "";
    if (popup === "account") closePopup();
    error();
    if (effectiveProvider() !== "codex" && modelProvider !== effectiveProvider())
      post("models", { provider: effectiveProvider() });
    if (signed && !settingsOpen && !popup) input.focus();
  }
  if (data.focus && !popup && !settingsOpen) input.focus();
  if (data.stopped && auth) {
    auth = ""; deviceCode = ""; renderQueue(); openAccount(); return;
  }
  if (typeof data.delta === "string") stream(data.delta);
  if ("reply" in data || data.stopped || (data.error && job)) {
    finishRequest(data); return;
  }
  if (data.error) {
    auth = ""; deviceCode = "";
    error(data.error);
    if (popup === "account") openAccount();
  }
  if (data.pasteError) error(data.pasteError);
  if (data.storageError) error(data.storageError);
  layout(); renderHistory();
}
window.receive = receive;
syncDraft();
layout();
post("ready");
