# How fast is Omargo?

Measured on 27 December 2026 with version 0.1.0, a release build with GCC 16, on a desktop PC with a Ryzen 5 3600 and a GTX 1660 Ti, in a Hyprland 0.57.2 of its own next to other programs. The number is the middle one of all tries, with the fastest and the slowest behind it.

## Omargo itself

For these the AI is a stand-in on the same PC that answers at once, so this is what Omargo adds to the time a model takes. `press` includes looking at the screen, moving the mouse there at a speed you can follow, checking the button again right before the click, and reporting back.

| | Time | Tries |
|---|---|---|
| Start, until it answers | 293 ms (282 to 320) | 5 |
| Shortcut, until the panel is on the screen | 2 ms (2 to 4) | 10 |
| "Go to workspace 1", without AI | 142 ms (140 to 190) | 10 |
| A question, answered in the panel | 142 ms (95 to 160) | 10 |
| "Where is Undo", until the circle is there | 192 ms (144 to 316) | 10 |
| "Press Undo", from the request to the report | 640 ms (587 to 681) | 10 |

The panel is that quick because Omargo draws it once, unseen, when it starts.

| At rest, in 15 seconds | Processor time | Wake-ups |
|---|---|---|
| Panel closed | 0 ms | 0 |
| Panel open | 0 ms | 0 |

It uses 112 MB of memory that it shares with nothing else. The program is 3.3 MB.

## Names it has learned

"Open the walk", for an app with another name, with the same stand-in:

| | Time |
|---|---|
| The first time, worked out by the AI | 1640 ms |
| After that, without AI | 144 to 267 ms |

With a real model the first time takes as long as the model needs, and the times after it stay the same.

## Fast mode with a ChatGPT plan

One whole turn through Codex 0.180.0: a request with a picture, one step with a new picture, and the closing words. Three tries for each, so take it as an indication.

| Model | Standard | Fast |
|---|---|---|
| gpt-6.1-terra | 5.3 s | 4.1 s |
| gpt-6.2-sol | 6.5 s | 4.6 s |
| gpt-6-luna | 4.4 s | 3.9 s |

It uses up the plan 2 to 2.5 times as quickly, so it is off until you turn it on.

## A whole task with a real AI

Through Codex with a ChatGPT plan, standard speed, in the model Omargo picks by itself. One try each.

| | First thing you see happen | Finished |
|---|---|---|
| "Search for tea" (in Dutch): fills in the field, presses Search, says what came of it | 2.9 s | 6.3 s |
| "Search for coffee instead": four steps | 3.7 s | 6.5 s |
| A question about the page in front | | 2.2 s |

Almost all of that is the model.

## What wasn't measured

Local models, API keys, laptops, and other graphics drivers.

## Do it again

In a Hyprland you can spare, such as one nested in a window, with your own Omargo quit:

```bash
tests/live/scripted_ai.py &
tests/live/measure.py build/omargo Undo
```

Set your own server in Omargo's settings to `http://127.0.0.1:8765/v1` first, and use the name of a button in the window in front instead of `Undo`. Without a name it measures only what needs no AI.
