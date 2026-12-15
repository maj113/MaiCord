#!/usr/bin/env bash
# Shared by the fake Discord scripts built on tools/test_discord_wayland.sh: source it, then call
#
#   qa_options NAME "$@"   sets `binary` (--binary, else ~/mc-build/MaiCord) and `out` (--out, else ~/mc-NAME-qa) from the
#                          arguments, and `sign_in` to the tools/client_flow.py steps that sign in to the fake Discord
#                          (qa@example.invalid, password hunter2) on the login form, which is centred on the output
#                          (MAICORD_QA_OUTPUT, else 1280x800; set it first); -h prints the header of the script.
#   qa_require TOOL...     exits 77 (skipped) when a tool is missing, or user and network namespaces are not available.
#   qa_requests STATUS DIR [--expect REGEX]... [--refuse REGEX]...
#                          checks a run of the client: STATUS is its exit status, its output is in DIR.log, and the fake
#                          (tools/fake_discord_server.py: the authenticator code 123456, the verification code 424242)
#                          logged every request as "<status> <method> <path>" and each write's body as
#                          "body <method> <path> <json>" in DIR/discord-requests.log. Each --expect is an extended
#                          regular expression that some line of that log must match, each --refuse one that none may
#                          match. Returns 0 when the run succeeded and every expectation holds; else prints each failure
#                          and the last requests, and returns 1.
#   qa_settings_page user|server [--binary PATH] [--out DIR] --page KEY [--features LIST] [--expect REGEX]...
#                    [--refuse REGEX]... STEP...
#                          signs in and, as a test build (MAICORD_TEST_HOOKS), opens one Settings page as soon as the
#                          account is ready; STEP... (tools/client_flow.py: click:X,Y, type:TEXT, key:NAME, shot:NAME,
#                          ...; output pixels of the 1280x800 output) then run on it. user: Settings at the page or
#                          setting whose catalog key is KEY (MAICORD_TEST_USER_SETTINGS: "account", "data_privacy",
#                          "authorized_apps", ...). server: Server Settings on the fake's QA guild, which the account
#                          owns, at the page whose sidebar label is KEY (MAICORD_TEST_GUILD_SETTINGS); --features sets
#                          the guild's features (MAICORD_FAKE_GUILD_FEATURES: comma separated, empty for none; default
#                          GUILD_TAGS). Screenshots land in DIR. --binary and --out default to `binary` and `out`. Returns
#                          as qa_requests does; exits 77 when the machine cannot run the fake Discord (qa_require).

# shellcheck disable=SC2034 # `binary`, `out` and `sign_in` are the sourcing script's
qa_options() {
    local size="${MAICORD_QA_OUTPUT:-1280x800}" x y
    binary="$HOME/mc-build/MaiCord"
    out="$HOME/mc-$1-qa"
    x=$(( (${size%x*} - 1280) / 2 ))
    y=$(( (${size#*x} - 800) / 2 ))
    sign_in=(wait:3 "click:$((488 + x)),$((355 + y))" type:qa@example.invalid "click:$((470 + x)),$((439 + y))"
             type:hunter2 key:Return)
    shift
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --binary) binary="$2"; shift 2 ;;
            --out) out="$2"; shift 2 ;;
            -h|--help) sed -n '2,/^$/s/^# \{0,1\}//p' "$0"; exit 0 ;;
            *) echo "Unknown argument: $1" >&2; exit 2 ;;
        esac
    done
}

qa_require() {
    local tool
    for tool in "$@"; do
        command -v "$tool" >/dev/null || { echo "SKIP: $tool is not installed" >&2; exit 77; }
    done
    unshare -Urn true 2>/dev/null || { echo "SKIP: no user and network namespaces here" >&2; exit 77; }
}

qa_requests() {
    local status="$1" directory="$2" log="$2/discord-requests.log" failed=0
    shift 2
    [ "$status" -eq 0 ] || { echo "FAIL: the client flow failed ($status); see $directory.log" >&2; failed=1; }
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --expect) grep -Eq -- "$2" "$log" 2>/dev/null || { echo "FAIL: no request matches: $2" >&2; failed=1; } ;;
            --refuse) if grep -Eq -- "$2" "$log" 2>/dev/null; then echo "FAIL: a request matches: $2" >&2; failed=1; fi ;;
            *) echo "qa_requests: --expect or --refuse, not $1" >&2; return 2 ;;
        esac
        shift 2
    done
    [ "$failed" -eq 0 ] && return 0
    echo "requests:" >&2; grep -v '^ws op' "$log" | tail -40 >&2
    return 1
}

qa_settings_page() {
    local kind="$1" page_binary="$binary" page_out="$out" page="" features=GUILD_TAGS checks=() steps=() selector
    shift
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --binary) page_binary="$2"; shift 2 ;;
            --out) page_out="$2"; shift 2 ;;
            --page) page="$2"; shift 2 ;;
            --features) features="$2"; shift 2 ;;
            --expect|--refuse) checks+=("$1" "$2"); shift 2 ;;
            *) steps+=("$1"); shift ;;
        esac
    done
    case "$kind" in
        user) selector=("MAICORD_TEST_USER_SETTINGS=$page") ;;
        server) selector=("MAICORD_TEST_GUILD_SETTINGS=$page" "MAICORD_FAKE_GUILD_FEATURES=$features") ;;
        *) echo "qa_settings_page: user or server, not $kind" >&2; return 2 ;;
    esac
    [ -n "$page" ] || { echo "qa_settings_page: --page is required" >&2; return 2; }
    qa_require unshare sway grim wtype openssl python3
    rm -rf "${page_out:?}"
    env "${selector[@]}" "${BASH_SOURCE[0]%/*}/test_discord_wayland.sh" --binary "$page_binary" --out "$page_out" \
        "${sign_in[@]}" wait:5 shot:page "${steps[@]+"${steps[@]}"}" close > "$page_out.log" 2>&1
    qa_requests $? "$page_out" "${checks[@]+"${checks[@]}"}" || return 1
    echo "$page: every expected request was sent (screenshots in $page_out)"
}
