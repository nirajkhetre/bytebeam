#!/usr/bin/env bash
# ByteBeam installer for Raspberry Pi OS / Debian / Ubuntu.
#   sudo ./scripts/install.sh
# Safe to run again after `git pull`: it updates packages and services but never
# replaces existing passwords, keys, certificates or the database.
set -euo pipefail

[ "$(id -u)" = 0 ] || { echo "Please run with sudo:  sudo ./scripts/install.sh"; exit 1; }
REPO=$(cd "$(dirname "$0")/.." && pwd)
APP_USER=${SUDO_USER:-$(stat -c %U "$REPO")}
[ "$APP_USER" != root ] || { echo "Run as your normal user with sudo, not as root, so files keep your ownership."; exit 1; }
DATA=$REPO/server/data
ENV_FILE=$DATA/bytebeam.env
TLS=$DATA/tls
HOST=$(hostname)
HAS_SYSTEMD=0; [ -d /run/systemd/system ] && HAS_SYSTEMD=1
step() { printf '\n\033[1;34m==>\033[0m \033[1m%s\033[0m\n' "$*"; }
as_user() { sudo -u "$APP_USER" -H "$@"; }

step "Installing system packages (python, mosquitto, nginx, openssl, avahi)"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq \
  python3 python3-venv mosquitto mosquitto-clients nginx-light openssl avahi-daemon sqlite3 curl >/dev/null
python3 -c 'import sys; sys.exit(sys.version_info < (3, 11))' || { echo "Python 3.11+ is required"; exit 1; }

step "Python environment"
as_user python3 -m venv "$REPO/server/.venv"
as_user "$REPO/server/.venv/bin/pip" install -q --upgrade pip
as_user "$REPO/server/.venv/bin/pip" install -q -r "$REPO/server/requirements.txt"

step "Secrets (kept between runs)"
install -d -m 700 -o "$APP_USER" -g "$APP_USER" "$DATA"
FIRST_INSTALL=0
if [ ! -f "$ENV_FILE" ]; then
  FIRST_INSTALL=1
  DASH_PASSWORD=$(openssl rand -base64 18 | tr -d '/+=' | cut -c1-16)
  install -m 600 -o "$APP_USER" -g "$APP_USER" /dev/null "$ENV_FILE"
  cat > "$ENV_FILE" <<EOF
MQTT_HOST=127.0.0.1
MQTT_PORT=1883
MQTT_USER=bytebeam-gateway
MQTT_PASS=$(openssl rand -hex 16)
DB_PATH=$DATA/bytebeam.db
BYTEBEAM_VAULT_KEY_FILE=$DATA/vault.key
DASH_PASSWORD=$DASH_PASSWORD
EOF
fi
MQTT_PASS=$(grep '^MQTT_PASS=' "$ENV_FILE" | cut -d= -f2-)

step "MQTT broker (mosquitto) with passwords and per-controller permissions"
install -m 644 "$REPO/deploy/mosquitto.conf" /etc/mosquitto/conf.d/bytebeam.conf
install -m 640 -o root -g mosquitto "$REPO/deploy/mosquitto.acl" /etc/mosquitto/bytebeam.acl
[ -f /etc/mosquitto/bytebeam.passwd ] || install -m 640 -o root -g mosquitto /dev/null /etc/mosquitto/bytebeam.passwd
mosquitto_passwd -b /etc/mosquitto/bytebeam.passwd bytebeam-gateway "$MQTT_PASS" 2>/dev/null
chown root:mosquitto /etc/mosquitto/bytebeam.passwd && chmod 640 /etc/mosquitto/bytebeam.passwd

step "HTTPS certificate (local certificate authority for $HOST.local)"
install -d -m 700 -o root -g root "$TLS"
if [ ! -f "$TLS/ca.crt" ]; then
  openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=ByteBeam local CA ($HOST)" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" \
    -keyout "$TLS/ca.key" -out "$TLS/ca.crt" 2>/dev/null
fi
if [ ! -f "$TLS/server.crt" ] || [ "${RENEW_CERT:-0}" = 1 ]; then
  SAN="DNS:$HOST.local,DNS:$HOST,IP:127.0.0.1"
  for ip in $(hostname -I 2>/dev/null); do case $ip in *:*) ;; *) SAN="$SAN,IP:$ip";; esac; done
  openssl req -newkey rsa:2048 -nodes -subj "/CN=$HOST.local" -keyout "$TLS/server.key" -out "$TLS/server.csr" 2>/dev/null
  printf 'subjectAltName=%s\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n' "$SAN" > "$TLS/server.ext"
  # 825 days is the longest validity iPhones accept for a server certificate.
  openssl x509 -req -in "$TLS/server.csr" -CA "$TLS/ca.crt" -CAkey "$TLS/ca.key" -CAcreateserial \
    -days 825 -extfile "$TLS/server.ext" -out "$TLS/server.crt" 2>/dev/null
  echo "Certificate covers: $SAN"
fi
chmod 600 "$TLS"/*.key
install -d -m 755 /var/www/bytebeam && install -m 644 "$TLS/ca.crt" /var/www/bytebeam/ca.crt

step "Web server (nginx)"
sed "s|@TLS@|$TLS|g" "$REPO/deploy/nginx.conf" > /etc/nginx/sites-available/bytebeam
ln -sf /etc/nginx/sites-available/bytebeam /etc/nginx/sites-enabled/bytebeam
rm -f /etc/nginx/sites-enabled/default
nginx -t -q

step "Gateway service"
sed -e "s|@REPO@|$REPO|g" -e "s|@USER@|$APP_USER|g" "$REPO/deploy/bytebeam.service" > /etc/systemd/system/bytebeam.service
install -m 755 "$REPO/scripts/bytebeam" /usr/local/bin/bytebeam
sed -i "s|^REPO=.*|REPO=$REPO|" /usr/local/bin/bytebeam
if [ "$HAS_SYSTEMD" = 1 ]; then
  systemctl daemon-reload
  systemctl enable -q mosquitto nginx bytebeam
  systemctl restart mosquitto nginx bytebeam
  printf 'Waiting for the gateway'
  for _ in $(seq 30); do curl -sf http://127.0.0.1:8000/api/health >/dev/null && break; printf .; sleep 1; done; echo
  curl -sf http://127.0.0.1:8000/api/health >/dev/null || { echo "Gateway did not start. See: journalctl -u bytebeam -n 50"; exit 1; }
else
  echo "systemd is not running here (container?). Services were installed but not started."
fi

# The password is only needed to create the database; afterwards only its hash is kept.
if [ "$HAS_SYSTEMD" = 1 ] && [ -f "$DATA/bytebeam.db" ]; then sed -i '/^DASH_PASSWORD=/d' "$ENV_FILE"; fi

IP=$(hostname -I 2>/dev/null | awk '{print $1}')
step "Done"
cat <<EOF

  Dashboard:   https://$HOST.local   (or https://$IP)
EOF
if [ "$FIRST_INSTALL" = 1 ]; then cat <<EOF
  Password:    $DASH_PASSWORD
               Write it down now: it is shown only once. Change it under Settings.
               Lost it?  sudo bytebeam reset-password
EOF
fi
cat <<EOF

  Next steps
  1. Trust the certificate on each phone/computer: open http://$HOST.local/ca.crt
     (needed once, so the browser allows the microphone for voice). See docs/setup-pi.md.
  2. Create a login for each ESP32 controller:   sudo bytebeam add-controller living-room
  3. Put the printed values in firmware/bytebeam_controller/config.h and flash the ESP32.
     Its relays appear on the dashboard by themselves.
  4. Optional: Settings > AI brain to connect an AI provider.

EOF
