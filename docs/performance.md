# How fast is Omargo?

Measured on 29 December 2026 with version 0.1.0, a release build with GCC 16, on a desktop PC with a Ryzen 5 3600 and a GTX 1660 Ti, in a Hyprland 0.57.2 of its own without a real monitor, next to other programs. What was measured on the day before is marked with it. The number is the middle one of all tries, with the fastest and the slowest behind it.

## Omargo itself

For these the AI is a stand-in on the same PC that answers at once, so this is what Omargo adds to the time a model takes. The last two include looking at the screen, moving the mouse there at a speed you can follow, checking the button again right before the click, and reporting back.

| | Time | Tries |
|---|---|---|
| Start, until it answers | 339 ms (328 to 783) | 5 |
| Shortcut, until the command bar is on the screen | 3 ms (3 to 54) | 10 |
| And until the other windows have made room for it | 4 ms (3 to 55) | 10 |
| "Go to workspace 1", without AI | 121 ms (98 to 209) | 10 |
| A question, answered in the command bar | 79 ms (74 to 460) | 10 |
| "Where is New note", until the circle is there | 100 ms (78 to 109) | 10 |
| "Use New note", pressed by the AI, from the request to the report | 365 ms (335 to 390) | 10 |
| "Press New note", the same without AI | 206 ms (189 to 234) | 10 |

The command bar is that quick because Omargo draws it once, unseen, when it starts. This is with **While you hold the shortcut** in Settings. When the shortcut turns listening on and off, a tap counts when you let go of the key, since until then it can still become holding it: after 280 ms it does.

The room is there when Hyprland gives it to the windows. Its own animation, and what an app needs to draw itself again, come after that.

| At rest, in 15 seconds | Processor time | Wake-ups |
|---|---|---|
| Closed | 0 ms | 1 |
| Open | 0 ms | 1 |

It uses 186 MB of memory that it shares with nothing else after everything above. Opening and closing the command bar 100 times took it from 113 to 115 MB, and 25 ms each time, of which nearly all is starting the command that asks for it. The program is 5.8 MB.

## Names it has learned

On 28 December.

"Open the walk", for an app with another name, with the same stand-in:

| | Time |
|---|---|
| The first time, worked out by the AI | 1640 ms |
| After that, without AI | 144 to 267 ms |

With a real model the first time takes as long as the model needs, and the times after it stay the same.

## Fast mode with a ChatGPT plan

On 28 December.

One whole turn through Codex 0.180.0: a request with a picture, one step with a new picture, and the closing words. Three tries for each, so take it as an indication.

| Model | Standard | Fast |
|---|---|---|
| gpt-6.1-terra | 5.3 s | 4.1 s |
| gpt-6.2-sol | 6.5 s | 4.6 s |
| gpt-6-luna | 4.4 s | 3.9 s |

It uses up the plan 2 to 2.5 times as quickly, so it is off until you turn it on.

## A whole task with a real AI

On 28 December.

Through Codex with a ChatGPT plan, standard speed, in the model Omargo picks by itself. One try each.

| | First thing you see happen | Finished |
|---|---|---|
| "Search for tea" (in Dutch): fills in the field, presses Search, says what came of it | 2.9 s | 6.3 s |
| "Search for coffee instead": four steps | 3.7 s | 6.5 s |
| A question about the page in front | | 2.2 s |

Almost all of that is the model.

## What wasn't measured

API keys, laptops, and other graphics drivers. Local models have [a page of their own](local-models.md).

## Do it again

In a Hyprland you can spare, such as one nested in a window, with your own Omargo quit:

```bash
tests/live/scripted_ai.py &
tests/live/measure.py build/omargo "New note"
```

Set your own server in Omargo's settings to `http://127.0.0.1:8765/v1` first, and use the name of a button in the window in front instead of `New note`. Without a name it measures only what needs no AI.

To see what opening something again and again does to the memory, give one word instead. It opens and closes only that, 100 times, and tells the memory before, halfway and after:

```bash
tests/live/measure.py build/omargo strip
tests/live/measure.py build/omargo settings
tests/live/measure.py build/omargo sidebar
```

The first says apart from that how long it takes until the other windows have the place that the strip leaves them. That is when Hyprland has given it to them: its own animation, and what an app needs to draw itself again, come after it. With another choice than the strip in Settings it is the small panel that opens, and no window moves. The last presses the button for it in the strip, which takes `python-gobject`.
