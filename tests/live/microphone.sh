#!/bin/bash
# Lets the real microphone code listen on a sound server of its own, with a
# microphone and speakers that exist only there: nothing is heard, and nobody's
# microphone is used. Pass it the build folder. Needs pipewire, wireplumber,
# dbus, and the recordings of alsa-utils; what is said is printed when Voxtype
# is there.
set -euo pipefail
probe=$(realpath "${1:-build}/microphone_probe")
clips=/usr/share/sounds/alsa
home=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; wait 2>/dev/null || true; rm -rf "$home"' EXIT
mkdir -m 700 "$home/run"
export PIPEWIRE_RUNTIME_DIR=$home/run
unset PIPEWIRE_REMOTE

cat > "$home/server.conf" <<'CONF'
context.properties = { core.daemon = true core.name = pipewire-0 default.clock.rate = 48000 }
context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert audio.adapt = audioconvert/libspa-audioconvert support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-protocol-native } { name = libpipewire-module-metadata } { name = libpipewire-module-spa-node-factory }
  { name = libpipewire-module-client-node } { name = libpipewire-module-access } { name = libpipewire-module-adapter }
  { name = libpipewire-module-link-factory } { name = libpipewire-module-session-manager }
]
context.objects = [
  { factory = spa-node-factory args = { factory.name = support.node.driver node.name = Dummy-Driver priority.driver = 20000 } }
  { factory = adapter args = { factory.name = support.null-audio-sink node.name = speakers media.class = Audio/Sink audio.position = [ FL FR ] monitor.channel-volumes = true priority.session = 1000 } }
  { factory = adapter args = { factory.name = support.null-audio-sink node.name = room media.class = Audio/Source/Virtual audio.position = [ MONO ] priority.session = 2000 } }
]
CONF
pipewire -c "$home/server.conf" 2> "$home/server.log" &
sleep 0.5
env -u DBUS_SESSION_BUS_ADDRESS XDG_STATE_HOME="$home" XDG_CONFIG_HOME="$home" dbus-run-session -- wireplumber -p policy 2> "$home/policy.log" &
sleep 1

into_room() { for _ in $(seq 100); do pw-link "$1" room:input_MONO 2>/dev/null && return; sleep 0.02; done; echo "couldn't reach the microphone"; exit 1; }
# Somebody in the room. Names that start with omargo- aren't taken for an app.
says() { pw-play -P '{ node.autoconnect = false node.name = omargo-somebody }' "$clips/$1.wav" & local clip=$!; into_room omargo-somebody:output_MONO; wait $clip; }
listens() { "$probe" "$1" --voice en | grep -v dB & listener=$!; sleep 1; }

echo "--- somebody says: rear left"
listens 5
says Rear_Left
wait $listener

echo "--- another app records at the same time, so that isn't for Omargo"
listens 6
timeout 3 pw-record "$home/other.wav" & sleep 0.5
says Rear_Left
wait $listener

echo "--- the speakers say: front center, noise and side right; somebody says: rear left. Only the last should be left"
pw-loopback -c 1 -m '[ MONO ]' -d 0.04 --capture-props='{ stream.capture.sink = true target.object = speakers node.name = omargo-air }' \
  --playback-props='{ node.autoconnect = false node.name = omargo-air-out channelmix.volume = 0.3 channelmix.normalize = false }' &
into_room omargo-air-out:output_MONO
listens 12
(for clip in Front_Center Noise Side_Right Front_Left Front_Right; do pw-play --target speakers "$clips/$clip.wav"; done) &
sleep 6
says Rear_Left
wait $listener
