# Omargo

**Tell your desktop what to do.** Omargo is an open-source alternative to OpenAI's Skydive for [Omarchy](https://omarchy.org) and [Hyprland](https://hypr.land) (0.55+ with Lua config). Press a shortcut, say or type what you want, and Omargo controls your computer using your mouse and keyboard, or shows you where to click if you'd rather do it yourself. Use whatever AI you want: a local model on your GPU, a subscription you already pay for, or an API key.

![Omargo carrying out a multi-step task across Thunderbird and LibreOffice Calc, showing live progress, voice input, and its accent-colored pointer clicking Attach](docs/omargo.png)

## What it does

- **Controls your real apps, end to end.** Ask *"Summarize Q1 sales and email it to Alex"*, *"Fill in this form"*, or *"Turn on dark mode"* and Omargo operates your desktop step by step with an enlarged accent-colored pointer while you watch. It fills entire forms in one pass and verifies every field before asking to submit, enters full spreadsheet tables with formulas, finds files and folders by partial name, and reviews its own edits or drawings afterward to fix small mistakes.
- **Instant desktop commands, no AI wait.** Everyday actions execute locally right away: opening or switching apps, moving windows and switching workspaces, volume, media playback, brightness, scrolling, copy/paste/undo, locking the screen, screenshots, opening and closing the scratchpad, triggering any named Hyprland shortcut (*"full screen"*), clicking unambiguous buttons (*"press Save"*), and controlling Omarchy's screen recorder (*"record the screen with sound"*). While you talk, Omargo already starts on what you have said: in *"go to workspace 3, open Excel and make a table of…"* you are on workspace 3 with your spreadsheet app open before you finish the sentence. With a longer request the AI begins inside the app as well: it can have the new mail open while you still say who it is for. Sending, deleting, paying, and closing wait until you are done.
- **Hands-free voice or quick typing.** Tap `Super + Alt + O` to keep listening or hold it for push-to-talk. Steer a running task aloud (*"no, not that one"*), pause or cancel (*"wait"*, *"stop"*), or confirm prompts by voice. Echo cancellation filters out your speakers and it pauses automatically during calls.
- **Learns your personal names & watches in the background.** Ask *"Open my notes"* once and Omargo remembers what it opens locally so next time is instant without AI. Ask *"Tell me when the build finishes"* and it monitors that window or terminal command without burning AI calls.
- **Native and fast.** A single ~6 MB C++ / Qt Quick app talking directly to Hyprland, Wayland, and the accessibility bus. Opens in ~3 ms, uses 0% CPU at rest, and follows your Omarchy theme live. See [Benchmarks](docs/performance.md).
- **On-screen guidance when you just want directions.** Ask *"Where do I turn on dark mode?"* and Omargo marks the steps right over your window without clicking anything.
- **Draws to explain.** Ask *"How does a jet engine work? Show me."* and Omargo sketches over your screen, or builds a turning 3D model with its parts named. Say what should be different or what comes next, and it changes or adds only that, so you can also play a game of hangman on your screen. A drawing can move as well: *"Let a plane fly from this screen to the other one and then off it"*.

## Install

On Omarchy or Arch Linux, install the package from [the latest release](https://github.com/SiskoYU/omargo/releases/latest):

```bash
curl -LO https://github.com/SiskoYU/omargo/releases/download/v0.1.3/omargo-0.1.3-1-x86_64.pkg.tar.zst
sudo pacman -U omargo-0.1.3-1-x86_64.pkg.tar.zst
```

Start **Omargo** from your app launcher. On first run, a short walkthrough covers the essentials, checks whether your PC has what it needs, and lets you choose your AI. You can have it checked again with **Settings → General → Check my setup**. Turn on **Start when you log in** (during setup or in **Settings → General**) so the global shortcut works right away after a reboot.

**Voice setup (optional):** To talk, Omargo needs something on your PC that writes down what you say: [Voxtype](https://voxtype.io) (`omarchy install dictation voxtype`, or `voxtype-bin` from the AUR), or Omarchy's own speech recognition on versions that have it (`omarchy pkg add omarchy-speech`). The walkthrough shows the command for your PC. You don't need either if you use Codex with a ChatGPT plan, which processes your voice directly. For local spoken replies without Codex, install [Piper](https://github.com/OHF-Voice/piper1-gpl) (with a voice in `~/.local/share/piper-voices` or `~/.local/share/omargo/voices`) or `espeak-ng`.

**Build from source:**

```bash
sudo pacman -S --needed git base-devel cmake wayland wayland-protocols qt6-base qt6-declarative qt6-svg qt6-wayland layer-shell-qt libxkbcommon libsecret libpipewire rnnoise libdatachannel opus xdg-utils gtk3 at-spi2-core tesseract tesseract-data-eng
git clone https://github.com/SiskoYU/omargo.git
cd omargo
bin/build
cmake --install build --prefix ~/.local
```

This installs into `~/.local` (ensure `~/.local/bin` is on your `PATH`). To remove a source install later, run `xargs rm < build/install_manifest.txt`.

## Safety & control

![Before clicking Send on the drafted Q1 summary email, Omargo opens a confirmation card with No focused by default while the Task Sidebar tracks every completed step](docs/approval.png)

Because a desktop assistant acts on whatever is on your screen, safety rules are enforced in Omargo's C++ code rather than trusting the AI prompt:

- **Asks before risky actions.** Confirms before sending, publishing, paying, deleting, installing, signing in, changing security settings, running terminal commands, or closing windows (you can turn off prompts for closing non-terminal windows in Settings). High-risk actions — payments, granting access, passwords, and account changes — always require a click or keypress, never voice alone.
- **Hard refusals.** Never types or pastes into password fields, never runs `sudo`/admin, destructive, or obfuscated shell commands, and never touches private apps.
- **You always stay in control.** Moving your mouse, pressing a key, or hitting `Escape` immediately pauses or stops Omargo.
- **Private apps stay invisible.** Password managers (1Password, KeePassXC, Bitwarden, Proton Pass, and others, plus any window class you add in **Settings → Privacy**) are blacked out before screenshots are taken and excluded from accessibility reads. Adding a private app starts a new conversation so earlier screenshots aren't reused.
- **Local-only history & opt-in debug log.** Task history and learned names are stored only on your PC (without screenshots or typed text) and can be cleared or turned off anytime. Debug logging is off until you turn it on in **Settings → Privacy** or with `omargo debug on`; while enabled, say *"that's not right"* or *"log that"* to bookmark an issue in `~/.local/state/omargo/debug`. Fields and secrets are redacted automatically, though you should always review a log before sharing it.

No safeguard list is exhaustive and AI models make mistakes — keep an eye on tasks that matter.

## Using Omargo

### Interface

- **Command Bar (default):** A full-width strip docked below your desktop bar. Your tiled windows make room for it once so it never covers your work. It displays microphone status, live multi-step progress (done, current step, and what's next), and an always-visible **Stop** button. Longer replies or confirmations drop down underneath without shifting windows.
- **Compact & Off modes:** Switch under **Settings → General → Command Bar** to a floating compact panel, or **Off** to rely on the bar icon unless Omargo has something to ask or show.
- **Task Sidebar:** Click the sidebar button on the strip to follow every completed step, approval, and instruction in a narrow tiled window beside your apps (shown on the right in the approval screenshot above).
- **Omarchy bar widget:** Bundled with Omargo. Enable it during setup or under **Settings → General → Icon in the bar** (if you installed the widget separately via Omarchy, Omargo uses that copy). Click to toggle listening, right-click to type, middle-click to stop a task.

### Voice & spoken replies

Press `Super + Alt + O` to start or stop continuous listening, or hold it down to speak a single request (you can switch to hold-to-talk only in **Settings → General**). While Omargo is working, you can add instructions by voice, say *"wait"* or *"stop"*, or answer confirmation prompts aloud.

Spoken replies only play after voice requests, and only when there is something you need to hear — an answer, a question, a problem, or a completed background watch. When Omargo visibly completes what you asked, it stays quiet. With Codex, replies use ChatGPT's built-in voices (configurable in Settings); with all other providers, replies stay local via Piper or `espeak-ng`. Lists, links, and longer answers always appear on screen.

The interface is in English, while voice, text, and safety button detection work across multiple languages. Pick your spoken language in **Settings → General** for better Voxtype accuracy. If it often mishears you, choose **Whisper Small** there under **How well it understands you**: Omargo downloads it (488 MB) and uses it for itself only, so your dictation keeps its own model. It is meant for a PC with a graphics card; without one each answer starts a few seconds later. For those there is **Parakeet v3** (740 MB, 25 European languages), which needs no graphics card. On a Ryzen 5 3600 a sentence took it 0.6 s, where Whisper Small took 4.4 s, and it got 5.2% of the words wrong against 4.9% (one speaker, English). Once it is on your PC it also steps in for Whisper Small when a local AI fills the graphics card, as long as Omargo or Voxtype is set to the languages you speak. See [what writes down what you say](docs/providers.md#what-writes-down-what-you-say) for all of them.

### Quick settings by voice or text

Change frequent settings without opening Settings (works instantly in English and Dutch, no AI needed):

- *"Voice mode off"*, *"stop talking back"*, *"praat maar weer terug"*
- *"Switch to Sol"*, *"use the Terra model"*, *"schakel over naar 6.1 Sol"* (switches models on your active AI; picks the latest version when no number is given)
- *"Fast mode on"*, *"zet fast mode uit"*
- *"Listen all the time"*, *"only listen while I hold the key"*, *"blijf luisteren"*
- *"Command bar off"*, *"use small panel"*
- *"Debug log on"*, and *"log that"* at any time to bookmark the current moment

With cloud and subscription AIs, natural phrasing works too (*"use a faster model"*, *"only look at the active window"*). Omargo always confirms before expanding screen or microphone access, switching AIs, or turning off debug logging via the AI.

### Faster simple requests (optional)

Two switches in **Settings → AI**, both off until you turn them on:

- **Quick help with simple requests** covers the many other ways to ask for an app, window or workspace, such as *"I need something to draw with"*. A small model decides in about 0.15 s whether it is one simple thing. If it isn't sure, your AI handles it as before. Choose Gemini Decision (Google) or Jev (TypeSafe) with your own key, or **On this PC**: a download of 5.8 GB that keeps everything at home, for a graphics card with room for it beside your AI. Omargo tries out whether yours has.
- **Quick look at the screen** (Gemini only) checks in about 0.3 s whether a task is done or a page has loaded, so you get your PC back sooner. It also notices when part of the task plainly went wrong, which helps most with a small model on your PC. This sends pictures of your screen to Google. Your AI keeps the last word.

See [what they send and how well they work](docs/providers.md#quick-help-with-simple-requests).

### On-screen guidance

When you'd rather click things yourself, ask where something is (*"Where do I turn on dark mode?"*). Omargo overlays numbered arrows, circles, and labels on the target window without clicking anything, and clears them automatically when the window closes or changes page.

![Asked where to turn on dark mode, Omargo marks both steps in Chromium Settings with a numbered arrow and circle without clicking](docs/pointing.png)

It works the other way round too: point at something with your mouse and ask *"what is this?"* or *"make this shorter"*. Omargo tells your AI where the mouse was when you said it.

### Shortcuts & CLI

| Key | Action |
|---|---|
| `Super + Alt + O` | Toggle listening, or hold for push-to-talk. Opens/closes the typing panel when voice isn't available or in hold-to-talk mode |
| `Enter` | Send request (or finish push-to-talk) |
| `Shift + Enter` | New line |
| `Up` | Recall previous request |
| `PageUp` / `PageDown` | Scroll long answers or confirmation details |
| `Escape` | Stop current task, or close panel |
| `Ctrl + L` | Start a fresh conversation |
| `Ctrl + ,` | Open Settings |

You can change the global shortcut in Settings — Omargo registers it with Hyprland at runtime without modifying your config files.

Every action is also available from the CLI for custom keybinds or scripts:

```bash
omargo toggle | listen | talk | talk-end | ask "…" | stop | settings | status [--json] | debug [on|off|mark] | quit
```

## Choose your AI

| Provider | What you need | Where screenshots go |
|---|---|---|
| **On your PC** | [Ollama](https://ollama.com), [llama.cpp](https://github.com/ggml-org/llama.cpp), [LM Studio](https://lmstudio.ai), or Omarchy models *(Preview)* with vision + tools | Stays on your PC (unless pointed at a remote host) |
| **ChatGPT plan** | Browser sign-in, or signed-in [Codex](https://github.com/openai/codex) CLI (adds direct audio & ChatGPT voices) | OpenAI |
| **Claude plan** | [Claude Code](https://code.claude.com/docs/en/setup), signed in | Anthropic |
| **Google AI plan** | [Antigravity](https://antigravity.google) (`agy`), signed in | Google |
| **Grok plan** | [Grok](https://docs.grok.com/build/overview) CLI, signed in | xAI |
| **API key** *(Preview)* | Key for OpenAI, Anthropic, Google Gemini, Mistral, or OpenRouter | That provider (or the selected model's provider via OpenRouter) |
| **Another server** | Any OpenAI-compatible Chat Completions endpoint with vision + tools | That server |

- **Compare your AIs:** Not sure which one to use? **Settings → AI → Compare your AIs** gives every model you tick the same eight made-up requests and shows how quickly each begins and what it got right. See [how it measures](docs/providers.md#comparing-your-ais).
- **Local models:** For a 6 GB GPU, start with `ollama pull qwen3.5:4b` (or `qwen3.5:9b` with 8+ GB VRAM). Use **Test model** and **Find the best settings** in Settings to tune speed and certify pointing accuracy for your hardware. See [Local models](docs/local-models.md).
- **Subscriptions & Fast mode:** CLI-backed subscriptions (`Codex`, `Claude Code`, `Antigravity`, `Grok`) run the vendor's tool as you installed and signed in to it, strictly sandboxed to Omargo's desktop tools — no shell, file, or web access. ChatGPT and Codex support optional **Fast mode** for quicker responses (uses your plan 2–2.5× faster). See [AI providers & privacy](docs/providers.md) for verified vs. Preview status, pre-warming, and vendor terms.
- **Browser accessibility:** GTK, Qt, and Firefox apps expose buttons and fields automatically. For **Chromium, Chrome, Brave, Edge, and Vivaldi**, enable **Settings → General → Buttons and fields on web pages** (along with **Start when you log in**) and restart the browser. That lets Omargo read page controls directly, fill entire forms in one pass, and reach off-screen elements instead of relying on screenshots alone.

## Development

`bin/build` compiles Omargo and `bin/test` runs the full headless test suite. Build the nested-Hyprland live tools in `tests/live` with `-DOMARGO_LIVE_TOOLS=ON`.

To cut a release, bump the version in `CMakeLists.txt` and `packaging/PKGBUILD` and push a tag such as `v0.2.0`. The bar widget has [its own release guide](docs/omarchy-plugin.md).

## Credits & license

Inspired by OpenAI's Skydive and [HeyClicky](https://www.heyclicky.com), which showed how good a desktop assistant can be when it sees your screen, points things out, and helps by voice on macOS and Windows. [Freefall](https://github.com/walidboulanouar/freefall) and [Skyfall](https://github.com/PycKamil/skyfall) (both MIT) shaped Omargo's instant commands and safety rules, and the starter setup comes from Omarchy's own apps.

Omargo is an independent project and is not affiliated with or endorsed by Omarchy, Hyprland, OpenAI, Anthropic, Google, xAI, or any other project or company mentioned here.

Licensed under [MIT](LICENSE). Generated Wayland protocol bindings carry their own [licenses](protocols/LICENSE).
