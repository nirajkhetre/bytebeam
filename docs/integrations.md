# Integrations

## Apple Home and Siri (Homebridge)

[Homebridge](https://homebridge.io/) shows ByteBeam devices in the Apple Home app, so Siri,
HomePod automations and Control Center work. Homebridge runs on the same Pi and talks to the
gateway on the Pi only (these routes are blocked from the network).

1. Install Homebridge on the Pi with the
   [official Raspberry Pi guide](https://github.com/homebridge/homebridge/wiki/Install-Homebridge-on-Raspbian).
2. In the Homebridge web UI (port 8581) install the plugin **homebridge-http-switch**.
3. Generate the accessories for all your devices:
   ```bash
   sudo bytebeam homebridge-config
   ```
4. Paste the printed list as the `"accessories"` array in Homebridge's config (Config tab),
   save and restart Homebridge, then add the bridge in the Home app with its setup code.

Run step 3 again after adding devices. A Siri command counts as done only when the controller
confirms it, the same as the dashboard.

## Google Home (experimental, not secure yet)

`integrations/google-home/` contains a Firebase Cloud Function for Google's smart home API and a
bridge that mirrors it to the gateway.

> **Do not deploy this as-is on a home you care about.** The cloud function uses fixed,
> fake OAuth tokens and accepts commands without checking who sends them: anyone who learns its
> URL can switch your relays. It also reports success to Google before the relay confirms. It is
> included because it works and documents the integration; proper account linking is planned.

If you still want to try it on a test setup:

1. Create a Firebase project and a Google Home "Cloud-to-cloud" integration in the
   [Google Home Developer Console](https://console.home.google.com/).
2. Put your project ID in `integrations/google-home/cloud-function/.firebaserc` and deploy:
   `cd integrations/google-home/cloud-function && firebase deploy --only functions`.
3. Download a service-account key for the project to `server/data/google-service-account.json`
   on the Pi, install `firebase-admin` into the gateway's environment
   (`server/.venv/bin/pip install firebase-admin`), and install the bridge service as described
   at the top of `integrations/google-home/bytebeam-google.service`.

The bridge exposes devices 1–4 only, matching the function's device list.

## Your own devices

Anything that speaks the small [MQTT protocol](setup-controller.md#mqtt-protocol-for-your-own-devices)
becomes a ByteBeam controller. Create its login with `sudo bytebeam add-controller NAME`.
