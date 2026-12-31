"use strict";
const $ = (id) => document.getElementById(id);
const main = $("main"),
  input = $("input"),
  footer = document.querySelector("footer");
const paths = {
  attach:
    "M20.5 11.5 12 20a6 6 0 0 1-8.5-8.5L13 2a4 4 0 0 1 5.7 5.7l-9.5 9.5a2 2 0 0 1-2.8-2.8L15 5.8",
  history: "M3 4v6h6 M3 10a9 9 0 1 1 2 8 M12 7v5l3 2",
  plus: "M5 12h14M12 5v14",
  close: "M6 6l12 12M6 18L18 6",
  user: "M16 8a4 4 0 1 1-8 0 4 4 0 1 1 8 0M4 21v-2a8 5 0 0 1 16 0v2",
  think: "M9 18h6M10 21h4M9 15c0-3-4-3-4-7a7 6 0 0 1 14 0c0 4-4 4-4 7",
  private: "M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3M12 14v3",
  send: "M12 20V4M5 11l7-7 7 7",
  stop: "M5 5h14v14H5z",
  logo: "M3 4h18v13h-9l-5 4v-4H3zM7 8l3 3-3 3M13 14h4",
  copy: "M8 8h12v13H8zM4 16V4h12",
  retry: "M4 4v6h6M4 10a8 8 0 1 1 1 7",
  edit: "M4 16L17 3l4 4L8 20l-5 1zM14 6l4 4",
  trash: "M3 6h18M6 6l1 15h10l1-15M9 6V3h6v3M10 10v7M14 10v7",
  pin: "M8 3h8l-1 7 4 4H5l4-4zM12 14v7",
  summary: "M4 5h16M4 10h16M4 15h11M4 20h7",
  code: "M8 6l-6 6 6 6 M16 6l6 6-6 6 M14 3l-4 18",
};
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 24 24");
  svg.setAttribute("aria-hidden", "true");
  const path = document.createElementNS(svg.namespaceURI, "path");
  path.setAttribute("d", paths[name]);
  svg.append(path);
  return svg;
}
document
  .querySelectorAll("[data-icon]")
  .forEach((b) => b.prepend(icon(b.dataset.icon)));
function el(parent, tag, text = "", cls = "") {
  const node = document.createElement(tag);
  node.textContent = text;
  node.className = cls;
  parent.append(node);
  return node;
}
function button(parent, label, fn, symbol = "", cls = "", only = false) {
  const b = el(parent, "button", only ? "" : label, cls);
  b.title = label;
  b.setAttribute("aria-label", label);
  if (symbol) b.prepend(icon(symbol));
  b.onclick = fn;
  return b;
}
const post = (action, data = {}) =>
  window.webkit.messageHandlers.pulse.postMessage(
    JSON.stringify({ action, ...data }),
  );
let chats = [],
  current = null,
  signed = false,
  busy = "",
  view = "chat",
  deep = false,
  temporary = false,
  code = "";
const maxImages = 4;
let pending = [];
let reading = false;

function images(parent, list, editable = false) {
  parent.replaceChildren();
  for (const image of list) {
    const tile = el(parent, "div", "", "thumb");
    const photo = el(tile, "img");
    photo.alt = image.name;
    photo.title = image.name;
    photo.src = image.thumb;
    if (editable)
      button(
        tile,
        "Remove " + image.name,
        () => {
          pending = pending.filter((item) => item !== image);
          error();
          previews();
          input.focus();
        },
        "close",
        "remove",
        true,
      );
  }
}

function previews() {
  images($("previews"), pending, true);
  input.placeholder = pending.length
    ? "Ask about the image" + (pending.length > 1 ? "s…" : "…")
    : "Ask anything…";
  $("attach").disabled = reading || pending.length >= maxImages;
  $("send").disabled = reading && !busy;
}

function clearDraft() {
  input.value = "";
  pending = [];
  previews();
}

async function prepareImage(file) {
  if (!["image/png", "image/jpeg", "image/webp"].includes(file.type))
    throw Error("Choose a PNG, JPEG or WebP image.");
  if (file.size > 20 * 1024 * 1024) throw Error("Choose an image under 20 MB.");
  const photo = new Image();
  const url = URL.createObjectURL(file);
  try {
    photo.src = url;
    await photo.decode();
    if (photo.naturalWidth * photo.naturalHeight > 48000000)
      throw Error("Choose an image under 48 megapixels.");
    // Redraw to strip metadata, apply orientation and bound request dimensions.
    const canvas = document.createElement("canvas");
    function scaled(limit) {
      const scale = Math.min(
        1,
        limit / Math.max(photo.naturalWidth, photo.naturalHeight),
      );
      canvas.width = Math.max(1, Math.round(photo.naturalWidth * scale));
      canvas.height = Math.max(1, Math.round(photo.naturalHeight * scale));
      canvas
        .getContext("2d")
        .drawImage(photo, 0, 0, canvas.width, canvas.height);
      return canvas.toDataURL("image/png");
    }
    const data = scaled(2400);
    const thumb = scaled(180);
    if (!data.startsWith("data:image/png;") || data.length > 24 * 1024 * 1024)
      throw Error("Image is too large. Try a smaller one.");
    const id = Array.from(crypto.getRandomValues(new Uint8Array(16)), (b) =>
      b.toString(16).padStart(2, "0"),
    ).join("");
    return { id, name: file.name || "Clipboard image", thumb, data };
  } finally {
    URL.revokeObjectURL(url);
  }
}

async function attach(files) {
  if (footer.hidden || !files.length || reading) return;
  if (files.length + pending.length > maxImages)
    return error("Attach up to four images per message.");
  const draft = pending;
  reading = true;
  previews();
  error();
  try {
    for (const file of files) draft.push(await prepareImage(file));
  } catch (e) {
    if (draft === pending)
      error(
        e instanceof DOMException
          ? "Couldn’t read that image. Try another file."
          : e.message,
      );
  } finally {
    reading = false;
    previews();
    if (!footer.hidden) input.focus();
  }
}

$("attach").onclick = () => $("picker").click();
$("picker").onchange = (e) => {
  const files = Array.from(e.target.files);
  e.target.value = "";
  attach(files);
};
document.addEventListener("paste", (e) => {
  if (!footer.hidden && e.clipboardData?.files.length) {
    e.preventDefault();
    attach(Array.from(e.clipboardData.files));
  }
});
document.addEventListener("dragover", (e) => {
  if (!footer.hidden && Array.from(e.dataTransfer.types).includes("Files")) {
    e.preventDefault();
    footer.classList.add("dropping");
  }
});
document.addEventListener("dragleave", (e) => {
  if (!e.relatedTarget) footer.classList.remove("dropping");
});
document.addEventListener("drop", (e) => {
  e.preventDefault();
  footer.classList.remove("dropping");
  attach(Array.from(e.dataTransfer.files));
});

function save() {
  post("save", { chats });
}
function error(text = "") {
  $("alert").hidden = !text;
  $("alert").textContent = text;
}
function fresh() {
  if (busy) return;
  current = null;
  temporary = false;
  clearDraft();
  view = "chat";
  error();
  render();
}
function login(action) {
  busy = action;
  code = "";
  error();
  render();
  post(action);
}
function account() {
  const box = el(main, "section", "", "center");
  box.append(icon("logo"));
  box.firstChild.classList.add("logo");
  el(box, "h1", signed ? "ChatGPT account" : "Quick chat");
  el(
    box,
    "p",
    signed
      ? "Signed in to ChatGPT for Pulse. Signing out keeps your local chats."
      : "Sign in to ask a question, rewrite text or explain code. Your chat history stays in Pulse on this device.",
  );
  if (busy) {
    el(
      box,
      "p",
      code
        ? "Enter this code at auth.openai.com/codex/device"
        : busy === "login"
          ? "Finish signing in in your browser…"
          : "Waiting for ChatGPT…",
    );
    if (code) {
      el(box, "h2", code);
      button(
        box,
        "Open device sign-in",
        () => post("openDevice"),
        "",
        "primary",
      );
    }
    button(box, "Cancel", () => post("cancel"));
  } else {
    const choices = el(box, "div", "", "choices");
    if (signed)
      button(choices, "Sign out", () => login("logout"), "", "secondary");
    else {
      button(
        choices,
        "Sign in with ChatGPT",
        () => login("login"),
        "",
        "primary",
      );
      button(
        choices,
        "Use device code",
        () => login("device"),
        "",
        "secondary",
      );
    }
    if (signed || current)
      button(choices, "Back to chat", () => {
        view = "chat";
        render();
      });
    button(choices, "Quit", () => post("quit"));
  }
}
function historyView() {
  const filter = el(main, "input");
  filter.id = "filter";
  filter.placeholder = "Search titles and messages…";
  filter.setAttribute("aria-label", "Search chats");
  const list = el(main, "div");
  filter.oninput = () => {
    list.replaceChildren();
    const term = filter.value.trim().toLowerCase();
    for (const item of [...chats].sort(
      (a, b) => Number(!!b.pin) - Number(!!a.pin),
    )) {
      if (
        term &&
        ![item.title, ...item.messages.map((m) => m.content)].some((t) =>
          t.toLowerCase().includes(term),
        )
      )
        continue;
      const row = el(list, "div", "", "row");
      const open = button(row, item.title, () => {
        if (current !== item) clearDraft();
        current = item;
        temporary = false;
        view = "chat";
        render();
      });
      open.textContent = "";
      el(open, "span", item.title, "cut");
      const pin = button(
        row,
        item.pin ? "Unpin" : "Pin",
        () => {
          item.pin = !item.pin;
          save();
          filter.oninput();
        },
        "pin",
        "",
        true,
      );
      pin.setAttribute("aria-pressed", !!item.pin);
      button(
        row,
        "Rename",
        () => {
          row.replaceChildren();
          const field = el(row, "input", "", "rename");
          field.value = item.title;
          field.maxLength = 100;
          const submit = () => {
            item.title = field.value.trim() || item.title;
            save();
            filter.oninput();
          };
          field.onkeydown = (e) => {
            if (e.key === "Enter") submit();
          };
          button(row, "Save", submit);
          button(row, "Cancel", filter.oninput);
          field.select();
        },
        "edit",
        "",
        true,
      );
      button(
        row,
        "Delete",
        () => {
          row.replaceChildren();
          el(row, "span", "Delete " + item.title + "?", "cut");
          button(
            row,
            "Delete",
            () => {
              chats = chats.filter((c) => c !== item);
              if (current === item) {
                current = null;
                clearDraft();
              }
              save();
              filter.oninput();
            },
            "",
            "secondary",
          );
          button(row, "Cancel", filter.oninput);
        },
        "trash",
        "",
        true,
      );
    }
    if (!list.children.length)
      el(list, "p", term ? "No matching chats." : "No saved chats yet.");
  };
  filter.oninput();
  filter.focus();
}
function message(m, i) {
  const article = el(main, "article");
  const ai = m.role === "assistant";
  el(article, "strong", ai ? "Pulse" : "You", "speaker");
  if (ai) {
    const body = el(article, "div", "", "markdown");
    body.innerHTML = DOMPurify.sanitize(marked.parse(m.content), {
      ALLOWED_TAGS:
        "p strong em del h1 h2 h3 h4 ul ol li pre code br hr blockquote table thead tbody tr th td".split(
          " ",
        ),
      ALLOWED_ATTR: [],
    });
  } else {
    if (m.images?.length) images(el(article, "div", "", "images"), m.images);
    if (m.content) el(article, "div", m.content);
  }
  for (const block of article.querySelectorAll("pre")) {
    const copyCode = button(
      article,
      "Copy code",
      () => {
        post("copy", { text: block.textContent });
        copyCode.textContent = "Copied";
      },
      "copy",
    );
    block.after(copyCode);
  }
  const actions = el(article, "div", "", "actions");
  if (m.content) {
    const copy = button(
      actions,
      "Copy",
      () => {
        post("copy", { text: m.content });
        copy.textContent = "Copied";
      },
      "copy",
    );
  }
  if (!busy && signed && i === current.messages.length - 1) {
    button(actions, "Retry", () => ask(ai ? i - 1 : i), "retry");
    if (!ai)
      button(
        actions,
        "Edit",
        () => {
          input.value = m.content;
          pending = [...(m.images || [])];
          previews();
          input.focus();
        },
        "edit",
      );
  }
}
function render() {
  main.replaceChildren();
  const auth = view === "account" || (!signed && !current && view === "chat");
  const history = view === "history";
  $("title").textContent = history
    ? "History"
    : auth
      ? "Pulse"
      : temporary
        ? "Temporary chat"
        : current?.title || "Quick chat";
  for (const key of ["new", "account", "history"]) $(key).disabled = !!busy;
  $("history").setAttribute("aria-pressed", history);
  $("account").setAttribute("aria-pressed", view === "account");
  footer.hidden = auth || history || !signed;
  if (history) return historyView();
  if (auth) return account();
  if (!current) {
    const box = el(main, "section", "", "center");
    el(
      box,
      "h1",
      temporary ? "This chat won’t be saved" : "What can I help with?",
    );
    for (const [label, symbol, prompt] of [
      [
        "Summarize text",
        "summary",
        "Summarize the main points of this text:\n\n",
      ],
      [
        "Rewrite for clarity",
        "edit",
        "Rewrite this for clarity, keeping my tone:\n\n",
      ],
      ["Explain code", "code", "Explain how this code works:\n\n"],
    ]) {
      button(
        box,
        label,
        () => {
          input.value = prompt;
          input.focus();
        },
        symbol,
        "action",
      );
    }
  } else current.messages.forEach(message);
  if (busy) el(main, "p", "Thinking…").setAttribute("role", "status");
  if (!signed)
    button(
      main,
      "Sign in to reply",
      () => {
        view = "account";
        render();
      },
      "",
      "secondary",
    );
  $("deep").setAttribute("aria-pressed", deep);
  $("private").setAttribute("aria-pressed", temporary);
  $("private").disabled = !!current;
  $("send").replaceChildren(
    icon(busy ? "stop" : "send"),
    busy ? "Stop" : "Send",
  );
  main.scrollTop = main.scrollHeight;
  if (!footer.hidden) input.focus();
}
function ask(index) {
  if (busy || reading || !signed) return;
  if (index === undefined) {
    const text = input.value.trim();
    if (!text && !pending.length) return;
    current ??= {
      title: (text || pending[0].name).split("\n")[0].slice(0, 80),
      messages: [],
    };
    if (current.messages.at(-1)?.role === "user") current.messages.pop();
    current.messages.push({
      role: "user",
      content: text,
      ...(pending.length ? { images: pending } : {}),
    });
    clearDraft();
  }
  const context =
    index === undefined
      ? current.messages
      : current.messages.slice(0, index + 1);
  if (!temporary) {
    chats = [current, ...chats.filter((c) => c !== current)];
    save();
  }
  busy = "ask";
  error();
  render();
  // Bound the bridge payload too, especially for a long temporary chat.
  const recent = context.slice(-41);
  const messages = recent.map(({ role, content }) => ({ role, content }));
  let room = maxImages;
  for (let i = recent.length - 1; i >= 0 && room; i--) {
    const list = recent[i].images;
    if (!list) continue;
    if (list.length > room) break;
    messages[i].images = list.map(({ id, data }) => ({ id, data }));
    room -= list.length;
  }
  if (!messages.at(-1).content)
    messages.at(-1).content = "Describe the attached images.";
  post("ask", { messages, deep });
}
function receive(data) {
  if (data.saved) {
    for (const chat of chats)
      for (const m of chat.messages)
        for (const image of m.images || [])
          if (data.saved.includes(image.id)) delete image.data;
    return;
  }
  if (data.theme)
    for (const [k, v] of Object.entries(data.theme))
      document.documentElement.style.setProperty("--" + k, v);
  if ("selection" in data) {
    if (!data.selection) {
      error("No selected text available. Copy and paste it instead.");
      return;
    }
    error();
    input.setRangeText(
      data.selection.slice(0, input.maxLength - input.value.length),
      "end",
    );
    input.focus();
    return;
  }
  if (data.focus) {
    (view === "history" ? $("filter") : input)?.focus();
    return;
  }
  if (data.chats) chats = data.chats;
  if (data.code) {
    code = data.code;
    render();
    return;
  }
  if ("signed" in data) {
    signed = data.signed;
    view = "chat";
    error();
  }
  if (data.storageError) {
    error(data.storageError);
    return;
  }
  if (data.reply) {
    if (current.messages.at(-1)?.role === "assistant") current.messages.pop();
    current.messages.push({ role: "assistant", content: data.reply });
    if (!temporary) save();
  }
  if (data.error) error(data.error);
  if (data.stopped || data.error || data.reply || "signed" in data) {
    busy = "";
    render();
  }
}
$("new").onclick = fresh;
$("history").onclick = () => {
  view = view === "history" ? "chat" : "history";
  render();
};
$("account").onclick = () => {
  view = view === "account" ? "chat" : "account";
  render();
};
$("close").onclick = () => post("hide");
$("deep").onclick = () => {
  deep = !deep;
  $("deep").setAttribute("aria-pressed", deep);
  input.focus();
};
$("private").onclick = () => {
  temporary = !temporary;
  render();
};
$("send").onclick = () => (busy ? post("cancel") : ask());
input.onkeydown = (e) => {
  if (e.key === "Enter" && !e.shiftKey && !e.isComposing) {
    e.preventDefault();
    ask();
  }
};
document.onkeydown = (e) => {
  if (e.ctrlKey && e.key.toLowerCase() === "o" && !footer.hidden) {
    e.preventDefault();
    $("attach").click();
    return;
  }
  if (
    e.ctrlKey &&
    e.shiftKey &&
    e.key.toLowerCase() === "v" &&
    !footer.hidden
  ) {
    e.preventDefault();
    post("selection");
    return;
  }
  if (e.key === "Escape") {
    if (view !== "chat" && !busy) {
      view = "chat";
      render();
    } else post("hide");
  }
  if (e.ctrlKey && ["k", "n"].includes(e.key)) {
    e.preventDefault();
    $(e.key === "n" ? "new" : "history").click();
  }
};
post("ready");
