# AI providers & privacy

Omargo supports 15 AI providers across three groups: local models on your PC (or LAN), existing subscriptions, and API keys.

## Supported providers

Providers marked **Verified** have been tested end-to-end with real accounts or servers. Providers marked **Preview** are implemented and covered by automated mock-server tests, but have not yet been verified against live accounts or installs.

### On your PC / self-hosted

| Provider | Status | Default / suggested model | Notes |
|---|---|---|---|
| **Ollama** | Verified | `qwen3.5:4b` (6 GB VRAM) or `qwen3.5:9b` (8+ GB) | Full local tuning support (direct response, context size, steady answers, compact controls, normalized coordinates) |
| **llama.cpp** | Verified | Loaded `llama-server` model (`Qwen3.5-4B` / `9B` GGUF) | Probes `localhost:9931` and `localhost:8080` automatically |
| **LM Studio** | Verified | Loaded model (`qwen3.5-4b` / `9b`) | Connects to `localhost:1234` |
| **Omarchy** | Preview | Active vision-capable model from `omarchy models` | Uses Omarchy's built-in local model manager |
| **Another server** | Verified | Server's listed model or typed model name | Any OpenAI-compatible Chat Completions endpoint |

All five providers in this group share Omargo's local-model optimizations and limits (see [Local models](local-models.md)).

### Subscriptions

| Provider | Status | Default model | Notes |
|---|---|---|---|
| **ChatGPT** | Verified | `gpt-6.3-astra` | Browser sign-in (OAuth); no extra CLI needed. Supports **Fast mode** |
| **Codex** | Verified | `gpt-6.3-astra` | Uses your signed-in `codex` CLI. Supports **Fast mode**, direct voice audio input, and ChatGPT spoken voices |
| **Claude Code** | Verified | Claude Sonnet | Uses your signed-in `claude` CLI |
| **Antigravity** | Verified | Gemini Helium | Uses your signed-in `agy` CLI |
| **Grok** | Verified | Grok Fast | Uses your signed-in `grok` CLI |

**Fast mode** (ChatGPT and Codex only) sends requests on the priority service tier for noticeably faster responses, using your plan quota 2–2.5× faster. It is off by default.

### API keys

| Provider | Status | Default model | Notes |
|---|---|---|---|
| **OpenAI** | Preview | `gpt-6.1-terra` | Responses API |
| **Claude** | Preview | `claude-sonnet-5-6` | Anthropic Messages API |
| **Gemini** | Preview | `gemini-helium` | Gemini OpenAI-compatible endpoint |
| **Mistral** | Preview | `mistral-5-flash` | Mistral Chat Completions API |
| **OpenRouter** | Preview | `anthropic/claude-sonnet-5.6` | Browser OAuth sign-in or manual API key |

API keys and refresh tokens are stored in your system keyring via `libsecret`.

## Using another OpenAI-compatible server

Select **Another server** in **Settings → AI → On this PC** to connect to any server that implements OpenAI's Chat Completions API with vision and tool calling:

- **Address:** Enter the base URL before `/chat/completions` (for example, `http://192.168.1.20:8080/v1`). Omargo appends `/v1` if no path is given and strips trailing `/chat/completions`, `/responses`, or `/models` automatically.
- **Required capabilities:** `POST …/chat/completions` with `image_url` (`data:` URI), `tools`, and `"stream": true`.
- **Model listing:** Uses `GET …/models` when available; if the server returns `404` or `405`, type the model name manually.
- **Authentication:** Optional Bearer token (`Authorization: Bearer …`).

Ollama, llama.cpp, and LM Studio also accept remote addresses in their own tabs (enter `host:port` without a path). Note that plain `http://` sends screenshots unencrypted over your network.

## What leaves your PC — and when

Before you activate any provider that sends data off your PC, Omargo displays a consent summary listing exactly what is shared. Nothing is sent until you agree.

### When you send a request

- **Screenshots** of the active monitor (or active window only, configurable in **Settings → Privacy**), with private apps blacked out.
- **Open window titles** (private apps appear only as a hidden placeholder) and the **controls and field values** of the active window — never password fields.
- **Your custom instructions** and **desktop shortcut descriptions**.
- **For subscriptions and API keys only:** your list of installed app names (excluding private apps) and off-screen controls on web pages so the AI doesn't need to scroll blindly.
- **Voice audio (Codex only, optional):** When **Settings → Privacy → What understands your voice** is set to **The AI**, Codex receives raw voice audio for better recognition of names, accents, and mixed languages. With every other provider, speech is transcribed locally by Voxtype first.

### While you start typing or listening (pre-warming)

To keep responses snappy, Omargo warms up the connection as soon as you type the first character or open the microphone. **Neither your typed text nor any screenshot is sent until you submit a request.**

| Provider | What happens during pre-warm |
|---|---|
| **Ollama on this PC** | Loads the selected model into memory (`keep_alive: 30m`); no instructions or text sent |
| **Other local servers on this PC** | Sends Omargo's system prompt (including your instructions and shortcuts) with `"Hi"` (`max_tokens: 1`) so the model is loaded and primed |
| **Remote servers, ChatGPT, and API keys** | Opens the TCP/TLS connection only — no HTTP payload is sent |
| **Codex, Claude Code, Antigravity, Grok** | Starts the local CLI session with Omargo's system prompt (your instructions, shortcuts, and app names) and tools so it is ready when you submit |

## CLI-backed subscriptions

For **Codex**, **Claude Code**, **Antigravity**, and **Grok**, Omargo runs the vendor's CLI that you installed and signed in to yourself. Omargo never reads or stores your credentials.

- **Strict tool isolation:** Coding CLIs normally have shell, file, and web tools that would bypass Omargo's safety checks. Omargo starts every session restricted exclusively to Omargo's own desktop tools, verifies that restriction before sending your request, and immediately terminates the session if a program cannot prove isolation or attempts any foreign tool call.
- **Session cleanup:** Codex runs ephemerally and Claude Code runs with `--no-session-persistence` (with its empty project directory cleaned up). Antigravity and Grok save session files locally; Omargo deletes those files when a conversation ends, or on next startup if your PC shut down unexpectedly. (Antigravity itself keeps a small encrypted metadata file of a few hundred bytes per session.)
- **Provider terms:** Subscription providers set their own policies on third-party app usage and those terms can change:
  - **Anthropic** lets you run [Claude Code with your plan](https://support.claude.com/en/articles/15036540-use-the-claude-agent-sdk-with-your-claude-plan), though their [compliance docs](https://code.claude.com/docs/en/legal-and-compliance) favor API keys for third-party desktop apps.
  - **Google** documents third-party integration for [Antigravity](https://antigravity.google/docs/faq), though some users have reported account blocks when using it through external tools — avoid using an account you cannot afford to lose.
  - **xAI** documents external integration in the [Grok developer docs](https://docs.grok.com/build/overview).
  - An **API key** is always explicitly intended for third-party app use.

## Testing your setup

Open **Settings → AI**, select your provider and model, and click **Test model**. Omargo sends a single synthetic test image containing three buttons (nothing from your desktop) and checks that the model can see the image and press the right button.
