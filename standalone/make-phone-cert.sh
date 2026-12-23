#!/bin/sh
# Create a separate, single-use local CA per device. Keep only the public CA
# and the device's leaf pair. Never bundle a key in the shared overlay.
set -eu
umask 077
ip=$(python3 -c 'import ipaddress,sys; print(ipaddress.IPv4Address(sys.argv[1]))' "${1:?pass the reserved IPv4 address of the clock}")
out=${2:?pass a new private output directory outside the repository}
mkdir -m 700 "$out"
cd "$out"
trap 'rm -f issuer.key clock.csr' EXIT
cat > openssl.cnf <<CONFIG
[req]
distinguished_name=dn
prompt=no
[dn]
CN=SmartClock $ip local issuer
[issuer]
basicConstraints=critical,CA:TRUE,pathlen:0
keyUsage=critical,keyCertSign,cRLSign
subjectKeyIdentifier=hash
[clock]
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=IP:$ip
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid
CONFIG
openssl ecparam -name prime256v1 -genkey -noout -out issuer.key
openssl req -new -x509 -key issuer.key -sha256 -days 400 -config openssl.cnf -extensions issuer -out phone-ca.crt
openssl ecparam -name prime256v1 -genkey -noout -out clock.key
openssl req -new -key clock.key -config openssl.cnf -subj "/CN=$ip" -out clock.csr
openssl x509 -req -in clock.csr -CA phone-ca.crt -CAkey issuer.key -set_serial 2 -days 180 \
    -sha256 -extfile openssl.cnf -extensions clock -out clock.crt
openssl verify -CAfile phone-ca.crt clock.crt
openssl x509 -in phone-ca.crt -noout -fingerprint -sha256
