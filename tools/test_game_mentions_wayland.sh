#!/usr/bin/env bash
# Game mentions against the fake Discord, through tools/test_discord_wayland.sh.
#
#   tools/test_game_mentions_wayland.sh --binary PATH [--out DIR]
#
# #general gets a message mentioning two of the fake's games and an id it does not know (<@$id>): the client asks for
# them in one GET /games?game_ids= batch and draws the known ones as mention chips with their icons, the unknown one as
# "unknown-game" (shot chips). Hovering a chip shows "@game Name" (shot tooltip); clicking Starfall Tactics opens its
# game profile, which asks for the game object (GET /games?game_ids={id}) and lists its details and the friend who
# plays it (MAICORD_FAKE_GAME_FRIEND; shots profile and profile-details). Escape closes it. In the composer, "@game "
# starts the game search token and "sta" searches (GET /games/autocomplete); a click inside the token asks again (the
# cached results show the popup, shot search) and a click on the first row picks it, a chip in the draft (shot
# picked); Return sends it as <@$id>. Every wtype step is a new virtual keyboard whose arrival and removal make sway
# move keyboard focus away and back, and the client closes popups when its window loses keyboard focus (the @ member
# list too): a popup that opens just before that focus change is gone, so the search is re-opened by a pointer click
# and picked by one, never by a key from another wtype. Exit status: 0 when every request holds, 77 without the
# fake Discord's tools.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
source "$here/qa_common.sh"
qa_options game-mentions "$@"
qa_require unshare sway grim wtype openssl python3

# Output pixels of the 1280x800 output: the Starfall Tactics chip in the last message and the composer.
# The tooltip and popups are grabbed without shot:'s output rescale, which takes the client's focus and closes them.
chip=533,709
chip_nudge=534,709
composer=600,769
query=462,769         # inside "sta" of the @game token: the caret there asks for the search again
first_result=405,676  # the popup's first row, Starfall Tactics

rm -rf "$out"
mkdir -p "$(dirname "$out")"
messages="$(mktemp)"
trap 'rm -f "$messages"' EXIT
cat > "$messages" <<'JSON'
[{"channel": "general", "author": "other",
  "content": "Squad up in <@$1402418696126992445> tonight? Or <@$1402418491272986635>, not <@$1234567890123456789>."}]
JSON
MAICORD_FAKE_EXTRA_MESSAGES="$messages" MAICORD_FAKE_GAME_FRIEND=1 \
    "$here/test_discord_wayland.sh" --binary "$binary" --out "$out" \
    "${sign_in[@]}" wait:6 shot:chips \
    "move:$chip" wait:2 "move:$chip_nudge" grab:tooltip "click:$chip" wait:3 shot:profile scroll:640,500,15 wait:1 \
    shot:profile-details key:Escape wait:3 "click:$composer" wait:1 "type:@game " type:sta wait:2 "click:$query" wait:1 \
    grab:search "click:$first_result" wait:1 grab:picked key:Return wait:2 close > "$out.log" 2>&1
qa_requests $? "$out" \
    --expect '^200 GET /api/v9/games\?game_ids=[0-9]+&game_ids=[0-9]+&game_ids=[0-9]+$' \
    --expect '^200 GET /api/v9/games\?game_ids=1402418696126992445$' \
    --expect '^200 GET /api/v9/games/autocomplete\?q=sta&filter_group=default$' \
    --expect "^sent '<@\\\$1402418696126992445>" || exit 1
echo "game mentions: every expected request was sent (screenshots in $out)"
