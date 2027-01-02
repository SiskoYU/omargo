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
- **Where your mouse was** when you asked, so you can point at something and say *"this"*. A model on your PC only gets that with a short request.
- **Your custom instructions** and **desktop shortcut descriptions**.
- **For subscriptions and API keys only:** your list of installed app names (excluding private apps) and off-screen controls on web pages so the AI doesn't need to scroll blindly.
- **For the optional [quick help](#quick-help-with-simple-requests):** with Gemini or Jev your request goes to Google or TypeSafe too, and with the quick look turned on, pictures of your screen go to Google. With the model on this PC nothing leaves it.
- **Voice audio (Codex only, optional):** When **Settings → Privacy → What understands your voice** is set to **The AI**, Codex receives raw voice audio for better recognition of names, accents, and mixed languages. With every other provider, speech is written down on your PC first, by [Voxtype or Omarchy](#what-writes-down-what-you-say).

### While you start typing or listening (pre-warming)

To keep responses snappy, Omargo warms up the connection as soon as you type the first character or open the microphone. **Neither your typed text nor any screenshot is sent until you submit a request.** A request you say aloud can begin [before you have finished it](#while-you-still-talk).

| Provider | What happens during pre-warm |
|---|---|
| **Ollama on this PC** | Loads the selected model into memory (`keep_alive: 30m`) and has it read Omargo's system prompt (including your instructions and shortcuts) with `"Hi"`, so a new task starts seconds sooner. Also shortly after you start over |
| **Other local servers on this PC** | Sends Omargo's system prompt (including your instructions and shortcuts) with `"Hi"` (`max_tokens: 1`) so the model is loaded and primed |
| **Remote servers, ChatGPT, and API keys** | Opens the TCP/TLS connection only — no HTTP payload is sent. With a ChatGPT plan it also renews your sign-in with OpenAI when that has run out |
| **Codex, Claude Code, Antigravity, Grok** | Starts the local CLI session with Omargo's system prompt (your instructions, shortcuts, and app names) and tools so it is ready when you submit |

### While you still talk

With a longer spoken request your AI can begin before you have said all of it. It then gets what you have said so far with the screenshot and the rest of [what a request sends](#when-you-send-a-request), and each new part as you say it.

- **When:** After about 40 letters, and once you have gone on to the next part, as in *"open a new mail to Anna and write…"*. Only for what is plainly meant for Omargo: you hold the shortcut down, you say its name, Omargo has already begun with the first part itself, you go on within 20 seconds after its last task, or [quick help](#quick-help-with-simple-requests) is at least 70% certain that it is an instruction. When Omargo is still busy with the task before, it begins as soon as that is done.
- **What waits until you are done:** Sending, deleting, paying, installing, signing in, closing, and changing Omargo's own settings. After *"no, wait"* everything waits. With the shortcut held down every step waits until you let go.
- **What it costs:** Now and then an extra question to your AI. Turn off **Begin while you still talk** in **Settings → General** if you don't want that. It never happens with a model on this PC.

## Quick help with simple requests

Optional, and off until you turn it on in **Settings → AI**. It works beside any AI, for requests that Omargo doesn't recognize by itself and for what you say during a task.

| | Gemini Decision | Jev | On this PC |
|---|---|---|---|
| **Company** | Google | TypeSafe | None: it runs in your own [Ollama](https://ollama.com) |
| **Model** | `gemini-decision-2` | `jev-preview` | [`d3:4b`](https://ollama.com/library/d3) |
| **What you need** | A key from [Google AI Studio](https://aistudio.google.com/apikey) | A key from the [TypeSafe console](https://console.typesafe.ai/keys) | [A large graphics card](#a-decision-model-on-this-pc) and a download of 5.8 GB |
| **Where it goes** | `generativelanguage.googleapis.com` | `api.typesafe.ai` | Stays on your PC |

- **What it gets:** What you said or typed (up to 120 characters), or the first part of a longer request while you still talk. Also the names of the apps in your launcher, and the names of the open apps with their workspaces. No window titles, no private apps, and no pictures unless you turn on the [quick look](#quick-look-at-the-screen). While Omargo listens it also gets what you say to somebody else, as your AI does.
- **What it can do:** Pick from a list: open an app, go to a workspace or window, move a window to a workspace, or close one. Closing asks first if you have that turned on. Below 75% certainty (90% for closing), or without an answer within a second, your AI handles the request. It does too when Omargo overheard it and it isn't at least 90% certain that it was meant for Omargo.
- **While you still talk:** It opens an app or goes somewhere, such as at *"get my notes up and write down that…"*. For anything else it tells whether your AI [can begin already](#while-you-still-talk).
- **What you say during a task:** It gets the task and what you said, and tells whether that is a correction (*"the temperatures go in column C"*), more work, a stop, a question about how far it is, or something for somebody else. A correction holds the steps that were still lined up, also when it doesn't begin with *"no"*. *"How far are you?"* is answered by Omargo itself, while your AI works on. Below 70% certainty (90% for a stop, for how far it is, and for somebody else; 65% and 75% with the model on this PC), or without an answer within 0.6 seconds, your AI gets it as before. *"Stop"* and *"wait"* never wait for this. In a test on 1 January 2027 with 41 made-up remarks in English and Dutch, Gemini Decision sorted 39 as meant, Jev 38, and the model on this PC 33. The rest was left to the AI, and none went wrong.
- **When an app asks you something:** What the button is called, *"don't save"*, *"yes"* or *"cancel"* needs no AI at all. Other words, such as *"I don't need those changes"*, can be matched to one of the buttons, by the model on this PC or by Gemini with the quick look turned on. Below 90% certainty (60% with the one on this PC) your AI gets it. In a test on 1 January 2027 with 25 made-up answers Gemini picked the right one, or rightly none, 23 times in about 0.1 s, and the model on this PC 21 times. The rest went to the AI, and neither picked a wrong button.
- **Testing the key:** **Test** asks for a made-up workspace, with nothing of yours in it, and shows how long the answer took. It also runs when you save a key.

Measured on 31 December 2026 from a PC in Europe, one try each, with 94 made-up requests in English and Dutch, 60 apps and five open windows. 43 were one simple thing (Omargo knew two of those by itself), and 51 were for the AI, such as *"Open a new tab in Firefox"*:

| | Gemini Decision | Jev (`jev-preview`) | Jev (`jev-latest`) |
|---|---:|---:|---:|
| Did the right thing at once | 36 / 41 | 36 / 41 | 27 / 41 |
| Left a simple thing to the AI | 5 | 5 | 14 |
| Did something wrong | 0 | 0 | 0 |
| Answer time (median / 95%) | 0.12 / 0.20 s | 0.14 / 0.24 s | 0.14 / 0.22 s |

### A decision model on this PC

For a PC with room on its graphics card for two models: your AI for the hard part, and a small one beside it that only picks from a list. With an AI on your PC that keeps everything on it.

Choose **On this PC** under **Quick help with simple requests**. Omargo then tells you what is missing, downloads [d3](https://ollama.com/library/d3) through your Ollama when you press the button (5.8 GB, Apache 2.0 license), and tries it out.

- **What it takes:** Ollama 0.40.9 or newer and about 7.3 GB of memory on the graphics card, on top of what your AI takes if that runs on the same card. With an AI of 9 billion parameters that means a card of 16 GB or more. With a plan or an API key d3 has the card to itself: think of 10 GB or more, and 8 GB may just do.
- **Omargo goes by what comes of it, not by a list of cards.** It loads your AI and then d3 beside it, looks whether there is room for both, and then whether d3 picks an app from a made-up list of 62 within a second. Only then it is used. Otherwise it says why, and your AI does everything as before. It is tried again when you choose another AI, when d3 has an update, or when you press **Try again**.
- **Your AI goes first.** It is loaded first, and when there is no longer room for both, such as next to a game, d3 makes way until you start Omargo again. Of an AI in another program than Ollama, such as LM Studio, Omargo can only see what room it leaves. It gets a head start of ten seconds there.
- **It is asked in steps:** What kind of thing it is, then which app or window, and then whether that is all you asked for. That last question keeps *"install Krita"* from only opening Krita. Each answer takes at least 70% certainty, and the last one 80%.
- **What it doesn't do:** Look at your screen. That was too slow, and not certain enough, in our tests.

With the same 94 made-up requests as [above](#quick-help-with-simple-requests), on 2 January 2027, it did 22 of the 41 simple things at once, left the others to the AI, and did nothing wrong. With 42 new ones, that we made after that and that are harder, it was 10 of 20, and again nothing wrong. That is less than the two on the internet do, so your AI gets more to do. It is better in English (28 of 43) than in Dutch (4 of 18). We could only try it on a card of 6 GB, where it doesn't fit, so we can't say yet how quick it is on a large one. Omargo tells you that when it tries it out.

### Quick look at the screen

A second switch, for Gemini only, also off until you turn it on. It checks whether your task is done, or whether the page or window that Omargo waits for is there. It doesn't decide what to do. At most it picks which button a step of your AI means.

- **What it gets:** A picture of your screen (or the active window only, as set in **Settings → Privacy**) with private apps blacked out, what you asked, what you asked in the five minutes before, and the steps Omargo took, such as *Click "Mail"*. Typed text isn't in those steps, but the picture shows whatever is on your screen. While waiting it gets at most a few new pictures per second, only when something changed. When an app asks something, such as whether to save, and you answer in words of your own, it gets that question and the names of the buttons. And when a step of your AI names something to click that isn't there by exactly that name, it gets the names of what can be clicked in that window. Nothing is sent while the screen is locked. [Google says](https://aistudio.google.com/docs/models/gemini-decision-2#pricing) it uses what it gets with a key without billing to improve its products, and not with a paid one.
- **After a task:** It looks at the same moment as your AI. With at least 90% certainty (80% when the window that Omargo was in has closed, since there is nothing left to see), and nothing to tell you, you get your PC back while your AI finishes its answer. When your AI wants to do more, Omargo goes on, or asks first if you are busy.
- **When a part isn't right:** It looks at each part of what you asked, such as *put a temperature for each in column B*. A cloud AI isn't held up by that, but looks its work over once more when a part seems wrong. An AI on your PC gets the picture together with what seems wrong, usually within half a second, and after one and a half at the most. If it still says that it is done, Omargo has it go on once. If that doesn't help either, or it makes the same mistake three times, you hear which part doesn't look right. And when you ask an AI on your PC *is that correct?*, Omargo asks Gemini as well, and says so when the two don't agree.
- **While waiting:** With at least 95% certainty the wait at the end of a series of steps stops.

Measured on 31 December 2026 through Omargo's own code with pictures of made-up screens, twice, with the same outcome:

| | After a task | While waiting |
|---|---:|---:|
| Saw that it was done, or there | 28 / 38 | 21 / 24 |
| Left it to the AI, or waited on | 10 | 3 |
| Said so when it wasn't | 0 / 71 | 0 / 22 |
| Answer time (median / 90%) | 0.3 / 0.5 s | 0.3 / 0.5 s |

And on 1 January 2027, with the same pictures and 28 requests about made-up spreadsheets. In 7 of those all was right:

| | Spreadsheets | Other screens |
|---|---:|---:|
| Saw that a part wasn't right | 20 / 21 | 46 / 71 |
| Said so when all was right | 0 / 7 | 1 / 38 |

It doesn't add up numbers: a wrong total is what it missed.

The certainty limits were chosen with these same drawn screens, so expect somewhat less on real ones.

## What writes down what you say

Unless Codex gets the sound itself, something on your PC turns what you say into text. Omargo uses what is there, and **Settings → General → Check my setup** tells you what that is, what is missing, and what to run for it.

| | Comes with | Languages | Download |
|---|---|---|---|
| **Voxtype** | `omarchy install dictation voxtype` on Omarchy 4.6, or `voxtype-bin` from the AUR | As its model | By Voxtype |
| **Whisper Small**, **Whisper Large v3 Turbo** | Voxtype, and then a button in Settings | About 100 | 488 MB, 1.6 GB |
| **Parakeet v3** | Voxtype, and then a button in Settings. Needs no graphics card | 25, European | 740 MB |
| **Omarchy** | Omarchy's own dictation: `omarchy pkg add omarchy-speech`. Needs no graphics card, and no Voxtype | 14 | With the package |

Omarchy [leaves Voxtype out](https://github.com/omacom/omarchy/pull/26032) from its next version on, and has a speech recognition of its own instead. Omargo takes that one when Voxtype isn't there, or when you choose it under **How well it understands you**.

Measured with the same 35 spoken requests (one speaker, English) on a Ryzen 5 3600 with a GTX 1660 Ti:

| | Words wrong | A sentence takes | On |
|---|---:|---:|---|
| Omarchy | 3.9% | 0.4 s | processor |
| Whisper Small | 4.9% | 0.4 s | graphics card |
| Whisper Small | 4.9% | 4.4 s | processor |
| Parakeet v3 | 5.2% | 0.6 s | processor |

One voice says little about yours, and other languages than English weren't measured. Omarchy's was measured with its library and model as we built them ourselves, not with its finished package.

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

Open **Settings → AI**, select your provider and model, and click **Test model**. Nothing from your desktop is sent. The card names the model that is tested, also when you haven't picked one yourself.

- **Subscriptions and API keys** get what a real request has: Omargo's instructions, all of its tools, and a made-up window with a list of its controls. The model has to press the button of a certain color, which is only visible in the picture, and then click something that isn't in the list. The time counts until it begins. Starting the CLI behind it is shown separately, since Omargo normally does that before you ask.
- **Models on your own server** get one synthetic image with three buttons and a short question. **Find the best settings** measures their speed.

### Comparing your AIs

**Settings → AI → Compare your AIs** gives every model you tick the same eight made-up requests, one model at a time:

- four in a made-up music app: press a named button, type a word in the search field, press the button that does what you describe, and circle the right one;
- two for a button of a certain color, which the list of controls doesn't mention;
- two for something that is only in the picture.

Subscriptions and API keys get them in one conversation with the CLI started beforehand, as in real use. A model on your own server gets each request separately, in the short form Omargo uses for those.

| Result | What it means |
|---|---|
| **Seconds** | Until the model begins to do something: the median of all requests, with the quickest and slowest below it |
| **Whole request** | Until the model has said that it is done. In real use, the time your apps need comes on top |
| **Right** | The first six requests |
| **Places in the picture** | The last two. A model that takes much longer for these shows that time too. You notice it in apps that don't name their controls |

These requests are easy, so they don't show how smart a model is with harder work. Speed also changes through the day, and a few tenths of a second mean little. Try the best two with work of your own.

A comparison counts towards your plan like eight small requests per model, and with an API key you pay for them. The results stay on your PC in `~/.local/state/omargo/speed.json` (model names and figures only) until you press **Clear**.
