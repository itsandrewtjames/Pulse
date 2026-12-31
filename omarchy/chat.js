"use strict";
const $ = (id) => document.getElementById(id);
const main = $("main"),
  input = $("input"),
  footer = document.querySelector("footer");
const paths = {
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
  window.webkit.messageHandlers.omakey.postMessage(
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
  input.value = "";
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
      ? "Signed in to ChatGPT for Omakey. Signing out keeps your local chats."
      : "Sign in to ask a question, rewrite text or explain code. Your chat history stays in Omakey on this device.",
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
        if (current !== item) input.value = "";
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
              if (current === item) current = null;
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
  el(article, "strong", ai ? "Omakey" : "You", "speaker");
  if (ai) {
    const body = el(article, "div", "", "markdown");
    body.innerHTML = DOMPurify.sanitize(marked.parse(m.content), {
      ALLOWED_TAGS:
        "p strong em del h1 h2 h3 h4 ul ol li pre code br hr blockquote table thead tbody tr th td".split(
          " ",
        ),
      ALLOWED_ATTR: [],
    });
  } else el(article, "div", m.content);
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
  const copy = button(
    actions,
    "Copy",
    () => {
      post("copy", { text: m.content });
      copy.textContent = "Copied";
    },
    "copy",
  );
  if (!busy && signed && i === current.messages.length - 1) {
    button(actions, "Retry", () => ask(ai ? i - 1 : i), "retry");
    if (!ai)
      button(
        actions,
        "Edit",
        () => {
          input.value = m.content;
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
      ? "Omakey"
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
  if (busy || !signed) return;
  if (index === undefined) {
    const text = input.value.trim();
    if (!text) return;
    current ??= { title: text.split("\n")[0].slice(0, 80), messages: [] };
    if (current.messages.at(-1)?.role === "user") current.messages.pop();
    current.messages.push({ role: "user", content: text });
    input.value = "";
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
  post("ask", { messages: context.slice(-41), deep });
}
function receive(data) {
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
