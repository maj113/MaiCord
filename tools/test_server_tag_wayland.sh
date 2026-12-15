#!/usr/bin/env bash
# Server Settings > Server Tag against the fake Discord, through qa_settings_page server (tools/qa_common.sh).
#
#   tools/test_server_tag_wayland.sh --binary PATH [--out DIR]
#
# Two runs (coordinates are output pixels of the 1280x800 output):
#   * a server with GUILD_TAGS: the page reads GET /guilds/{g}/profile; turning the tag on and typing BUG saves
#     PATCH /guilds/{g}/profile with the tag, the default badge (Leaf, 6) and null colours; then, scrolled down, the
#     Heart badge and the teal pair save {"badge":7,"badge_color_primary":"#32a070","badge_color_secondary":"#57b59e"},
#     and Adopt Tag sends PUT /users/@me/clan {"identity_guild_id":"<g>","identity_enabled":true};
#   * a server without it: the page reads the profile, shows the locked card, and writes nothing.
# Exit status: 0 when both hold, 77 without the fake Discord's tools, nonzero otherwise.

set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
source "$here/qa_common.sh"
qa_options server-tag "$@"
profile='^200 GET /api/v9/guilds/[0-9]+/profile$'
patch='^body PATCH /guilds/[0-9]+/profile '

# Enable (the switch), type the tag, Save; scroll to the end; Heart, the teal pair, Save; Adopt Tag.
qa_settings_page server --binary "$binary" --out "$out" --page "Server Tag" --expect "$profile" \
    --expect "${patch}\\{\"tag\":\"BUG\",\"badge\":6,\"badge_color_primary\":null,\"badge_color_secondary\":null\\}$" \
    --expect "${patch}\\{\"tag\":\"BUG\",\"badge\":7,\"badge_color_primary\":\"#32a070\",\"badge_color_secondary\":\"#57b59e\"\\}$" \
    --expect '^body PUT /users/@me/clan \{"identity_guild_id":"[0-9]+","identity_enabled":true\}$' \
    --expect '^200 PUT /api/v9/users/@me/clan$' \
    click:1119,238 wait:1 click:773,640 type:BUG wait:1 click:1073,760 wait:2 scroll:773,500,30 wait:1 shot:saved \
    click:531,359 click:583,526 wait:1 click:1073,760 wait:2 click:1097,706 wait:2 shot:adopted
status=$?
[ "$status" -eq 0 ] || exit "$status"

qa_settings_page server --binary "$binary" --out "$out-locked" --page "Server Tag" --features "" --expect "$profile" \
    --refuse '^body ' shot:locked
