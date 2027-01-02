# Pulse

A Blood launcher and Quick Chat for Omarchy, forked from [Bloodcast](https://github.com/ChloeVPin/Bloodcast). Pulse pairs live Omarchy colors with proportional interface text, grouped controls and quieter selection states inspired by [Bloodmail](https://github.com/DeepanshuMishraa/bloodmail). See the [work list](docs/pulse-roadmap.md).

![Pulse search in Tokyo Night](docs/pulse.png)

## Use it

Press **Super+Space** or run `pulse`. Search for `themes`, `backgrounds`, `capture`, `sound settings` or `power menu` to find desktop controls. Theme and background lists run inside Pulse. Graphical settings can open Omarchy Control. When Omarchy Control is installed, Pulse also indexes available settings at startup. Selecting a setting opens its editor for review. Press Ctrl+K on a result for more actions. The launcher retains Bloodcast’s app and file search, calculator, clipboard history, commands, snippets and extensions.

Type `omarchy update` and press **Enter** to run it inside Pulse. Choose **Omarchy Update Menu** for the desktop menu. Pulse indexes executable names from PATH at startup. Try `git status` or `omarchy theme list`. Prefix shell expressions with `>` for pipes, quotes or redirection.

- **Enter** runs a command in Pulse. **Ctrl+Enter** opens an external terminal from a command result. Use it for programs that need a larger screen, mouse input or a full terminal emulator.
- Use arrow keys and Enter at prompts. **Esc** returns to search while the command keeps running. Select the running job to resume. **Shift+Esc** sends Escape to the program. **Ctrl+C** sends an interrupt. Keep Pulse running until important tasks finish.
- When the command exits, search and copy the output or use **Ctrl+K** to run it again. Output for jobs that finish in the background stays available for ten minutes.
- The 84-column, 21-row terminal also handles SSH results, saved shell commands and full-output scripts. Explicit copy, notification and inline result modes keep their existing behavior. Desktop applications and Omarchy’s graphical pickers open normally.

Press **Super+K** or run `pulse keys` for live Hyprland keyboard and mouse bindings. Search by action or chord, such as `screenshot` or `super+k`. Use the arrow keys to move, Enter to copy the shortcut, Ctrl+R to refresh and Esc to close. The list updates on open and every two seconds while visible. It excludes hardware switch events and never runs the actions it previews.

Use **Alt+Q** (Option+Q) for Quick Chat after binding it below. Sign in once in your browser with ChatGPT or choose **Use device code**. If you close the browser early, open Quick Chat again and cancel to retry.

- Attach up to four PNG, JPEG or WebP images with the paperclip or Ctrl+O, paste a screenshot with Ctrl+V, or drop images into Quick Chat. Review or remove them before sending. If you send images alone, Pulse asks for a description.
- Images are resized to at most 2400 pixels on the longest side. Saved chats keep local copies for retries and follow-ups. Deleting a chat removes its unshared copies. Temporary chats use short-lived request files and skip history. Each request includes up to four recent images from that chat.
- Enter sends a message. Shift+Enter inserts a line break. Ctrl+Shift+V inserts the Wayland primary selection for review before sending.
- Ctrl+K opens actions. Ctrl+H opens history to search titles and messages. Use the menu below a reply to save it, paste it or regenerate with another model. Pin, rename or delete a chat from history.
- Ctrl+N starts fresh. Turn on Temporary before the first message to skip saving that conversation. Esc returns from a panel or hides the overlay. Hiding retains the current conversation in memory.
- Think requests higher reasoning effort. Copy individual answers or code blocks, stop a request, or retry the most recent answer.

- Press **Ctrl+I** on a launcher result or terminal output to review a draft in Quick Chat. Use **@** for context and **/** for commands. Review attachments before sending. Terminal context comes from the latest handoff.
- Use **Ctrl+Shift+Enter** to review an answer before pasting it into the previous window. Confirming replaces the clipboard. This needs wl-clipboard, Hyprland and wtype.
- Choose a model, enable Web for a supported request, or connect a local Ollama or LM Studio server. Model capabilities vary. Configure reusable commands, shortcuts and optional personal instructions in Chat settings.
- Dictation requires confirmation before recording. Check your Superwhisper or Hex configuration and transcription provider before use.
- Search for Developer Tools, Workspaces or Pulse Extensions to explore installed integrations.

## Pulse Tools

Press **Super+Space**, search for **Pulse Tools** and press Enter. You can also open a tool by name from search, use **Ctrl+K** in Quick Chat or run `pulse tools`. Filter the list, use the arrow keys and press Enter. **Esc** goes back, **Ctrl+K** returns to All tools and **Ctrl+R** refreshes the current tool.

- **Desktop** previews theme colors and backgrounds. It includes settings, audio, Wi-Fi, Bluetooth, notifications, system monitoring, user services and diagnostics. Update and package changes open a command for review in Pulse. Inspect diagnostic output for private information before sharing.
- **Workspace** saves and restores application placement, builds ordered workflows and manages shortcuts and extensions. Focus sessions move matching windows to a special workspace. Encrypted backup transfers saved layouts and workflows using GPG. It excludes credentials and chat history.
- **Developer** includes local Git, read-only GitHub browsing via `gh`, Docker, listening ports, JSON and regular expressions, an HTTP client and local Blood commands. Saved HTTP requests use local plaintext. Keep secrets out of saved requests.
- **Intelligence** manages Anthropic and Gemini keys, image generation and edits using a separate OpenAI image key, and trusted local stdio MCP servers. Keys are stored as owner-only files in `$XDG_STATE_HOME/pulse/providers` (normally `~/.local/state/pulse/providers`). Third-party model and image requests can incur charges. Only configure servers you trust to execute as your user. Inspect tool arguments and results before sharing.
- **Productivity** searches chats, notes and snippets, transforms selected text, translates through a reviewed draft, previews screenshots and extracts text with Tesseract. Calculation history is opt-in and retains up to 100 copied results.
- **Research** searches up to 12 explicitly chosen project documents with keywords or local Ollama embeddings using `nomic-embed-text`. Review source excerpts and the draft before sending. Quick Links supports HTTPS templates with a `{query}` placeholder.

In Quick Chat, use **Ctrl+K** for presets, documents, Markdown export, text usage estimates, memory review, conversation links and a separate chat window. Choose **Dock chat** to return. Organize history with folders, tags and archives. Editing and regenerating preserve the original conversation. Compare answers across branches. Completion notifications and personal memory are opt-in. Read-aloud uses `espeak-ng` when installed.

Documents extracts text from local text files, the first 12 PDF pages via `pdftotext`, DOCX paragraphs, XLSX cell values and ODS rows. It accepts up to eight files with a combined text budget of 24,000 characters. Check the preview for truncation. Formulas are never evaluated and formatting is omitted.

## Build and install

The Omarchy build targets Linux and Wayland with layer-shell. Use Blood 0.0.30, Clang 19 or newer, libvterm, Wayland protocols, pkg-config, the Linux development libraries in [package.blood](package.blood), Python with PyGObject, GTK 4, gtk4-layer-shell, WebKitGTK 6, Node.js, npm and fzf. Quick Chat uses the system Codex CLI at `/usr/bin/codex` (tested with 0.180.0). The install script builds the Blood executable and extension runner and installs them with the chat assets and desktop entries under `~/.local`.

```sh
git clone https://github.com/itsandrewtjames/pulse
cd pulse
export PATH="$(scripts/get-blood.sh "$HOME/.cache/pulse/blood-0.0.30"):$PATH"
./omarchy/install.sh
/usr/bin/python omarchy/test_chat.py
```

In `~/.config/hypr/bindings.lua`, replace the corresponding shortcuts with these bindings, then run `hyprctl reload`.

```lua
o.rebind("SUPER + SPACE", "Pulse", os.getenv("HOME") .. "/.local/bin/pulse toggle")
o.rebind("SUPER + K", "Pulse Keybindings", os.getenv("HOME") .. "/.local/bin/pulse keys")
o.rebind("ALT + Q", "Pulse Quick Chat", os.getenv("HOME") .. "/.local/bin/pulse chat")
```

Keep the built-in `omarchy.menu` plugin enabled for the desktop menus. Pulse uses `~/.config/pulse-launcher` to keep launcher settings separate from PulseAudio. If upgrading from Omakey, quit both apps and move the previous launcher configuration and state to `~/.config/pulse-launcher` and `~/.local/state/pulse` before first use. Respect XDG overrides and preserve any existing destination.

The upstream packaging scripts still target Bloodcast. Use the Omarchy installer for this fork.

## History and privacy

Blood prepares conversation context. A GTK and WebKit host runs the local chat interface and manages sign-in, subprocesses and history. For OpenAI it starts a fresh `codex app-server` with an ephemeral thread for each reply, with separate Codex and SQLite homes, user configuration ignored, shell and app tools disabled, and no session resume. It never opens a ChatGPT conversation through the web app. The current question and up to 20 recent exchanges within a 120,000-byte context budget go to the chosen provider along with requested context, attachments and any enabled instructions. Provider retention and account limits still apply.

Pulse stores history as plaintext in `~/.local/state/pulse/chat/history.json` with owner-only permissions. Authentication state is under the adjacent `codex/` directory. These paths follow XDG_STATE_HOME. Signing out keeps local history. Temporary mode skips the history file. Anything explicitly copied may appear in desktop clipboard managers.

## Credits

Original launcher by ChloeVPin under the [MIT license](LICENSE). See [third-party notices](THIRD_PARTY.md) and the license files installed alongside Marked and DOMPurify.
