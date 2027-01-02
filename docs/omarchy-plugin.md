# Releasing the Omarchy bar widget

Edit the widget in [share/omarchy-plugin/omargo.status](../share/omarchy-plugin/omargo.status). Omargo installs this folder with the app. A separate Git repository gives the [Omarchy Plugin Marketplace](https://plugins.omarchy.org/publish.html) the root manifest it needs, without distributing the entire application as a plugin.

Keep the ID `omargo.status`. Omargo links its bundled copy into the user's plugin directory when asked. If a Git checkout already occupies that directory, Omargo uses it and leaves it in place when disabled. To change from the bundled copy to the Git copy, first turn off **Icon in the bar** in Omargo.

## Check a release locally

Bump the widget version in `manifest.json` when its behavior changes. Keep the socket messages compatible with installed versions of Omargo. Run these commands from the app repository on Omarchy, choosing a new or empty output directory.

```bash
tests/plugin-sync
tests/plugin-stream
bin/export-plugin build/omargo-omarchy-plugin
omarchy plugin validate build/omargo-omarchy-plugin
```

The sync test uses temporary Git repositories with network transports disabled. The export copies the manifest, QML, translations, app license, [plugin README](../packaging/omarchy-plugin/README.md) and [preview](../packaging/omarchy-plugin/preview.gif). The submission draft, rendering tools and app code stay out of the plugin repository.

The stream test runs the real widget offscreen with Quickshell, Omarchy's shell components and a temporary socket. It checks fragmented and batched updates, disconnects, recovery and all three buttons. The daemon normally sends about 140 ASCII characters per update, with microphone levels changing up to 25 times a second. The widget allows 1,024 UTF-16 code units per line and two seconds to finish a line. Each one-second window allows 100 lines, 512 reads and 32,768 code units. Exceeding any limit closes the connection and lets the normal retry timer reconnect.

To refresh the GIF after a visual change, run `bin/render-plugin-preview` before exporting. This needs the Omarchy shell, Quickshell, Adwaita Sans, JetBrainsMono Nerd Font and FFmpeg. It renders [the demo](../packaging/omarchy-plugin/preview.qml) offscreen using the real widget, simulated speech levels and a private runtime directory. It never clicks your desktop or records audio. Review the GIF and include it with the source change.

## Enable release sync when ready to publish

1. Create an empty public GitHub repository named `SiskoYU/omargo-omarchy-plugin`. Use `main` and leave the README, license and other initial files unchecked.
2. Create a [fine-grained token](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/managing-your-personal-access-tokens#creating-a-fine-grained-personal-access-token) restricted to that repository, with **Contents → Read and write**. The built-in [GitHub Actions token](https://docs.github.com/en/actions/concepts/security/github_token) covers only the app repository.
3. Save the token as the Actions repository secret `OMARGO_PLUGIN_TOKEN` in **SiskoYU/omargo**. Keep the value out of Git and command history. Removing this secret turns sync off.
4. The next successful tagged app release containing [the workflow](../.github/workflows/release.yml) will create or update the plugin's `main` branch. Check the **Sync the Omarchy bar widget** job and compare the remote files with the local export. An unset secret skips the push.

The sync job runs after the app release has been published. It makes a normal fast-forward update only when the export changes. Changes to the generated repository belong in Omargo. An unrelated file that would be deleted stops the sync. Fix any authentication or destination issue and rerun the failed job. Avoid rerunning the successful release job.

## Submit to the marketplace separately

Review the published repository, open the marketplace's [submission guide](https://github.com/omacom/omarchy-plugin-marketplace/blob/main/SUBMISSION.md) and use the title `[Plugin]: Omargo` with [this draft](../packaging/omarchy-plugin/submission.md). Confirm all five statements with the owner and check the boxes before submitting. There is no automatic issue creation.

For later changes, follow the marketplace's verification procedure with the exact current plugin commit. Pushing a new commit updates what users can install from Git. It does not automatically verify that commit in the marketplace.
