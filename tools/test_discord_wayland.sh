#!/usr/bin/env bash
# Runs the Linux client signed in, against a fake Discord (tools/fake_discord_server.py), and drives it on headless sway.
#
#   tools/test_discord_wayland.sh --binary PATH [--out DIR] [--dbus] [--before COMMAND] STEP...
#
# No account is involved. The client reaches discord.com, gateway.discord.gg and the CDN names at 127.0.0.1 in a private
# user, network and mount namespace (unshare -Urnm, a private /etc/hosts) where the fake server answers over TLS with a
# certificate the client trusts through SSL_CERT_FILE. Sign in with any e-mail and password (type: and key:Return steps);
# the account has one guild with one channel and a few messages.
# STEP... are tools/client_flow.py's (wait:, click:, type:, key:, shot:, ...). Output, in --out (default ~/mc-discord-qa):
# client_flow's screenshots and logs and the server's (discord-requests.log lists every request and gateway op).
#
# MAICORD_FAKE_EXTRA_MESSAGES=FILE adds messages to the fake server's seed (see seed_extra in tools/fake_discord_server.py: a
# JSON list of {"channel": "general"|"media", "author": "me"|"other", "content", "embeds"}), for a run that needs one
# particular message; the channel the client opens is general, so no navigation is needed.
#
# --dbus starts a private session bus with the desktop mocks (notifications, portals, secrets) and a swaybar that hosts the
# tray, and prints what the mocks received; swaybar reserves the top 23 pixels of the output (the window sits below it:
# layout y of a click is the window's y plus 23). A screenshot repaints the output first, because headless sway otherwise
# shows the frame from before a window's last commits when the window covers the output.
# --before COMMAND runs COMMAND (bash -c) in the namespace before the client starts, in the background and in its own
# process group, which the end of the run stops; its output is in DIR/before.log. Processes that the client must see as
# the user's own (game detection reads /proc/<pid>/exe) start here.
# Needs unshare, openssl, python3, sway, swaymsg, grim and wtype (tools/client_flow.py).

set -uo pipefail

binary="$HOME/mc-build/MaiCord"
out="$HOME/mc-discord-qa"
steps=()
dbus=""
before=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --binary) binary="$2"; shift 2 ;;
        --out) out="$2"; shift 2 ;;
        --dbus) dbus=1; shift ;;
        --before) before="$2"; shift 2 ;;
        -h|--help) sed -n '2,/^$/s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) steps+=("$1"); shift ;;
    esac
done
[ -x "$binary" ] || { echo "No client at $binary" >&2; exit 1; }
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
names=(discord.com gateway.discord.gg cdn.discordapp.com media.discordapp.net remote-auth-gateway.discord.gg us-qa.discord.media
    us-qa-stream.discord.media)

if [ -z "${MAICORD_DISCORD_NAMESPACE:-}" ]; then
    mkdir -p "$out"
    out="$(cd "$out" && pwd -P)"
    alt=""
    for name in "${names[@]}"; do alt+="DNS:$name,"; done
    # shellcheck source=tests/platform/net/tls_certificate.sh
    source "$here/../tests/platform/net/tls_certificate.sh"
    certificate "$out/discord-key.pem" "$out/discord-cert.pem" discord.com "${alt%,}" ||
        { echo "openssl could not make the certificate" >&2; exit 1; }
    printf '127.0.0.1 localhost %s\n' "${names[*]}" > "$out/discord-hosts"
    if [ -n "$dbus" ]; then # a private session bus with the desktop mocks (notifications, portals, secrets), as the user
        # shellcheck source=tools/dbus_test_bus.sh
        source "$here/dbus_test_bus.sh"
        dbus_test_available || { echo "--dbus needs dbus-daemon, python3-dbus and python3-gi" >&2; exit 1; }
        trap dbus_test_stop EXIT
        dbus_test_start_bus "$out/bus" session && dbus_test_start_mock "$out/bus" "$DBUS_TEST_ADDRESS" || exit 1
        export DBUS_SESSION_BUS_ADDRESS="$DBUS_TEST_ADDRESS"
    fi
    unshare -Urnm env MAICORD_DISCORD_NAMESPACE=1 "$0" --binary "$binary" --out "$out" ${dbus:+--dbus} \
        ${before:+--before "$before"} "${steps[@]}"
    status=$?
    if [ -n "$dbus" ]; then # what the desktop mocks received (notifications, portal calls), one line each
        busctl --address "$DBUS_TEST_ADDRESS" call org.maicord.Mock /org/maicord/Mock org.maicord.Mock Take \
            2>&1 | sed 's/^as [0-9]* //; s/" "/"\n"/g' > "$out/desktop-calls.txt"
        echo "desktop calls (all of them in $out/desktop-calls.txt):"
        cut -c1-300 "$out/desktop-calls.txt" | head -40
    fi
    exit $status
fi

# Inside the namespace: loopback, the private hosts file, the server.
ip link set lo up || { echo "no loopback in the namespace" >&2; exit 1; }
mount --bind "$out/discord-hosts" /etc/hosts || { echo "could not replace /etc/hosts" >&2; exit 1; }
: > "$out/discord-requests.log"
python3 -B "$here/fake_discord_server.py" --cert "$out/discord-cert.pem" --key "$out/discord-key.pem" \
    --log "$out/discord-requests.log" > "$out/discord-server.log" 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null; [ -z "${group:-}" ] || kill -- "-$group" 2>/dev/null' EXIT
for _ in $(seq 50); do grep -q ready "$out/discord-server.log" 2>/dev/null && break; sleep 0.1; done
grep -q ready "$out/discord-server.log" || { cat "$out/discord-server.log" >&2; exit 1; }
export SSL_CERT_FILE="$out/discord-cert.pem"
if [ -n "$before" ]; then # setsid: the command's process group is its pid
    setsid bash -c "$before" > "$out/before.log" 2>&1 &
    group=$!
fi
python3 -B "$here/client_flow.py" --binary "$binary" --out "$out" ${dbus:+--bar} "${steps[@]}"
status=$?
echo "requests:"; sort "$out/discord-requests.log" | uniq -c | sort -rn | head -60
tail -20 "$out/discord-server.log"
exit $status
