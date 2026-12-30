# Omargo

Ask your desktop. Press a shortcut and just talk, or type, and Omargo shows you where something is, or does it for you with the real mouse and keyboard. It is made for [Omarchy](https://omarchy.org) and works on any [Hyprland](https://hypr.land) desktop from version 0.55, when its configuration is in Lua. You choose the AI behind it: a model on your own PC, a subscription you already have, or an API key.

![Omargo at work on a task of five parts: the strip under the bar shows what is done, what it does now, and what comes next](docs/omargo.png)

- **"Where do I turn on dark mode?"** draws a circle around it. Nothing is clicked. The circle goes when that window does, or when it shows another page.
- **"Turn on dark mode"** does it, and you see every step. Of a longer task you see all of its parts under the bar: what is done, what it does now, and what still comes.
- **"Open Firefox"**, **"mute"**, **"go to workspace 3"**, **"move this window to workspace 2"** are done at once, without any AI.
- It knows the shortcuts of your desktop, your own ones too, by what they are called: **"full screen"** presses the keys you would.
- **"Press Save"** does too, when the app says what its buttons are and only one is called that.
- **"Open Firefox and search for tea"** opens Firefox at once, while the AI thinks about the rest.
- **"Open my notes"** is worked out by the AI once. After that Omargo knows what you mean, and it is instant too.
- **It keeps listening** until you turn it off, so there is nothing to click between one thing and the next. It can answer aloud too, when it has something to explain or to ask.
- **"Record the screen with sound"** and **"stop the screen recording"** use Omarchy's own recorder, at once and without any AI, and tell you where the file is.
- **"Tell me when the export is done"** keeps an eye on that window, or on the command in a terminal, and tells you. It does that by itself, without the AI. The next step of a task doesn't wait longer than it has to either: it goes on as soon as the button or text is there.
- It fills in **a whole form** in one go, reads back what the fields hold, and asks before it sends it.
- **"Make a budget in a spreadsheet"** puts a whole table in at once, formulas included, and finds the cells by their names.
- **"Open the invoices of 2025"** finds a file or a folder by a part of its name.
- While it works, the pointer is larger and has the accent color of your theme. When it is done, or you take over, it is your own again.
- You can add something while it works, take over by moving the mouse, and stop it with Escape.

![Asked where to export a document, Omargo draws a circle around the button](docs/pointing.png)

## Fast

Omargo is one small native program in C++ and Qt Quick. It talks to Hyprland, Wayland and the accessibility bus directly, takes its pictures of the screen in memory, and does several steps for each answer of the AI. It is there 3 ms after the shortcut: when you let go of the keys, or as soon as you press them if you only talk while you hold them. When you don't use it, it does nothing: there is no polling, and it uses no processor time. Only when you asked it to tell you about something does it look at that one window now and then.

[The measurements](docs/performance.md), and how to repeat them.

## Install

On Omarchy or Arch, take the package from [the latest release](https://github.com/SiskoYU/omargo/releases/latest):

```bash
curl -LO https://github.com/SiskoYU/omargo/releases/download/v0.1.1/omargo-0.1.1-1-x86_64.pkg.tar.zst
sudo pacman -U omargo-0.1.1-1-x86_64.pkg.tar.zst
```

Then start Omargo from the launcher. The first time it shows in five short pages what it does, and then asks which AI you want, with a few words on which one suits whom.

The shortcut works while Omargo runs. To have it after a restart too, turn on **Start when you log in**: in those pages, or later in Settings, General.

Or build it from the sources:

```bash
sudo pacman -S --needed git base-devel cmake wayland-protocols qt6-base qt6-declarative qt6-svg qt6-wayland layer-shell-qt libxkbcommon libsecret libpipewire rnnoise libdatachannel opus xdg-utils gtk3 at-spi2-core tesseract tesseract-data-eng
git clone https://github.com/SiskoYU/omargo.git
cd omargo
bin/build
cmake --install build --prefix ~/.local
```

That takes a few minutes, and puts it in your own home folder only. Tesseract reads what is on a button when the app doesn't say it. Outside Omarchy, `~/.local/bin` has to be in your PATH, and Voxtype comes from the AUR. To take that copy away again, for instance because you install the package after all: `xargs rm < build/install_manifest.txt`.

## Talking

Press Super + Alt + O and Omargo listens. Say what you want, wait for it or go on talking, and say the next thing. It goes on listening until you press the shortcut again, say **"stop listening"**, or click its icon in the bar. That is a pause: the next time you have it listen, it does so in the way you chose in Settings.

- **"Stop"** ends what it is doing, **"wait"** and **"go on"** do what they say, and **"yes"** or **"no"** answers its question, also as "ja, verstuur maar", or with what it says on the button. **"Quiet"** ends only what it reads out. These work without any AI. "This is not right" while it asks something is a no as well.
- Something else you say while it works is added to the task. When that begins with "no", "wait" or "not that one", it finishes the step it is at and thinks again. After "wait", the next thing you say within 20 seconds is for Omargo, and it goes on with that. After you took over the mouse it waits for "go on", or for a sentence that begins with its name: "Omargo, make them blue".
- What isn't meant for Omargo it leaves alone. The AI decides that, so what you say to somebody else reaches the AI too: turn listening off for a conversation. After eight things in a row within ten minutes that weren't for it, Omargo only reacts to what begins with its name, and the AI hears nothing of the rest. That is over once you call it. Without Voxtype it stops listening then. While you type to it, it only listens for "stop".
- The sound of your speakers is taken out of what it hears, and it waits while another app uses the microphone, such as a call. Only when you turn listening on during a call it does listen, because you ask for it then. When the microphone is unplugged, it goes on once there is one again.
- Hold the shortcut down to say one thing. In Settings you can make that the only way. The microphone is never left open then: a click on the icon in the bar, or on the microphone in the panel, is for one thing too, until you click again.

Talking needs [Voxtype](https://voxtype.io), which turns speech into text on your own PC, unless the AI can hear, such as Codex with a ChatGPT plan. On Omarchy, `omarchy install dictation voxtype` installs it. An AI that can hear also gets the sound itself. It understands names, accents and a mix of languages better that way. Settings, Privacy has a switch for it.

**Answering aloud** is for what you can't see for yourself: a question, the answer to yours, something that didn't work or went another way than you asked, and what you wanted to be told. When Omargo just did what you said, or you only thanked it, it says nothing. The AI tells which of the two it is.

It needs nothing more when the AI is Codex with a ChatGPT plan: Omargo then speaks with one of ChatGPT's voices, which you pick in Settings. The words it says go to OpenAI, where the answer came from, and it counts towards your plan. Omargo holds the voice to the text: when it starts to say something else it is cut off, and you get to read the answer.

With any other AI the words don't go there. Then, or when you prefer a voice on this PC, it works with [Piper](https://github.com/OHF-Voice/piper1-gpl) and a voice in `~/.local/share/piper-voices`, or with `espeak-ng`, which is small and sounds like a robot. With both of them, the one takes over when the other doesn't work. When nothing can say it, you get to read the answer. What is better read than heard, such as a list or a link, comes on the screen as well.

**The icon in Omarchy's bar** shows whether Omargo listens and what it does, also with the strip away. Turn it on in the introduction, or later in Settings, General. Click it to have Omargo listen or not, right-click it to type, middle-click it to stop.

## Where you see it

Omargo is a strip right under the bar of your desktop. Your windows make room for it once, so it lies over nothing. It shows whether the microphone is open and what it hears, and of a longer task all of its parts: what is done, what Omargo does now, and what still comes, as many as fit. The button to stop is always there. What doesn't fit on one line, such as a long answer or a question, hangs under it.

- It comes when you open Omargo, when you have it listen, and when the AI starts on something. What Omargo does at once, such as "go to workspace 3", never makes it come. It never comes or goes while a task is under way, so nothing moves just before it is clicked.
- The cross takes it away until you open it again. On a monitor with a fullscreen window there is a small panel instead, and only when there is something to ask or to read.
- When nothing else on the screen shows that Omargo listens, a small microphone in the corner does.
- Settings, General calls it the Command Bar and has two other ways: **Compact**, a small panel in the middle of the screen, or **Off**, which leaves it to the icon in the bar unless there is something to ask or to read.

**The sidebar** is a window of its own with every step of the task, what you agreed to and what Omargo refused, and room to add something. It opens with its button in the strip, small and at the side of your other windows, which keep their order. Make it wider if you like: it stays that way until you close it. It is empty again once Omargo quits. The [log](#safety) on this PC stays until you clear it in Settings, where you can turn it off too.

## The AI behind it

| | What you need | Where pictures of your screen go |
|---|---|---|
| **On your PC** | [Ollama](https://ollama.com), [llama.cpp](https://github.com/ggml-org/llama.cpp), [LM Studio](https://lmstudio.ai) or what Omarchy set up, with a model that can see and use tools | Nowhere, unless you give the address of another PC or use LM Link of LM Studio |
| **ChatGPT plan** | Sign in with your browser, or a [Codex](https://github.com/openai/codex) that is signed in already | OpenAI |
| **Claude plan** | [Claude Code](https://code.claude.com/docs/en/setup), signed in | Anthropic |
| **Google AI plan** | [Antigravity](https://antigravity.google) (`agy`), signed in | Google |
| **Grok plan** | [Grok](https://docs.grok.com/build/overview) for the terminal, signed in | xAI |
| **API key** | A key for OpenAI, Anthropic, Google Gemini, Mistral or OpenRouter | That company, and through OpenRouter the one whose model you pick |
| **Your own server** | Any address that speaks the OpenAI chat format, with a model that can see and use tools | That server |

With a picture go the titles of your open windows, the names and contents of the fields in the one in front, your own instructions, and the names of your shortcuts. An AI that isn't on your PC or a server of yours also gets the names of your apps. Never a password, and nothing of your private apps.

Omargo is young. Of the AIs outside your PC only ChatGPT, Codex, Claude Code, Antigravity and Grok were tried with a real account so far; the others are marked **Preview** in Settings. [Choosing an AI](docs/providers.md) says what was really tried with each of them and what wasn't, and what goes out while you type.

For a local model with 6 GB of video memory, start with `ollama pull qwen3.5:4b`. Bigger models do better. **Test model** in Settings lets the model press a button in a made-up picture, so you know beforehand whether it can point at something. A model that misses can still use what an app names itself. Omargo also chooses how to ask a local model, and **Find the best settings** tries out what suits yours on your graphics card. On a PC with 6 GB that made plain requests about ten times as fast: see [Small models on your own PC](docs/local-models.md).

Until you pick a model yourself, a ChatGPT plan starts with GPT Astra, Claude with Sonnet, Google AI with Gemini Helium and Grok with its fast model. A ChatGPT plan works in two ways. Signing in with your browser needs nothing else on your PC. Through Codex, which you install, the AI can also hear your voice itself and answer with a voice of ChatGPT.

With a ChatGPT plan you can turn on **fast mode**. Answers come sooner, and it uses up your plan 2 to 2.5 times as quickly.

With a Claude, Google AI or Grok plan, Omargo runs the program of that company as you installed it and signed in to it. Omargo never sees that sign-in. The program gets Omargo's tools and none of its own: no terminal, no files, no web. When it can't show that, Omargo doesn't use it. Those companies decide what a plan may be used for, and that can change: [what they say about it](docs/providers.md#a-plan-through-a-program-of-its-maker). An API key is always meant for this.

## It looks over its own work

When the AI drew, wrote or filled in something, Omargo gives you the answer first. Right after that it shows the AI the result once more, from nearer by, and what is off gets put right: a letter that isn't in the middle, a line that sticks out, a word that is there twice. You don't have to wait for it. Whatever you do or say next goes first, and when that is a new request, the AI takes along what it hadn't looked over yet. When something was changed, the answer says so in one more sentence.

It presses nothing then that needs your yes. It costs one more question to the AI, and a few when there is something to put right. You turn it off in Settings, General, More settings, with **Look over its own work**. A model on your own PC doesn't do it, since it would keep the PC busy for too long, and neither does Omargo when it asks you before every step.

## Changing its settings by asking

You don't have to open Settings for what you change often. These work at once and without any AI, in English and Dutch:

- "Voice mode off", "stop talking back", "praat maar weer terug"
- "Switch to Sol", "use the Terra model", "schakel over naar 6.1 Sol": a model of the AI you use, by its name. Without a number you get the newest. When an app or a window has that name too, say "model" with it
- "Fast mode on", "zet fast mode uit"
- "Listen all the time", "only listen while I hold the key", "blijf luisteren"
- "Debug log on", and "log that" to put a mark in it, at any moment: also while it works, waits or has a question for you

In other words it works as well, except with a model on your own PC or server: "take a faster model", "why don't you talk?", "only look at the window in front from now on". Another model goes on with the same conversation; another AI begins a new one.

Before Omargo sees more, keeps listening instead of only while you hold the shortcut, asks you less, lets the AI hear your voice or switches to another AI, it asks you. So it does when the AI wants to turn the debug log off. Your private apps, keys, signing in, agreeing to a new AI, the shortcut and your own instructions are only in Settings, and Omargo opens that for you if you ask.

## Keys

| Key | What it does |
|---|---|
| Super + Alt + O | Listen, or stop listening. Hold it to say one thing. Without Voxtype it opens and closes the panel |
| Enter | Send |
| Shift + Enter | New line |
| Up | Your previous request |
| Escape | Stop the task, or close |
| Ctrl + L | Start over |
| Ctrl + , | Settings |

A click in another window takes the keyboard there, and the answer stays until you close it.

The shortcut can be changed in Settings. Omargo registers it with Hyprland while it runs and leaves your configuration files alone.

Everything can be done from the command line too, so you can bind your own keys: `omargo toggle` for the panel, `omargo listen`, `omargo talk`, `omargo ask "…"`, `omargo stop`, `omargo settings`, `omargo status --json`, `omargo debug`, `omargo quit`.

## Safety

An AI that works your mouse reads whatever is on your screen, and somebody may have written that to fool it. So the rules are in Omargo's own code, not in the AI's instructions:

- **It asks first** before it sends, publishes, pays, deletes, installs, signs in, changes security settings, closes a window or runs a command. When you said "close this window" yourself it does so at once, except with a terminal, in which something may be running. If you would rather not be asked about closing a window at all, turn off **Ask before it closes a window** in Settings. A terminal and all windows at once are still asked about. Most apps ask about work that isn't saved themselves, but not all of them do. When one does, Omargo asks you before it goes on without saving, and you can say what the buttons say, such as "don't save" or "save". It looks at what the button itself says, not only at what the AI says about it. When you asked to sign in yourself, it presses the plain button for that, on the site or in the app you were in or named, without asking you again. It waits for your answer. After ten minutes without one, not counting the time that the screen is locked, it leaves it alone and says so. You can still say yes after that, and then it asks once more. A question closes an open menu, so after your yes Omargo opens it again if it had opened it itself, and only chooses what has the same name in it. It also asks before it clicks in a menu of the desktop, because that doesn't say what is in it; only picking an emoji or a picture goes without. Taking out text or cells in a document isn't asked about: undo brings those back. A web address can carry text away too. Omargo asks about one only when it holds a lot, so a short piece of what is on your screen could reach a website without a question.
- **Cookies** are up to you. The first time a website asks about them, so does Omargo: always refuse, always accept, or ask each time. An AI can't choose to always accept by itself: you say so, or Omargo asks you.
- **It refuses** to type passwords, to run commands as administrator, and to do anything in an app on your private list.
- **You always win.** Your own mouse, keyboard or Escape interrupts it at once, and it goes on only when you say so.
- **Private apps**, such as password managers, are blacked out in the picture. The AI is told that there is a private app, and not which. Making an app private starts a new conversation, so older pictures of it aren't sent again.
- **Two things are kept**, both only on your PC: a log of what you asked, what it answered and what it did, without pictures and without what was typed, and the names it learned. You can read, erase and turn off both in Settings. A third, the [debug log](#when-something-goes-wrong), is there only when you turn it on.
- **The microphone** is open only while Omargo listens, which the icon in the bar shows all that time, or the panel when the bar can't be seen. It starts listening when you ask it to, never by itself. What sounds like speech goes to the AI you chose, with a picture of the screen; nothing else that is heard leaves Omargo, and no sound is kept.
- **A voice can't do everything.** A "yes" counts only after the question is there, with nothing else in the sentence than what was asked, as in "yes, send it", or with only what is on the button, and not while something else plays, because a video could say it too. When there was talk about something else while the question waited, Omargo first asks whether that yes was for it. Holding the shortcut always works. Paying, giving access to somebody else, and what is about passwords and accounts always take a click or a key, and a locked screen isn't listened to. What may come from a video or from somebody else never presses a key without the AI's judgement of whom it was meant for.

No such list is complete, and an AI makes mistakes. Keep an eye on it, and don't let it work unattended on something that matters.

## When something goes wrong

When the graphics card has no memory left, because of a large local model for example, Omargo can't draw its windows with it. It then starts again by itself, draws without the card from there on, and tells you so.

An AI, and a small one on your own PC most of all, can get stuck and send the same thing again and again. When nothing comes of that, Omargo stops it after a few times and says so. Say it in other words then, or in smaller parts.

Turn on the **debug log** in Settings, Privacy, or with `omargo debug on`. It is off until you do. While it is on, the panel says so and the icon in the bar has a red dot.

Omargo then writes down step by step what happens, with the time: what you asked, what it saw, what the AI wanted and how long that took, how much it had to read for it, what was done, and why something was refused or didn't work. When it does something wrong, say **"that's not right"** (or "dat klopt niet"), press **Something went wrong** in the panel, or run `omargo debug mark`. Say **"log that"** when it only has to go in the log: Omargo goes on with what it was doing, and a question it had for you stays open. (When only the AI understands your voice, without Voxtype, use the button or the command.) That puts a mark in the log which points back at the last step and at your request, so it is easy to find:

```
==== MARK 1 ==== You said that something was wrong here.
#52     12:20:54.904  you     said “that's not right”
        It is about  #50 (12:20:53.266, 1.6 s earlier): did step 12 of 14 in chromium, in 220 ms: Fill in “Tuesday” [21] (click)
        The request  #5 (12:20:51.484, 3.4 s earlier): asked: Fill in the form for me
```

Each session is a text file of its own in `~/.local/state/omargo/debug`, and the last ten are kept. Nothing sends them anywhere. Pictures aren't in it. What was typed, what is in a field, what you said to somebody else, the names of your private apps, and what looks like a password, a key, an address or a long number are left out as far as Omargo can tell. That can't catch everything: your own words, the AI's answers and the names of buttons are in it. **So read the file before you share it**, for example with a report of a problem.

## Learning your names

When you ask for "the tracker" and the AI finds out which app, folder or website that is, Omargo writes it down and needs no AI the next time. It learns only what a name opens, never clicks, text or commands, and the rules above keep counting. A folder or a website has to turn out the same twice first. If it is wrong, say so ("no, not that one"), and it learns the right one instead.

## Languages

Omargo itself is in English. You can type and talk in your own language, and the AI answers in it. Buttons that send, pay or delete are recognised in many languages, so Omargo asks first there too. For speech, pick your language in Settings, which works better than letting Voxtype guess.

## Accessibility

Omargo is at its best when apps say what their buttons are, through the desktop's accessibility service. GTK and Qt apps do. Chromium and its relatives do it for web pages only when they are asked to: turn on **Buttons and fields on web pages** in Settings, General, close the browser completely and open it again. It only finds out when it opens that somebody wants to know, so Omargo has to be there first: turn on **Start when you log in** as well. That adds one line to the browser's own file with start options, and turning it off takes it out again. Firefox does once accessibility is on. Without it Omargo works from the picture alone, which is slower and less precise, and it can't fill in a form in one go.

With it, the AI you chose also gets the names and texts of the part of the page that is out of view, so that it needn't scroll to find something.

## Development

`bin/build` builds, `bin/test` runs every test, without a display. `tests/live` has tools for trying the desktop side by hand in a nested Hyprland; build them with `-DOMARGO_LIVE_TOOLS=ON`. `bin/benchmark-local` [measures](docs/local-models.md#measuring-it-again) what local models make of it. A new text with a number in it, such as `%n steps`, needs its singular in `src/plurals.json`.

To release: raise the version in `CMakeLists.txt` and `packaging/PKGBUILD`, and push a tag such as `v0.2.0`.

## Thanks

The shape of the experience comes from OpenAI's Skydive. [Freefall](https://github.com/walidboulanouar/freefall) and [Skyfall](https://github.com/PycKamil/skyfall), both MIT, showed what matters in an open one: Omargo's instant commands and several of its safety rules follow their example. The starter files come from Omarchy's own apps.

Omargo is an independent project. It isn't made, endorsed or supported by Omarchy, Hyprland, OpenAI, Anthropic or any other project or company named here, and their names belong to them.

## License

[MIT](LICENSE). The program also contains code made from Wayland protocol descriptions, with [licences of their own](protocols/LICENSE).
