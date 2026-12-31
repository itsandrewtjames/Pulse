"use strict";
const $ = (id) => document.getElementById(id);
const input = $("search"),
  list = $("results"),
  statusLine = $("status");
const post = (action, extra = {}) =>
  window.webkit.messageHandlers.pulse.postMessage(
    JSON.stringify({ action, ...extra }),
  );
const names = {
  return: "Enter",
  escape: "Esc",
  alt_r: "Right Alt",
  period: ".",
  comma: ",",
  grave: "`",
  minus: "-",
  equal: "=",
  slash: "/",
  bracketleft: "[",
  bracketright: "]",
  "mouse:272": "Left click",
  "mouse:273": "Right click",
  mouse_up: "Scroll up",
  mouse_down: "Scroll down",
  print: "Print Screen",
};
const pretty = (s) =>
  names[s.toLowerCase()] ||
  (s.startsWith("XF86")
    ? s.slice(4).replace(/([a-z])([A-Z])/g, "$1 $2")
    : s[0].toUpperCase() + s.slice(1).toLowerCase());
let rows = [],
  matches = [],
  active = 0,
  filter = "All",
  failure = "",
  timer;
function prepare(row) {
  const keys = [...row.mods, pretty(row.label)];
  const title = [
    row.title,
    row.submap && "(" + row.submap + ")",
    row.release ? "on release" : row.hold ? "on hold" : "",
  ]
    .filter(Boolean)
    .join(" ");
  const chord = keys.join(" + ");
  const terms = [...keys, row.key, row.code ? "code:" + row.code : ""].map(
    (s) => s.toLowerCase(),
  );
  const priority = [
    "Pulse",
    "Pulse Quick Chat",
    "Pulse Keybindings",
    "Terminal",
    "Browser",
    "File manager",
    "Close window",
  ].indexOf(row.title);
  return {
    keys,
    title,
    chord,
    terms,
    priority: priority < 0 ? 99 : priority,
    mods: row.mods,
  };
}
function receive(data) {
  if (data.theme)
    for (const [key, value] of Object.entries(data.theme))
      document.documentElement.style.setProperty("--" + key, value);
  if (data.focus) {
    input.focus();
    input.select();
  }
  if (data.bindings || data.error) {
    failure = data.error || "";
    rows = (data.bindings || [])
      .map(prepare)
      .sort(
        (a, b) =>
          a.priority - b.priority ||
          a.title.localeCompare(b.title, undefined, { numeric: true }),
      );
    render(true);
  }
}
function select(i, scroll = true) {
  if (!matches.length) return;
  list.children[active]?.setAttribute("aria-selected", "false");
  active = (i + matches.length) % matches.length;
  const node = list.children[active];
  node.setAttribute("aria-selected", "true");
  input.setAttribute("aria-activedescendant", node.id);
  if (scroll) node.scrollIntoView({ block: "nearest" });
}
function announce() {
  statusLine.textContent = failure
    ? "Hyprland unavailable"
    : matches.length + " " + (matches.length === 1 ? "shortcut" : "shortcuts");
}
function copy() {
  if (!matches.length) return;
  post("copy", { text: matches[active].chord });
  statusLine.textContent = "Shortcut copied";
  clearTimeout(timer);
  timer = setTimeout(announce, 1400);
}
function render(preserve = false) {
  const previous = preserve ? matches[active] : null;
  const query = input.value.toLowerCase().trim();
  const tokens = query
    .split(/[+\s]+/)
    .filter(Boolean)
    .map(
      (token) =>
        ({
          option: "alt",
          opt: "alt",
          control: "ctrl",
          meta: "super",
          win: "super",
          cmd: "super",
        })[token] || token,
    );
  matches = rows.filter(
    (r) =>
      (filter === "All" || r.mods.includes(filter)) &&
      tokens.every(
        (t) =>
          r.terms.some((k) => k === t || (t.length > 1 && k.includes(t))) ||
          ((t.length > 1 || tokens.length === 1) &&
            r.title.toLowerCase().includes(t)),
      ),
  );
  if (query)
    matches.sort(
      (a, b) =>
        Number(b.terms.includes(query)) - Number(a.terms.includes(query)) ||
        Number(b.title.toLowerCase() === query) -
          Number(a.title.toLowerCase() === query) ||
        a.keys.length - b.keys.length,
    );
  list.replaceChildren();
  input.removeAttribute("aria-activedescendant");
  list.hidden = !matches.length;
  $("empty").hidden = !!matches.length;
  $("hint").hidden = !matches.length;
  $("message").textContent =
    failure ||
    (!rows.length
      ? "Hyprland reported no shortcuts."
      : "No matching shortcuts");
  $("recover").textContent =
    failure || !rows.length ? "Try again" : "Clear filters";
  for (const b of $("filters").children)
    b.setAttribute("aria-pressed", b.textContent === filter);
  matches.forEach((r, i) => {
    const row = document.createElement("div");
    row.id = "binding-" + i;
    row.className = "binding";
    row.setAttribute("role", "option");
    row.setAttribute("aria-selected", "false");
    const name = document.createElement("span");
    name.className = "name";
    name.textContent = r.title;
    const chord = document.createElement("span");
    chord.className = "chord";
    chord.setAttribute("aria-label", r.chord);
    for (const key of r.keys) {
      const cap = document.createElement("kbd");
      cap.textContent = key;
      chord.append(cap);
    }
    row.append(name, chord);
    row.title = "Copy " + r.chord;
    row.onclick = () => {
      select(i, false);
      copy();
      input.focus();
    };
    list.append(row);
  });
  const index = previous
    ? matches.findIndex(
        (r) => r.title === previous.title && r.chord === previous.chord,
      )
    : -1;
  select(Math.max(index, 0), index < 0);
  announce();
}
for (const mod of ["All", "Super", "Alt", "Ctrl", "Shift"]) {
  const b = document.createElement("button");
  b.textContent = mod;
  b.onclick = () => {
    filter = mod;
    render();
    input.focus();
  };
  $("filters").append(b);
}
$("close").onclick = () => post("hide");
$("refresh").onclick = () => {
  statusLine.textContent = "Refreshing…";
  post("refresh");
  input.focus();
};
$("recover").onclick = () => {
  if (failure || !rows.length) $("refresh").click();
  else {
    filter = "All";
    input.value = "";
    render();
    input.focus();
  }
};
input.oninput = () => render();
document.onkeydown = (e) => {
  if (e.key === "Escape") post("hide");
  else if (e.ctrlKey && e.key.toLowerCase() === "r") {
    e.preventDefault();
    $("refresh").click();
  } else if (e.key === "ArrowDown" || e.key === "ArrowUp") {
    e.preventDefault();
    select(active + (e.key === "ArrowDown" ? 1 : -1));
  } else if (e.key === "Enter" && e.target === input && !e.isComposing) copy();
};
post("ready");
