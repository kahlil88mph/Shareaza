#!/bin/sh
# Runs TlsTest's local-server tests (TlsTest --local) against the OpenSSL
# port, as .github/workflows/tls-test.yml does on Windows: a self-signed
# certificate for localhost, TlsTest/tls_server.py on [::1]:8443 and 8444,
# and openssl s_server through TlsTest/openssl_driver.py on 8445 (TLS 1.2,
# renegotiates) and 8446 (TLS 1.3, KeyUpdate). Nothing leaves the loopback.
#
#   linux/tools/tls-local-test.sh [build-linux/tls-test]
set -eu
SRC=$(cd "$(dirname "$0")/../.." && pwd)
TLSTEST=${1:-$SRC/build-linux/tls-test}
DIR=$(mktemp -d "${TMPDIR:-/tmp}/tls-local.XXXXXX")
PIDS=""
cleanup() {
	for p in $PIDS; do kill "$p" 2>/dev/null || true; done
	pkill -f "s_server -accept \[::1\]:844[56]" 2>/dev/null || true
	rm -rf "$DIR"
}
trap cleanup EXIT INT TERM

openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost \
	-keyout "$DIR/key.pem" -out "$DIR/cert.pem" 2>/dev/null
export TLSTEST_SERVER_LOG="$DIR/server.log"

python3 "$SRC/TlsTest/tls_server.py" --cert "$DIR/cert.pem" --key "$DIR/key.pem" \
	--log "$TLSTEST_SERVER_LOG" --optional-port 8444 >"$DIR/server.out" 2>&1 &
PIDS="$PIDS $!"
for spec in "8445 tls1_2 R tls12" "8446 tls1_3 K tls13"; do
	set -- $spec
	python3 "$SRC/TlsTest/openssl_driver.py" --openssl openssl --cert "$DIR/cert.pem" --key "$DIR/key.pem" \
		--port "$1" --protocol "$2" --command "$3" --log "$DIR/$4.log" >"$DIR/$4.out" 2>&1 &
	PIDS="$PIDS $!"
done

ready() { [ -f "$1" ] && grep -q "$2" "$1"; }
i=0
until ready "$TLSTEST_SERVER_LOG" 'listening on \[::1\]:8443$' && ready "$DIR/tls12.log" 'listening on' \
	&& ready "$DIR/tls13.log" 'listening on'; do
	i=$((i + 1))
	if [ $i -gt 30 ]; then
		echo "the local servers did not start"; cat "$DIR"/*.out "$DIR"/*.log 2>/dev/null; exit 1
	fi
	sleep 1
done

set +e
"$TLSTEST" --local
code=$?
[ $code -eq 0 ] || { for f in "$DIR"/*.log; do echo "--- $f"; cat "$f"; done; }
exit $code
