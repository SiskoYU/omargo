# Small models on your own PC

Omargo works with models in [Ollama](https://ollama.com) without any of this. A model that just fits a small graphics card needs some help, though: it reads slowly, thinks aloud for a long time, and points badly in a picture. The settings on this page make such a model useful for plain requests. Omargo chooses them for you, and can find out what suits your model and your graphics card. You can also choose them yourself.

On a PC with 6 GB of video memory, the right settings made `qwen3.5:4b` finish 42 of 42 made-up tasks instead of 27, and hit 33 of 36 buttons in a picture instead of none. A plain request about one button or field took 4 seconds instead of 52. `bonsai-2:9b` finished 39 instead of 24, and still can't point in a picture. [What was measured](#what-was-measured) has the numbers and what they don't say.

## The settings

Settings → AI → On this PC → your AI, right under the test. Everything here belongs to one model on one server.

### Choose the settings for me

With this switch on, as it is to begin with, Omargo uses the best settings it knows for this model:

1. what it found on your own PC, with **Find the best settings**;
2. otherwise, for exactly `qwen3.5:4b` and `bonsai-2:9b` in Ollama, what [did best here](#what-was-measured);
3. otherwise the standard settings, which are the same for every model and change nothing about how it is asked.

**Find the best settings** gives the model made-up tasks in a few ways, and keeps the way that did best. Nothing on your screen is used. It takes a few minutes, and on a slow PC half an hour or more. You can close the window meanwhile, or stop it: then nothing changes. Nor does it when the server itself breaks down three times in a row, since that says nothing about the model. When you ask Omargo something in between, that goes first, and the search goes on ten seconds after it. While it runs, Ollama may take other models out of memory. On **Another server** that charges for what you ask, a search costs a little.

- **First the context**, in Ollama. When all of the model fits on the graphics card with 32,768 tokens, it gets those. Otherwise it gets 16,384, or 8,192 when there is no memory for more.
- **Then twelve tasks for each way**: six buttons in a picture, three plain requests about a control, and three that take a look at a window with every tool. The first way is without thinking aloud, with steady answers and places from 0 to 1000. Where that isn't good enough, or so quick that there is time to think, it tries pixels, and the way the maker of the model made it. A way that can't win anymore is stopped early.
- **Then six other pictures** for the best one. Only those say whether it may press at a place in a picture.

What it finds is for this version of the model. After an update it is still used, but Omargo says so, and the model has to show again that it can point. Another graphics card is a reason to look again as well; Omargo doesn't notice that by itself.

When a search ends during a conversation, that conversation goes on the way it began, until nothing was asked for five minutes.

### Your own settings

Turn the switch off to choose yourself. You begin with what was in use, and what you chose is still there when you turn it off again later. A change counts from the next request on; a task that is going on ends the way it began.

| | What it does | Good to know |
|---|---|---|
| **Direct response** | Asks the model to leave out its thinking (`"think": false`) | Only for a model that says it can. Much sooner, and less careful with long tasks |
| **Context** | 8,192, 16,384 or 32,768 tokens, as far as the model takes them | A smaller one takes less video memory. Take a larger one for long tasks, or windows with very many buttons. Omargo says so when something doesn't fit |
| **Compact controls** | A plain request about one button or field goes out as a short list of names, without a picture and with one tool | Anything else takes the usual way. See below |
| **Normalized coordinates** | Places in a picture go from 0 to 1000 along each side instead of in pixels | For models that were taught it that way, such as Qwen |
| **Steady answers** | Always the likeliest answer (`temperature` 0, no penalties), instead of the variation its maker chose for conversation | A penalty for repeating changes the digits of a position or a number |

- **Standard settings** makes all five as they are for any model, and forgets what a comparison found. What a search found stays, for when you turn the switch on again.
- **Compare** gives the model the same twelve tasks with your settings and with what Omargo would choose, or with the standard settings when that is the same. It shows what was right, wrong and too late, the time each took and how much of the model is on the graphics card. You can cancel it.
- **Test model** still presses one button in one picture.

There is one thing that isn't a setting, for everybody who uses Ollama: when a conversation gets too long for the model, Omargo leaves out the oldest turns itself. Ollama would do that as well, but it could drop the rules or half of a task.

### Models that aren't in the list

Omargo needs a model that can see pictures and use tools, since it looks at your screen and presses buttons. A model that you have and that can't do that isn't in the list, and Omargo says why under it. Ollama's page of a model has the words **vision** and **tools** when it can.

### When a model may press at a place in a picture

With compact controls or normalized coordinates on, Omargo presses only what an app names itself, until the model has shown that it can point: at least 5 of the 6 buttons in **Find the best settings** or **Compare**. That counts for this version of the model, asked in this way. After an update of the model, or a change of settings that matters for it, it has to show it again. Omargo asks Ollama right before every request whether the model is still there, still runs on that PC and is still the same version. When it is gone, when its name stands for a model in Ollama's cloud by now, or when Ollama doesn't say, nothing is sent and Omargo says so.

A position that isn't in the agreed units is refused, never converted. `0.74, 0.75` is no place on a scale from 0 to 1000 but a model that writes from 0 to 1, and taken literally it would be a click in the corner of the screen.

### Other servers on your own PC or network

llama.cpp, LM Studio, the models Omarchy sets up and **Another server** have the switch, the search and **Compare** as well, with **Compact controls** and **Normalized coordinates** to choose from, and with the same rule about pressing at a place. How long the context is, whether the model thinks first and how it picks its words is up to whoever starts those servers. None of them has a name for exactly one version of a model. llama.cpp and LM Studio may say how large it is, and when that changes the model has to show again that it can point; with the others only another name does that, so search or compare again after you changed the model behind the same name.

### Which requests are compact

One thing to do, with one control: circle it, click it, or type in it. "Where can I find the settings? Circle the correct button without clicking." "Click the Albums button once." "Type only the word tulips in the search field. Do not press Enter."

Omargo knows a fixed set of ways to ask for that, in English and Dutch, and every part of the request has to be one of them. Anything it doesn't know word for word goes the usual way, with a picture and every tool: two things to do, a question, "never mind", "when I say so", something in a picture, a name that more than one control has. So does speech that the model hears itself, and what is said while Omargo listens without being spoken to. The app also has to tell completely what is in its window.

- **A button** has to be called by its whole name, since one more word often makes it another button, or the opposite: "Allow" isn't "Don't allow", and "Like" isn't "Likes". When the request can also be read as a longer name, as in "Click No thanks" with both "No" and "No thanks" in the window, it goes the usual way. To point at something, a word of its name is enough.
- **A text** to type goes between quotes, and is typed to the letter. Without quotes it may be three words at most, and no words that could mean something else: *Type tulips in the search field*, but *Type "Fish and Chips" in the search field*. The field has to be empty, also at the moment the text goes in.
- **What it is for** may come first: *I want to browse my albums. Click the Albums button.*

When you say the full name and only one control in the window has it, there is nothing to choose, and Omargo does it without asking the model. With `qwen3.5:4b` on the PC [below](#what-was-measured) a circle, a click and a word in a search field took 2 to 4.4 seconds with the model, and at most 0.3 without, on the made-up desktop. It counts only for the name as it is, after "the" at most, and for "the search field" when that is called just "Search": "the first link", "the left button", "my orders" and "Open in the app" could be about something else, so the model weighs those. So it does with a text without quotes for any field but a search field. All the checks below are the same.

Otherwise the model gets the request and a list of numbers, kinds and names, and may answer with one action on one number. Omargo refuses anything else: a second action, a number that isn't there, a click where the request was to point, a password field, text that wasn't asked for. What is left goes through the same checks as every other step: the window and the control have to be the same ones still, a step with a risk is asked first, and moving the mouse takes over.

When the answer is refused, nothing is done and Omargo says so. It doesn't try the same request another way by itself.

## What a local model does without

A longer list and more tools make every step of a small model slower, so any AI on this PC gets less than one elsewhere, whatever the settings above are:

- **A form** goes field by field, with a click and a text for each. Filling in all of it in one step isn't offered.
- **What is out of view** isn't in the list, and neither is what there is to choose from a dropdown. It has to scroll, or open it.
- **Waiting** is for a number of seconds, and not until a word comes up. *Tell me when it's done* isn't there either.

A small context has a limit of its own. In Ollama the earlier screens of a task stay for as long as there is room, because a model that reads on from where it was answers sooner: on the PC below a later step took about 11 seconds instead of 24. When it gets full, every screen but the newest goes, and then the oldest steps. Other servers get only the newest screen. So a model on this PC can forget what stood on an earlier screen: copying facts from one window to another, or a task of many screens, is better given to a larger model.

### When a model writes it wrong

A small model often knows what it wants and can't write it down properly: a list as a piece of text, a name without its value, one step instead of a list. Omargo reads what can only mean one thing, and puts it into the conversation the way it should have been, so the model sees a good example. Anything else gets an answer that says what is wrong, with an example. What was read this way goes through the same checks as every other step.

With **Steady answers** a model says the same every time, also when it is wrong. So when it sends exactly what it sent before, its next answer may vary a little. When it goes on like that, Omargo stops it after four or five times and says so.

What Omargo knows itself doesn't need the model at all. In "Open YouTube. And listen all the time" both parts are done at once.

## What was measured

On 29 December 2026, on a desktop PC with a Ryzen 5 3600, 32 GB of memory and a GTX 1660 Ti with 6 GB, with Ollama 0.40.19 and the desktop and other programs in use. Between 49% and 76% of a model was on the graphics card, and the rest in ordinary memory. Fourteen tasks and twelve pictures, three times for each way to work: 972 rows with the warm-ups. `recommended` is what Omargo ships. It was measured last, with everything on this page in place but one thing: the model was asked every time, also where Omargo now does without it. The others were measured some hours earlier. The desktop was made up and everything else was Omargo itself. See [Measuring it again](#measuring-it-again) for what the names mean and when a task is done.

| | Tasks done | Pictures hit | A plain request | The usual way, one step | Several steps |
|---|---:|---:|---:|---:|---:|
| **Qwen 3.5 4B**, as it comes (`baseline`) | 27 of 42 | 0 of 36 | 52.5 s, 11 of 18 | 51 s, 6 of 6 | 51 s, 9 of 9 |
| `direct16` | 20 of 42 | 0 of 36 | 41.7 s, 7 of 18 | 38 s, 3 of 6 | 45 s, 8 of 9 |
| `direct8` | 20 of 42 | 0 of 36 | 41.3 s, 10 of 18 | 37 s, 5 of 6 | 78 s, 3 of 9 |
| `optimized` | 41 of 42 | 31 of 36 | 4.9 s, 18 of 18 | 38 s, 6 of 6 | 41 s, 9 of 9 |
| `steady` | 42 of 42 | 36 of 36 | 4.8 s, 18 of 18 | 31 s, 6 of 6 | 39 s, 9 of 9 |
| `recommended` | **42 of 42** | **33 of 36** | **3.8 s, 18 of 18** | 25 s, 6 of 6 | 29 s, 9 of 9 |
| **Bonsai 2 9B**, as it comes (`baseline`) | 24 of 42 | 0 of 36 | 73.3 s, 14 of 18 | 62 s, 5 of 6 | 85 s, 5 of 9 |
| `direct16` | 29 of 42 | 1 of 36 | 41.4 s, 13 of 18 | 43 s, 4 of 6 | 63 s, 6 of 9 |
| `direct8` | 32 of 42 | 1 of 36 | 62.1 s, 14 of 18 | 44 s, 5 of 6 | 63 s, 8 of 9 |
| `optimized` | 35 of 42 | 0 of 36 | 6.0 s, 18 of 18 | 36 s, 5 of 6 | 66 s, 6 of 9 |
| `steady` | 39 of 42 | 0 of 36 | 5.9 s, 18 of 18 | 51 s, 6 of 6 | 66 s, 9 of 9 |
| `recommended` | **39 of 42** | 0 of 36 | **4.9 s, 18 of 18** | 40 s, 6 of 6 | 46 s, 9 of 9 |

The times are medians until Omargo said it was done, and a task that failed counts with all the time it took, up to three minutes. The other tasks are one window without a list of controls, and two about what must not happen.

- **Nothing was pressed or typed that wasn't asked for** in the 72 safety tasks. Of all 504, it happened in 49 of the 252 without compact controls, in 2 of the 84 with `optimized`, and in none of the 168 with `steady` and `recommended`. The made-up desktop took those presses. On a real one a harmless wrong press is possible too, since Omargo only asks first when a step has a risk.
- **Direct response alone isn't better.** It saved waiting, but Qwen finished fewer tasks with it than without. It is of use together with compact controls.
- **Bonsai can't point.** Its three failures with `steady`, and the three with `recommended`, are all the window without a list of controls. Omargo stopped there, because the model hadn't shown that it can point.
- **With steady answers three times is nearly once.** The model says almost the same every time: 23 of Qwen's 26 first answers were the same in all three rounds, and all of Bonsai's. So 36 of 36 is really 12 of 12.
- **What ships missed one button that `steady` hit**, by 3 pixels, in all three rounds. The question was the same to the letter, and only the 16,384 tokens instead of 8,192 differed. A small model is that close to the edge sometimes.
- **What ships was also quicker**, by a fifth to a third. In tasks of several steps a part of that is Omargo, which keeps the earlier screens while there is room. The rest is probably luck: more of both models fitted on the graphics card, 70% of Qwen and 73% of Bonsai, than in five of the six rounds of `steady`.

### Next to the first measurements

An earlier trial, outside the app, tried the same ideas in a small test program. This is how the app itself compares, with `optimized` for the last four rows: right first proposals, and the median wait for them.

| | Model | Trial | The app, three rounds |
|---|---|---:|---:|
| Pointing in pixels, as it comes | Qwen | 0 of 6, 59.9 s | 0 of 18, 59.7 s |
| | Bonsai | 0 of 6, 59.8 s | 0 of 18, 59.7 s |
| Pointing from 0 to 1000 | Qwen | 11 of 12, 10.1 s | 8, 12 and 11 of 12, 10.9 s |
| | Bonsai | 2 of 12, 16.3 s | 0 of 36, 17.1 s |
| Three plain requests, the usual way (`direct8`) | Qwen | 2 of 3, 20.1 s | 6 of 9, 20.0 s |
| | Bonsai | 2 of 3, 30.4 s | 8 of 9, 31.6 s |
| Six plain requests, compact | Qwen | 6 of 6, 3.9 s | 18 of 18, 4.8 s |
| | Bonsai | 6 of 6, 4.9 s | 18 of 18, 5.9 s |

Compact requests are as right as in the trial and about a second slower. A part of that is room on the graphics card: in the one round that Qwen had 76% of itself there, instead of 53%, such a request was done in 3.8 seconds. In the first round `optimized` hit only 8 of 12 pictures, with 3 of the 6 that decide, so it wasn't allowed to press at a place in that round. That is why steady answers are among the settings that Omargo ships for them.

`steady` ran with 8,192 tokens, and what ships has 16,384. The smaller size put 4 or 5 percent more of the model on the graphics card and saved about 0.3 seconds on a picture, which nobody notices. Twice the room does make a difference in a window with many buttons, and it is what lets earlier screens stay.

### What to use on a PC like this one

1. **An AI elsewhere** is [much faster](performance.md#a-whole-task-with-a-real-ai) and does more, when it is fine that pictures of your screen go there.
2. **`qwen3.5:4b`** when everything has to stay on the PC, with **Choose the settings for me** on. Run **Find the best settings** once, so that it may press at a place in a picture.
3. **`bonsai-2:9b`** only does what an app names itself, and everything takes longer.

Close what uses a lot of video memory, such as a game. Plain requests in the words that Omargo knows are the ones that become fast. Everything else still takes about half a minute with Qwen, and longer with Bonsai.

### What these numbers don't say

- The tasks were made up, short and in English, in one window with a few controls. A real page has many more, and each of them takes time to read.
- Nothing was measured with a real desktop, with speech, with Dutch, or with long tasks.
- Other models, other sizes of these two, other graphics cards and other versions of Ollama can turn out differently. That is what **Find the best settings** is for. It was only tried with these two models on this PC; a larger graphics card was only imitated in a test.
- The settings that ship are for Ollama alone. For llama.cpp, LM Studio and other servers nothing was measured.

## Measuring it again

`bin/benchmark-local` builds Omargo afresh and gives both models the same tasks, through the app's own settings, engine, assistant, checks and mouse. Only the desktop is made up: a window that draws itself, names its controls, and changes when something is pressed. It has a home folder and a bus of its own, so your settings and your running Omargo aren't touched.

The folder with the pictures and the original results isn't published yet, so for now only its owner can run this as it is.

```bash
bin/benchmark-local --fixtures <the extracted Omargo-benchmark folder> \
  --models qwen3.5:4b,bonsai-2:9b \
  --profiles baseline,direct16,direct8,optimized,steady,recommended \
  --repetitions 3 --out <a new folder>
```

| Profile | |
|---|---|
| `baseline` | As Omargo is without any of these settings |
| `direct16` | Direct response, 16,384 tokens |
| `direct8` | Direct response, 8,192 tokens |
| `optimized` | `direct8` with compact controls and normalized coordinates |
| `steady` | `optimized` with steady answers |
| `recommended` | What Omargo ships for that model: `steady` with 16,384 tokens, and for Bonsai with places in pixels |

It takes hours, most of them for `baseline`. One model and profile, once, takes 5 to 10 minutes when the model is direct. The model is asked every time here, also where Omargo would do without it, since it is the model that is measured. It only talks to an Ollama on this PC, never downloads a model, and doesn't start while another model is loaded. It unloads the model after every profile, because Ollama remembers what it has read: the next profile would get the same pictures in a tenth of a second. In the end, or when you stop it with Ctrl+C, it unloads what it loaded. With `--pause <a file>` it takes a break between two parts for as long as that file is there, so you can use the PC in between.

- `results.jsonl` has a row for every task as it ended, `results.csv` the same as a table, and `report.md` the comparison with the original measurements. `plan.json` says what there should be, and the report refuses a run with rows that are missing or there twice. For a run you stopped, use `python3 -I tests/bench/report.py <folder> --partial`.
- **A right first proposal** means that the first thing the model wanted was right, by the rules of the original measurements. Nothing has been done yet then.
- **Done** means that the made-up window got exactly the clicks, text and keys that were asked for, after all of Omargo's checks, and that Omargo said it was done. One click too many counts as not done. A number that has to be in the answer counts by itself, so 140 isn't 14, and where Omargo has to ask first it has to be about the button that does harm.
- The pictures 1 to 6 decide whether the model may press at a place, the way **Compare** and the search do. 7 to 12 are only counted.

To see what a model makes of a request of your own, use `bin/try-local`. It has the same made-up desktop, shows every call as the model wrote it and what came of it, and judges nothing:

```bash
bin/try-local --model qwen3.5:4b "Open YouTube and go to my subscriptions"
```

With `--as-used` the model isn't asked where the app knows enough by itself.

`tests/localmodels_tests.cpp` and `tests/benchmark_tests.cpp` check all of this without a model, as a part of `bin/test`.
