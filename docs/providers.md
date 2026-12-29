# Choosing an AI: what was tried

Omargo works with twelve kinds of AI. This page says for each of them what was really tried with version 0.1.0, on 28 December 2026, and what wasn't. **These are single observations, and no ranking.** Nearly everything was tried once, the local servers with a small model that fits 6 GB of video memory. Another model, server or day can turn out differently.

- **For real**: Omargo's own code with a real server or service behind it. Only the desktop was made up. For the local servers there were three checks. *Button*: press the right one of three buttons in a picture, as **Test it** in Settings does. *Digits*: read four digits in a picture. *Task*: "Select Lemon with one click, then tell me which item is now selected", in a window that names its controls.
- **Made up**: a small server on the same PC answers the way the service is described. That checks what Omargo sends and what it does with the answer, and nothing about the service itself or its models.

| AI in Settings | How | What was tried | What wasn't |
|---|---|---|---|
| **Ollama** | For real | `qwen3.5:4b` as it comes: digits and task right, button missed. With the [settings that ship for it](local-models.md): all three right. `bonsai-2:9b` with those settings: digits and task right, button missed | Other models |
| **llama.cpp** | For real | The server that comes with Ollama 0.40.19, started by itself, with Qwen 3.5 4B: digits and task right, button missed | A release of llama.cpp itself, a key, several models behind one address |
| **LM Studio** | For real | Its version without a window (0.1.6), with the same model: all three right | The app with a window, a key, loading a model when it is asked for, older versions |
| **Omarchy** | Partly | Made-up files of `omarchy models`, with a real llama.cpp behind them: digits and task right, button missed | A model that Omarchy set up itself: starting and stopping it, and its key |
| **Another server** | For real | The two servers above, as if Omargo didn't know them. llama.cpp: digits and task right, button missed. LM Studio: digits and task right, no answer to the button within a minute | A key, a server without a list of models, a connection that breaks |
| **ChatGPT** | Made up | Signing in, renewing that, the list of models, answers as they come in | Everything with a real account |
| **Codex** | For real | Codex 0.180.0, signed in with a plan, with `gpt-6.3-astra`, in a small test program: one picture, one click in the right place, and the right answer after it. One sentence said by a ChatGPT voice, into a file: the right words. There are [some times of whole tasks](performance.md#a-whole-task-with-a-real-ai) too | A sign-in that ends, changing accounts, the other voices |
| **OpenAI** | Made up | The list of models, and a request with a picture, a step, a second picture and the closing words | Everything with a real key |
| **Claude** | Made up | The same | The same |
| **Gemini** | Made up | The same | The same |
| **Mistral** | Made up | The same | The same |
| **OpenRouter** | Made up | The same, and signing in with the browser | The same |

In every task the local model chose the control by the number Omargo had given it, and not by its place in the picture. So one that misses the button can still be of use in apps that name their controls, and not where there is only a picture. A task took between 14 and 55 seconds.

## What "Another server" needs

A server that speaks OpenAI's Chat Completions, with a model that can see pictures and use tools.

- **The address** is the part before `/chat/completions`, such as `http://192.168.1.20:8080/v1`. Omargo adds `/v1` when there is nothing after the name and port, and takes off `/chat/completions` or `/models` when you paste all of it.
- **`POST …/chat/completions`** has to take pictures in the request itself (`image_url` with a `data:` address) and `tools`, and to answer bit by bit (`"stream": true`).
- **`GET …/models`** gives the list to choose from. A server that answers 404 there works too: you type the name of the model.
- **A key** is optional, and goes along as `Authorization: Bearer …`.

Ollama, llama.cpp and LM Studio on another PC have their own place in Settings: give the address there without anything after the port. With `http://` the pictures of your screen go over the network without encryption.

## What goes out before you ask something

Omargo prepares itself at the first key you type in the panel, and when it begins to listen. What you type goes nowhere until you send it, and there is no picture either.

| AI | What it gets then |
|---|---|
| **Ollama** on this PC | The name of the model, so that it is loaded |
| **Any other server** on this PC | Omargo's instructions and tools, with the word "Hi", so that the model is loaded and has read them. Your own instructions and your shortcuts are in there |
| **A server elsewhere**, also in your own network | A connection, and nothing over it |
| **ChatGPT**, or a company with your key | A connection, and nothing over it |
| **Codex** | The Codex program on this PC is started, and gets Omargo's instructions and tools. Your own instructions, your shortcuts and the names of your apps are in there, and Codex may pass them on to OpenAI right away. It looks whether you are signed in |

With the request itself goes what Settings tells you before you agree to an AI.

## Trying it again

- **Without any AI**: `bin/test`, which has made-up servers for all of them.
- **The button**: Settings, AI, **Test model**. It is another picture each time, so do it more than once.
- **Tasks with Ollama**: `bin/benchmark-local`, see [Measuring it again](local-models.md#measuring-it-again). The program that gave the other servers the digits and the task isn't part of Omargo. By hand: ask which number is in a picture in front of you, and have something harmless selected in an app.
- **Codex**, which takes a little of your plan. Nothing is clicked or heard:

```bash
cmake -S . -B build -DOMARGO_LIVE_TOOLS=ON && cmake --build build
build/codex_probe
build/codex_probe -m <one of those models> -p <a picture with a Lemon button> "Click the center of the Lemon button once."
build/voice_probe out.wav "The folder is open."
```

Write down the date, the versions of Omargo and the server, the exact model and its settings, and also what went wrong.
