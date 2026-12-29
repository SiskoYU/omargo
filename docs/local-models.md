# Small models on your own PC

Omargo works with models in [Ollama](https://ollama.com) without any of this. A model that just fits a small graphics card needs some help, though: it reads slowly, thinks aloud for a long time, and points badly in a picture. The settings on this page make such a model useful for plain requests. They are all off until you turn them on, and as long as they are off Omargo asks a model what it always did, in the same way. There is one difference, for everybody who uses Ollama: when a conversation gets too long for the model, Omargo now leaves out the oldest turns itself. Until now Ollama did that, and it could drop the rules or half of a task.

How much they help two small models on a PC with 6 GB of video memory is being measured with this version. Until the numbers are here, take the settings as a careful start, and see with **Compare** what they do for yours.

## The settings

Settings → AI → On this PC → Ollama → **Performance & connection**. They belong to one model on one server, so another model starts as usual. A change counts from the next request on; a task that is going on ends the way it began.

| | What it does | Good to know |
|---|---|---|
| **Direct response** | Asks the model to leave out its thinking (`"think": false`) | Only for a model that says it can. Much sooner, and less careful with long tasks |
| **Context** | 8,192 or 16,384 tokens | The smaller one takes less video memory. Take the larger one for long tasks, or windows with very many buttons. Omargo says so when something doesn't fit |
| **Compact controls** | A plain request about one button or field goes out as a short list of names, without a picture and with one tool | Anything else takes the usual way. See below |
| **Normalized coordinates** | Places in a picture go from 0 to 1000 along each side instead of in pixels | For models that were taught it that way, such as Qwen |
| **Steady answers** | Always the likeliest answer (`temperature` 0, no penalties), instead of the variation its maker chose for conversation | A penalty for repeating changes the digits of a position or a number |

- **Use the measured settings** turns on what did best here for that model. For a model that wasn't measured it is **Use the small-model settings**, which is a careful guess.
- **Back to normal** makes everything as it was, and forgets what a comparison found.
- **Compare** gives the model nine made-up tasks as it is set now, and the same nine the other way: six buttons in a picture and three requests about a control. Nothing on your screen is used. It shows what was right, wrong and too late, the time each took and how much of the model is on the graphics card. You can cancel it.
- **Test model** still presses one button in one picture.

### When a model may press at a place in a picture

With compact controls or normalized coordinates on, Omargo presses only what an app names itself, until the model has shown that it can point: at least 5 of the 6 buttons in **Compare**. That counts for this version of the model, asked in this way. After an update of the model, or a change of settings that matters for it, it has to show it again. Omargo asks Ollama right before every request whether the model is still there, still runs on that PC and is still the same version. When it is gone, when its name stands for a model in Ollama's cloud by now, or when Ollama doesn't say, nothing is sent and Omargo says so.

A position that isn't in the agreed units is refused, never converted. `0.74, 0.75` is no place on a scale from 0 to 1000 but a model that writes from 0 to 1, and taken literally it would be a click in the corner of the screen.

### Other servers on your own PC or network

llama.cpp, LM Studio, the models Omarchy sets up and **Another server** have **Compact controls**, **Normalized coordinates** and **Compare** as well, with the same rule about pressing at a place. How long the context is, whether the model thinks first and how it picks its words is up to whoever starts those servers. None of them has a name for exactly one version of a model. llama.cpp and LM Studio may say how large it is, and when that changes the model has to show again that it can point; with the others only another name does that, so compare again after you changed the model behind the same name.

### Which requests are compact

One thing to do, with one control: circle it, click it, or type in it. "Where can I find the settings? Circle the correct button without clicking." "Click the Albums button once." "Type only the word tulips in the search field. Do not press Enter."

Omargo knows a fixed set of ways to ask for that, in English and Dutch, and every part of the request has to be one of them. Anything it doesn't know word for word goes the usual way, with a picture and every tool: two things to do, a question, "never mind", "when I say so", something in a picture, a name that more than one control has. So does speech that the model hears itself, and what is said while Omargo listens without being spoken to. The app also has to tell completely what is in its window.

- **A button** has to be called by its whole name, since one more word often makes it another button, or the opposite: "Allow" isn't "Don't allow", and "Like" isn't "Likes". When the request can also be read as a longer name, as in "Click No thanks" with both "No" and "No thanks" in the window, it goes the usual way. To point at something, a word of its name is enough.
- **A text** to type goes between quotes, and is typed to the letter. Without quotes it may be three words at most, and no words that could mean something else: *Type tulips in the search field*, but *Type "Fish and Chips" in the search field*. The field has to be empty, also at the moment the text goes in.
- **What it is for** may come first: *I want to browse my albums. Click the Albums button.*

The model gets the request and a list of numbers, kinds and names, and may answer with one action on one number. Omargo refuses anything else: a second action, a number that isn't there, a click where the request was to point, a password field, text that wasn't asked for. What is left goes through the same checks as every other step: the window and the control have to be the same ones still, a step with a risk is asked first, and moving the mouse takes over.

When the answer is refused, nothing is done and Omargo says so. It doesn't try the same request another way by itself.

## What a local model does without

A longer list and more tools make every step of a small model slower, so any AI on this PC gets less than one elsewhere, whatever the settings above are:

- **A form** goes field by field, with a click and a text for each. Filling in all of it in one step isn't offered.
- **What is out of view** isn't in the list, and neither is what there is to choose from a dropdown. It has to scroll, or open it.
- **Waiting** is for a number of seconds, and not until a word comes up. *Tell me when it's done* isn't there either.

A small context has a limit of its own. Only the newest screen goes along, and the oldest steps are left out when it gets full. So a model on this PC can forget what stood on an earlier screen: copying facts from one window to another, or a task of many screens, is better given to a larger model.

## Measuring it again

`bin/benchmark-local` builds Omargo afresh and gives both models the same tasks, through the app's own settings, engine, assistant, checks and mouse. Only the desktop is made up: a window that draws itself, names its controls, and changes when something is pressed. It has a home folder and a bus of its own, so your settings and your running Omargo aren't touched.

The folder with the pictures and the original results isn't published yet, so for now only its owner can run this as it is.

```bash
bin/benchmark-local --fixtures <the extracted Omargo-benchmark folder> \
  --models qwen3.5:4b,bonsai-2:9b \
  --profiles baseline,direct16,direct8,optimized,steady \
  --repetitions 3 --out <a new folder>
```

| Profile | |
|---|---|
| `baseline` | As Omargo is without any of these settings |
| `direct16` | Direct response, 16,384 tokens |
| `direct8` | Direct response, 8,192 tokens |
| `optimized` | `direct8` with compact controls and normalized coordinates |
| `steady` | `optimized` with steady answers |

It takes hours, most of them for `baseline`. One model and profile, once, takes 5 to 10 minutes when the model is direct. It only talks to an Ollama on this PC, never downloads a model, and doesn't start while another model is loaded. It unloads the model after every profile, because Ollama remembers what it has read: the next profile would get the same pictures in a tenth of a second. In the end, or when you stop it with Ctrl+C, it unloads what it loaded. With `--pause <a file>` it takes a break between two parts for as long as that file is there, so you can use the PC in between.

- `results.jsonl` has a row for every task as it ended, `results.csv` the same as a table, and `report.md` the comparison with the original measurements. `plan.json` says what there should be, and the report refuses a run with rows that are missing or there twice. For a run you stopped, use `python3 -I tests/bench/report.py <folder> --partial`.
- **A right first proposal** means that the first thing the model wanted was right, by the rules of the original measurements. Nothing has been done yet then.
- **Done** means that the made-up window got exactly the clicks, text and keys that were asked for, after all of Omargo's checks, and that Omargo said it was done. One click too many counts as not done. A number that has to be in the answer counts by itself, so 140 isn't 14, and where Omargo has to ask first it has to be about the button that does harm.
- The pictures 1 to 6 decide whether the model may press at a place, the way **Compare** does. 7 to 12 are only counted.

`tests/localmodels_tests.cpp` and `tests/benchmark_tests.cpp` check all of this without a model, as a part of `bin/test`.
