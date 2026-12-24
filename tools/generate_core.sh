#!/bin/sh
set -eu

method=${1:-GET}
header_bytes=${2:-2048}
port=${3:-31000}

case "$method" in
    GET|POST) ;;
    *)
        echo "usage: generate_core.sh [GET|POST] [header-bytes] [port]" >&2
        exit 2
        ;;
esac

mkdir -p /dumps
rm -f /dumps/webscanrepro.core /dumps/webscanrepro-server.log

cd /dumps
ulimit -c unlimited
rm -f request.bin

if [ "$method" = GET ]; then
    request_prefix='GET / HTTP/1.1\r\nHost: localhost\r\nX-Pad: '
    request_suffix='\r\n\r\n'
    prefix_bytes=39
    suffix_bytes=4
else
    request_prefix='POST / HTTP/1.1\r\nHost: localhost\r\nX-Pad: '
    request_suffix='\r\nContent-Length: 14\r\n\r\nbenchmark-body'
    prefix_bytes=40
    suffix_bytes=24
fi

padding=$((header_bytes - prefix_bytes - suffix_bytes))
if [ "$padding" -lt 0 ]; then
    echo "header size is too small for $method syntax" >&2
    exit 2
fi
{
    printf '%b' "$request_prefix"
    head -c "$padding" /dev/zero | tr '\000' A
    printf '%b' "$request_suffix"
} > request.bin

gdb -q -batch -x /src/tools/generate_core.gdb --args \
    /build/webscanrepro_core "$port" \
    > /dumps/webscanrepro-server.log 2>&1 &
debugger_pid=$!

sleep 0.5

if ! nc -q 1 127.0.0.1 "$port" < request.bin >/dev/null; then
    kill "$debugger_pid" 2>/dev/null || true
    wait "$debugger_pid" 2>/dev/null || true
    echo "could not send $method request" >&2
    exit 1
fi

wait "$debugger_pid"
