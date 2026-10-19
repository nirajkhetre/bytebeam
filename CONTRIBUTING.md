# Contributing to ByteBeam

Thanks for helping! Small, focused pull requests are easiest to review.

1. Open an issue first for anything bigger than a fix, so we can agree on the approach.
2. Run the tests before sending a pull request: `cd server && python tests/test_gateway.py`
   (needs a local Mosquitto, see [docs/development.md](docs/development.md)).
3. If you touch the firmware, compile it: `arduino-cli compile --fqbn esp32:esp32:esp32doit-devkit-v1 firmware/bytebeam_controller`.
4. Keep the [design rules](docs/development.md#design-rules): nothing in the relay path may depend
   on the internet or an AI model, and AI output may only select reviewed tools.
5. Never commit secrets. `config.h`, `server/data/` and `local/` are git-ignored for a reason.

Hardware changes (new boards, wiring) are very welcome. Please include a photo or diagram and say
what you tested. Anything touching mains wiring must keep the safety notes intact.

Good first contributions: Wi-Fi setup without editing `config.h`, a browser-based firmware
flasher, Home Assistant MQTT discovery, sensors, restoring the voice bundle's source, and
translations.
