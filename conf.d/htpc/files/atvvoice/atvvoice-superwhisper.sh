#!/usr/bin/env bash
# Voice button -> Superwhisper dictation.
#
# The remote's voice button toggles: ATVVoice opens the remote's mic on the first
# press and closes it on the next one (or after its frame timeout). We follow
# ATVVoice's MicStateChanged signal: "streaming" starts a dictation from the
# remote's mic, and leaving it stops the dictation, which pastes the text.
#
# Push-to-talk is not possible: the G60S PRO sends the press and the release
# together at the start of a press, and no "released" message over ATV voice,
# even when it agrees to the hold-to-talk interaction model.
set -u

name="${ATVVOICE_NAME:-remote}"
bus="org.atvvoice.$name"
path=/org/atvvoice/Daemon
iface=org.atvvoice.Daemon
dictating=0

log() { echo "atvvoice-superwhisper: $*" >&2; }

node_name() {
  busctl --user get-property "$bus" "$path" "$iface" NodeName 2>/dev/null | sed -n 's/^s "\(.*\)"$/\1/p'
}

on_state() {
  case "$1" in
    streaming)
      [ "$dictating" = 1 ] && return
      node="$(node_name)"
      log "mic open -> superwhisper start ${node:+--device $node}"
      superwhisper start ${node:+--device "$node"} >/dev/null && dictating=1
      ;;
    connected | disconnected)
      [ "$dictating" = 1 ] || return
      log "mic closed ($1) -> superwhisper stop"
      superwhisper stop >/dev/null
      dictating=0
      ;;
  esac
}

# gdbus keeps watching across ATVVoice restarts; the loop covers gdbus exiting.
while true; do
  gdbus monitor --session --dest "$bus" --object-path "$path" 2>/dev/null |
    while IFS= read -r line; do
      case "$line" in
        *"$iface.MicStateChanged ("*)
          state="${line#*MicStateChanged (\'}"
          on_state "${state%%\'*}"
          ;;
      esac
    done
  sleep 2
done
