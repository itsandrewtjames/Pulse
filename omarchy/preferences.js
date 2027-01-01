"use strict";
window.PulseSettings = {
  open(prefs, onSave, onClose) {
    const panel = document.createElement("dialog");
    panel.id = "pulse-settings";
    panel.setAttribute("aria-labelledby", "settings-heading");
    panel.innerHTML = `
      <style>
        #pulse-settings { background:var(--background); color:var(--foreground); border:1px solid var(--line); padding:0; width:min(680px,96vw); max-height:96vh; margin:auto; border-radius:12px; font:inherit; }
        #pulse-settings[open] {display:flex; flex-direction:column }
        #pulse-settings::backdrop { background:color-mix(in srgb, var(--background) 80%, transparent) }
        #pulse-settings :is(.settings-row,.settings-buttons,.command-head) {display:flex; gap:10px; align-items:center; flex-wrap:wrap}
        #pulse-settings .settings-row {padding:14px 20px;justify-content:space-between; border-block:1px solid var(--line)}
        #pulse-settings .settings-main {padding:18px 20px; overflow:auto; min-height:0; text-align:left}
        #pulse-settings button {padding:6px 10px; min-height:32px; color:inherit; border:1px solid var(--line); font:inherit; background:transparent}
        #pulse-settings button:hover {background:var(--selection)}
        #pulse-settings button[aria-pressed=true],#pulse-settings .save {background:var(--accent); color:var(--background);border-color:var(--accent)}
        #pulse-settings :focus-visible {outline:2px solid var(--accent);outline-offset:2px}
        #pulse-settings :is(input:not([type=checkbox]),textarea) {border:1px solid var(--line);padding:8px; background:var(--lighter_background);color:inherit; width:100%; min-width:0; font:inherit; resize:vertical; border-radius:7px; height:auto}
        #pulse-settings label {display:block; margin:10px 0}
        #pulse-settings input[type=checkbox] {accent-color:var(--accent);width:1em;height:1em;vertical-align:middle}
        #pulse-settings .settings-grid {display:grid;grid-template-columns:1fr 1fr;gap:12px}
        #pulse-settings .settings-grid label {min-width:0}
        #pulse-settings .command-head {justify-content:space-between}
        #pulse-settings p {margin:8px 0;color:var(--secondary-text);font-size:.93em;white-space:normal}
        #pulse-settings .settings-error {color:var(--red);flex:1}
        #pulse-settings .settings-buttons {margin-left:auto}
        #pulse-settings .command-row {width:100%;display:flex;justify-content:space-between;gap:8px;overflow-wrap:anywhere;border:0;border-bottom:1px solid var(--line);padding:12px 0;text-align:left}
        #pulse-settings .command-row span {color:var(--secondary-text)}
        @media(max-width:510px){#pulse-settings .settings-grid{display:block} #pulse-settings :is(.settings-main,.settings-row){padding:10px 12px}}
      </style>
      <div class="settings-row"><strong id="settings-heading">Chat settings</strong>
        <div class="settings-buttons"><button id="commands-tab">Commands</button><button id="memory-tab">Memory</button></div>
      </div>
      <div class="settings-main">
        <section id="command-list"><div class="command-head"><strong>My commands</strong><button id="add-command">+ New command</button></div>
          <p>Type / in chat to use a command. Review the draft before sending.</p>
          <div id="rows"></div>
        </section>
        <section id="command-edit" hidden>
          <div class="command-head"><strong>Command details</strong><button id="delete-command">Remove</button></div>
          <div class="settings-grid">
           <label>Name<input id="command-name" maxlength="60" placeholder="Review diff"></label>
           <label>Shortcut in chat<input id="shortcut" placeholder="Ctrl+Alt+B"></label>
          </div>
          <label>Prompt<textarea rows="4" id="command-prompt" maxlength="6000" placeholder="Review {selection} and list problems by severity."></textarea></label>
          <p>Use {selection} to attach selected text for review.</p>
          <label>Model ID for the current provider<input id="command-model" maxlength="180" placeholder="Use current model"></label>
          <label><input type="checkbox" id="offer-paste"> Offer to paste the answer into the previous app</label>
        </section>
        <section id="memory-edit" hidden>
          <strong>Personal instructions</strong>
          <p>Saved on this device. When enabled, these notes are sent to the selected model with each request. Temporary chats always skip them.</p>
          <label><input type="checkbox" id="memory-enabled"> Include my notes in chats</label>
          <label>Notes<textarea id="memory-notes" rows="8" maxlength="24000" placeholder="I use Omarchy. Give examples in zsh."></textarea></label>
        </section>
      </div>
      <div class="settings-row"><span class="settings-error" role="alert"></span><div class="settings-buttons"><button id="dismiss">Cancel</button><button class="save">Save</button></div></div>`;
    document.body.append(panel);
    const q = (id) => panel.querySelector("#" + id);
    const commands = [...(prefs.commands || [])];
    const err = panel.querySelector(".settings-error");
    let edit = null;
    q("memory-enabled").checked = prefs.memoryEnabled;
    q("memory-notes").value = (prefs.memory || []).join("\n");
    function accept() {
      if (edit === null) return true;
      const name = q("command-name").value.trim(),
        prompt = q("command-prompt").value.trim();
      const key = q("shortcut").value.trim();
      const shortcut = key ? "Ctrl+Alt+" + key.slice(-1).toUpperCase() : "";
      const others = commands
        .filter((_, i) => i !== edit)
        .concat(prefs.builtins || []);
      if (!name || !prompt) err.textContent = "Enter a name and prompt.";
      else if (
        others.some((c) => c.name.toLowerCase() === name.toLowerCase()) ||
        name.toLowerCase() === "quick chat"
      )
        err.textContent = "Choose a different name.";
      else if (key && !/^ctrl\+alt\+[a-z]$/i.test(key))
        err.textContent = "Use Ctrl+Alt and a letter.";
      else if (key && others.some((c) => c.shortcut === shortcut))
        err.textContent = "Shortcut already in use.";
      else {
        commands[edit] = {
          name,
          prompt,
          shortcut,
          model: q("command-model").value.trim(),
          output: q("offer-paste").checked ? "paste" : "chat",
        };
        edit = null;
        err.textContent = "";
        return true;
      }
      return false;
    }
    function show(view) {
      for (const id of ["command-list", "command-edit", "memory-edit"])
        q(id).hidden = id !== view;
      q("commands-tab").setAttribute(
        "aria-pressed",
        String(view !== "memory-edit"),
      );
      q("memory-tab").setAttribute(
        "aria-pressed",
        String(view === "memory-edit"),
      );
      panel.querySelector(".settings-main").scrollTop = 0;
      err.textContent = "";
    }
    function editor(i) {
      edit = i;
      const item = commands[i] || {};
      q("delete-command").hidden = !commands[i];
      for (const [id, field] of [
        ["command-name", "name"],
        ["command-prompt", "prompt"],
        ["shortcut", "shortcut"],
        ["command-model", "model"],
      ])
        q(id).value = item[field] || "";
      q("offer-paste").checked = item.output === "paste";
      show("command-edit");
      q("command-name").focus();
    }
    function list() {
      show("command-list");
      q("rows").replaceChildren();
      if (!commands.length)
        q("rows").textContent =
          "Create a reusable prompt for a task you do often.";
      commands.forEach((item, i) => {
        const b = document.createElement("button"),
          hint = document.createElement("span");
        b.className = "command-row";
        b.textContent = item.name;
        hint.textContent = item.shortcut || "Edit";
        b.append(hint);
        b.onclick = () => editor(i);
        q("rows").append(b);
      });
    }
    q("commands-tab").onclick = () => {
      if (accept()) list();
    };
    q("memory-tab").onclick = () => {
      if (accept()) show("memory-edit");
    };
    q("add-command").onclick = () => editor(commands.length);
    q("delete-command").onclick = () => {
      commands.splice(edit, 1);
      edit = null;
      list();
    };
    q("dismiss").onclick = () => panel.close();
    panel.querySelector(".save").onclick = () => {
      if (!accept()) return;
      onSave({
        commands,
        memoryEnabled: q("memory-enabled").checked,
        memory: q("memory-notes").value.split("\n"),
      });
      panel.close();
    };
    panel.onclose = () => {
      panel.remove();
      onClose();
    };
    list();
    panel.showModal();
  },
};
