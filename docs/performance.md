# Performance & benchmarks

Omargo is written in native C++ and Qt Quick to add minimal overhead between your request and your desktop. All numbers below were measured on a desktop PC (Ryzen 5 3600, GTX 1660 Ti) running Hyprland 0.57.2 with a release build. Values are medians with min–max ranges.

## Omargo's own overhead

Measured with a local instant mock AI so timings reflect Omargo alone (screen capture, accessibility reading, smooth pointer movement, pre-click safety checks, and UI updates):

| Action | Median (min–max) | Runs |
|---|---:|---:|
| Cold start until ready | 339 ms (328–783) | 5 |
| Shortcut to Command Bar visible | **3 ms** (3–54) | 10 |
| Shortcut to tiled windows resized for Command Bar | **4 ms** (3–55) | 10 |
| *"Go to workspace 1"* (instant, no AI) | 121 ms (98–209) | 10 |
| Answer displayed in Command Bar | 79 ms (74–460) | 10 |
| *"Where is New note"* until circle appears | 100 ms (78–109) | 10 |
| *"Press New note"* (instant, no AI) | 206 ms (189–234) | 10 |
| AI-driven click (capture → glide → safety check → report) | 365 ms (335–390) | 10 |

- The Command Bar opens in ~3 ms because Omargo pre-renders its QML surface invisibly on startup. (When continuous listening is on, a tap triggers on key release so a 280 ms hold can switch to push-to-talk; in hold-to-talk mode it opens on press.)
- Window resize time reflects when Hyprland allocates space; Hyprland's own layout animation and app repaints follow afterward.

### Idle resource usage & footprint

| State (15-second window) | CPU time | Wake-ups |
|---|---:|---:|
| Panel closed | **0 ms** | 1 |
| Panel open | **0 ms** | 1 |

- **Binary size:** 5.8 MB
- **Memory:** ~113–186 MB private RSS (opening and closing the Command Bar 100 times moved RSS from 113 MB to 115 MB)

## Learned names

Once Omargo learns what a personal name opens (for example, *"Open my notes"*), repeat requests skip the AI completely:

| | Time |
|---|---|
| First time (resolved by AI) | Model latency + ~1.6 s |
| Subsequent times (local lookup, no AI) | **144–267 ms** |

## Real-world AI timings

### End-to-end tasks (Codex with ChatGPT plan, standard speed)

| Request | First visible action | Total time |
|---|---:|---:|
| Question about the current page | — | 2.2 s |
| *"Search for tea"* (type query, click Search, report back) | 2.9 s | 6.3 s |
| *"Search for coffee instead"* (4 steps) | 3.7 s | 6.5 s |

Almost all of the wait time is the AI model itself.

### Standard vs. Fast mode (ChatGPT / Codex)

One full turn (request + screenshot → one click + updated screenshot → reply), median of 3 runs via Codex:

| Model | Standard | Fast mode |
|---|---:|---:|
| `gpt-6.1-terra` | 5.3 s | 4.1 s |
| `gpt-6.2-sol` | 6.5 s | 4.6 s |
| `gpt-6-luna` | 4.4 s | 3.9 s |

Fast mode is off by default because it consumes plan quota 2–2.5× faster. For local GPU benchmarks, see [Local models](local-models.md).

## Reproducing these measurements

Run the benchmark scripts inside a disposable or nested Hyprland session (with your main Omargo instance stopped). Point **Another server** in Omargo's settings to `http://127.0.0.1:8765/v1` first:

```bash
tests/live/scripted_ai.py &
tests/live/measure.py build/omargo "New note"
```

Replace `"New note"` with any button label in the focused window (or omit it to benchmark only instant commands). To run 100-cycle memory and layout checks:

```bash
tests/live/measure.py build/omargo strip
tests/live/measure.py build/omargo settings
tests/live/measure.py build/omargo sidebar
```
