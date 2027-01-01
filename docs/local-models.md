# Local models on your PC

You can run Omargo completely offline with local models via [Ollama](https://ollama.com), [llama.cpp](https://github.com/ggml-org/llama.cpp), [LM Studio](https://lmstudio.ai), or Omarchy's model manager.

Small models that fit on a 6 GB GPU often struggle out of the box — they spend tens of seconds thinking aloud, overflow context, or miss UI coordinates. Omargo includes built-in tuning and an automatic benchmark that adapt how it prompts your model so small local models become fast and reliable for everyday requests.

## Recommended starting point

Omargo requires a model that supports both **vision** and **tool calling** (models missing either are filtered out in Settings with an explanation).

- **6 GB VRAM:** `ollama pull qwen3.5:4b`
- **8+ GB VRAM:** `ollama pull qwen3.5:9b` (or larger vision+tool models)

With **Choose the settings for me** enabled (the default), Omargo ships tuned settings for `qwen3.5:4b` and `bonsai-2:9b` in Ollama and can automatically find the best setup for any other model on your GPU.

### Impact of tuning on a 6 GB GPU

Measured on a desktop with a Ryzen 5 3600, 32 GB RAM, and a GTX 1660 Ti (6 GB VRAM) using Ollama across 42 synthetic desktop tasks and 36 button-pointing pictures:

| Model & setup | Tasks completed | Picture clicks hit | Plain single-control request (median) | Multi-step task (median) |
|---|---:|---:|---:|---:|
| **`qwen3.5:4b`** — default | 27 / 42 | 0 / 36 | 52.5 s | 51 s |
| **`qwen3.5:4b`** — Omargo tuned | **42 / 42** | **33 / 36** | **3.8 s** | **29 s** |
| **`bonsai-2:9b`** — default | 24 / 42 | 0 / 36 | 73.3 s | 85 s |
| **`bonsai-2:9b`** — Omargo tuned | **39 / 42** | 0 / 36 | **4.9 s** | **46 s** |

- `qwen3.5:4b` is the best local starting point on 6 GB VRAM: it handles both named controls and clicking visually inside images.
- `bonsai-2:9b` cannot point accurately inside images (its 3 missed tasks were windows without accessibility labels), so Omargo restricts it to named UI controls.
- Plain single-control requests where you give the exact name of a unique button (*"Click Albums"*) resolve locally in under 0.3 s without even calling the model.

> Close GPU-heavy apps (like games) when running local models so more of the model stays in VRAM.

## Automatic tuning

Open **Settings → AI → On this PC**, select your server, and look below **Test model**. All tuning settings are saved per model and per server.

When **Choose the settings for me** is on, Omargo uses:

1. The profile discovered on your hardware via **Find the best settings**, if you have run it.
2. Otherwise, shipped presets for `qwen3.5:4b` and `bonsai-2:9b` in Ollama.
3. Otherwise, standard settings.

Click **Find the best settings** to benchmark your model on synthetic tasks (nothing from your real screen is used):

- **Context sizing (Ollama):** Selects `32,768` tokens if the entire model fits in VRAM, otherwise `16,384` (falling back to `8,192` if memory is tight).
- **Strategy search:** Tests configurations across picture pointing, compact single-control requests, and full-window tasks, stopping losing configurations early.
- **Pointing certification:** Runs 6 fresh test pictures on the winning configuration to verify whether the model can reliably click arbitrary coordinates.

The search takes a few minutes on fast GPUs (longer on slow hardware). You can close Settings while it runs, and any real request you send to Omargo takes priority automatically. Re-run it after updating a model or upgrading your GPU.

## Manual tuning (`Your settings`)

Turn off **Choose the settings for me** to adjust settings individually. Changes apply starting from your next request.

| Setting | Available on | What it does |
|---|---|---|
| **Direct response** | Ollama (thinking models) | Disables long chain-of-thought output (`"think": false`). Much faster; slightly less thorough on complex multi-step tasks |
| **Context** | Ollama | Sets context size (`8,192`, `16,384`, or `32,768` tokens, capped by the model's limit). Larger contexts help on busy windows and multi-step tasks |
| **Compact controls** | All local servers | Sends simple single-control requests (click, circle, or type in one field) as a lightweight text list without a screenshot, or executes unambiguous exact matches locally |
| **Normalized coordinates** | All local servers | Uses `0–1000` normalized coordinates instead of pixels (dramatically improves pointing accuracy for models like Qwen) |
| **Steady answers** | Ollama | Uses `temperature: 0` with no repetition penalties so coordinates and numbers stay deterministic (temporarily relaxed if a model repeats itself) |

- **Compare** runs 12 synthetic tasks side by side against what Omargo would choose (or standard settings) and shows accuracy, speed, and VRAM fit.
- **Standard settings** resets all switches to defaults.

## Pointing safety check

Small local models often misclick when guessing coordinates in a raw screenshot. When **Compact controls** or **Normalized coordinates** are enabled (or when automatic tuning saw poor pointing), Omargo only allows the model to click controls exposed by the app's accessibility tree until the model passes at least **5 of 6** pointing checks in **Find the best settings** or **Compare**.

- Pointing approval is tied to the exact model version and coordinate-relevant settings.
- Before every Ollama request, Omargo verifies that the model is still present, unchanged, and running locally (not silently routed to Ollama's cloud).
- Out-of-range coordinates (such as `0–1` floats when `0–1000` was requested) are refused rather than guessed.

## Differences from cloud & subscription AIs

To keep prompts short and responses responsive, all providers in the **On this PC** group (including **Another server**) use a streamlined toolset:

- **Forms:** Filled field by field rather than in a single batch call.
- **Visible controls only:** Off-screen web controls and closed dropdown options are omitted — the model scrolls or opens dropdowns as needed.
- **Waiting:** Fixed-delay waits only (no conditional text waits or background *"tell me when it's done"* watching).
- **No self-review or AI settings changes:** Background self-checking (**Look over its own work**) and natural-language settings adjustments are disabled. Instant voice/text commands still work locally.
- **Instructions read ahead:** In Ollama the model reads Omargo's instructions while your PC is idle, so only your request and the screen are left when you ask. On the same PC a new task got its first word after 9.4 s in place of 17.4 s.
- **Smaller screenshots & context trimming:** Screenshots are capped at `1280 px` (vs. `1568 px` for cloud providers). When the app names its controls, or the model may not click by sight, half the size of your screen is enough, with at least `960 px` so text stays readable: with `qwen3.5:4b` on a GTX 1660 Ti that took 3.5 s to read in place of 5.9 s, and it read all 10 of 10 made-up texts right. Spreadsheets keep the larger one, as it has to see which row something is in. In Ollama, Omargo keeps earlier screenshots while they fit in context for faster KV-cache reuse, then trims old screenshots and turns safely without losing instructions. Other local servers receive only the latest screenshot.

## Trying a local model from the terminal

To inspect raw tool calls and behavior for a prompt against Omargo's synthetic test window without touching your desktop:

```bash
bin/try-local --model qwen3.5:4b "Open YouTube and go to my subscriptions"
```

Pass `--as-used` to include Omargo's instant local shortcuts where the model isn't needed.
