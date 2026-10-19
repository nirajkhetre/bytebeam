# Security

Please report vulnerabilities privately through GitHub's *Report a vulnerability* button
(Security tab) rather than in a public issue.

## How ByteBeam is protected

- The dashboard is served over HTTPS (local certificate authority) with a scrypt-hashed
  password, HTTP-only same-site cookies, an origin check on every change and a strict
  content security policy.
- AI and voice API keys are encrypted at rest; the browser only ever gets single-use voice tokens.
- Mosquitto refuses anonymous clients; each controller has its own password and may only use its
  own topics.
- Homebridge/Google bridge routes accept requests from the Pi itself only and are blocked in nginx.

## Known limitations

- MQTT on the local network is not encrypted. Anyone on your Wi-Fi who can sniff traffic could
  learn a controller's password. Keep IoT devices on a network you trust.
- The experimental Google Home cloud function has no real authentication; see
  [docs/integrations.md](docs/integrations.md).
- ByteBeam is meant for your home network. Do not expose ports 80, 443 or 1883 to the internet;
  use a VPN such as WireGuard or Tailscale for remote access.
