#!/usr/bin/env bash
# Starts the server with the plugin, records a profile of a few seconds and reads it back. Nothing reaches the public
# viewer: the upload goes to an address of GitHub that refuses it, enough to know that https works, and the plugin then
# saves the profile to a file. usage: record-profile.sh <folder> <server>
set -euo pipefail

server="$(realpath "$2")"
cd "$1"
mkfifo console.in
SPARK_BYTEBINURL=https://api.github.com/ "$server" --no-wizard < console.in > console.log 2>&1 &
pid=$!
exec 3> console.in

fail() {
    cat console.log
    echo "::error::$1"
    kill -KILL "$pid" 2> /dev/null || true
    exit 1
}

# wait_for <seconds> <what is missing> <command>...
wait_for() {
    local tries=$(($1 * 2)) missing="$2"
    shift 2
    for _ in $(seq "$tries"); do
        if "$@" > /dev/null 2>&1; then
            return 0
        fi
        kill -0 "$pid" 2> /dev/null || fail "The server stopped: $missing"
        sleep 0.5
    done
    fail "$missing"
}

saved() {
    find . -name '*.sparkprofile' -size +0 | grep -q .
}

wait_for 120 "The plugin was not enabled" grep -qF "[FalconSpark] enabled" console.log
# one line at a time: the server reads a second one waiting in the pipe only when a third comes
echo "spark tps" >&3
wait_for 20 "/spark tps did not answer" grep -qF "MSPT 10s" console.log
echo "spark profiler start" >&3
wait_for 20 "The profiler did not start" grep -qF "Profiler is now running" console.log
sleep 10
echo "spark profiler stop" >&3
wait_for 60 "The upload did not reach its address" grep -qF "bytebin returned HTTP 4" console.log
wait_for 10 "No profile was saved" saved
sleep 2
echo "stop" >&3
exec 3>&-
for _ in $(seq 60); do
    kill -0 "$pid" 2> /dev/null || break
    sleep 0.5
done
if kill -0 "$pid" 2> /dev/null; then
    fail "The server did not stop"
fi
wait "$pid" || fail "The server crashed"

cat console.log
python3 - "$(find . -name '*.sparkprofile' | head -1)" << 'PYTHON'
import gzip, re, sys

data = open(sys.argv[1], "rb").read()
if data[:2] == b"\x1f\x8b":
    data = gzip.decompress(data)
print(len(data), "bytes")
# the host, one of its entries, a world, and a function of the server in the call tree
missing = [text for text in (b"Falcon/build", b"Falcon/tick", b"Bedrock level", b"ServerNetworkHandler") if text not in data]
if missing:
    print(re.findall(rb"[ -~]{6,}", data)[:200])
    sys.exit("::error::Not in the profile: " + ", ".join(text.decode() for text in missing))
PYTHON
