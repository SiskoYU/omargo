# Omargo for the Omarchy bar

Click to talk to your desktop. Right-click to type. Middle-click to stop a task.

[Omargo](https://github.com/SiskoYU/omargo) is a desktop assistant for Omarchy and an alternative to OpenAI's Skydive. You choose the AI behind it: a local model on your own PC, your ChatGPT, Claude, Google AI or Grok plan, or an API key.

![Omargo’s bar icon reacts to speech as the user mutes and unmutes the speakers](preview.gif)

The preview uses the real widget with simulated voice levels and a sample desktop.

## Install

You need the [Omargo desktop app](https://github.com/SiskoYU/omargo#install) and the Omarchy shell. Tested on Omarchy 4.6.3. The app handles speech, typing and desktop actions. The widget shows its status and sends it your clicks.

**Already using Omargo?** The app includes this widget. Turn on **Settings → General → Icon in the bar** and you're done. Updates come with the app.

To manage the widget through Omarchy instead, first turn off the bundled icon in Omargo. Both copies use the same ID, `omargo.status`, so Omarchy will refuse a second installation. Then run:

```bash
omarchy plugin add https://github.com/SiskoYU/omargo-omarchy-plugin.git --enable
```

You can install the widget first. If it can't find Omargo, a dot appears on the dimmed icon. Click to open the [installation guide](https://github.com/SiskoYU/omargo#install) in your browser. After installing the app, click again to start it. The widget checks your PATH and `~/.local/bin`.

## Use

| Action | What happens |
| --- | --- |
| Click | Start or stop listening. With push-to-talk enabled, speak one request. |
| Right-click | Open or close the panel for typing. |
| Middle-click | Stop the current task. |
| Hover | Read the current status and the available controls. |

The bars respond to your voice. A wave means Omargo is thinking or speaking. The ring pulses while it works. A dot at the bottom of the icon means the microphone is still on when another symbol takes the place of the bars. A red dot at the top warns that debug logging is on.

## Update or remove

For the Git installation, use `omarchy plugin update omargo.status`. To remove it, run:

```bash
omarchy plugin remove omargo.status
```

This leaves Omargo and its settings in place. To switch back to the bundled widget, turn on **Icon in the bar** in the app. If you only used the bundled widget, that same switch turns it off.

## How it works

The widget connects to `$XDG_RUNTIME_DIR/omargo.sock` and receives status changes from Omargo. It tells the app when the icon is hidden so the app can show a microphone indicator elsewhere. It can start the app on a click. It never installs software or edits your configuration.

Omargo handles the microphone and the connection to your chosen model. Read [what the app shares with your provider](https://github.com/SiskoYU/omargo#choose-your-ai) before using it.

[MIT license](LICENSE). The widget is maintained [in Omargo](https://github.com/SiskoYU/omargo/tree/master/share/omarchy-plugin/omargo.status). Please send fixes and [report issues](https://github.com/SiskoYU/omargo/issues) there.

Omargo is an independent project. It is not affiliated with or endorsed by OpenAI, Omarchy or any other company or project mentioned here.
