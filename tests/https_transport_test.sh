#!/usr/bin/env bash
# The HTTP(S) transport against local stubs: verified certificate, api-key header, redirect refused,
# response budget, deadline, untrusted certificate, hostname mismatch (IP and DNS name), IP SAN, closed
# port, cancellation and deadline while waiting for a response or for the TLS handshake, DUCKDB_QDRANT_CA_FILE,
# plain HTTP under a base path, through a forward proxy (DUCKDB_QDRANT_PROXY: CONNECT for https, absolute form for
# http, a refusal, a credential request, credentials accepted and refused, a proxy down, an invalid setting),
# every lease released. The CA and the server certificates are generated here, per run.
# usage: https_transport_test.sh <tests dir> <build dir>
set -euo pipefail
trap 'echo "FAIL line $LINENO: $BASH_COMMAND" >&2' ERR
tests="${1:?usage: https_transport_test.sh <tests dir> <build dir>}"
build="${2:?usage: https_transport_test.sh <tests dir> <build dir>}"
work="$(mktemp -d)"
# Git's bash on Windows rewrites every argument that looks like a POSIX path for a native program, openssl's
# /CN= subjects and the stub's /qdrant base path included: turn that off and hand them Windows paths ourselves.
if command -v cygpath > /dev/null; then
  work="$(cygpath -m "$work")"
  export MSYS2_ARG_CONV_EXCL='*'
fi
stubs=()
cleanup() {
  for pid in "${stubs[@]+"${stubs[@]}"}"; do
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  done
  rm -rf "$work"
}
trap cleanup EXIT

# A throwaway CA and the server certificates it issues: localhost, another DNS name, the IP 127.0.0.1.
cat > "$work/openssl.cnf" <<'EOF'
[req]
distinguished_name = dn
prompt = no
[dn]
CN = duckdb-qdrant-test-ca
[ca]
basicConstraints = critical, CA:TRUE
keyUsage = critical, keyCertSign, cRLSign
subjectKeyIdentifier = hash
[localhost]
basicConstraints = critical, CA:FALSE
keyUsage = critical, digitalSignature, keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = DNS:localhost
[mismatch]
basicConstraints = critical, CA:FALSE
keyUsage = critical, digitalSignature, keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = DNS:qdrant.invalid
[ip]
basicConstraints = critical, CA:FALSE
keyUsage = critical, digitalSignature, keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = IP:127.0.0.1
EOF
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -config "$work/openssl.cnf" -extensions ca \
  -keyout "$work/ca.key" -out "$work/ca.pem" 2>/dev/null
serial=1
for name in localhost mismatch ip; do
  openssl req -new -newkey rsa:2048 -nodes -subj "/CN=$name" -config "$work/openssl.cnf" \
    -keyout "$work/$name.key" -out "$work/$name.csr" 2>/dev/null
  openssl x509 -req -in "$work/$name.csr" -CA "$work/ca.pem" -CAkey "$work/ca.key" -set_serial "$serial" \
    -days 2 -extfile "$work/openssl.cnf" -extensions "$name" -out "$work/$name.pem" 2>/dev/null
  serial=$((serial + 1))
done

for name in localhost mismatch ip; do
  python3 -I "$tests/https_stub.py" --cert "$work/$name.pem" --key "$work/$name.key" --port-file "$work/$name.port" \
    --log "$work/requests.log" --api-key test-key --points "$tests/fixtures/stub_points.json" &
  stubs+=($!)
done
python3 -I "$tests/https_stub.py" --plain --base /qdrant --port-file "$work/plain.port" \
  --log "$work/requests.log" --api-key test-key --points "$tests/fixtures/stub_points.json" &
stubs+=($!)
python3 -I "$tests/silent_stub.py" --port-file "$work/silent.port" &
stubs+=($!)
for _ in $(seq 1 100); do
  [[ -s "$work/ip.port" ]] && break
  sleep 0.1
done
python3 -I "$tests/proxy_stub.py" --port-file "$work/proxy.port" --log "$work/proxy.log" \
  --deny-port "$(cat "$work/ip.port")" &
stubs+=($!)
python3 -I "$tests/proxy_stub.py" --port-file "$work/authproxy.port" --log "$work/authproxy.log" \
  --credentials 'proxy-user:p@ss:w/rd' &
stubs+=($!)
for name in localhost mismatch ip silent plain proxy authproxy; do
  for _ in $(seq 1 100); do
    [[ -s "$work/$name.port" ]] && break
    sleep 0.1
  done
done
printf 'proxy-user:p@ss:w/rd\n' > "$work/proxy-auth"
out="$("$build/https_transport_probe" "$(cat "$work/localhost.port")" "$work/ca.pem" "$(cat "$work/mismatch.port")" \
  "$(cat "$work/ip.port")" "$(cat "$work/silent.port")" "$(cat "$work/plain.port")" "$(cat "$work/proxy.port")" \
  "$(cat "$work/authproxy.port")" "$work/proxy-auth")"
expected="ok failure=none status=200
badkey failure=none status=401
redirect failure=redirect status=302
big failure=too_large status=0
slow failure=timeout status=0
untrusted failure=tls status=0
wronghost failure=tls status=0
wrongname failure=tls status=0
ipsan failure=none status=200
closed failure=connect status=0
cancelled failure=cancelled status=0
handshake_cancelled failure=cancelled status=0
handshake_deadline failure=timeout status=0
plain_ok failure=none status=200
plain_badkey failure=none status=401
plain_nobase failure=none status=404
plain_redirect failure=redirect status=302
plain_big failure=too_large status=0
plain_slow failure=timeout status=0
tls_to_plain failure=tls status=0
https_base failure=none status=404
envca failure=none status=200
proxy_ok failure=none status=200
proxy_badkey failure=none status=401
proxy_plain_ok failure=none status=200
proxy_untrusted failure=tls status=0
proxy_wrongname failure=tls status=0
proxy_redirect failure=redirect status=302
proxy_slow failure=timeout status=0
proxy_refused failure=proxy status=0
proxy_auth failure=proxy status=0
proxy_plain_auth failure=proxy status=407
proxy_creds_ok failure=none status=200
proxy_plain_creds_ok failure=none status=200
proxy_creds_wrong failure=proxy status=0
proxy_plain_creds_wrong failure=proxy status=407
proxy_down failure=connect status=0
proxy_invalid failure=proxy status=0
envproxy failure=none status=200
envproxy_creds failure=none status=200
envproxy_creds_in_url failure=proxy status=0
envproxy_invalid failure=proxy status=0
leases outstanding=0"
if [[ "$out" != "$expected" ]]; then
  echo "FAIL https transport"
  echo "expected:"; echo "$expected"
  echo "got:"; echo "$out"
  exit 1
fi
grep -q "^POST /collections/c/points/scroll$" "$work/requests.log" || { echo "FAIL stub saw no request"; exit 1; }
grep -q "^POST /qdrant/collections/c/points/scroll$" "$work/requests.log" || { echo "FAIL the plain stub saw no request under its base path"; exit 1; }
# The proxy saw the https requests as CONNECT tunnels, which never carry the api-key (it travels inside TLS),
# and the plain one in absolute form under the base path; the refused target was never reached.
local_port="$(cat "$work/localhost.port")"
grep -q "^CONNECT localhost:$local_port headers=" "$work/proxy.log" ||
  { echo "FAIL the proxy saw no bare CONNECT to the endpoint"; cat "$work/proxy.log"; exit 1; }
grep "^CONNECT " "$work/proxy.log" | grep -q "api-key" && { echo "FAIL a CONNECT carried the api-key"; exit 1; }
grep -q "^POST http://localhost:$(cat "$work/plain.port")/qdrant/collections/c/points/scroll " "$work/proxy.log" ||
  { echo "FAIL the proxy saw no absolute-form request under the base path"; cat "$work/proxy.log"; exit 1; }
grep -q "^CONNECT 127.0.0.1:$(cat "$work/ip.port") " "$work/proxy.log" ||
  { echo "FAIL the refused CONNECT never reached the proxy"; exit 1; }
# Credentials went to the proxy on the CONNECT and on the forwarded request, and never reached an endpoint:
# not inside the tunnel, and the stub proxy strips them before forwarding (as a real one does).
grep -q "^CONNECT localhost:$local_port headers=.*proxy-authorization" "$work/authproxy.log" ||
  { echo "FAIL no CONNECT carried the proxy credentials"; cat "$work/authproxy.log"; exit 1; }
grep -q "^POST http://localhost:$(cat "$work/plain.port")/qdrant/.* headers=.*proxy-authorization" "$work/authproxy.log" ||
  { echo "FAIL no forwarded request carried the proxy credentials"; cat "$work/authproxy.log"; exit 1; }
grep -q "proxy-authorization" "$work/proxy.log" && { echo "FAIL credentials sent to a proxy without them"; exit 1; }
grep -q "proxy-authorization" "$work/requests.log" && { echo "FAIL proxy credentials reached an endpoint"; exit 1; }
# Exiting with a request abandoned in its handshake: a normal exit (0, not SIGABRT or SIGSEGV) that waited
# for the worker, several times.
for _ in 1 2 3; do
  status=0
  exited="$("$build/https_transport_probe" exit "$(cat "$work/silent.port")" "$work/ca.pem")" || status=$?
  expected_exit="abandoned failure=cancelled status=0
exit in_flight=0"
  if [[ "$status" != 0 || "$exited" != "$expected_exit" ]]; then
    echo "FAIL exit with an abandoned request: status $status"
    echo "expected:"; echo "$expected_exit"
    echo "got:"; echo "$exited"
    exit 1
  fi
done
echo ok
