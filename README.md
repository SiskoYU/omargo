# Omargo

Ask your desktop. Press a shortcut and just talk, or type, and Omargo shows you where something is, or does it for you with the real mouse and keyboard. It is made for [Omarchy](https://omarchy.org) and works on any [Hyprland](https://hypr.land) desktop. You choose the AI behind it: a model on your own PC, a subscription you already have, or an API key.

![Asked where to export a document, Omargo draws a circle around the button](docs/omargo.png)

- **"Where do I turn on dark mode?"** draws a circle around it. Nothing is clicked.
- **"Turn on dark mode"** does it, and you see every step.
- **"Open Firefox"**, **"mute"**, **"go to workspace 3"**, **"move this window to workspace 2"** are done at once, without any AI.
- It knows the shortcuts of your desktop, your own ones too, by what they are called: **"full screen"** presses the keys you would.
- **"Press Save"** does too, when the app says what its buttons are and only one is called that.
- **"Open Firefox and search for tea"** opens Firefox at once, while the AI thinks about the rest.
- **"Open my notes"** is worked out by the AI once. After that Omargo knows what you mean, and it is instant too.
- **It keeps listening** until you turn it off, so there is nothing to click between one thing and the next. It can answer aloud too.
- You can add something while it works, take over by moving the mouse, and stop it with Escape.

## Fast

Omargo is one small native program in C++ and Qt Quick. It talks to Hyprland, Wayland and the accessibility bus directly, takes its pictures of the screen in memory, and does several steps for each answer of the AI. The panel is there 2 ms after you press the shortcut. When you don't use it, it does nothing: there is no polling, and it uses no processor time. While it listens to a quiet room it uses about 2% of one processor core.

[The measurements](docs/performance.md), and how to repeat them.

## Install

From a release, on Omarchy or Arch:

```bash
sudo pacman -U omargo-*.pkg.tar.zst
```

From the sources:

```bash
sudo pacman -S --needed base-devel cmake wayland-protocols qt6-base qt6-declarative qt6-svg qt6-wayland layer-shell-qt libxkbcommon libsecret libpipewire rnnoise xdg-utils gtk3 at-spi2-core
bin/test
cmake --install build --prefix ~/.local
```

Then start Omargo from the launcher. The first time it asks which AI you want.

## Talking

Press Super + Alt + O and Omargo listens. Say what you want, wait for it or go on talking, and say the next thing. It goes on listening until you press the shortcut again, say **"stop listening"**, or click its icon in the bar.

- **"Stop"** ends what it is doing, **"wait"** and **"go on"** do what they say, and **"yes"** or **"no"** answers its question. These work without any AI.
- Something else you say while it works is added to the task. After you took over the mouse it waits for "go on", or for a sentence that begins with its name: "Omargo, make them blue".
- What isn't meant for Omargo it leaves alone. The AI decides that, so what you say to somebody else reaches the AI too: turn listening off for a conversation. After eight things in a row that weren't for it, Omargo stops listening by itself. While you type to it, it only listens for "stop".
- The sound of your speakers is taken out of what it hears, and it waits while another app uses the microphone, such as a call.
- Hold the shortcut down to say one thing. In Settings you can make that the only way.

Talking needs [Voxtype](https://voxtype.io), which turns speech into text on your own PC. An AI that can hear, such as Codex with a ChatGPT plan, also gets the sound itself. It understands names, accents and a mix of languages better that way. Settings, Privacy has a switch for it.

**Answering aloud** works with [Piper](https://github.com/OHF-Voice/piper1-gpl) and a voice in `~/.local/share/piper-voices`, or with `espeak-ng`, which is small and sounds like a robot. What is better read than heard, such as a list or a link, comes on the screen as well.

**The icon in Omarchy's bar** shows whether Omargo listens and what it does, so nothing has to lie over your windows for that. Turn it on in Settings, General. Click it to have Omargo listen or not, right-click it to type, middle-click it to stop.

## The AI behind it

| | What you need | Where pictures of your screen go |
|---|---|---|
| **On your PC** | [Ollama](https://ollama.com), [llama.cpp](https://github.com/ggml-org/llama.cpp) or [LM Studio](https://lmstudio.ai), with a model that can see and use tools | Nowhere |
| **ChatGPT plan** | Sign in with your browser, or a [Codex](https://github.com/openai/codex) that is signed in already | OpenAI |
| **API key** | A key for OpenAI, Anthropic, Google Gemini, Mistral or OpenRouter | That company |
| **Your own server** | Any address that speaks the OpenAI chat format | That server |

For a local model with 6 GB of video memory, start with `ollama pull qwen3.5:4b`. Bigger models do better. **Test** in Settings lets the model press a button in a made-up picture, so you know beforehand whether it can do this work.

With a ChatGPT plan you can turn on **fast mode**. Answers come sooner, and it uses up your plan 2 to 2.5 times as quickly.

A Claude subscription isn't among them: Anthropic asks apps like this one to use an API key.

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

Everything can be done from the command line too, so you can bind your own keys: `omargo toggle` for the panel, `omargo listen`, `omargo talk`, `omargo ask "…"`, `omargo stop`, `omargo settings`, `omargo status --json`, `omargo quit`.

## Safety

An AI that works your mouse reads whatever is on your screen, and somebody may have written that to fool it. So the rules are in Omargo's own code, not in the AI's instructions:

- **It asks first** before it sends, publishes, pays, deletes, installs, signs in, changes security settings, closes a window or runs a command. It looks at what the button itself says, not only at what the AI says about it. Without an answer within 45 seconds it leaves it alone. Taking out text or cells in a document isn't asked about: undo brings those back.
- **Cookies** are up to you. The first time a website asks about them, so does Omargo: always refuse, always accept, or ask each time. An AI can't choose to always accept by itself: you say so, or Omargo asks you.
- **It refuses** to type passwords, to run commands as administrator, and to do anything in an app on your private list.
- **You always win.** Your own mouse, keyboard or Escape interrupts it at once, and it goes on only when you say so.
- **Private apps**, such as password managers, are blacked out in the picture. The AI is told that there is a private app, and not which. Making an app private starts a new conversation, so older pictures of it aren't sent again.
- **Two things are kept**, both only on your PC: a log of what you asked, what it answered and what it did, without pictures and without what was typed, and the names it learned. You can read, erase and turn off both in Settings.
- **The microphone** is open only while Omargo listens, which the icon in the bar shows all that time, or the panel when the bar can't be seen. It starts listening when you ask it to, never by itself. What sounds like speech goes to the AI you chose, with a picture of the screen; nothing else that is heard leaves Omargo, and no sound is kept.
- **A voice can't do everything.** A "yes" counts only after the question is there, and not while something else plays, because a video could say it too. Paying and signing in always take a click or a key, and a locked screen isn't listened to. What may come from a video or from somebody else never presses a key without the AI's judgement of whom it was meant for.

No such list is complete, and an AI makes mistakes. Keep an eye on it, and don't let it work unattended on something that matters.

## Learning your names

When you ask for "the tracker" and the AI finds out which app, folder or website that is, Omargo writes it down and needs no AI the next time. It learns only what a name opens, never clicks, text or commands, and the rules above keep counting. A folder or a website has to turn out the same twice first. If it is wrong, say so ("no, not that one"), and it learns the right one instead.

## Languages

Omargo itself is in English. You can type and talk in your own language, and the AI answers in it. Buttons that send, pay or delete are recognised in many languages, so Omargo asks first there too. For speech, pick your language in Settings, which works better than letting Voxtype guess.

## Accessibility

Omargo is at its best when apps say what their buttons are, through the desktop's accessibility service. GTK and Qt apps do. Browsers do when they are started with `--force-renderer-accessibility` (Chromium and its relatives) or once accessibility is on (Firefox). Without it Omargo works from the picture alone, which is a little slower and less precise.

## Development

`bin/build` builds, `bin/test` runs every test, without a display. `tests/live` has tools for trying the desktop side by hand in a nested Hyprland; build them with `-DOMARGO_LIVE_TOOLS=ON`. A new text with a number in it, such as `%n steps`, needs its singular in `src/plurals.json`.

To release: raise the version in `CMakeLists.txt` and `packaging/PKGBUILD`, and push a tag such as `v0.2.0`.

## Thanks

The shape of the experience comes from OpenAI's Skydive. [Freefall](https://github.com/walidboulanouar/freefall) and [Skyfall](https://github.com/PycKamil/skyfall), both MIT, showed what matters in an open one: Omargo's instant commands and several of its safety rules follow their example. The starter files come from Omarchy's own apps.

Omargo is an independent project and isn't affiliated with any of these companies.

## License

[MIT](LICENSE). The program also contains code made from Wayland protocol descriptions, with [licences of their own](protocols/LICENSE).
