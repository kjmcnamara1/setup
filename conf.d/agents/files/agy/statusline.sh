#!/bin/sh
set -u

payload=$(cat)

# Preserve neoshell AI Quotas fallback snapshot capture
if [ -r /usr/share/neoshell/helpers/aiquotas/antigravity-statusline.sh ]; then
    printf '%s' "$payload" | sh /usr/share/neoshell/helpers/aiquotas/antigravity-statusline.sh 2>/dev/null || true
fi

dir=$(printf '%s' "$payload" | jq -r '.workspace.current_dir // .cwd // ""' 2>/dev/null) || dir=""

prompt=""
if [ -n "$dir" ] && [ -d "$dir" ] && command -v starship >/dev/null 2>&1; then
    starship_term=${TERM:-xterm-256color}
    [ "$starship_term" = "dumb" ] && starship_term="xterm-256color"
    prompt=$(TERM="$starship_term" STARSHIP_SHELL="" starship prompt --path "$dir" 2>/dev/null \
        | awk 'NF { gsub(/^[[:space:]]+|[[:space:]]+$/, ""); print; exit }')
fi

printf '%s' "$payload" | jq -r --arg home "$HOME" --arg prompt "$prompt" '
    (if $prompt != "" then
         $prompt
     else
         ((.workspace.current_dir // .cwd // "")
             | if $home != "" and ($home == . or startswith($home + "/")) then "~" + ltrimstr($home) else . end
             | if . != "" then "\u001b[36m\(.)\u001b[0m" else "" end)
     end) as $left
    | ($left | gsub("\u001b\\[[0-9;]*[a-zA-Z]"; "") | length) as $left_len
    | (.conversation_title // "" | gsub("[\r\n\t]+"; " ")) as $raw_title
    | (.terminal_width // 0 | floor) as $width
    | (if $left != "" and $raw_title != "" and $width > 0 then
          ($width - $left_len - 5) as $max
          | if $max > 3 and ($raw_title | length) > $max then
                ($raw_title[0:($max - 1)] + "…")
            else $raw_title end
       else $raw_title end) as $title
    | if $left != "" and $title != "" then
          "\($left)\u001b[0m \u001b[2m│\u001b[0m \($title)"
      elif $left != "" then
          "\($left)\u001b[0m"
      elif $title != "" then
          $title
      else
          empty
      end
' 2>/dev/null || exit 0
