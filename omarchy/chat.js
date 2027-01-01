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
  copy: "M8 8h12v13H8zM4 16V4h12", retry: "M4 4v6h6M4 10a8 8 0 1 1 1 7",
  edit: "M4 16 17 3l4 4L8 20l-5 1zM14 6l4 4", trash: "M3 6h18M6 6l1 15h10l1-15M9 6V3h6v3",
  pin: "M8 3h8l-1 7 4 4H5l4-4zM12 14v7", paste: "M8 5H5v16h14V5h-3M8 3h8v4H8z",
  code: "M8 6l-6 6 6 6M16 6l6 6-6 6M14 3l-4 18",
  wrap: "M3 5h18M3 10h14a4 4 0 0 1 0 8h-5M15 15l-3 3 3 3M3 15h5",
  settings: "M4 6h16M4 12h16M4 18h16M8 4v4M16 10v4M10 16v4",
  image: "M3 4h18v16H3zM7 15l4-5 4 5 2-3 4 5M8 8h1",
  pulse: "M3 12h5l3-7 5 14 3-7h2"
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
const MAX_IMAGES = 4;
let chats = [], current = null, signed = false, auth = "", deviceCode = "";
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
function saveChats() { post("save", { chats }); }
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
  post("resize", { mode: next });
}
function effectiveModel() { return draft.model || current?.model || preferences.model; }
function effectiveDeep() { return draft.model ? !!draft.deep : current?.model ? !!current.deep : !!preferences.deep; }
function effectiveEffort() { return draft.model ? (draft.effort || "") : current?.model ? (current.effort || "") : preferences.effort; }
function clearModelOverride() {
  delete draft.model; delete draft.deep; delete draft.effort;
  if (current) { delete current.model; delete current.deep; delete current.effort; }
}
function layout() {
  const history = !!preferences.historyOpen;
  $("sidebar").hidden = !history;
  $("history").setAttribute("aria-pressed", String(history));
  const expanded = current || popup || queue.length || draft.editIndex !== undefined;
  const attached = draft.images.length || draft.contexts.length || !$("alert").hidden;
  setMode(settingsOpen || history ? "wide" : expanded ? "chat" : attached ? "draft" : "compact");
  $("chat-title").textContent = current ? (current.temporary ? "Temporary chat" : current.title) : newTemporary ? "Temporary chat" : "Quick Chat";
  $("private").setAttribute("aria-pressed", String(current ? !!current.temporary : newTemporary));
  $("private").disabled = !!current;
  $("private").title = current?.temporary || newTemporary ? "Temporary chat enabled" : "Temporary chat";
  $("deep").setAttribute("aria-pressed", String(effectiveDeep()));
  $("web").setAttribute("aria-pressed", String(useWeb && preferences.provider === "codex"));
  $("web").disabled = preferences.provider !== "codex";
  const model = models.find((item) => item.id === effectiveModel());
  $("model").replaceChildren(icon("model"), document.createTextNode(model?.label || effectiveModel() || "Default"));
  $("model").title = "Choose model";
  $("stop").hidden = !job;
  $("send").replaceChildren(icon("send"), document.createTextNode(job ? "Queue" : "Send"));
  $("send").title = job ? "Queue message (Enter)" : "Send (Enter)";
}
function switchChat(chat) {
  if (current?.temporary) parkDraft(draft, true, current);
  if (current) drafts.set(current, draft);
  else newDraft = draft;
  current = chat;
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
  current = { title: (text || draft.images[0]?.name || "New chat").split("\n")[0].slice(0, 80), messages: [], ...(newTemporary ? { temporary: true } : {}), ...(draft.model ? { model: draft.model, effort: draft.effort || "", deep: !!draft.deep } : {}) };
  drafts.set(current, draft);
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
function renderHistory() {
  const list = $("history-list");
  list.replaceChildren();
  if (!preferences.historyOpen) return;
  const term = $("filter").value.trim().toLowerCase();
  const items = chats.filter((c) => !term || [c.title, ...c.messages.map((m) => m.content || "")].some((s) => s.toLowerCase().includes(term)));
  items.sort((a, b) => Number(!!b.pin) - Number(!!a.pin));
  let section = "";
  for (const chat of items) {
    const next = chat.pin ? "Pinned" : "Recent";
    if (next !== section) { el(list, "div", next, "history-section"); section = next; }
    const row = el(list, "div", "", "row" + (current === chat ? " active" : ""));
    const open = btn(row, chat.title, () => switchChat(chat), "", false, "open-chat");
    open.replaceChildren();
    el(open, "span", chat.title);
    btn(row, chat.pin ? "Unpin chat" : "Pin chat", () => {
      chat.pin = !chat.pin; saveChats(); renderHistory();
    }, "pin", true, "icon-button").setAttribute("aria-pressed", String(!!chat.pin));
    btn(row, "Chat options", () => historyOptions(row, chat), "edit", true, "icon-button");
  }
  if (!items.length) el(list, "p", term ? "No matching chats." : "No saved chats yet.", "history-empty");
}
function historyOptions(row, chat) {
  row.replaceChildren();
  btn(row, "Rename", () => {
    row.replaceChildren();
    const field = el(row, "input");
    field.value = chat.title; field.maxLength = 100;
    field.setAttribute("aria-label", "Chat title");
    const submit = () => { chat.title = field.value.trim() || chat.title; saveChats(); renderHistory(); layout(); };
    field.onkeydown = (e) => { if (e.key === "Enter") submit(); if (e.key === "Escape") { e.stopPropagation(); renderHistory(); } };
    btn(row, "Save", submit);
    btn(row, "Cancel", renderHistory);
    field.focus(); field.select();
  }, "edit");
  btn(row, "Delete", () => {
    row.replaceChildren();
    el(row, "span", "Delete chat?");
    btn(row, "Delete", () => {
      if (job?.chat === chat) { error("Stop this response before deleting the chat."); renderHistory(); return; }
      queue = queue.filter((q) => q.chat !== chat);
      chats = chats.filter((c) => c !== chat);
      parkedDrafts = parkedDrafts.filter((entry) => entry.chat !== chat);
      renderQueue();
      if (current === chat) fresh();
      saveChats(); renderHistory();
    }, "trash");
    btn(row, "Cancel", renderHistory);
  }, "trash");
}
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
const wraps = new WeakMap();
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
  const wrapped = wraps.get(message) || new Set();
  root.querySelectorAll("pre").forEach((pre, index) => {
    const code = pre.querySelector("code");
    const language = code?.className.match(/(?:^|\s)language-([\w+-]+)/)?.[1] || "Code";
    if (code) highlight(code);
    const box = el(null, "div", "", "code-block" + (wrapped.has(index) ? " wrap" : ""));
    box.dataset.index = String(index);
    pre.replaceWith(box);
    const head = el(box, "div", "", "code-head");
    el(head, "span", language);
    const controls = el(head, "div");
    for (const [label, action, symbol] of [["Wrap", "wrap", "wrap"], ["Copy code", "code-copy", "copy"]]) {
      const b = btn(controls, label, null, symbol);
      b.dataset.action = action;
      if (action === "wrap") b.setAttribute("aria-pressed", String(wrapped.has(index)));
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
    if (message.content) el(article, "div", message.content, "user-text");
  }
  if (!streaming) {
    const actions = el(article, "div", "", "message-actions");
    const add = (label, action, symbol) => {
      const b = btn(actions, label, null, symbol); b.dataset.action = action; return b;
    };
    if (message.content) add("Copy", "copy", "copy");
    if (message.role === "assistant") {
      if (message.content) add("Paste answer", "paste", "paste");
      add("Retry", "retry", "retry");
    } else add("Edit", "edit", "edit");
    if (message.role === "user" && index === current?.messages.length - 1) add("Retry", "retry", "retry");
  }
  return article;
}
function renderConversation() {
  main.replaceChildren();
  if (!current) return;
  current.messages.forEach((message, i) => addMessage(message, i));
  if (job?.chat === current) {
    job.article = addMessage(job.message, current.messages.length, true);
    if (!job.message.content) {
      const status = el(job.article, "p", "Thinking…", "empty-note");
      status.setAttribute("role", "status");
    }
  }
  scrollBottom();
}
function updateStream() {
  if (!job || current !== job.chat || !job.article) return;
  const follow = isAtBottom();
  job.article.querySelector('[role="status"]')?.remove();
  updateMarkdown(job.article.querySelector(".markdown"), job.message);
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
  return { provider: preferences.provider, model: effectiveModel(), effort: effectiveEffort(), deep: effectiveDeep(), web: useWeb && preferences.provider === "codex" };
}
function startRequest(item) {
  const { chat, message, index, options } = item;
  if (index !== undefined) chat.messages = chat.messages.slice(0, index);
  if (message) chat.messages.push(message);
  if (!chat.temporary) {
    chats = [chat, ...chats.filter((c) => c !== chat)];
    saveChats();
  }
  job = { chat, message: { role: "assistant", content: "" }, options };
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
  if (preferences.provider === "codex" && !signed) { openAccount(); return; }
  if (!confirmed && draft.editIndex !== undefined && draft.editIndex < current.messages.length - 1) {
    showChoices("Save edited message", [
      { label: "Replace later turns", icon: "edit", run: () => { closePopup(); submit(true); } },
      { label: "Cancel", icon: "close", run: closePopup }
    ]);
    return;
  }
  const chat = ensureChat(text);
  const message = { role: "user", content: text, ...(draft.images.length ? { images: [...draft.images] } : {}), ...(draft.contexts.length ? { contexts: [...draft.contexts] } : {}), ...(draft.paste ? { paste: true } : {}) };
  const index = draft.editIndex;
  const item = { chat, message, options: requestOptions(), ...(index === undefined ? {} : { index }) };
  if (index !== undefined && job?.chat === chat) { error("Wait for this response before editing the chat."); return; }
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
function retryMessage(index) {
  if (!current || job?.chat === current) return;
  const userIndex = current.messages[index].role === "user" ? index : index - 1;
  if (userIndex < 0) return;
  const run = () => { closePopup(); enqueue({ chat: current, index: userIndex + 1, options: requestOptions() }); useWeb = false; layout(); };
  if (userIndex + 1 < current.messages.length - 1) {
    showChoices("Retry response", [{ label: "Replace later turns", icon: "retry", run }, { label: "Cancel", icon: "close", run: closePopup }]);
  } else run();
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
      post("copy", { text: message.content }); b.lastChild.textContent = "Copied"; break;
    case "paste":
      confirmPaste(message.content); break;
    case "edit":
      editMessage(index); break;
    case "retry":
      retryMessage(index); break;
    case "code-copy": {
      const block = b.closest(".code-block");
      post("copy", { text: block.querySelector("pre").textContent }); b.lastChild.textContent = "Copied"; break;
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
  const head = el(panel, "div", "", "popover-head");
  el(head, "strong", title);
  btn(head, "Close " + title, closePopup, "close", true, "icon-button");
  layout();
  return panel;
}
function showChoices(title, items, options = {}) {
  const panel = popupShell(title, options.kind || "choices");
  if (options.search) {
    popupSearch = el(panel, "input", "", "popover-search");
    popupSearch.placeholder = "Search actions";
    popupSearch.setAttribute("aria-label", "Search " + title);
    popupSearch.oninput = () => fillChoices(items, list, popupSearch.value);
  }
  const list = el(panel, "div", "", "popover-list");
  list.setAttribute("role", "listbox");
  fillChoices(items, list, options.filter || "");
  if (popupSearch) popupSearch.focus();
  else if (options.kind === "inline") input.focus();
  else popupItems[0]?.focus();
}
function fillChoices(items, list, term) {
  list.replaceChildren();
  popupItems = []; selected = 0;
  const query = (term || "").trim().toLowerCase();
  for (const item of items) {
    if (query && !(item.label + " " + (item.hint || "")).toLowerCase().includes(query)) continue;
    const b = btn(list, item.label, () => item.run(), item.icon || "");
    b.setAttribute("role", "option");
    if (item.hint) el(b, "small", item.hint);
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
function actionItems() {
  return [
    ...(lastAnswer() ? [{label:"Paste last answer",icon:"paste",hint:"Ctrl+Shift+Enter",run:()=>confirmPaste(lastAnswer())}] : []),
    { label: "New chat", icon: "plus", hint: "Ctrl+N", run: fresh },
    { label: "Search history", icon: "history", run: () => toggleHistory(true) },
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
function modelMenu() {
  const panel = popupShell("Model", "model");
  const list = el(panel, "div", "", "popover-list");
  el(list, "div", "Provider", "popover-label");
  for (const [id, label] of [["codex", "ChatGPT"], ["ollama", "Ollama"], ["lmstudio", "LM Studio"]]) {
    const b = btn(list, label, () => {
      if (preferences.provider === id) return;
      preferences.provider = id; preferences.model = ""; preferences.effort = ""; clearModelOverride();
      if (id !== "codex") useWeb = false;
      models = []; modelProvider = id; providerError = "";
      savePrefs(); post("models", { provider: id }); modelMenu();
    });
    b.setAttribute("aria-pressed", String(preferences.provider === id));
  }
  el(list, "div", "Available models", "popover-label");
  if (providerError) el(list, "p", providerError, "empty-note");
  else if (!models.length) el(list, "p", "No models available.", "empty-note");
  const useDefault = btn(list, "Default model", () => {
    preferences.model = ""; preferences.effort = ""; clearModelOverride(); savePrefs(); closePopup(); input.focus();
  });
  useDefault.setAttribute("aria-pressed", String(!effectiveModel()));
  for (const model of models) {
    const b = btn(list, model.label || model.id, () => {
      preferences.model = model.id; preferences.effort = model.defaultEffort || ""; clearModelOverride();
      savePrefs(); closePopup(); layout(); input.focus();
    });
    b.setAttribute("aria-pressed", String(effectiveModel() === model.id));
  }
  const chosen = models.find((m) => m.id === effectiveModel());
  if (chosen?.efforts?.length) {
    el(list, "div", "Reasoning effort", "popover-label");
    for (const effort of chosen.efforts) {
      const b = btn(list, effort, () => {
        if (draft.model) { draft.effort = effort; draft.deep = effort === "high" || effort === "xhigh"; }
        else if (current?.model) { current.effort = effort; current.deep = effort === "high" || effort === "xhigh"; if (!current.temporary) saveChats(); }
        else { preferences.effort = effort; preferences.deep = effort === "high" || effort === "xhigh"; }
        savePrefs(); closePopup(); layout(); input.focus();
      });
      b.setAttribute("aria-pressed", String(effectiveEffort() === effort));
    }
  }
  btn(list, "Refresh models", () => post("models", { provider: preferences.provider }), "retry");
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
$("model").onclick = modelMenu;
$("deep").onclick = () => {
  const deep = !effectiveDeep();
  const chosen = models.find((m) => m.id === effectiveModel());
  const effort = deep && chosen?.efforts?.includes("high") ? "high" : "";
  if (draft.model) { draft.deep = deep; draft.effort = effort; }
  else if (current?.model) { current.deep = deep; current.effort = effort; if (!current.temporary) saveChats(); }
  else { preferences.deep = deep; preferences.effort = effort; savePrefs(); }
  layout(); input.focus();
};
$("web").onclick = () => {
  if (preferences.provider !== "codex") return;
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
  if (popup && popupItems.length && (e.target === input || e.target === popupSearch || $("popover").contains(e.target))) {
    if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      e.preventDefault(); e.stopPropagation();
      selected = (selected + (e.key === "ArrowDown" ? 1 : -1) + popupItems.length) % popupItems.length;
      markChoice(); popupItems[selected].scrollIntoView({ block: "nearest" }); return;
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
  if (e.key === "Escape") { e.preventDefault(); post("hide"); return; }
  if (e.target === input && e.key === "Enter" && !e.shiftKey && !e.isComposing) {
    e.preventDefault(); submit();
  }
}, true);
function receive(data) {
  if (data.theme) {
    for (const [key, value] of Object.entries(data.theme)) document.documentElement.style.setProperty("--" + key, value);
  }
  if (data.preferences) {
    preferences = { ...preferences, ...data.preferences };
    useWeb = false;
    if (!["codex", "ollama", "lmstudio"].includes(preferences.provider)) preferences.provider = "codex";
  }
  if (data.chats) { chats = data.chats; input.focus(); }
  if (data.capabilities) capabilities = data.capabilities;
  if (data.models) {
    const provider = data.provider || "codex";
    if (provider === preferences.provider) {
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
    if (preferences.provider !== "codex" && modelProvider !== preferences.provider)
      post("models", { provider: preferences.provider });
    if (signed && !settingsOpen && !popup) input.focus();
  }
  if (data.focus) input.focus();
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
