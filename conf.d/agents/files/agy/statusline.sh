#!/bin/sh
set -u

payload=$(cat)

# Preserve neoshell AI Quotas fallback snapshot capture
if [ -r /usr/share/neoshell/helpers/aiquotas/antigravity-statusline.sh ]; then
    printf '%s' "$payload" | sh /usr/share/neoshell/helpers/aiquotas/antigravity-statusline.sh 2>/dev/null || true
fi

dir=$(printf '%s' "$payload" | jq -r '.workspace.current_dir // .cwd // ""' 2>/dev/null) || dir=""
transcript=$(printf '%s' "$payload" | jq -r '.transcript_path // ""' 2>/dev/null) || transcript=""
if [ -z "$transcript" ] || [ ! -r "$transcript" ]; then
    cid=$(printf '%s' "$payload" | jq -r '.conversation_id // .session_id // ""' 2>/dev/null) || cid=""
    if [ -n "$cid" ]; then
        transcript="$HOME/.gemini/antigravity-cli/brain/$cid/.system_generated/logs/transcript.jsonl"
    fi
fi

modes=""
if [ -n "$transcript" ] && [ -r "$transcript" ]; then
    modes=$(grep -F 'USER_INPUT' "$transcript" 2>/dev/null | jq -Rrs '
        reduce (split("\n")[] | select(length > 0) | fromjson? | select(type == "object" and .type == "USER_INPUT") | (.content // "")) as $raw (
            {caveman: "on", ponytail: "full", poteto: ""};
            ((try ($raw | capture("<USER_REQUEST>\\n?(?<r>.*?)\\n?</USER_REQUEST>"; "m") | .r) catch $raw)
                | ascii_downcase
                | gsub("^\\s+|\\s+$"; "")) as $req
            | ($req | gsub("[.!?\\s]+$"; "")) as $bare
            | if $bare == "normal mode" then
                  {caveman: "", ponytail: "", poteto: ""}
              else
                  .caveman = (
                      if ($req | test("(?:^|\\s)/caveman\\s+off(?:\\s|$)")) or $bare == "stop caveman" then ""
                      elif ($req | test("(?:^|\\s)/caveman\\s+status(?:\\s|$)")) then .caveman
                      elif ($req | test("(?:^|\\s)(?:/caveman\\s+ultra|/ultracave)(?:\\s|$)")) then "ultra"
                      elif ($req | test("(?:^|\\s)(?:/caveman\\s+(?:wenyan|mega)|/megacave)(?:\\s|$)")) then "wenyan"
                      elif ($req | test("(?:^|\\s)/caveman(?:\\s|$)")) or $bare == "caveman mode" or $bare == "talk like caveman" then "on"
                      else .caveman end
                  )
                  | .ponytail = (
                      if ($req | test("(?:^|\\s)/ponytail\\s+off(?:\\s|$)")) or $bare == "stop ponytail" then ""
                      elif ($req | test("(?:^|\\s)/ponytail\\s+(?:default|band)(?:\\s|$)")) then .ponytail
                      elif ($req | test("(?:^|\\s)/ponytail\\s+lite(?:\\s|$)")) then "lite"
                      elif ($req | test("(?:^|\\s)/ponytail\\s+full(?:\\s|$)")) then "full"
                      elif ($req | test("(?:^|\\s)/ponytail\\s+ultra(?:\\s|$)")) then "ultra"
                      elif ($req | test("(?:^|\\s)/ponytail(?:\\s|$)")) then (if .ponytail == "" then "full" else .ponytail end)
                      else .ponytail end
                  )
                  | .poteto = (
                      if ($req | test("(?:^|\\s)/(?:pstack:)?poteto(?:-mode)?\\s+off(?:\\s|$)")) or ($bare | test("^(?:stop|exit)\\s+poteto(?:\\s+mode|-mode)?$")) then ""
                      elif ($req | test("(?:^|\\s)/(?:pstack:)?poteto-mode(?:\\s|$)")) then "on"
                      else .poteto end
                  )
              end
        )
        | [
            (if .caveman == "on" then "\u001b[38;5;214m󰈸\u001b[0m"
             elif .caveman == "ultra" then "\u001b[38;5;202m󰈸\u001b[0m"
             elif .caveman == "wenyan" then "\u001b[38;5;177m󰈸\u001b[0m"
             else empty end),
            (if .ponytail == "full" then "\u001b[38;5;108m󱔐\u001b[0m"
             elif .ponytail == "lite" then "\u001b[38;5;246m󱔐\u001b[0m"
             elif .ponytail == "ultra" then "\u001b[38;5;173m󱔐\u001b[0m"
             else empty end),
            (if .poteto == "on" then "\u001b[38;5;220m󰆥\u001b[0m"
             else empty end)
          ]
        | join(" ")
    ' 2>/dev/null) || modes=""
fi

prompt=""
if [ -n "$dir" ] && [ -d "$dir" ] && command -v starship >/dev/null 2>&1; then
    starship_term=${TERM:-xterm-256color}
    [ "$starship_term" = "dumb" ] && starship_term="xterm-256color"
    prompt=$(TERM="$starship_term" STARSHIP_SHELL="" starship prompt --path "$dir" 2>/dev/null \
        | awk 'NF { gsub(/^[[:space:]]+|[[:space:]]+$/, ""); print; exit }')
fi

printf '%s' "$payload" | jq -r --arg home "$HOME" --arg prompt "$prompt" --arg modes "$modes" '
    (if $prompt != "" then
         $prompt
     else
         ((.workspace.current_dir // .cwd // "")
             | if $home != "" and ($home == . or startswith($home + "/")) then "~" + ltrimstr($home) else . end
             | if . != "" then "\u001b[36m\(.)\u001b[0m" else "" end)
     end) as $left
    | (if $left != "" and $modes != "" then
           "\($left)\u001b[0m \u001b[2m│\u001b[0m \($modes)"
       elif $left != "" then
           "\($left)\u001b[0m"
       elif $modes != "" then
           $modes
       else
           ""
       end) as $prefix
    | ($prefix | gsub("\u001b\\[[0-9;]*[a-zA-Z]"; "") | length) as $prefix_len
    | (.conversation_title // "" | gsub("[\r\n\t]+"; " ")) as $raw_title
    | (.terminal_width // 0 | floor) as $width
    | (if $prefix != "" and $raw_title != "" and $width > 0 then
          ($width - $prefix_len - 5) as $max
          | if $max > 3 and ($raw_title | length) > $max then
                ($raw_title[0:($max - 1)] + "…")
            else $raw_title end
       else $raw_title end) as $title
    | if $prefix != "" and $title != "" then
          "\($prefix)\u001b[0m \u001b[2m│\u001b[0m \($title)"
      elif $prefix != "" then
          "\($prefix)\u001b[0m"
      elif $title != "" then
          $title
      else
          empty
      end
' 2>/dev/null || exit 0
