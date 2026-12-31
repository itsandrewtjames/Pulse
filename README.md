# Omakey

A Blood launcher and Quick Chat for Omarchy, forked from [Bloodcast](https://github.com/ChloeVPin/Bloodcast). The Linux launcher uses the Omarchy palette, fontconfig monospace face, square edges and opaque surfaces.

![Omakey search in Tokyo Night](docs/omakey.png)

## Use it

Open **Omakey** from your application list or run `omakey`. Press Ctrl+K on a result for more actions. The launcher retains Bloodcast’s app and file search, calculator, clipboard history, commands, snippets and extensions.

Use **Alt+Q** (Option+Q) for Quick Chat after binding it below. Sign in once in your browser with ChatGPT or choose **Use device code**. If you close the browser early, open Quick Chat again and cancel to retry.

- Enter sends a message. Shift+Enter inserts a line break. Ctrl+Shift+V inserts the Wayland primary selection for review before sending.
- Ctrl+K searches conversation titles and messages. Pin, rename or delete a chat from history.
- Ctrl+N starts fresh. Turn on Temporary before the first message to skip saving that conversation. Esc returns from a panel or hides the overlay. Hiding retains the current conversation in memory.
- Think requests higher reasoning effort. Copy individual answers or code blocks, stop a request, or retry the most recent answer.

## Build and install

The Omarchy build targets Linux and Wayland with layer-shell. Use Blood 0.0.23, Clang 19 or newer, Wayland protocols, pkg-config, the Linux development libraries in [package.blood](package.blood), Python with PyGObject, GTK 4, gtk4-layer-shell, WebKitGTK 6, Node.js and npm. Quick Chat uses the system Codex CLI at `/usr/bin/codex` (tested with 0.180.0). The install script builds the Blood executable and extension runner and installs them with the chat assets and desktop entries under `~/.local`.

```sh
git clone https://github.com/itsandrewtjames/Omakey
cd Omakey
export PATH="$(scripts/get-blood.sh "$HOME/.cache/omakey/blood-0.0.23"):$PATH"
./omarchy/install.sh
/usr/bin/python omarchy/test_chat.py
```

In `~/.config/hypr/bindings.lua`, replace any existing Alt+Q binding with this line, then run `hyprctl reload`.

```lua
o.bind("ALT + Q", "Omakey Quick Chat", os.getenv("HOME") .. "/.local/bin/omakey chat")
```

The upstream packaging scripts still target Bloodcast. Use the Omarchy installer for this fork.

## History and privacy

Blood prepares conversation context. A GTK and WebKit host runs the local chat interface and manages sign-in, subprocesses and history. It starts a fresh `codex exec --ephemeral` for each reply, with separate Codex and SQLite homes, user configuration ignored, shell and app tools disabled, and no session resume. It never opens a ChatGPT conversation through the web app. The current question and up to 20 recent exchanges within a 120,000-byte context budget go to OpenAI for processing. Provider retention and account limits still apply.

Omakey stores history as plaintext in `~/.local/state/omakey/chat/history.json` with owner-only permissions. Authentication state is under the adjacent `codex/` directory. These paths follow XDG_STATE_HOME. Signing out keeps local history. Temporary mode skips the history file. Anything explicitly copied may appear in desktop clipboard managers.

## Credits

Original launcher by ChloeVPin under the [MIT license](LICENSE). See [third-party notices](THIRD_PARTY.md) and the license files installed alongside Marked and DOMPurify.
