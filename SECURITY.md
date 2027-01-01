# Security Policy 🔒 (URTC)

## Safety & Security

**URTC drives high-power actuators (Laser, Heaters). Security is Safety.**

Any flaw that allows:
- Overriding thermal watchdogs.
- Bypassing the laser interlock.
- Hijacking the CAN bootloader to flash unsigned firmware.

Must be reported **privately and immediately** to `electrohobby3d@gmail.com`.

## Design limits (not vulnerabilities)

- The CAN bus has no sender authentication: any node on it can command the
  tools, including arming the laser. Installations must meet the
  requirements in [`docs/CAN_THREAT_MODEL.TXT`](docs/CAN_THREAT_MODEL.TXT) -
  above all a hardware interlock independent of the MCU and a closed bus.
- A bootloader built with the development trust table accepts firmware
  signed by anyone. Release bootloaders hold only public Ed25519 keys (no
  secret at all) and refuse an image whose signed rollback counter is below
  their floor, see [`docs/FIRMWARE_SIGNING.TXT`](docs/FIRMWARE_SIGNING.TXT)
  and [`docs/KEYS.md`](docs/KEYS.md).
